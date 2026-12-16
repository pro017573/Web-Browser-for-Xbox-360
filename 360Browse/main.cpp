// Xbox Browser, stage B: pictures. On top of stage A (cursor, links, on-screen keyboard, address/search, history and
// a background network thread), pictures are downloaded and decoded on the network thread and drawn as GPU textures.
// Left stick = cursor, A = click, right stick / D-pad up-down / LT / RT = scroll, B = stop or back, X = reload,
// Y = type an address or search, LB / RB = back / forward, Start = home, Back = exit. Log: game:\xbrowser.log

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_impl_xsdk.h"
#include "litehtml.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/texture.h"
#include "xsdk/xam.h"
#include <ctime>

#include "http.h"
#include "media.h"
#include "js.h"
#include <map>
#include "settings.h"
#include "imgdec.h"

// Kernel call bound by tools in xsdk/imports/imports.txt (xam.xex ordinal 0x193).
extern "C" uint32_t XamInputGetKeystroke(uint32_t user_index, uint32_t flags, void *keystroke);

namespace {

constexpr const char *kHomeUrl = "https://duckduckgo.com/";
constexpr const char *kSearchUrl = "https://html.duckduckgo.com/html/?q="; // change this to use another engine

constexpr float kBar = 72.0f;
constexpr float kFooter = 40.0f;
constexpr float kScrollBar = 14.0f;
constexpr uint32_t kSplashMs = 2000;
constexpr uint32_t kBeginTimeoutMs = 5000;
constexpr uint32_t kClearArgb = 0xFF101418;
constexpr float kDeadzone = 0.24f;
constexpr float kCursorSpeed = 1100.0f; // pixels per second at full stick
constexpr float kScrollSpeed = 2200.0f; // pixels per second at full stick
constexpr size_t kCacheMaxBody = 3u * 1024u * 1024u;
constexpr size_t kCacheEntries = 6;
constexpr size_t kMaxEditChars = 512;

constexpr size_t kTextureBudget = 64u * 1024u * 1024u; // GPU memory for pictures
constexpr int kMaxImagesPerPage = 80;
constexpr int kUploadsPerFrame = 3;
constexpr size_t kUploadBytesPerFrame = 8u * 1024u * 1024u;

// The Xbox 360 controller's button bits (XInput's values). These asserts stop the build if xsdk uses different ones.
constexpr uint32_t BTN_UP = 0x0001, BTN_DOWN = 0x0002, BTN_LEFT = 0x0004, BTN_RIGHT = 0x0008, BTN_START = 0x0010,
                   BTN_LB = 0x0100, BTN_RB = 0x0200, BTN_A = 0x1000, BTN_B = 0x2000, BTN_X = 0x4000, BTN_Y = 0x8000;
static_assert(INPUT_GAMEPAD_A == 0x1000, "xsdk's button bits differ from XInput's: tell me");
static_assert(INPUT_GAMEPAD_BACK == 0x0020, "xsdk's button bits differ from XInput's: tell me");

// The fence of the last frame the GPU was given, so a texture is only freed once the GPU is done with it.
uint32_t g_last_fence = 0;
bool g_have_fence = false;

litehtml::pixel_t px(float value)
{
    return litehtml::pixel_t(value);
}

double now_seconds()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) * 1e-9;
}

std::string num(long value)
{
    char text[32];
    snprintf(text, sizeof text, "%ld", value);
    return text;
}

float stick(int16_t raw)
{
    const float f = static_cast<float>(raw) / 32768.0f;
    const float a = std::fabs(f);
    if (a < kDeadzone)
        return 0.0f;
    const float scaled = (a - kDeadzone) / (1.0f - kDeadzone);
    return f < 0.0f ? -scaled : scaled;
}

// ------------------------------------------------------------------ text and URL helpers

std::string trim(const std::string &s)
{
    size_t a = 0;
    size_t b = s.size();
    while (a < b && isspace(static_cast<unsigned char>(s[a])))
        a++;
    while (b > a && isspace(static_cast<unsigned char>(s[b - 1])))
        b--;
    return s.substr(a, b - a);
}

std::string lower(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string &s, const char *prefix)
{
    return s.compare(0, strlen(prefix), prefix) == 0;
}

std::string url_encode(const std::string &s)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else if (c == ' ') {
            out += '+';
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// Removes "." and ".." segments from the path part; keeps any ?query or #fragment.
std::string normalize_path(const std::string &in)
{
    const size_t cut = in.find_first_of("?#");
    const std::string path = in.substr(0, cut);
    const std::string rest = cut == std::string::npos ? std::string() : in.substr(cut);
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t next = path.find('/', pos);
        if (next == std::string::npos)
            next = path.size();
        const std::string seg = path.substr(pos, next - pos);
        if (seg == "..") {
            if (!parts.empty())
                parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        pos = next + 1;
    }
    std::string out = "/";
    for (size_t i = 0; i < parts.size(); i++) {
        out += parts[i];
        if (i + 1 < parts.size())
            out += '/';
    }
    if (!path.empty() && path.back() == '/' && !parts.empty())
        out += '/';
    return out + rest;
}

// Turns a link's href into a full address. Returns "" for schemes we don't support (mailto:, javascript:, data:, ...).
std::string resolve_url(const std::string &base, const std::string &rel_in)
{
    const std::string rel = trim(rel_in);
    if (rel.empty())
        return "";
    const std::string low = lower(rel);
    if (starts_with(low, "http://") || starts_with(low, "https://"))
        return rel;
    const size_t colon = rel.find(':');
    const size_t first_sep = rel.find_first_of("/?#");
    if (colon != std::string::npos && (first_sep == std::string::npos || colon < first_sep))
        return "";
    const size_t scheme_end = base.find("://");
    if (scheme_end == std::string::npos)
        return "";
    const std::string scheme = base.substr(0, scheme_end);
    const size_t path_start = base.find('/', scheme_end + 3);
    const std::string origin = path_start == std::string::npos ? base : base.substr(0, path_start);
    std::string base_path = path_start == std::string::npos ? std::string("/") : base.substr(path_start);
    const size_t fragment = base_path.find('#');
    if (fragment != std::string::npos)
        base_path.erase(fragment);
    if (starts_with(rel, "//"))
        return scheme + ":" + rel;
    if (rel[0] == '/')
        return origin + normalize_path(rel);
    const size_t query = base_path.find('?');
    if (rel[0] == '?')
        return origin + (query == std::string::npos ? base_path : base_path.substr(0, query)) + rel;
    if (query != std::string::npos)
        base_path.erase(query);
    const size_t slash = base_path.rfind('/');
    return origin + normalize_path(base_path.substr(0, slash + 1) + rel);
}

// What was typed in the address box: a web address, or else a search.
std::string address_to_url(const std::string &input_raw)
{
    const std::string input = trim(input_raw);
    if (input.empty())
        return "";
    const std::string low = lower(input);
    if (starts_with(low, "http://") || starts_with(low, "https://"))
        return input;
    const bool has_space = input.find(' ') != std::string::npos;
    const bool looks_like_host = !has_space && (input.find('.') != std::string::npos || starts_with(low, "localhost")) &&
                                 input.back() != '.';
    if (looks_like_host)
        return "https://" + input;
    return settings_search_prefix() + url_encode(input);
}

// Where the browser goes at startup and for the Home button.
std::string home_target()
{
    static bool first = true; // the first call is the startup page
    if (first) {
        first = false;
        if (settings_startup_mode() == 1) {
            const std::string last = settings_last_url();
            if (!last.empty())
                return last;
        }
    }
    const std::string custom = settings_home_text();
    if (!custom.empty())
        return address_to_url(custom);
    return settings_home_url();
}

std::string html_escape(const std::string &text)
{
    std::string out;
    for (const char c : text) {
        if (c == '<')
            out += "&lt;";
        else if (c == '>')
            out += "&gt;";
        else if (c == '&')
            out += "&amp;";
        else
            out += c;
    }
    return out;
}

std::string error_page(const std::string &url, const std::string &message)
{
    return "<html><head><title>Error</title></head><body style=\"background:#1b1f24;color:#e8ecf2;"
           "font-family:sans-serif;padding:24px\"><h1>This page could not be loaded</h1><p><b>Address:</b> " +
           html_escape(url) + "</p><p>" + html_escape(message) + "</p></body></html>";
}

std::string html_from_result(const HttpResult &r, const std::string &url)
{
    if (!r.ok)
        return error_page(url, r.error);
    const std::string type = lower(r.content_type);
    if (type.empty() || type.find("text/html") != std::string::npos || type.find("xhtml") != std::string::npos)
        return r.body;
    if (type.find("text/plain") != std::string::npos)
        return "<html><body><pre>" + html_escape(r.body) + "</pre></body></html>";
    return error_page(url, "This kind of file (" + r.content_type + ") cannot be shown yet.");
}

// Downloads and decodes one picture. Runs on the network thread.
DecodedImage fetch_and_decode(const std::string &url)
{
    xsdk_log_write("img: GET %s", url.c_str());
    DecodedImage out;
    const double started = now_seconds();
    const HttpResult r = http_get_limited(url, settings_picture_bytes());
    const unsigned char *b = reinterpret_cast<const unsigned char *>(r.body.data());
    xsdk_log_write("img: reply ok=%d status=%d type=\"%s\" %u bytes in %.0f ms, first bytes %02X %02X %02X %02X, "
                   "final url %s",
                   r.ok ? 1 : 0, r.status, r.content_type.c_str(), static_cast<unsigned>(r.body.size()),
                   (now_seconds() - started) * 1000.0, r.body.size() > 0 ? b[0] : 0, r.body.size() > 1 ? b[1] : 0,
                   r.body.size() > 2 ? b[2] : 0, r.body.size() > 3 ? b[3] : 0, r.final_url.c_str());
    if (!r.ok) {
        out.error = r.error;
        xsdk_log_write("img: failed: %s", r.error.c_str());
        return out;
    }
    if (r.status != 200) {
        out.error = "HTTP " + num(r.status);
        xsdk_log_write("img: failed: HTTP %d", r.status);
        return out;
    }
    out = decode_image(r.body);
    if (out.ok)
        xsdk_log_write("img: decoded %dx%d, kept %ux%u in a %ux%u texture", out.src_w, out.src_h,
                       static_cast<unsigned>(out.pic_w), static_cast<unsigned>(out.pic_h),
                       static_cast<unsigned>(out.tex_w), static_cast<unsigned>(out.tex_h));
    else
        xsdk_log_write("img: could not use it: %s", out.error.c_str());
    return out;
}

// ------------------------------------------------------------------ the network thread
// Only this thread (or the main thread, if no thread could be started) ever calls http_get, so the TLS code never runs
// on two threads at once.

// ---- stylesheets: fetched on the worker thread with the page, read back by litehtml's import_css
struct CssCache {
    std::mutex m;
    std::map<std::string, std::string> sheets;
    void put(const std::string &url, std::string text)
    {
        std::lock_guard<std::mutex> l(m);
        if (sheets.size() > 60)
            sheets.clear();
        sheets[url] = std::move(text);
    }
    bool get(const std::string &url, std::string &out)
    {
        std::lock_guard<std::mutex> l(m);
        auto it = sheets.find(url);
        if (it == sheets.end())
            return false;
        out = it->second;
        return true;
    }
};
// Removes comments and rules this browser cannot use, so big stylesheets cost less to parse.
std::string slim_css(const std::string &in)
{
    std::string s;
    s.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        if (in[i] == '/' && i + 1 < in.size() && in[i + 1] == '*') {
            const size_t e = in.find("*/", i + 2);
            i = e == std::string::npos ? in.size() : e + 2;
            continue;
        }
        if (in[i] == '@') {
            auto starts = [&](const std::string &p) { return in.compare(i, p.size(), p) == 0; };
            bool drop = starts("@font-face") || starts("@keyframes") || starts("@-webkit-keyframes") ||
                        starts("@-moz-keyframes");
            if (!drop && starts("@media")) {
                const size_t b = in.find('{', i);
                if (b != std::string::npos) {
                    const std::string head = in.substr(i, b - i);
                    if (head.find("print") != std::string::npos && head.find("screen") == std::string::npos)
                        drop = true;
                }
            }
            if (drop) {
                const size_t b = in.find('{', i);
                if (b == std::string::npos)
                    break;
                int depth = 0;
                size_t j = b;
                for (; j < in.size(); j++) {
                    if (in[j] == '{')
                        depth++;
                    else if (in[j] == '}' && --depth == 0) {
                        j++;
                        break;
                    }
                }
                i = j;
                continue;
            }
        }
        s += in[i++];
    }
    return s;
}

CssCache g_css;
CssCache g_scripts;

// Ad and tracking scripts are never fetched or run: they are slow, large and need browser features we lack.
bool script_blocked(const std::string &url)
{
    static const char *hosts[] = {"googlesyndication.com", "doubleclick.net", "google.com/recaptcha",
                                  "googletagmanager.com", "google-analytics.com", "googleadservices.com",
                                  "gstatic.com/recaptcha", "adsbygoogle"};
    for (const char *h : hosts)
        if (url.find(h) != std::string::npos)
            return true;
    return false;
}

// JavaScript state, used only on the main thread.
JsEngine *g_js = nullptr;
bool g_js_active = false;
bool g_js_dirty = false;
double g_js_last_build = 0.0;

std::vector<std::string> find_script_srcs(const std::string &html)
{
    std::vector<std::string> out;
    std::string low = html;
    for (char &c : low)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 32);
    size_t pos = 0;
    while (out.size() < 8) {
        const size_t a = low.find("<script", pos);
        if (a == std::string::npos)
            break;
        const size_t b = low.find('>', a);
        if (b == std::string::npos)
            break;
        pos = b + 1;
        const std::string tag = html.substr(a, b - a);
        const std::string ltag = low.substr(a, b - a);
        if (ltag.find("module") != std::string::npos)
            continue;
        const size_t s0 = ltag.find(" src");
        if (s0 == std::string::npos)
            continue;
        size_t eq = ltag.find('=', s0);
        if (eq == std::string::npos)
            continue;
        eq++;
        while (eq < tag.size() && tag[eq] == ' ')
            eq++;
        if (eq >= tag.size())
            continue;
        const char q = tag[eq];
        std::string src;
        if (q == '"' || q == '\'') {
            const size_t e = tag.find(q, eq + 1);
            if (e == std::string::npos)
                continue;
            src = tag.substr(eq + 1, e - eq - 1);
        } else {
            size_t e = eq;
            while (e < tag.size() && tag[e] != ' ')
                e++;
            src = tag.substr(eq, e - eq);
        }
        for (size_t p = src.find("&amp;"); p != std::string::npos; p = src.find("&amp;", p + 1))
            src.replace(p, 5, "&");
        if (!src.empty())
            out.push_back(src);
    }
    return out;
}

std::vector<std::string> find_stylesheet_links(const std::string &html)
{
    std::vector<std::string> out;
    std::string low = html;
    for (size_t i = 0; i < low.size(); i++)
        if (low[i] >= 'A' && low[i] <= 'Z')
            low[i] = static_cast<char>(low[i] + 32);
    size_t pos = 0;
    while (out.size() < 6) {
        const size_t a = low.find("<link", pos);
        if (a == std::string::npos)
            break;
        const size_t b = low.find('>', a);
        if (b == std::string::npos)
            break;
        pos = b + 1;
        const std::string tag = html.substr(a, b - a);
        const std::string ltag = low.substr(a, b - a);
        if (ltag.find("stylesheet") == std::string::npos || ltag.find("media=\"print\"") != std::string::npos)
            continue;
        const size_t h = ltag.find("href");
        if (h == std::string::npos)
            continue;
        size_t eq = ltag.find('=', h);
        if (eq == std::string::npos)
            continue;
        eq++;
        while (eq < tag.size() && tag[eq] == ' ')
            eq++;
        if (eq >= tag.size())
            continue;
        const char q = tag[eq];
        std::string href;
        if (q == '"' || q == '\'') {
            const size_t e = tag.find(q, eq + 1);
            if (e == std::string::npos)
                continue;
            href = tag.substr(eq + 1, e - eq - 1);
        } else {
            size_t e = eq;
            while (e < tag.size() && tag[e] != ' ' && tag[e] != '/')
                e++;
            href = tag.substr(eq, e - eq);
        }
        for (size_t p = href.find("&amp;"); p != std::string::npos; p = href.find("&amp;", p + 1))
            href.replace(p, 5, "&");
        if (!href.empty())
            out.push_back(href);
    }
    return out;
}

struct Job {
    uint64_t id = 0;   // a page job's number
    uint64_t gen = 0;  // a picture job's page generation
    bool image = false;
    std::string url;
};
struct JobDone {
    uint64_t id = 0;
    HttpResult result;
};
struct ImageDone {
    uint64_t gen = 0;
    std::string url;
    DecodedImage image;
};

class Worker {
public:
    bool threaded() const { return threaded_; }

    void start()
    {
        try {
            thread_ = std::thread([this] { run(); });
            threaded_ = true;
            xsdk_log_write("worker: network thread started");
        } catch (const std::exception &e) {
            xsdk_log_write("worker: could not start a thread (%s); pages will load on the main thread", e.what());
        }
    }
    // A page jumps ahead of waiting pictures.
    void submit(uint64_t id, const std::string &url)
    {
        {
            std::lock_guard<std::mutex> lock(m_);
            Job job;
            job.id = id;
            job.url = url;
            jobs_.push_front(std::move(job));
        }
        latest_ = id;
        cv_.notify_one();
    }
    void submit_image(uint64_t gen, const std::string &url)
    {
        {
            std::lock_guard<std::mutex> lock(m_);
            Job job;
            job.image = true;
            job.gen = gen;
            job.url = url;
            jobs_.push_back(std::move(job));
        }
        cv_.notify_one();
    }
    void set_latest(uint64_t id) { latest_ = id; }       // page jobs with a lower id are skipped
    void set_image_gen(uint64_t gen) { image_gen_ = gen; } // picture jobs of an older page are skipped
    bool take(JobDone &out)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (done_.empty())
            return false;
        out = std::move(done_.front());
        done_.pop_front();
        return true;
    }
    bool take_image(ImageDone &out)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (image_done_.empty())
            return false;
        out = std::move(image_done_.front());
        image_done_.pop_front();
        return true;
    }
    // Without a thread: runs the next queued job here, which blocks the screen until it ends.
    void pump_sync()
    {
        Job job;
        {
            std::lock_guard<std::mutex> lock(m_);
            if (jobs_.empty())
                return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        process(job);
    }
    void shutdown()
    {
        {
            std::lock_guard<std::mutex> lock(m_);
            stop_ = true;
        }
        cv_.notify_all();
        if (!threaded_)
            return;
        if (busy_)
            thread_.detach(); // mid-request: don't make the person wait for the network at exit
        else
            thread_.join();
        threaded_ = false;
    }

private:
    void run()
    {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(m_);
                cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
                if (stop_)
                    return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            process(job);
        }
    }
    void process(const Job &job)
    {
        if (job.image) {
            if (job.gen < image_gen_.load())
                return; // the page it belonged to has been left
            busy_ = true;
            ImageDone done;
            done.gen = job.gen;
            done.url = job.url;
            done.image = fetch_and_decode(job.url);
            {
                std::lock_guard<std::mutex> lock(m_);
                image_done_.push_back(std::move(done));
            }
            busy_ = false;
            return;
        }
        if (job.id < latest_.load())
            return; // cancelled or replaced while waiting
        busy_ = true;
        JobDone done;
        done.id = job.id;
        const double started = now_seconds();
        done.result = http_get(job.url);
        if (done.result.ok) {
            const std::string base = done.result.final_url.empty() ? job.url : done.result.final_url;
            size_t css_budget = settings_css_bytes();
            for (const std::string &href : find_stylesheet_links(done.result.body)) {
                const std::string full = resolve_url(base, href);
                if (full.empty())
                    continue;
                const HttpResult css = http_get_limited(full, 400u * 1024u);
                xsdk_log_write("css: %s -> status %d, %u bytes%s", full.c_str(), css.status,
                               static_cast<unsigned>(css.body.size()), css.ok ? "" : (" (" + css.error + ")").c_str());
                if (css.ok && css.status == 200)
                {
                    const std::string slim = slim_css(css.body);
                    if (slim.size() > css_budget) {
                        xsdk_log_write("css: skipped %s (%u bytes after slimming, over this page's budget)",
                                       full.c_str(), static_cast<unsigned>(slim.size()));
                    } else {
                        css_budget -= slim.size();
                        xsdk_log_write("css: kept %u of %u bytes", static_cast<unsigned>(slim.size()),
                                       static_cast<unsigned>(css.body.size()));
                        g_css.put(full, slim);
                    }
                }
            }
            if (done.result.body.size() < 150u * 1024u) {
                for (const std::string &src : find_script_srcs(done.result.body)) {
                    const std::string full = resolve_url(base, src);
                    if (full.empty())
                        continue;
                    std::string already;
                    if (script_blocked(full) || g_scripts.get(full, already))
                        continue;
                    const HttpResult sc = http_get_limited(full, 300u * 1024u);
                    xsdk_log_write("js: script %s -> status %d, %u bytes", full.c_str(), sc.status,
                                   static_cast<unsigned>(sc.body.size()));
                    if (sc.ok && sc.status == 200)
                        g_scripts.put(full, sc.body);
                }
            }
        }
        xsdk_log_write("perf: network fetch of %s took %.0f ms (%u bytes)", job.url.c_str(),
                       (now_seconds() - started) * 1000.0, static_cast<unsigned>(done.result.bytes_received));
        {
            std::lock_guard<std::mutex> lock(m_);
            done_.push_back(std::move(done));
        }
        busy_ = false;
    }

    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::deque<JobDone> done_;
    std::deque<ImageDone> image_done_;
    std::atomic<uint64_t> latest_{0};
    std::atomic<uint64_t> image_gen_{0};
    std::atomic<bool> busy_{false};
    bool stop_ = false;
    bool threaded_ = false;
};

// ------------------------------------------------------------------ pictures: GPU textures by address
// Everything here runs on the main thread. Textures are only made, drawn and freed between frames.

struct ImageEntry {
    enum State { Queued, Ready, Failed };
    State state = Queued;
    std::unique_ptr<XsdkTexture> tex;
    int src_w = 0; // the size the page layout is told
    int src_h = 0;
    float u1 = 1.0f; // how much of the texture the picture covers
    float v1 = 1.0f;
    size_t bytes = 0;
    uint64_t last_used = 0;
    bool drawn_logged = false;
};

class ImageStore {
public:
    explicit ImageStore(Worker *worker) : worker_(worker) {}

    void begin_frame(uint64_t frame) { frame_ = frame; }
    uint64_t frame() const { return frame_; }

    // A new page: pictures still waiting or failed for the old one are forgotten, finished ones are kept for reuse.
    void new_page(const std::string &page_url)
    {
        page_url_ = page_url;
        base_url_.clear();
        requested_ = 0;
        gen_++;
        worker_->set_image_gen(gen_);
        for (auto it = map_.begin(); it != map_.end();) {
            if (it->second.state != ImageEntry::Ready)
                it = map_.erase(it);
            else
                ++it;
        }
    }
    void set_base(const std::string &base) { base_url_ = base; }

    std::string full_url(const char *src, const char *baseurl) const
    {
        if (src == nullptr || *src == '\0')
            return "";
        std::string base = page_url_;
        if (!base_url_.empty()) {
            const std::string b = resolve_url(page_url_, base_url_);
            if (!b.empty())
                base = b;
        }
        if (baseurl != nullptr && *baseurl != '\0') {
            const std::string b = resolve_url(base, baseurl);
            if (!b.empty())
                base = b;
        }
        return resolve_url(base, src);
    }

    ImageEntry *get(const std::string &url, bool request)
    {
        auto it = map_.find(url);
        if (it != map_.end())
            return &it->second;
        if (!request)
            return nullptr;
        ImageEntry &entry = map_[url];
        if (requested_ >= kMaxImagesPerPage) {
            entry.state = ImageEntry::Failed;
            return &entry;
        }
        requested_++;
        xsdk_log_write("img: queued #%d %s", requested_, url.c_str());
        worker_->submit_image(gen_, url);
        return &entry;
    }

    // Takes finished pictures from the network thread and uploads a few. Returns how many pictures changed state.
    int pump()
    {
        int changed = 0;
        int uploads = 0;
        size_t uploaded_bytes = 0;
        ImageDone done;
        while (uploads < kUploadsPerFrame && uploaded_bytes < kUploadBytesPerFrame && worker_->take_image(done)) {
            if (done.gen != gen_)
                continue;
            auto it = map_.find(done.url);
            if (it == map_.end() || it->second.state != ImageEntry::Queued)
                continue;
            ImageEntry &entry = it->second;
            changed++;
            if (!done.image.ok || !upload(entry, done.image)) {
                entry.state = ImageEntry::Failed;
                continue;
            }
            uploads++;
            uploaded_bytes += entry.bytes;
        }
        return changed;
    }

    size_t queued_count() const
    {
        size_t n = 0;
        for (const auto &item : map_)
            if (item.second.state == ImageEntry::Queued)
                n++;
        return n;
    }
    bool has_queued() const { return queued_count() > 0; }

    void free_all()
    {
        if (g_have_fence)
            (void)xsdk_gpu_wait(g_last_fence, 1000);
        for (auto &item : map_)
            release(item.second);
        map_.clear();
    }

private:
    bool upload(ImageEntry &entry, const DecodedImage &img)
    {
        const size_t need = img.words.size() * sizeof(uint32_t);
        make_room(need);
        if (used_ + need > kTextureBudget) {
            xsdk_log_write("img: texture memory budget is full; a picture is skipped");
            return false;
        }
        std::unique_ptr<XsdkTexture> tex(new XsdkTexture());
        const NTSTATUS status =
            xsdk_texture_create(tex.get(), XSDK_FORMAT_A8R8G8B8, img.tex_w, img.tex_h, 1, true);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("img: xsdk_texture_create(%ux%u) failed: 0x%08X", static_cast<unsigned>(img.tex_w),
                           static_cast<unsigned>(img.tex_h), static_cast<unsigned>(status));
            return false;
        }
        xsdk_texture_upload(tex.get(), 0, img.words.data(), img.tex_w * 4);
        xsdk_gpu_invalidate(tex->address, tex->size_bytes);
        entry.bytes = tex->size_bytes;
        entry.tex = std::move(tex);
        entry.src_w = img.src_w;
        entry.src_h = img.src_h;
        entry.u1 = static_cast<float>(img.pic_w) / static_cast<float>(img.tex_w);
        entry.v1 = static_cast<float>(img.pic_h) / static_cast<float>(img.tex_h);
        entry.last_used = frame_;
        entry.state = ImageEntry::Ready;
        used_ += entry.bytes;
        return true;
    }

    // Frees the least recently drawn pictures (not drawn in the last two frames) until need bytes fit.
    void make_room(size_t need)
    {
        if (used_ + need <= kTextureBudget)
            return;
        if (!g_have_fence || !NT_SUCCESS(xsdk_gpu_wait(g_last_fence, 1000)))
            return;
        while (used_ + need > kTextureBudget) {
            auto victim = map_.end();
            uint64_t oldest = UINT64_MAX;
            for (auto it = map_.begin(); it != map_.end(); ++it) {
                if (it->second.state == ImageEntry::Ready && it->second.last_used + 2 < frame_ &&
                    it->second.last_used < oldest) {
                    oldest = it->second.last_used;
                    victim = it;
                }
            }
            if (victim == map_.end())
                break;
            release(victim->second);
            map_.erase(victim);
        }
    }

    void release(ImageEntry &entry)
    {
        if (entry.tex) {
            xsdk_texture_free(entry.tex.get());
            entry.tex.reset();
            used_ = used_ >= entry.bytes ? used_ - entry.bytes : 0;
            entry.bytes = 0;
        }
    }

    Worker *worker_;
    std::map<std::string, ImageEntry> map_;
    std::string page_url_;
    std::string base_url_;
    uint64_t gen_ = 0;
    uint64_t frame_ = 0;
    int requested_ = 0;
    size_t used_ = 0;
};

// ------------------------------------------------------------------ litehtml container (draws through ImGui)

struct FontHandle {
    float size;
    bool bold;
    bool underline;
};

class PageContainer : public litehtml::document_container {
public:
    float view_w = 1280.0f;
    float view_h = 720.0f;
    float cull_top = 0.0f;    // text and boxes entirely outside [cull_top, cull_bottom] are not drawn
    float cull_bottom = 720.0f;
    std::string title;
    std::string cursor = "auto";
    std::string pending_link; // set by a click on a link, read by the app
    ImageStore *images = nullptr;

    ~PageContainer() override = default;

    void begin_draw(ImDrawList *list)
    {
        dl_ = list;
        clip_depth_ = 0;
    }
    void end_draw()
    {
        while (clip_depth_ > 0) {
            dl_->PopClipRect();
            clip_depth_--;
        }
        dl_ = nullptr;
    }

    litehtml::uint_ptr create_font(const litehtml::font_description &descr, const litehtml::document *,
                                   litehtml::font_metrics *fm) override
    {
        float size = std::round(descr.size.value());
        size = std::min(std::max(size, 8.0f), 96.0f);
        FontHandle *handle = new FontHandle{size, descr.weight >= 600, (descr.decoration_line & 1) != 0};
        if (fm) {
            const ImVec2 zero = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, "0");
            litehtml::font_metrics m{};
            const float height = std::ceil(size * 1.2f);
            const float ascent = std::round(size * 0.9f);
            m.font_size = px(size);
            m.height = px(height);
            m.ascent = px(ascent);
            m.descent = px(height - ascent);
            m.x_height = px(std::round(size * 0.5f));
            m.ch_width = px(zero.x);
            *fm = m;
        }
        return reinterpret_cast<litehtml::uint_ptr>(handle);
    }
    void delete_font(litehtml::uint_ptr font) override
    {
        delete reinterpret_cast<FontHandle *>(font);
    }
    litehtml::pixel_t text_width(const char *text, litehtml::uint_ptr font) override
    {
        const FontHandle *handle = reinterpret_cast<FontHandle *>(font);
        const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(handle->size, FLT_MAX, 0.0f, text);
        return px(size.x + (handle->bold ? 1.0f : 0.0f));
    }
    void draw_text(litehtml::uint_ptr, const char *text, litehtml::uint_ptr font, litehtml::web_color color,
                   const litehtml::position &pos) override
    {
        const FontHandle *handle = reinterpret_cast<FontHandle *>(font);
        const float x = pos.x.value();
        const float y = pos.y.value();
        if (y > cull_bottom || y + handle->size * 1.5f < cull_top)
            return;
        const ImU32 col = IM_COL32(color.red, color.green, color.blue, color.alpha);
        ImFont *imfont = ImGui::GetFont();
        dl_->AddText(imfont, handle->size, ImVec2(x, y), col, text);
        if (handle->bold)
            dl_->AddText(imfont, handle->size, ImVec2(x + 1.0f, y), col, text);
        if (handle->underline) {
            const float width = text_width(text, font).value();
            const float line_y = y + handle->size * 1.05f;
            dl_->AddLine(ImVec2(x, line_y), ImVec2(x + width, line_y), col, 1.0f);
        }
    }
    litehtml::pixel_t pt_to_px(float pt) const override
    {
        return px(pt * 96.0f / 72.0f);
    }
    litehtml::pixel_t get_default_font_size() const override
    {
        return px(20.0f);
    }
    const char *get_default_font_name() const override
    {
        return "sans-serif";
    }

    void draw_list_marker(litehtml::uint_ptr, const litehtml::list_marker &marker) override
    {
        const float x = marker.pos.x.value();
        const float y = marker.pos.y.value();
        const float w = marker.pos.width.value();
        const float h = marker.pos.height.value();
        if (y > cull_bottom || y + h < cull_top)
            return;
        const ImU32 col = IM_COL32(marker.color.red, marker.color.green, marker.color.blue, marker.color.alpha);
        const ImVec2 center(x + w * 0.5f, y + h * 0.5f);
        const float radius = std::min(w, h) * 0.5f;
        switch (marker.marker_type) {
        case litehtml::list_style_type_circle:
            dl_->AddCircle(center, radius - 0.5f, col);
            break;
        case litehtml::list_style_type_disc:
            dl_->AddCircleFilled(center, radius, col);
            break;
        case litehtml::list_style_type_square:
            dl_->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col);
            break;
        default:
            break;
        }
    }
    void draw_solid_fill(litehtml::uint_ptr, const litehtml::background_layer &layer,
                         const litehtml::web_color &color) override
    {
        if (color.alpha == 0)
            return;
        const ImU32 col = IM_COL32(color.red, color.green, color.blue, color.alpha);
        if (layer.is_root) {
            dl_->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(view_w, view_h + 100000.0f), col);
            return;
        }
        const float x = layer.border_box.x.value();
        const float y = layer.border_box.y.value();
        const float w = layer.border_box.width.value();
        const float h = layer.border_box.height.value();
        if (y > cull_bottom || y + h < cull_top)
            return;
        dl_->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col);
    }
    void draw_borders(litehtml::uint_ptr, const litehtml::borders &b, const litehtml::position &pos, bool) override
    {
        const float x = pos.x.value();
        const float y = pos.y.value();
        const float w = pos.width.value();
        const float h = pos.height.value();
        if (y > cull_bottom || y + h < cull_top)
            return;
        const auto side = [this](float x0, float y0, float x1, float y1, float width, const litehtml::web_color &c) {
            if (width <= 0.0f || c.alpha == 0)
                return;
            dl_->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(c.red, c.green, c.blue, c.alpha));
        };
        side(x, y, x + w, y + b.top.width.value(), b.top.width.value(), b.top.color);
        side(x, y + h - b.bottom.width.value(), x + w, y + h, b.bottom.width.value(), b.bottom.color);
        side(x, y, x + b.left.width.value(), y + h, b.left.width.value(), b.left.color);
        side(x + w - b.right.width.value(), y, x + w, y + h, b.right.width.value(), b.right.color);
    }

    // ---- pictures
    void load_image(const char *src, const char *baseurl, bool) override
    {
        if (images == nullptr)
            return;
        const std::string url = images->full_url(src, baseurl);
        if (!url.empty())
            images->get(url, true);
        else
            xsdk_log_write("img: litehtml asked for a picture whose address could not be resolved: \"%s\"",
                           src ? src : "(null)");
    }
    void get_image_size(const char *src, const char *baseurl, litehtml::size &sz) override
    {
        sz = litehtml::size();
        if (images == nullptr)
            return;
        const std::string url = images->full_url(src, baseurl);
        if (url.empty())
            return;
        const ImageEntry *entry = images->get(url, true);
        if (entry != nullptr && entry->state == ImageEntry::Ready)
            sz = litehtml::size(px(static_cast<float>(entry->src_w)), px(static_cast<float>(entry->src_h)));
    }
    void draw_image(litehtml::uint_ptr, const litehtml::background_layer &layer, const std::string &url,
                    const std::string &base_url) override
    {
        if (images == nullptr)
            return;
        const std::string full = images->full_url(url.c_str(), base_url.c_str());
        if (full.empty())
            return;
        ImageEntry *entry = images->get(full, true); // asks for it again if it was freed to make room
        if (entry == nullptr || entry->state != ImageEntry::Ready || !entry->tex)
            return;
        entry->last_used = images->frame();
        if (!entry->drawn_logged) {
            entry->drawn_logged = true;
            xsdk_log_write("img: first draw of %s, layout box %.0fx%.0f at y %.0f", full.c_str(),
                           layer.origin_box.width.value(), layer.origin_box.height.value(),
                           layer.origin_box.y.value());
        }

        const float ox = layer.origin_box.x.value();
        const float oy = layer.origin_box.y.value();
        const float ow = layer.origin_box.width.value();
        const float oh = layer.origin_box.height.value();
        const float cx = layer.clip_box.x.value();
        const float cy = layer.clip_box.y.value();
        const float cw = layer.clip_box.width.value();
        const float ch = layer.clip_box.height.value();
        if (ow < 1.0f || oh < 1.0f || cw < 1.0f || ch < 1.0f)
            return;
        if (cy > cull_bottom || cy + ch < cull_top)
            return;

        const ImTextureID id = (ImTextureID)(intptr_t)entry->tex.get();
        const ImVec2 uv0(0.0f, 0.0f);
        const ImVec2 uv1(entry->u1, entry->v1);
        const bool repeat_x = layer.repeat == litehtml::background_repeat_repeat ||
                              layer.repeat == litehtml::background_repeat_repeat_x;
        const bool repeat_y = layer.repeat == litehtml::background_repeat_repeat ||
                              layer.repeat == litehtml::background_repeat_repeat_y;
        float x = ox;
        float y = oy;
        if (repeat_x)
            while (x > cx)
                x -= ow;
        if (repeat_y)
            while (y > cy)
                y -= oh;

        dl_->PushClipRect(ImVec2(cx, cy), ImVec2(cx + cw, cy + ch), true);
        int drawn = 0;
        for (float tx = x;; tx += ow) {
            for (float ty = y;; ty += oh) {
                dl_->AddImage(id, ImVec2(tx, ty), ImVec2(tx + ow, ty + oh), uv0, uv1);
                drawn++;
                if (!repeat_y || ty + oh >= cy + ch || drawn > 1500)
                    break;
            }
            if (!repeat_x || tx + ow >= cx + cw || drawn > 1500)
                break;
        }
        dl_->PopClipRect();
    }

    void draw_linear_gradient(litehtml::uint_ptr, const litehtml::background_layer &,
                              const litehtml::background_layer::linear_gradient &) override
    {
    }
    void draw_radial_gradient(litehtml::uint_ptr, const litehtml::background_layer &,
                              const litehtml::background_layer::radial_gradient &) override
    {
    }
    void draw_conic_gradient(litehtml::uint_ptr, const litehtml::background_layer &,
                             const litehtml::background_layer::conic_gradient &) override
    {
    }
    void set_clip(const litehtml::position &pos, const litehtml::border_radiuses &) override
    {
        const float x = pos.x.value();
        const float y = pos.y.value();
        dl_->PushClipRect(ImVec2(x, y), ImVec2(x + pos.width.value(), y + pos.height.value()), true);
        clip_depth_++;
    }
    void del_clip() override
    {
        if (clip_depth_ > 0) {
            dl_->PopClipRect();
            clip_depth_--;
        }
    }

    void set_caption(const char *caption) override { title = caption ? caption : ""; }
    void set_base_url(const char *url) override
    {
        if (images != nullptr)
            images->set_base(url ? url : "");
    }
    void link(const std::shared_ptr<litehtml::document> &, const litehtml::element::ptr &) override {}
    void on_anchor_click(const char *url, const litehtml::element::ptr &) override
    {
        pending_link = url ? url : "";
    }
    void on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) override {}
    void set_cursor(const char *c) override { cursor = c ? c : "auto"; }
    void transform_text(std::string &, litehtml::text_transform) override {}
    void import_css(std::string &text, const std::string &url, std::string &baseurl) override
    {
        text.clear();
        if (images == nullptr)
            return;
        const std::string full = images->full_url(url.c_str(), baseurl.c_str());
        if (g_css.get(full, text))
            xsdk_log_write("css: applied %s (%u bytes)", full.c_str(), static_cast<unsigned>(text.size()));
        else
            xsdk_log_write("css: litehtml asked for %s but it was not prefetched", full.c_str());
    }
    void get_viewport(litehtml::position &viewport) const override
    {
        viewport = litehtml::position(px(0.0f), px(0.0f), px(view_w - kScrollBar), px(view_h - kBar - kFooter));
    }
    litehtml::element::ptr create_element(const char *, const litehtml::string_map &,
                                          const std::shared_ptr<litehtml::document> &) override
    {
        return nullptr;
    }
    void get_media_features(litehtml::media_features &media) const override
    {
        media.type = litehtml::media_type_screen;
        media.width = px(view_w - kScrollBar);
        media.height = px(view_h - kBar - kFooter);
        media.device_width = px(view_w);
        media.device_height = px(view_h);
        media.color = 8;
        media.monochrome = 0;
        media.color_index = 0;
        media.resolution = px(96.0f);
    }
    void get_language(std::string &language, std::string &culture) const override
    {
        language = "en";
        culture = "";
    }

private:
    ImDrawList *dl_ = nullptr;
    int clip_depth_ = 0;
};

struct Page {
    PageContainer container; // declared first so it outlives the document
    litehtml::document::ptr doc;
    float content_height = 0.0f;
};

// ------------------------------------------------------------------ on-screen keyboard layout

enum KeyAction { K_INSERT, K_SHIFT, K_SPACE, K_DOTCOM, K_BACKSPACE, K_CLEAR, K_CANCEL, K_GO };

struct KeyDef {
    char ch;
    const char *label;
    KeyAction action;
    float units;
};

std::vector<std::vector<KeyDef>> make_keys()
{
    std::vector<std::vector<KeyDef>> rows;
    const char *chars[4] = {"1234567890-_", "qwertyuiop./", "asdfghjkl?=&", "zxcvbnm~%#+,"};
    for (const char *row_chars : chars) {
        std::vector<KeyDef> row;
        for (const char *c = row_chars; *c; c++)
            row.push_back(KeyDef{*c, nullptr, K_INSERT, 1.0f});
        rows.push_back(row);
    }
    std::vector<KeyDef> last;
    last.push_back(KeyDef{0, "Shift", K_SHIFT, 1.5f});
    last.push_back(KeyDef{0, "Space", K_SPACE, 3.0f});
    last.push_back(KeyDef{0, ".com", K_DOTCOM, 1.5f});
    last.push_back(KeyDef{0, "Del", K_BACKSPACE, 1.5f});
    last.push_back(KeyDef{0, "Clear", K_CLEAR, 1.5f});
    last.push_back(KeyDef{0, "Cancel", K_CANCEL, 1.5f});
    last.push_back(KeyDef{0, "Go", K_GO, 1.5f});
    rows.push_back(last);
    return rows;
}

struct Rect {
    float x, y, w, h;
    bool contains(float px_, float py_) const { return px_ >= x && px_ < x + w && py_ >= y && py_ < y + h; }
};

enum ToolbarId { ID_BACK, ID_FWD, ID_RELOAD, ID_HOME, ID_ADDRESS, ID_COUNT };

enum class Nav { Push, History, Reload };

struct HistoryEntry {
    std::string url;
    float scroll = 0.0f;
};
struct CacheEntry {
    std::string url;
    HttpResult result;
};

// ------------------------------------------------------------------ the browser

class App {
public:
    App(uint32_t width, uint32_t height)
        : w_(static_cast<float>(width)), h_(static_cast<float>(height)), area_h_(h_ - kBar - kFooter)
    {
        worker_ = new Worker(); // never deleted: a detached network thread may still use it at exit
        worker_->start();
        images_ = new ImageStore(worker_);
        page_.container.images = images_;
        keys_ = make_keys();
        cursor_x_ = w_ * 0.5f;
        cursor_y_ = h_ * 0.5f;
        page_.container.view_w = w_;
        page_.container.view_h = h_;
        if (!restore_session())
            navigate(home_target(), Nav::Push);
    }

    void shutdown()
    {
        save_session();
        page_.doc.reset();
        worker_->shutdown();
        images_->free_all();
    }

    void poll_network()
    {
        JobDone done;
        while (worker_->take(done)) {
            if (loading_ && done.id == load_id_) {
                loading_ = false;
                finish(done.result);
            }
        }
        if (g_js && g_js_active) {
            const double t = now_seconds();
            g_js->pump(t);
            const std::string nav = g_js->take_navigation();
            if (!nav.empty()) {
                xsdk_log_write("js: script asked to go to %s", nav.c_str());
                navigate(resolve_url(url_, nav), Nav::Push);
                return;
            }
            const int hn = g_js->take_history_nav();
            if (hn < 0)
                go_back();
            else if (hn > 0)
                go_forward();
            if (g_js->take_dirty())
                g_js_dirty = true;
            if (g_js_dirty && !loading_ && t - g_js_last_build >= std::max(0.5, last_build_ms_ * 0.003)) {
                g_js_dirty = false;
                g_js_last_build = t;
                const std::string rebuilt = g_js->serialize();
                if (!current_html_.empty() && rebuilt.size() * 4 < current_html_.size() * 3) {
                    xsdk_log_write("js: scripts shrank the page from %u to %u bytes; keeping the original",
                                   static_cast<unsigned>(current_html_.size()),
                                   static_cast<unsigned>(rebuilt.size()));
                    g_js_active = false; // stop further script rebuilds for this page
                } else {
                    current_html_ = rebuilt;
                    xsdk_log_write("js: page changed by scripts, rebuilding (%u bytes)",
                                   static_cast<unsigned>(current_html_.size()));
                    rebuild_for_images();
                }
            }
        }
    }

    void update(const INPUT_GAMEPAD *pad, double dt, double now)
    {
        frame_++;
        if (last_update_now_ > 0.0)
            frame_ms_ = frame_ms_ * 0.9 + (now - last_update_now_) * 1000.0 * 0.1;
        last_update_now_ = now;
        images_->begin_frame(frame_);
        load_wallpaper();
        poll_physical_keyboard();
        poll_system_keyboard();
        if (kb_target_ != 0 && !kb_open_ && !sys_kb_active_) { // the keyboard was closed without submitting
            kb_target_ = 0;
            settings_resume();
        }
        if (kb_target_ == 0 && !kb_open_) {
            const int req = settings_take_text_request();
            if (req != 0) {
                settings_suspend_for_text();
                kb_target_ = req;
                open_keyboard(settings_get_text(req));
            }
        }
        if (!url_.empty() && url_ != last_noted_url_ && !loading_) {
            last_noted_url_ = url_;
            if (!cur_private())
                settings_note_url(url_);
        }
        if (buzz_ms_ > 0.0) {
            buzz_ms_ -= dt;
            const int level = settings_vibration();
            if (level > 0 && buzz_ms_ > 0.0) {
                INPUT_VIBRATION v = {};
                v.left_motor_speed = level == 2 ? 40000 : 16000;
                v.right_motor_speed = level == 2 ? 40000 : 16000;
                XamInputSetState(0, 0, &v);
                buzzing_ = true;
            }
        }
        if (buzzing_ && buzz_ms_ <= 0.0) {
            INPUT_VIBRATION off = {};
            XamInputSetState(0, 0, &off);
            buzzing_ = false;
        }
        switch (settings_take_action()) {
        case 1:
            cache_.clear();
            status_ = "Page cache cleared";
            break;
        case 2:
            if (hist_index_ >= 0 && hist_index_ < static_cast<int>(history_.size())) {
                history_.erase(history_.begin() + hist_index_ + 1, history_.end());
                history_.erase(history_.begin(), history_.begin() + hist_index_);
                hist_index_ = 0;
            }
            status_ = "History cleared";
            break;
        case 3: {
            static int saves = 0;
            std::string name;
            for (const char ch : url_) {
                if (name.size() >= 60)
                    break;
                if (isalnum(static_cast<unsigned char>(ch)))
                    name += ch;
                else if (!name.empty() && name.back() != '_')
                    name += '_';
            }
            name += "_" + num(++saves) + ".html";
            const std::string path = settings_save_download(name, current_html_);
            status_ = path.empty() ? std::string("Could not save the page") : "Saved " + path;
            xsdk_log_write("download: %s", status_.c_str());
            break;
        }
        default:
            break;
        }
        const int arrived = images_->pump();
        if (arrived > 0 && page_.doc) {
            relayout_pending_ = true;
            last_arrival_ = now;
        }
        if (relayout_pending_ && !loading_) {
            const bool idle = !images_->has_queued();
            // Rebuilding re-parses the whole page (seconds on a big page), so do it rarely: once every picture has
            // arrived, or after at least 8 times the duration of the last rebuild.
            const double gap = std::max(4.0, last_build_ms_ * 0.008);
            if ((idle && now - last_arrival_ > 0.5) || now - last_relayout_ > gap) {
                relayout_pending_ = false;
                last_relayout_ = now;
                relayout_only();
            }
        }

        const uint32_t buttons = pad ? pad->buttons : 0;
        const uint32_t pressed = buttons & ~prev_buttons_;
        prev_buttons_ = buttons;
        const float lx = pad ? stick(pad->thumb_lx) : 0.0f;
        const float ly = pad ? stick(pad->thumb_ly) : 0.0f;
        const float ry = pad ? stick(pad->thumb_ry) : 0.0f;
        const bool lt = pad && pad->left_trigger > 128;
        const bool rt = pad && pad->right_trigger > 128;
        const bool lt_edge = lt && !prev_lt_;
        const bool rt_edge = rt && !prev_rt_;
        prev_lt_ = lt;
        prev_rt_ = rt;

        if (!worker_->threaded())
            load_frames_++;
        if (loading_ || !worker_->threaded()) {
            if (!worker_->threaded() && load_frames_ >= 3)
                worker_->pump_sync(); // no thread: this blocks until the next job ends
        }
        if (kb_open_)
            update_keyboard(pressed, lx, ly, now);
        else
            update_browse(pressed, lx, ly, ry, lt_edge, rt_edge, dt);
    }

    void draw(ImDrawList *dl, double now)
    {
        draw_wallpaper(dl);
        draw_page(dl);
        draw_toolbar(dl, now);
        draw_footer(dl);
        draw_tab_strip(dl);
        draw_clock(dl);
        if (kb_open_)
            draw_keyboard(dl, now);
        else
            draw_cursor(dl);
        if (diag_ || settings_diag())
            draw_diag(dl, now);
    }

private:
    // ---------------------------------------------------------------- navigation

    void navigate(const std::string &url, Nav mode, float restore_scroll = 0.0f)
    {
        if (url.empty())
            return;
        {
            std::string path = lower(url);
            const size_t cut = path.find_first_of("?#");
            if (cut != std::string::npos)
                path.erase(cut);
            static const char *const kExt[] = {".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi", ".ts", ".flv", ".ogv"};
            for (const char *e : kExt) {
                const size_t n = strlen(e);
                if (path.size() > n && path.compare(path.size() - n, n, e) == 0 &&
                    (starts_with(path, "http://") || starts_with(path, "https://"))) {
                    xsdk_log_write("nav: %s is a video file, sending it to the player", url.c_str());
                    status_ = "Playing video: A pause, B stop";
                    media_play(url);
                    return;
                }
            }
        }
        if (starts_with(url, "file://")) {
            open_local_file(url, mode, restore_scroll);
            return;
        }
        if (loading_ && mode == Nav::Push && pending_mode_ == Nav::Push && url == pending_url_)
            return; // the same link was pressed again while it is already loading
        pending_url_ = url;
        pending_mode_ = mode;
        pending_scroll_ = restore_scroll;
        if (mode != Nav::Reload) {
            for (const CacheEntry &entry : cache_) {
                if (entry.url == url) {
                    const HttpResult copy = entry.result; // finish() changes the cache, so work from a copy
                    loading_ = false;
                    worker_->set_latest(++next_id_);
                    xsdk_log_write("nav: %s from the page cache", url.c_str());
                    finish(copy);
                    return;
                }
            }
        }
        loading_ = true;
        load_frames_ = 0;
        load_id_ = ++next_id_;
        worker_->submit(load_id_, url);
        status_ = "Loading " + url;
    }

    void cancel_load()
    {
        if (!loading_)
            return;
        loading_ = false;
        worker_->set_latest(++next_id_); // queued jobs are skipped; a running one is ignored when it ends
        if (pending_mode_ == Nav::History)
            hist_index_ = restore_index_;
        status_ = "Stopped.";
    }

    void go_back()
    {
        if (hist_index_ <= 0)
            return;
        history_[hist_index_].scroll = scroll_;
        restore_index_ = hist_index_;
        hist_index_--;
        navigate(history_[hist_index_].url, Nav::History, history_[hist_index_].scroll);
    }
    void go_forward()
    {
        if (hist_index_ + 1 >= static_cast<int>(history_.size()))
            return;
        history_[hist_index_].scroll = scroll_;
        restore_index_ = hist_index_;
        hist_index_++;
        navigate(history_[hist_index_].url, Nav::History, history_[hist_index_].scroll);
    }
    void reload()
    {
        if (!url_.empty())
            navigate(url_, Nav::Reload, scroll_);
    }

    void follow_link(const std::string &raw)
    {
        if (raw.empty())
            return;
        if (raw[0] == '#') {
            status_ = "That link points to a spot on this same page.";
            return;
        }
        const std::string target = resolve_url(url_, raw);
        if (target.empty()) {
            status_ = "This kind of link is not supported: " + raw;
            return;
        }
        navigate(target, Nav::Push);
    }

    void finish(const HttpResult &r)
    {
        const std::string requested = pending_url_;
        const std::string shown = !r.final_url.empty() ? r.final_url : requested;
        if (r.ok && r.body.size() <= kCacheMaxBody)
            cache_store(shown, r);

        if (pending_mode_ == Nav::Push) {
            if (hist_index_ >= 0 && hist_index_ < static_cast<int>(history_.size()))
                history_[hist_index_].scroll = scroll_;
            history_.resize(static_cast<size_t>(hist_index_ + 1));
            HistoryEntry entry;
            entry.url = shown;
            history_.push_back(entry);
            hist_index_++;
        } else if (hist_index_ >= 0 && hist_index_ < static_cast<int>(history_.size())) {
            history_[hist_index_].url = shown;
        }
        url_ = shown;
        cert_.active = !r.ok && r.cert_error;
        if (cert_.active) {
            cert_.url = shown;
            cert_.host = r.cert_host;
            cert_.reason = r.cert_reason;
            xsdk_log_write("security: certificate REFUSED for %s: %s", cert_.host.c_str(), cert_.reason.c_str());
        }
        page_insecure_ = r.ok && r.insecure;
        if (!r.ok)
            xsdk_log_write("nav: load failed for %s: %s", shown.c_str(), r.error.c_str());

        current_html_ = html_from_result(r, requested);
        g_js_active = false;
        g_js_dirty = false;
        if (!r.ok) {
            if (g_js)
                g_js->end_page();
        } else {
            if (!g_js)
                g_js = new JsEngine();
            std::vector<std::string> ext;
            if (g_js->ok() && settings_js_enabled() && r.body.size() < 150u * 1024u && g_js->begin_page(shown, current_html_, ext)) {
                g_js_active = true;
                g_js_last_build = now_seconds();
                for (const std::string &u : ext) {
                    std::string code;
                    const std::string full = resolve_url(shown, u);
                    const bool blocked = !full.empty() && script_blocked(full);
                    const bool have = blocked || (!full.empty() && g_scripts.get(full, code));
                    xsdk_log_write("js: external script %s %s", u.c_str(), have ? "supplied" : "not available");
                    g_js->script_fetched(u, have, code);
                }
            }
        }
        images_->new_page(url_);
        const double started = now_seconds();
        build_document(current_html_);
        const double ms = (now_seconds() - started) * 1000.0;
        last_build_ms_ = ms;
        relayout_pending_ = false;
        last_relayout_ = now_seconds();
        scroll_ = pending_mode_ == Nav::Push ? 0.0f : pending_scroll_;
        clamp_scroll();
        hover_dirty_ = true;

        char buffer[256];
        if (r.ok)
            snprintf(buffer, sizeof buffer, "HTTP %d  |  %u KB  |  %s", r.status,
                     static_cast<unsigned>((r.bytes_received + 512) / 1024), page_.container.title.c_str());
        else
            snprintf(buffer, sizeof buffer, "Load failed");
        status_ = buffer;
        xsdk_log_write("nav: showing %s, title \"%s\", content height %.0f px, built in %.0f ms", shown.c_str(),
                       page_.container.title.c_str(), page_.content_height, ms);
    }

    void relayout_only()
    {
        if (!page_.doc) {
            rebuild_for_images();
            return;
        }
        const double started = now_seconds();
        page_.doc->render(px(w_ - kScrollBar));
        page_.content_height = page_.doc->height().value();
        clamp_scroll();
        hover_dirty_ = true;
        xsdk_log_write("images: layout-only refresh took %.0f ms, content height %.0f px",
                       (now_seconds() - started) * 1000.0, page_.content_height);
    }

    void rebuild_for_images()
    {
        const double started = now_seconds();
        build_document(current_html_);
        clamp_scroll();
        hover_dirty_ = true;
        last_build_ms_ = (now_seconds() - started) * 1000.0;
        xsdk_log_write("images: relayout took %.0f ms, content height %.0f px", last_build_ms_,
                       page_.content_height);
    }

    void cache_store(const std::string &url, const HttpResult &r)
    {
        for (auto it = cache_.begin(); it != cache_.end(); ++it) {
            if (it->url == url) {
                cache_.erase(it);
                break;
            }
        }
        CacheEntry entry;
        entry.url = url;
        entry.result = r;
        cache_.push_back(std::move(entry));
        while (cache_.size() > kCacheEntries)
            cache_.pop_front();
    }

    void build_document(const std::string &html)
    {
        page_.doc.reset();
        page_.container.title.clear();
        page_.container.cursor = "auto";
        page_.container.view_w = w_;
        page_.container.view_h = h_;
        const double t_parse = now_seconds();
        page_.doc = litehtml::document::createFromString(litehtml::estring(html), &page_.container);
        const double t_layout = now_seconds();
        if (page_.doc) {
            page_.doc->render(px(w_ - kScrollBar));
            xsdk_log_write("perf: parse+style %.0f ms, layout %.0f ms, html %u bytes",
                           (t_layout - t_parse) * 1000.0, (now_seconds() - t_layout) * 1000.0,
                           static_cast<unsigned>(html.size()));
            page_.content_height = page_.doc->height().value();
        } else {
            page_.content_height = 0.0f;
        }
    }

    void clamp_scroll()
    {
        const float max_scroll = page_.content_height > area_h_ ? page_.content_height - area_h_ : 0.0f;
        scroll_ = std::min(std::max(scroll_, 0.0f), max_scroll);
    }

    // ---------------------------------------------------------------- input: browsing

    Rect settings_btn_rect() const { return Rect{400.0f, 14.0f, 110.0f, 44.0f}; }

    Rect toolbar_rect(int id) const
    {
        const float y = 14.0f;
        const float h = 44.0f;
        switch (id) {
        case ID_BACK:
            return Rect{14.0f, y, 84.0f, h};
        case ID_FWD:
            return Rect{104.0f, y, 84.0f, h};
        case ID_RELOAD:
            return Rect{194.0f, y, 110.0f, h};
        case ID_HOME:
            return Rect{310.0f, y, 84.0f, h};
        default:
            return Rect{516.0f, y, w_ - 516.0f - 14.0f, h};
        }
    }

    void update_hover()
    {
        if (!page_.doc)
            return;
        if (cursor_y_ < kBar || cursor_y_ >= h_ - kFooter) {
            page_.container.cursor = "auto";
            return;
        }
        page_.container.cursor = "auto";
        page_.doc->on_mouse_over(px(cursor_x_), px(cursor_y_ - kBar + scroll_), px(cursor_x_), px(cursor_y_ - kBar),
                                 [](const litehtml::position &) {});
        hover_dirty_ = false;
    }

    void click()
    {
        buzz_ms_ = 0.12;
        settings_note_click(cursor_x_, cursor_y_);
        if (cert_.active && cursor_y_ >= kBar && cursor_y_ < h_ - kFooter) {
            click_cert_warning();
            return;
        }
        if (cursor_y_ < kBar && settings_btn_rect().contains(cursor_x_, cursor_y_)) {
            settings_toggle();
            return;
        }
        if (cursor_y_ < kBar) {
            for (int id = 0; id < ID_COUNT; id++) {
                if (!toolbar_rect(id).contains(cursor_x_, cursor_y_))
                    continue;
                if (id == ID_BACK)
                    go_back();
                else if (id == ID_FWD)
                    go_forward();
                else if (id == ID_RELOAD)
                    reload();
                else if (id == ID_HOME)
                    navigate(home_target(), Nav::Push);
                else
                    open_keyboard(url_);
                return;
            }
            return;
        }
        if (tab_strip_click())
            return;
        if (cursor_y_ >= h_ - kFooter || !page_.doc)
            return;
        page_.container.pending_link.clear();
        const float doc_x = cursor_x_;
        const float doc_y = cursor_y_ - kBar + scroll_;
        const auto redraw = [](const litehtml::position &) {};
        page_.doc->on_mouse_over(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);
        {
            const std::shared_ptr<const litehtml::element> over = page_.doc->get_over_element();
            std::string chain;
            int depth = 0;
            for (std::shared_ptr<const litehtml::element> el = over; el && depth < 8; el = el->parent(), depth++) {
                const char *href = el->get_attr("href");
                chain += std::string(chain.empty() ? "" : " < ") + (el->get_tagName() ? el->get_tagName() : "?");
                if (href)
                    chain += "[href=" + std::string(href) + "]";
            }
            xsdk_log_write("click: at page (%.0f, %.0f), element chain: %s", doc_x, doc_y,
                           chain.empty() ? "(nothing under the cursor)" : chain.c_str());
        }
        if (media_active())
            return; // a video is showing: A pauses it, B closes it
        {
            std::string vsrc;
            for (std::shared_ptr<const litehtml::element> el = page_.doc->get_over_element(); el; el = el->parent()) {
                const char *tn = el->get_tagName();
                if (tn == nullptr || std::string(tn) != "video")
                    continue;
                const char *own = el->get_attr("src");
                if (own != nullptr && *own != '\0') {
                    vsrc = own;
                } else {
                    for (const auto &child : el->children()) {
                        const char *cn = child->get_tagName();
                        const char *cs = child->get_attr("src");
                        if (cn == nullptr || std::string(cn) != "source" || cs == nullptr || *cs == '\0')
                            continue;
                        const char *ty = child->get_attr("type");
                        const bool is_mp4 = ty != nullptr && std::string(ty).find("mp4") != std::string::npos;
                        if (vsrc.empty() || is_mp4)
                            vsrc = cs;
                        if (is_mp4)
                            break;
                    }
                }
                break;
            }
            if (!vsrc.empty()) {
                const std::string full = resolve_url(url_, vsrc);
                xsdk_log_write("click: video %s", full.c_str());
                media_play(full);
                return;
            }
        }
        if (g_js && g_js_active) {
            for (std::shared_ptr<const litehtml::element> el = page_.doc->get_over_element(); el; el = el->parent()) {
                const char *xb = el->get_attr("data-xbid");
                if (xb == nullptr || *xb == '\0')
                    continue;
                const bool prevented = g_js->dispatch_click(atoi(xb), doc_x, doc_y);
                xsdk_log_write("js: click on element %s, preventDefault=%d", xb, prevented ? 1 : 0);
                if (prevented)
                    return;
                break;
            }
        }
        page_.doc->on_lbutton_down(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);
        page_.doc->on_lbutton_up(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);
        if (!page_.container.pending_link.empty()) {
            const std::string link = page_.container.pending_link;
            page_.container.pending_link.clear();
            xsdk_log_write("click: link %s", link.c_str());
            follow_link(link);
        } else {
            xsdk_log_write("click: that click activated no link");
        }
    }

    void update_browse(uint32_t pressed, float lx, float ly, float ry, bool lt_edge, bool rt_edge, double dt)
    {
        const float fdt = static_cast<float>(dt);
        const float old_x = cursor_x_;
        const float old_y = cursor_y_;
        cursor_x_ = std::min(std::max(cursor_x_ + settings_stick(lx, 0) * kCursorSpeed * settings_cursor_speed() * fdt, 0.0f), w_ - 1.0f);
        cursor_y_ = std::min(std::max(cursor_y_ - settings_stick(ly, 1) * kCursorSpeed * settings_cursor_speed() * fdt, 0.0f), h_ - 1.0f);

        const float old_scroll = scroll_;
        scroll_ -= settings_stick(ry, 2) * kScrollSpeed * settings_scroll_speed() * fdt;
        if (pressed & BTN_UP)
            scroll_ -= 90.0f;
        if (pressed & BTN_DOWN)
            scroll_ += 90.0f;
        if (lt_edge)
            scroll_ -= area_h_ - 48.0f;
        if (rt_edge)
            scroll_ += area_h_ - 48.0f;
        clamp_scroll();

        if (cursor_x_ != old_x || cursor_y_ != old_y || scroll_ != old_scroll || hover_dirty_)
            update_hover();
        if (tab_strip_buttons(pressed))
            return;

        if (pressed & BTN_A)
            click();
        if (pressed & BTN_B) {
            if (loading_)
                cancel_load();
            else
                go_back();
        }
        if (pressed & BTN_X)
            reload();
        if (pressed & BTN_Y)
            open_keyboard("");
        if (pressed & BTN_LB)
            go_back();
        if (pressed & BTN_RB)
            go_forward();
        if (pressed & BTN_START)
            navigate(home_target(), Nav::Push);
        if (pressed & 0x0040) // left stick click shows or hides the diagnostics
            diag_ = !diag_;
    }

    // ---------------------------------------------------------------- input: keyboard

    // The console's own keyboard window (also takes a USB keyboard). Returns false if it could not be opened.
    bool start_system_keyboard(const std::string &initial)
    {
        if (sys_kb_active_)
            return true;
        static const char16_t kTitle[] = u"Xbox Browser";
        static const char16_t kDesc[] = u"Type an address or search words";
        uint16_t def[256];
        size_t n = 0;
        for (size_t i = 0; i < initial.size() && n < 255; i++)
            def[n++] = static_cast<unsigned char>(initial[i]);
        def[n] = 0;
        memset(sys_text_, 0, sizeof sys_text_);
        uint32_t user = 0;
        char tag[XSDK_XAM_GAMERTAG_BYTES];
        if (xsdk_xam_signed_in_user(&user, tag) != ERROR_SUCCESS || user == XSDK_XAM_USER_NONE)
            user = 0;
        xsdk_xam_prepare(&sys_ov_);
        uint32_t r = xsdk_xam_keyboard(user, reinterpret_cast<const uint16_t *>(kTitle),
                                       reinterpret_cast<const uint16_t *>(kDesc), def, sys_text_, 256, &sys_ov_);
        r = xsdk_xam_returned(&sys_ov_, r);
        if (r != ERROR_IO_PENDING) {
            xsdk_log_write("keyboard: the system keyboard did not open (0x%08X); using the on-screen one",
                           static_cast<unsigned>(r));
            return false;
        }
        sys_kb_active_ = true;
        xsdk_log_write("keyboard: system keyboard opened");
        return true;
    }

    void poll_system_keyboard()
    {
        if (!sys_kb_active_)
            return;
        uint32_t len = 0;
        const uint32_t r = xsdk_xam_wait(&sys_ov_, 0, &len);
        if (r == ERROR_IO_INCOMPLETE)
            return;
        sys_kb_active_ = false;
        if (r != ERROR_SUCCESS) {
            xsdk_log_write("keyboard: system keyboard closed without text (0x%08X)", static_cast<unsigned>(r));
            return;
        }
        std::string out;
        for (size_t i = 0; i < 256 && sys_text_[i] != 0; i++) {
            const uint32_t u = sys_text_[i];
            if (u < 0x80) {
                out += static_cast<char>(u);
            } else if (u < 0x800) {
                out += static_cast<char>(0xC0 | (u >> 6));
                out += static_cast<char>(0x80 | (u & 0x3F));
            } else {
                out += static_cast<char>(0xE0 | (u >> 12));
                out += static_cast<char>(0x80 | ((u >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (u & 0x3F));
            }
        }
        xsdk_log_write("keyboard: system keyboard returned %u characters", static_cast<unsigned>(out.size()));
        edit_ = out;
        submit();
    }

    // A USB keyboard (or chatpad), read through XamInputGetKeystroke.
    void poll_physical_keyboard()
    {
        struct Stroke {
            uint16_t vk;
            uint16_t unicode;
            uint16_t flags;
            uint8_t user;
            uint8_t hid;
        };
        static uint32_t last_result = 0xFFFFFFFFu;
        static int logged = 0;
        for (int n = 0; n < 16; n++) {
            Stroke k = {};
            const uint32_t r = XamInputGetKeystroke(0xFF, 0xFF, &k);
            if (r != last_result) {
                last_result = r;
                xsdk_log_write("keyboard: XamInputGetKeystroke returned 0x%08X", static_cast<unsigned>(r));
            }
            if (r != 0)
                break;
            if (logged < 25) {
                logged++;
                xsdk_log_write("keyboard: key vk=0x%04X unicode=0x%04X flags=0x%04X hid=0x%02X", k.vk, k.unicode,
                               k.flags, k.hid);
            }
            if (!settings_physical_keyboard() || settings_open())
                continue;
            if ((k.flags & 0x0001) == 0 || k.vk >= 0x5000) // key-down only; ignore controller buttons
                continue;
            const uint16_t vk = k.vk;
            const bool printable = k.unicode >= 32 && k.unicode < 127;
            if (kb_open_) {
                if (vk == 0x1B)
                    kb_open_ = false;
                else if (vk == 0x0D)
                    submit();
                else if (vk == 0x08 || vk == 0x2E) {
                    if (!edit_.empty())
                        edit_.pop_back();
                } else if (printable)
                    append(std::string(1, static_cast<char>(k.unicode)));
                continue;
            }
            const float step = 36.0f;
            switch (vk) {
            case 0x25: cursor_x_ = std::max(cursor_x_ - step, 0.0f); hover_dirty_ = true; break;
            case 0x27: cursor_x_ = std::min(cursor_x_ + step, w_ - 1.0f); hover_dirty_ = true; break;
            case 0x26:
                if (cursor_y_ - step < kBar && scroll_ > 0.0f) {
                    scroll_ -= 90.0f;
                    clamp_scroll();
                } else {
                    cursor_y_ = std::max(cursor_y_ - step, 0.0f);
                }
                hover_dirty_ = true;
                break;
            case 0x28:
                if (cursor_y_ + step > h_ - kFooter && cursor_y_ >= kBar) {
                    scroll_ += 90.0f;
                    clamp_scroll();
                } else {
                    cursor_y_ = std::min(cursor_y_ + step, h_ - 1.0f);
                }
                hover_dirty_ = true;
                break;
            case 0x0D: click(); break;
            case 0x20:
            case 0x22: scroll_ += area_h_ - 48.0f; clamp_scroll(); hover_dirty_ = true; break;
            case 0x21: scroll_ -= area_h_ - 48.0f; clamp_scroll(); hover_dirty_ = true; break;
            case 0x24: scroll_ = 0.0f; clamp_scroll(); hover_dirty_ = true; break;
            case 0x23: scroll_ = page_.content_height; clamp_scroll(); hover_dirty_ = true; break;
            case 0x1B:
            case 0x08: go_back(); break;
            case 0x74: reload(); break;
            default:
                if (printable)
                    open_keyboard(std::string(1, static_cast<char>(k.unicode)));
                break;
            }
        }
    }

    void open_keyboard(const std::string &initial)
    {
        if (settings_system_keyboard() && start_system_keyboard(initial))
            return;
        kb_open_ = true;
        edit_ = initial;
        shift_ = false;
        kb_row_ = 1;
        kb_col_ = 0;
        last_dir_ = 4;
    }

    void append(const std::string &text)
    {
        if (edit_.size() + text.size() <= kMaxEditChars)
            edit_ += text;
    }

    void submit()
    {
        kb_open_ = false;
        if (kb_target_ != 0) {
            settings_set_text(kb_target_, trim(edit_));
            kb_target_ = 0;
            settings_resume();
            return;
        }
        const std::string url = address_to_url(edit_);
        if (url.empty())
            return;
        xsdk_log_write("address: \"%s\" -> %s", edit_.c_str(), url.c_str());
        navigate(url, Nav::Push);
    }

    void press_key(const KeyDef &key)
    {
        switch (key.action) {
        case K_INSERT: {
            char c = key.ch;
            if (shift_ && isalpha(static_cast<unsigned char>(c)))
                c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
            append(std::string(1, c));
            shift_ = false;
            break;
        }
        case K_SHIFT:
            shift_ = !shift_;
            break;
        case K_SPACE:
            append(" ");
            break;
        case K_DOTCOM:
            append(".com");
            break;
        case K_BACKSPACE:
            if (!edit_.empty())
                edit_.pop_back();
            break;
        case K_CLEAR:
            edit_.clear();
            break;
        case K_CANCEL:
            kb_open_ = false;
            break;
        case K_GO:
            submit();
            break;
        }
    }

    Rect key_rect(int row, int col) const
    {
        const float unit = 76.0f;
        const float key_h = 54.0f;
        const float gap = 6.0f;
        const float panel_w = unit * 12.0f + 40.0f;
        const float x0 = (w_ - panel_w) * 0.5f + 20.0f;
        const float y0 = 96.0f + 20.0f + 56.0f + 22.0f;
        float x = x0;
        for (int c = 0; c < col; c++)
            x += keys_[static_cast<size_t>(row)][static_cast<size_t>(c)].units * unit;
        const float width = keys_[static_cast<size_t>(row)][static_cast<size_t>(col)].units * unit;
        return Rect{x + gap * 0.5f, y0 + static_cast<float>(row) * (key_h + gap), width - gap, key_h};
    }

    void kb_move(int dx, int dy)
    {
        const int rows = static_cast<int>(keys_.size());
        if (dx != 0) {
            const int n = static_cast<int>(keys_[static_cast<size_t>(kb_row_)].size());
            kb_col_ = (kb_col_ + dx + n) % n;
        }
        if (dy != 0) {
            const int new_row = std::min(std::max(kb_row_ + dy, 0), rows - 1);
            if (new_row == kb_row_)
                return;
            const Rect cur = key_rect(kb_row_, kb_col_);
            const float center = cur.x + cur.w * 0.5f;
            int best = 0;
            float best_distance = FLT_MAX;
            const int n = static_cast<int>(keys_[static_cast<size_t>(new_row)].size());
            for (int c = 0; c < n; c++) {
                const Rect r = key_rect(new_row, c);
                const float distance = std::fabs(r.x + r.w * 0.5f - center);
                if (distance < best_distance) {
                    best_distance = distance;
                    best = c;
                }
            }
            kb_row_ = new_row;
            kb_col_ = best;
        }
    }

    void update_keyboard(uint32_t pressed, float lx, float ly, double now)
    {
        if (pressed & BTN_B) {
            kb_open_ = false;
            return;
        }
        if (pressed & BTN_START) {
            submit();
            return;
        }
        if (pressed & BTN_X && !edit_.empty())
            edit_.pop_back();
        if (pressed & BTN_Y)
            append(" ");
        if (pressed & BTN_RB)
            shift_ = !shift_;
        if (pressed & BTN_A) {
            press_key(keys_[static_cast<size_t>(kb_row_)][static_cast<size_t>(kb_col_)]);
            return;
        }
        int dx = 0;
        int dy = 0;
        if (pressed & BTN_LEFT)
            dx = -1;
        if (pressed & BTN_RIGHT)
            dx = 1;
        if (pressed & BTN_UP)
            dy = -1;
        if (pressed & BTN_DOWN)
            dy = 1;
        // The left stick moves one key per push, then repeats while held.
        int sdx = 0;
        int sdy = 0;
        if (std::fabs(lx) > 0.5f || std::fabs(ly) > 0.5f) {
            if (std::fabs(lx) >= std::fabs(ly))
                sdx = lx > 0.0f ? 1 : -1;
            else
                sdy = ly > 0.0f ? -1 : 1;
        }
        if (sdx != 0 || sdy != 0) {
            const int code = (sdx + 1) * 3 + (sdy + 1);
            if (code != last_dir_) {
                dx = sdx;
                dy = sdy;
                next_repeat_ = now + 0.38;
            } else if (now >= next_repeat_) {
                dx = sdx;
                dy = sdy;
                next_repeat_ = now + 0.12;
            }
            last_dir_ = code;
        } else {
            last_dir_ = 4;
        }
        if (dx != 0 || dy != 0)
            kb_move(dx, dy);
    }

    // ---------------------------------------------------------------- drawing

    void draw_page(ImDrawList *dl)
    {
        if (cert_.active) {
            draw_cert_warning(dl);
            return;
        }
        if (!page_.doc) {
            dl->AddRectFilled(ImVec2(0, kBar), ImVec2(w_, h_ - kFooter), IM_COL32(16, 20, 24, 255));
            dl->AddText(ImGui::GetFont(), 28.0f, ImVec2(60, h_ * 0.45f), IM_COL32(220, 228, 240, 255),
                        loading_ ? ("Loading " + pending_url_ + " ...").c_str() : "Nothing to show.");
            return;
        }
        dl->AddRectFilled(ImVec2(0, kBar), ImVec2(w_, h_ - kFooter), IM_COL32(255, 255, 255, 255));
        dl->PushClipRect(ImVec2(0, kBar), ImVec2(w_, h_ - kFooter), true);
        page_.container.cull_top = kBar - 60.0f;
        page_.container.cull_bottom = h_ - kFooter + 60.0f;
        page_.container.begin_draw(dl);
        const double t_draw = now_seconds();
        page_.doc->draw(reinterpret_cast<litehtml::uint_ptr>(dl), px(0.0f), px(kBar - scroll_), nullptr);
        draw_ms_ = draw_ms_ * 0.9 + (now_seconds() - t_draw) * 1000.0 * 0.1;
        page_.container.end_draw();
        dl->PopClipRect();

        if (page_.content_height > area_h_) {
            dl->AddRectFilled(ImVec2(w_ - kScrollBar, kBar), ImVec2(w_, kBar + area_h_),
                         theme_mix(theme_current().toolbar, IM_COL32(0, 0, 0, 255), 0.3f));
            const float thumb_h = std::max(30.0f, area_h_ * area_h_ / page_.content_height);
            const float max_scroll = page_.content_height - area_h_;
            const float thumb_y = kBar + (scroll_ / max_scroll) * (area_h_ - thumb_h);
            dl->AddRectFilled(ImVec2(w_ - kScrollBar + 2, thumb_y), ImVec2(w_ - 2, thumb_y + thumb_h),
                              theme_current().accent, 4.0f);
        }
    }

    static ImU32 col_alpha(ImU32 c, unsigned a)
    {
        return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | ((a & 255u) << IM_COL32_A_SHIFT);
    }
    ImU32 panel_col(ImU32 c) const
    {
        return col_alpha(c, static_cast<unsigned>(255 * settings_panel_opacity() / 100));
    }
    void draw_shimmer(ImDrawList *dl, float y0, float y1, double now)
    {
        if (!settings_anim_bg())
            return;
        const float band = 320.0f;
        const float x = static_cast<float>(std::fmod(now * 45.0, static_cast<double>(w_ + band))) - band;
        const ImU32 acc = theme_current().accent;
        const ImU32 clear = col_alpha(acc, 0);
        const ImU32 soft = col_alpha(acc, 46);
        dl->PushClipRect(ImVec2(0, y0), ImVec2(w_, y1), true);
        dl->AddRectFilledMultiColor(ImVec2(x, y0), ImVec2(x + band * 0.5f, y1), clear, soft, soft, clear);
        dl->AddRectFilledMultiColor(ImVec2(x + band * 0.5f, y0), ImVec2(x + band, y1), soft, clear, clear, soft);
        dl->PopClipRect();
    }
    void draw_loading(ImDrawList *dl, double now)
    {
        const int mode = settings_load_anim();
        const ImU32 acc = theme_current().accent;
        const float cx = w_ * 0.5f, cy = kBar + 70.0f;
        if (mode == 0) {
            const float t = static_cast<float>(std::fmod(now * 0.9, 1.0));
            const float x = t * (w_ + 200.0f) - 200.0f;
            dl->AddRectFilled(ImVec2(std::max(x, 0.0f), kBar - 4), ImVec2(std::min(x + 200.0f, w_), kBar - 2),
                              theme_mix(acc, IM_COL32(255, 255, 255, 255), 0.4f));
        } else if (mode == 1) {
            for (int i = 0; i < 3; i++) {
                const float k = std::max(0.0f, std::sin(static_cast<float>(now) * 6.0f - static_cast<float>(i) * 0.9f));
                dl->AddCircleFilled(ImVec2(cx + (static_cast<float>(i) - 1.0f) * 24.0f, cy), 5.0f + 5.0f * k, acc);
            }
        } else if (mode == 2) {
            const int head = static_cast<int>(now * 10.0) % 8;
            for (int i = 0; i < 8; i++) {
                const float ang = static_cast<float>(i) * 0.7853982f;
                const int age = (head - i + 8) % 8;
                dl->AddCircleFilled(ImVec2(cx + std::cos(ang) * 18.0f, cy + std::sin(ang) * 18.0f), 4.0f,
                                    col_alpha(acc, static_cast<unsigned>(255 - age * 28)));
            }
        } else {
            const float k = 0.5f + 0.5f * std::sin(static_cast<float>(now) * 4.0f);
            dl->AddRectFilled(ImVec2(0, kBar - 4), ImVec2(w_, kBar - 2), col_alpha(acc, static_cast<unsigned>(70.0f + 185.0f * k)));
        }
    }

    void draw_toolbar(ImDrawList *dl, double now)
    {
        ImFont *font = ImGui::GetFont();
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(w_, kBar), panel_col(theme_current().toolbar));
        draw_shimmer(dl, 0.0f, kBar - 2.0f, now);
        dl->AddRectFilled(ImVec2(0, kBar - 2), ImVec2(w_, kBar), theme_current().accent);
        const char *labels[ID_COUNT] = {"Back", "Fwd", "Reload", "Home", ""};
        for (int id = 0; id < ID_COUNT; id++) {
            const Rect r = toolbar_rect(id);
            const bool hot = !kb_open_ && r.contains(cursor_x_, cursor_y_);
            bool enabled = true;
            if (id == ID_BACK)
                enabled = hist_index_ > 0;
            if (id == ID_FWD)
                enabled = hist_index_ + 1 < static_cast<int>(history_.size());
            const ImU32 bg = hot ? theme_mix(theme_current().toolbar, theme_current().accent, 0.55f)
                                 : theme_mix(theme_current().toolbar, theme_current().text, 0.12f);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 8.0f);
            if (id == ID_ADDRESS) {
                dl->PushClipRect(ImVec2(r.x + 12, r.y), ImVec2(r.x + r.w - 150, r.y + r.h), true);
                const std::string &shown = loading_ ? pending_url_ : url_;
                dl->AddText(font, 24.0f, ImVec2(r.x + 14, r.y + 10), theme_current().text, shown.c_str());
                dl->PopClipRect();
                if (loading_) {
                    const int dots = static_cast<int>(now * 3.0) % 4;
                    const std::string text = std::string("Loading") + std::string(static_cast<size_t>(dots), '.');
                    dl->AddText(font, 24.0f, ImVec2(r.x + r.w - 140, r.y + 10), theme_current().accent,
                                text.c_str());
                } else {
                    if (page_insecure_)
                        dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 170, r.y + 12), IM_COL32(255, 90, 80, 255),
                                    "NOT VERIFIED");
                    else
                        dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 130, r.y + 12), theme_mix(theme_current().toolbar, theme_current().text, 0.5f),
                                    "Y: keyboard");
                }
            } else {
                const ImVec2 size = font->CalcTextSizeA(24.0f, FLT_MAX, 0.0f, labels[id]);
                dl->AddText(font, 24.0f, ImVec2(r.x + (r.w - size.x) * 0.5f, r.y + 10),
                            enabled ? theme_current().text : theme_mix(theme_current().toolbar, theme_current().text, 0.35f),
                            labels[id]);
            }
        }
        {
            const Rect r = settings_btn_rect();
            const bool hot = !kb_open_ && r.contains(cursor_x_, cursor_y_);
            const ImU32 bg = hot ? theme_mix(theme_current().toolbar, theme_current().accent, 0.55f)
                                 : theme_mix(theme_current().toolbar, theme_current().text, 0.12f);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 8.0f);
            const ImVec2 size = font->CalcTextSizeA(24.0f, FLT_MAX, 0.0f, "Settings");
            dl->AddText(font, 24.0f, ImVec2(r.x + (r.w - size.x) * 0.5f, r.y + 10), theme_current().text, "Settings");
        }
        if (loading_)
            draw_loading(dl, now);
    }

    void draw_footer(ImDrawList *dl)
    {
        ImFont *font = ImGui::GetFont();
        dl->AddRectFilled(ImVec2(0, h_ - kFooter), ImVec2(w_, h_), panel_col(theme_current().toolbar));
        draw_shimmer(dl, h_ - kFooter, h_, now_seconds());
        const char *hint = "A click   B stop/back   X reload   Y keyboard   LB/RB history   Start home   R-stick scroll";
        const ImVec2 hint_size = font->CalcTextSizeA(18.0f, FLT_MAX, 0.0f, hint);
        const float hint_x = w_ - hint_size.x - 16.0f;
        if (settings_show_hints())
            dl->AddText(font, 18.0f, ImVec2(hint_x, h_ - kFooter + 11), theme_mix(theme_current().toolbar, theme_current().text, 0.5f), hint);
        std::string status = status_;
        const size_t pending = images_->queued_count();
        if (pending > 0)
            status += "  |  loading " + num(static_cast<long>(pending)) + " pictures";
        dl->PushClipRect(ImVec2(0, h_ - kFooter), ImVec2(hint_x - 10.0f, h_), true);
        dl->AddText(font, 20.0f, ImVec2(16, h_ - kFooter + 10), theme_mix(theme_current().toolbar, theme_current().text, 0.75f), status.c_str());
        dl->PopClipRect();
    }

    void draw_keyboard(ImDrawList *dl, double now)
    {
        ImFont *font = ImGui::GetFont();
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(w_, h_), IM_COL32(0, 0, 0, 175));
        const float unit = 76.0f;
        const float panel_w = unit * 12.0f + 40.0f;
        const float px0 = (w_ - panel_w) * 0.5f;
        const float py0 = 96.0f;
        const float panel_h = 20.0f + 56.0f + 22.0f + 5.0f * 60.0f + 62.0f;
        dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + panel_w, py0 + panel_h), theme_mix(theme_current().toolbar, IM_COL32(0, 0, 0, 255), 0.25f), 14.0f);

        const Rect field{px0 + 20.0f, py0 + 20.0f, panel_w - 40.0f, 56.0f};
        dl->AddRectFilled(ImVec2(field.x, field.y), ImVec2(field.x + field.w, field.y + field.h),
                          theme_mix(theme_current().toolbar, IM_COL32(0, 0, 0, 255), 0.6f), 8.0f);
        dl->AddRect(ImVec2(field.x, field.y), ImVec2(field.x + field.w, field.y + field.h),
                    theme_current().accent, 8.0f, 0, 2.0f);
        std::string shown = edit_;
        if (static_cast<int>(now * 2.0) % 2 == 0)
            shown += "_";
        const ImVec2 text_size = font->CalcTextSizeA(30.0f, FLT_MAX, 0.0f, shown.c_str());
        const float offset = text_size.x > field.w - 28.0f ? text_size.x - (field.w - 28.0f) : 0.0f; // keep the end visible
        dl->PushClipRect(ImVec2(field.x + 8, field.y), ImVec2(field.x + field.w - 8, field.y + field.h), true);
        dl->AddText(font, 30.0f, ImVec2(field.x + 14.0f - offset, field.y + 12.0f), theme_current().text,
                    shown.c_str());
        dl->PopClipRect();

        for (int row = 0; row < static_cast<int>(keys_.size()); row++) {
            for (int col = 0; col < static_cast<int>(keys_[static_cast<size_t>(row)].size()); col++) {
                const KeyDef &key = keys_[static_cast<size_t>(row)][static_cast<size_t>(col)];
                const Rect r = key_rect(row, col);
                const bool selected = row == kb_row_ && col == kb_col_;
                ImU32 bg = selected ? theme_current().accent : theme_mix(theme_current().toolbar, theme_current().text, 0.14f);
                if (key.action == K_GO)
                    bg = selected ? theme_current().accent : theme_mix(theme_current().accent, IM_COL32(0, 0, 0, 255), 0.45f);
                if (key.action == K_SHIFT && shift_)
                    bg = theme_mix(theme_current().accent, IM_COL32(0, 0, 0, 255), 0.3f);
                dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 8.0f);
                char single[2] = {0, 0};
                const char *label = key.label;
                if (!label) {
                    char c = key.ch;
                    if (shift_ && isalpha(static_cast<unsigned char>(c)))
                        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
                    single[0] = c;
                    label = single;
                }
                const ImVec2 size = font->CalcTextSizeA(26.0f, FLT_MAX, 0.0f, label);
                dl->AddText(font, 26.0f, ImVec2(r.x + (r.w - size.x) * 0.5f, r.y + (r.h - size.y) * 0.5f),
                            theme_current().text, label);
            }
        }
        const char *hint = "Left stick / D-pad: move    A: type    X: backspace    Y: space    RB: shift    Start: go    B: cancel";
        const ImVec2 hint_size = font->CalcTextSizeA(18.0f, FLT_MAX, 0.0f, hint);
        dl->AddText(font, 18.0f, ImVec2((w_ - hint_size.x) * 0.5f, py0 + panel_h + 14.0f),
                    theme_mix(theme_current().toolbar, theme_current().text, 0.6f), hint);
    }

    Rect cert_button(int index) const
    {
        const float bw = 440.0f;
        const float bh = 64.0f;
        const float y = h_ - kFooter - 150.0f;
        const float x = index == 0 ? 80.0f : 80.0f + bw + 40.0f;
        return Rect{x, y, bw, bh};
    }

    void click_cert_warning()
    {
        if (cert_button(0).contains(cursor_x_, cursor_y_)) {
            cert_.active = false;
            if (hist_index_ > 0)
                go_back();
            else
                navigate(home_target(), Nav::Push);
            return;
        }
        if (cert_button(1).contains(cursor_x_, cursor_y_)) {
            const std::string host = cert_.host;
            const std::string url = cert_.url;
            xsdk_log_write("security: the person chose to continue to %s despite its certificate problems "
                           "(this session only)", host.c_str());
            http_allow_insecure_host(host);
            cert_.active = false;
            navigate(url, Nav::Reload, 0.0f);
        }
    }

    void draw_cert_warning(ImDrawList *dl)
    {
        ImFont *font = ImGui::GetFont();
        dl->AddRectFilled(ImVec2(0, kBar), ImVec2(w_, h_ - kFooter), IM_COL32(44, 14, 16, 255));
        const float x = 80.0f;
        const float wrap = w_ - 160.0f;
        float y = kBar + 36.0f;
        dl->AddText(font, 40.0f, ImVec2(x, y), IM_COL32(255, 128, 116, 255), "Your connection is not private");
        y += 62.0f;
        const std::string lines[3] = {
            "The security certificate of " + cert_.host + " could not be verified, so the page was not loaded.",
            cert_.reason,
            "If you continue, anyone on your network could read or change what you send and receive, including "
            "passwords. Only continue for a site you control or fully trust. This choice lasts until you close "
            "the browser."};
        for (const std::string &line : lines) {
            dl->AddText(font, 24.0f, ImVec2(x, y), IM_COL32(236, 226, 226, 255), line.c_str(), nullptr, wrap);
            const ImVec2 size = font->CalcTextSizeA(24.0f, FLT_MAX, wrap, line.c_str());
            y += size.y + 16.0f;
        }
        const char *labels[2] = {"Go back to safety", "Continue anyway (not safe)"};
        for (int i = 0; i < 2; i++) {
            const Rect r = cert_button(i);
            const bool hot = r.contains(cursor_x_, cursor_y_);
            ImU32 bg;
            if (i == 0)
                bg = hot ? IM_COL32(70, 130, 230, 255) : IM_COL32(50, 100, 190, 255);
            else
                bg = hot ? IM_COL32(150, 50, 46, 255) : IM_COL32(86, 34, 34, 255);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 10.0f);
            const ImVec2 size = font->CalcTextSizeA(28.0f, FLT_MAX, 0.0f, labels[i]);
            dl->AddText(font, 28.0f, ImVec2(r.x + (r.w - size.x) * 0.5f, r.y + (r.h - size.y) * 0.5f),
                        IM_COL32(245, 245, 250, 255), labels[i]);
        }
        draw_cursor(dl);
    }

    void draw_diag(ImDrawList *dl, double now)
    {
        (void)now;
        char text[320];
        const double fps = frame_ms_ > 0.01 ? 1000.0 / frame_ms_ : 0.0;
        snprintf(text, sizeof text,
                 "%.0f fps  |  frame %.1f ms  |  page draw (CPU) %.1f ms  |  %d vertices  |  page %.0f px  |  "
                 "pictures queued %u",
                 fps, frame_ms_, draw_ms_, dl->VtxBuffer.Size, page_.content_height,
                 static_cast<unsigned>(images_->queued_count()));
        const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(20.0f, FLT_MAX, 0.0f, text);
        dl->AddRectFilled(ImVec2(8, kBar + 8), ImVec2(24 + size.x, kBar + 40), IM_COL32(0, 0, 0, 200), 6.0f);
        dl->AddText(ImGui::GetFont(), 20.0f, ImVec2(16, kBar + 12), IM_COL32(120, 255, 140, 255), text);
    }

    void draw_cursor(ImDrawList *dl)
    {
        const bool pointer = page_.container.cursor == "pointer" && cursor_y_ >= kBar && cursor_y_ < h_ - kFooter;
        settings_draw_cursor(dl, cursor_x_, cursor_y_, pointer);
    }

    // ---------------------------------------------------------------- tabs
    struct Tab {
        int id = 0;
        std::string url, title;
        std::vector<HistoryEntry> hist;
        int idx = -1;
        float scroll = 0.0f;
        bool pinned = false;
        bool priv = false;
    };
    std::vector<Tab> tabs_;
    std::vector<Tab> closed_tabs_;
    int cur_tab_ = 0;
    int next_tab_id_ = 1;

    float tab_h() const { return 30.0f; }
    void ensure_tabs()
    {
        if (tabs_.empty()) {
            Tab t;
            t.id = next_tab_id_++;
            tabs_.push_back(t);
            cur_tab_ = 0;
        }
    }
    bool cur_private()
    {
        ensure_tabs();
        return tabs_[(size_t)cur_tab_].priv;
    }
    void save_tab()
    {
        ensure_tabs();
        Tab &t = tabs_[(size_t)cur_tab_];
        if (!url_.empty())
            t.url = url_;
        t.hist = history_;
        t.idx = hist_index_;
        t.scroll = scroll_;
        t.title = page_.container.title;
    }
    void load_tab(int i)
    {
        const Tab t = tabs_[(size_t)i];
        history_ = t.hist;
        hist_index_ = t.idx;
        restore_index_ = t.idx;
        if (t.url.empty()) {
            history_.clear();
            hist_index_ = -1;
            navigate(home_target(), Nav::Push);
        } else if (t.hist.empty() || t.idx < 0) {
            history_.clear();
            hist_index_ = -1;
            navigate(t.url, Nav::Push);
        } else {
            navigate(t.url, Nav::History, t.scroll);
        }
    }
    void switch_tab(int i)
    {
        ensure_tabs();
        if (i < 0 || i >= (int)tabs_.size() || i == cur_tab_)
            return;
        cancel_load();
        save_tab();
        cur_tab_ = i;
        load_tab(i);
    }
    void new_tab(const std::string &url)
    {
        ensure_tabs();
        if (tabs_.size() >= 8) {
            status_ = "Tab limit reached (8)";
            return;
        }
        cancel_load();
        save_tab();
        Tab t;
        t.id = next_tab_id_++;
        tabs_.push_back(t);
        cur_tab_ = (int)tabs_.size() - 1;
        history_.clear();
        hist_index_ = -1;
        restore_index_ = -1;
        navigate(url.empty() ? home_target() : url, Nav::Push);
    }
    void duplicate_tab()
    {
        ensure_tabs();
        if (tabs_.size() >= 8) {
            status_ = "Tab limit reached (8)";
            return;
        }
        cancel_load();
        save_tab();
        Tab c = tabs_[(size_t)cur_tab_];
        c.id = next_tab_id_++;
        c.pinned = false;
        tabs_.insert(tabs_.begin() + cur_tab_ + 1, c);
        cur_tab_++;
        load_tab(cur_tab_);
    }
    void close_tab(int i)
    {
        ensure_tabs();
        if (i < 0 || i >= (int)tabs_.size())
            return;
        if (tabs_.size() <= 1) {
            status_ = "This is the last tab";
            return;
        }
        if (tabs_[(size_t)i].pinned) {
            status_ = "Unpin the tab first (Y)";
            return;
        }
        cancel_load();
        save_tab();
        const Tab dead = tabs_[(size_t)i];
        tabs_.erase(tabs_.begin() + i);
        if (dead.priv) {
            cache_.clear();
        } else {
            closed_tabs_.push_back(dead);
            if (closed_tabs_.size() > 10)
                closed_tabs_.erase(closed_tabs_.begin());
        }
        if (i == cur_tab_) {
            cur_tab_ = std::min(i, (int)tabs_.size() - 1);
            load_tab(cur_tab_);
        } else if (i < cur_tab_) {
            cur_tab_--;
        }
    }
    void reopen_closed()
    {
        ensure_tabs();
        if (closed_tabs_.empty()) {
            status_ = "No recently closed tabs";
            return;
        }
        if (tabs_.size() >= 8) {
            status_ = "Tab limit reached (8)";
            return;
        }
        cancel_load();
        save_tab();
        Tab t = closed_tabs_.back();
        closed_tabs_.pop_back();
        t.id = next_tab_id_++;
        t.pinned = false;
        tabs_.push_back(t);
        cur_tab_ = (int)tabs_.size() - 1;
        load_tab(cur_tab_);
    }
    void toggle_pin(int i)
    {
        ensure_tabs();
        if (i < 0 || i >= (int)tabs_.size())
            return;
        save_tab();
        const int cur_id = tabs_[(size_t)cur_tab_].id;
        Tab t = tabs_[(size_t)i];
        t.pinned = !t.pinned;
        tabs_.erase(tabs_.begin() + i);
        size_t pos = 0;
        while (pos < tabs_.size() && tabs_[pos].pinned)
            pos++;
        tabs_.insert(tabs_.begin() + (long)pos, t);
        for (size_t k = 0; k < tabs_.size(); k++)
            if (tabs_[k].id == cur_id)
                cur_tab_ = (int)k;
        status_ = t.pinned ? "Tab pinned" : "Tab unpinned";
    }
    void toggle_private()
    {
        ensure_tabs();
        Tab &t = tabs_[(size_t)cur_tab_];
        t.priv = !t.priv;
        status_ = t.priv ? "Private tab: nothing from it is saved" : "Private mode off for this tab";
    }

    float tab_width(int i) const
    {
        if (tabs_[(size_t)i].pinned)
            return 64.0f;
        int pinned = 0;
        for (const Tab &t : tabs_)
            if (t.pinned)
                pinned++;
        const int others = (int)tabs_.size() - pinned;
        const float avail = w_ - 330.0f - 64.0f * (float)pinned;
        const float wv = others > 0 ? avail / (float)others : 160.0f;
        return std::min(std::max(wv, 70.0f), 180.0f);
    }
    Rect tab_rect(int i) const
    {
        float x = 4.0f;
        for (int k = 0; k < i; k++)
            x += tab_width(k) + 3.0f;
        return Rect{x, kBar + 2.0f, tab_width(i), tab_h() - 4.0f};
    }
    Rect strip_extra(int which) const
    {
        float x = 4.0f;
        for (int k = 0; k < (int)tabs_.size(); k++)
            x += tab_width(k) + 3.0f;
        static const float wd[3] = {34.0f, 64.0f, 78.0f};
        for (int k = 0; k < which; k++)
            x += wd[k] + 4.0f;
        return Rect{x, kBar + 2.0f, wd[which], tab_h() - 4.0f};
    }
    bool strip_visible()
    {
        ensure_tabs();
        if (kb_open_)
            return false;
        return tabs_.size() > 1 || (cursor_y_ >= kBar && cursor_y_ < kBar + tab_h());
    }
    bool cursor_on_strip()
    {
        return strip_visible() && cursor_y_ >= kBar && cursor_y_ < kBar + tab_h();
    }
    // kind: 0 nothing, 1 a tab, 2 plus, 3 undo, 4 private
    int strip_hit(int &kind)
    {
        kind = 0;
        if (!cursor_on_strip())
            return -1;
        for (int i = 0; i < (int)tabs_.size(); i++) {
            if (tab_rect(i).contains(cursor_x_, cursor_y_)) {
                kind = 1;
                return i;
            }
        }
        if (strip_extra(0).contains(cursor_x_, cursor_y_))
            kind = 2;
        else if (!closed_tabs_.empty() && strip_extra(1).contains(cursor_x_, cursor_y_))
            kind = 3;
        else if (strip_extra(2).contains(cursor_x_, cursor_y_))
            kind = 4;
        return -1;
    }
    bool tab_strip_click()
    {
        if (!cursor_on_strip())
            return false;
        int kind = 0;
        const int i = strip_hit(kind);
        if (kind == 1)
            switch_tab(i);
        else if (kind == 2)
            new_tab("");
        else if (kind == 3)
            reopen_closed();
        else if (kind == 4)
            toggle_private();
        return true;
    }
    bool tab_strip_buttons(uint32_t pressed)
    {
        ensure_tabs();
        const int n = (int)tabs_.size();
        if (n > 1) {
            if (pressed & BTN_LEFT) {
                switch_tab((cur_tab_ + n - 1) % n);
                return true;
            }
            if (pressed & BTN_RIGHT) {
                switch_tab((cur_tab_ + 1) % n);
                return true;
            }
        }
        if (!cursor_on_strip())
            return false;
        int kind = 0;
        const int i = strip_hit(kind);
        if (kind != 1)
            return false;
        if (pressed & BTN_X) {
            switch_tab(i);
            duplicate_tab();
            return true;
        }
        if (pressed & BTN_Y) {
            toggle_pin(i);
            return true;
        }
        if (pressed & BTN_B) {
            close_tab(i);
            return true;
        }
        return false;
    }
    void draw_clock(ImDrawList *dl)
    {
        const int mode = settings_clock_mode();
        if (mode == 0)
            return;
        long long t = static_cast<long long>(time(nullptr)) + static_cast<long long>(settings_tz_hours()) * 3600LL;
        long long days = t / 86400LL, rem = t % 86400LL;
        if (rem < 0) {
            rem += 86400LL;
            days--;
        }
        const int hh = static_cast<int>(rem / 3600), mm = static_cast<int>((rem % 3600) / 60);
        long long z = days + 719468LL;
        const long long era = (z >= 0 ? z : z - 146096LL) / 146097LL;
        const unsigned doe = static_cast<unsigned>(z - era * 146097LL);
        const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        long long y = static_cast<long long>(yoe) + era * 400LL;
        const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const unsigned mp = (5 * doy + 2) / 153;
        const unsigned d = doy - (153 * mp + 2) / 5 + 1;
        const unsigned mo = mp < 10 ? mp + 3 : mp - 9;
        if (mo <= 2)
            y++;
        const int wd = static_cast<int>((((days % 7) + 7) + 4) % 7);
        static const char *const kDay[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        static const char *const kMon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        char buf[64];
        if (mode == 1) {
            snprintf(buf, sizeof buf, "%02d:%02d  %s %s %u", hh, mm, kDay[wd], kMon[mo - 1], d);
        } else {
            const int h12 = (hh % 12 == 0) ? 12 : hh % 12;
            snprintf(buf, sizeof buf, "%d:%02d %s  %s %s %u", h12, mm, hh < 12 ? "AM" : "PM", kDay[wd], kMon[mo - 1], d);
        }
        ImFont *font = ImGui::GetFont();
        const Theme &th = theme_current();
        const ImVec2 sz = font->CalcTextSizeA(16.0f, FLT_MAX, 0.0f, buf);
        const float x = w_ - sz.x - 14.0f, yy = 4.0f;
        dl->AddRectFilled(ImVec2(x - 6, yy - 1), ImVec2(x + sz.x + 6, yy + sz.y + 2), th.toolbar, 5.0f);
        dl->AddText(font, 16.0f, ImVec2(x, yy), th.text, buf);
    }
    void draw_tab_strip(ImDrawList *dl)
    {
        if (!strip_visible())
            return;
        ImFont *font = ImGui::GetFont();
        const Theme &th = theme_current();
        auto dark_text = [](ImU32 c) {
            const int r = (c >> IM_COL32_R_SHIFT) & 255, g = (c >> IM_COL32_G_SHIFT) & 255,
                      b = (c >> IM_COL32_B_SHIFT) & 255;
            return (r * 299 + g * 587 + b * 114) / 1000 > 150;
        };
        dl->AddRectFilled(ImVec2(0, kBar), ImVec2(w_, kBar + tab_h()), panel_col(th.toolbar));
        for (int i = 0; i < (int)tabs_.size(); i++) {
            const Rect r = tab_rect(i);
            const Tab &t = tabs_[(size_t)i];
            const bool cur = i == cur_tab_;
            const bool hot = r.contains(cursor_x_, cursor_y_);
            ImU32 bg = cur ? th.accent : theme_mix(th.toolbar, th.text, hot ? 0.28f : 0.12f);
            if (t.priv && !cur)
                bg = theme_mix(bg, IM_COL32(150, 60, 200, 255), 0.5f);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 6.0f);
            const std::string &ttl = cur ? page_.container.title : t.title;
            std::string label = trim(!ttl.empty() ? ttl : (cur ? url_ : t.url));
            for (char &ch : label)
                if ((unsigned char)ch < 32)
                    ch = ' ';
            label = std::string(t.pinned ? "* " : "") + (t.priv ? "[P] " : "") + label;
            const ImU32 tc = cur ? (dark_text(th.accent) ? IM_COL32(0, 0, 0, 255) : IM_COL32(255, 255, 255, 255)) : th.text;
            dl->PushClipRect(ImVec2(r.x + 6, r.y), ImVec2(r.x + r.w - 4, r.y + r.h), true);
            dl->AddText(font, 17.0f, ImVec2(r.x + 8, r.y + 3), tc, label.c_str());
            dl->PopClipRect();
        }
        const char *names[3] = {"+", "Undo", "Private"};
        for (int k = 0; k < 3; k++) {
            if (k == 1 && closed_tabs_.empty())
                continue;
            const Rect r = strip_extra(k);
            const bool on = k == 2 && tabs_[(size_t)cur_tab_].priv;
            const bool hot = r.contains(cursor_x_, cursor_y_);
            ImU32 bg = on ? IM_COL32(150, 60, 200, 255) : theme_mix(th.toolbar, th.text, hot ? 0.28f : 0.12f);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 6.0f);
            const ImVec2 sz = font->CalcTextSizeA(17.0f, FLT_MAX, 0.0f, names[k]);
            dl->AddText(font, 17.0f, ImVec2(r.x + (r.w - sz.x) * 0.5f, r.y + 3), on ? IM_COL32(255, 255, 255, 255) : th.text,
                        names[k]);
        }
        if (cursor_on_strip()) {
            const char *hint = "A open   X copy   Y pin   B close   D-pad L/R switch";
            const ImVec2 sz = font->CalcTextSizeA(15.0f, FLT_MAX, 0.0f, hint);
            const float hx = w_ - sz.x - 12.0f;
            if (hx > strip_extra(2).x + strip_extra(2).w + 10.0f)
                dl->AddText(font, 15.0f, ImVec2(hx, kBar + 7), theme_mix(th.toolbar, th.text, 0.6f), hint);
        }
    }

    void save_session()
    {
        ensure_tabs();
        save_tab();
        FILE *f = fopen("game:\\session.txt", "w");
        if (!f)
            return;
        int keep_cur = 0, kept = 0;
        for (int i = 0; i < (int)tabs_.size(); i++) {
            const Tab &t = tabs_[(size_t)i];
            if (t.priv || t.url.empty())
                continue;
            if (i == cur_tab_)
                keep_cur = kept;
            kept++;
        }
        fprintf(f, "%d\n", keep_cur);
        for (const Tab &t : tabs_)
            if (!t.priv && !t.url.empty())
                fprintf(f, "%d\t%s\n", t.pinned ? 1 : 0, t.url.c_str());
        fclose(f);
    }
    bool restore_session()
    {
        if (settings_startup_mode() != 1)
            return false;
        FILE *f = fopen("game:\\session.txt", "r");
        if (!f)
            return false;
        char line[1200];
        if (!fgets(line, sizeof line, f)) {
            fclose(f);
            return false;
        }
        const int cur = atoi(line);
        tabs_.clear();
        while (fgets(line, sizeof line, f) && tabs_.size() < 8) {
            std::string ln = line;
            while (!ln.empty() && (ln.back() == '\n' || ln.back() == '\r'))
                ln.pop_back();
            const size_t tb = ln.find('\t');
            if (tb == std::string::npos || tb == 0)
                continue;
            Tab t;
            t.id = next_tab_id_++;
            t.pinned = ln[0] == '1';
            t.url = ln.substr(tb + 1);
            if (!starts_with(t.url, "http"))
                continue;
            tabs_.push_back(t);
        }
        fclose(f);
        if (tabs_.empty())
            return false;
        cur_tab_ = (cur >= 0 && cur < (int)tabs_.size()) ? cur : 0;
        (void)home_target();
        load_tab(cur_tab_);
        xsdk_log_write("tabs: restored %u tabs from the last session", static_cast<unsigned>(tabs_.size()));
        return true;
    }

    // ---------------------------------------------------------------- wallpaper and local files
    std::unique_ptr<XsdkTexture> wall_tex_;
    float wall_u0_ = 0.0f, wall_v0_ = 0.0f, wall_u1_ = 1.0f, wall_v1_ = 1.0f;
    int wall_loaded_ = -1;
    void load_wallpaper()
    {
        const int want = settings_wallpaper();
        if (want == wall_loaded_)
            return;
        wall_loaded_ = want;
        if (wall_tex_) {
            if (g_have_fence)
                (void)xsdk_gpu_wait(g_last_fence, 1000);
            xsdk_texture_free(wall_tex_.get());
            wall_tex_.reset();
        }
        if (want <= 0)
            return;
        static const char *const kExt[5] = {"jpg", "jpeg", "png", "bmp", "gif"};
        std::string bytes, used;
        for (int e = 0; e < 5 && bytes.empty(); e++) {
            char path[200];
            snprintf(path, sizeof path, "\\Device\\Mass0\\360Browse\\wallpapers\\wallpaper%d.%s", want, kExt[e]);
            FILE *f = fopen(path, "rb");
            if (!f)
                continue;
            char buf[8192];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, f)) > 0 && bytes.size() < 12u * 1024u * 1024u)
                bytes.append(buf, n);
            fclose(f);
            used = path;
        }
        if (bytes.empty()) {
            xsdk_log_write("wallpaper: no file named wallpaper%d.jpg/png/bmp/gif in 360Browse\\wallpapers", want);
            return;
        }
        const DecodedImage img = decode_image(bytes);
        if (!img.ok) {
            xsdk_log_write("wallpaper: could not decode %s: %s", used.c_str(), img.error.c_str());
            return;
        }
        std::unique_ptr<XsdkTexture> tex(new XsdkTexture());
        const NTSTATUS status = xsdk_texture_create(tex.get(), XSDK_FORMAT_A8R8G8B8, img.tex_w, img.tex_h, 1, true);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("wallpaper: xsdk_texture_create failed: 0x%08X", static_cast<unsigned>(status));
            return;
        }
        xsdk_texture_upload(tex.get(), 0, img.words.data(), img.tex_w * 4);
        xsdk_gpu_invalidate(tex->address, tex->size_bytes);
        const float U = static_cast<float>(img.pic_w) / static_cast<float>(img.tex_w);
        const float V = static_cast<float>(img.pic_h) / static_cast<float>(img.tex_h);
        const float ia = static_cast<float>(img.pic_w) / static_cast<float>(img.pic_h);
        const float sa = w_ / h_;
        wall_u0_ = 0.0f; wall_v0_ = 0.0f; wall_u1_ = U; wall_v1_ = V;
        if (ia > sa) {
            const float fx = sa / ia;
            wall_u0_ = U * (1.0f - fx) * 0.5f;
            wall_u1_ = U - wall_u0_;
        } else {
            const float fy = ia / sa;
            wall_v0_ = V * (1.0f - fy) * 0.5f;
            wall_v1_ = V - wall_v0_;
        }
        wall_tex_ = std::move(tex);
        xsdk_log_write("wallpaper: loaded %s (%ux%u)", used.c_str(), static_cast<unsigned>(img.pic_w), static_cast<unsigned>(img.pic_h));
    }
    void draw_wallpaper(ImDrawList *dl)
    {
        if (!wall_tex_)
            return;
        const unsigned b = static_cast<unsigned>(255 * settings_wall_dim() / 100);
        dl->AddImage((ImTextureID)(intptr_t)wall_tex_.get(), ImVec2(0, 0), ImVec2(w_, h_), ImVec2(wall_u0_, wall_v0_),
                     ImVec2(wall_u1_, wall_v1_), IM_COL32(b, b, b, 255));
    }
    // file:///name.html opens \Device\Mass0\360Browse\html\name.html
    void open_local_file(const std::string &url, Nav mode, float restore_scroll)
    {
        std::string rel = url.substr(7);
        const size_t cut = rel.find_first_of("?#");
        if (cut != std::string::npos)
            rel.erase(cut);
        while (!rel.empty() && rel[0] == '/')
            rel.erase(0, 1);
        for (char &ch : rel)
            if (ch == '/')
                ch = '\\';
        HttpResult r;
        if (rel.empty() || rel.find("..") != std::string::npos) {
            r.ok = false;
            r.error = "That file address is not allowed";
        } else {
            const std::string path = "\\Device\\Mass0\\360Browse\\html\\" + rel;
            FILE *f = fopen(path.c_str(), "rb");
            if (!f) {
                r.ok = false;
                r.error = "File not found: " + path + " (put it in the html folder inside 360Browse on the USB drive)";
            } else {
                char buf[8192];
                size_t n;
                while ((n = fread(buf, 1, sizeof buf, f)) > 0 && r.body.size() < 8u * 1024u * 1024u)
                    r.body.append(buf, n);
                fclose(f);
                r.ok = true;
                r.status = 200;
                r.final_url = url;
                r.bytes_received = r.body.size();
                const std::string low = lower(rel);
                const bool html = low.size() > 4 && (low.compare(low.size() - 4, 4, ".htm") == 0 ||
                                                     (low.size() > 5 && low.compare(low.size() - 5, 5, ".html") == 0));
                r.content_type = html ? "text/html" : "text/plain";
                xsdk_log_write("nav: opened local file %s (%u bytes)", path.c_str(), static_cast<unsigned>(r.body.size()));
            }
        }
        if (loading_)
            cancel_load();
        pending_url_ = url;
        pending_mode_ = mode;
        pending_scroll_ = restore_scroll;
        loading_ = false;
        finish(r);
    }

    float w_, h_, area_h_;
    Worker *worker_ = nullptr;
    ImageStore *images_ = nullptr;
    Page page_;
    std::string current_html_;
    std::vector<HistoryEntry> history_;
    int hist_index_ = -1;
    int restore_index_ = -1;
    std::deque<CacheEntry> cache_;
    std::string url_;
    std::string status_;
    std::string pending_url_;
    Nav pending_mode_ = Nav::Push;
    float pending_scroll_ = 0.0f;
    bool loading_ = false;
    int load_frames_ = 0;
    uint64_t load_id_ = 0;
    uint64_t next_id_ = 0;
    uint64_t frame_ = 0;
    struct CertWarning {
        bool active = false;
        std::string url;
        std::string host;
        std::string reason;
    } cert_;
    bool page_insecure_ = false;
    bool diag_ = false;
    int kb_target_ = 0;
    bool sys_kb_active_ = false;
    XAM_OVERLAPPED sys_ov_;
    uint16_t sys_text_[256];
    std::string last_noted_url_;
    double buzz_ms_ = 0.0;
    bool buzzing_ = false;
    double frame_ms_ = 16.7;
    double draw_ms_ = 0.0;
    double last_update_now_ = 0.0;
    double last_build_ms_ = 0.0;
    bool relayout_pending_ = false;
    double last_relayout_ = 0.0;
    double last_arrival_ = 0.0;
    float scroll_ = 0.0f;
    float cursor_x_ = 0.0f;
    float cursor_y_ = 0.0f;
    bool hover_dirty_ = false;
    uint32_t prev_buttons_ = 0;
    bool prev_lt_ = false;
    bool prev_rt_ = false;
    bool kb_open_ = false;
    std::string edit_;
    bool shift_ = false;
    int kb_row_ = 1;
    int kb_col_ = 0;
    int last_dir_ = 4;
    double next_repeat_ = 0.0;
    std::vector<std::vector<KeyDef>> keys_;
};

} // namespace

int main()
{
    xsdk_log_write("xbrowser: start (built " __DATE__ " " __TIME__ ")");
#ifdef __OPTIMIZE__
    xsdk_log_write("xbrowser: main.cpp was compiled WITH optimization");
#else
    xsdk_log_write("xbrowser: main.cpp was compiled WITHOUT optimization (-O0)");
#endif
    const NTSTATUS splash = xsdk_splash_show(kSplashMs);
    if (!NT_SUCCESS(splash))
        xsdk_log_write("xbrowser: xsdk_splash_show failed: 0x%08X", static_cast<unsigned>(splash));

    uint32_t width = 0;
    uint32_t height = 0;
    NTSTATUS status = xsdk_gpu_open();
    if (NT_SUCCESS(status))
        status = xsdk_present_open(XSDK_DISPLAY_720P, 2, 1, &width, &height);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("xbrowser: opening the GPU and display failed: 0x%08X", static_cast<unsigned>(status));
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    if (!ImGui_ImplXsdk_Init()) {
        xsdk_log_write("xbrowser: ImGui_ImplXsdk_Init failed");
        return 1;
    }

    settings_load(); // first, so the homepage and search engine apply at startup
    App *app = new App(width, height); // never deleted: a detached network thread may still be running at exit
    double last = now_seconds();

    for (;;) {
        INPUT_STATE input = {};
        const bool have_input = XamInputGetState(0, 0, &input) == ERROR_SUCCESS;
        {
            static bool back_prev = false;
            const bool back_now = have_input && (input.gamepad.buttons & INPUT_GAMEPAD_BACK);
            const bool back_edge = back_now && !back_prev;
            back_prev = back_now;
            if ((back_edge && settings_request_exit()) || settings_wants_quit())
                break;
        }
        if (have_input) {
            const uint32_t mapped = settings_remap_buttons(input.gamepad.buttons);
            if (!settings_open())
                input.gamepad.buttons = static_cast<decltype(input.gamepad.buttons)>(mapped);
        }
        if (have_input)
            ImGui_ImplXsdk_ProcessGamepad(&input.gamepad);

        const double now = now_seconds();
        double dt = now - last;
        last = now;
        if (dt > 0.05)
            dt = 0.05;

        app->poll_network();
        INPUT_GAMEPAD pad_copy = input.gamepad;
        {
            static bool menu_was_open = false;
            static uint32_t held_mask = 0;
            const bool menu_now = settings_open();
            if (menu_was_open && !menu_now)
                held_mask = input.gamepad.buttons;
            menu_was_open = menu_now;
            held_mask &= input.gamepad.buttons;
            pad_copy.buttons &= ~held_mask;
        }
        app->update(have_input && !settings_open() ? &pad_copy : nullptr, dt, now);

        media_update(now);
        ImGui_ImplXsdk_NewFrame(width, height);
        ImGui::NewFrame();
        app->draw(ImGui::GetBackgroundDrawList(), now);
        {
            static uint32_t mprev = 0;
            const uint32_t mb = have_input ? input.gamepad.buttons : 0;
            const uint32_t mp = mb & ~mprev;
            mprev = mb;
            static bool settings_ready = false;
            if (!settings_ready) {
                settings_ready = true;
                settings_load();
            }
            if ((mp & INPUT_GAMEPAD_Y) && settings_open())
                settings_toggle();
            if (mp & 0x0080) // right stick click
                settings_quick_toggle();
            {
                PadState ps;
                if (have_input) {
                    ps.buttons = input.gamepad.buttons;
                    ps.lx = input.gamepad.thumb_lx / 32767.0f;
                    ps.ly = input.gamepad.thumb_ly / 32767.0f;
                    ps.rx = input.gamepad.thumb_rx / 32767.0f;
                    ps.ry = input.gamepad.thumb_ry / 32767.0f;
                }
                settings_update(ps, dt);
            }
            if (!media_active()) {
            } else if (!settings_open()) {
                if (mp & INPUT_GAMEPAD_A)
                    media_toggle_pause(now);
                if (mp & INPUT_GAMEPAD_B)
                    media_stop();
            }
            if (media_active()) {
                MediaView mv;
                if (media_view(mv)) {
                    float sc = 1280.0f / mv.w;
                    if (720.0f / mv.h < sc)
                        sc = 720.0f / mv.h;
                    const float dw = mv.w * sc, dh = mv.h * sc;
                    const float x0 = (1280.0f - dw) * 0.5f, y0 = (720.0f - dh) * 0.5f;
                    ImGui::GetForegroundDrawList()->AddImage((ImTextureID)(intptr_t)mv.tex, ImVec2(x0, y0),
                                                             ImVec2(x0 + dw, y0 + dh), ImVec2(0, 0),
                                                             ImVec2(mv.u1, mv.v1));
                }
                ImGui::GetForegroundDrawList()->AddText(ImVec2(20, 20), IM_COL32_WHITE, media_status().c_str());
            }
            settings_draw(ImGui::GetForegroundDrawList(), 1280.0f, 720.0f, now);
        }
        ImGui::Render();

        uint32_t address = 0;
        status = xsdk_present_begin(&address, kBeginTimeoutMs);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("xbrowser: xsdk_present_begin failed: 0x%08X", static_cast<unsigned>(status));
            break;
        }
        xsdk_gpu_set_target(width, height);
        ImGui_ImplXsdk_RenderDrawData(ImGui::GetDrawData());
        g_last_fence = xsdk_gpu_fence();
        g_have_fence = true;
        xsdk_gpu_resolve(address, width, height, kClearArgb);
        xsdk_present_end();
    }

    app->shutdown();
    ImGui_ImplXsdk_Shutdown();
    ImGui::DestroyContext();
    xsdk_present_close();
    status = xsdk_gpu_close();
    if (!NT_SUCCESS(status))
        xsdk_log_write("xbrowser: xsdk_gpu_close failed: 0x%08X", static_cast<unsigned>(status));
    media_stop();
    xsdk_log_write("xbrowser: done");
    return 0;
}