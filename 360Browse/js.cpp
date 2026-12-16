int settings_script_seconds(); // from settings.cpp
#include "js.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "gumbo.h"

#include "xsdk/log.h"

extern const char *const kJsPrelude;

namespace {

constexpr size_t kMemoryLimit = 80u * 1024u * 1024u;
constexpr size_t kStackLimit = 256u * 1024u;
constexpr double kTaskBudgetSeconds = 3.0;
constexpr size_t kMaxHtmlBytes = 320u * 1024u;
constexpr size_t kMaxConsoleLines = 120;
constexpr size_t kMaxConsoleLineChars = 170;
constexpr size_t kMaxTimersPerPump = 20;

JsEngine *g_engine = nullptr;

double mono_seconds()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) * 1e-9;
}

bool contains_ci(const std::string &text, const char *needle)
{
    const size_t n = strlen(needle);
    if (n == 0 || text.size() < n)
        return false;
    for (size_t i = 0; i + n <= text.size(); i++) {
        size_t j = 0;
        while (j < n) {
            char a = text[i + j];
            if (a >= 'A' && a <= 'Z')
                a = static_cast<char>(a + 32);
            if (a != needle[j])
                break;
            j++;
        }
        if (j == n)
            return true;
    }
    return false;
}

bool starts_with(const std::string &s, const char *prefix)
{
    return s.compare(0, strlen(prefix), prefix) == 0;
}

// ------------------------------------------------------------------ gumbo tree -> JSON for the JavaScript DOM

void json_escape(std::string &out, const char *s, size_t n)
{
    out += '"';
    for (size_t i = 0; i < n; i++) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                snprintf(b, sizeof b, "\\u%04x", c);
                out += b;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    out += '"';
}

void json_escape(std::string &out, const char *s)
{
    json_escape(out, s ? s : "", s ? strlen(s) : 0);
}

std::string element_name(const GumboElement &el)
{
    if (el.tag != GUMBO_TAG_UNKNOWN) {
        const char *name = gumbo_normalized_tagname(el.tag);
        if (name && *name)
            return name;
    }
    // Unknown (custom) tags: the name is in the original text of the start tag, "<name attr=...>".
    std::string name;
    const char *p = el.original_tag.data;
    size_t n = el.original_tag.length;
    size_t i = (n > 0 && p[0] == '<') ? 1 : 0;
    for (; i < n; i++) {
        const char c = p[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/' || c == '>')
            break;
        name += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    }
    return name.empty() ? std::string("unknown") : name;
}

void node_to_json(const GumboNode *node, std::string &out, int depth)
{
    if (depth > 600) {
        out += "[8,\"\"]";
        return;
    }
    switch (node->type) {
    case GUMBO_NODE_ELEMENT:
    case GUMBO_NODE_TEMPLATE: {
        const GumboElement &el = node->v.element;
        out += "[1,";
        const std::string name = element_name(el);
        json_escape(out, name.data(), name.size());
        out += ",[";
        for (unsigned i = 0; i < el.attributes.length; i++) {
            const GumboAttribute *a = static_cast<const GumboAttribute *>(el.attributes.data[i]);
            if (i)
                out += ',';
            out += '[';
            json_escape(out, a->name);
            out += ',';
            json_escape(out, a->value);
            out += ']';
        }
        out += "],[";
        for (unsigned i = 0; i < el.children.length; i++) {
            if (i)
                out += ',';
            node_to_json(static_cast<const GumboNode *>(el.children.data[i]), out, depth + 1);
        }
        out += "]]";
        break;
    }
    case GUMBO_NODE_TEXT:
    case GUMBO_NODE_WHITESPACE:
    case GUMBO_NODE_CDATA:
        out += "[3,";
        json_escape(out, node->v.text.text);
        out += ']';
        break;
    default:
        out += "[8,";
        json_escape(out, node->v.text.text);
        out += ']';
        break;
    }
}

// A whole document, or (fragment) the children a piece of markup would have inside <body>.
bool parse_to_json(const std::string &html, bool fragment, std::string &json)
{
    std::string wrapped;
    const std::string *source = &html;
    if (fragment) {
        wrapped = "<!DOCTYPE html><html><body>" + html;
        source = &wrapped;
    }
    GumboOutput *output = gumbo_parse_with_options(&kGumboDefaultOptions, source->data(), source->size());
    if (output == nullptr)
        return false;
    const GumboNode *root = output->root;
    if (!fragment) {
        node_to_json(root, json, 0);
    } else {
        json += '[';
        bool first = true;
        if (root && root->type == GUMBO_NODE_ELEMENT) {
            const GumboVector &top = root->v.element.children;
            for (unsigned i = 0; i < top.length; i++) {
                const GumboNode *child = static_cast<const GumboNode *>(top.data[i]);
                if (child->type != GUMBO_NODE_ELEMENT || child->v.element.tag != GUMBO_TAG_BODY)
                    continue;
                const GumboVector &kids = child->v.element.children;
                for (unsigned k = 0; k < kids.length; k++) {
                    if (!first)
                        json += ',';
                    first = false;
                    node_to_json(static_cast<const GumboNode *>(kids.data[k]), json, 1);
                }
            }
        }
        json += ']';
    }
    gumbo_destroy_output(&kGumboDefaultOptions, output);
    return true;
}

// ------------------------------------------------------------------ the functions scripts can call

std::string arg_string(JSContext *ctx, int argc, JSValueConst *argv, int index)
{
    std::string out;
    if (index < argc) {
        const char *s = JS_ToCString(ctx, argv[index]);
        if (s) {
            out = s;
            JS_FreeCString(ctx, s);
        }
    }
    return out;
}

int arg_int(JSContext *ctx, int argc, JSValueConst *argv, int index)
{
    int v = 0;
    if (index < argc)
        JS_ToInt32(ctx, &v, argv[index]);
    return v;
}

JSValue n_log(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (g_engine)
        g_engine->emit_log(arg_int(ctx, argc, argv, 0), arg_string(ctx, argc, argv, 1));
    return JS_UNDEFINED;
}

JSValue n_timer_set(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    double ms = 0;
    if (argc > 1)
        JS_ToFloat64(ctx, &ms, argv[1]);
    if (g_engine)
        g_engine->add_timer(arg_int(ctx, argc, argv, 0), ms / 1000.0, arg_int(ctx, argc, argv, 2) != 0);
    return JS_UNDEFINED;
}

JSValue n_timer_clear(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (g_engine)
        g_engine->clear_timer(arg_int(ctx, argc, argv, 0));
    return JS_UNDEFINED;
}

JSValue n_navigate(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (g_engine)
        g_engine->request_navigation(arg_string(ctx, argc, argv, 0));
    return JS_UNDEFINED;
}

JSValue n_history(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (g_engine)
        g_engine->request_history(arg_int(ctx, argc, argv, 0));
    return JS_UNDEFINED;
}

JSValue n_enqueue(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (g_engine)
        g_engine->enqueue_script(arg_int(ctx, argc, argv, 0), arg_string(ctx, argc, argv, 1),
                                 arg_string(ctx, argc, argv, 2));
    return JS_UNDEFINED;
}

JSValue n_now(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    return JS_NewFloat64(ctx, mono_seconds() * 1000.0);
}

JSValue n_parse(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    const std::string html = arg_string(ctx, argc, argv, 0);
    std::string json;
    if (!parse_to_json(html, arg_int(ctx, argc, argv, 1) != 0, json))
        json = "[]";
    return JS_NewStringLen(ctx, json.data(), json.size());
}

int interrupt_handler(JSContext *, void *opaque)
{
    return static_cast<JsEngine *>(opaque)->over_deadline() ? 1 : 0;
}

} // namespace

// ------------------------------------------------------------------ the engine

JsEngine::JsEngine()
{
    g_engine = this;
    rt_ = JS_NewRuntime();
    if (rt_ == nullptr) {
        xsdk_log_write("js: JS_NewRuntime failed; JavaScript is unavailable");
        return;
    }
    JS_SetMemoryLimit(rt_, kMemoryLimit);
    JS_SetMaxStackSize(rt_, kStackLimit);
    JS_SetInterruptHandler(rt_, interrupt_handler, this);
    run_selftests();
}

bool JsEngine::over_deadline() const
{
    return deadline_ > 0 && mono_seconds() > deadline_;
}

void JsEngine::begin_task()
{
    deadline_ = mono_seconds() + (settings_script_seconds() > 0 ? settings_script_seconds() : kTaskBudgetSeconds);
}

std::string JsEngine::to_string(JSValue v)
{
    std::string out;
    const char *s = JS_ToCString(ctx_, v);
    if (s) {
        out = s;
        JS_FreeCString(ctx_, s);
    }
    return out;
}

void JsEngine::emit_log(int level, const std::string &text)
{
    static const char *const tags[] = {"LOG", "INFO", "WARN", "ERROR"};
    const int l = level < 0 ? 0 : (level > 3 ? 3 : level);
    if (l == 3)
        stats_.console_errors++;
    xsdk_log_write("js[%s]: %.600s", tags[l], text.c_str());
    std::string line = std::string(tags[l]) + ": " + text;
    for (char &c : line) {
        if (c == '\n' || c == '\r' || c == '\t')
            c = ' ';
    }
    if (line.size() > kMaxConsoleLineChars)
        line.resize(kMaxConsoleLineChars);
    lines_.push_back(line);
    while (lines_.size() > kMaxConsoleLines)
        lines_.pop_front();
}

void JsEngine::report_exception(const char *where)
{
    JSValue ex = JS_GetException(ctx_);
    std::string msg = to_string(ex);
    if (JS_IsObject(ex)) {
        JSValue stack = JS_GetPropertyStr(ctx_, ex, "stack");
        if (!JS_IsUndefined(stack)) {
            const std::string st = to_string(stack);
            if (!st.empty())
                msg += "\n" + st;
        }
        JS_FreeValue(ctx_, stack);
    }
    JS_FreeValue(ctx_, ex);
    emit_log(3, std::string("uncaught exception in ") + where + ": " + msg);
}

bool JsEngine::new_context()
{
    if (ctx_) {
        JS_FreeContext(ctx_);
        ctx_ = nullptr;
        JS_RunGC(rt_);
    }
    ctx_ = JS_NewContext(rt_);
    if (ctx_ == nullptr)
        return false;
    JSValue global = JS_GetGlobalObject(ctx_);
    JSValue n = JS_NewObject(ctx_);
    JS_SetPropertyStr(ctx_, n, "log", JS_NewCFunction(ctx_, n_log, "log", 2));
    JS_SetPropertyStr(ctx_, n, "timer_set", JS_NewCFunction(ctx_, n_timer_set, "timer_set", 3));
    JS_SetPropertyStr(ctx_, n, "timer_clear", JS_NewCFunction(ctx_, n_timer_clear, "timer_clear", 1));
    JS_SetPropertyStr(ctx_, n, "navigate", JS_NewCFunction(ctx_, n_navigate, "navigate", 1));
    JS_SetPropertyStr(ctx_, n, "history", JS_NewCFunction(ctx_, n_history, "history", 1));
    JS_SetPropertyStr(ctx_, n, "enqueue", JS_NewCFunction(ctx_, n_enqueue, "enqueue", 3));
    JS_SetPropertyStr(ctx_, n, "now", JS_NewCFunction(ctx_, n_now, "now", 0));
    JS_SetPropertyStr(ctx_, n, "parse", JS_NewCFunction(ctx_, n_parse, "parse", 2));
    JS_SetPropertyStr(ctx_, global, "__n", n);
    JS_FreeValue(ctx_, global);

    begin_task();
    JSValue r = JS_Eval(ctx_, kJsPrelude, strlen(kJsPrelude), "<browser prelude>", JS_EVAL_TYPE_GLOBAL);
    const bool good = !JS_IsException(r);
    if (!good)
        report_exception("the browser's JavaScript layer");
    JS_FreeValue(ctx_, r);
    end_task();
    return good;
}

void JsEngine::run_selftests()
{
    JSContext *c = JS_NewContext(rt_);
    if (c == nullptr) {
        xsdk_log_write("js: self-test: could not create a context");
        return;
    }
    const char *code =
        "(function(){var r=[];"
        "r.push([1,2,3].map(function(x){return x*2}).join());"
        "r.push(JSON.stringify({a:1}));"
        "r.push(/a+/.test('caa'));"
        "r.push(Math.sqrt(16));"
        "r.push((0.1+0.2).toFixed(2));"
        "r.push(new Uint8Array(new Uint32Array([0x01020304]).buffer)[0]);"
        "r.push(typeof Promise);"
        "return r.join('|');})()";
    begin_task();
    JSValue v = JS_Eval(c, code, strlen(code), "<self-test>", JS_EVAL_TYPE_GLOBAL);
    end_task();
    std::string text;
    if (JS_IsException(v)) {
        JSValue ex = JS_GetException(c);
        const char *s = JS_ToCString(c, ex);
        text = std::string("EXCEPTION: ") + (s ? s : "?");
        if (s)
            JS_FreeCString(c, s);
        JS_FreeValue(c, ex);
    } else {
        const char *s = JS_ToCString(c, v);
        text = s ? s : "?";
        if (s)
            JS_FreeCString(c, s);
    }
    JS_FreeValue(c, v);
    JS_FreeContext(c);
    const bool little = text == "2,4,6|{\"a\":1}|true|4|0.30|4|function";
    const bool big = text == "2,4,6|{\"a\":1}|true|4|0.30|1|function";
    xsdk_log_write("js: engine self-test %s: %s", (little || big) ? "PASSED" : "FAILED", text.c_str());
    if (!(little || big))
        return;
    xsdk_log_write("js: this CPU stores typed arrays %s-endian", big ? "big" : "little");

    if (!new_context()) {
        xsdk_log_write("js: self-test: the browser's JavaScript layer did not load");
        end_page();
        return;
    }
    JSValue r = call_xb("selftest", 0, nullptr);
    const std::string result = to_string(r);
    JS_FreeValue(ctx_, r);
    xsdk_log_write("js: DOM self-test: %s", result.c_str());
    end_page();
    ok_ = result == "ok";
    stats_ = Stats();
    lines_.clear();
}

JSValue JsEngine::call_xb(const char *fn, int argc, JSValue *argv)
{
    JSValue global = JS_GetGlobalObject(ctx_);
    JSValue xb = JS_GetPropertyStr(ctx_, global, "__xb");
    JSValue f = JS_GetPropertyStr(ctx_, xb, fn);
    JSValue result = JS_UNDEFINED;
    if (JS_IsFunction(ctx_, f)) {
        result = JS_Call(ctx_, f, xb, argc, argv);
        if (JS_IsException(result)) {
            report_exception(fn);
            result = JS_UNDEFINED;
        }
    } else {
        emit_log(3, std::string("internal: __xb.") + fn + " is missing");
    }
    JS_FreeValue(ctx_, f);
    JS_FreeValue(ctx_, xb);
    JS_FreeValue(ctx_, global);
    return result;
}

void JsEngine::call_void(const char *fn)
{
    begin_task();
    JSValue r = call_xb(fn, 0, nullptr);
    end_task();
    JS_FreeValue(ctx_, r);
}

bool JsEngine::eval_code(const std::string &code, const std::string &name)
{
    begin_task();
    JSValue v = JS_Eval(ctx_, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
    end_task();
    const bool good = !JS_IsException(v);
    if (!good)
        report_exception(name.c_str());
    JS_FreeValue(ctx_, v);
    return good;
}

void JsEngine::drain_jobs()
{
    if (!ctx_)
        return;
    JSContext *job_ctx = nullptr;
    begin_task();
    for (int i = 0; i < 2000; i++) {
        const int r = JS_ExecutePendingJob(rt_, &job_ctx);
        if (r <= 0) {
            if (r < 0)
                report_exception("a promise callback");
            break;
        }
    }
    end_task();
}

bool JsEngine::begin_page(const std::string &page_url, const std::string &html, std::vector<std::string> &external_urls)
{
    end_page();
    if (!ok_)
        return false;
    const bool has_script = contains_ci(html, "<script") || contains_ci(html, "<form") || contains_ci(html, "<input");
    const bool has_inline = contains_ci(html, " onclick=") || contains_ci(html, " onsubmit=") ||
                            contains_ci(html, " onchange=") || contains_ci(html, " onload=");
    if (!has_script && !has_inline) {
        xsdk_log_write("js: this page has no scripts, so JavaScript is not used for it");
        return false;
    }
    if (html.size() > kMaxHtmlBytes) {
        xsdk_log_write("js: this page is %u bytes (limit %u); JavaScript is skipped to protect memory and speed",
                       static_cast<unsigned>(html.size()), static_cast<unsigned>(kMaxHtmlBytes));
        return false;
    }
    const double t0 = mono_seconds();
    std::string json;
    if (!parse_to_json(html, false, json)) {
        xsdk_log_write("js: gumbo could not parse the page");
        return false;
    }
    const double t1 = mono_seconds();
    if (!new_context()) {
        xsdk_log_write("js: could not create a JavaScript context for this page");
        end_page();
        return false;
    }
    JSValue argv[2] = {JS_NewStringLen(ctx_, json.data(), json.size()), JS_NewString(ctx_, page_url.c_str())};
    json.clear();
    json.shrink_to_fit();
    begin_task();
    JSValue r = call_xb("load", 2, argv);
    end_task();
    JS_FreeValue(ctx_, r);
    JS_FreeValue(ctx_, argv[0]);
    JS_FreeValue(ctx_, argv[1]);
    page_active_ = true;
    ready_called_ = false;
    next_ = 0;
    stats_.pages++;
    external_urls = take_script_requests();
    xsdk_log_write("js: page ready for scripts: parse %.0f ms, DOM build %.0f ms, %u scripts queued (%u external)",
                   (t1 - t0) * 1000.0, (mono_seconds() - t1) * 1000.0, static_cast<unsigned>(queue_.size()),
                   static_cast<unsigned>(external_urls.size()));
    return true;
}

void JsEngine::end_page()
{
    page_active_ = false;
    ready_called_ = false;
    queue_.clear();
    next_ = 0;
    requests_.clear();
    timers_.clear();
    nav_.clear();
    hist_ = 0;
    if (ctx_) {
        JS_FreeContext(ctx_);
        ctx_ = nullptr;
        if (rt_)
            JS_RunGC(rt_);
    }
}

void JsEngine::enqueue_script(int xbid, const std::string &url, const std::string &code)
{
    ScriptItem item;
    item.xbid = xbid;
    item.url = url;
    item.code = code;
    item.external = !url.empty();
    if (item.external) {
        if (starts_with(url, "http://") || starts_with(url, "https://") || starts_with(url, "xbrowser:")) {
            requests_.push_back(url);
        } else {
            item.fetched = true;
            item.failed = true;
            emit_log(2, "script address not supported: " + url);
        }
    }
    queue_.push_back(item);
}

void JsEngine::script_fetched(const std::string &url, bool good, const std::string &code)
{
    for (ScriptItem &item : queue_) {
        if (item.external && !item.fetched && item.url == url) {
            item.fetched = true;
            item.failed = !good;
            if (good)
                item.code = code;
        }
    }
}

void JsEngine::run_item(const ScriptItem &item)
{
    JSValue id = JS_NewInt32(ctx_, item.xbid);
    JSValue r = call_xb("before_script", 1, &id);
    JS_FreeValue(ctx_, r);
    if (item.external && item.failed) {
        emit_log(3, "script failed to load: " + item.url);
    } else {
        eval_code(item.code, item.external ? item.url : std::string("inline script"));
        stats_.scripts_run++;
    }
    r = call_xb("after_script", 0, nullptr);
    JS_FreeValue(ctx_, r);
    if (item.external) {
        JSValue args[2] = {JS_NewInt32(ctx_, item.xbid), JS_NewInt32(ctx_, item.failed ? 0 : 1)};
        begin_task();
        r = call_xb("script_event", 2, args);
        end_task();
        JS_FreeValue(ctx_, r);
    }
    drain_jobs();
    JS_FreeValue(ctx_, id);
}

void JsEngine::add_timer(int id, double seconds, bool repeat)
{
    Timer t;
    t.id = id;
    t.due = mono_seconds() + seconds;
    t.interval = seconds;
    t.repeat = repeat;
    timers_.push_back(t);
}

void JsEngine::clear_timer(int id)
{
    for (size_t i = 0; i < timers_.size(); i++) {
        if (timers_[i].id == id) {
            timers_.erase(timers_.begin() + static_cast<long>(i));
            return;
        }
    }
}

void JsEngine::fire_timers(double now)
{
    std::vector<int> due;
    for (const Timer &t : timers_) {
        if (t.due <= now && due.size() < kMaxTimersPerPump)
            due.push_back(t.id);
    }
    for (const int id : due) {
        bool found = false;
        for (size_t i = 0; i < timers_.size(); i++) {
            if (timers_[i].id != id)
                continue;
            found = true;
            if (timers_[i].repeat)
                timers_[i].due = now + std::max(timers_[i].interval, 0.004);
            else
                timers_.erase(timers_.begin() + static_cast<long>(i));
            break;
        }
        if (!found)
            continue;
        JSValue arg = JS_NewInt32(ctx_, id);
        begin_task();
        JSValue r = call_xb("fire", 1, &arg);
        end_task();
        JS_FreeValue(ctx_, r);
        JS_FreeValue(ctx_, arg);
        stats_.timers_fired++;
        drain_jobs();
    }
}

void JsEngine::pump(double now)
{
    if (!ctx_ || !page_active_)
        return;
    const double started = mono_seconds();
    int ran = 0;
    while (next_ < queue_.size() && ran < 8 && mono_seconds() - started < 0.08) {
        if (queue_[next_].external && !queue_[next_].fetched)
            break; // waiting for the download; scripts run in order
        const ScriptItem item = queue_[next_];
        next_++;
        run_item(item);
        ran++;
    }
    if (next_ >= queue_.size() && !ready_called_) {
        ready_called_ = true;
        call_void("ready");
        drain_jobs();
    }
    fire_timers(now);
    drain_jobs();
}

bool JsEngine::take_dirty()
{
    if (!ctx_ || !page_active_)
        return false;
    JSValue r = call_xb("take_dirty", 0, nullptr);
    const bool dirty = JS_ToBool(ctx_, r) > 0;
    JS_FreeValue(ctx_, r);
    return dirty;
}

std::string JsEngine::serialize()
{
    if (!ctx_)
        return std::string();
    begin_task();
    JSValue r = call_xb("serialize", 0, nullptr);
    end_task();
    const std::string out = to_string(r);
    JS_FreeValue(ctx_, r);
    return out;
}

bool JsEngine::dispatch_click(int xbid, float x, float y)
{
    if (!ctx_ || !page_active_)
        return false;
    stats_.events++;
    JSValue argv[3] = {JS_NewInt32(ctx_, xbid), JS_NewFloat64(ctx_, x), JS_NewFloat64(ctx_, y)};
    begin_task();
    JSValue r = call_xb("click", 3, argv);
    end_task();
    const bool prevented = JS_ToBool(ctx_, r) > 0;
    JS_FreeValue(ctx_, r);
    for (int i = 0; i < 3; i++)
        JS_FreeValue(ctx_, argv[i]);
    drain_jobs();
    return prevented;
}

std::vector<std::string> JsEngine::take_script_requests()
{
    std::vector<std::string> out;
    out.swap(requests_);
    return out;
}

std::string JsEngine::take_navigation()
{
    std::string out;
    out.swap(nav_);
    return out;
}

int JsEngine::take_history_nav()
{
    const int h = hist_;
    hist_ = 0;
    return h;
}