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

// "Continue anyway": certificate problems for this host are tolerated until the browser is closed. Never saved.
void http_allow_insecure_host(const std::string &host);
void http_forget_insecure_hosts();