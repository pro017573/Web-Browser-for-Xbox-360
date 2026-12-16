// Settings: full menu with category sidebar, theme editor, saved to a small text file (with backup).
#include "settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "http.h"
#include "xsdk/log.h"

namespace {

constexpr uint32_t B_UP = 0x0001, B_DOWN = 0x0002, B_LEFT = 0x0004, B_RIGHT = 0x0008, B_START = 0x0010,
                   B_LB = 0x0100, B_RB = 0x0200, B_A = 0x1000, B_B = 0x2000, B_X = 0x4000;
const char *kPath = "game:\\settings.cfg";
const char *kBak = "game:\\settings.bak";
const float kPi = 3.14159265f;
constexpr int kVis = 12;
constexpr float kRowH = 38.0f;

struct Preset {
    const char *name;
    uint32_t accent, bg, toolbar, text; // 0xRRGGBB
};
const Preset kPresets[] = {
    {"Xbox 360 Classic", 0x7CC600, 0x101410, 0x1E2A14, 0xFFFFFF},
    {"Midnight", 0x3A6BFF, 0x0A1020, 0x14213F, 0xE8EEFF},
    {"AMOLED Black", 0x00E5FF, 0x000000, 0x0A0A0A, 0xFFFFFF},
    {"Ocean", 0x00A8FF, 0x08202E, 0x0E3A55, 0xFFFFFF},
    {"Sunset", 0xFF7A18, 0x1E1008, 0x41230F, 0xFFFFFF},
    {"Vaporwave", 0xFF71CE, 0x1A0B2E, 0x3B1C63, 0x01CDFE},
    {"Cyberpunk", 0xFCEE0A, 0x0B0B14, 0x1D1D33, 0x00F0FF},
    {"Forest Green", 0x2E8B57, 0x08140E, 0x123322, 0xFFFFFF},
};
constexpr int kPresetCount = sizeof kPresets / sizeof kPresets[0];

struct Site {
    const char *name, *home, *search;
};
const Site kSites[] = {
    {"DuckDuckGo", "https://duckduckgo.com/", "https://html.duckduckgo.com/html/?q="},
    {"Google", "https://www.google.com/", "https://www.google.com/search?q="},
    {"Bing", "https://www.bing.com/", "https://www.bing.com/search?q="},
    {"Brave", "https://search.brave.com/", "https://search.brave.com/search?q="},
    {"Yahoo", "https://search.yahoo.com/", "https://search.yahoo.com/search?p="},
    {"Ecosia", "https://www.ecosia.org/", "https://www.ecosia.org/search?q="},
    {"Startpage", "https://www.startpage.com/", "https://www.startpage.com/do/search?q="},
    {"Qwant", "https://www.qwant.com/", "https://www.qwant.com/?q="},
    {"Mojeek", "https://www.mojeek.com/", "https://www.mojeek.com/search?q="},
    {"Yandex", "https://yandex.com/", "https://yandex.com/search/?text="},
    {"Swisscows", "https://swisscows.com/", "https://swisscows.com/en/web?query="},
    {"Marginalia", "https://search.marginalia.nu/", "https://search.marginalia.nu/search?query="},
    {"Wikipedia", "https://en.wikipedia.org/wiki/Main_Page", "https://en.wikipedia.org/w/index.php?search="},
};
constexpr int kSiteCount = sizeof kSites / sizeof kSites[0];
constexpr int kSearchCount = kSiteCount - 1; // Wikipedia (last) is homepage-only

const char *kCatNames[11] = {"Appearance", "Cursor", "General", "Display", "Performance", "Privacy & Security",
                             "Controller", "Downloads", "Media", "Advanced", "About"};
const char *kCatWhy[11] = {
    "Not connected.",
    "This needs new drawing code that has not been written.",
    "Not connected to the browser yet.",
    "Display scaling is not connected to settings yet.",
    "No matching switch exists in the browser yet, so it would be a fake setting.",
    "Not connected yet. The browser has no cookies or saved passwords.",
    "Button remapping is not connected yet. The current layout is listed above.",
    "The browser cannot download files to storage yet.",
    "Playback options are not connected to the player yet.",
    "Not connected to the browser yet.",
    "",
};
const char *kElemNames[4] = {"Accent", "Background", "Toolbar", "Text"};

enum Kind {
    K_INFO, K_OFF, K_PRESET, K_ELEM, K_WHEEL, K_HUE, K_SAT, K_VAL, K_RED, K_GREEN, K_BLUE, K_HEX, K_RAIN,
    K_RSPEED, K_RANDOM, K_RESETCOL, K_SLOT, K_SAVESLOT, K_LOADSLOT, K_HOME, K_SEARCH, K_RESETALL,
    K_CSPEED, K_SSPEED, K_CCOLOR, K_CSIZE, K_SINV, K_JS,
    K_HOMETXT, K_STARTUP, K_CONFIRM, K_HINTS, K_DIAG, K_HC, K_JSTIME, K_UA, K_NETTO, K_EXPORT, K_PICBYTES, K_CSSBYTES, K_MAXPIC, K_VOL, K_DLSAVE, K_SYSKB,
    K_CSHAPE, K_CLINE, K_COPA, K_CSHADOW, K_CTRAIL, K_CANIM, K_CDEAD, K_CACCEL, K_CSMOOTH, K_CLRCACHE, K_CLRHIST, K_VIB, K_PKB, K_CLOCK, K_TZ, K_UIALPHA, K_ANIMBG, K_LOADANIM, K_RM0, K_RM1, K_RM2, K_RM3, K_RM4, K_RM5, K_RM6, K_RM7, K_RM8, K_RM9, K_RM10, K_RM11, K_RM12, K_RMRESET, K_RMOPEN, K_THFILE, K_THEXPORT, K_THIMPORT, K_WALL, K_WALLDIM
};
struct Item {
    int cat;
    Kind kind;
    const char *label;
    const char *help;
};
#define OFF(c, l) {c, K_OFF, l, nullptr}
#define INFO(c, l, h) {c, K_INFO, l, h}
const Item kItems[] = {
    // 0 Appearance
    {0, K_PRESET, "Theme preset", "Left/right picks one of 8 built-in themes. Changing any color afterwards makes it Custom."},
    {0, K_ELEM, "Color to edit", "Which part of the interface the editor changes: accent, background, toolbar or text."},
    {0, K_WHEEL, "Color wheel", "Move the left stick to pick hue and saturation on the wheel."},
    {0, K_HUE, "Hue", "Left/right (D-pad or left stick) changes the hue. The right stick moves in small steps."},
    {0, K_SAT, "Saturation", "How strong the color is."},
    {0, K_VAL, "Brightness", "How light or dark the color is."},
    {0, K_RED, "Red", "Red channel, 0 to 255."},
    {0, K_GREEN, "Green", "Green channel, 0 to 255."},
    {0, K_BLUE, "Blue", "Blue channel, 0 to 255."},
    {0, K_HEX, "HEX value", "Left/right picks a digit, A raises it, X lowers it (X does not cancel on this row)."},
    {0, K_RAIN, "Rainbow accent", "Slowly cycles the accent color through the whole spectrum. Editing the accent turns it off."},
    {0, K_RSPEED, "Rainbow speed", "How fast the rainbow cycles."},
    {0, K_RANDOM, "Randomize colors", "Picks a random set of colors. The theme becomes Custom."},
    {0, K_RESETCOL, "Reset this color", "Puts the selected color back to what it was when you opened settings."},
    {0, K_SLOT, "Theme slot", "Three places to keep your own themes. Left/right chooses one."},
    {0, K_SAVESLOT, "Save theme to slot", "Stores the four current colors in the chosen slot."},
    {0, K_LOADSLOT, "Load theme from slot", "Applies the colors stored in the chosen slot."},
    {0, K_OFF, "More interface colors", "Only accent, background, toolbar and text exist in the interface today, so no other colors can be edited."},
    {0, K_OFF, "Corners, borders, font, animations", "Not connected to the drawing code yet."},
    {0, K_THFILE, "Theme file number", "Which file in the themes folder on the USB drive: theme1.txt to theme9.txt."},
    {0, K_THEXPORT, "Export theme to USB", "Writes the four current colors to the chosen file in 360Browse\\themes. Press A."},
    {0, K_THIMPORT, "Import theme from USB", "Reads the chosen file from 360Browse\\themes and applies it. Press A."},
    {0, K_WALL, "Wallpaper", "Picture from 360Browse\\wallpapers named wallpaper1 to wallpaper9 (jpg, png, bmp or gif). It shows behind see-through panels."},
    {0, K_WALLDIM, "Wallpaper brightness", "Darkens the wallpaper so text stays readable."},
    // 1 Cursor
    {1, K_CSPEED, "Cursor speed", "How fast the pointer moves at full left stick. Takes effect at once."},
    {1, K_CSIZE, "Cursor size", "Tiny to extra large. Takes effect at once."},
    {1, K_CCOLOR, "Cursor color", "Color of the arrow. Over a link it still turns to the accent color."},
    {1, K_CSHAPE, "Cursor shape", "Arrow, crosshair, circle or dot. The click point is the tip (arrow) or the center."},
    {1, K_CLINE, "Outline thickness", "Thickness of the dark edge around the cursor."},
    {1, K_COPA, "Cursor opacity", "How see-through the cursor is."},
    {1, K_CSHADOW, "Cursor shadow", "Draws a soft dark copy under the cursor."},
    {1, K_CTRAIL, "Pointer trail", "Fading dots behind the cursor while it moves."},
    {1, K_CANIM, "Click animation", "A ring expands from the cursor when you click."},
    {1, K_CDEAD, "Stick dead zone", "Stick movement below this is ignored. Also applies to scrolling."},
    {1, K_CACCEL, "Acceleration", "Linear: speed follows the stick. Steeper: small pushes are slow, full push is fast."},
    {1, K_CSMOOTH, "Pointer smoothing", "Averages stick movement so the pointer glides. Heavier is smoother but slower to respond."},
    // 2 General
    {2, K_HOME, "Homepage", "Where the browser starts and where Home and Start go. Custom uses the text set below."},
    {2, K_SEARCH, "Search engine", "Used when you type words, not an address, into the keyboard. Some engines ask for a human check."},
    {2, K_HOMETXT, "Custom homepage text", "An address or search words opened at start and by Home when Homepage is Custom. Press A to type it."},
    {2, K_STARTUP, "Startup behavior", "What opens when the browser starts: your homepage, or the last page you were on."},
    INFO(2, "Restore previous session", "Covered by Startup behavior: choose Last page visited. Only the last page is kept, not the Back list."),
    INFO(2, "Tabs and new tab behavior", "The browser shows one page at a time; there are no tabs."),
    {2, K_OFF, "Address suggestions", "Needs changes to the on-screen keyboard that are not written yet."},
    {2, K_OFF, "Default page zoom", "Zoom needs changes to page drawing, clicking and scrolling that are not written yet."},
    INFO(2, "Interface language: English", "No translations exist; the interface is English only."),
    {2, K_CONFIRM, "Confirm before closing", "Asks before quitting when you press Back. A closes the browser, B stays."},
    // 3 Display
    INFO(3, "Screen: 1280x720, scaled to your TV output", "The overlay keeps a margin from the screen edges for overscan."),
    {3, K_HINTS, "Show button hints", "Shows or hides the line of button hints in the footer bar."},
    {3, K_DIAG, "Diagnostics overlay", "Shows the same diagnostics overlay as the left-stick click."},
    {3, K_HC, "High contrast interface", "White text on black for the toolbar, footer and menus. Web pages are not changed."},
    {3, K_OFF, "UI scale, text scale, website zoom", "Scaling needs changes to page drawing, clicking and scrolling that are not written yet."},
    {3, K_OFF, "Page width, overscan, hide interface", "These change page layout code that is not connected to settings yet."},
    // 4 Performance
    INFO(4, "Pictures over 1024 px are shrunk before drawing", "A fixed limit in the picture decoder. It saves memory."),
    INFO(4, "Picture downloads stop at 1600 KB", "A fixed limit. It keeps pages from stalling on huge pictures."),
    {4, K_PICBYTES, "Picture download cap", "Pictures bigger than this are cut off while downloading. Higher shows big photos but slows pages. Next load."},
    {4, K_CSSBYTES, "Stylesheet budget per page", "How much CSS one page may load. Higher looks more like the real site but builds slower. Next load."},
    {4, K_MAXPIC, "Largest picture size", "Pictures are shrunk to fit this many pixels on the long side. Smaller saves memory. Next load."},
    OFF(4, "Performance presets"), OFF(4, "Memory usage display"), OFF(4, "Lazy-load images"),
    // 5 Privacy
    INFO(5, "HTTPS certificates are always verified", "A site with an untrusted certificate is refused, never shown."),
    INFO(5, "Cookies and passwords are not stored", "The browser has no cookie jar and no password manager."),
    {5, K_CLRHIST, "Clear history", "Forgets the Back/Forward list except the page you are on. Press A."},
    {5, K_CLRCACHE, "Clear page cache", "Forgets saved copies of visited pages so they load fresh. Press A."},
    OFF(5, "Private browsing"), OFF(5, "Block popups"), OFF(5, "Website permissions"),
    // 6 Controller
    INFO(6, "A click   B stop or back   X reload   Y keyboard", "Current button layout while browsing."),
    INFO(6, "LB/RB history   Start home   Right stick scroll", "Current button layout while browsing."),
    INFO(6, "Left stick moves the cursor   L-click diagnostics   R-click quick settings", "Current button layout while browsing."),
    {6, K_SSPEED, "Scroll speed", "How fast the right stick scrolls the page. Takes effect at once."},
    {6, K_SINV, "Invert scrolling", "Flips the right stick scroll direction."},
    {6, K_CDEAD, "Stick dead zone", "Stick movement below this is ignored. Also applies to the cursor."},
    {6, K_SYSKB, "Keyboard", "On-screen: the browser's own keyboard. System: the console's keyboard window, which also accepts typing from a USB keyboard. Left/right or A switches."},
    {3, K_CLOCK, "Clock", "Show the time and date in the top right corner. Left/right or A changes it."},
    {3, K_TZ, "Time zone", "Hours from UTC. It does not follow daylight saving, so change it by hand."},
    {0, K_UIALPHA, "Panel opacity", "How see-through the toolbar, tab strip and footer are. Left/right changes it."},
    {0, K_ANIMBG, "Animated background", "A slow shimmer that drifts across the toolbar and footer."},
    {2, K_LOADANIM, "Loading animation", "Bar, Dots, Spinner or Pulse while a page loads."},
    {6, K_RMOPEN, "Remap buttons", "Opens a screen listing every button so you can change what each one does. Hold LB + RB + Start at any time to reset them."},
    {6, K_PKB, "Physical keyboard", "Use a USB keyboard: arrows move the pointer, Enter clicks, Space/PgUp/PgDn scroll, Esc goes back, typing opens the address box."},
    {6, K_VIB, "Vibration", "A short rumble when you click. Off, light or strong."},
    OFF(6, "Controller diagram"),
    // 7 Downloads
    {7, K_DLSAVE, "Save current page", "Saves the page you are on as an .html file in game:\\Downloads (create that folder beside the XEX), or beside the XEX if it is missing. Press A."},
    INFO(7, "Only page HTML can be saved", "Pictures, videos and other files are not kept as raw files, so they cannot be saved yet."), OFF(7, "Download confirmation"), OFF(7, "Progress and speed"),
    OFF(7, "Pause and resume"), OFF(7, "Download history"), OFF(7, "USB storage"),
    // 8 Media
    INFO(8, "Video decoder: FFmpeg software decoding", "Plays MP4 with H.264 video and AAC audio. Click a video to play, A pauses, B stops."),
    OFF(8, "Hardware decoding"), OFF(8, "Preferred resolution"), {8, K_VOL, "Volume", "Video sound level, 0 to 100 percent. Takes effect at once while a video plays."},
    OFF(8, "Subtitles"), OFF(8, "Buffer size"), OFF(8, "Autoplay"), OFF(8, "Remember playback position"),
    // 9 Advanced
    {9, K_JS, "JavaScript", "Turns page scripts on or off. Takes effect the next time a page loads."},
    {9, K_JSTIME, "Script time limit", "How long one script may run before it is stopped. Original keeps the built-in limit. Longer helps heavy pages but can freeze the console longer."},
    INFO(9, "WebGL, WebGPU, WebAssembly: not supported", "The console GPU has no backend for them and the script engine has no WebAssembly."),
    INFO(9, "Script engine: QuickJS", "No ES modules, fetch, cookies or MutationObserver yet, so some sites stay empty."),
    {9, K_UA, "User-agent", "The browser name sent to websites. Some sites send simpler or fuller pages depending on it. Applies to the next request."},
    {9, K_NETTO, "Network timeout", "How long to wait for a server before giving up. Longer helps slow sites. Applies to the next request."},
    {9, K_EXPORT, "Export diagnostics", "Writes game:\\diagnostics.txt (settings and build) and copies the log to game:\\diagnostics_log.txt. Press A."},
    INFO(9, "Image formats: JPEG, PNG, GIF, BMP, SVG", "WebP and inline data: pictures are not supported."),
    INFO(9, "Video: MP4 (H.264 video, AAC audio) via FFmpeg", "Software decoding only. Streaming sites that need scripts to supply the video do not work."),
    INFO(9, "Script console: written to game:\\xbrowser.log", "Page console messages and script errors appear in the log file, not on screen."),
    INFO(9, "Connections: one request at a time per worker", "There is no connection pool, so there is no limit to configure. DNS uses the console's own network settings."),
    {9, K_OFF, "Logging level", "Every log line is written by the console's logging library, which has no filter, so the level cannot be changed."},
    {9, K_RESETALL, "Reset ALL settings", "Puts every setting and saved theme slot back to the defaults. Press A twice to confirm."},
    // 10 About
    INFO(10, "Xbox 360 Web Browser", "Built " __DATE__ " " __TIME__),
    INFO(10, "Settings file: game:\\settings.cfg", "A backup copy is kept in game:\\settings.bak and used if the main file is damaged."),
    INFO(10, "Pictures: JPEG, PNG, GIF, BMP, SVG", "WebP and inline data: pictures are not supported yet."),
};
constexpr int kItemCount = sizeof kItems / sizeof kItems[0];

ImU32 rgb(uint32_t c, int a = 255) { return IM_COL32((c >> 16) & 255, (c >> 8) & 255, c & 255, a); }

struct State {
    bool open = false, quick = false, dirty = false, rainbow = false, armed = false, sinv = false, js = true;
    int cat = 0, row = 0, first = 0, qrow = 0, preset = 0, elem = 0, slot = 0, hexpos = 0, home = 0, search = 0,
        nrows = 0, ignore = 0, cspeed = 4, sspeed = 4, ccol = 0, csize = 2,
        cshape = 0, cline = 2, copa = 4, ctrail = 0, cdead = 0, caccel = 2, csmooth = 0;
    bool cshadow = false, canim = false;
    bool hints = true, diag = false, hc = false;
    int jstime = 0, ua = 0, netto = 1, pb = 1, cb = 1, mp = 2, vol = 10;
    int startup = 0, req_text = 0;
    bool confirm_exit = false, confirm = false, quit = false;
    char homecustom[200] = "";
    int vib = 1;
    int pkb = 1;
    int clk = 0;
    int ualpha = 100;
    int animbg = 0;
    int lanim = 0;
    int remap[13] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    bool rm_open = false;
    int rm_row = 0;
    int thfile = 1;
    int wall = 0;
    int walldim = 100;
    int tz = -5;
    int syskb = 0;
    uint32_t col[4] = {0x7CC600, 0x101410, 0x1E2A14, 0xFFFFFF};
    uint32_t oldcol[4] = {0x7CC600, 0x101410, 0x1E2A14, 0xFFFFFF};
    uint32_t slots[3][4] = {};
    bool slot_used[3] = {false, false, false};
    float h = 0.25f, s = 1.0f, v = 0.78f;
    float rb_h = 0, rb_s = 1, rb_v = 1, rainbow_speed = 0.05f;
    float msg_t = 0, clock = 0;
    char msg[96] = "";
    uint32_t prev = 0, rng = 12345;
    Theme theme{};
} S;
int g_rows[64];
void theme_file_export();
void theme_file_import();
const uint32_t kPhys[13] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0x0010, 0x0040, 0x0080, 0x0001, 0x0002, 0x0004, 0x0008};
const char *kTargetName[14] = {"A", "B", "X", "Y", "LB", "RB", "Start", "Left stick click", "Right stick click",
                               "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Nothing"};
void remap_identity()
{
    for (int i = 0; i < 13; i++)
        S.remap[i] = i;
}
int g_action = 0;

float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
uint32_t pack(float r, float g, float b)
{
    return (uint32_t(clamp01(r) * 255 + 0.5f) << 16) | (uint32_t(clamp01(g) * 255 + 0.5f) << 8) |
           uint32_t(clamp01(b) * 255 + 0.5f);
}
uint32_t hsv_pack(float h, float s, float v)
{
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(h, s, v, r, g, b);
    return pack(r, g, b);
}
void load_edit()
{
    const uint32_t c = S.col[S.elem];
    ImGui::ColorConvertRGBtoHSV(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, S.h, S.s,
                                S.v);
}
void rebuild_theme()
{
    S.theme.accent = rgb(S.col[0]);
    S.theme.background = rgb(S.col[1]);
    S.theme.toolbar = rgb(S.col[2]);
    S.theme.text = rgb(S.col[3]);
    if (S.hc) {
        S.theme.text = rgb(0xFFFFFF);
        S.theme.background = rgb(0x000000);
        S.theme.toolbar = rgb(0x000000);
    }
}
void say(const char *m)
{
    snprintf(S.msg, sizeof S.msg, "%s", m);
    S.msg_t = 3.0f;
}
ImU32 on_col(uint32_t c)
{
    const int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    return (r * 299 + g * 587 + b * 114) / 1000 > 150 ? IM_COL32(0, 0, 0, 255) : IM_COL32(255, 255, 255, 255);
}
void apply_preset(int i)
{
    const Preset &p = kPresets[i];
    S.preset = i;
    S.col[0] = p.accent;
    S.col[1] = p.bg;
    S.col[2] = p.toolbar;
    S.col[3] = p.text;
    S.rainbow = false;
    load_edit();
    S.dirty = true;
    rebuild_theme();
}
void after_edit()
{
    S.preset = -1;
    S.dirty = true;
    if (S.elem == 0 && S.rainbow)
        S.rainbow = false;
    rebuild_theme();
}
void commit_hsv()
{
    S.col[S.elem] = hsv_pack(S.h, S.s, S.v);
    after_edit();
}
float frand()
{
    S.rng = S.rng * 1664525u + 1013904223u;
    return ((S.rng >> 8) & 0xFFFF) / 65535.0f;
}
void random_theme()
{
    const float h = frand();
    S.col[0] = hsv_pack(std::fmod(h + 0.5f, 1.0f), 0.6f + 0.4f * frand(), 0.85f + 0.15f * frand());
    S.col[1] = hsv_pack(h, 0.45f, 0.10f + 0.06f * frand());
    S.col[2] = hsv_pack(h, 0.5f, 0.22f + 0.08f * frand());
    S.col[3] = 0xFFFFFF;
    S.rainbow = false;
    S.preset = -1;
    S.dirty = true;
    load_edit();
    rebuild_theme();
}
void rebuild_rows()
{
    S.nrows = 0;
    for (int i = 0; i < kItemCount && S.nrows < 64; i++)
        if (kItems[i].cat == S.cat)
            g_rows[S.nrows++] = i;
    if (S.row >= S.nrows)
        S.row = 0;
    S.first = 0;
    S.armed = false;
}
void move_row(int d)
{
    S.row = (S.row + d + S.nrows) % S.nrows;
    S.armed = false;
    if (S.row < S.first)
        S.first = S.row;
    if (S.row >= S.first + kVis)
        S.first = S.row - kVis + 1;
    if (S.nrows <= kVis)
        S.first = 0;
}

void copy_file(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb");
    if (!a)
        return;
    FILE *b = fopen(to, "wb");
    if (b) {
        char buf[512];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, a)) > 0)
            fwrite(buf, 1, n, b);
        fclose(b);
    }
    fclose(a);
}

void save()
{
    copy_file(kPath, kBak);
    FILE *f = fopen(kPath, "w");
    if (!f) {
        xsdk_log_write("settings: could not save to %s", kPath);
        say("Could not save settings");
        return;
    }
    fprintf(f, "accent=%06X\nbg=%06X\ntoolbar=%06X\ntext=%06X\n", S.col[0], S.col[1], S.col[2], S.col[3]);
    fprintf(f, "rainbow=%d\nrainbow_speed=%.3f\npreset=%d\nhome=%d\nsearch=%d\n", S.rainbow ? 1 : 0, S.rainbow_speed,
            S.preset, S.home, S.search);
    fprintf(f, "cspeed=%d\nsspeed=%d\nccol=%d\ncsize=%d\nsinv=%d\njs=%d\n", S.cspeed, S.sspeed, S.ccol, S.csize,
            S.sinv ? 1 : 0, S.js ? 1 : 0);
    fprintf(f, "vib=%d\n", S.vib);
    fprintf(f, "pkb=%d\n", S.pkb);
    fprintf(f, "clk=%d\n", S.clk);
    fprintf(f, "tz=%d\n", S.tz);
    fprintf(f, "ualpha=%d\n", S.ualpha);
    fprintf(f, "animbg=%d\n", S.animbg);
    fprintf(f, "lanim=%d\n", S.lanim);
    fprintf(f, "thfile=%d\nwall=%d\nwalldim=%d\n", S.thfile, S.wall, S.walldim);
    fprintf(f, "remap=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", S.remap[0], S.remap[1], S.remap[2], S.remap[3], S.remap[4], S.remap[5], S.remap[6], S.remap[7], S.remap[8], S.remap[9], S.remap[10], S.remap[11], S.remap[12]);
    fprintf(f, "syskb=%d\n", S.syskb);
    fprintf(f, "startup=%d\nconfirm=%d\nhomecustom=%s\n", S.startup, S.confirm_exit ? 1 : 0, S.homecustom);
    fprintf(f, "hints=%d\ndiag=%d\nhc=%d\njstime=%d\n", S.hints ? 1 : 0, S.diag ? 1 : 0, S.hc ? 1 : 0, S.jstime);
    fprintf(f, "ua=%d\nnetto=%d\npb=%d\ncb=%d\nmp=%d\n", S.ua, S.netto, S.pb, S.cb, S.mp);
    fprintf(f, "vol=%d\n", S.vol);
    fprintf(f, "cshape=%d\ncline=%d\ncopa=%d\ncshadow=%d\nctrail=%d\ncanim=%d\ncdead=%d\ncaccel=%d\ncsmooth=%d\n", S.cshape,
            S.cline, S.copa, S.cshadow ? 1 : 0, S.ctrail, S.canim ? 1 : 0, S.cdead, S.caccel, S.csmooth);
    for (int i = 0; i < 3; i++)
        if (S.slot_used[i])
            fprintf(f, "slot%d=%06X,%06X,%06X,%06X\n", i + 1, S.slots[i][0], S.slots[i][1], S.slots[i][2],
                    S.slots[i][3]);
    fclose(f);
    S.dirty = false;
    xsdk_log_write("settings: saved");
    say("Saved");
}

bool parse_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    unsigned c[4] = {0, 0, 0, 0};
    int got = 0, rb = 0, pr = -1, hm = 0, sr = 0, cs = 4, ss = 4, cc = 0, cz = 2, sv = 0, js = 1, x_sh = 0, x_li = 2, x_op = 4, x_sd = 0, x_tr = 0, x_an = 0, x_dz = 0, x_ac = 2, x_sm = 0, x_st = 0, x_cf = 0, x_vb = 1;
    float sp = 0.05f;
    unsigned sl[3][4] = {};
    bool su[3] = {false, false, false};
    char line[400];
    char hc[200] = "";
    int y_hi = 1, y_dg = 0, y_hc = 0, y_jt = 0, y_ua = 0, y_nt = 1, y_pb = 1, y_cb = 1, y_mp = 2, y_vo = 10;
    while (fgets(line, sizeof line, f)) {
        int si = 0;
        unsigned a = 0, b = 0, cl = 0, d = 0;
        if (sscanf(line, "slot%d=%x,%x,%x,%x", &si, &a, &b, &cl, &d) == 5) {
            if (si >= 1 && si <= 3) {
                sl[si - 1][0] = a & 0xFFFFFF;
                sl[si - 1][1] = b & 0xFFFFFF;
                sl[si - 1][2] = cl & 0xFFFFFF;
                sl[si - 1][3] = d & 0xFFFFFF;
                su[si - 1] = true;
            }
        } else if (sscanf(line, "accent=%x", &c[0]) == 1) got |= 1;
        else if (sscanf(line, "bg=%x", &c[1]) == 1) got |= 2;
        else if (sscanf(line, "toolbar=%x", &c[2]) == 1) got |= 4;
        else if (sscanf(line, "text=%x", &c[3]) == 1) got |= 8;
        else if (sscanf(line, "rainbow_speed=%f", &sp) == 1) {}
        else if (sscanf(line, "rainbow=%d", &rb) == 1) {}
        else if (sscanf(line, "preset=%d", &pr) == 1) {}
        else if (sscanf(line, "home=%d", &hm) == 1) {}
        else if (sscanf(line, "search=%d", &sr) == 1) {}
        else if (sscanf(line, "cspeed=%d", &cs) == 1) {}
        else if (sscanf(line, "sspeed=%d", &ss) == 1) {}
        else if (sscanf(line, "ccol=%d", &cc) == 1) {}
        else if (sscanf(line, "csize=%d", &cz) == 1) {}
        else if (sscanf(line, "sinv=%d", &sv) == 1) {}
        else if (sscanf(line, "js=%d", &js) == 1) {}
        else if (sscanf(line, "hints=%d", &y_hi) == 1) {}
        else if (sscanf(line, "diag=%d", &y_dg) == 1) {}
        else if (sscanf(line, "hc=%d", &y_hc) == 1) {}
        else if (sscanf(line, "jstime=%d", &y_jt) == 1) {}
        else if (sscanf(line, "ua=%d", &y_ua) == 1) {}
        else if (sscanf(line, "netto=%d", &y_nt) == 1) {}
        else if (sscanf(line, "pb=%d", &y_pb) == 1) {}
        else if (sscanf(line, "cb=%d", &y_cb) == 1) {}
        else if (sscanf(line, "mp=%d", &y_mp) == 1) {}
        else if (sscanf(line, "vol=%d", &y_vo) == 1) {}
        else if (sscanf(line, "startup=%d", &x_st) == 1) {}
        else if (sscanf(line, "confirm=%d", &x_cf) == 1) {}
        else if (strncmp(line, "homecustom=", 11) == 0) {
            snprintf(hc, sizeof hc, "%s", line + 11);
            size_t L = strlen(hc);
            while (L > 0 && (hc[L - 1] == '\n' || hc[L - 1] == '\r'))
                hc[--L] = 0;
        }
        else if (sscanf(line, "vib=%d", &x_vb) == 1) {}
        else if (sscanf(line, "pkb=%d", &S.pkb) == 1) {}
        else if (sscanf(line, "clk=%d", &S.clk) == 1) {}
        else if (sscanf(line, "tz=%d", &S.tz) == 1) {}
        else if (sscanf(line, "ualpha=%d", &S.ualpha) == 1) {}
        else if (sscanf(line, "animbg=%d", &S.animbg) == 1) {}
        else if (sscanf(line, "lanim=%d", &S.lanim) == 1) {}
        else if (sscanf(line, "thfile=%d", &S.thfile) == 1) {}
        else if (sscanf(line, "wall=%d", &S.wall) == 1) {}
        else if (sscanf(line, "walldim=%d", &S.walldim) == 1) {}
        else if (sscanf(line, "remap=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", &S.remap[0], &S.remap[1], &S.remap[2], &S.remap[3], &S.remap[4], &S.remap[5], &S.remap[6], &S.remap[7], &S.remap[8], &S.remap[9], &S.remap[10], &S.remap[11], &S.remap[12]) == 13) {}
        else if (sscanf(line, "syskb=%d", &S.syskb) == 1) {}
        else if (sscanf(line, "cshape=%d", &x_sh) == 1) {}
        else if (sscanf(line, "cline=%d", &x_li) == 1) {}
        else if (sscanf(line, "copa=%d", &x_op) == 1) {}
        else if (sscanf(line, "cshadow=%d", &x_sd) == 1) {}
        else if (sscanf(line, "ctrail=%d", &x_tr) == 1) {}
        else if (sscanf(line, "canim=%d", &x_an) == 1) {}
        else if (sscanf(line, "cdead=%d", &x_dz) == 1) {}
        else if (sscanf(line, "caccel=%d", &x_ac) == 1) {}
        else if (sscanf(line, "csmooth=%d", &x_sm) == 1) {}
    }
    fclose(f);
    if (got != 15)
        return false;
    for (int i = 0; i < 4; i++)
        S.col[i] = c[i] & 0xFFFFFF;
    S.rainbow = rb != 0;
    S.rainbow_speed = sp < 0.005f ? 0.005f : (sp > 0.5f ? 0.5f : sp);
    S.preset = (pr >= 0 && pr < kPresetCount) ? pr : -1;
    S.home = (hm >= 0 && hm <= kSiteCount) ? hm : 0;
    S.search = (sr >= 0 && sr < kSearchCount) ? sr : 0;
    S.cspeed = (cs >= 0 && cs < 9) ? cs : 4;
    S.sspeed = (ss >= 0 && ss < 9) ? ss : 4;
    S.ccol = (cc >= 0 && cc < 7) ? cc : 0;
    S.csize = (cz >= 0 && cz < 5) ? cz : 2;
    S.sinv = sv != 0;
    S.js = js != 0;
    S.hints = y_hi != 0;
    S.diag = y_dg != 0;
    S.hc = y_hc != 0;
    S.jstime = (y_jt >= 0 && y_jt < 5) ? y_jt : 0;
    S.ua = (y_ua >= 0 && y_ua < 4) ? y_ua : 0;
    S.netto = (y_nt >= 0 && y_nt < 5) ? y_nt : 1;
    S.pb = (y_pb >= 0 && y_pb < 4) ? y_pb : 1;
    S.cb = (y_cb >= 0 && y_cb < 3) ? y_cb : 1;
    S.mp = (y_mp >= 0 && y_mp < 3) ? y_mp : 2;
    S.vol = (y_vo >= 0 && y_vo <= 10) ? y_vo : 10;
    S.startup = (x_st >= 0 && x_st < 2) ? x_st : 0;
    S.confirm_exit = x_cf != 0;
    snprintf(S.homecustom, sizeof S.homecustom, "%s", hc);
    S.vib = (x_vb >= 0 && x_vb < 3) ? x_vb : 1;
    S.cshape = (x_sh >= 0 && x_sh < 4) ? x_sh : 0;
    S.cline = (x_li >= 0 && x_li < 5) ? x_li : 2;
    S.copa = (x_op >= 0 && x_op < 5) ? x_op : 4;
    S.cshadow = x_sd != 0;
    S.ctrail = (x_tr >= 0 && x_tr < 4) ? x_tr : 0;
    S.canim = x_an != 0;
    S.cdead = (x_dz >= 0 && x_dz < 7) ? x_dz : 0;
    S.caccel = (x_ac >= 0 && x_ac < 5) ? x_ac : 2;
    S.csmooth = (x_sm >= 0 && x_sm < 5) ? x_sm : 0;
    for (int i = 0; i < 3; i++) {
        S.slot_used[i] = su[i];
        for (int k = 0; k < 4; k++)
            S.slots[i][k] = sl[i][k];
    }
    if (S.rainbow) {
        float hh, ss2, vv;
        ImGui::ColorConvertRGBtoHSV(((S.col[0] >> 16) & 255) / 255.0f, ((S.col[0] >> 8) & 255) / 255.0f,
                                    (S.col[0] & 255) / 255.0f, hh, ss2, vv);
        S.rb_h = hh;
        S.rb_s = ss2 < 0.5f ? 0.5f : ss2;
        S.rb_v = vv < 0.7f ? 0.7f : vv;
    }
    return true;
}

void reset_extras()
{
    S.home = 0;
    S.search = 0;
    S.cspeed = 4;
    S.sspeed = 4;
    S.ccol = 0;
    S.csize = 2;
    S.sinv = false;
    S.js = true;
    S.hints = true;
    S.diag = false;
    S.hc = false;
    S.jstime = 0;
    S.ua = 0;
    S.netto = 1;
    S.pb = 1;
    S.cb = 1;
    S.mp = 2;
    S.vol = 10;
    S.startup = 0;
    S.confirm_exit = false;
    S.homecustom[0] = 0;
    S.vib = 1;
    S.pkb = 1;
    S.clk = 0;
    S.tz = -5;
    S.ualpha = 100;
    S.animbg = 0;
    S.lanim = 0;
    remap_identity();
    S.thfile = 1;
    S.wall = 0;
    S.walldim = 100;
    S.syskb = 0;
    S.cshape = 0;
    S.cline = 2;
    S.copa = 4;
    S.cshadow = false;
    S.ctrail = 0;
    S.canim = false;
    S.cdead = 0;
    S.caccel = 2;
    S.csmooth = 0;
    for (int i = 0; i < 3; i++)
        S.slot_used[i] = false;
}

const char *kUaName[4] = {"Xbox 360 (default)", "Desktop Chrome", "Desktop Firefox", "iPhone Safari"};
const char *kUaStr[4] = {
    "Mozilla/5.0 (compatible; XboxBrowser/0.1; Xbox 360)",
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:121.0) Gecko/20100101 Firefox/121.0",
    "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Mobile/15E148 Safari/604.1"};
const int kNetSecs[5] = {5, 10, 20, 30, 60};

void apply_net()
{
    http_set_user_agent(kUaStr[S.ua]);
    http_set_timeout_seconds(kNetSecs[S.netto]);
}

bool write_report()
{
    FILE *f = fopen("game:\\diagnostics.txt", "w");
    if (!f)
        return false;
    fprintf(f, "Xbox 360 Web Browser diagnostics\nBuilt %s %s\n\n", __DATE__, __TIME__);
    fprintf(f, "Theme colors: accent %06X, background %06X, toolbar %06X, text %06X (preset %d)\n", S.col[0], S.col[1],
            S.col[2], S.col[3], S.preset);
    fprintf(f, "Homepage: %s   Search engine: %s   Custom homepage text: %s\n",
            S.home >= kSiteCount ? "Custom" : kSites[S.home].name, kSites[S.search].name, S.homecustom);
    fprintf(f, "Startup: %s   Confirm exit: %d   JavaScript: %d   Script time limit option: %d\n",
            S.startup ? "last page" : "homepage", S.confirm_exit ? 1 : 0, S.js ? 1 : 0, S.jstime);
    fprintf(f, "User-agent: %s\nNetwork timeout: %d s\n", kUaName[S.ua], kNetSecs[S.netto]);
    fprintf(f, "Cursor: shape %d size %d speed %d  Scroll speed %d inverted %d  Vibration %d\n", S.cshape, S.csize,
            S.cspeed, S.sspeed, S.sinv ? 1 : 0, S.vib);
    fprintf(f, "Display: hints %d diagnostics %d high contrast %d\n", S.hints ? 1 : 0, S.diag ? 1 : 0, S.hc ? 1 : 0);
    fprintf(f, "\nThe full log is in game:\\xbrowser.log\n");
    fclose(f);
    copy_file("game:\\xbrowser.log", "game:\\diagnostics_log.txt");
    return true;
}

void open_full()
{
    S.quick = false;
    S.open = true;
    S.ignore = 1;
    std::memcpy(S.oldcol, S.col, sizeof S.col);
    load_edit();
    rebuild_rows();
}

void do_reset_all()
{
    apply_preset(0);
    reset_extras();
    apply_net();
    S.armed = false;
    S.dirty = true;
    say("All settings reset (not saved until you close)");
}

float held_delta(const PadState &pad, float lx, float rx, float fdt)
{
    float d = lx;
    if (pad.buttons & B_LEFT) d -= 1.0f;
    if (pad.buttons & B_RIGHT) d += 1.0f;
    return d * 0.4f * fdt + rx * 0.08f * fdt;
}

void set_channel(int shift, float delta)
{
    int ch = (S.col[S.elem] >> shift) & 255;
    float f = clamp01(ch / 255.0f + delta);
    ch = int(f * 255 + 0.5f);
    S.col[S.elem] = (S.col[S.elem] & ~(255u << shift)) | (uint32_t(ch) << shift);
    load_edit();
    after_edit();
}

void hex_step(int dir)
{
    const int sh = (5 - S.hexpos) * 4;
    uint32_t c = S.col[S.elem];
    uint32_t n = (c >> sh) & 15u;
    n = dir > 0 ? (n + 1) & 15u : (n + 15) & 15u;
    S.col[S.elem] = (c & ~(15u << sh)) | (n << sh);
    load_edit();
    after_edit();
}

void quick_update(uint32_t pressed)
{
    if (pressed & (B_B | B_START | B_X)) {
        S.quick = false;
        if (S.dirty)
            save();
        return;
    }
    if (pressed & B_UP)
        S.qrow = (S.qrow + 2) % 3;
    if (pressed & B_DOWN)
        S.qrow = (S.qrow + 1) % 3;
    const int dir = (pressed & B_LEFT) ? -1 : 1;
    if (S.qrow == 0 && (pressed & (B_LEFT | B_RIGHT | B_A))) {
        const int cur = S.preset < 0 ? 0 : S.preset;
        apply_preset((cur + kPresetCount + dir) % kPresetCount);
    } else if (S.qrow == 1 && (pressed & (B_LEFT | B_RIGHT | B_A))) {
        S.search = (S.search + kSearchCount + dir) % kSearchCount;
        S.dirty = true;
    } else if (S.qrow == 2 && (pressed & B_A)) {
        open_full();
    }
}

} // namespace

bool settings_open() { return S.open || S.quick || S.confirm; }
const Theme &theme_current() { return S.theme; }
std::string settings_home_url() { return kSites[S.home >= kSiteCount ? 0 : S.home].home; }
std::string settings_search_prefix() { return kSites[S.search].search; }
static const float kSpeedTab[9] = {0.4f, 0.55f, 0.7f, 0.85f, 1.0f, 1.2f, 1.5f, 1.8f, 2.2f};
static const float kSizeTab[5] = {0.7f, 0.85f, 1.0f, 1.3f, 1.6f};
static const char *kSizeName[5] = {"Tiny", "Small", "Medium", "Large", "Extra large"};
static const uint32_t kCurCols[7] = {0, 0xFFFFFF, 0xFF3030, 0x30E050, 0x3080FF, 0xFFD020, 0x000000};
static const char *kCurColName[7] = {"Default", "White", "Red", "Green", "Blue", "Yellow", "Black"};
static const char *kShapeName[4] = {"Arrow", "Crosshair", "Circle", "Dot"};
static const char *kLineName[5] = {"None", "Thin", "Normal", "Thick", "Extra thick"};
static const float kLineW[5] = {0.0f, 1.0f, 2.0f, 3.5f, 5.0f};
static const char *kOpaName[5] = {"40%", "55%", "70%", "85%", "100%"};
static const float kOpaTab[5] = {0.4f, 0.55f, 0.7f, 0.85f, 1.0f};
static const char *kTrailName[4] = {"Off", "Short", "Medium", "Long"};
static const int kTrailLen[4] = {0, 6, 12, 22};
static const char *kDeadName[7] = {"None", "10%", "15%", "20%", "25%", "30%", "40%"};
static const float kDeadTab[7] = {0.0f, 0.10f, 0.15f, 0.20f, 0.25f, 0.30f, 0.40f};
static const char *kAccelName[5] = {"Linear", "Gentle", "Standard", "Steep", "Very steep"};
static const float kAccelTab[5] = {1.0f, 1.5f, 2.0f, 2.5f, 3.0f};
static const char *kSmoothName[5] = {"Off", "Light", "Medium", "Heavy", "Very heavy"};
static const float kSmoothTab[5] = {0.0f, 0.35f, 0.55f, 0.75f, 0.88f};

static float g_sm[2] = {0.0f, 0.0f};
float settings_stick(float v, int axis)
{
    const float dz = kDeadTab[S.cdead];
    float a = v < 0 ? -v : v;
    const float sgn = v < 0 ? -1.0f : 1.0f;
    a = a < dz ? 0.0f : (a - dz) / (1.0f - dz);
    float out = sgn * std::pow(a, kAccelTab[S.caccel]);
    if (axis < 2 && S.csmooth > 0) {
        const float k = kSmoothTab[S.csmooth];
        g_sm[axis] = g_sm[axis] * k + out * (1.0f - k);
        out = g_sm[axis];
        if (std::fabs(out) < 0.001f)
            out = 0.0f;
    }
    return out;
}
int settings_take_action()
{
    const int a = g_action;
    g_action = 0;
    return a;
}

static float g_tx[24], g_ty[24], g_tt[24];
static int g_th = 0, g_tc = 0;
static float g_clk = -10.0f, g_clx = 0.0f, g_cly = 0.0f;
void settings_note_click(float x, float y)
{
    if (S.canim) {
        g_clk = S.clock;
        g_clx = x;
        g_cly = y;
    }
}
static ImU32 alpha_mul(ImU32 c, float a)
{
    const int al = static_cast<int>(((c >> 24) & 255u) * a + 0.5f);
    return (c & 0x00FFFFFFu) | (static_cast<ImU32>(al) << 24);
}
void settings_draw_cursor(ImDrawList *dl, float x, float y, bool pointer)
{
    const float k = kSizeTab[S.csize];
    const float op = kOpaTab[S.copa];
    const ImU32 fill = alpha_mul(settings_cursor_color(pointer), op);
    const ImU32 edge = alpha_mul(settings_cursor_edge(pointer), op);
    const float ow = kLineW[S.cline];
    const int tl = kTrailLen[S.ctrail];
    if (tl > 0) {
        const int last = (g_th + 23) % 24;
        if (g_tc == 0 || std::fabs(x - g_tx[last]) + std::fabs(y - g_ty[last]) > 2.0f) {
            g_tx[g_th] = x;
            g_ty[g_th] = y;
            g_tt[g_th] = S.clock;
            g_th = (g_th + 1) % 24;
            if (g_tc < 24)
                g_tc++;
        }
        const float life = 0.1f + 0.025f * tl; // seconds before a dot has faded away
        const int n = g_tc < tl ? g_tc : tl;
        for (int i = 0; i < n; i++) {
            const int idx = (g_th - 1 - i + 48) % 24;
            const float a = (S.clock - g_tt[idx]) / life;
            if (a >= 1.0f)
                break;
            const float f = 1.0f - a;
            dl->AddCircleFilled(ImVec2(g_tx[idx], g_ty[idx]), (2.0f + 3.0f * f) * k,
                                alpha_mul(settings_cursor_color(false), 0.5f * f * op), 12);
        }
    } else {
        g_tc = 0;
    }
    const float age = S.clock - g_clk;
    if (age >= 0.0f && age < 0.4f) {
        const float t = age / 0.4f;
        dl->AddCircle(ImVec2(g_clx, g_cly), (6.0f + 28.0f * t) * k, alpha_mul(S.theme.accent, 1.0f - t), 24, 3.0f);
    }
    auto shape = [&](float ox, float oy, ImU32 f, ImU32 e, float w) {
        const float X = x + ox, Y = y + oy;
        switch (S.cshape) {
        case 0:
            dl->AddTriangleFilled(ImVec2(X, Y), ImVec2(X, Y + 26.0f * k), ImVec2(X + 17.0f * k, Y + 18.0f * k), f);
            dl->AddTriangleFilled(ImVec2(X + 5.0f * k, Y + 17.0f * k), ImVec2(X + 11.0f * k, Y + 30.0f * k),
                                  ImVec2(X + 15.0f * k, Y + 28.0f * k), f);
            if (w > 0.0f)
                dl->AddTriangle(ImVec2(X, Y), ImVec2(X, Y + 26.0f * k), ImVec2(X + 17.0f * k, Y + 18.0f * k), e, w);
            break;
        case 1: {
            const float L = 13.0f * k;
            if (w > 0.0f) {
                dl->AddLine(ImVec2(X - L, Y), ImVec2(X + L, Y), e, 2.0f + 2.0f * w);
                dl->AddLine(ImVec2(X, Y - L), ImVec2(X, Y + L), e, 2.0f + 2.0f * w);
            }
            dl->AddLine(ImVec2(X - L, Y), ImVec2(X + L, Y), f, 2.0f);
            dl->AddLine(ImVec2(X, Y - L), ImVec2(X, Y + L), f, 2.0f);
            break;
        }
        case 2:
            dl->AddCircleFilled(ImVec2(X, Y), 9.0f * k, f, 24);
            if (w > 0.0f)
                dl->AddCircle(ImVec2(X, Y), 9.0f * k, e, 24, w);
            break;
        default:
            dl->AddCircleFilled(ImVec2(X, Y), 5.0f * k, f, 16);
            if (w > 0.0f)
                dl->AddCircle(ImVec2(X, Y), 5.0f * k, e, 16, w);
            break;
        }
    };
    if (S.cshadow)
        shape(3.0f, 3.0f, IM_COL32(0, 0, 0, 90), 0, 0.0f);
    shape(0.0f, 0.0f, fill, edge, ow);
}
float settings_cursor_speed() { return kSpeedTab[S.cspeed]; }
float settings_scroll_speed() { return kSpeedTab[S.sspeed] * (S.sinv ? -1.0f : 1.0f); }
float settings_cursor_scale() { return kSizeTab[S.csize]; }
bool settings_js_enabled() { return S.js; }
int settings_volume_percent() { return S.vol * 10; }
std::string settings_save_download(const std::string &name, const std::string &data)
{
    const std::string a = "D:\\xbox 360 browser\\Downloads\\" + name;
    const std::string b = "\\Device\\Mass0\\xbox 360 browser\\Downloads\\" + name;
    const std::string c2 = "game:\\Downloads\\" + name;
    const std::string d = "game:\\" + name;
    const std::string *paths[4] = {&a, &b, &c2, &d};
    for (const std::string *p : paths) {
        FILE *f = fopen(p->c_str(), "wb");
        if (!f)
            continue;
        const size_t n = fwrite(data.data(), 1, data.size(), f);
        fclose(f);
        if (n == data.size())
            return *p;
    }
    return "";
}
size_t settings_picture_bytes() { static const size_t t[4] = {800, 1600, 3200, 6400}; return t[S.pb] * 1024u; }
size_t settings_css_bytes() { static const size_t t[3] = {400, 800, 1600}; return t[S.cb] * 1024u; }
int settings_max_picture() { static const int t[3] = {256, 512, 1024}; return t[S.mp]; }
bool settings_show_hints() { return S.hints; }
bool settings_diag() { return S.diag; }
int settings_script_seconds() { static const int t[5] = {0, 5, 10, 20, 40}; return t[S.jstime]; }
std::string settings_home_text() { return S.home >= kSiteCount ? std::string(S.homecustom) : std::string(); }
int settings_take_text_request() { const int r = S.req_text; S.req_text = 0; return r; }
std::string settings_get_text(int which) { return which == 1 ? std::string(S.homecustom) : std::string(); }
void settings_set_text(int which, const std::string &t)
{
    if (which != 1)
        return;
    snprintf(S.homecustom, sizeof S.homecustom, "%.199s", t.c_str());
    if (S.homecustom[0])
        S.home = kSiteCount;
    S.dirty = true;
}
void settings_suspend_for_text() { S.open = false; }
void settings_resume() { S.open = true; S.ignore = 1; }
int settings_startup_mode() { return S.startup; }
void settings_note_url(const std::string &url)
{
    if (url.compare(0, 4, "http") != 0)
        return;
    FILE *f = fopen("game:\\lasturl.txt", "w");
    if (!f)
        return;
    fputs(url.c_str(), f);
    fclose(f);
}
std::string settings_last_url()
{
    FILE *f = fopen("game:\\lasturl.txt", "r");
    if (!f)
        return "";
    char buf[1024];
    std::string out;
    if (fgets(buf, sizeof buf, f))
        out = buf;
    fclose(f);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
        out.pop_back();
    return out;
}
bool settings_request_exit()
{
    if (!S.confirm_exit || S.confirm)
        return true;
    S.confirm = true;
    S.open = false;
    S.quick = false;
    return false;
}
bool settings_wants_quit() { return S.quit; }
int settings_vibration() { return S.vib; }
bool settings_physical_keyboard() { return S.pkb != 0; }
int settings_clock_mode() { return S.clk; }
int settings_tz_hours() { return S.tz; }
int settings_panel_opacity() { return S.ualpha < 50 ? 50 : (S.ualpha > 100 ? 100 : S.ualpha); }
bool settings_anim_bg() { return S.animbg != 0; }
int settings_load_anim() { return S.lanim & 3; }
int settings_wallpaper() { return (S.wall < 0 || S.wall > 9) ? 0 : S.wall; }
int settings_wall_dim() { return (S.walldim < 25 || S.walldim > 100) ? 100 : S.walldim; }
uint32_t settings_remap_buttons(uint32_t raw)
{
    static bool fs_logged = false;
    if ((raw & 0x0310u) != 0x0310u)
        fs_logged = false;
    if ((raw & 0x0310u) == 0x0310u) { // LB + RB + Start: the failsafe
        if (!fs_logged) {
            fs_logged = true;
            xsdk_log_write("settings: LB+RB+Start failsafe pressed");
        }
        bool changed = false;
        for (int i = 0; i < 13; i++)
            if (S.remap[i] != i)
                changed = true;
        if (changed) {
            remap_identity();
            save();
            say("Buttons reset to normal");
            xsdk_log_write("settings: button mapping reset by LB+RB+Start");
        }
        return raw;
    }
    uint32_t all = 0;
    for (int i = 0; i < 13; i++)
        all |= kPhys[i];
    uint32_t out = raw & ~all;
    for (int i = 0; i < 13; i++) {
        if (!(raw & kPhys[i]))
            continue;
        int t = S.remap[i];
        if (t < 0 || t > 13)
            t = i;
        if (t < 13)
            out |= kPhys[t];
    }
    return out;
}
bool settings_system_keyboard() { return S.syskb != 0; }
ImU32 settings_cursor_color(bool pointer)
{
    if (pointer)
        return S.theme.accent;
    return S.ccol ? rgb(kCurCols[S.ccol]) : IM_COL32(255, 255, 255, 255);
}
ImU32 settings_cursor_edge(bool pointer)
{
    return (!pointer && S.ccol == 6) ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255);
}

void settings_load()
{
    apply_preset(0);
    reset_extras();
    S.dirty = false;
    if (parse_file(kPath)) {
        xsdk_log_write("settings: loaded");
    } else if (parse_file(kBak)) {
        xsdk_log_write("settings: main file missing or damaged, loaded the backup");
        S.dirty = true;
    } else {
        xsdk_log_write("settings: no usable saved settings, using defaults");
    }
    S.elem = 0;
    load_edit();
    rebuild_theme();
    rebuild_rows();
    apply_net();
}

void settings_toggle()
{
    if (S.quick) {
        S.quick = false;
        if (S.dirty)
            save();
        return;
    }
    if (!S.open) {
        open_full();
        return;
    }
    S.open = false;
    if (S.dirty)
        save();
}

void settings_quick_toggle()
{
    if (S.open)
        return;
    S.quick = !S.quick;
    S.qrow = 0;
    S.ignore = 1;
    if (!S.quick && S.dirty)
        save();
}

void settings_update(const PadState &pad, double dt)
{
    const float fdt = static_cast<float>(dt);
    S.rng ^= static_cast<uint32_t>(fdt * 1000000.0f);
    S.clock += fdt;
    if (S.rainbow) {
        S.rb_h += S.rainbow_speed * fdt;
        if (S.rb_h > 1.0f) S.rb_h -= 1.0f;
        S.col[0] = hsv_pack(S.rb_h, S.rb_s, S.rb_v);
        rebuild_theme();
        if (S.open && S.elem == 0)
            load_edit();
    }
    uint32_t pressed = pad.buttons & ~S.prev;
    S.prev = pad.buttons;
    if (S.msg_t > 0) S.msg_t -= fdt;
    if (S.ignore) {
        S.ignore = 0;
        pressed = 0;
    }
    if (S.confirm) {
        if (pressed & B_A) S.quit = true;
        if (pressed & (B_B | B_X)) S.confirm = false;
        return;
    }
    if (S.quick) {
        quick_update(pressed);
        return;
    }
    if (!S.open)
        return;

    if (S.rm_open) {
        if (pressed & B_B) {
            S.rm_open = false;
            return;
        }
        if (pressed & B_UP)
            S.rm_row = (S.rm_row + 12) % 13;
        if (pressed & B_DOWN)
            S.rm_row = (S.rm_row + 1) % 13;
        if (pressed & (B_LEFT | B_RIGHT | B_A)) {
            const int d2 = (pressed & B_LEFT) ? -1 : 1;
            S.remap[S.rm_row] = (S.remap[S.rm_row] + 14 + d2) % 14;
            S.dirty = true;
        }
        if (pressed & B_X) {
            remap_identity();
            S.dirty = true;
            say("Buttons back to normal");
        }
        return;
    }

    const Item &it = kItems[g_rows[S.row]];
    if ((pressed & B_X) && it.kind != K_HEX) { // cancel: throw away unsaved changes
        settings_load();
        S.open = false;
        S.dirty = false;
        return;
    }
    if (pressed & (B_B | B_START)) {
        settings_toggle();
        return;
    }
    if (pressed & B_LB) { S.cat = (S.cat + 10) % 11; S.row = 0; rebuild_rows(); return; }
    if (pressed & B_RB) { S.cat = (S.cat + 1) % 11; S.row = 0; rebuild_rows(); return; }
    if (pressed & B_UP) move_row(-1);
    if (pressed & B_DOWN) move_row(1);
    const Item &cur = kItems[g_rows[S.row]];

    auto dead = [](float v) { return std::fabs(v) < 0.25f ? 0.0f : v; };
    const float lx = dead(pad.lx), ly = dead(pad.ly), rx = dead(pad.rx);
    const bool change = (pressed & (B_LEFT | B_RIGHT | B_A)) != 0;
    const int dir = (pressed & B_LEFT) ? -1 : 1;

    if (cur.kind >= K_RM0 && cur.kind <= K_RM12) {
        if (change) {
            int &mp = S.remap[cur.kind - K_RM0];
            mp = (mp + 14 + dir) % 14;
            S.dirty = true;
        }
        return;
    }
    if (cur.kind == K_RMRESET) {
        if (pressed & B_A) {
            remap_identity();
            S.dirty = true;
            say("Buttons back to normal");
        }
        return;
    }
    if (cur.kind == K_RMOPEN) {
        if (pressed & B_A) {
            S.rm_open = true;
            S.rm_row = 0;
        }
        return;
    }
    if (cur.kind == K_THFILE) {
        if (change) {
            S.thfile += dir;
            if (S.thfile > 9) S.thfile = 1;
            if (S.thfile < 1) S.thfile = 9;
            S.dirty = true;
        }
        return;
    }
    if (cur.kind == K_THEXPORT) {
        if (pressed & B_A) theme_file_export();
        return;
    }
    if (cur.kind == K_THIMPORT) {
        if (pressed & B_A) theme_file_import();
        return;
    }
    if (cur.kind == K_WALL) {
        if (change) {
            S.wall = (S.wall + 10 + dir) % 10;
            S.dirty = true;
        }
        return;
    }
    if (cur.kind == K_WALLDIM) {
        if (change) {
            const int steps[4] = {100, 75, 50, 25};
            int k = 0;
            for (int i = 0; i < 4; i++)
                if (S.walldim == steps[i]) k = i;
            S.walldim = steps[(k + 4 + dir) % 4];
            S.dirty = true;
        }
        return;
    }
    switch (cur.kind) {
    case K_PRESET:
        if (change) {
            int c = S.preset < 0 ? 0 : S.preset;
            apply_preset((c + kPresetCount + dir) % kPresetCount);
        }
        break;
    case K_ELEM:
        if (change) {
            S.elem = (S.elem + 4 + dir) % 4;
            load_edit();
        }
        break;
    case K_WHEEL:
        if (lx != 0 || ly != 0) {
            const float px = std::cos(S.h * 2 * kPi) * S.s + lx * fdt * 1.2f;
            const float py = std::sin(S.h * 2 * kPi) * S.s + ly * fdt * 1.2f;
            const float len = std::sqrt(px * px + py * py);
            if (len > 0.001f) {
                float a = std::atan2(py, px) / (2 * kPi);
                if (a < 0) a += 1.0f;
                S.h = a;
                S.s = len > 1.0f ? 1.0f : len;
                commit_hsv();
            }
        }
        break;
    case K_HUE: {
        const float d = held_delta(pad, lx, rx, fdt);
        if (d != 0) { S.h += d; S.h -= std::floor(S.h); commit_hsv(); }
        break;
    }
    case K_SAT: {
        const float d = held_delta(pad, lx, rx, fdt);
        if (d != 0) { S.s = clamp01(S.s + d); commit_hsv(); }
        break;
    }
    case K_VAL: {
        const float d = held_delta(pad, lx, rx, fdt);
        if (d != 0) { S.v = clamp01(S.v + d); commit_hsv(); }
        break;
    }
    case K_RED:
    case K_GREEN:
    case K_BLUE: {
        const float d = held_delta(pad, lx, rx, fdt);
        if (d != 0) set_channel(cur.kind == K_RED ? 16 : (cur.kind == K_GREEN ? 8 : 0), d);
        break;
    }
    case K_HEX:
        if (pressed & B_LEFT) S.hexpos = (S.hexpos + 5) % 6;
        if (pressed & B_RIGHT) S.hexpos = (S.hexpos + 1) % 6;
        if (pressed & B_A) hex_step(1);
        if (pressed & B_X) hex_step(-1);
        break;
    case K_RAIN:
        if (change) {
            S.rainbow = !S.rainbow;
            if (S.rainbow) {
                float hh, ss, vv;
                ImGui::ColorConvertRGBtoHSV(((S.col[0] >> 16) & 255) / 255.0f, ((S.col[0] >> 8) & 255) / 255.0f,
                                            (S.col[0] & 255) / 255.0f, hh, ss, vv);
                S.rb_h = hh;
                S.rb_s = ss < 0.5f ? 0.5f : ss;
                S.rb_v = vv < 0.7f ? 0.7f : vv;
            }
            S.dirty = true;
        }
        break;
    case K_RSPEED: {
        const float d = held_delta(pad, lx, rx, fdt) * 0.5f;
        if (d != 0) {
            S.rainbow_speed = std::min(0.5f, std::max(0.005f, S.rainbow_speed + d));
            S.dirty = true;
        }
        break;
    }
    case K_RANDOM:
        if (pressed & B_A) random_theme();
        break;
    case K_RESETCOL:
        if (pressed & B_A) {
            S.col[S.elem] = S.oldcol[S.elem];
            load_edit();
            after_edit();
            say("Color restored");
        }
        break;
    case K_SLOT:
        if (change) S.slot = (S.slot + 3 + dir) % 3;
        break;
    case K_SAVESLOT:
        if (pressed & B_A) {
            for (int k = 0; k < 4; k++)
                S.slots[S.slot][k] = S.col[k];
            S.slot_used[S.slot] = true;
            S.dirty = true;
            say("Theme stored in the slot");
        }
        break;
    case K_LOADSLOT:
        if (pressed & B_A) {
            if (!S.slot_used[S.slot]) {
                say("That slot is empty");
            } else {
                for (int k = 0; k < 4; k++)
                    S.col[k] = S.slots[S.slot][k];
                S.preset = -1;
                S.rainbow = false;
                S.dirty = true;
                load_edit();
                rebuild_theme();
                say("Theme loaded from the slot");
            }
        }
        break;
    case K_HOME:
        if (change) { S.home = (S.home + kSiteCount + 1 + dir) % (kSiteCount + 1); S.dirty = true; }
        break;
    case K_SEARCH:
        if (change) { S.search = (S.search + kSearchCount + dir) % kSearchCount; S.dirty = true; }
        break;
    case K_CSPEED:
        if (change) { S.cspeed = (S.cspeed + 9 + dir) % 9; S.dirty = true; }
        break;
    case K_SSPEED:
        if (change) { S.sspeed = (S.sspeed + 9 + dir) % 9; S.dirty = true; }
        break;
    case K_CSIZE:
        if (change) { S.csize = (S.csize + 5 + dir) % 5; S.dirty = true; }
        break;
    case K_CCOLOR:
        if (change) { S.ccol = (S.ccol + 7 + dir) % 7; S.dirty = true; }
        break;
    case K_SINV:
        if (change) { S.sinv = !S.sinv; S.dirty = true; }
        break;
    case K_CSHAPE: if (change) { S.cshape = (S.cshape + 4 + dir) % 4; S.dirty = true; } break;
    case K_CLINE: if (change) { S.cline = (S.cline + 5 + dir) % 5; S.dirty = true; } break;
    case K_COPA: if (change) { S.copa = (S.copa + 5 + dir) % 5; S.dirty = true; } break;
    case K_CSHADOW: if (change) { S.cshadow = !S.cshadow; S.dirty = true; } break;
    case K_CTRAIL: if (change) { S.ctrail = (S.ctrail + 4 + dir) % 4; S.dirty = true; } break;
    case K_CANIM: if (change) { S.canim = !S.canim; S.dirty = true; } break;
    case K_CDEAD: if (change) { S.cdead = (S.cdead + 7 + dir) % 7; S.dirty = true; } break;
    case K_CACCEL: if (change) { S.caccel = (S.caccel + 5 + dir) % 5; S.dirty = true; } break;
    case K_CSMOOTH: if (change) { S.csmooth = (S.csmooth + 5 + dir) % 5; S.dirty = true; } break;
    case K_CLRCACHE: if (pressed & B_A) { g_action = 1; say("Page cache cleared"); } break;
    case K_CLRHIST: if (pressed & B_A) { g_action = 2; say("History cleared"); } break;
    case K_SYSKB: if (change) { S.syskb = S.syskb ? 0 : 1; S.dirty = true; } break;
    case K_CLOCK: if (change) { S.clk = (S.clk + 1) % 3; S.dirty = true; } break;
    case K_TZ: if (change) { S.tz += (change < 0 ? -1 : 1); if (S.tz > 14) S.tz = -12; if (S.tz < -12) S.tz = 14; S.dirty = true; } break;
    case K_UIALPHA: if (change) { S.ualpha += (change < 0 ? 10 : -10); if (S.ualpha < 50) S.ualpha = 100; if (S.ualpha > 100) S.ualpha = 50; S.dirty = true; } break;
    case K_ANIMBG: if (change) { S.animbg = S.animbg ? 0 : 1; S.dirty = true; } break;
    case K_LOADANIM: if (change) { S.lanim = (S.lanim + 1) % 4; S.dirty = true; } break;
    case K_PKB: if (change) { S.pkb = S.pkb ? 0 : 1; S.dirty = true; } break;
    case K_VIB: if (change) { S.vib = (S.vib + 3 + dir) % 3; S.dirty = true; } break;
    case K_HOMETXT:
        if (pressed & B_A) S.req_text = 1;
        break;
    case K_STARTUP:
        if (change) { S.startup = 1 - S.startup; S.dirty = true; }
        break;
    case K_CONFIRM:
        if (change) { S.confirm_exit = !S.confirm_exit; S.dirty = true; }
        break;
    case K_HINTS: if (change) { S.hints = !S.hints; S.dirty = true; } break;
    case K_DIAG: if (change) { S.diag = !S.diag; S.dirty = true; } break;
    case K_HC: if (change) { S.hc = !S.hc; rebuild_theme(); S.dirty = true; } break;
    case K_JSTIME: if (change) { S.jstime = (S.jstime + 5 + dir) % 5; S.dirty = true; } break;
    case K_PICBYTES: if (change) { S.pb = (S.pb + 4 + dir) % 4; S.dirty = true; } break;
    case K_CSSBYTES: if (change) { S.cb = (S.cb + 3 + dir) % 3; S.dirty = true; } break;
    case K_MAXPIC: if (change) { S.mp = (S.mp + 3 + dir) % 3; S.dirty = true; } break;
    case K_VOL: if (change) { S.vol = (S.vol + 11 + dir) % 11; S.dirty = true; } break;
    case K_DLSAVE: if (pressed & B_A) { g_action = 3; say("Saving the page..."); } break;
    case K_UA: if (change) { S.ua = (S.ua + 4 + dir) % 4; S.dirty = true; apply_net(); } break;
    case K_NETTO: if (change) { S.netto = (S.netto + 5 + dir) % 5; S.dirty = true; apply_net(); } break;
    case K_EXPORT: if (pressed & B_A) say(write_report() ? "Saved game:\\diagnostics.txt" : "Could not write the report"); break;
    case K_JS:
        if (change) { S.js = !S.js; S.dirty = true; say("JavaScript setting applies to the next page"); }
        break;
    case K_RESETALL:
        if (pressed & B_A) {
            if (!S.armed) { S.armed = true; say("Press A again to reset everything"); }
            else do_reset_all();
        }
        break;
    case K_OFF:
        if (pressed & B_A) say("Not available yet - see the description below");
        break;
    default:
        break;
    }
}

namespace {

void txt(ImDrawList *dl, float x, float y, ImU32 c, const char *t, float size = 22.0f)
{
    dl->AddText(ImGui::GetFont(), size, ImVec2(x, y), c, t);
}

void draw_wheel(ImDrawList *dl, float cx, float cy, float R)
{
    const int rings = 8, segs = 72;
    for (int k = 0; k < rings; k++) {
        const float r0 = R * k / rings, r1 = R * (k + 1) / rings;
        const float s = (k + 0.5f) / rings;
        for (int i = 0; i < segs; i++) {
            const float a0 = 2 * kPi * i / segs, a1 = 2 * kPi * (i + 1) / segs;
            float r, g, b;
            ImGui::ColorConvertHSVtoRGB((i + 0.5f) / segs, s, S.v, r, g, b);
            const ImU32 col = IM_COL32(int(r * 255), int(g * 255), int(b * 255), 255);
            dl->AddQuadFilled(ImVec2(cx + std::cos(a0) * r0, cy - std::sin(a0) * r0),
                              ImVec2(cx + std::cos(a1) * r0, cy - std::sin(a1) * r0),
                              ImVec2(cx + std::cos(a1) * r1, cy - std::sin(a1) * r1),
                              ImVec2(cx + std::cos(a0) * r1, cy - std::sin(a0) * r1), col);
        }
    }
    const float a = S.h * 2 * kPi;
    const ImVec2 dot(cx + std::cos(a) * S.s * R, cy - std::sin(a) * S.s * R);
    dl->AddCircle(dot, 9, IM_COL32(0, 0, 0, 255), 20, 4.0f);
    dl->AddCircle(dot, 9, IM_COL32(255, 255, 255, 255), 20, 2.0f);
}

void draw_value(ImDrawList *dl, const Item &it, float x0, float x1, float y, bool foc)
{
    const ImU32 tc = foc ? S.theme.accent : S.theme.text;
    char b[96];
    auto bar = [&](float f) {
        f = clamp01(f);
        dl->AddRectFilled(ImVec2(x0, y + 14), ImVec2(x1, y + 22), theme_mix(S.theme.background, S.theme.text, 0.22f), 4);
        dl->AddRectFilled(ImVec2(x0, y + 14), ImVec2(x0 + (x1 - x0) * f, y + 22), S.theme.accent, 4);
        const float hx = x0 + (x1 - x0) * f;
        dl->AddRectFilled(ImVec2(hx - 3, y + 9), ImVec2(hx + 3, y + 27), S.theme.text, 3);
    };
    const uint32_t c = S.col[S.elem];
    if (it.kind >= K_RM0 && it.kind <= K_RM12) {
        const int tv = S.remap[it.kind - K_RM0];
        snprintf(b, sizeof b, "< %s >", (tv >= 0 && tv <= 13) ? kTargetName[tv] : "A");
        txt(dl, x0, y + 7, tc, b, 20);
        return;
    }
    if (it.kind == K_RMRESET) {
        txt(dl, x0, y + 7, tc, "A");
        return;
    }
    if (it.kind == K_RMOPEN) {
        txt(dl, x0, y + 7, tc, "Open", 20);
        return;
    }
    if (it.kind == K_THFILE) {
        snprintf(b, sizeof b, "< theme%d.txt >", S.thfile);
        txt(dl, x0, y + 7, tc, b, 20);
        return;
    }
    if (it.kind == K_THEXPORT || it.kind == K_THIMPORT) {
        txt(dl, x0, y + 7, tc, "A", 20);
        return;
    }
    if (it.kind == K_WALL) {
        if (S.wall <= 0) snprintf(b, sizeof b, "< Off >");
        else snprintf(b, sizeof b, "< wallpaper%d >", S.wall);
        txt(dl, x0, y + 7, tc, b, 20);
        return;
    }
    if (it.kind == K_WALLDIM) {
        snprintf(b, sizeof b, "< %d%% >", S.walldim);
        txt(dl, x0, y + 7, tc, b, 20);
        return;
    }
    switch (it.kind) {
    case K_PRESET:
        snprintf(b, sizeof b, "< %s >", S.preset >= 0 ? kPresets[S.preset].name : "Custom");
        txt(dl, x0, y + 7, tc, b, 20);
        break;
    case K_ELEM:
        snprintf(b, sizeof b, "< %s >", kElemNames[S.elem]);
        txt(dl, x0, y + 7, tc, b);
        break;
    case K_WHEEL: txt(dl, x0, y + 9, tc, "left stick", 19); break;
    case K_HUE: bar(S.h); break;
    case K_SAT: bar(S.s); break;
    case K_VAL: bar(S.v); break;
    case K_RED: bar(((c >> 16) & 255) / 255.0f); break;
    case K_GREEN: bar(((c >> 8) & 255) / 255.0f); break;
    case K_BLUE: bar((c & 255) / 255.0f); break;
    case K_HEX:
        txt(dl, x0, y + 7, S.theme.text, "#");
        for (int i = 0; i < 6; i++) {
            char d[2] = {"0123456789ABCDEF"[(c >> ((5 - i) * 4)) & 15], 0};
            if (foc && i == S.hexpos)
                dl->AddRectFilled(ImVec2(x0 + 16 + i * 17, y + 4), ImVec2(x0 + 31 + i * 17, y + 32), S.theme.accent, 3);
            txt(dl, x0 + 18 + i * 17, y + 7, (foc && i == S.hexpos) ? on_col(S.col[0]) : S.theme.text, d);
        }
        break;
    case K_RAIN: txt(dl, x0, y + 7, tc, S.rainbow ? "ON" : "OFF"); break;
    case K_RSPEED: bar((S.rainbow_speed - 0.005f) / 0.495f); break;
    case K_SLOT:
        snprintf(b, sizeof b, "< %d >  %s", S.slot + 1, S.slot_used[S.slot] ? "used" : "empty");
        txt(dl, x0, y + 7, tc, b);
        break;
    case K_SAVESLOT:
    case K_LOADSLOT:
    case K_RANDOM:
    case K_RESETCOL: txt(dl, x0, y + 7, tc, "A", 22); break;
    case K_HOME:
        snprintf(b, sizeof b, "< %s >", S.home >= kSiteCount ? "Custom" : kSites[S.home].name);
        txt(dl, x0, y + 7, tc, b);
        break;
    case K_SEARCH:
        snprintf(b, sizeof b, "< %s >", kSites[S.search].name);
        txt(dl, x0, y + 7, tc, b);
        break;
    case K_RESETALL: txt(dl, x0, y + 7, S.armed ? IM_COL32(255, 90, 80, 255) : tc, S.armed ? "Sure? A" : "A"); break;
    case K_CSPEED: bar(S.cspeed / 8.0f); break;
    case K_SSPEED: bar(S.sspeed / 8.0f); break;
    case K_SINV: txt(dl, x0, y + 7, tc, S.sinv ? "ON" : "OFF"); break;
    case K_JS: txt(dl, x0, y + 7, tc, S.js ? "ON" : "OFF"); break;
    case K_UA: snprintf(b, sizeof b, "< %s >", kUaName[S.ua]); txt(dl, x0, y + 9, tc, b, 17); break;
    case K_NETTO: snprintf(b, sizeof b, "< %d s >", kNetSecs[S.netto]); txt(dl, x0, y + 7, tc, b); break;
    case K_EXPORT: txt(dl, x0, y + 7, tc, "A"); break;
    case K_DLSAVE: txt(dl, x0, y + 7, tc, "A"); break;
    case K_VOL:
        bar(S.vol / 10.0f);
        break;
    case K_PICBYTES: { static const char *n[4] = {"< 800 KB >", "< 1600 KB >", "< 3200 KB >", "< 6400 KB >"}; txt(dl, x0, y + 7, tc, n[S.pb]); break; }
    case K_CSSBYTES: { static const char *n[3] = {"< 400 KB >", "< 800 KB >", "< 1600 KB >"}; txt(dl, x0, y + 7, tc, n[S.cb]); break; }
    case K_MAXPIC: { static const char *n[3] = {"< 256 px >", "< 512 px >", "< 1024 px >"}; txt(dl, x0, y + 7, tc, n[S.mp]); break; }
    case K_HINTS: txt(dl, x0, y + 7, tc, S.hints ? "ON" : "OFF"); break;
    case K_DIAG: txt(dl, x0, y + 7, tc, S.diag ? "ON" : "OFF"); break;
    case K_HC: txt(dl, x0, y + 7, tc, S.hc ? "ON" : "OFF"); break;
    case K_JSTIME: {
        static const char *nm[5] = {"< Original >", "< 5 s >", "< 10 s >", "< 20 s >", "< 40 s >"};
        txt(dl, x0, y + 7, tc, nm[S.jstime]);
        break;
    }
    case K_HOMETXT:
        dl->PushClipRect(ImVec2(x0, y), ImVec2(x1, y + 38), true);
        txt(dl, x0, y + 9, tc, S.homecustom[0] ? S.homecustom : "(empty)  A: type", 18);
        dl->PopClipRect();
        break;
    case K_STARTUP: txt(dl, x0, y + 7, tc, S.startup == 0 ? "< Homepage >" : "< Last page >"); break;
    case K_CONFIRM: txt(dl, x0, y + 7, tc, S.confirm_exit ? "ON" : "OFF"); break;
    case K_SYSKB: txt(dl, x0, y + 7, tc, S.syskb ? "< System >" : "< On-screen >"); break;
    case K_CLOCK: txt(dl, x0, y + 7, tc, S.clk == 0 ? "< Off >" : (S.clk == 1 ? "< 24-hour >" : "< 12-hour >")); break;
    case K_TZ: { static char tzb[32]; snprintf(tzb, sizeof tzb, "< UTC%+d >", S.tz); txt(dl, x0, y + 7, tc, tzb); break; }
    case K_UIALPHA: { static char ub[24]; snprintf(ub, sizeof ub, "< %d%% >", S.ualpha); txt(dl, x0, y + 7, tc, ub); break; }
    case K_ANIMBG: txt(dl, x0, y + 7, tc, S.animbg ? "ON" : "OFF"); break;
    case K_LOADANIM: { static const char *const ln[4] = {"< Bar >", "< Dots >", "< Spinner >", "< Pulse >"}; txt(dl, x0, y + 7, tc, ln[S.lanim & 3]); break; }
    case K_PKB: txt(dl, x0, y + 7, tc, S.pkb ? "ON" : "OFF"); break;
    case K_VIB: txt(dl, x0, y + 7, tc, S.vib == 0 ? "< Off >" : (S.vib == 1 ? "< Light >" : "< Strong >")); break;
    case K_CSHAPE: snprintf(b, sizeof b, "< %s >", kShapeName[S.cshape]); txt(dl, x0, y + 7, tc, b); break;
    case K_CLINE: snprintf(b, sizeof b, "< %s >", kLineName[S.cline]); txt(dl, x0, y + 7, tc, b); break;
    case K_COPA: snprintf(b, sizeof b, "< %s >", kOpaName[S.copa]); txt(dl, x0, y + 7, tc, b); break;
    case K_CSHADOW: txt(dl, x0, y + 7, tc, S.cshadow ? "ON" : "OFF"); break;
    case K_CTRAIL: snprintf(b, sizeof b, "< %s >", kTrailName[S.ctrail]); txt(dl, x0, y + 7, tc, b); break;
    case K_CANIM: txt(dl, x0, y + 7, tc, S.canim ? "ON" : "OFF"); break;
    case K_CDEAD: snprintf(b, sizeof b, "< %s >", kDeadName[S.cdead]); txt(dl, x0, y + 7, tc, b); break;
    case K_CACCEL: snprintf(b, sizeof b, "< %s >", kAccelName[S.caccel]); txt(dl, x0, y + 7, tc, b); break;
    case K_CSMOOTH: snprintf(b, sizeof b, "< %s >", kSmoothName[S.csmooth]); txt(dl, x0, y + 7, tc, b); break;
    case K_CLRCACHE:
    case K_CLRHIST: txt(dl, x0, y + 7, tc, "A"); break;
    case K_CSIZE:
        snprintf(b, sizeof b, "< %s >", kSizeName[S.csize]);
        txt(dl, x0, y + 7, tc, b);
        break;
    case K_CCOLOR:
        if (S.ccol)
            dl->AddRectFilled(ImVec2(x0, y + 8), ImVec2(x0 + 22, y + 30), rgb(kCurCols[S.ccol]), 4);
        snprintf(b, sizeof b, "< %s >", kCurColName[S.ccol]);
        txt(dl, x0 + 30, y + 7, tc, b);
        break;
    default: break;
    }
}

void draw_quick(ImDrawList *dl, float w, float)
{
    const float x0 = w - 480, y0 = 90, x1 = w - 70, y1 = y0 + 300;
    dl->AddRectFilled(ImVec2(x0 + 5, y0 + 6), ImVec2(x1 + 5, y1 + 6), IM_COL32(0, 0, 0, 120), 14);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), S.theme.background, 14);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), S.theme.accent, 14);
    dl->AddRect(ImVec2(x0 + 1, y0 + 1), ImVec2(x1 - 1, y1 - 1), S.theme.accent, 14);
    txt(dl, x0 + 22, y0 + 14, S.theme.accent, "Quick settings", 26);
    char line[96], line2[96];
    snprintf(line, sizeof line, "Theme: < %s >", S.preset >= 0 ? kPresets[S.preset].name : "Custom");
    snprintf(line2, sizeof line2, "Search: < %s >", kSites[S.search].name);
    const char *rows[3] = {line, line2, "Open full settings..."};
    for (int i = 0; i < 3; i++) {
        const float y = y0 + 70 + i * 60;
        if (i == S.qrow)
            dl->AddRectFilled(ImVec2(x0 + 14, y - 8), ImVec2(x1 - 14, y + 38), S.theme.accent, 10);
        txt(dl, x0 + 30, y, i == S.qrow ? on_col(S.col[0]) : S.theme.text, rows[i], 22);
    }
    txt(dl, x0 + 22, y1 - 36, theme_mix(S.theme.background, S.theme.text, 0.6f), "D-pad Move/Change   A Select   B Close", 17);
}

} // namespace

static void draw_confirm(ImDrawList *dl, float w, float h)
{
    const float x0 = w * 0.5f - 250, y0 = h * 0.5f - 90, x1 = w * 0.5f + 250, y1 = h * 0.5f + 90;
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), IM_COL32(0, 0, 0, 150));
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), S.theme.background, 14);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), S.theme.accent, 14.0f, 0, 3.0f);
    txt(dl, x0 + 30, y0 + 24, S.theme.text, "Close the browser?", 28);
    txt(dl, x0 + 30, y0 + 80, S.theme.text, "A  Yes, close it", 22);
    txt(dl, x0 + 30, y0 + 114, S.theme.text, "B  No, stay", 22);
}

namespace {
void theme_file_export()
{
    char path[200];
    snprintf(path, sizeof path, "\\Device\\Mass0\\360Browse\\themes\\theme%d.txt", S.thfile);
    FILE *f = fopen(path, "w");
    if (!f) {
        say("Could not write the file. Does the themes folder exist?");
        return;
    }
    fprintf(f, "# Xbox browser theme\n");
    fprintf(f, "accent=%06X\nbackground=%06X\ntoolbar=%06X\ntext=%06X\n", S.col[0] & 0xFFFFFFu, S.col[1] & 0xFFFFFFu,
            S.col[2] & 0xFFFFFFu, S.col[3] & 0xFFFFFFu);
    fclose(f);
    char msg[96];
    snprintf(msg, sizeof msg, "Theme saved to themes\\theme%d.txt", S.thfile);
    say(msg);
}
void theme_file_import()
{
    char path[200];
    snprintf(path, sizeof path, "\\Device\\Mass0\\360Browse\\themes\\theme%d.txt", S.thfile);
    FILE *f = fopen(path, "r");
    if (!f) {
        char msg[96];
        snprintf(msg, sizeof msg, "Could not find themes\\theme%d.txt", S.thfile);
        say(msg);
        return;
    }
    unsigned v[4] = {0, 0, 0, 0};
    int found = 0;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        unsigned x = 0;
        if (sscanf(line, "accent=%x", &x) == 1) { v[0] = x; found |= 1; }
        else if (sscanf(line, "background=%x", &x) == 1) { v[1] = x; found |= 2; }
        else if (sscanf(line, "toolbar=%x", &x) == 1) { v[2] = x; found |= 4; }
        else if (sscanf(line, "text=%x", &x) == 1) { v[3] = x; found |= 8; }
    }
    fclose(f);
    if (found != 15) {
        say("That theme file is missing a color");
        return;
    }
    for (int k = 0; k < 4; k++)
        S.col[k] = v[k] & 0xFFFFFFu;
    S.rainbow = false;
    rebuild_theme();
    load_edit();
    S.dirty = true;
    say("Theme imported");
}
void draw_remap(ImDrawList *dl, float w, float h)
{
    const float x0 = 64, y0 = 36, x1 = w - 64, y1 = h - 36;
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), theme_current().toolbar, 14.0f);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), theme_current().accent, 14.0f, 0, 3.0f);
    txt(dl, x0 + 28, y0 + 14, theme_current().accent, "Remap buttons", 30);
    txt(dl, x0 + 28, y0 + 54, theme_mix(theme_current().toolbar, theme_current().text, 0.7f),
        "Pick what the browser does when you press each button. Back always quits.", 18);
    for (int i = 0; i < 13; i++) {
        const float y = y0 + 90 + static_cast<float>(i) * 37.0f;
        const bool sel = i == S.rm_row;
        if (sel)
            dl->AddRectFilled(ImVec2(x0 + 20, y), ImVec2(x1 - 20, y + 33), theme_mix(theme_current().toolbar, theme_current().accent, 0.45f), 8.0f);
        const bool changed = S.remap[i] != i;
        char b[96];
        snprintf(b, sizeof b, "%s", kTargetName[i]);
        txt(dl, x0 + 40, y + 5, theme_current().text, b, 22);
        txt(dl, x0 + 330, y + 5, theme_mix(theme_current().toolbar, theme_current().text, 0.6f), "acts as", 20);
        const int tv = S.remap[i];
        snprintf(b, sizeof b, "< %s >%s", (tv >= 0 && tv <= 13) ? kTargetName[tv] : "A", changed ? "  (changed)" : "");
        txt(dl, x0 + 450, y + 5, changed ? theme_current().accent : theme_current().text, b, 22);
    }
    txt(dl, x0 + 28, y1 - 34, theme_mix(theme_current().toolbar, theme_current().text, 0.6f),
        "Up/Down choose    Left/Right/A change    X reset all    B back    LB+RB+Start anywhere = reset", 18);
}
} // namespace

void settings_draw(ImDrawList *dl, float w, float h, double)
{
    if (S.rm_open && S.open) {
        draw_remap(dl, w, h);
        return;
    }
    if (S.confirm) {
        draw_confirm(dl, w, h);
        return;
    }
    if (!S.open) {
        if (S.quick)
            draw_quick(dl, w, h);
        return;
    }
    const float px0 = 64, py0 = 36, px1 = w - 64, py1 = h - 36;
    const ImU32 dim = theme_mix(S.theme.background, S.theme.text, 0.5f);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), IM_COL32(0, 0, 0, 170));
    dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px1, py1), S.theme.background, 14);
    dl->AddRect(ImVec2(px0, py0), ImVec2(px1, py1), S.theme.accent, 14);
    dl->AddRect(ImVec2(px0 + 1, py0 + 1), ImVec2(px1 - 1, py1 - 1), S.theme.accent, 14);
    dl->AddRectFilled(ImVec2(px0 + 2, py0 + 2), ImVec2(px1 - 2, py0 + 52), S.theme.toolbar, 12);
    char head[96];
    snprintf(head, sizeof head, "Settings  -  %s", kCatNames[S.cat]);
    txt(dl, px0 + 22, py0 + 11, S.theme.text, head, 26);
    if (S.dirty)
        txt(dl, px1 - 230, py0 + 15, S.theme.accent, "* Unsaved changes", 20);
    if (S.msg_t > 0)
        txt(dl, px0 + 430, py0 + 15, S.theme.accent, S.msg, 20);

    for (int i = 0; i < 11; i++) {
        const float y = py0 + 66 + i * 42;
        const bool sel = i == S.cat;
        if (sel)
            dl->AddRectFilled(ImVec2(px0 + 12, y - 4), ImVec2(px0 + 236, y + 34), S.theme.accent, 8);
        txt(dl, px0 + 26, y + 2, sel ? on_col(S.col[0]) : S.theme.text, kCatNames[i], 21);
    }
    dl->AddRectFilled(ImVec2(px0 + 246, py0 + 62), ImVec2(px0 + 248, py1 - 14), dim);

    const bool cat0 = S.cat == 0;
    const float lx0 = px0 + 260.0f;
    const float lx1 = cat0 ? px1 - 390.0f : px1 - 24.0f;
    const float ry0 = py0 + 66.0f;
    for (int n = 0; n < kVis; n++) {
        const int idx = S.first + n;
        if (idx >= S.nrows)
            break;
        const Item &it = kItems[g_rows[idx]];
        const float y = ry0 + n * kRowH;
        const bool foc = idx == S.row;
        if (foc) {
            dl->AddRectFilled(ImVec2(lx0, y), ImVec2(lx1, y + kRowH - 4), theme_mix(S.theme.background, S.theme.text, 0.14f), 8);
            dl->AddRectFilled(ImVec2(lx0, y), ImVec2(lx0 + 5, y + kRowH - 4), S.theme.accent, 3);
        }
        const bool wide = it.kind == K_INFO;
        const float lab_r = wide ? lx1 - 10 : (it.kind == K_OFF ? lx1 - 130 : lx1 - 262);
        dl->PushClipRect(ImVec2(lx0, y), ImVec2(lab_r, y + kRowH), true);
        txt(dl, lx0 + 16, y + 7, it.kind == K_OFF ? dim : S.theme.text, it.label, wide ? 19.0f : 22.0f);
        dl->PopClipRect();
        if (it.kind == K_OFF)
            txt(dl, lx1 - 122, y + 10, dim, "unavailable", 17);
        else if (!wide)
            draw_value(dl, it, lx1 - 250, lx1 - 14, y, foc);
    }
    if (S.nrows > kVis) {
        char pg[32];
        snprintf(pg, sizeof pg, "%d / %d", S.row + 1, S.nrows);
        txt(dl, lx1 - 80, ry0 + kVis * kRowH + 2, dim, pg, 16);
    }

    const Item &cur = kItems[g_rows[S.row]];
    char hb[420];
    if (cur.kind == K_OFF)
        snprintf(hb, sizeof hb, "Unavailable: %s", cur.help ? cur.help : kCatWhy[S.cat]);
    else
        snprintf(hb, sizeof hb, "%s", cur.help ? cur.help : "");
    dl->AddRectFilled(ImVec2(lx0, py1 - 108), ImVec2(lx1, py1 - 106), dim);
    dl->AddText(ImGui::GetFont(), 17.0f, ImVec2(lx0 + 6, py1 - 100), S.theme.text, hb, nullptr, (lx1 - lx0) - 12);
    txt(dl, lx0 + 6, py1 - 28, dim, "A Select   B Save+close   X Cancel   LB/RB Category   D-pad Move/Change", 16);

    if (cat0) { // color wheel, swatches and a live preview
        const float cx = px1 - 200, cy = py0 + 190;
        draw_wheel(dl, cx, cy, 120);
        if (kItems[g_rows[S.row]].kind == K_WHEEL)
            dl->AddCircle(ImVec2(cx, cy), 125, S.theme.accent, 64, 3);
        const uint32_t c = S.col[S.elem];
        dl->AddRectFilled(ImVec2(cx - 175, py0 + 330), ImVec2(cx - 95, py0 + 362), rgb(S.oldcol[S.elem]), 4);
        dl->AddRectFilled(ImVec2(cx - 90, py0 + 330), ImVec2(cx - 10, py0 + 362), rgb(c), 4);
        txt(dl, cx - 175, py0 + 364, dim, "previous", 14);
        txt(dl, cx - 90, py0 + 364, dim, "current", 14);
        char info[96];
        snprintf(info, sizeof info, "%s  #%06X", kElemNames[S.elem], c);
        txt(dl, cx, py0 + 326, S.theme.text, info, 18);
        snprintf(info, sizeof info, "RGB %u,%u,%u  HSV %.0f,%.0f,%.0f", (c >> 16) & 255, (c >> 8) & 255, c & 255,
                 S.h * 360, S.s * 100, S.v * 100);
        txt(dl, cx, py0 + 348, S.theme.text, info, 15);

        const float rx0 = px1 - 370, ry = py0 + 396;
        dl->AddRectFilled(ImVec2(rx0, ry), ImVec2(rx0 + 340, ry + 120), S.theme.background, 8);
        dl->AddRect(ImVec2(rx0, ry), ImVec2(rx0 + 340, ry + 120), dim, 8);
        dl->AddRectFilled(ImVec2(rx0 + 1, ry + 1), ImVec2(rx0 + 339, ry + 34), S.theme.toolbar, 8);
        dl->AddRectFilled(ImVec2(rx0 + 8, ry + 8), ImVec2(rx0 + 28, ry + 26), S.theme.accent, 4);
        dl->AddRectFilled(ImVec2(rx0 + 36, ry + 8), ImVec2(rx0 + 56, ry + 26), S.theme.accent, 4);
        dl->AddRectFilled(ImVec2(rx0 + 66, ry + 8), ImVec2(rx0 + 330, ry + 26), S.theme.background, 6);
        txt(dl, rx0 + 74, ry + 8, S.theme.text, "example.com", 16);
        txt(dl, rx0 + 12, ry + 48, S.theme.text, "Page text sample", 18);
        dl->AddRectFilled(ImVec2(rx0 + 12, ry + 78), ImVec2(rx0 + 120, ry + 106), S.theme.accent, 8);
        txt(dl, rx0 + 24, ry + 82, on_col(S.col[0]), "Button", 18);
    }
}

ImU32 theme_mix(ImU32 a, ImU32 b, float t)
{
    auto ch = [&](int shift) -> ImU32 {
        const int x = static_cast<int>((a >> shift) & 255u);
        const int y = static_cast<int>((b >> shift) & 255u);
        return static_cast<ImU32>(x + (y - x) * t + 0.5f);
    };
    return (ch(IM_COL32_R_SHIFT) << IM_COL32_R_SHIFT) | (ch(IM_COL32_G_SHIFT) << IM_COL32_G_SHIFT) |
           (ch(IM_COL32_B_SHIFT) << IM_COL32_B_SHIFT) | (255u << IM_COL32_A_SHIFT);
}
