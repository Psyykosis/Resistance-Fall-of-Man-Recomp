/* Resistance: Fall of Man PC port -- in-game menu (v214).
 *
 * F1 (or Back + Start on a controller) opens a cross-shaped menu in the style
 * of the PS3's home menu: categories along a row, their settings in a column,
 * over the game's own XMB background (PS3_GAME/PIC1.PNG from the player's own
 * game files -- nothing from Sony is shipped). Opening it fades it in, pauses
 * the game (its clock stops, as in the game's own pause: g_rfom_time_freeze =
 * 2, the hook at the top of func_001EA9E8), mutes the audio and takes the
 * keyboard, mouse and controller away from the game until it closes.
 *
 * Drawn with Dear ImGui (MIT, project/third_party/imgui) into the swap chain
 * right before Present (g_rsx_overlay_fn in rsx_d3d12_backend.c). Only the
 * draw lists are used -- the look is all custom. Icons are simple shapes drawn
 * here; text uses Windows' Segoe UI.
 *
 * Settings change live and are saved the way the launcher saves them
 * (settings.ini + settings.bat, controls.txt for the mouse), so the launcher
 * and the next start agree with what was picked here.
 *
 * Keys: Left/Right (A/D) category, Up/Down (W/S) item, Enter/Space choose,
 * Esc/Backspace back, F1 close. Mouse: hover + click, right click = back.
 * Controller: d-pad / left stick, A choose, B back, Back + Start close.
 * RFOM_OVERLAY=0 disables it. */
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wincodec.h>
#include <xinput.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <ctime>
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_impl_dx12.h"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

extern "C" {
void* rsx_d3d12_device(void);
void* rsx_d3d12_queue(void);
void* rsx_d3d12_hwnd(void);
extern void (*g_rsx_overlay_fn)(void* cmdlist, D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned w, unsigned h);
extern volatile int g_pad_kbm_block, g_pad_block_all, g_kbm_capture, g_rfom_time_freeze, g_audio_handoff_mute;
extern volatile int g_rsx_hud_off, g_rfom_zoom_mode_live;
extern volatile long g_kbm_wheel;
extern volatile int g_kbm_reload_req;
extern volatile int g_rfom_fov_live, g_rfom_zoomfov_live, g_rfom_aim_live;
double kbm_get_sens(void);
int kbm_get_invert(void);
void kbm_set_live(double sens, int invert);
void rfom_set_fps(int m);
void rsx_set_sharpen(float v);
void rsx_set_filter_point(int on);
void rsx_display_set(int borderless);
void rsx_window_size_set(int w, int h);
void rsx_set_fsr(int on);
void rfom_restart(void);
extern volatile int g_rfom_restarting;
extern volatile float g_audio_vol_master, g_audio_vol_menu, g_audio_vol_game;
extern volatile int g_audio_bg_mute;
extern volatile int g_rsx_vsync_live;
extern volatile long g_ml_mode;
extern volatile unsigned long long g_pad_inj_until, g_rfom_play_ms;
extern volatile unsigned int g_pad_inj_btn, g_pad_inj_sticks;
unsigned long long ps3_ms_now(void);
}

namespace {

/* ---------------------------------------------------------------- settings */
struct Choice { std::string label; std::string value; };
enum Kind { K_CHOICE, K_ACTION, K_INFO, K_SOON, K_BIND, K_HEADER, K_SLIDER };
struct Item {
    std::string label, help;
    Kind kind;
    std::vector<Choice> choices;
    int sel;
    void (*apply)(int idx, const std::string& v);
    int act = -1;   /* K_BIND: index into g_acts */
    bool restart = false;   /* K_CHOICE: takes effect the next time the game starts */
    int start_sel = -1;     /* the value the game started with (restart items) */
    /* K_SLIDER */
    float fv = 0, fmin = 0, fmax = 1, fstep = 1; const char* ffmt = "%.0f";
    void (*fapply)(float v, bool save) = nullptr;
};
struct Category { std::string name; int icon; std::vector<Item> items; int cur; };

std::vector<Category> g_cats;
bool g_quit_armed = false;

/* replace the first line starting with prefix (case-insensitive), or append */
void file_set_line(const char* path, const char* prefix, const std::string& line, bool append_if_missing)
{
    FILE* f = fopen(path, "rb");
    if (!f && !append_if_missing) return;
    std::vector<std::string> L; bool found = false;
    if (f) {
        char buf[1024];
        while (fgets(buf, sizeof buf, f)) {
            std::string s(buf);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            if (!found && _strnicmp(s.c_str(), prefix, strlen(prefix)) == 0) { s = line; found = true; }
            L.push_back(s);
        }
        fclose(f);
    }
    if (!found) { if (!append_if_missing) return; L.push_back(line); }
    std::string tmp = std::string(path) + ".tmp";
    FILE* o = fopen(tmp.c_str(), "wb");
    if (!o) return;
    const bool crlf = strstr(path, ".bat") != nullptr || strstr(path, ".txt") != nullptr;
    for (auto& s : L) fprintf(o, "%s%s", s.c_str(), crlf ? "\r\n" : "\n");
    fclose(o);
    MoveFileExA(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING);
}
void save_setting(const char* ini_key, const char* env, const std::string& v)
{
    file_set_line("settings.ini", (std::string(ini_key) + "=").c_str(), std::string(ini_key) + "=" + v, true);
    file_set_line("settings.bat", (std::string("set \"") + env + "=").c_str(), std::string("set \"") + env + "=" + v + "\"", false);
    SetEnvironmentVariableA(env, v.c_str());   /* v222: the next program (front end -> level) starts with it too */
}

void ap_fov(int, const std::string& v) { g_rfom_fov_live = atoi(v.c_str()); save_setting("fov", "RFOM_FOV", v); }
void ap_zoomfov(int, const std::string& v) { g_rfom_zoomfov_live = v == "scaled" ? 1 : 0; save_setting("zoomfov", "RFOM_ZOOM_FOV", v); }
void ap_hud(int i, const std::string&) { g_rsx_hud_off = i == 1; }
void ap_zoom(int, const std::string& v) { g_rfom_zoom_mode_live = v == "hold" ? 1 : 0; save_setting("zoom", "RFOM_ZOOM_MODE", v); }
void ap_aim(int, const std::string& v) { g_rfom_aim_live = v == "on" ? 1 : v == "off" ? 0 : -1; save_setting("aimassist", "RFOM_AIM_ASSIST", v); }
void ap_sens(int, const std::string& v)
{
    kbm_set_live(atof(v.c_str()), kbm_get_invert());
    char b[64]; snprintf(b, sizeof b, "mouse_sensitivity = %.2f", atof(v.c_str()));
    file_set_line("controls.txt", "mouse_sensitivity", b, false);
}
void ap_invert(int i, const std::string&)
{
    kbm_set_live(kbm_get_sens(), i);
    file_set_line("controls.txt", "mouse_invert_y", i ? "mouse_invert_y = 1" : "mouse_invert_y = 0", false);
}

std::string ini_get(const char* key, const char* def)
{
    FILE* f = fopen("settings.ini", "rb"); if (!f) return def;
    char buf[256]; std::string r = def; const size_t kl = strlen(key);
    while (fgets(buf, sizeof buf, f)) {
        if (_strnicmp(buf, key, kl) == 0 && buf[kl] == '=') { r = buf + kl + 1; while (!r.empty() && (r.back() == '\n' || r.back() == '\r' || r.back() == ' ')) r.pop_back(); break; }
    }
    fclose(f); return r;
}
void ap_restart(const char* ini, const char* env, const std::string& v) { save_setting(ini, env, v); }
void ap_display(int, const std::string& v) { rsx_display_set(v == "borderless"); save_setting("display", "RSX_DISPLAY", v); }
void ap_window(int, const std::string& v)
{
    int w = 0, h = 0; if (sscanf(v.c_str(), "%dx%d", &w, &h) == 2) rsx_window_size_set(w, h);
    save_setting("window", "RSX_WINDOW", v);
}
void ap_res(int, const std::string& v) { ap_restart("res", "RSX_RES_SCALE", v); }
void ap_fsr(int, const std::string& v) { rsx_set_fsr(v == "1"); save_setting("fsr", "RSX_FSR", v); }
void ap_aniso(int, const std::string& v) { ap_restart("aniso", "RSX_ANISO", v); }
void ap_filter(int, const std::string& v) { rsx_set_filter_point(v == "point"); save_setting("filter", "RSX_FILTER", v); }
void ap_fps(int, const std::string& v) { rfom_set_fps(atoi(v.c_str())); save_setting("fps", "CHILD_RFOM_FPS", v); }
void ap_vsync(int, const std::string& v) { g_rsx_vsync_live = atoi(v.c_str()); save_setting("vsync", "RSX_VSYNC", v); }
void ap_sharpen(int, const std::string& v) { rsx_set_sharpen((float)atof(v.c_str())); save_setting("sharpen", "RSX_SHARPEN", v); }
void ap_mlook(int i, const std::string&) { g_ml_mode = i == 0 ? 1 : 0; file_set_line("controls.txt", "mouse_look", i == 0 ? "mouse_look = direct" : "mouse_look = stick", false); }
void sl_fov(float v, bool save) { g_rfom_fov_live = (int)lroundf(v); if (save) { char b[16]; snprintf(b, sizeof b, "%d", (int)lroundf(v)); save_setting("fov", "RFOM_FOV", b); } }
void sl_sens(float v, bool save)
{
    kbm_set_live(v, kbm_get_invert());
    if (save) { char b[64]; snprintf(b, sizeof b, "mouse_sensitivity = %.2f", v); file_set_line("controls.txt", "mouse_sensitivity", b, false); }
}

std::string env_or(const char* e, const char* def) { const char* v = getenv(e); return v && *v ? v : def; }
/* v222: audio */
static void sl_vol(volatile float* g, const char* ini, const char* env, float v, bool save)
{
    *g = v / 100.0f;
    if (save) { char b[16]; snprintf(b, sizeof b, "%d", (int)lroundf(v)); save_setting(ini, env, b); }
}
void sl_vol_master(float v, bool save) { sl_vol(&g_audio_vol_master, "volmaster", "RFOM_VOL_MASTER", v, save); }
void sl_vol_menu(float v, bool save)   { sl_vol(&g_audio_vol_menu, "volmenu", "RFOM_VOL_MENU", v, save); }
void sl_vol_game(float v, bool save)   { sl_vol(&g_audio_vol_game, "volgame", "RFOM_VOL_GAME", v, save); }
void ap_bgmute(int, const std::string& v) { g_audio_bg_mute = atoi(v.c_str()); save_setting("bgmute", "RFOM_BG_MUTE", v); }
static float vol_now(volatile float g, const char* ini, const char* env)
{
    if (g >= 0.0f) return roundf(g * 100.0f);
    return (float)atoi(ini_get(ini, env_or(env, "100").c_str()).c_str());
}

int find_choice(const std::vector<Choice>& c, const std::string& v, int def)
{
    for (size_t i = 0; i < c.size(); i++) if (c[i].value == v) return (int)i;
    return def;
}

enum { IC_SKULL, IC_DISPLAY, IC_GRAPHICS, IC_PAD, IC_CAMERA, IC_GEAR, IC_AUDIO };

/* ---------------------------------------------------------------- key bindings
 * The same list and file as the launcher's Controls page (controls.txt,
 * "KEY = ACTION" lines, up to 3 keys per action). Rebinding here rewrites only
 * the binding lines and asks cellPad to re-read the file. */
struct Act { const char* name; const char* pad; const char* help; bool hidden; };
const Act g_acts[] = {
    { "Move forward", "LS_UP", "", false }, { "Move back", "LS_DOWN", "", false },
    { "Move left", "LS_LEFT", "", false }, { "Move right", "LS_RIGHT", "", false },
    { "Jump", "CROSS", "Also confirms in menus.", false }, { "Crouch", "L2", "", false },
    { "Fire", "R1", "", false }, { "Alternate fire", "L1", "Each weapon's secondary mode.", false },
    { "Zoom / aim", "R3", "Hold or toggle: see Zoom above.", false }, { "Reload", "SQUARE", "", false },
    { "Melee", "TRIANGLE", "", false }, { "Weapon wheel", "R2", "Tap: last weapon. Hold: the wheel.", false },
    { "Throw grenade", "CIRCLE", "", false }, { "Next grenade type", "DPAD_UP", "", false },
    { "Previous grenade type", "DPAD_DOWN", "", false },
    { "Use / interact", "INTERACT", "Switches, doors, ladders and vehicles.", false },
    { "Find partner", "DPAD_LEFT", "", false }, { "Spotlight", "DPAD_RIGHT", "", false },
    { "Pause menu", "START", "", false }, { "Journal", "SELECT", "Intel, objectives and the map.", false },
    { "Voice chat", "L3", "", true },
    { "Look up", "RS_UP", "Optional: turn with keys as well as the mouse.", false },
    { "Look down", "RS_DOWN", "Optional: turn with keys as well as the mouse.", false },
    { "Look left", "RS_LEFT", "Optional: turn with keys as well as the mouse.", false },
    { "Look right", "RS_RIGHT", "Optional: turn with keys as well as the mouse.", false },
    { "Open this menu", "PORTMENU", "The port's own menu. F1 if nothing is set; Back + Start on a controller always works.", false },
};
const int NACT = (int)(sizeof g_acts / sizeof g_acts[0]);
const int NSLOT = 3;
std::string g_bind[NACT][NSLOT];

struct KeyName { const char* n; int vk; };
const KeyName g_keys[] = {
    {"SPACE",VK_SPACE},{"SHIFT",VK_SHIFT},{"CTRL",VK_CONTROL},{"ALT",VK_MENU},{"TAB",VK_TAB},{"ENTER",VK_RETURN},
    {"BACKSPACE",VK_BACK},{"UP",VK_UP},{"DOWN",VK_DOWN},{"LEFT",VK_LEFT},{"RIGHT",VK_RIGHT},
    {"MOUSE1",VK_LBUTTON},{"MOUSE2",VK_RBUTTON},{"MOUSE3",VK_MBUTTON},{"MOUSE4",VK_XBUTTON1},{"MOUSE5",VK_XBUTTON2},
    {"F2",VK_F2},{"F3",VK_F3},{"F4",VK_F4},{"F5",VK_F5},{"F6",VK_F6},{"F7",VK_F7},{"F8",VK_F8},{"F9",VK_F9},
    {"F10",VK_F10},{"F11",VK_F11},{"F12",VK_F12},
    {"CAPSLOCK",VK_CAPITAL},{"INSERT",VK_INSERT},{"DELETE",VK_DELETE},{"HOME",VK_HOME},{"END",VK_END},
    {"PGUP",VK_PRIOR},{"PGDN",VK_NEXT},
    {"NUM0",VK_NUMPAD0},{"NUM1",VK_NUMPAD1},{"NUM2",VK_NUMPAD2},{"NUM3",VK_NUMPAD3},{"NUM4",VK_NUMPAD4},
    {"NUM5",VK_NUMPAD5},{"NUM6",VK_NUMPAD6},{"NUM7",VK_NUMPAD7},{"NUM8",VK_NUMPAD8},{"NUM9",VK_NUMPAD9},
    {"GRAVE",VK_OEM_3},{"MINUS",VK_OEM_MINUS},{"EQUALS",VK_OEM_PLUS},{"LBRACKET",VK_OEM_4},{"RBRACKET",VK_OEM_6},
    {"BACKSLASH",VK_OEM_5},{"SEMICOLON",VK_OEM_1},{"APOSTROPHE",VK_OEM_7},{"COMMA",VK_OEM_COMMA},
    {"PERIOD",VK_OEM_PERIOD},{"SLASH",VK_OEM_2},
};
std::string upper(std::string s) { for (auto& ch : s) ch = (char)toupper((unsigned char)ch); return s; }
std::string trim(const std::string& s) { size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n"); return a == std::string::npos ? "" : s.substr(a, b - a + 1); }
/* how a key name reads on screen */
std::string key_label(const std::string& n)
{
    if (n.empty()) return "\xE2\x80\x94";
    static const char* m[][2] = { {"MOUSE1","Left click"},{"MOUSE2","Right click"},{"MOUSE3","Middle click"},{"MOUSE4","Mouse 4"},
        {"MOUSE5","Mouse 5"},{"WHEELUP","Wheel up"},{"WHEELDOWN","Wheel down"},{"UP","Up arrow"},{"DOWN","Down arrow"},
        {"LEFT","Left arrow"},{"RIGHT","Right arrow"},{"PGUP","Page Up"},{"PGDN","Page Down"},{"CAPSLOCK","Caps Lock"},
        {"BACKSPACE","Backspace"},{"GRAVE","`"},{"MINUS","-"},{"EQUALS","="},{"LBRACKET","["},{"RBRACKET","]"},
        {"BACKSLASH","\\"},{"SEMICOLON",";"},{"APOSTROPHE","'"},{"COMMA",","},{"PERIOD","."},{"SLASH","/"} };
    for (auto& e : m) if (n == e[0]) return e[1];
    if (n.size() <= 3) return n;   /* letters, digits, F-keys, Esc, Tab, Alt */
    std::string r = n; for (size_t i = 1; i < r.size(); i++) r[i] = (char)tolower((unsigned char)r[i]);
    if (r.compare(0, 3, "Num") == 0 && r.size() == 4) r = "Num " + r.substr(3);
    return r;
}
int act_of(const std::string& pad) { for (int i = 0; i < NACT; i++) if (pad == g_acts[i].pad) return i; return -1; }
/* v224: the key(s) that open this menu: controls.txt "KEY = PORTMENU", F1 if none */
int name_to_vk(const std::string& n)
{
    for (auto& kn : g_keys) if (n == kn.n) return kn.vk;
    if (n == "F1") return VK_F1;
    if (n == "ESC") return VK_ESCAPE;
    if (n.size() == 1 && ((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= '0' && n[0] <= '9'))) return n[0];
    return 0;
}
std::vector<int> g_menu_vk; std::string g_menu_key_name = "F1"; bool g_menu_keys_loaded = false;
void menu_keys_load()
{
    g_menu_vk.clear(); g_menu_key_name.clear(); g_menu_keys_loaded = true;
    if (FILE* f = fopen("controls.txt", "rb")) {
        char buf[512];
        while (fgets(buf, sizeof buf, f)) {
            std::string l = buf; size_t h = l.find('#'); if (h != std::string::npos) l = l.substr(0, h);
            size_t e = l.find('='); if (e == std::string::npos) continue;
            std::string kk = upper(trim(l.substr(0, e))), v = upper(trim(l.substr(e + 1)));
            if (v != "PORTMENU") continue;
            const int vk = name_to_vk(kk);
            if (vk) { g_menu_vk.push_back(vk); if (g_menu_key_name.empty()) g_menu_key_name = key_label(kk); }
        }
        fclose(f);
    }
    if (g_menu_vk.empty()) { g_menu_vk.push_back(VK_F1); g_menu_key_name = "F1"; }
}
bool menu_key_down()
{
    if (!g_menu_keys_loaded) menu_keys_load();
    for (int vk : g_menu_vk) if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}
bool is_binding_line(const std::string& raw, std::string* key, std::string* pad)
{
    std::string l = raw; size_t h = l.find('#'); if (h != std::string::npos) l = l.substr(0, h);
    size_t e = l.find('='); if (e == std::string::npos) return false;
    std::string k = upper(trim(l.substr(0, e))), v = upper(trim(l.substr(e + 1)));
    if (k.empty() || v.empty() || act_of(v) < 0) return false;   /* options (mouse_sensitivity = ...) are not bindings */
    if (key) *key = k; if (pad) *pad = v;
    return true;
}
void binds_load()
{
    for (auto& a : g_bind) for (auto& b : a) b.clear();
    FILE* f = fopen("controls.txt", "rb"); if (!f) return;
    char buf[512];
    while (fgets(buf, sizeof buf, f)) {
        std::string k, v;
        if (!is_binding_line(buf, &k, &v)) continue;
        const int a = act_of(v);
        for (int s = 0; s < NSLOT; s++) if (g_bind[a][s].empty()) { g_bind[a][s] = k; break; }
    }
    fclose(f);
    { const int pm = act_of("PORTMENU"); if (pm >= 0 && g_bind[pm][0].empty()) g_bind[pm][0] = "F1"; }   /* v224: what works when nothing is set */
}
void binds_save()
{
    std::vector<std::string> L; bool placed = false;
    FILE* f = fopen("controls.txt", "rb");
    std::vector<std::string> block;
    for (int a = 0; a < NACT; a++) for (int s = 0; s < NSLOT; s++) if (!g_bind[a][s].empty()) {
        char b[128]; snprintf(b, sizeof b, "%-10s = %-10s # %s", g_bind[a][s].c_str(), g_acts[a].pad, g_acts[a].name);
        block.push_back(b);
    }
    if (f) {
        char buf[512];
        while (fgets(buf, sizeof buf, f)) {
            std::string l(buf); while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (is_binding_line(l, nullptr, nullptr)) { if (!placed) { L.insert(L.end(), block.begin(), block.end()); placed = true; } continue; }
            L.push_back(l);
        }
        fclose(f);
    }
    if (!placed) L.insert(L.end(), block.begin(), block.end());
    g_menu_keys_loaded = false;   /* v224: re-read the menu key after the file is written */
    FILE* o = fopen("controls.txt.tmp", "wb"); if (!o) return;
    for (auto& l : L) fprintf(o, "%s\r\n", l.c_str());
    fclose(o);
    MoveFileExA("controls.txt.tmp", "controls.txt", MOVEFILE_REPLACE_EXISTING);
    g_kbm_reload_req = 1;
}
std::string bind_summary(int a)
{
    std::string r;
    for (int s = 0; s < NSLOT; s++) if (!g_bind[a][s].empty()) { if (!r.empty()) r += "  /  "; r += key_label(g_bind[a][s]); }
    return r.empty() ? "\xE2\x80\x94" : r;
}
void bind_choices(Item& it)
{
    it.choices.clear();
    for (int s = 0; s < NSLOT; s++) it.choices.push_back({ key_label(g_bind[it.act][s]), g_bind[it.act][s] });
}

/* v220: Apply (Restart). In a level (the game program, not the front end)
 * it asks twice: progress since the last checkpoint goes. */
#define RESTART_HELP "Restarts the game right away so render resolution and texture filtering take effect."
bool in_mission()
{
    char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
    const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
    return _stricmp(b, "ResistanceFoM.exe") != 0;   /* ResistanceFoMGame.exe runs the levels */
}
bool restart_pending()
{
    for (auto& c : g_cats) for (auto& it : c.items) if (it.restart && it.sel != it.start_sel) return true;
    return false;
}
std::string restart_sig()
{
    std::string r;
    for (auto& c : g_cats) for (auto& it : c.items) if (it.restart) r += std::to_string(it.sel) + ",";
    return r;
}
std::string restart_names()
{
    std::vector<std::string> n;
    for (auto& c : g_cats) for (auto& it : c.items) if (it.restart && it.sel != it.start_sel) n.push_back(it.label);
    std::string r;
    for (size_t i = 0; i < n.size(); i++) r += (i ? (i + 1 == n.size() ? " and " : ", ") : "") + n[i];
    return r;
}
void build_menu()
{
    g_cats.clear();
    g_cats.push_back(Category{ "Skulls", IC_SKULL, {}, 0 });   /* v218: coming soon, like Photo Mode */
    auto choice = [](const char* label, const char* help, std::vector<Choice> ch, const std::string& cur, int def,
                     void (*ap)(int, const std::string&), bool restart) {
        Item it{ label, help, K_CHOICE, ch, 0, ap };
        it.sel = find_choice(it.choices, cur, def); it.restart = restart; it.start_sel = it.sel;
        if (restart) it.help += "  Takes effect the next time you start the game.";
        return it;
    };
    {   Category c{ "Display", IC_DISPLAY, {}, 0 };
        c.items.push_back(choice("Display mode", "Borderless fills the screen and Alt+Tabs instantly. Alt+Enter also switches in game.",
            { { "Borderless fullscreen", "borderless" }, { "Windowed", "windowed" } }, ini_get("display", "borderless"), 0, ap_display, false));
        c.items.push_back(choice("Window size", "The window's size in Windowed mode.",
            { { "1280 x 720", "1280x720" }, { "1600 x 900", "1600x900" }, { "1920 x 1080", "1920x1080" }, { "2560 x 1440", "2560x1440" }, { "3840 x 2160", "3840x2160" } },
            ini_get("window", "1920x1080"), 2, ap_window, false));
        c.items.push_back(choice("Frame rate limit", "60 is the tested default; above it the game logic runs faster than it was ever tested at.",
            { { "30  (PS3)", "30" }, { "55", "55" }, { "60", "60" }, { "72", "72" }, { "82", "82" }, { "90", "90" }, { "120", "120" }, { "144", "144" }, { "165", "165" }, { "Unlimited", "0" } },
            ini_get("fps", "60"), 2, ap_fps, false));
        c.items.push_back(choice("VSync", "Off is smoothest with FreeSync / G-Sync. Every 3rd refresh gives an even 55 fps on a 165 Hz screen.",
            { { "Off", "0" }, { "Every refresh", "1" }, { "Every 2nd refresh", "2" }, { "Every 3rd refresh", "3" } }, ini_get("vsync", "0"), 0, ap_vsync, false));
        Item fov{ "Field of view", "Horizontal field of view in degrees. 82 matches the PS3.", K_SLIDER, {}, 0, nullptr };
        fov.fmin = 60; fov.fmax = 150; fov.fstep = 1; fov.ffmt = "%.0f\xC2\xB0"; fov.fapply = sl_fov;
        fov.fv = (float)(g_rfom_fov_live ? g_rfom_fov_live : atoi(ini_get("fov", env_or("RFOM_FOV", "82").c_str()).c_str()));
        if (fov.fv < 60 || fov.fv > 150) fov.fv = 82;
        c.items.push_back(fov);
        Item zf = choice("Zoom with a wider view", "Scaled: aiming and scopes zoom in by the PS3's amount, measured from your field of view.",
            { { "Scaled", "scaled" }, { "Original", "original" } }, ini_get("zoomfov", "scaled"), 0, ap_zoomfov, false);
        if (g_rfom_zoomfov_live >= 0) zf.sel = g_rfom_zoomfov_live ? 0 : 1;
        c.items.push_back(zf);
        g_cats.push_back(c); }
    {   Category c{ "Graphics", IC_GRAPHICS, {}, 0 };
        c.items.push_back(choice("Render resolution", "What the game draws at. Higher is sharper but costs GPU time; above your screen it supersamples.",
            { { "1280 x 720  (PS3)", "1" }, { "1920 x 1080", "1.5" }, { "2560 x 1440", "2" }, { "3200 x 1800", "2.5" }, { "3840 x 2160", "3" } }, ini_get("res", "2"), 2, ap_res, true));
        c.items.push_back(choice("Anti-aliasing", "AMD FSR 3.1 smooths jagged edges and shimmer on any GPU. Fast motion can ghost slightly.",
            { { "Off  (PS3)", "0" }, { "AMD FSR 3.1", "1" } }, ini_get("fsr", "0"), 0, ap_fsr, false));
        c.items.push_back(choice("Texture filtering", "Keeps floors and walls sharp at an angle. 16x costs almost nothing.",
            { { "Trilinear  (PS3)", "0" }, { "Anisotropic 2x", "2" }, { "Anisotropic 4x", "4" }, { "Anisotropic 8x", "8" }, { "Anisotropic 16x", "16" } }, ini_get("aniso", "16"), 4, ap_aniso, true));
        c.items.push_back(choice("Scaling", "How the image is resized to your screen. Smooth suits most; Sharp pixels gives a crisp, blocky look.",
            { { "Smooth", "linear" }, { "Sharp pixels", "point" } }, ini_get("filter", "linear"), 0, ap_filter, false));
        c.items.push_back(choice("Sharpening", "Counteracts the softness of scaling and anti-aliasing.",
            { { "Off", "0" }, { "Low", "0.25" }, { "Medium", "0.5" }, { "High", "0.8" } }, ini_get("sharpen", "0.25"), 1, ap_sharpen, false));
        g_cats.push_back(c); }
    {   Category c{ "Audio", IC_AUDIO, {}, 0 };
        auto vol = [](const char* label, const char* help, float v, void (*fa)(float, bool)) {
            Item it{ label, help, K_SLIDER, {}, 0, nullptr };
            it.fmin = 0; it.fmax = 100; it.fstep = 1; it.ffmt = "%.0f%%"; it.fapply = fa;
            it.fv = v < 0 ? 100 : v > 100 ? 100 : v;
            return it;
        };
        c.items.push_back(vol("Master volume", "Everything the port plays, on top of the two below.",
            vol_now(g_audio_vol_master, "volmaster", "RFOM_VOL_MASTER"), sl_vol_master));
        c.items.push_back(vol("Main menu volume", "The title screen and main menus. They're mixed much louder than the levels, so this is the one to turn down.",
            vol_now(g_audio_vol_menu, "volmenu", "RFOM_VOL_MENU"), sl_vol_menu));
        c.items.push_back(vol("In-game volume", "Missions, cutscenes and the pause menu.",
            vol_now(g_audio_vol_game, "volgame", "RFOM_VOL_GAME"), sl_vol_game));
        Item bg{ "Mute in background", "Silences the game while another window is in front (Alt+Tab).", K_CHOICE,
                 { { "Off", "0" }, { "On", "1" } }, 0, ap_bgmute };
        bg.sel = g_audio_bg_mute >= 0 ? (g_audio_bg_mute ? 1 : 0) : find_choice(bg.choices, ini_get("bgmute", env_or("RFOM_BG_MUTE", "0").c_str()), 0);
        c.items.push_back(bg);
        g_cats.push_back(c); }
    {   Category c{ "Controls", IC_PAD, {}, 0 };
        Item z{ "Zoom", "Hold: zoomed while the button is held. Toggle: click in, click out (PS3).", K_CHOICE,
                { { "Hold", "hold" }, { "Toggle  (PS3)", "toggle" } }, 0, ap_zoom };
        z.sel = g_rfom_zoom_mode_live >= 0 ? (g_rfom_zoom_mode_live ? 0 : 1) : find_choice(z.choices, ini_get("zoom", env_or("RFOM_ZOOM_MODE", "hold").c_str()), 0);
        c.items.push_back(z);
        Item a{ "Aim assist", "Auto: off with keyboard & mouse, on with a controller.", K_CHOICE,
                { { "Auto", "auto" }, { "On  (PS3)", "on" }, { "Off", "off" } }, 0, ap_aim };
        a.sel = g_rfom_aim_live > -2 ? (g_rfom_aim_live < 0 ? 0 : g_rfom_aim_live ? 1 : 2) : find_choice(a.choices, ini_get("aimassist", env_or("RFOM_AIM_ASSIST", "auto").c_str()), 0);
        c.items.push_back(a);
        c.items.push_back({ "Mouse aiming", "Direct: the mouse turns the camera 1:1, like a PC shooter. Classic: the mouse acts as the right stick, with the PS3's acceleration.",
                            K_CHOICE, { { "Direct", "direct" }, { "Classic", "stick" } }, g_ml_mode ? 0 : 1, ap_mlook });
        Item s{ "Mouse sensitivity", "How far the view turns for a mouse movement.", K_SLIDER, {}, 0, nullptr };
        s.fmin = 0.1f; s.fmax = 4.0f; s.fstep = 0.05f; s.ffmt = "%.2f"; s.fapply = sl_sens; s.fv = (float)kbm_get_sens();
        c.items.push_back(s);
        Item inv{ "Invert vertical look", "Moving the mouse forward looks down.", K_CHOICE, { { "Off", "0" }, { "On", "1" } }, kbm_get_invert() ? 1 : 0, ap_invert };
        c.items.push_back(inv);
        binds_load();
        c.items.push_back({ "Key bindings", "", K_HEADER, {}, 0, nullptr });
        for (int a = 0; a < NACT; a++) {
            if (g_acts[a].hidden) continue;
            Item b{ g_acts[a].name, std::string(*g_acts[a].help ? g_acts[a].help : "Up to three keys or mouse buttons."), K_BIND, {}, 0, nullptr };
            b.act = a; bind_choices(b);
            c.items.push_back(b);
        }
        g_cats.push_back(c); }
    {   Category c{ "Photo Mode", IC_CAMERA, {}, 0 };
        g_cats.push_back(c); }
    {   Category c{ "Port", IC_GEAR, {}, 0 };
        c.items.push_back({ "Resume game", "Close this menu.", K_ACTION, {}, 0, nullptr });
        c.items.push_back({ "Apply (Restart)", RESTART_HELP, K_ACTION, {}, 0, nullptr });
        std::string ver = "dev build";
        { FILE* f = fopen("VERSION", "rb"); if (f) { char b[32] = ""; if (fgets(b, sizeof b, f)) { ver = b; while (!ver.empty() && (ver.back() == '\n' || ver.back() == '\r' || ver.back() == ' ')) ver.pop_back(); ver = "v" + ver; } fclose(f); } }
        c.items.push_back({ "Version", ver + "  \xE2\x80\x94  Resistance: Fall of Man PC port by Psyykosis", K_INFO, {}, 0, nullptr });
        c.items.push_back({ "Quit game", "Closes the game. Progress is saved at checkpoints.", K_ACTION, {}, 0, nullptr });
        g_cats.push_back(c); }
}

/* ---------------------------------------------------------------- d3d */
ID3D12Device* g_dev = nullptr;
ID3D12DescriptorHeap* g_heap = nullptr;
UINT g_heap_inc = 0, g_heap_used = 0;
const UINT HEAP_N = 64;
std::vector<UINT> g_free;
ID3D12Resource* g_bg = nullptr;
D3D12_GPU_DESCRIPTOR_HANDLE g_bg_gpu = {};
float g_bg_aspect = 16.0f / 9.0f;
ImFont* g_font_light = nullptr;
ImFont* g_font_reg = nullptr;
bool g_ready = false, g_failed = false;

void srv_alloc(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* c, D3D12_GPU_DESCRIPTOR_HANDLE* g)
{
    UINT i;
    if (!g_free.empty()) { i = g_free.back(); g_free.pop_back(); }
    else i = g_heap_used < HEAP_N ? g_heap_used++ : HEAP_N - 1;
    *c = g_heap->GetCPUDescriptorHandleForHeapStart(); c->ptr += (SIZE_T)i * g_heap_inc;
    *g = g_heap->GetGPUDescriptorHandleForHeapStart(); g->ptr += (UINT64)i * g_heap_inc;
}
void srv_free(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE c, D3D12_GPU_DESCRIPTOR_HANDLE)
{
    const SIZE_T base = g_heap->GetCPUDescriptorHandleForHeapStart().ptr;
    g_free.push_back((UINT)((c.ptr - base) / g_heap_inc));
}

/* the game's own XMB background, decoded with WIC and uploaded once */
bool load_png_rgba(const wchar_t* path, std::vector<unsigned char>& out, UINT& w, UINT& h)
{
    HRESULT hc = CoInitializeEx(nullptr, COINIT_MULTITHREADED); (void)hc;
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac)))) return false;
    bool ok = false;
    IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
    if (SUCCEEDED(fac->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(fac->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(cv->GetSize(&w, &h)) && w && h && w <= 8192 && h <= 8192) {
        out.resize((size_t)w * h * 4);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)out.size(), out.data()));
    }
    if (cv) cv->Release(); if (fr) fr->Release(); if (dec) dec->Release(); fac->Release();
    return ok;
}
void upload_texture(ID3D12CommandQueue* q, const unsigned char* px, UINT w, UINT h)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {}; rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = w; rd.Height = h;
    rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; rd.SampleDesc.Count = 1;
    if (FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&g_bg)))) return;
    const UINT pitch = (w * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
    D3D12_HEAP_PROPERTIES up = {}; up.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd = {}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = (UINT64)pitch * h; bd.Height = 1;
    bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* ub = nullptr;
    if (FAILED(g_dev->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&ub)))) { g_bg->Release(); g_bg = nullptr; return; }
    unsigned char* m = nullptr; D3D12_RANGE r0 = { 0, 0 };
    ub->Map(0, &r0, (void**)&m);
    for (UINT y = 0; y < h; y++) memcpy(m + (size_t)y * pitch, px + (size_t)y * w * 4, (size_t)w * 4);
    ub->Unmap(0, nullptr);
    ID3D12CommandAllocator* al = nullptr; ID3D12GraphicsCommandList* cl = nullptr; ID3D12Fence* fe = nullptr;
    g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&al));
    g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al, nullptr, IID_PPV_ARGS(&cl));
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = g_bg; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = ub; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM; src.PlacedFootprint.Footprint.Width = w;
    src.PlacedFootprint.Footprint.Height = h; src.PlacedFootprint.Footprint.Depth = 1; src.PlacedFootprint.Footprint.RowPitch = pitch;
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = g_bg;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cl->ResourceBarrier(1, &b);
    cl->Close();
    ID3D12CommandList* ls[] = { cl };
    q->ExecuteCommandLists(1, ls);
    g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fe));
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    q->Signal(fe, 1); fe->SetEventOnCompletion(1, ev); WaitForSingleObject(ev, 5000);
    CloseHandle(ev); fe->Release(); cl->Release(); al->Release(); ub->Release();
    D3D12_CPU_DESCRIPTOR_HANDLE c; srv_alloc(nullptr, &c, &g_bg_gpu);
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Texture2D.MipLevels = 1;
    g_dev->CreateShaderResourceView(g_bg, &sd, c);
    g_bg_aspect = (float)w / (float)h;
}
void load_background(ID3D12CommandQueue* q)
{
    char root[MAX_PATH * 2] = "";
    const char* e = getenv("PS3_VFS_ROOT");
    if (e && *e) snprintf(root, sizeof root, "%s", e);
    const char* tries[] = { "%s\\PS3_GAME\\PIC1.PNG", "%s\\PIC1.PNG" };
    for (auto t : tries) {
        char p[MAX_PATH * 3]; snprintf(p, sizeof p, t, root);
        if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES) continue;
        wchar_t wp[MAX_PATH * 3]; MultiByteToWideChar(CP_ACP, 0, p, -1, wp, MAX_PATH * 3);
        std::vector<unsigned char> px; UINT w = 0, h = 0;
        if (load_png_rgba(wp, px, w, h)) { upload_texture(q, px.data(), w, h); fprintf(stderr, "[menu] background %ux%u from %s\n", w, h, p); return; }
    }
    fprintf(stderr, "[menu] no PIC1.PNG found under PS3_VFS_ROOT -- plain background\n");
}

bool init_once()
{
    if (g_ready || g_failed) return g_ready;
    g_dev = (ID3D12Device*)rsx_d3d12_device();
    ID3D12CommandQueue* q = (ID3D12CommandQueue*)rsx_d3d12_queue();
    if (!g_dev || !q) return false;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = HEAP_N;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_heap)))) { g_failed = true; return false; }
    g_heap_inc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; io.LogFilename = nullptr;
    char wd[MAX_PATH] = "C:\\Windows"; GetWindowsDirectoryA(wd, MAX_PATH);
    char p[MAX_PATH * 2];
    snprintf(p, sizeof p, "%s\\Fonts\\segoeuil.ttf", wd);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) g_font_light = io.Fonts->AddFontFromFileTTF(p, 32.0f);
    snprintf(p, sizeof p, "%s\\Fonts\\segoeui.ttf", wd);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) g_font_reg = io.Fonts->AddFontFromFileTTF(p, 32.0f);
    if (!g_font_light) g_font_light = g_font_reg;
    if (!g_font_reg) g_font_reg = g_font_light;
    if (!g_font_reg) g_font_light = g_font_reg = io.Fonts->AddFontDefault();
    ImGui_ImplDX12_InitInfo ii;
    ii.Device = g_dev; ii.CommandQueue = q; ii.NumFramesInFlight = 2;
    ii.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM; ii.DSVFormat = DXGI_FORMAT_UNKNOWN;
    ii.SrvDescriptorHeap = g_heap; ii.SrvDescriptorAllocFn = srv_alloc; ii.SrvDescriptorFreeFn = srv_free;
    if (!ImGui_ImplDX12_Init(&ii)) { g_failed = true; fprintf(stderr, "[menu] ImGui DX12 init failed\n"); return false; }
    load_background(q);
    build_menu();
    g_ready = true;
    return true;
}

/* ---------------------------------------------------------------- input */
struct Keys { bool left, right, up, down, ok, back, close, quitchord; };
bool g_prev[8] = {};
double g_rep_t[4] = {};
LARGE_INTEGER g_qf = {};
double now_s() { LARGE_INTEGER t; QueryPerformanceCounter(&t); if (!g_qf.QuadPart) QueryPerformanceFrequency(&g_qf); return (double)t.QuadPart / (double)g_qf.QuadPart; }

bool k(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

/* edge with auto-repeat for the four directions */
bool rep(int i, bool down, double t)
{
    const bool was = g_prev[i]; g_prev[i] = down;
    if (!down) return false;
    if (!was) { g_rep_t[i] = t + 0.35; return true; }
    if (t >= g_rep_t[i]) { g_rep_t[i] = t + 0.08; return true; }
    return false;
}
bool edge(int i, bool down) { const bool was = g_prev[i]; g_prev[i] = down; return down && !was; }

/* ---------------------------------------------------------------- state */
bool g_open = false;          /* wanted */
float g_alpha = 0.0f;         /* fade 0..1 */
int g_cat = 0;
float g_cat_anim = 0.0f;      /* smoothed category index */
float g_item_anim = 0.0f;
bool g_edit = false; int g_edit_sel = 0; float g_edit_anim = 0.0f;
bool g_capture = false, g_cap_wait = false;   /* waiting for a key to bind */
bool g_adjust = false;                        /* a slider has the left/right keys */
int g_drag_item = -1;                         /* slider being dragged with the mouse */
float g_track_x0 = 0, g_track_x1 = 0;         /* the dragged slider's track (screen px) */
std::string g_bind_msg; double g_bind_msg_t = 0.0;
float g_edit_alpha = 0.0f;
double g_last_t = 0.0, g_open_t = 0.0;
int g_saved_freeze = 0, g_saved_block = 0, g_saved_capture = 1, g_saved_mute = 0;
bool g_paused_by_us = false, g_pending_give = false;
bool g_f1_was = false, g_chord_was = false;
int g_mouse_cat = -1, g_mouse_item = -1, g_mouse_opt = -1, g_mouse_track = -1;
float g_mouse_track_x0 = 0, g_mouse_track_x1 = 0;
bool g_lmb_was = false, g_rmb_was = false;
/* v225: closing with settings that need a restart asks first */
bool g_prompt = false; int g_prompt_sel = 0, g_mouse_prompt = -1; std::string g_declined_sig;
bool g_prompt_restarting = false;   /* v225d: Yes chosen -- the prompt stays up as "Restarting..." */
float g_icon_rot = 0.0f;            /* radians, IC_GEAR only */
bool restart_pending();
std::string restart_sig();
bool in_mission();
POINT g_last_mouse = { -1, -1 };

void take_game()
{
    g_saved_freeze = g_rfom_time_freeze; g_saved_block = g_pad_kbm_block;
    g_saved_capture = g_kbm_capture; g_saved_mute = g_audio_handoff_mute;
    /* v218: like the PS3's home button: the game is sent a pause (Start) if
     * it's in normal play -- it opens its own pause menu, which stays when
     * this menu closes; anywhere it can't pause (cutscene, loading, its own
     * menus) it just keeps running. Its input is held while the menu is up. */
    g_pad_kbm_block = 1; g_pad_block_all = 1; g_kbm_capture = 0;
    if (g_rfom_play_ms && GetTickCount64() - g_rfom_play_ms < 250) {
        g_pad_inj_btn = 1u << 3;                 /* CELL_PAD_CTRL_START */
        g_pad_inj_sticks = 0x80808080u;
        g_pad_inj_until = ps3_ms_now() + 120;
    }
    g_paused_by_us = true;
}
void give_back()
{
    if (!g_paused_by_us) return;
    g_pad_kbm_block = g_saved_block; g_pad_block_all = 0;
    g_kbm_capture = g_saved_capture;
    g_paused_by_us = false;
}
void set_open(bool o)
{
    if (o == g_open) return;
    if (!o && g_adjust) {   /* closing while a slider is active: keep and save its value */
        Category& c = g_cats[g_cat];
        if (!c.items.empty() && c.items[c.cur].kind == K_SLIDER && c.items[c.cur].fapply) c.items[c.cur].fapply(c.items[c.cur].fv, true);
    }
    g_open = o; g_edit = false; g_quit_armed = false; g_adjust = false; g_capture = false; g_prompt = false;
    if (o) { if (!g_paused_by_us) take_game(); g_pending_give = false; g_open_t = now_s(); for (auto& b : g_prev) b = true; /* swallow the keys held right now */ }
    else g_pending_give = true;   /* given back once the closing key is let go (an Esc still held would pause the game) */
}

/* v225: every way out of the menu comes through here */
void request_close()
{
    if (!g_rfom_restarting && restart_pending() && restart_sig() != g_declined_sig) {
        g_prompt = true; g_prompt_sel = 0;
        for (auto& b : g_prev) b = true;
        return;
    }
    set_open(false);
}
void prompt_answer(bool yes)
{
    for (auto& b : g_prev) b = true;
    if (yes) { g_prompt_restarting = true; rfom_restart(); return; }   /* the prompt stays up as "Restarting..." */
    g_prompt = false;
    g_declined_sig = restart_sig();        /* not asked again until something else changes */
    set_open(false);
}
void choose()
{
    Category& c = g_cats[g_cat];
    if (c.items.empty()) return;
    if (c.cur >= (int)c.items.size()) c.cur = (int)c.items.size() - 1;
    Item& it = c.items[c.cur];
    if (it.kind == K_HEADER) return;
    if (g_edit && it.kind == K_BIND) { g_capture = true; g_cap_wait = true; return; }   /* Enter on a slot: press the new key */
    if (g_edit) {
        it.sel = g_edit_sel; g_edit = false;
        if (it.apply) it.apply(it.sel, it.choices[it.sel].value);
        return;
    }
    if (it.kind == K_BIND) { bind_choices(it); g_edit = true; g_edit_sel = 0; g_edit_anim = 0.0f; return; }
    if (it.kind == K_SLIDER) { if (g_adjust && it.fapply) it.fapply(it.fv, true); g_adjust = !g_adjust; return; }
    if (it.kind == K_CHOICE) { g_edit = true; g_edit_sel = it.sel; g_edit_anim = (float)it.sel; return; }
    if (it.kind == K_ACTION) {
        if (it.label == "Resume game") request_close();
        else if (it.label == "Quit game") {
            if (!g_quit_armed) { g_quit_armed = true; return; }
            TerminateProcess(GetCurrentProcess(), 0);
        }
        else if (it.label == "Apply (Restart)") {
            if (g_rfom_restarting) return;
            if (in_mission() && !g_quit_armed) { g_quit_armed = true; return; }
            rfom_restart();
        }
    }
}
void back()
{
    if (g_capture) { g_capture = false; return; }
    if (g_adjust) {
        Category& c = g_cats[g_cat];
        if (!c.items.empty() && c.items[c.cur].kind == K_SLIDER && c.items[c.cur].fapply) c.items[c.cur].fapply(c.items[c.cur].fv, true);
        g_adjust = false; return;
    }
    if (g_edit) { g_edit = false; return; }
    if (g_quit_armed) { g_quit_armed = false; return; }
    request_close();
}

void poll_input(HWND hw, float W, float H)
{
    const bool focus = GetForegroundWindow() == hw;
    const double t = now_s();
    /* open / close: F1, or Back + Start on the controller */
    XINPUT_STATE xs = {}; const bool pad = XInputGetState(0, &xs) == ERROR_SUCCESS;
    const WORD xb = pad ? xs.Gamepad.wButtons : 0;
    const bool chord = (xb & XINPUT_GAMEPAD_BACK) && (xb & XINPUT_GAMEPAD_START);
    const bool f1 = focus && menu_key_down();
    if (((f1 && !g_f1_was) || (chord && !g_chord_was)) && !g_capture) {
        if (!g_open) set_open(true);
        else if (g_prompt_restarting) {}
        else if (g_prompt) prompt_answer(false);   /* the menu key again = No */
        else request_close();
    }
    g_f1_was = f1; g_chord_was = chord;
    if (!g_open || t - g_open_t < 0.12) return;
    const short lx = pad ? xs.Gamepad.sThumbLX : 0, ly = pad ? xs.Gamepad.sThumbLY : 0;
    const bool L = (focus && (k(VK_LEFT) || k('A'))) || (xb & XINPUT_GAMEPAD_DPAD_LEFT) || lx < -16000;
    const bool R = (focus && (k(VK_RIGHT) || k('D'))) || (xb & XINPUT_GAMEPAD_DPAD_RIGHT) || lx > 16000;
    const bool U = (focus && (k(VK_UP) || k('W'))) || (xb & XINPUT_GAMEPAD_DPAD_UP) || ly > 16000;
    const bool D = (focus && (k(VK_DOWN) || k('S'))) || (xb & XINPUT_GAMEPAD_DPAD_DOWN) || ly < -16000;
    const bool OK = (focus && (k(VK_RETURN) || k(VK_SPACE))) || (xb & XINPUT_GAMEPAD_A);
    const bool BK = (focus && (k(VK_ESCAPE) || k(VK_BACK))) || (xb & XINPUT_GAMEPAD_B);
    if (g_prompt && g_prompt_restarting) {   /* v225d: nothing to do but wait (back to the question if the restart failed) */
        if (!g_rfom_restarting && t - g_open_t > 0.5) g_prompt_restarting = false;
        return;
    }
    if (g_prompt) {   /* v225: Yes (Restart) / No */
        if (rep(0, L, t) || rep(2, U, t)) g_prompt_sel = 0;
        if (rep(1, R, t) || rep(3, D, t)) g_prompt_sel = 1;
        const bool ok = edge(4, OK), bk = edge(5, BK);
        const bool lmb = focus && k(VK_LBUTTON);
        if (g_mouse_prompt >= 0) g_prompt_sel = g_mouse_prompt;
        if (lmb && !g_lmb_was && g_mouse_prompt >= 0) { g_lmb_was = lmb; prompt_answer(g_mouse_prompt == 0); return; }
        g_lmb_was = lmb;
        if (ok) { prompt_answer(g_prompt_sel == 0); return; }
        if (bk) { g_prompt = false; for (auto& b : g_prev) b = true; }   /* Esc = back to the menu */
        return;
    }
    Category& c = g_cats[g_cat];
    if (g_capture) {
        /* binding a key: wait until everything is let go, then take the first
         * key or mouse button pressed. Esc cancels. */
        rep(0, L, t); rep(1, R, t); rep(2, U, t); rep(3, D, t); edge(4, OK); edge(5, BK);
        const long wh = InterlockedExchange(&g_kbm_wheel, 0);
        bool any = false;
        for (auto& kn : g_keys) if (k(kn.vk)) any = true;
        for (int ch = 'A'; ch <= 'Z'; ch++) if (k(ch)) any = true;
        for (int ch = '0'; ch <= '9'; ch++) if (k(ch)) any = true;
        if (k(VK_ESCAPE) || k(VK_F1)) any = true;
        g_f1_was = true;   /* v224: the key bound now must not toggle the menu when it's let go */
        if (g_cap_wait) { if (!any) g_cap_wait = false; return; }
        if (!focus) return;
        if (k(VK_ESCAPE)) { g_capture = false; g_cap_wait = false; for (auto& b : g_prev) b = true; return; }
        std::string name;
        if (wh > 0) name = "WHEELUP"; else if (wh < 0) name = "WHEELDOWN";
        for (int ch = 'A'; ch <= 'Z' && name.empty(); ch++) if (k(ch)) name = std::string(1, (char)ch);
        for (int ch = '0'; ch <= '9' && name.empty(); ch++) if (k(ch)) name = std::string(1, (char)ch);
        for (auto& kn : g_keys) if (name.empty() && k(kn.vk)) name = kn.n;
        if (name.empty() && k(VK_F1)) name = "F1";   /* v224: bindable (the menu's default key) */
        if (name.empty()) return;
        Item& it = c.items[c.cur];
        const int a = it.act, slot = g_edit_sel;
        std::string moved_from;
        for (int o = 0; o < NACT; o++) for (int sl = 0; sl < NSLOT; sl++)
            if (g_bind[o][sl] == name && !(o == a && sl == slot)) { g_bind[o][sl].clear(); if (o != a) moved_from = g_acts[o].name; }
        g_bind[a][slot] = name;
        binds_save();
        for (auto& cat : g_cats) for (auto& x : cat.items) if (x.kind == K_BIND) bind_choices(x);
        g_bind_msg = moved_from.empty() ? "" : key_label(name) + " was taken from " + moved_from + ".";
        g_bind_msg_t = t;
        g_capture = false; g_cap_wait = false;
        for (auto& b : g_prev) b = true;   /* the bound key must not also act in the menu */
        return;
    }
    if (edge(6, focus && k(VK_DELETE)) && g_edit && !c.items.empty() && c.items[c.cur].kind == K_BIND) {   /* Delete clears a slot */
        g_bind[c.items[c.cur].act][g_edit_sel].clear(); binds_save();
        for (auto& cat : g_cats) for (auto& x : cat.items) if (x.kind == K_BIND) bind_choices(x);
    }
    if (g_adjust && !c.items.empty() && c.items[c.cur].kind == K_SLIDER) {
        Item& it = c.items[c.cur];
        /* v218: only the arrow keys / d-pad / stick move a slider (A/D and the wheel don't) */
        const bool La = (focus && k(VK_LEFT)) || (xb & XINPUT_GAMEPAD_DPAD_LEFT) || lx < -16000;
        const bool Ra = (focus && k(VK_RIGHT)) || (xb & XINPUT_GAMEPAD_DPAD_RIGHT) || lx > 16000;
        static double held_since = 0; const bool l = rep(0, La, t), r = rep(1, Ra, t);
        if (!(La || Ra)) held_since = 0; else if (!held_since) held_since = t;
        const float mul = held_since && t - held_since > 1.0 ? 5.0f : 1.0f;
        if (l || r) { it.fv += (r ? 1.0f : -1.0f) * it.fstep * mul; if (it.fv < it.fmin) it.fv = it.fmin; if (it.fv > it.fmax) it.fv = it.fmax;
                      it.fv = it.fmin + roundf((it.fv - it.fmin) / it.fstep) * it.fstep; if (it.fapply) it.fapply(it.fv, false); }
    } else {
        if (rep(0, L, t) && !g_edit) { if (g_cat > 0) { g_cat--; g_quit_armed = false; } }
        if (rep(1, R, t) && !g_edit) { if (g_cat + 1 < (int)g_cats.size()) { g_cat++; g_quit_armed = false; } }
    }
    if (g_adjust && (g_edit || c.items.empty() || c.items[c.cur].kind != K_SLIDER)) g_adjust = false;
    auto item_up = [&]() { if (g_edit) { if (g_edit_sel > 0) g_edit_sel--; return; }
                           int n = c.cur - 1; while (n >= 0 && c.items[n].kind == K_HEADER) n--;
                           if (n >= 0) { c.cur = n; g_quit_armed = false; } };
    auto item_dn = [&]() { if (g_edit) { if (g_edit_sel + 1 < (int)c.items[c.cur].choices.size()) g_edit_sel++; return; }
                           int n = c.cur + 1; while (n < (int)c.items.size() && c.items[n].kind == K_HEADER) n++;
                           if (n < (int)c.items.size()) { c.cur = n; g_quit_armed = false; } };
    if (rep(2, U, t) && !c.items.empty()) item_up();
    if (rep(3, D, t) && !c.items.empty()) item_dn();
    if (edge(4, OK)) choose();
    if (edge(5, BK)) back();
    /* mouse: hovering only highlights; a click acts (hover-selecting made the
     * column scroll under the pointer). Wheel = up / down. */
    { const long wh = InterlockedExchange(&g_kbm_wheel, 0);
      if (focus && !c.items.empty() && wh) {
          if (g_adjust) back();                     /* scrolling leaves the slider (and keeps its value) */
          if (wh > 0) item_up(); else item_dn();
      } }
    const bool lmb = focus && k(VK_LBUTTON), rmb = focus && k(VK_RBUTTON);
    /* dragging a slider's track */
    if (g_drag_item >= 0) {
        if (g_drag_item < (int)c.items.size() && c.items[g_drag_item].kind == K_SLIDER) {
            Item& it = c.items[g_drag_item];
            POINT mp; GetCursorPos(&mp); ScreenToClient(hw, &mp);
            float f = (g_track_x1 > g_track_x0) ? ((float)mp.x - g_track_x0) / (g_track_x1 - g_track_x0) : 0.0f;
            f = f < 0 ? 0 : f > 1 ? 1 : f;
            float v = it.fmin + roundf(f * (it.fmax - it.fmin) / it.fstep) * it.fstep;
            if (v != it.fv) { it.fv = v; if (it.fapply) it.fapply(v, false); }
            if (!lmb && it.fapply) it.fapply(it.fv, true);
        }
        if (!lmb) g_drag_item = -1;
        g_lmb_was = lmb; g_rmb_was = rmb;
        return;
    }
    if (lmb && !g_lmb_was && g_mouse_track >= 0) {
        g_drag_item = g_mouse_track; c.cur = g_mouse_track; g_adjust = false;
        g_track_x0 = g_mouse_track_x0; g_track_x1 = g_mouse_track_x1;
        g_lmb_was = lmb; g_rmb_was = rmb;
        return;
    }
    if (lmb && !g_lmb_was) {
        if (g_edit) {
            if (g_mouse_opt >= 0) { g_edit_sel = g_mouse_opt; choose(); }
            else back();                                   /* clicked off the list = cancel */
        } else if (g_mouse_cat >= 0 && g_mouse_cat != g_cat) { g_cat = g_mouse_cat; g_quit_armed = false; }
        else if (g_mouse_item >= 0 && c.items[g_mouse_item].kind != K_HEADER) {
            if (g_mouse_item != c.cur) { c.cur = g_mouse_item; g_quit_armed = false; }
            choose();                                      /* one click opens it */
        }
    }
    if (rmb && !g_rmb_was) back();
    g_lmb_was = lmb; g_rmb_was = rmb;
    (void)W; (void)H;
}

/* ---------------------------------------------------------------- drawing */
ImU32 col(float r, float g, float b, float a) { return IM_COL32((int)(r * 255), (int)(g * 255), (int)(b * 255), (int)(a * 255)); }
float approach(float cur, float tgt, float dt, float speed) { return cur + (tgt - cur) * (1.0f - expf(-dt * speed)); }

void draw_icon(ImDrawList* dl, int ic, ImVec2 c, float s, ImU32 cl)
{
    const float t = s * 0.06f > 1.5f ? s * 0.06f : 1.5f;
    switch (ic) {
    case IC_SKULL: {
        dl->PathArcTo(ImVec2(c.x, c.y - s * 0.08f), s * 0.36f, 3.14159f * 0.82f, 3.14159f * 2.18f, 24);
        dl->PathLineTo(ImVec2(c.x + s * 0.26f, c.y + s * 0.30f));
        dl->PathLineTo(ImVec2(c.x - s * 0.26f, c.y + s * 0.30f));
        dl->PathStroke(cl, ImDrawFlags_Closed, t);
        dl->AddCircleFilled(ImVec2(c.x - s * 0.14f, c.y - s * 0.02f), s * 0.085f, cl, 16);
        dl->AddCircleFilled(ImVec2(c.x + s * 0.14f, c.y - s * 0.02f), s * 0.085f, cl, 16);
        dl->AddTriangleFilled(ImVec2(c.x, c.y + s * 0.08f), ImVec2(c.x - s * 0.05f, c.y + s * 0.17f), ImVec2(c.x + s * 0.05f, c.y + s * 0.17f), cl);
        for (int i = -1; i <= 1; i++) dl->AddLine(ImVec2(c.x + i * s * 0.09f, c.y + s * 0.30f), ImVec2(c.x + i * s * 0.09f, c.y + s * 0.40f), cl, t);
        dl->AddLine(ImVec2(c.x - s * 0.18f, c.y + s * 0.40f), ImVec2(c.x + s * 0.18f, c.y + s * 0.40f), cl, t);
        break; }
    case IC_DISPLAY:
        dl->AddRect(ImVec2(c.x - s * 0.42f, c.y - s * 0.30f), ImVec2(c.x + s * 0.42f, c.y + s * 0.22f), cl, s * 0.05f, 0, t);
        dl->AddLine(ImVec2(c.x, c.y + s * 0.22f), ImVec2(c.x, c.y + s * 0.36f), cl, t);
        dl->AddLine(ImVec2(c.x - s * 0.20f, c.y + s * 0.38f), ImVec2(c.x + s * 0.20f, c.y + s * 0.38f), cl, t);
        break;
    case IC_GRAPHICS:   /* a framed picture: mountains and a sun */
        dl->AddRect(ImVec2(c.x - s * 0.42f, c.y - s * 0.30f), ImVec2(c.x + s * 0.42f, c.y + s * 0.30f), cl, s * 0.05f, 0, t);
        dl->PathClear();
        dl->PathLineTo(ImVec2(c.x - s * 0.36f, c.y + s * 0.22f)); dl->PathLineTo(ImVec2(c.x - s * 0.10f, c.y - s * 0.06f));
        dl->PathLineTo(ImVec2(c.x + s * 0.06f, c.y + s * 0.10f)); dl->PathLineTo(ImVec2(c.x + s * 0.16f, c.y + s * 0.02f));
        dl->PathLineTo(ImVec2(c.x + s * 0.36f, c.y + s * 0.22f));
        dl->PathStroke(cl, 0, t);
        dl->AddCircle(ImVec2(c.x + s * 0.20f, c.y - s * 0.14f), s * 0.06f, cl, 16, t);
        break;
    case IC_PAD:
        dl->AddRect(ImVec2(c.x - s * 0.44f, c.y - s * 0.20f), ImVec2(c.x + s * 0.44f, c.y + s * 0.24f), cl, s * 0.18f, 0, t);
        dl->AddLine(ImVec2(c.x - s * 0.30f, c.y + s * 0.02f), ImVec2(c.x - s * 0.14f, c.y + s * 0.02f), cl, t);
        dl->AddLine(ImVec2(c.x - s * 0.22f, c.y - s * 0.06f), ImVec2(c.x - s * 0.22f, c.y + s * 0.10f), cl, t);
        dl->AddCircleFilled(ImVec2(c.x + s * 0.17f, c.y - s * 0.03f), s * 0.045f, cl, 12);
        dl->AddCircleFilled(ImVec2(c.x + s * 0.28f, c.y + s * 0.07f), s * 0.045f, cl, 12);
        break;
    case IC_CAMERA:
        dl->AddRect(ImVec2(c.x - s * 0.42f, c.y - s * 0.20f), ImVec2(c.x + s * 0.42f, c.y + s * 0.28f), cl, s * 0.06f, 0, t);
        dl->AddRect(ImVec2(c.x - s * 0.16f, c.y - s * 0.32f), ImVec2(c.x + s * 0.12f, c.y - s * 0.20f), cl, s * 0.03f, 0, t);
        dl->AddCircle(ImVec2(c.x, c.y + s * 0.04f), s * 0.15f, cl, 24, t);
        break;
    case IC_AUDIO: {   /* a speaker with two sound waves */
        dl->PathClear();
        dl->PathLineTo(ImVec2(c.x - s * 0.38f, c.y - s * 0.10f)); dl->PathLineTo(ImVec2(c.x - s * 0.22f, c.y - s * 0.10f));
        dl->PathLineTo(ImVec2(c.x - s * 0.02f, c.y - s * 0.28f)); dl->PathLineTo(ImVec2(c.x - s * 0.02f, c.y + s * 0.28f));
        dl->PathLineTo(ImVec2(c.x - s * 0.22f, c.y + s * 0.10f)); dl->PathLineTo(ImVec2(c.x - s * 0.38f, c.y + s * 0.10f));
        dl->PathStroke(cl, ImDrawFlags_Closed, t);
        dl->PathArcTo(ImVec2(c.x - s * 0.02f, c.y), s * 0.18f, -0.75f, 0.75f, 12); dl->PathStroke(cl, 0, t);
        dl->PathArcTo(ImVec2(c.x - s * 0.02f, c.y), s * 0.32f, -0.85f, 0.85f, 16); dl->PathStroke(cl, 0, t);
        break; }
    case IC_GEAR: {
        dl->AddCircle(c, s * 0.22f, cl, 24, t);
        dl->AddCircle(c, s * 0.08f, cl, 16, t);
        for (int i = 0; i < 8; i++) {
            const float a = i * 3.14159f / 4.0f + g_icon_rot;
            dl->AddLine(ImVec2(c.x + cosf(a) * s * 0.24f, c.y + sinf(a) * s * 0.24f), ImVec2(c.x + cosf(a) * s * 0.36f, c.y + sinf(a) * s * 0.36f), cl, t * 1.6f);
        }
        break; }
    }
}

void text(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 c, const char* s, float shadow_a = 0.0f)
{
    if (shadow_a > 0.0f) dl->AddText(f, size, ImVec2(p.x + size * 0.05f, p.y + size * 0.06f), col(0, 0, 0, shadow_a), s);
    dl->AddText(f, size, p, c, s);
}
ImVec2 text_size(ImFont* f, float size, const char* s) { return f->CalcTextSizeA(size, FLT_MAX, 0.0f, s); }

/* our own flowing ribbon (not the PS3's): a few translucent sine bands */
void draw_waves(ImDrawList* dl, float W, float H, double t, float a)
{
    for (int band = 0; band < 3; band++) {
        const float ph = (float)t * (0.25f + band * 0.07f) + band * 1.7f;
        const float yc = H * (0.55f + band * 0.03f), amp = H * (0.05f + band * 0.015f);
        for (int layer = 0; layer < 6; layer++) {
            dl->PathClear();
            for (int i = 0; i <= 64; i++) {
                const float x = W * i / 64.0f;
                const float y = yc + amp * sinf(x / W * 6.2831f * (0.8f + band * 0.25f) + ph) + layer * H * 0.006f * sinf(x / W * 3.0f + ph * 0.7f);
                dl->PathLineTo(ImVec2(x, y));
            }
            dl->PathStroke(col(1, 0.95f, 0.85f, a * (0.05f - layer * 0.006f)), 0, H * 0.004f);
        }
    }
}

void draw(float W, float H, float dt, double t)
{
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float a0 = g_alpha;   /* v225c: background; everything else uses a (fades out under the apply prompt) */
    const float u = H / 1080.0f;   /* layout unit: 1 at 1080p */
    /* background: the game's own XMB picture, cover-fit, slow drift */
    if (g_bg) {
        const float sa = W / H, z = 1.04f + 0.02f * sinf((float)t * 0.05f);
        float w = W * z, h = H * z;
        if (sa > g_bg_aspect) h = w / g_bg_aspect; else w = h * g_bg_aspect;
        const float ox = (W - w) * 0.5f + W * 0.01f * sinf((float)t * 0.03f), oy = (H - h) * 0.5f;
        dl->AddImage((ImTextureID)g_bg_gpu.ptr, ImVec2(ox, oy), ImVec2(ox + w, oy + h), ImVec2(0, 0), ImVec2(1, 1), col(1, 1, 1, a0));
    } else dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), col(0.12f, 0.11f, 0.09f, a0));
    /* darken for legibility: overall, plus heavier at the left and bottom */
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), col(0, 0, 0, a0 * 0.50f));
    /* v217: one even ramp across the whole width (the old one stopped at 3/4: a0 lighter strip on the right) */
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H), col(0, 0, 0, a0 * 0.35f), col(0, 0, 0, 0), col(0, 0, 0, 0), col(0, 0, 0, a0 * 0.35f));
    dl->AddRectFilledMultiColor(ImVec2(0, H * 0.7f), ImVec2(W, H), col(0, 0, 0, 0), col(0, 0, 0, 0), col(0, 0, 0, a0 * 0.6f), col(0, 0, 0, a0 * 0.6f));
    static float pa = 0.0f;   /* v225c: apply prompt fade */
    pa = approach(pa, g_prompt ? 1.0f : 0.0f, dt, 12.0f);
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), col(0, 0, 0, a0 * 0.30f * pa));
    draw_waves(dl, W, H, t, a0);
    const float a = a0 * (1.0f - pa);

    /* clock, top right */
    { char b[32]; time_t tt = time(nullptr); struct tm lt; localtime_s(&lt, &tt);
      strftime(b, sizeof b, "%m/%d  %I:%M %p", &lt);
      const float fs = 26 * u; ImVec2 ts = text_size(g_font_light, fs, b);
      text(dl, g_font_light, fs, ImVec2(W - ts.x - 60 * u, 40 * u), col(1, 1, 1, a * 0.85f), b, a * 0.5f); }

    /* category row */
    g_cat_anim = approach(g_cat_anim, (float)g_cat, dt, 14.0f);
    /* v223/v225b: every category that fits on screen shows, all a full step
     * apart; ones running off the left edge fade out. */
    const float rowy = H * 0.28f, colx = W * 0.24f;
    const float stepR = 180 * u, margin = 70 * u;
    const float stepL = stepR;   /* v225b: same spacing both sides; the ones that run off the left fade out */
    g_mouse_cat = -1;
    ImVec2 mp = ImGui::GetIO().MousePos;
    for (int i = 0; i < (int)g_cats.size(); i++) {
        const float d = i - g_cat_anim, ad = fabsf(d);
        const float sp = d < 0 ? stepL : stepR;
        const float x = colx + d * sp;
        const float sel = ad < 1.0f ? 1.0f - ad : 0.0f;
        const float s = (84 + 28 * sel) * u;
        const float lx0 = x - s * 0.45f;                         /* the icon's left edge */
        const float vis = fminf(1.0f, fmaxf(0.0f, (lx0 - margin * 0.3f) / (40 * u)));   /* fades as it reaches the screen edge */
        if (vis <= 0.0f) continue;
        const float ca = a * (0.36f + 0.64f * sel) * vis;
        const bool hov = !g_edit && fabsf(mp.x - x) < sp * 0.45f && fabsf(mp.y - rowy) < 70 * u;
        if (hov) g_mouse_cat = i;
        draw_icon(dl, g_cats[i].icon, ImVec2(x + 2 * u, rowy + 3 * u), s, col(0, 0, 0, ca * 0.45f));   /* shadow */
        draw_icon(dl, g_cats[i].icon, ImVec2(x, rowy), s, col(1, 1, 1, hov && sel < 0.5f ? ca * 1.4f : ca));
        if (sel > 0.05f) {
            const float fs = 26 * u; ImVec2 ts = text_size(g_font_reg, fs, g_cats[i].name.c_str());
            text(dl, g_font_reg, fs, ImVec2(x - ts.x * 0.5f, rowy + 66 * u), col(1, 1, 1, a * sel), g_cats[i].name.c_str(), a * sel * 0.7f);
        }
    }

    /* item column under the selected category: the selected item sits just
     * below the row; earlier items stack above the row (as on the PS3). The
     * position is a continuous function of the scroll, so nothing jumps. */
    Category& c = g_cats[g_cat];
    if (!c.items.empty() && c.cur >= (int)c.items.size()) c.cur = (int)c.items.size() - 1;
    g_item_anim = approach(g_item_anim, (float)c.cur, dt, 16.0f);
    static int last_cat = -1; if (last_cat != g_cat) { g_item_anim = (float)c.cur; last_cat = g_cat; g_edit = false; }
    const float ix = colx - 46 * u;                 /* text starts at the icon's left edge */
    const float iy0 = rowy + 150 * u;               /* selected item */
    const float istep = 70 * u, gap = 200 * u;      /* gap: the category row between the two stacks */
    const float barw = 820 * u, valx = ix + barw - 30 * u;
    auto item_y = [&](float d) { const float up = d < 0.0f ? (-d < 1.0f ? -d : 1.0f) : 0.0f; return iy0 + d * istep - up * gap; };
    g_mouse_item = -1; g_mouse_track = -1;
    for (int i = 0; i < (int)c.items.size(); i++) {
        const Item& it = c.items[i];
        const float d = i - g_item_anim, ad = fabsf(d);
        const float y = item_y(d);
        if (y < 30 * u || y > H - 170 * u) continue;
        const float sel = ad < 1.0f ? 1.0f - ad : 0.0f;
        const bool soon = it.kind == K_SOON;
        const float fs = (30 + 8 * sel) * u;
        const float vis = d < -0.5f ? 0.62f : 1.0f;                 /* the stack above the row is dimmer */
        const float dimEdit = g_edit && i != c.cur ? 0.4f : 1.0f;
        const float ia = a * vis * dimEdit * (0.84f + 0.16f * sel) * (soon ? 0.6f : 1.0f);
        const float rowh = fs + 22 * u, ry = y - 11 * u;
        if (it.kind == K_HEADER) {   /* section title inside a category */
            const float hs = 20 * u; const float ha = a * vis * dimEdit * 0.8f;
            std::string up = upper(it.label);
            text(dl, g_font_reg, hs, ImVec2(ix, y + 10 * u), col(0.92f, 0.88f, 0.78f, ha), up.c_str(), ha * 0.6f);
            const float tw = text_size(g_font_reg, hs, up.c_str()).x;
            dl->AddLine(ImVec2(ix + tw + 16 * u, y + 10 * u + hs * 0.55f), ImVec2(ix + barw, y + 10 * u + hs * 0.55f), col(1, 1, 1, ha * 0.25f), 1.0f * u);
            continue;
        }
        const bool hov = !g_edit && mp.x > ix - 24 * u && mp.x < ix + barw && mp.y > ry && mp.y < ry + rowh;
        if (hov) g_mouse_item = i;
        if (sel > 0.02f)   /* the selection bar: fades in with the scroll, fixed width */
            dl->AddRectFilledMultiColor(ImVec2(ix - 24 * u, ry), ImVec2(ix + barw, ry + rowh),
                col(1, 0.96f, 0.86f, a * dimEdit * 0.16f * sel), col(1, 0.96f, 0.86f, a * dimEdit * 0.03f * sel),
                col(1, 0.96f, 0.86f, a * dimEdit * 0.03f * sel), col(1, 0.96f, 0.86f, a * dimEdit * 0.16f * sel));
        else if (hov)
            dl->AddRectFilled(ImVec2(ix - 24 * u, ry), ImVec2(ix + barw, ry + rowh), col(1, 1, 1, a * 0.05f), 0.0f);
        if (sel > 0.02f) {   /* the accent: white = changes right away, dark grey = takes effect at the next start (v217) */
            const float g = it.restart ? 0.22f : 1.0f;
            dl->AddRectFilled(ImVec2(ix - 24 * u, ry), ImVec2(ix - 19 * u, ry + rowh), col(g, g, g, a * dimEdit * (it.restart ? 0.95f : 0.85f) * sel));
        }
        text(dl, sel > 0.5f ? g_font_reg : g_font_light, fs, ImVec2(ix, y), col(1, 1, 1, ia), it.label.c_str(), ia * 0.85f);
        if (it.kind == K_SLIDER) {   /* track between the label and the number */
            const float tx0 = ix + 380 * u, tx1 = valx - 110 * u, ty = y + fs * 0.55f;
            const float f = (it.fv - it.fmin) / (it.fmax - it.fmin);
            const bool active = (g_adjust && i == c.cur) || g_drag_item == i;
            dl->AddLine(ImVec2(tx0, ty), ImVec2(tx1, ty), col(1, 1, 1, ia * 0.28f), 4 * u);
            dl->AddLine(ImVec2(tx0, ty), ImVec2(tx0 + (tx1 - tx0) * f, ty), col(1, 0.96f, 0.86f, ia * 0.9f), 4 * u);
            if (active) dl->AddCircleFilled(ImVec2(tx0 + (tx1 - tx0) * f, ty), 16 * u, col(1, 0.96f, 0.86f, ia * 0.2f), 24);
            { const float kv = ia / (a > 0.001f ? a : 1.0f);   /* v218: knob opaque (dimmed by colour, not see-through) */
              const float g = 0.55f + 0.45f * kv;
              dl->AddCircleFilled(ImVec2(tx0 + (tx1 - tx0) * f, ty), (active ? 10.0f : 8.0f) * u, col(g, g, g * 0.97f, a), 20); }
            if (!g_edit && mp.x > tx0 - 14 * u && mp.x < tx1 + 14 * u && mp.y > ry && mp.y < ry + rowh) {
                g_mouse_track = i; g_mouse_track_x0 = tx0; g_mouse_track_x1 = tx1; }
            char vb[32]; snprintf(vb, sizeof vb, it.ffmt, it.fv);
            if (it.ffmt[1] == '.' && it.ffmt[2] == '0' && it.fv == 82.0f && it.fmax == 150) snprintf(vb, sizeof vb, "82\xC2\xB0 (PS3)");
            const float vs = (24 + 4 * sel) * u; ImVec2 ts = text_size(g_font_light, vs, vb);
            text(dl, g_font_reg, vs, ImVec2(valx - ts.x, y + (fs - vs) * 0.55f), col(1, 0.97f, 0.9f, ia), vb, ia * 0.8f);
            continue;
        }
        std::string val;
        if (it.kind == K_CHOICE && !it.choices.empty()) val = it.choices[it.sel].label;
        else if (it.kind == K_BIND) val = bind_summary(it.act);
        else if (soon) val = "Coming soon";
        else if (it.kind == K_INFO && it.label == "Version") val = it.help.substr(0, it.help.find(' '));
        else if (it.kind == K_ACTION && it.label == "Quit game" && g_quit_armed && i == c.cur) val = "Press again to quit";
        else if (it.kind == K_ACTION && it.label == "Apply (Restart)") {
            if (g_rfom_restarting) val = "Restarting\xE2\x80\xA6";
            else if (g_quit_armed && i == c.cur) val = "Press again to restart";
            else if (restart_pending()) val = "Changes waiting";
        }
        if (!val.empty() && !(g_edit && i == c.cur)) {
            const float vs = (24 + 4 * sel) * u; ImVec2 ts = text_size(g_font_light, vs, val.c_str());
            text(dl, g_font_light, vs, ImVec2(valx - ts.x, y + (fs - vs) * 0.55f), col(0.96f, 0.93f, 0.85f, ia), val.c_str(), ia * 0.85f);
            if (it.restart && it.sel != it.start_sel) {   /* changed, waiting for a restart */
                const char* tag = "RESTART NEEDED"; const float tsz = 15 * u; ImVec2 tts = text_size(g_font_reg, tsz, tag);
                const float tx = valx - ts.x - tts.x - 26 * u, ty = y + (fs - tsz) * 0.5f;
                dl->AddRect(ImVec2(tx - 8 * u, ty - 4 * u), ImVec2(tx + tts.x + 8 * u, ty + tsz + 4 * u), col(1, 0.78f, 0.35f, ia * 0.8f), 4 * u, 0, 1.2f * u);
                text(dl, g_font_reg, tsz, ImVec2(tx, ty), col(1, 0.82f, 0.45f, ia), tag);
            }
        }
    }
    if (c.items.empty()) {   /* a category with nothing in it yet */
        const float fs = 28 * u;
        text(dl, g_font_light, fs, ImVec2(ix, iy0), col(1, 1, 1, a * 0.55f), "Coming soon", a * 0.5f);
    }

    /* option list while choosing a value: to the right of the bar, the
     * current pick level with the item */
    g_edit_alpha = approach(g_edit_alpha, g_edit ? 1.0f : 0.0f, dt, 18.0f);
    g_mouse_opt = -1;
    if (g_edit_alpha > 0.01f && !c.items.empty()) {
        const Item& it = c.items[c.cur];
        g_edit_anim = approach(g_edit_anim, (float)g_edit_sel, dt, 18.0f);
        const float ox = ix + barw + 50 * u, ow = 380 * u;
        const float ea = a * g_edit_alpha;
        /* v217: fades in from nothing over 300 px (the old panel started with a hard edge) */
        dl->AddRectFilledMultiColor(ImVec2(ox - 350 * u, 0), ImVec2(ox - 50 * u, H), col(0, 0, 0, 0), col(0, 0, 0, ea * 0.6f), col(0, 0, 0, ea * 0.6f), col(0, 0, 0, 0));
        dl->AddRectFilled(ImVec2(ox - 50 * u, 0), ImVec2(W, H), col(0, 0, 0, ea * 0.6f));
        const float ostep = 54 * u;
        for (int j = 0; j < (int)it.choices.size(); j++) {
            const float d = j - g_edit_anim, ad = fabsf(d);
            const float fs = (28 + 6 * (ad < 1.0f ? 1.0f - ad : 0.0f)) * u;
            const float y = iy0 + d * ostep + (38 * u - fs) * 0.5f;
            if (y < 30 * u || y > H - 170 * u || ad > 7.5f) continue;
            const float sel = ad < 1.0f ? 1.0f - ad : 0.0f;
            const float oa = ea * (0.78f + 0.22f * sel) * (ad > 5.0f ? (7.5f - ad) / 2.5f : 1.0f);
            const float ry = y - 10 * u, rh = fs + 20 * u;
            const bool hov = mp.x > ox - 24 * u && mp.x < ox + ow && mp.y > ry && mp.y < ry + rh;
            if (hov) g_mouse_opt = j;
            if (sel > 0.02f) dl->AddRectFilledMultiColor(ImVec2(ox - 24 * u, ry), ImVec2(ox + ow, ry + rh),
                col(1, 0.96f, 0.86f, ea * 0.18f * sel), col(1, 0.96f, 0.86f, ea * 0.04f * sel), col(1, 0.96f, 0.86f, ea * 0.04f * sel), col(1, 0.96f, 0.86f, ea * 0.18f * sel));
            else if (hov) dl->AddRectFilled(ImVec2(ox - 24 * u, ry), ImVec2(ox + ow, ry + rh), col(1, 1, 1, ea * 0.06f));
            if (it.kind == K_BIND) {
                char pre[16]; snprintf(pre, sizeof pre, "Key %d", j + 1);
                text(dl, g_font_reg, fs * 0.75f, ImVec2(ox + 10 * u, y + fs * 0.15f), col(0.95f, 0.9f, 0.78f, oa), pre, oa * 0.8f);
                const bool capt = g_capture && j == g_edit_sel;
                const float pulse = capt ? 0.55f + 0.45f * sinf((float)t * 6.0f) : 1.0f;
                const char* lab = capt ? "Press a key..." : it.choices[j].label.c_str();
                text(dl, g_font_reg, fs, ImVec2(ox + 110 * u, y), col(1, 1, 1, oa * pulse), lab, oa * 0.85f);
            } else
            text(dl, g_font_reg, fs, ImVec2(ox + 10 * u, y), col(1, 1, 1, oa), it.choices[j].label.c_str(), oa * 0.85f);
            if (j == it.sel && it.kind != K_BIND) dl->AddCircleFilled(ImVec2(ox - 8 * u, y + fs * 0.55f), 4.5f * u, col(1, 1, 1, oa), 12);   /* the current setting */
        }
    }

    /* help line and key hints at the bottom */
    {   const float fs = 24 * u;
        std::string hs = c.items.empty() ? c.name + " " + (c.name == "Skulls" ? "are" : "is") + " on the way." : c.items[c.cur].help;
        if (!g_bind_msg.empty() && t - g_bind_msg_t < 4.0) hs = g_bind_msg;
        if (!c.items.empty() && c.items[c.cur].label == "Apply (Restart)") {
            if (g_rfom_restarting) hs = "Restarting the game\xE2\x80\xA6";
            else if (g_quit_armed) hs = "You're in a mission: anything since your last checkpoint will be lost and the game starts again from the title screen. Press again to restart.";
            else if (in_mission()) hs = RESTART_HELP "  In a mission you'll be asked to confirm.";
        }
        const char* help = hs.c_str();
        dl->AddLine(ImVec2(80 * u, H - 136 * u), ImVec2(W - 80 * u, H - 136 * u), col(1, 1, 1, a * 0.12f), 1.0f * u);
        text(dl, g_font_light, fs, ImVec2(80 * u, H - 120 * u), col(1, 1, 1, a * 0.9f), help, a * 0.6f);
    }
    {   const bool bindedit = g_edit && !c.items.empty() && c.items[c.cur].kind == K_BIND;
        const std::string close_k = "Esc / " + g_menu_key_name + "  Close";
        const std::string h_slider = "A / D  Category      W / S  Item      Enter  Adjust with \xE2\x86\x90 \xE2\x86\x92 (or drag the slider)      " + close_k;
        const std::string h_main = "A / D  Category      W / S  Item      Enter  Choose      " + close_k;
        const char* hint = g_capture ? "Press the key or mouse button to use      Esc  Cancel"
                         : g_adjust ? "\xE2\x86\x90 \xE2\x86\x92  Adjust  (hold for faster)      Enter / Esc  Done"
                         : (!c.items.empty() && c.items[c.cur].kind == K_SLIDER && !g_edit) ? h_slider.c_str()
                         : bindedit ? "W / S  Pick      Enter  Change key      Del  Clear      Esc  Back"
                         : g_edit ? "W / S  Pick      Enter  Set      Esc  Cancel"
                                  : h_main.c_str();
        const float fs = 20 * u;
        text(dl, g_font_light, fs, ImVec2(80 * u, H - 72 * u), col(0.85f, 0.82f, 0.75f, a * 0.75f), hint, a * 0.5f); }

    /* v225c: apply prompt -- drawn like the rest of the menu (no box): the
     * category's own column, a title, two lines, and the answers as items with
     * the white selection bar. Everything else has faded out behind it. */
    g_mouse_prompt = -1;
    if (pa > 0.01f) {
        const float A = a0 * pa;
        const float slide = (1.0f - pa) * 24 * u;
        const float px = W * 0.24f - 46 * u, py = H * 0.30f + slide;
        /* v225d: Restarting -- the question and answers fade out, the title
         * cross-fades to "Restarting" with stepping dots, the gear turns */
        static float rs = 0.0f, rot_v = 0.0f;
        rs = approach(rs, g_prompt_restarting ? 1.0f : 0.0f, dt, 9.0f);
        rot_v = approach(rot_v, g_prompt_restarting ? 1.6f : 0.0f, dt, 3.0f);
        g_icon_rot += rot_v * dt;
        draw_icon(dl, IC_GEAR, ImVec2(px + 28 * u, py - 64 * u + 3 * u), 72 * u, col(0, 0, 0, A * 0.45f));
        draw_icon(dl, IC_GEAR, ImVec2(px + 26 * u, py - 64 * u), 72 * u, col(1, 1, 1, A));
        g_icon_rot = fmodf(g_icon_rot, 6.2831853f);
        const float qa = A * (1.0f - rs), ra = A * rs;
        if (qa > 0.004f) text(dl, g_font_light, 54 * u, ImVec2(px, py), col(1, 1, 1, qa), "Apply changes?", qa * 0.6f);
        if (ra > 0.004f) {
            text(dl, g_font_light, 54 * u, ImVec2(px, py + (1.0f - rs) * 14 * u), col(1, 1, 1, ra), "Restarting", ra * 0.6f);
            const float dx = px + text_size(g_font_light, 54 * u, "Restarting").x;
            const float ph = (float)fmod(t * 1.6, 1.0) * 4.0f;   /* dots appear one by one, then clear */
            for (int d = 0; d < 3; d++) {
                const float da = ra * fminf(1.0f, fmaxf(0.0f, ph - d)) * (ph < 3.6f ? 1.0f : (4.0f - ph) / 0.4f);
                if (da > 0.004f) text(dl, g_font_light, 54 * u, ImVec2(dx + d * 15 * u, py + (1.0f - rs) * 14 * u), col(1, 1, 1, da), ".", da * 0.6f);
            }
            dl->AddText(g_font_light, 26 * u, ImVec2(px, py + 86 * u), col(0.96f, 0.93f, 0.85f, ra * 0.85f), "Hang on, the game will be right back with your new settings.");
        }
        const std::string nm = restart_names();
        const bool many = nm.find(" and ") != std::string::npos || nm.find(", ") != std::string::npos;
        const std::string m1 = nm + (many ? " only take effect after a restart." : " only takes effect after a restart.");
        const std::string m2 = in_mission() ? "You're in a mission: restarting loses anything since your last checkpoint and starts again from the title screen."
                                            : "Restart now to see them, or keep them for the next time you start the game.";
        const float wrap = 860 * u;
        dl->AddText(g_font_light, 26 * u, ImVec2(px + 1.5f * u, py + 86 * u + 1.5f * u), col(0, 0, 0, qa * 0.5f), m1.c_str(), nullptr, wrap);
        dl->AddText(g_font_light, 26 * u, ImVec2(px, py + 86 * u), col(0.96f, 0.93f, 0.85f, qa * 0.92f), m1.c_str(), nullptr, wrap);
        const float m2y = py + 86 * u + g_font_light->CalcTextSizeA(26 * u, FLT_MAX, wrap, m1.c_str()).y + 10 * u;
        dl->AddText(g_font_light, 22 * u, ImVec2(px, m2y), col(in_mission() ? 1.0f : 0.85f, in_mission() ? 0.82f : 0.82f, in_mission() ? 0.45f : 0.75f, qa * 0.85f), m2.c_str(), nullptr, wrap);
        const float oy = m2y + g_font_light->CalcTextSizeA(22 * u, FLT_MAX, wrap, m2.c_str()).y + 56 * u;
        const char* bl[2] = { "Yes (Restart)", "No" };
        const char* bh[2] = { "Restart the game now.", "Close the menu; the changes apply next time." };
        static float sa[2] = { 1, 0 };
        const ImVec2 mp2 = ImGui::GetIO().MousePos;
        const float barw = 560 * u;
        for (int i = 0; i < 2; i++) {
            sa[i] = approach(sa[i], g_prompt_sel == i ? 1.0f : 0.0f, dt, 16.0f);
            const float sel = sa[i];
            const float fs = (30 + 8 * sel) * u, rowh = fs + 22 * u;
            const float y = oy + i * 78 * u, ry = y - 11 * u;
            if (g_prompt && mp2.x >= px - 24 * u && mp2.x <= px + barw && mp2.y >= ry && mp2.y <= ry + rowh) g_mouse_prompt = i;
            if (sel > 0.01f) {
                dl->AddRectFilled(ImVec2(px - 24 * u, ry), ImVec2(px + barw, ry + rowh), col(1, 1, 1, qa * 0.05f * sel));
                dl->AddRectFilled(ImVec2(px - 24 * u, ry), ImVec2(px - 19 * u, ry + rowh), col(1, 1, 1, qa * 0.85f * sel));
            }
            const float ia = qa * (0.62f + 0.38f * sel);
            text(dl, sel > 0.5f ? g_font_reg : g_font_light, fs, ImVec2(px, y), col(1, 1, 1, ia), bl[i], ia * 0.85f);
        }
        /* help + hints where the menu's own sit */
        const float hfs = 24 * u;
        dl->AddLine(ImVec2(80 * u, H - 136 * u), ImVec2(W - 80 * u, H - 136 * u), col(1, 1, 1, A * 0.12f), 1.0f * u);
        text(dl, g_font_light, hfs, ImVec2(80 * u, H - 120 * u), col(1, 1, 1, qa * 0.9f), bh[g_prompt_sel], qa * 0.6f);
        text(dl, g_font_light, 20 * u, ImVec2(80 * u, H - 72 * u), col(0.85f, 0.82f, 0.75f, qa * 0.75f),
             "W / S  Pick      Enter  Choose      Esc  Back to the menu", qa * 0.5f);
        if (ra > 0.004f) text(dl, g_font_light, hfs, ImVec2(80 * u, H - 120 * u), col(1, 1, 1, ra * 0.9f), "Restarting the game\xE2\x80\xA6", ra * 0.6f);
    }
}

/* ---------------------------------------------------------------- frame */
void overlay_present(void* cmdlist, D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned w, unsigned h)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_OVERLAY"); en = e ? atoi(e) : 1; }
    if (!en || !w || !h) return;
    HWND hw = (HWND)rsx_d3d12_hwnd();
    const double t = now_s();
    float dt = g_last_t > 0 ? (float)(t - g_last_t) : 0.016f; g_last_t = t;
    if (dt > 0.1f) dt = 0.1f;
    if (!g_ready) {
        /* first F1 creates everything; nothing is built while it's never used */
        const bool f1 = GetForegroundWindow() == hw && menu_key_down();
        XINPUT_STATE xs = {}; const bool chord = XInputGetState(0, &xs) == ERROR_SUCCESS &&
            (xs.Gamepad.wButtons & XINPUT_GAMEPAD_BACK) && (xs.Gamepad.wButtons & XINPUT_GAMEPAD_START);
        if (!f1 && !chord) return;
        if (!init_once()) return;
    }
    poll_input(hw, (float)w, (float)h);
    if (g_pending_give) {
        XINPUT_STATE xs = {}; const WORD xb = XInputGetState(0, &xs) == ERROR_SUCCESS ? xs.Gamepad.wButtons : 0;
        const bool held = k(VK_ESCAPE) || k(VK_BACK) || k(VK_RETURN) || k(VK_SPACE) || menu_key_down() || k(VK_LBUTTON) || k(VK_RBUTTON) ||
                          (xb & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START));
        if (!held) { give_back(); g_pending_give = false; }
    }
    g_alpha = approach(g_alpha, g_open ? 1.0f : 0.0f, dt, g_open ? 9.0f : 12.0f);
    if (!g_open && g_alpha < 0.01f) { g_alpha = 0.0f; return; }
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DeltaTime = dt > 0.0001f ? dt : 0.0001f;
    POINT mp; GetCursorPos(&mp); ScreenToClient(hw, &mp);
    io.MousePos = ImVec2((float)mp.x, (float)mp.y);
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    draw((float)w, (float)h, dt, t);
    ImGui::Render();
    ID3D12GraphicsCommandList* cl = (ID3D12GraphicsCommandList*)cmdlist;
    cl->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ID3D12DescriptorHeap* heaps[] = { g_heap };
    cl->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cl);
}

struct Reg { Reg() { g_rsx_overlay_fn = &overlay_present; } } s_reg;

} /* namespace */
