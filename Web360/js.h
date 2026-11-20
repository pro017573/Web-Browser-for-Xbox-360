// JavaScript for the browser. QuickJS-ng runs the page's scripts against a DOM that lives in JavaScript
// (jsprelude.cpp). The DOM is built from gumbo's parse of the page; scripts and events change it, and serialize()
// gives HTML back for litehtml to lay out, with a data-xbid attribute on each element so clicks can be routed.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "quickjs.h"

class JsEngine {
public:
    struct Stats {
        unsigned pages = 0;
        unsigned scripts_run = 0;
        unsigned console_errors = 0;
        unsigned timers_fired = 0;
        unsigned events = 0;
    };

    JsEngine();

    bool ok() const { return ok_; }
    const char *engine_name() const { return "QuickJS-ng"; }
    const Stats &stats() const { return stats_; }
    const std::deque<std::string> &console_lines() const { return lines_; }

    // Starts scripting for a page. Returns false when scripts are not used for it (no scripts, too big, failed).
    // external_urls gets the scripts to download first.
    bool begin_page(const std::string &page_url, const std::string &html, std::vector<std::string> &external_urls);
    void end_page();
    void script_fetched(const std::string &url, bool ok, const std::string &code);

    // Per frame: runs scripts that are ready, due timers and promise jobs.
    void pump(double now_seconds);
    bool take_dirty();
    std::string serialize();
    bool dispatch_click(int xbid, float page_x, float page_y); // true when a script called preventDefault()

    std::vector<std::string> take_script_requests();
    std::string take_navigation();
    int take_history_nav();

    // Called by the native functions the scripts use.
    void emit_log(int level, const std::string &text);
    void add_timer(int id, double seconds, bool repeat);
    void clear_timer(int id);
    void request_navigation(const std::string &url) { nav_ = url; }
    void request_history(int delta) { hist_ = delta; }
    void enqueue_script(int xbid, const std::string &url, const std::string &code);
    bool over_deadline() const;

private:
    struct ScriptItem {
        int xbid = 0;
        std::string url;
        std::string code;
        bool external = false;
        bool fetched = false;
        bool failed = false;
    };
    struct Timer {
        int id = 0;
        double due = 0;
        double interval = 0;
        bool repeat = false;
    };

    bool new_context();
    void run_selftests();
    void begin_task();
    void end_task() { deadline_ = 0; }
    void report_exception(const char *where);
    JSValue call_xb(const char *fn, int argc, JSValue *argv);
    void call_void(const char *fn);
    std::string to_string(JSValue v);
    bool eval_code(const std::string &code, const std::string &name);
    void run_item(const ScriptItem &item);
    void drain_jobs();
    void fire_timers(double now);

    JSRuntime *rt_ = nullptr;
    JSContext *ctx_ = nullptr;
    bool ok_ = false;
    bool page_active_ = false;
    bool ready_called_ = false;
    double deadline_ = 0;
    std::vector<ScriptItem> queue_;
    size_t next_ = 0;
    std::vector<std::string> requests_;
    std::vector<Timer> timers_;
    std::string nav_;
    int hist_ = 0;
    std::deque<std::string> lines_;
    Stats stats_;
};