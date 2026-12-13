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

#include "http.h"
#include "imgdec.h"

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
    return std::string(kSearchUrl) + url_encode(input);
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
    const HttpResult r = http_get(url);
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
    void import_css(std::string &text, const std::string &, std::string &) override { text.clear(); }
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
        navigate(kHomeUrl, Nav::Push);
    }

    void shutdown()
    {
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
    }

    void update(const INPUT_GAMEPAD *pad, double dt, double now)
    {
        frame_++;
        if (last_update_now_ > 0.0)
            frame_ms_ = frame_ms_ * 0.9 + (now - last_update_now_) * 1000.0 * 0.1;
        last_update_now_ = now;
        images_->begin_frame(frame_);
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
                rebuild_for_images();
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
        draw_page(dl);
        draw_toolbar(dl, now);
        draw_footer(dl);
        if (kb_open_)
            draw_keyboard(dl, now);
        else
            draw_cursor(dl);
        if (diag_)
            draw_diag(dl, now);
    }

private:
    // ---------------------------------------------------------------- navigation

    void navigate(const std::string &url, Nav mode, float restore_scroll = 0.0f)
    {
        if (url.empty())
            return;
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
            return Rect{406.0f, y, w_ - 406.0f - 14.0f, h};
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
        if (cert_.active && cursor_y_ >= kBar && cursor_y_ < h_ - kFooter) {
            click_cert_warning();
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
                    navigate(kHomeUrl, Nav::Push);
                else
                    open_keyboard(url_);
                return;
            }
            return;
        }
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
        cursor_x_ = std::min(std::max(cursor_x_ + lx * std::fabs(lx) * kCursorSpeed * fdt, 0.0f), w_ - 1.0f);
        cursor_y_ = std::min(std::max(cursor_y_ - ly * std::fabs(ly) * kCursorSpeed * fdt, 0.0f), h_ - 1.0f);

        const float old_scroll = scroll_;
        scroll_ -= ry * std::fabs(ry) * kScrollSpeed * fdt;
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
            navigate(kHomeUrl, Nav::Push);
        if (pressed & 0x0040) // left stick click shows or hides the diagnostics
            diag_ = !diag_;
    }

    // ---------------------------------------------------------------- input: keyboard

    void open_keyboard(const std::string &initial)
    {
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
            dl->AddRectFilled(ImVec2(w_ - kScrollBar, kBar), ImVec2(w_, kBar + area_h_), IM_COL32(30, 34, 40, 255));
            const float thumb_h = std::max(30.0f, area_h_ * area_h_ / page_.content_height);
            const float max_scroll = page_.content_height - area_h_;
            const float thumb_y = kBar + (scroll_ / max_scroll) * (area_h_ - thumb_h);
            dl->AddRectFilled(ImVec2(w_ - kScrollBar + 2, thumb_y), ImVec2(w_ - 2, thumb_y + thumb_h),
                              IM_COL32(120, 160, 230, 255), 4.0f);
        }
    }

    void draw_toolbar(ImDrawList *dl, double now)
    {
        ImFont *font = ImGui::GetFont();
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(w_, kBar), IM_COL32(24, 28, 34, 255));
        dl->AddRectFilled(ImVec2(0, kBar - 2), ImVec2(w_, kBar), IM_COL32(60, 110, 200, 255));
        const char *labels[ID_COUNT] = {"Back", "Fwd", "Reload", "Home", ""};
        for (int id = 0; id < ID_COUNT; id++) {
            const Rect r = toolbar_rect(id);
            const bool hot = !kb_open_ && r.contains(cursor_x_, cursor_y_);
            bool enabled = true;
            if (id == ID_BACK)
                enabled = hist_index_ > 0;
            if (id == ID_FWD)
                enabled = hist_index_ + 1 < static_cast<int>(history_.size());
            const ImU32 bg = hot ? IM_COL32(70, 100, 160, 255) : IM_COL32(40, 46, 56, 255);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, 8.0f);
            if (id == ID_ADDRESS) {
                dl->PushClipRect(ImVec2(r.x + 12, r.y), ImVec2(r.x + r.w - 150, r.y + r.h), true);
                const std::string &shown = loading_ ? pending_url_ : url_;
                dl->AddText(font, 24.0f, ImVec2(r.x + 14, r.y + 10), IM_COL32(230, 236, 245, 255), shown.c_str());
                dl->PopClipRect();
                if (loading_) {
                    const int dots = static_cast<int>(now * 3.0) % 4;
                    const std::string text = std::string("Loading") + std::string(static_cast<size_t>(dots), '.');
                    dl->AddText(font, 24.0f, ImVec2(r.x + r.w - 140, r.y + 10), IM_COL32(120, 180, 255, 255),
                                text.c_str());
                } else {
                    if (page_insecure_)
                        dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 170, r.y + 12), IM_COL32(255, 90, 80, 255),
                                    "NOT VERIFIED");
                    else
                        dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 130, r.y + 12), IM_COL32(120, 130, 145, 255),
                                    "Y: search");
                }
            } else {
                const ImVec2 size = font->CalcTextSizeA(24.0f, FLT_MAX, 0.0f, labels[id]);
                dl->AddText(font, 24.0f, ImVec2(r.x + (r.w - size.x) * 0.5f, r.y + 10),
                            enabled ? IM_COL32(230, 236, 245, 255) : IM_COL32(100, 108, 120, 255), labels[id]);
            }
        }
        if (loading_) {
            const float t = static_cast<float>(std::fmod(now * 0.9, 1.0));
            const float x = t * (w_ + 200.0f) - 200.0f;
            dl->AddRectFilled(ImVec2(std::max(x, 0.0f), kBar - 4), ImVec2(std::min(x + 200.0f, w_), kBar - 2),
                              IM_COL32(150, 200, 255, 255));
        }
    }

    void draw_footer(ImDrawList *dl)
    {
        ImFont *font = ImGui::GetFont();
        dl->AddRectFilled(ImVec2(0, h_ - kFooter), ImVec2(w_, h_), IM_COL32(24, 28, 34, 255));
        const char *hint = "A click   B stop/back   X reload   Y search   LB/RB history   Start home   R-stick scroll";
        const ImVec2 hint_size = font->CalcTextSizeA(18.0f, FLT_MAX, 0.0f, hint);
        const float hint_x = w_ - hint_size.x - 16.0f;
        dl->AddText(font, 18.0f, ImVec2(hint_x, h_ - kFooter + 11), IM_COL32(110, 120, 135, 255), hint);
        std::string status = status_;
        const size_t pending = images_->queued_count();
        if (pending > 0)
            status += "  |  loading " + num(static_cast<long>(pending)) + " pictures";
        dl->PushClipRect(ImVec2(0, h_ - kFooter), ImVec2(hint_x - 10.0f, h_), true);
        dl->AddText(font, 20.0f, ImVec2(16, h_ - kFooter + 10), IM_COL32(170, 180, 195, 255), status.c_str());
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
        dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + panel_w, py0 + panel_h), IM_COL32(28, 32, 40, 255), 14.0f);

        const Rect field{px0 + 20.0f, py0 + 20.0f, panel_w - 40.0f, 56.0f};
        dl->AddRectFilled(ImVec2(field.x, field.y), ImVec2(field.x + field.w, field.y + field.h),
                          IM_COL32(12, 14, 18, 255), 8.0f);
        dl->AddRect(ImVec2(field.x, field.y), ImVec2(field.x + field.w, field.y + field.h),
                    IM_COL32(60, 110, 200, 255), 8.0f, 0, 2.0f);
        std::string shown = edit_;
        if (static_cast<int>(now * 2.0) % 2 == 0)
            shown += "_";
        const ImVec2 text_size = font->CalcTextSizeA(30.0f, FLT_MAX, 0.0f, shown.c_str());
        const float offset = text_size.x > field.w - 28.0f ? text_size.x - (field.w - 28.0f) : 0.0f; // keep the end visible
        dl->PushClipRect(ImVec2(field.x + 8, field.y), ImVec2(field.x + field.w - 8, field.y + field.h), true);
        dl->AddText(font, 30.0f, ImVec2(field.x + 14.0f - offset, field.y + 12.0f), IM_COL32(235, 240, 250, 255),
                    shown.c_str());
        dl->PopClipRect();

        for (int row = 0; row < static_cast<int>(keys_.size()); row++) {
            for (int col = 0; col < static_cast<int>(keys_[static_cast<size_t>(row)].size()); col++) {
                const KeyDef &key = keys_[static_cast<size_t>(row)][static_cast<size_t>(col)];
                const Rect r = key_rect(row, col);
                const bool selected = row == kb_row_ && col == kb_col_;
                ImU32 bg = selected ? IM_COL32(70, 120, 220, 255) : IM_COL32(46, 52, 64, 255);
                if (key.action == K_GO)
                    bg = selected ? IM_COL32(60, 170, 90, 255) : IM_COL32(40, 110, 62, 255);
                if (key.action == K_SHIFT && shift_)
                    bg = IM_COL32(200, 150, 40, 255);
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
                            IM_COL32(240, 244, 250, 255), label);
            }
        }
        const char *hint = "Left stick / D-pad: move    A: type    X: backspace    Y: space    RB: shift    Start: go    B: cancel";
        const ImVec2 hint_size = font->CalcTextSizeA(18.0f, FLT_MAX, 0.0f, hint);
        dl->AddText(font, 18.0f, ImVec2((w_ - hint_size.x) * 0.5f, py0 + panel_h + 14.0f),
                    IM_COL32(190, 198, 210, 255), hint);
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
                navigate(kHomeUrl, Nav::Push);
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
        const float x = cursor_x_;
        const float y = cursor_y_;
        const ImU32 fill = pointer ? IM_COL32(255, 215, 70, 255) : IM_COL32(255, 255, 255, 255);
        const ImU32 edge = IM_COL32(0, 0, 0, 255);
        dl->AddTriangleFilled(ImVec2(x, y), ImVec2(x, y + 26.0f), ImVec2(x + 17.0f, y + 18.0f), fill);
        dl->AddTriangleFilled(ImVec2(x + 5.0f, y + 17.0f), ImVec2(x + 11.0f, y + 30.0f), ImVec2(x + 15.0f, y + 28.0f),
                              fill);
        dl->AddTriangle(ImVec2(x, y), ImVec2(x, y + 26.0f), ImVec2(x + 17.0f, y + 18.0f), edge, 2.0f);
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

    App *app = new App(width, height); // never deleted: a detached network thread may still be running at exit
    double last = now_seconds();

    for (;;) {
        INPUT_STATE input = {};
        const bool have_input = XamInputGetState(0, 0, &input) == ERROR_SUCCESS;
        if (have_input && (input.gamepad.buttons & INPUT_GAMEPAD_BACK))
            break;
        if (have_input)
            ImGui_ImplXsdk_ProcessGamepad(&input.gamepad);

        const double now = now_seconds();
        double dt = now - last;
        last = now;
        if (dt > 0.05)
            dt = 0.05;

        app->poll_network();
        app->update(have_input ? &input.gamepad : nullptr, dt, now);

        ImGui_ImplXsdk_NewFrame(width, height);
        ImGui::NewFrame();
        app->draw(ImGui::GetBackgroundDrawList(), now);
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
    xsdk_log_write("xbrowser: done");
    return 0;
}