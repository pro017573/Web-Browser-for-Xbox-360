import sys

path = "main.cpp"
src = open(path, encoding="utf-8").read().replace("\r\n", "\n")
edits = []


def edit(old, new):
    edits.append((old, new))


edit(r'''#include <cstring>''', r'''#include <cstdlib>
#include <cstring>''')

edit(r'''#include "imgdec.h"''', r'''#include "imgdec.h"
#include "js.h"
#include "testpages.h"''')

edit(r'''    if (starts_with(low, "http://") || starts_with(low, "https://"))
        return input;
    const bool has_space''', r'''    if (starts_with(low, "http://") || starts_with(low, "https://"))
        return input;
    if (low == "jstest")
        return "xbrowser:jstest";
    if (starts_with(low, "xbrowser:"))
        return input;
    const bool has_space''')

edit(r'''    bool image = false;
    std::string url;
};''', r'''    bool image = false;
    bool script = false;
    std::string url;
};
struct ScriptDone {
    uint64_t gen = 0;
    std::string url;
    HttpResult result;
};''')

edit(r'''    void set_latest(uint64_t id) { latest_ = id; }''', r'''    void submit_script(uint64_t gen, const std::string &url)
    {
        {
            std::lock_guard<std::mutex> lock(m_);
            Job job;
            job.script = true;
            job.gen = gen;
            job.url = url;
            jobs_.push_back(std::move(job));
        }
        cv_.notify_one();
    }
    bool take_script(ScriptDone &out)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (script_done_.empty())
            return false;
        out = std::move(script_done_.front());
        script_done_.pop_front();
        return true;
    }
    void set_latest(uint64_t id) { latest_ = id; }''')

edit(r'''    std::deque<ImageDone> image_done_;''', r'''    std::deque<ImageDone> image_done_;
    std::deque<ScriptDone> script_done_;''')

edit(r'''    void process(const Job &job)
    {
        if (job.image) {''', r'''    void process(const Job &job)
    {
        if (job.script) {
            if (job.gen < image_gen_.load())
                return; // the page it belonged to has been left
            busy_ = true;
            ScriptDone done;
            done.gen = job.gen;
            done.url = job.url;
            HttpResult fetched;
            if (!builtin_page(job.url, fetched))
                fetched = http_get(job.url);
            xsdk_log_write("js: script %s -> ok=%d status=%d, %u bytes", job.url.c_str(), fetched.ok ? 1 : 0,
                           fetched.status, static_cast<unsigned>(fetched.body.size()));
            done.result = std::move(fetched);
            {
                std::lock_guard<std::mutex> lock(m_);
                script_done_.push_back(std::move(done));
            }
            busy_ = false;
            return;
        }
        if (job.image) {''')

edit(r'''        done.result = http_get(job.url);''', r'''        if (!builtin_page(job.url, done.result))
            done.result = http_get(job.url);''')

edit(r'''    uint64_t frame() const { return frame_; }''', r'''    uint64_t frame() const { return frame_; }
    uint64_t gen() const { return gen_; }''')

edit(r'''    bool diag_ = false;
    double frame_ms_ = 16.7;''', r'''    bool diag_ = false;
    JsEngine js_;
    bool js_enabled_ = true;
    bool js_active_ = false;
    bool console_open_ = false;
    double last_js_rebuild_ = 0.0;
    double frame_ms_ = 16.7;''')

edit(r'''        last_build_ms_ = ms;''', r'''        last_build_ms_ = ms;
        js_active_ = false;
        if (js_enabled_ && r.ok && !cert_.active) {
            std::vector<std::string> scripts;
            js_active_ = js_.begin_page(url_, current_html_, scripts);
            for (const std::string &s : scripts)
                worker_->submit_script(images_->gen(), s);
        } else {
            js_.end_page();
        }''')

edit(r'''        images_->begin_frame(frame_);''', r'''        images_->begin_frame(frame_);
        service_js(now);''')

edit(r'''    Rect cert_button(int index) const''', r'''    void service_js(double now)
    {
        if (!js_active_)
            return;
        ScriptDone sd;
        while (worker_->take_script(sd)) {
            if (sd.gen != images_->gen())
                continue;
            const bool good = sd.result.ok && sd.result.status == 200;
            if (!good)
                xsdk_log_write("js: script download failed: %s (status %d) %s", sd.url.c_str(), sd.result.status,
                               sd.result.error.c_str());
            js_.script_fetched(sd.url, good, sd.result.body);
        }
        js_.pump(now);
        for (const std::string &s : js_.take_script_requests())
            worker_->submit_script(images_->gen(), s);
        const std::string nav = js_.take_navigation();
        if (!nav.empty()) {
            const std::string target = resolve_url(url_, nav);
            if (!target.empty()) {
                xsdk_log_write("js: the page navigated to %s", target.c_str());
                navigate(target, Nav::Push);
                return;
            }
            status_ = "A script tried to open an unsupported address: " + nav;
        }
        const int h = js_.take_history_nav();
        if (h < 0) {
            go_back();
            return;
        }
        if (h > 0) {
            go_forward();
            return;
        }
        if (now - last_js_rebuild_ >= 0.15 && js_.take_dirty()) {
            const std::string html = js_.serialize();
            if (!html.empty()) {
                const double started = now_seconds();
                current_html_ = html;
                build_document(current_html_);
                clamp_scroll();
                hover_dirty_ = true;
                last_js_rebuild_ = now_seconds();
                xsdk_log_write("js: the page was rebuilt after script changes: %u bytes of HTML, %.0f ms",
                               static_cast<unsigned>(html.size()), (last_js_rebuild_ - started) * 1000.0);
            }
        }
    }

    void draw_console(ImDrawList *dl)
    {
        ImFont *font = ImGui::GetFont();
        const float top = kBar + 8.0f;
        const float bottom = h_ - kFooter;
        dl->AddRectFilled(ImVec2(0, top), ImVec2(w_, bottom), IM_COL32(6, 8, 12, 238));
        const JsEngine::Stats &s = js_.stats();
        char head[400];
        snprintf(head, sizeof head,
                 "Developer console  |  %s: %s  |  setting: %s  |  this page: %s  |  scripts run %u  |  errors %u  |  "
                 "timers %u  |  events %u  |  memory: unavailable",
                 js_.engine_name(), js_.ok() ? "started, self-test passed" : "NOT available", js_enabled_ ? "on" : "off",
                 js_active_ ? "scripts active" : "no scripts run", s.scripts_run, s.console_errors, s.timers_fired,
                 s.events);
        dl->AddText(font, 18.0f, ImVec2(16, top + 8), IM_COL32(130, 220, 255, 255), head);
        dl->AddText(font, 16.0f, ImVec2(16, top + 32), IM_COL32(110, 120, 135, 255),
                    "D-pad right: close     Right stick click: JavaScript on / off (next page load)");
        const float line_h = 20.0f;
        const int rows = static_cast<int>((bottom - top - 64.0f) / line_h);
        const std::deque<std::string> &lines = js_.console_lines();
        const int count = static_cast<int>(lines.size());
        const int first = count > rows ? count - rows : 0;
        float y = top + 58.0f;
        for (int i = first; i < count; i++) {
            const std::string &line = lines[static_cast<size_t>(i)];
            ImU32 col = IM_COL32(200, 208, 220, 255);
            if (line.compare(0, 5, "ERROR") == 0)
                col = IM_COL32(255, 120, 110, 255);
            else if (line.compare(0, 4, "WARN") == 0)
                col = IM_COL32(255, 210, 100, 255);
            dl->AddText(font, 18.0f, ImVec2(16, y), col, line.c_str());
            y += line_h;
        }
    }

    Rect cert_button(int index) const''')

edit(r'''        page_.doc->on_lbutton_down(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);''',
     r'''        bool js_prevented = false;
        if (js_active_) {
            int xbid = 0;
            std::shared_ptr<const litehtml::element> hit = page_.doc->get_over_element();
            for (int depth = 0; hit && depth < 40; hit = hit->parent(), depth++) {
                const char *id = hit->get_attr("data-xbid");
                if (id) {
                    xbid = atoi(id);
                    break;
                }
            }
            if (xbid > 0) {
                js_prevented = js_.dispatch_click(xbid, doc_x, doc_y);
                xsdk_log_write("js: click dispatched to element #%d, default action %s", xbid,
                               js_prevented ? "prevented or handled by the page" : "allowed");
            } else {
                xsdk_log_write("js: this click was on something without a script element id");
            }
        }
        page_.doc->on_lbutton_down(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);''')

edit(r'''        if (!page_.container.pending_link.empty()) {
            const std::string link = page_.container.pending_link;''', r'''        if (js_prevented) {
            page_.container.pending_link.clear();
            xsdk_log_write("click: the page's script handled this click, so no link is followed");
        } else if (!page_.container.pending_link.empty()) {
            const std::string link = page_.container.pending_link;''')

edit(r'''            diag_ = !diag_;''', r'''            diag_ = !diag_;
        if (pressed & 0x0080) { // right stick click turns JavaScript on or off (from the next page load)
            js_enabled_ = !js_enabled_;
            status_ = js_enabled_ ? "JavaScript is ON (from the next page load)" : "JavaScript is OFF (from the next page load)";
            xsdk_log_write("js: JavaScript turned %s by the person", js_enabled_ ? "ON" : "OFF");
        }
        if (pressed & BTN_RIGHT)
            console_open_ = !console_open_;''')

edit(r'''            draw_diag(dl, now);''', r'''            draw_diag(dl, now);
        if (console_open_)
            draw_console(dl);''')

spans = []
bad = 0
for i, (old, new) in enumerate(edits, 1):
    n = src.count(old)
    if n != 1:
        print("edit %d: expected exactly 1 match, found %d: %r" % (i, n, old.splitlines()[0][:70]))
        bad += 1
        continue
    idx = src.index(old)
    spans.append((idx, idx + len(old), new))
if bad:
    print("Nothing was changed.")
    sys.exit(1)
spans.sort(reverse=True)
for k in range(len(spans) - 1):
    if spans[k + 1][1] > spans[k][0]:
        print("Two edits overlap; nothing was changed.")
        sys.exit(1)
for start, end, new in spans:
    src = src[:start] + new + src[end:]
open(path, "w", encoding="utf-8", newline="\n").write(src)
print("main.cpp patched in %d places" % len(edits))