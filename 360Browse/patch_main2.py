import sys

path = "main.cpp"
src = open(path, encoding="utf-8").read().replace("\r\n", "\n")
edits = []


def edit(old, new):
    edits.append((old, new))


edit(r'''    xsdk_log_write("xbrowser: start (built " __DATE__ " " __TIME__ ")");''',
     r'''    xsdk_log_write("xbrowser: start (built " __DATE__ " " __TIME__ ")");
#ifdef __OPTIMIZE__
    xsdk_log_write("xbrowser: main.cpp was compiled WITH optimization");
#else
    xsdk_log_write("xbrowser: main.cpp was compiled WITHOUT optimization (-O0)");
#endif''')

edit(r'''        page_.doc->on_lbutton_down(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);''',
     r'''        {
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
        page_.doc->on_lbutton_down(px(doc_x), px(doc_y), px(cursor_x_), px(cursor_y_ - kBar), redraw);''')

edit(r'''            xsdk_log_write("click: link %s", link.c_str());
            follow_link(link);
        }''', r'''            xsdk_log_write("click: link %s", link.c_str());
            follow_link(link);
        } else {
            xsdk_log_write("click: that click activated no link");
        }''')

edit(r'''        page_insecure_ = r.ok && r.insecure;''', r'''        page_insecure_ = r.ok && r.insecure;
        if (!r.ok)
            xsdk_log_write("nav: load failed for %s: %s", shown.c_str(), r.error.c_str());''')

edit(r'''    double last_update_now_ = 0.0;''', r'''    double last_update_now_ = 0.0;
    double last_build_ms_ = 0.0;''')

edit(r'''        const double ms = (now_seconds() - started) * 1000.0;''', r'''        const double ms = (now_seconds() - started) * 1000.0;
        last_build_ms_ = ms;''')

edit(r'''        xsdk_log_write("images: relayout took %.0f ms, content height %.0f px", (now_seconds() - started) * 1000.0,
                       page_.content_height);''', r'''        last_build_ms_ = (now_seconds() - started) * 1000.0;
        xsdk_log_write("images: relayout took %.0f ms, content height %.0f px", last_build_ms_,
                       page_.content_height);''')

edit(r'''            if (now - last_relayout_ > 2.5 || (idle && now - last_arrival_ > 0.4)) {''', r'''            // Rebuilding re-parses the whole page (seconds on a big page), so do it rarely: once every picture has
            // arrived, or after at least 8 times the duration of the last rebuild.
            const double gap = std::max(4.0, last_build_ms_ * 0.008);
            if ((idle && now - last_arrival_ > 0.5) || now - last_relayout_ > gap) {''')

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