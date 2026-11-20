import sys

path = "http.cpp"
src = open(path, encoding="utf-8").read().replace("\r\n", "\n")
edits = []


def edit(old, new):
    edits.append((old, new))


edit(r'''#include <ctime>
#include <string>

#include <netdb.h>''', r'''#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include <netdb.h>''')

edit(r'''    mbedtls_ssl_config_init(&t.conf);''', r'''    mbedtls_ssl_config_init(&t.conf);
    mbedtls_ssl_config_init(&t.conf_lenient);''')

edit(r'''    mbedtls_ssl_config conf;
};''', r'''    mbedtls_ssl_config conf;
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
}''')

edit(r'''                mbedtls_ssl_conf_max_tls_version(&t.conf, MBEDTLS_SSL_VERSION_TLS1_2);
                t.ok = true;''', r'''                mbedtls_ssl_conf_max_tls_version(&t.conf, MBEDTLS_SSL_VERSION_TLS1_2);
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
                t.ok = true;''')

edit(r'''    bool send_all(const std::string &data, std::string &error)''', r'''    bool insecure() const { return insecure_; }

    bool send_all(const std::string &data, std::string &error)''')

edit(r'''    bool handshook_ = false;
    int fd_ = -1;''', r'''    bool handshook_ = false;
    bool insecure_ = false;
    int fd_ = -1;''')

edit(r'''        ret = mbedtls_ssl_setup(&ssl_, &tls().conf);''', r'''        const bool lenient = tls().lenient_ok && host_is_accepted(url.host);
        if (lenient)
            xsdk_log_write("tls: %s was accepted by the person: certificate problems will NOT stop this connection",
                           url.host.c_str());
        ret = mbedtls_ssl_setup(&ssl_, lenient ? &tls().conf_lenient : &tls().conf);''')

edit(r'''            error = describe_handshake_failure(ret, flags, url.host);''', r'''            error = describe_handshake_failure(ret, flags, url.host);
            if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED)
                note_cert_failure(url.host, flags);''')

edit(r'''        xsdk_log_write("tls: %s with %s, %s, certificate verified", mbedtls_ssl_get_version(&ssl_), url.host.c_str(),
                       mbedtls_ssl_get_ciphersuite(&ssl_));''', r'''        const uint32_t verify_flags = mbedtls_ssl_get_verify_result(&ssl_);
        if (verify_flags != 0) {
            insecure_ = true;
            xsdk_log_write("tls: WARNING %s: certificate NOT trusted (flags 0x%08X, %s); continuing because the "
                           "person chose to",
                           url.host.c_str(), static_cast<unsigned>(verify_flags), cert_reason_text(verify_flags).c_str());
        } else {
            xsdk_log_write("tls: %s with %s, %s, certificate verified", mbedtls_ssl_get_version(&ssl_),
                           url.host.c_str(), mbedtls_ssl_get_ciphersuite(&ssl_));
        }''')

edit(r'''    Connection connection;
    if (!connection.open(url, error))
        return false;''', r'''    g_cert_fail.valid = false;
    g_request_insecure = false;
    Connection connection;
    if (!connection.open(url, error))
        return false;
    g_request_insecure = connection.insecure();''')

edit(r'''        if (!request_once(parsed, raw, error)) {
            result.error = error;
            return result;
        }''', r'''        if (!request_once(parsed, raw, error)) {
            result.error = error;
            fill_cert_failure(result, parsed.host);
            return result;
        }''')

edit(r'''        result.ok = true;
        result.status = status;
        result.content_type = headers.content_type;
        return result;''', r'''        result.ok = true;
        result.status = status;
        result.content_type = headers.content_type;
        result.insecure = g_request_insecure;
        return result;''')

bad = 0
for i, (old, new) in enumerate(edits, 1):
    n = src.count(old)
    if n != 1:
        print("edit %d: expected exactly 1 match, found %d: %r" % (i, n, old.splitlines()[0][:70]))
        bad += 1
if bad:
    print("Nothing was changed.")
    sys.exit(1)
for old, new in edits:
    src = src.replace(old, new, 1)
src += r'''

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
'''
open(path, "w", encoding="utf-8", newline="\n").write(src)
print("http.cpp patched in %d places" % len(edits))