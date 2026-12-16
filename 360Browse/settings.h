#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include "imgui.h"

struct Theme {
    ImU32 accent, background, toolbar, text;
};
struct PadState {
    uint32_t buttons = 0;
    float lx = 0, ly = 0, rx = 0, ry = 0; // -1..1, up is positive
};

bool settings_open(); // true for the full menu and for the quick panel
void settings_toggle();
void settings_quick_toggle();
void settings_load();
void settings_update(const PadState &pad, double dt);
void settings_draw(ImDrawList *dl, float w, float h, double now);
const Theme &theme_current();

float settings_cursor_speed();
float settings_scroll_speed(); // negative when inverted
float settings_cursor_scale();
ImU32 settings_cursor_color(bool pointer);
ImU32 settings_cursor_edge(bool pointer);
bool settings_js_enabled();
int settings_volume_percent();
std::string settings_save_download(const std::string &name, const std::string &data); // path, or ""
size_t settings_picture_bytes();
size_t settings_css_bytes();
int settings_max_picture();
bool settings_show_hints();
bool settings_diag();
std::string settings_home_text();     // custom homepage text, "" unless Homepage is Custom
int settings_take_text_request();     // 1 = the custom homepage text wants the keyboard
std::string settings_get_text(int which);
void settings_set_text(int which, const std::string &t);
void settings_suspend_for_text();     // hide the menu while the keyboard is up
void settings_resume();
int settings_startup_mode();          // 0 homepage, 1 last page
void settings_note_url(const std::string &url);
std::string settings_last_url();
bool settings_request_exit();         // true = quit now, false = a confirm box was opened
bool settings_wants_quit();
int settings_vibration(); // 0 off, 1 light, 2 strong
bool settings_physical_keyboard();
int settings_clock_mode(); // 0 off, 1 24-hour, 2 12-hour
int settings_tz_hours();
int settings_panel_opacity(); // 50..100 percent
bool settings_anim_bg();
int settings_load_anim(); // 0 bar, 1 dots, 2 spinner, 3 pulse
uint32_t settings_remap_buttons(uint32_t raw); // what the browser should see
int settings_wallpaper(); // 0 none, 1..9
int settings_wall_dim(); // 25..100 percent
bool settings_system_keyboard();
float settings_stick(float v, int axis); // dead zone, acceleration, smoothing
int settings_take_action(); // 1 clear page cache, 2 clear history
void settings_note_click(float x, float y);
void settings_draw_cursor(ImDrawList *dl, float x, float y, bool pointer);
std::string settings_home_url();      // where Home and Start go
std::string settings_search_prefix(); // put the encoded search words after this

// A color between a and b: t = 0 gives a, t = 1 gives b.
ImU32 theme_mix(ImU32 a, ImU32 b, float t);
