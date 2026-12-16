// A small real HTTP/1.1 and HTTPS client over xsdk's sockets: DNS, TCP, TLS 1.2 (Mbed TLS) with certificate and
// hostname verification, redirects, chunked decoding.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

struct HttpResult {
    bool ok = false;               // true when a response arrived (any status, including 404)
    int status = 0;                // HTTP status code
    std::string error;             // human-readable reason when ok is false
    std::string final_url;         // the address after any redirects
    std::string content_type;      // the Content-Type header, if any
    std::string body;              // the decoded body
    size_t bytes_received = 0;     // bytes read from the network, headers included
    // Set when ok is false because a certificate was refused:
    bool cert_error = false;
    std::string cert_host;
    std::string cert_reason;       // plain-language list of what was wrong
    uint32_t cert_flags = 0;
    // True when the page came over a connection whose certificate problems the person chose to accept.
    bool insecure = false;
};

HttpResult http_get(const std::string &url);
void http_set_user_agent(const std::string &ua);
void http_set_timeout_seconds(int seconds);

// "Continue anyway": certificate problems for this host are tolerated until the browser is closed. Never saved.
void http_allow_insecure_host(const std::string &host);
void http_forget_insecure_hosts();
// Streaming download for video: headers first, then the body in pieces of any size.
struct HttpStream;
HttpStream *http_stream_open(const std::string &url, std::string &error, std::string *content_type = nullptr);
int http_stream_read(HttpStream *s, uint8_t *out, int n); // >0 bytes, 0 = end, <0 = error
void http_stream_close(HttpStream *s);

// Like http_stream_open but starts at a byte offset (HTTP Range). total gets the whole file size if known.
HttpStream *http_stream_open_at(const std::string &url, long long offset, std::string &error,
                                long long *total, std::string *final_url);

// http_get that stops early when the body is bigger than max_body_bytes (used for pictures).
HttpResult http_get_limited(const std::string &url, size_t max_body_bytes);
