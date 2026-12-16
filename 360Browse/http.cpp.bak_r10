// A small real HTTP/1.1 and HTTPS client over xsdk's sockets: DNS, TCP, TLS 1.2 (Mbed TLS) with certificate and
// hostname verification, redirects, chunked decoding. Certificate errors are never ignored.
#include "http.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include "xsdk/log.h"
#include "xsdk/net.h"

namespace {

constexpr size_t kMaxResponseBytes = 4u * 1024u * 1024u;
constexpr int kMaxRedirects = 5;
int g_timeout_seconds = 10;
#define kTimeoutSeconds g_timeout_seconds
constexpr int kAddressTries = 100;
constexpr long kAddressPollMs = 100;
constexpr const char *kCaBundle = "cacert.pem"; // beside the .xex
std::mutex g_ua_mutex;
std::string g_ua_value = "Mozilla/5.0 (compatible; XboxBrowser/0.1; Xbox 360)";
std::string current_ua()
{
    std::lock_guard<std::mutex> lock(g_ua_mutex);
    return g_ua_value;
}

std::string num(long value)
{
    char text[32];
    snprintf(text, sizeof text, "%ld", value);
    return text;
}

void sleep_ms(long ms)
{
    timespec delay;
    delay.tv_sec = ms / 1000;
    delay.tv_nsec = (ms % 1000) * 1000000L;
    (void)nanosleep(&delay, nullptr);
}

std::string lower(std::string text)
{
    for (char &c : text) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 32);
    }
    return text;
}

// Waits once for the Ethernet link and a DHCP address.
bool network_ready(std::string &error)
{
    static bool ready = false;
    if (ready)
        return true;
    uint32_t link = 0;
    int status = xsdk_net_link(&link);
    if (status != 0) {
        error = "The network would not start (error " + num(status) + ").";
        return false;
    }
    if (!(link & XSDK_NET_LINK_ACTIVE)) {
        error = "No network cable link.";
        return false;
    }
    in_addr address{};
    for (int attempt = 0; attempt < kAddressTries; attempt++) {
        status = xsdk_net_address(&address);
        if (status == 0) {
            ready = true;
            return true;
        }
        if (status != EAGAIN) {
            error = "The console has no IP address (error " + num(status) + ").";
            return false;
        }
        sleep_ms(kAddressPollMs);
    }
    error = "Timed out waiting for an IP address from the router.";
    return false;
}

struct ParsedUrl {
    bool ok = false;
    bool https = false;
    std::string host;
    std::string port;
    std::string path;
};

ParsedUrl parse_url(const std::string &url)
{
    ParsedUrl parsed;
    std::string rest;
    if (url.compare(0, 7, "http://") == 0) {
        rest = url.substr(7);
    } else if (url.compare(0, 8, "https://") == 0) {
        parsed.https = true;
        rest = url.substr(8);
    } else {
        return parsed;
    }
    const size_t slash = rest.find('/');
    const std::string host_port = slash == std::string::npos ? rest : rest.substr(0, slash);
    parsed.path = slash == std::string::npos ? "/" : rest.substr(slash);
    const size_t hash = parsed.path.find('#');
    if (hash != std::string::npos)
        parsed.path.erase(hash);
    if (parsed.path.empty())
        parsed.path = "/";
    const size_t colon = host_port.find(':');
    if (colon == std::string::npos) {
        parsed.host = host_port;
        parsed.port = parsed.https ? "443" : "80";
    } else {
        parsed.host = host_port.substr(0, colon);
        parsed.port = host_port.substr(colon + 1);
    }
    parsed.ok = !parsed.host.empty() && !parsed.port.empty();
    return parsed;
}

struct Headers {
    int status = 0;
    long long content_length = -1;
    std::string location;
    std::string transfer_encoding;
    std::string content_type;
    std::string content_encoding;
};

Headers parse_headers(const std::string &head)
{
    Headers headers;
    size_t pos = head.find("\r\n");
    const std::string status_line = head.substr(0, pos);
    const size_t space = status_line.find(' ');
    if (space != std::string::npos)
        headers.status = atoi(status_line.c_str() + space + 1);
    while (pos != std::string::npos && pos < head.size()) {
        pos += 2;
        const size_t next = head.find("\r\n", pos);
        const std::string line = head.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        pos = next;
        const size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string key = lower(line.substr(0, colon));
        std::string value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.erase(0, 1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r'))
            value.pop_back();
        if (key == "location")
            headers.location = value;
        else if (key == "transfer-encoding")
            headers.transfer_encoding = lower(value);
        else if (key == "content-type")
            headers.content_type = value;
        else if (key == "content-encoding")
            headers.content_encoding = lower(value);
        else if (key == "content-length")
            headers.content_length = atoll(value.c_str());
    }
    return headers;
}

int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// Decodes Transfer-Encoding: chunked. *complete says whether the final 0-size chunk was seen.
std::string dechunk(const std::string &in, bool *complete)
{
    std::string out;
    size_t pos = 0;
    *complete = false;
    while (pos < in.size()) {
        size_t size = 0;
        while (pos < in.size() && hex_value(in[pos]) >= 0 && size < 0x10000000u)
            size = size * 16 + static_cast<size_t>(hex_value(in[pos++]));
        while (pos < in.size() && in[pos] != '\n')
            pos++;
        pos++;
        if (size == 0) {
            *complete = true;
            break;
        }
        if (pos >= in.size())
            break;
        const size_t available = in.size() - pos;
        const size_t take = size < available ? size : available;
        out.append(in, pos, take);
        if (take < size)
            break;
        pos += size;
        if (pos < in.size() && in[pos] == '\r')
            pos++;
        if (pos < in.size() && in[pos] == '\n')
            pos++;
    }
    return out;
}

std::string resolve_location(const ParsedUrl &base, const std::string &location)
{
    if (location.compare(0, 7, "http://") == 0 || location.compare(0, 8, "https://") == 0)
        return location;
    const std::string scheme = base.https ? "https:" : "http:";
    if (location.compare(0, 2, "//") == 0)
        return scheme + location;
    std::string host_port = base.host;
    if (base.port != (base.https ? "443" : "80"))
        host_port += ":" + base.port;
    if (!location.empty() && location[0] == '/')
        return scheme + "//" + host_port + location;
    const size_t slash = base.path.rfind('/');
    return scheme + "//" + host_port + base.path.substr(0, slash + 1) + location;
}

// ------------------------------------------------------------------ TLS (set up once, on the first https:// address)

struct Tls {
    bool tried = false;
    bool ok = false;
    std::string error;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt roots;
    mbedtls_ssl_config conf;
    mbedtls_ssl_config conf_lenient; // used ONLY for a host the person chose to accept
    bool lenient_ok = false;
};

std::mutex g_accept_mutex;
std::vector<std::string> g_accepted_hosts;
bool g_request_insecure = false;

struct CertFailure {
    bool valid = false;
    std::string host;
    uint32_t flags = 0;
} g_cert_fail;

bool host_is_accepted(const std::string &host)
{
    std::lock_guard<std::mutex> lock(g_accept_mutex);
    const std::string key = lower(host);
    for (const std::string &accepted : g_accepted_hosts) {
        if (accepted == key)
            return true;
    }
    return false;
}

void note_cert_failure(const std::string &host, uint32_t flags)
{
    g_cert_fail.valid = true;
    g_cert_fail.host = host;
    g_cert_fail.flags = flags;
}

std::string cert_reason_text(uint32_t flags)
{
    std::string reasons;
    if (flags & MBEDTLS_X509_BADCERT_EXPIRED)
        reasons += "The certificate has expired (or this console's clock is wrong). ";
    if (flags & MBEDTLS_X509_BADCERT_FUTURE)
        reasons += "The certificate is not valid yet (or this console's clock is wrong). ";
    if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH)
        reasons += "The certificate is for a different website name. ";
    if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
        reasons += "It was not issued by an authority this browser trusts (a self-signed or unknown certificate). ";
    if (flags & MBEDTLS_X509_BADCERT_REVOKED)
        reasons += "The certificate has been revoked. ";
    if (reasons.empty())
        reasons = "The certificate has a problem.";
    return reasons;
}

void fill_cert_failure(HttpResult &result, const std::string &host)
{
    if (g_cert_fail.valid && g_cert_fail.host == host) {
        result.cert_error = true;
        result.cert_host = host;
        result.cert_flags = g_cert_fail.flags;
        result.cert_reason = cert_reason_text(g_cert_fail.flags);
    }
    g_cert_fail.valid = false;
}

Tls &tls()
{
    static Tls instance;
    return instance;
}

bool tls_init(std::string &error)
{
    Tls &t = tls();
    if (t.tried) {
        error = t.error;
        return t.ok;
    }
    t.tried = true;

    const time_t now = time(nullptr);
    const tm *utc = gmtime(&now);
    if (utc != nullptr) {
        xsdk_log_write("tls: the console's clock reads %04d-%02d-%02d %02d:%02d:%02d UTC (certificates are checked "
                       "against it)", utc->tm_year + 1900, utc->tm_mon + 1, utc->tm_mday, utc->tm_hour, utc->tm_min,
                       utc->tm_sec);
    }

    mbedtls_entropy_init(&t.entropy);
    mbedtls_ctr_drbg_init(&t.drbg);
    mbedtls_x509_crt_init(&t.roots);
    mbedtls_ssl_config_init(&t.conf);
    mbedtls_ssl_config_init(&t.conf_lenient);

    if (psa_crypto_init() != PSA_SUCCESS) {
        t.error = "Could not start the security library (psa_crypto_init failed).";
    } else if (mbedtls_ctr_drbg_seed(&t.drbg, mbedtls_entropy_func, &t.entropy,
                                     reinterpret_cast<const unsigned char *>("xbrowser"), 8) != 0) {
        t.error = "Could not seed the random number generator.";
    } else {
        const int parsed = mbedtls_x509_crt_parse_file(&t.roots, kCaBundle);
        if (parsed < 0) {
            t.error = std::string("Could not read the trusted certificate list (") + kCaBundle +
                      "). It must be in the same folder as the browser.";
        } else {
            if (parsed > 0)
                xsdk_log_write("tls: %d certificates in %s could not be parsed and were skipped", parsed, kCaBundle);
            if (mbedtls_ssl_config_defaults(&t.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                            MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
                t.error = "Could not configure TLS.";
            } else {
                mbedtls_ssl_conf_authmode(&t.conf, MBEDTLS_SSL_VERIFY_REQUIRED); // never optional, never skipped
                mbedtls_ssl_conf_ca_chain(&t.conf, &t.roots, nullptr);
                mbedtls_ssl_conf_rng(&t.conf, mbedtls_ctr_drbg_random, &t.drbg);
                mbedtls_ssl_conf_read_timeout(&t.conf, kTimeoutSeconds * 1000);
                mbedtls_ssl_conf_min_tls_version(&t.conf, MBEDTLS_SSL_VERSION_TLS1_2);
                mbedtls_ssl_conf_max_tls_version(&t.conf, MBEDTLS_SSL_VERSION_TLS1_2);
                // The second configuration: the handshake goes on even when the certificate is bad, but the
                // problems are still recorded. It is only ever used for a host the person accepted.
                if (mbedtls_ssl_config_defaults(&t.conf_lenient, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                                MBEDTLS_SSL_PRESET_DEFAULT) == 0) {
                    mbedtls_ssl_conf_authmode(&t.conf_lenient, MBEDTLS_SSL_VERIFY_OPTIONAL);
                    mbedtls_ssl_conf_ca_chain(&t.conf_lenient, &t.roots, nullptr);
                    mbedtls_ssl_conf_rng(&t.conf_lenient, mbedtls_ctr_drbg_random, &t.drbg);
                    mbedtls_ssl_conf_read_timeout(&t.conf_lenient, kTimeoutSeconds * 1000);
                    mbedtls_ssl_conf_min_tls_version(&t.conf_lenient, MBEDTLS_SSL_VERSION_TLS1_2);
                    mbedtls_ssl_conf_max_tls_version(&t.conf_lenient, MBEDTLS_SSL_VERSION_TLS1_2);
                    t.lenient_ok = true;
                }
                t.ok = true;
                xsdk_log_write("tls: ready, certificate verification is REQUIRED");
            }
        }
    }
    error = t.error;
    return t.ok;
}

std::string describe_handshake_failure(int ret, uint32_t flags, const std::string &host)
{
    char text[256];
    if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
        std::string message = "The security certificate of " + host + " could not be trusted, so the page was not "
                              "loaded.";
        if (flags & MBEDTLS_X509_BADCERT_EXPIRED)
            message += " The certificate has expired (or this console's clock is wrong).";
        if (flags & MBEDTLS_X509_BADCERT_FUTURE)
            message += " The certificate is not valid yet (or this console's clock is wrong).";
        if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH)
            message += " The certificate is for a different website name.";
        if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
            message += " The certificate was not issued by an authority this browser trusts.";
        return message;
    }
    if (ret == MBEDTLS_ERR_SSL_TIMEOUT)
        return "The secure connection to " + host + " timed out before the server finished the handshake.";
    if (ret == MBEDTLS_ERR_SSL_TIMEOUT)
        return "The secure connection to " + host + " timed out before the server finished the handshake.";
    mbedtls_strerror(ret, text, sizeof text);
    char code[32];
    snprintf(code, sizeof code, "-0x%04X", static_cast<unsigned>(-ret));
    return "The secure connection to " + host + " failed (" + code + ": " + text + ").";
}

// ------------------------------------------------------------------ one connection, plain or TLS

class Connection {
public:
    Connection()
    {
        mbedtls_net_init(&net_);
        mbedtls_ssl_init(&ssl_);
    }
    ~Connection()
    {
        if (tls_ && handshook_)
            (void)mbedtls_ssl_close_notify(&ssl_);
        mbedtls_ssl_free(&ssl_);
        mbedtls_net_free(&net_);
        if (fd_ >= 0)
            close(fd_);
    }
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    bool open(const ParsedUrl &url, std::string &error)
    {
        return url.https ? open_tls(url, error) : open_plain(url, error);
    }

    bool insecure() const { return insecure_; }

    bool send_all(const std::string &data, std::string &error)
    {
        size_t sent = 0;
        while (sent < data.size()) {
            int n;
            if (tls_) {
                n = mbedtls_ssl_write(&ssl_, reinterpret_cast<const unsigned char *>(data.data()) + sent,
                                      data.size() - sent);
                if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
                    continue;
            } else {
                n = static_cast<int>(send(fd_, data.data() + sent, data.size() - sent, 0));
            }
            if (n <= 0) {
                error = "Sending the request failed (code " + num(n) + ", errno " + num(errno) + ").";
                return false;
            }
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    // >0 bytes read, 0 the server finished, <0 an error or timeout.
    int receive(char *buffer, size_t size)
    {
        if (!tls_)
            return static_cast<int>(recv(fd_, buffer, size, 0));
        int ret;
        do {
            ret = mbedtls_ssl_read(&ssl_, reinterpret_cast<unsigned char *>(buffer), size);
        } while (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE);
        if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            return 0;
        return ret;
    }

private:
    bool open_plain(const ParsedUrl &url, std::string &error)
    {
        addrinfo hints;
        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *found = nullptr;
        const int dns = getaddrinfo(url.host.c_str(), url.port.c_str(), &hints, &found);
        if (dns != 0 || found == nullptr) {
            error = "Could not find the server \"" + url.host + "\" (DNS error " + num(dns) + ").";
            return false;
        }
        fd_ = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
        if (fd_ < 0) {
            error = "Could not create a network socket (errno " + num(errno) + ").";
            freeaddrinfo(found);
            return false;
        }
        timeval timeout;
        timeout.tv_sec = kTimeoutSeconds;
        timeout.tv_usec = 0;
        (void)setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        (void)setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
        if (connect(fd_, found->ai_addr, found->ai_addrlen) != 0) {
            error = "Could not connect to " + url.host + " (errno " + num(errno) + ").";
            freeaddrinfo(found);
            return false;
        }
        freeaddrinfo(found);
        return true;
    }

    bool open_tls(const ParsedUrl &url, std::string &error)
    {
        if (!tls_init(error))
            return false;
        tls_ = true;
        mbedtls_ssl_conf_read_timeout(&tls().conf, static_cast<uint32_t>(kTimeoutSeconds) * 1000u);
        mbedtls_ssl_conf_read_timeout(&tls().conf_lenient, static_cast<uint32_t>(kTimeoutSeconds) * 1000u);
        int ret = mbedtls_net_connect(&net_, url.host.c_str(), url.port.c_str(), MBEDTLS_NET_PROTO_TCP);
        if (ret != 0) {
            if (ret == MBEDTLS_ERR_NET_UNKNOWN_HOST)
                error = "Could not find the server \"" + url.host + "\" (DNS lookup failed).";
            else
                error = "Could not connect to " + url.host + " (code " + num(ret) + ").";
            return false;
        }
        const bool lenient = tls().lenient_ok && host_is_accepted(url.host);
        if (lenient)
            xsdk_log_write("tls: %s was accepted by the person: certificate problems will NOT stop this connection",
                           url.host.c_str());
        ret = mbedtls_ssl_setup(&ssl_, lenient ? &tls().conf_lenient : &tls().conf);
        if (ret == 0)
            ret = mbedtls_ssl_set_hostname(&ssl_, url.host.c_str()); // the certificate must match this name
        if (ret != 0) {
            error = describe_handshake_failure(ret, 0, url.host);
            return false;
        }
        mbedtls_ssl_set_bio(&ssl_, &net_, mbedtls_net_send, nullptr, mbedtls_net_recv_timeout);
        do {
            ret = mbedtls_ssl_handshake(&ssl_);
        } while (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE);
        if (ret != 0) {
            const uint32_t flags = mbedtls_ssl_get_verify_result(&ssl_);
            error = describe_handshake_failure(ret, flags, url.host);
            if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED)
                note_cert_failure(url.host, flags);
            xsdk_log_write("tls: handshake with %s FAILED (ret -0x%04X, verify flags 0x%08X)", url.host.c_str(),
                           static_cast<unsigned>(-ret), static_cast<unsigned>(flags));
            return false;
        }
        handshook_ = true;
        const uint32_t verify_flags = mbedtls_ssl_get_verify_result(&ssl_);
        if (verify_flags != 0) {
            insecure_ = true;
            xsdk_log_write("tls: WARNING %s: certificate NOT trusted (flags 0x%08X, %s); continuing because the "
                           "person chose to",
                           url.host.c_str(), static_cast<unsigned>(verify_flags), cert_reason_text(verify_flags).c_str());
        } else {
            xsdk_log_write("tls: %s with %s, %s, certificate verified", mbedtls_ssl_get_version(&ssl_),
                           url.host.c_str(), mbedtls_ssl_get_ciphersuite(&ssl_));
        }
        return true;
    }

    bool tls_ = false;
    bool handshook_ = false;
    bool insecure_ = false;
    int fd_ = -1;
    mbedtls_net_context net_;
    mbedtls_ssl_context ssl_;
};

// One request and response, no redirects. raw gets everything the server sent.
// 0 = no limit. Set by http_get_limited around one request; the worker thread runs requests one at a time.
size_t g_body_limit = 0;

bool request_once(const ParsedUrl &url, std::string &raw, std::string &error)
{
    if (!network_ready(error))
        return false;

    g_cert_fail.valid = false;
    g_request_insecure = false;
    Connection connection;
    if (!connection.open(url, error))
        return false;
    g_request_insecure = connection.insecure();

    const std::string default_port = url.https ? "443" : "80";
    std::string host_header = url.host;
    if (url.port != default_port)
        host_header += ":" + url.port;
    const std::string request = "GET " + url.path + " HTTP/1.1\r\n"
                                "Host: " + host_header + "\r\n"
                                "User-Agent: " + current_ua() + "\r\n"
                                "Accept: text/html,*/*;q=0.8\r\n"
                                "Accept-Encoding: identity\r\n"
                                "Connection: close\r\n\r\n";
    if (!connection.send_all(request, error))
        return false;

    static char buffer[8192];
    while (raw.size() < kMaxResponseBytes) {
        const int got = connection.receive(buffer, sizeof buffer);
        if (got < 0) {
            if (raw.empty()) {
                error = "The server did not answer in time (code " + num(got) + ").";
                return false;
            }
            xsdk_log_write("http: read ended with code %d after %u bytes", got, static_cast<unsigned>(raw.size()));
            break; // a timeout or an unannounced close after some data: the completeness check below decides
        }
        if (got == 0)
            break;
        raw.append(buffer, static_cast<size_t>(got));
        if (g_body_limit != 0) {
            const size_t he = raw.find("\r\n\r\n");
            if (he != std::string::npos) {
                const Headers lim = parse_headers(raw.substr(0, he));
                const bool big_len = lim.content_length > static_cast<long long>(g_body_limit);
                const bool big_run = raw.size() - (he + 4) > g_body_limit;
                if (big_len || big_run) {
                    error = "The file is too large to load (over " + num(static_cast<long>(g_body_limit / 1024)) +
                            " KB).";
                    xsdk_log_write("http: download stopped early, over %u KB", static_cast<unsigned>(g_body_limit / 1024));
                    return false;
                }
            }
        }
    }
    if (raw.empty()) {
        error = "The server sent nothing back.";
        return false;
    }
    return true;
}

} // namespace

HttpResult http_get(const std::string &start_url)
{
    HttpResult result;
    std::string url = start_url;
    for (int hop = 0; hop <= kMaxRedirects; hop++) {
        const ParsedUrl parsed = parse_url(url);
        result.final_url = url;
        if (!parsed.ok) {
            result.error = "That does not look like a web address: " + url;
            return result;
        }
        std::string raw;
        std::string error;
        xsdk_log_write("http: GET %s", url.c_str());
        if (!request_once(parsed, raw, error)) {
            result.error = error;
            fill_cert_failure(result, parsed.host);
            return result;
        }
        result.bytes_received += raw.size();
        const size_t head_end = raw.find("\r\n\r\n");
        if (head_end == std::string::npos) {
            result.error = "The server's reply was not valid HTTP.";
            return result;
        }
        const Headers headers = parse_headers(raw.substr(0, head_end));
        const std::string raw_body = raw.substr(head_end + 4);
        const int status = headers.status;
        xsdk_log_write("http: status %d, %u bytes", status, static_cast<unsigned>(raw.size()));

        const bool is_redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (is_redirect && !headers.location.empty()) {
            url = resolve_location(parsed, headers.location);
            xsdk_log_write("http: redirect to %s", url.c_str());
            continue;
        }
        if (!headers.content_encoding.empty() && headers.content_encoding != "identity") {
            result.error = "The server compressed the page (" + headers.content_encoding +
                           "), which is not supported yet.";
            return result;
        }
        const bool chunked = headers.transfer_encoding.find("chunked") != std::string::npos;
        bool complete = true;
        if (chunked) {
            result.body = dechunk(raw_body, &complete);
        } else {
            result.body = raw_body;
            if (headers.content_length >= 0 && static_cast<long long>(raw_body.size()) < headers.content_length)
                complete = false;
        }
        if (!complete && raw.size() < kMaxResponseBytes) {
            result.error = "The connection ended before the whole page arrived.";
            return result;
        }
        result.ok = true;
        result.status = status;
        result.content_type = headers.content_type;
        result.insecure = g_request_insecure;
        return result;
    }
    result.error = "Too many redirects.";
    return result;
}

void http_allow_insecure_host(const std::string &host)
{
    std::lock_guard<std::mutex> lock(g_accept_mutex);
    const std::string key = lower(host);
    for (const std::string &accepted : g_accepted_hosts) {
        if (accepted == key)
            return;
    }
    g_accepted_hosts.push_back(key);
}

void http_forget_insecure_hosts()
{
    std::lock_guard<std::mutex> lock(g_accept_mutex);
    g_accepted_hosts.clear();
}

// ---------------------------------------------------------------- streaming reader (for video)
#include <cstdlib>
#include <memory>

struct HttpStream {
    std::unique_ptr<Connection> conn;
    std::string pending;
    size_t ppos = 0;
    bool chunked = false;
    long long chunk_left = 0;
    long long remaining = -1;
    bool done = false;

    int raw(char *buf, int n)
    {
        if (ppos < pending.size()) {
            size_t k = pending.size() - ppos;
            if (k > static_cast<size_t>(n))
                k = static_cast<size_t>(n);
            memcpy(buf, pending.data() + ppos, k);
            ppos += k;
            return static_cast<int>(k);
        }
        return conn->receive(buf, static_cast<size_t>(n));
    }
    bool line(std::string &out)
    {
        out.clear();
        char c;
        for (;;) {
            const int g = raw(&c, 1);
            if (g <= 0)
                return false;
            if (c == '\n')
                return true;
            if (c != '\r')
                out += c;
            if (out.size() > 64)
                return false;
        }
    }
};

HttpStream *http_stream_open(const std::string &start_url, std::string &error, std::string *content_type)
{
    std::string url = start_url;
    for (int hop = 0; hop <= kMaxRedirects; hop++) {
        const ParsedUrl parsed = parse_url(url);
        if (!parsed.ok) {
            error = "That does not look like a web address: " + url;
            return nullptr;
        }
        if (!network_ready(error))
            return nullptr;
        std::unique_ptr<Connection> conn(new Connection());
        if (!conn->open(parsed, error))
            return nullptr;

        const std::string default_port = parsed.https ? "443" : "80";
        std::string host_header = parsed.host;
        if (parsed.port != default_port)
            host_header += ":" + parsed.port;
        const std::string request = "GET " + parsed.path + " HTTP/1.1\r\n"
                                    "Host: " + host_header + "\r\n"
                                    "User-Agent: " + current_ua() + "\r\n"
                                    "Accept: */*\r\n"
                                    "Accept-Encoding: identity\r\n"
                                    "Connection: close\r\n\r\n";
        if (!conn->send_all(request, error))
            return nullptr;

        std::string raw;
        char buf[2048];
        size_t head_end = std::string::npos;
        while (head_end == std::string::npos && raw.size() < 16384) {
            const int got = conn->receive(buf, sizeof buf);
            if (got <= 0) {
                error = "The server closed the connection before sending headers.";
                return nullptr;
            }
            raw.append(buf, static_cast<size_t>(got));
            head_end = raw.find("\r\n\r\n");
        }
        if (head_end == std::string::npos) {
            error = "The server's reply was not valid HTTP.";
            return nullptr;
        }
        const Headers headers = parse_headers(raw.substr(0, head_end));
        const int status = headers.status;
        const bool is_redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (is_redirect && !headers.location.empty()) {
            url = resolve_location(parsed, headers.location);
            xsdk_log_write("http-stream: redirect to %s", url.c_str());
            continue;
        }
        if (status != 200 && status != 206) {
            error = "The server answered with status " + num(status) + ".";
            return nullptr;
        }
        if (!headers.content_encoding.empty() && headers.content_encoding != "identity") {
            error = "The video is compressed (" + headers.content_encoding + "), which is not supported.";
            return nullptr;
        }
        HttpStream *s = new HttpStream();
        s->conn = std::move(conn);
        s->pending = raw.substr(head_end + 4);
        s->chunked = headers.transfer_encoding.find("chunked") != std::string::npos;
        s->remaining = s->chunked ? -1 : headers.content_length;
        if (content_type)
            *content_type = headers.content_type;
        xsdk_log_write("http-stream: open %s status %d type %s", url.c_str(), status, headers.content_type.c_str());
        return s;
    }
    error = "Too many redirects.";
    return nullptr;
}

int http_stream_read(HttpStream *s, uint8_t *out, int n)
{
    if (s == nullptr || s->done)
        return 0;
    char *buf = reinterpret_cast<char *>(out);
    if (s->chunked) {
        if (s->chunk_left == 0) {
            std::string l;
            if (!s->line(l)) {
                s->done = true;
                return -1;
            }
            const long v = strtol(l.c_str(), nullptr, 16);
            if (v <= 0) {
                s->done = true;
                return 0;
            }
            s->chunk_left = v;
        }
        if (n > s->chunk_left)
            n = static_cast<int>(s->chunk_left);
        const int g = s->raw(buf, n);
        if (g <= 0) {
            s->done = true;
            return -1;
        }
        s->chunk_left -= g;
        if (s->chunk_left == 0) {
            std::string l;
            s->line(l);
        }
        return g;
    }
    if (s->remaining >= 0) {
        if (s->remaining == 0) {
            s->done = true;
            return 0;
        }
        if (n > s->remaining)
            n = static_cast<int>(s->remaining);
    }
    const int g = s->raw(buf, n);
    if (g <= 0) {
        s->done = true;
        if (g == 0 && s->remaining > 0)
            return -1;
        return g < 0 ? -1 : 0;
    }
    if (s->remaining >= 0)
        s->remaining -= g;
    return g;
}

void http_stream_close(HttpStream *s) { delete s; }

// ---------------------------------------------------------------- streaming reader that can start at any byte
HttpStream *http_stream_open_at(const std::string &start_url, long long offset, std::string &error,
                                long long *total, std::string *final_url)
{
    std::string url = start_url;
    for (int hop = 0; hop <= kMaxRedirects; hop++) {
        const ParsedUrl parsed = parse_url(url);
        if (!parsed.ok) {
            error = "That does not look like a web address: " + url;
            return nullptr;
        }
        if (!network_ready(error))
            return nullptr;
        std::unique_ptr<Connection> conn(new Connection());
        if (!conn->open(parsed, error))
            return nullptr;

        const std::string default_port = parsed.https ? "443" : "80";
        std::string host_header = parsed.host;
        if (parsed.port != default_port)
            host_header += ":" + parsed.port;
        std::string request = "GET " + parsed.path + " HTTP/1.1\r\n"
                              "Host: " + host_header + "\r\n"
                              "User-Agent: " + current_ua() + "\r\n"
                              "Accept: */*\r\n"
                              "Accept-Encoding: identity\r\n";
        if (offset > 0)
            request += "Range: bytes=" + std::to_string(offset) + "-\r\n";
        request += "Connection: close\r\n\r\n";
        if (!conn->send_all(request, error))
            return nullptr;

        std::string raw;
        char buf[2048];
        size_t head_end = std::string::npos;
        while (head_end == std::string::npos && raw.size() < 16384) {
            const int got = conn->receive(buf, sizeof buf);
            if (got <= 0) {
                error = "The server closed the connection before sending headers.";
                return nullptr;
            }
            raw.append(buf, static_cast<size_t>(got));
            head_end = raw.find("\r\n\r\n");
        }
        if (head_end == std::string::npos) {
            error = "The server's reply was not valid HTTP.";
            return nullptr;
        }
        const std::string head = raw.substr(0, head_end);
        const Headers headers = parse_headers(head);
        const int status = headers.status;
        const bool is_redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (is_redirect && !headers.location.empty()) {
            url = resolve_location(parsed, headers.location);
            continue;
        }
        if (status != 200 && status != 206) {
            error = "The server answered with status " + num(status) + ".";
            return nullptr;
        }
        if (offset > 0 && status != 206) {
            error = "This server does not allow jumping around in the video.";
            return nullptr;
        }
        long long whole = -1;
        if (status == 206) {
            const std::string low = lower(head);
            const size_t cr = low.find("content-range:");
            if (cr != std::string::npos) {
                const size_t slash = low.find('/', cr);
                if (slash != std::string::npos)
                    whole = atoll(low.c_str() + slash + 1);
            }
        } else {
            whole = headers.content_length;
        }
        if (total && whole > 0)
            *total = whole;
        if (final_url)
            *final_url = url;
        HttpStream *s = new HttpStream();
        s->conn = std::move(conn);
        s->pending = raw.substr(head_end + 4);
        s->chunked = headers.transfer_encoding.find("chunked") != std::string::npos;
        s->remaining = s->chunked ? -1 : headers.content_length;
        xsdk_log_write("http-stream: open at %lld of %lld, status %d", offset, whole, status);
        return s;
    }
    error = "Too many redirects.";
    return nullptr;
}

// Like http_get, but gives up (and closes the connection) once the body is known to exceed max_body_bytes.
HttpResult http_get_limited(const std::string &url, size_t max_body_bytes)
{
    g_body_limit = max_body_bytes;
    HttpResult r = http_get(url);
    g_body_limit = 0;
    return r;
}

void http_set_user_agent(const std::string &ua)
{
    std::lock_guard<std::mutex> lock(g_ua_mutex);
    g_ua_value = ua;
}

void http_set_timeout_seconds(int seconds)
{
    if (seconds >= 3 && seconds <= 120)
        g_timeout_seconds = seconds;
}
