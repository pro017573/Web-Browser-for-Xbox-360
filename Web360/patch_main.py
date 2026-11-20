import sys

path = "main.cpp"
src = open(path, encoding="utf-8").read().replace("\r\n", "\n")
edits = []


def edit(old, new):
    edits.append((old, new))


# 1. DuckDuckGo is the home page
edit(r'''constexpr const char *kHomeUrl = "https://en.wikipedia.org/wiki/Main_Page";''',
     r'''constexpr const char *kHomeUrl = "https://duckduckgo.com/";''')

# 2. Image diagnostics
edit(r'''    size_t bytes = 0;
    uint64_t last_used = 0;
};''', r'''    size_t bytes = 0;
    uint64_t last_used = 0;
    bool drawn_logged = false;
};''')

edit(r'''        requested_++;
        worker_->submit_image(gen_, url);''', r'''        requested_++;
        xsdk_log_write("img: queued #%d %s", requested_, url.c_str());
        worker_->submit_image(gen_, url);''')

edit(r'''        if (!url.empty())
            images->get(url, true);''', r'''        if (!url.empty())
            images->get(url, true);
        else
            xsdk_log_write("img: litehtml asked for a picture whose address could not be resolved: \"%s\"",
                           src ? src : "(null)");''')

edit(r'''    const HttpResult r = http_get(url);''', r'''    const double started = now_seconds();
    const HttpResult r = http_get(url);
    const unsigned char *b = reinterpret_cast<const unsigned char *>(r.body.data());
    xsdk_log_write("img: reply ok=%d status=%d type=\"%s\" %u bytes in %.0f ms, first bytes %02X %02X %02X %02X, "
                   "final url %s",
                   r.ok ? 1 : 0, r.status, r.content_type.c_str(), static_cast<unsigned>(r.body.size()),
                   (now_seconds() - started) * 1000.0, r.body.size() > 0 ? b[0] : 0, r.body.size() > 1 ? b[1] : 0,
                   r.body.size() > 2 ? b[2] : 0, r.body.size() > 3 ? b[3] : 0, r.final_url.c_str());''')

edit(r'''        entry->last_used = images->frame();''', r'''        entry->last_used = images->frame();
        if (!entry->drawn_logged) {
            entry->drawn_logged = true;
            xsdk_log_write("img: first draw of %s, layout box %.0fx%.0f at y %.0f", full.c_str(),
                           layer.origin_box.width.value(), layer.origin_box.height.value(),
                           layer.origin_box.y.value());
        }''')

# 3. Timing for the profile
edit(r'''        done.result = http_get(job.url);''', r'''        const double started = now_seconds();
        done.result = http_get(job.url);
        xsdk_log_write("perf: network fetch of %s took %.0f ms (%u bytes)", job.url.c_str(),
                       (now_seconds() - started) * 1000.0, static_cast<unsigned>(done.result.bytes_received));''')

edit(r'''        page_.doc = litehtml::document::createFromString(litehtml::estring(html), &page_.container);
        if (page_.doc) {
            page_.doc->render(px(w_ - kScrollBar));''', r'''        const double t_parse = now_seconds();
        page_.doc = litehtml::document::createFromString(litehtml::estring(html), &page_.container);
        const double t_layout = now_seconds();
        if (page_.doc) {
            page_.doc->render(px(w_ - kScrollBar));
            xsdk_log_write("perf: parse+style %.0f ms, layout %.0f ms, html %u bytes",
                           (t_layout - t_parse) * 1000.0, (now_seconds() - t_layout) * 1000.0,
                           static_cast<unsigned>(html.size()));''')

edit(r'''    uint64_t frame_ = 0;
    bool relayout_pending_ = false;''', r'''    uint64_t frame_ = 0;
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
    bool relayout_pending_ = false;''')

edit(r'''        frame_++;
        images_->begin_frame(frame_);''', r'''        frame_++;
        if (last_update_now_ > 0.0)
            frame_ms_ = frame_ms_ * 0.9 + (now - last_update_now_) * 1000.0 * 0.1;
        last_update_now_ = now;
        images_->begin_frame(frame_);''')

edit(r'''        draw_ms_ = 0.0;''' if False else r'''        page_.doc->draw(reinterpret_cast<litehtml::uint_ptr>(dl), px(0.0f), px(kBar - scroll_), nullptr);''',
     r'''        const double t_draw = now_seconds();
        page_.doc->draw(reinterpret_cast<litehtml::uint_ptr>(dl), px(0.0f), px(kBar - scroll_), nullptr);
        draw_ms_ = draw_ms_ * 0.9 + (now_seconds() - t_draw) * 1000.0 * 0.1;''')

# 4. Certificate warning
edit(r'''        url_ = shown;

        current_html_ = html_from_result(r, requested);''', r'''        url_ = shown;
        cert_.active = !r.ok && r.cert_error;
        if (cert_.active) {
            cert_.url = shown;
            cert_.host = r.cert_host;
            cert_.reason = r.cert_reason;
            xsdk_log_write("security: certificate REFUSED for %s: %s", cert_.host.c_str(), cert_.reason.c_str());
        }
        page_insecure_ = r.ok && r.insecure;

        current_html_ = html_from_result(r, requested);''')

edit(r'''    void click()
    {
        if (cursor_y_ < kBar) {''', r'''    void click()
    {
        if (cert_.active && cursor_y_ >= kBar && cursor_y_ < h_ - kFooter) {
            click_cert_warning();
            return;
        }
        if (cursor_y_ < kBar) {''')

edit(r'''        if (pressed & BTN_START)
            navigate(kHomeUrl, Nav::Push);
    }''', r'''        if (pressed & BTN_START)
            navigate(kHomeUrl, Nav::Push);
        if (pressed & 0x0040) // left stick click shows or hides the diagnostics
            diag_ = !diag_;
    }''')

edit(r'''    void draw_page(ImDrawList *dl)
    {
        if (!page_.doc) {''', r'''    void draw_page(ImDrawList *dl)
    {
        if (cert_.active) {
            draw_cert_warning(dl);
            return;
        }
        if (!page_.doc) {''')

edit(r'''        else
            draw_cursor(dl);
    }''', r'''        else
            draw_cursor(dl);
        if (diag_)
            draw_diag(dl, now);
    }''')

edit(r'''                    dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 130, r.y + 12), IM_COL32(120, 130, 145, 255),
                                "Y: search");''', r'''                    if (page_insecure_)
                        dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 170, r.y + 12), IM_COL32(255, 90, 80, 255),
                                    "NOT VERIFIED");
                    else
                        dl->AddText(font, 20.0f, ImVec2(r.x + r.w - 130, r.y + 12), IM_COL32(120, 130, 145, 255),
                                    "Y: search");''')

edit(r'''    void draw_cursor(ImDrawList *dl)
    {''', r'''    Rect cert_button(int index) const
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
    {''')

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
open(path, "w", encoding="utf-8", newline="\n").write(src)
print("main.cpp patched in %d places" % len(edits))