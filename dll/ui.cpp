// In-game replay panel: Dear ImGui drawn into the game's own frames.
// The game's swapchain Present/ResizeBuffers are taken over through the vtable of a throwaway
// swapchain of the same class (works with or without ReShade in front of DXGI).
// Mouse clicks over the panel are kept from the game; movement passes so its cursor keeps moving.
#include <algorithm>
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <shellapi.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "goh_replay.h"
#include "camo.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);


static IDXGISwapChain *g_sc;            // the game's swapchain, once seen
static ID3D11Device *g_dev;
static ID3D11DeviceContext *g_ctx;
static ID3D11RenderTargetView *g_rtv;
static HWND g_hwnd;
static WNDPROC g_wndproc;
static volatile bool g_ready;
static volatile bool g_visible = true;  // Shift+F8
static volatile bool g_charts;          // match charts window: Shift+F9, the panel button, or the results page
static volatile bool g_music_win;       // music window: Shift+F10
static volatile bool g_soap_win;        // soap clips window: Shift+F5
#ifdef COMPETITIVE_ONLY
static volatile bool g_balance_win = true;   // the test build opens with its switch on screen
#else
static volatile bool g_balance_win;     // balance switch: Shift+F7
#endif
static volatile bool g_online_win;      // who is online with the mod: Shift+F6
static volatile bool g_doc_win;         // the doctrine constructor (the balance window's button)
static bool doc_shown();
static bool g_chat_tab;                 // the lobby's chat panel shows a tab of ours (lobby_chat_tab)
static bool g_lobby_list;               // ... and it is LOBBY LIST, not GLOBAL CHAT
static bool g_card_open;                // a player's card is on screen
static char g_card_id[18], g_card_name[64];
static void card_open(const char *id, const char *name) {
    snprintf(g_card_id, sizeof g_card_id, "%s", id);
    snprintf(g_card_name, sizeof g_card_name, "%s", name);
    g_card_open = true;
}
static float g_integrity_top;           // where the version box starts on the screen (pixels): the "about" window sits above
static bool about_shown();
static bool g_integrity_click;          // the version box has a button this frame (an update): the mouse over it is ours
static volatile bool g_chat_drawn;      // the global chat was drawn this frame: mouse and keyboard over it are ours
static volatile bool g_pvp_drawn;       // the PVP block over the game list was drawn this frame: the mouse over it is ours
static ImFont *g_game_font;             // the game's anka 15 (the game list's rows), loaded from interface.pak
static ImFont *g_game_font_small;       // anka 12: MMR under the names in the lobby
ImFont *ui_game_font() { return g_game_font; }
static ImFont *g_title_font;             // anka 18: window titles (the skin's gc_hint title)
static ImFont *g_button_font;            // pobeda 21: the skin's buttons (HOST GAME, JOIN...)
ImFont *ui_title_font() { return g_title_font ? g_title_font : g_game_font; }
ImFont *ui_button_font() { return g_button_font ? g_button_font : g_game_font; }

// A button as the game's menus draw theirs (main_menu_dark_skin, button / button_main): the label in pobeda, light
// grey, gold under the mouse, a dark band behind it with a hairline above and below. Labels are given in capitals.
bool ui_goh_button(const char *label, ImVec2 size) {
    ImFont *f = ui_button_font();
    if (f) ImGui::PushFont(f);
    ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    float pad = ImGui::GetFontSize() * 0.9f;
    if (size.x <= 0) size.x = ts.x + pad * 2;
    if (size.y <= 0) size.y = ts.y + 12;
    ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    bool hit = ImGui::InvisibleButton(label, size);
    bool hot = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (!GImGuiSkin.Button || !GImGuiSkin.Button(dl, a, b, hot, down)) {
        dl->AddRectFilled(a, b, hot ? IM_COL32(32, 28, 24, 215) : IM_COL32(0, 0, 0, 150));
        dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, a.y), IM_COL32(110, 104, 94, hot ? 200 : 110));
        dl->AddLine(ImVec2(a.x, b.y - 1), ImVec2(b.x, b.y - 1), IM_COL32(110, 104, 94, hot ? 200 : 110));
    }
    ImU32 col = down ? IM_COL32(216, 164, 104, 255) : hot ? IM_COL32(178, 135, 84, 255) : IM_COL32(216, 216, 216, 255);
    ImVec2 at(floorf(a.x + (size.x - ts.x) / 2 + 0.5f), floorf(a.y + (size.y - ts.y) / 2 + 0.5f));
    const char *end = ImGui::FindRenderedTextEnd(label);
    dl->AddText(ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 200), label, end);     // the skin's e(shadow)
    dl->AddText(at, col, label, end);
    if (f) ImGui::PopFont();
    return hit;
}   // for the rows set in the game's pages elsewhere
static bool g_failed;

static const float SPEEDS[] = {0.25f, 0.5f, 1, 2, 4, 8, 16};
static const char *SPEED_LABELS[] = {"\xC2\xBC\xC3\x97", "\xC2\xBD\xC3\x97", "1\xC3\x97", "2\xC3\x97", "4\xC3\x97", "8\xC3\x97", "16\xC3\x97"};
static const ImU32 ACCENT = IM_COL32(217, 164, 65, 255);
static const bool SHOW_PREPARE = false;  // "prepare the whole replay": off and its button hidden for now (2026-11-02)

#ifdef COMPETITIVE_ONLY
static bool panel_shown() { return false; }
static bool charts_shown() { return false; }
static bool music_shown() { return false; }
static bool prep_shown() { return false; }
#else
static bool panel_shown() {
    return g_visible && (g_ctl.state == ST_REPLAY || g_ctl.state == ST_SEEKING || g_ctl.state == ST_REWIND) && !pvp_game_menu();
}

// never in a battle being played: the charts show every player's points and army, the enemy's too
static bool charts_shown() { return g_charts && g_ms.n > 1 && !g_live_match; }
static bool music_shown() { return g_music_win; }
static bool prep_shown() { return g_ctl.preparing && g_ctl.state != ST_IDLE; }
#endif
static bool balance_shown() { return g_balance_win; }
static bool online_shown() { return g_online_win; }
#ifdef GOH_DOOM
// Shift+F3: the original Doom (dll/doom.c), a personal build only
extern "C" int doom_toggle(void), doom_shown(void), doom_running(void), doom_frame(uint32_t *out, LONG *seq);
extern "C" const char *doom_message(void);
extern "C" void doom_key(int pressed, unsigned vk);
extern "C" void doom_mouse(int dx, int buttons);
static const int DOOM_W = 640, DOOM_H = 400;
static ID3D11Texture2D *g_doom_tex;
static ID3D11ShaderResourceView *g_doom_srv;
static void doom_window() {
    static uint32_t px[DOOM_W * DOOM_H];
    static LONG seq = -1;
    if (g_dev && !g_doom_tex) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = DOOM_W; td.Height = DOOM_H; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8X8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (SUCCEEDED(g_dev->CreateTexture2D(&td, nullptr, &g_doom_tex))) g_dev->CreateShaderResourceView(g_doom_tex, nullptr, &g_doom_srv);
    }
    if (g_doom_tex && doom_frame(px, &seq)) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g_ctx->Map(g_doom_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            for (int y = 0; y < DOOM_H; y++) memcpy((uint8_t *)m.pData + y * m.RowPitch, px + y * DOOM_W, DOOM_W * 4);
            g_ctx->Unmap(g_doom_tex, 0);
        }
    }
    ImGuiIO &io = ImGui::GetIO();
    // the mouse turns: the cursor is kept in the window's middle and its moves go to Doom
    static bool held;
    if (doom_running() && GetForegroundWindow() == g_hwnd) {
        RECT rc;
        GetClientRect(g_hwnd, &rc);
        POINT mid = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2}, at;
        ClientToScreen(g_hwnd, &mid);
        GetCursorPos(&at);
        int buttons = ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? 1 : 0) | ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) ? 2 : 0) |
                      ((GetAsyncKeyState(VK_MBUTTON) & 0x8000) ? 4 : 0);
        doom_mouse(held ? at.x - mid.x : 0, buttons);
        SetCursorPos(mid.x, mid.y);
        held = true;
    } else held = false;
    // Doom's 320x200 was shown on 4:3 screens: the picture is stretched to 4:3, as it was meant to be seen
    float h = io.DisplaySize.y * 0.72f, w = h * 4.f / 3.f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##doom", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    if (doom_running() && g_doom_srv) {
        ImGui::Image((ImTextureID)g_doom_srv, ImVec2(w, h));
        ImGui::Dummy(ImVec2(0, 4));
        ImGui::Indent(10);
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(230, 220, 200, 255));
        ImGui::TextUnformatted(TR("WASD — ходить и стрейф     мышь или стрелки — поворот     ЛКМ или Ctrl — огонь     ПКМ, E или пробел — открыть дверь",
                                  "WASD — walk and strafe     mouse or arrows — turn     left button or Ctrl — fire     right button, E or Space — open"));
        ImGui::TextUnformatted(TR("Shift — бег     1–7 — оружие     Tab — карта     Esc — меню Doom (новая игра, сохранить, выход)     Shift+F3 — закрыть / пауза",
                                  "Shift — run     1–7 — weapons     Tab — map     Esc — Doom's menu (new game, save, quit)     Shift+F3 — close / pause"));
        ImGui::PopStyleColor();
        ImGui::Unindent(10);
    } else {
        ImGui::Dummy(ImVec2(w, 40));
        ImGui::Indent(20);
        ImGui::TextWrapped("%s", doom_message());
        ImGui::Unindent(20);
        ImGui::Dummy(ImVec2(w, 20));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}
#else
static int doom_shown(void) { return 0; }
#endif
// asked once, outside battles: may we show this player in the online list
// the Steam sign-in window (login_window)
static bool g_login_win = true;         // this session: "Позже" puts it away
static bool g_login_opened;             // the sign-in page was opened once (the overlay or a browser)

static bool login_shown() {
    return g_login_win && g_online_consent == 1 && (g_steam_verified == 0 || g_steam_verified == 2 || g_login_opened) &&
           !g_live_match && g_ctl.state == ST_IDLE && (g_login_opened || online_remind());
}
static bool consent_shown() { return g_online_consent == -1 && !g_live_match && g_ctl.state == ST_IDLE; }

static bool raw_mouse_button(LPARAM l) {
    RAWINPUT ri;
    UINT size = sizeof ri;
    if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return false;
    return ri.header.dwType == RIM_TYPEMOUSE && (ri.data.mouse.usButtonFlags != 0);
}

static bool raw_left_down(LPARAM l) {
    RAWINPUT ri;
    UINT size = sizeof ri;
    if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return false;
    return ri.header.dwType == RIM_TYPEMOUSE && (ri.data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN);
}

static bool raw_keyboard(LPARAM l) {
    RAWINPUTHEADER hd;
    UINT size = sizeof hd;
    return GetRawInputData((HRAWINPUT)l, RID_HEADER, &hd, &size, sizeof hd) != (UINT)-1 && hd.dwType == RIM_TYPEKEYBOARD;
}

// Shift+F6 / F7 / F8 / F9 / F10, read once per frame: F10 is a system key (WM_SYSKEYDOWN) and the game may take
// the keyboard through raw input, so window messages cannot be relied on
static void hotkeys() {
    static const int KEYS[5] = {VK_F8, VK_F9, VK_F10, VK_F7, VK_F6};
    static bool was[5];
    bool fg = GetForegroundWindow() == g_hwnd, shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    for (int i = 0; i < 5; i++) {            // with Shift: the F keys alone stay the game's (and other mods')
        bool down = fg && shift && (GetAsyncKeyState(KEYS[i]) & 0x8000);
        if (down && !was[i]) {
            if (i == 0) g_visible = !g_visible;
            else if (i == 1) g_charts = !g_charts;
            else if (i == 2) g_music_win = !g_music_win;
            else if (i == 3) g_balance_win = !g_balance_win;
            else g_online_win = !g_online_win;
        }
        was[i] = down;
    }
#ifndef COMPETITIVE_ONLY
    static bool soap_was;                    // Shift+F5: soap clips
    bool soap_down = fg && shift && (GetAsyncKeyState(VK_F5) & 0x8000);
    if (soap_down && !soap_was) g_soap_win = !g_soap_win;
    soap_was = soap_down;
#endif
#ifdef GOH_DOOM
    static bool doom_was;                    // Shift+F3: Doom
    bool doom_down = fg && shift && (GetAsyncKeyState(VK_F3) & 0x8000);
    if (doom_down && !doom_was) doom_toggle();
    doom_was = doom_down;
#endif
    static bool census_was;                  // Ctrl+F12: memory census (census.c)
    bool census = fg && (GetAsyncKeyState(VK_F12) & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000);
    if (census && !census_was) census_run("Ctrl+F12", g_census_game, g_census_page);
    census_was = census;
}

// Whose a click is, by where the mouse is at that moment: ImGui's own answer is from the last frame, and a quick move and click
// went through to the game or was lost. The windows as the last frame left them; a popup open or a drag under way take every click.
struct HitBox { float x0, y0, x1, y1; };
static HitBox g_hit[64];
static int g_hit_n;
static bool g_hit_all;
static SRWLOCK g_hit_lock = SRWLOCK_INIT;
static void hit_boxes() {
    ImGuiContext &g = *GImGui;
    AcquireSRWLockExclusive(&g_hit_lock);
    g_hit_n = 0;
    g_hit_all = g.OpenPopupStack.Size > 0 || g.ActiveId != 0;
    for (ImGuiWindow *win : g.Windows) {
        if (!win->Active || win->Hidden || win->IsFallbackWindow || (win->Flags & (ImGuiWindowFlags_NoMouseInputs | ImGuiWindowFlags_ChildWindow)) || g_hit_n == 64) continue;
        g_hit[g_hit_n++] = {win->Pos.x, win->Pos.y, win->Pos.x + win->Size.x, win->Pos.y + win->Size.y};
    }
    ReleaseSRWLockExclusive(&g_hit_lock);
}
static bool mouse_is_ours(HWND h) {
    POINT p;
    if (!GetCursorPos(&p) || !ScreenToClient(h, &p)) return ImGui::GetIO().WantCaptureMouse;
    AcquireSRWLockShared(&g_hit_lock);
    bool ours = g_hit_all;
    for (int i = 0; i < g_hit_n && !ours; i++) ours = p.x >= g_hit[i].x0 && p.x < g_hit[i].x1 && p.y >= g_hit[i].y0 && p.y < g_hit[i].y1;
    ReleaseSRWLockShared(&g_hit_lock);
    return ours;
}

// The right button is the game's, as it comes: a drag lays the men out from the very point of the press, and a press held still and
// then dragged is a drag too, so nothing can tell a click before the button comes up.
// Auto-run, a test: one click is two. The game runs a squad on a double click, so a click that did not move is followed by ours, marked.
#define PRESS_MARK 0x474f4850
#define PRESS_MOVE_PX 5
static volatile long g_watch, g_double_due;
static POINT g_watch_pos;
static volatile bool g_autorun;
static void send_right(DWORD flag) {
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flag;
    in.mi.dwExtraInfo = PRESS_MARK;
    SendInput(1, &in, sizeof in);
}
static void press_down(HWND h) {
    if (g_watch || g_double_due || !g_autorun || !pathing_press_order() || mouse_is_ours(h)) return;
    GetCursorPos(&g_watch_pos);
    g_watch = 1;
}
static void press_up() {
    if (!g_watch) return;                              // the same button by the other way in
    g_watch = 0;
    POINT now;
    GetCursorPos(&now);
    if (abs(now.x - g_watch_pos.x) < PRESS_MOVE_PX && abs(now.y - g_watch_pos.y) < PRESS_MOVE_PX) g_double_due = 2;
}
static void press_frame() {
    if (g_double_due) send_right(--g_double_due ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP);
}
// only looks: everything goes on to the game
static void press_watch(HWND h, UINT m, LPARAM l) {
    if (m == WM_RBUTTONDOWN || m == WM_RBUTTONUP) {
        if ((long)GetMessageExtraInfo() == PRESS_MARK) return;
        if (m == WM_RBUTTONDOWN) press_down(h);
        else press_up();
        return;
    }
    RAWINPUT ri;
    UINT size = sizeof ri;
    if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1 || ri.header.dwType != RIM_TYPEMOUSE) return;
    if (ri.data.mouse.ulExtraInformation == PRESS_MARK) return;
    USHORT flags = ri.data.mouse.usButtonFlags;
    if (flags & RI_MOUSE_RIGHT_BUTTON_DOWN) press_down(h);
    if (flags & RI_MOUSE_RIGHT_BUTTON_UP) press_up();
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_RBUTTONDOWN || m == WM_RBUTTONUP || m == WM_INPUT) press_watch(h, m, l);
    if (farshoot_blocks()) {             // past the gun's range through the sight: the shot does not reach the game
        if (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) return 0;
        if (m == WM_INPUT && raw_left_down(l)) return DefWindowProcW(h, m, w, l);
    }
#ifdef GOH_DOOM
    if (g_ready && doom_shown()) {
        bool shift_f3 = (m == WM_KEYDOWN || m == WM_KEYUP) && w == VK_F3 && (GetKeyState(VK_SHIFT) & 0x8000);
        if (!shift_f3 && (m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP)) {
            if (!(m == WM_KEYDOWN || m == WM_SYSKEYDOWN) || !(l & (1 << 30))) doom_key(m == WM_KEYDOWN || m == WM_SYSKEYDOWN, (unsigned)w);
            return 0;
        }
        if (m == WM_CHAR || m == WM_SYSCHAR) return 0;
        if (m == WM_INPUT && raw_keyboard(l)) return DefWindowProcW(h, m, w, l);
        // the mouse is Doom's too (doom_window reads it): no clicks, scrolls or moves for the game
        if (doom_running()) {
            if ((m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || m == WM_MOUSEHWHEEL) return 0;
            if (m == WM_INPUT) return DefWindowProcW(h, m, w, l);
        }
    }
#endif
    if (g_ready) {
        if (panel_shown() || charts_shown() || music_shown() || prep_shown() || balance_shown() || doc_shown() || online_shown() ||
            consent_shown() || login_shown() || about_shown() || g_integrity_click || g_pvp_drawn || g_chat_drawn || camo_shown() || g_card_open || doom_shown() || g_soap_win) {
            ImGui_ImplWin32_WndProcHandler(h, m, w, l);
            // typing into our chat line: the keys are not the game's
            if (ImGui::GetIO().WantTextInput && ((m >= WM_KEYFIRST && m <= WM_KEYLAST) || (m == WM_INPUT && raw_keyboard(l))))
                return m == WM_INPUT ? DefWindowProcW(h, m, w, l) : 0;
            bool button = (m >= WM_LBUTTONDOWN && m <= WM_MOUSELAST && m != WM_MOUSEMOVE), raw = m == WM_INPUT && raw_mouse_button(l);
            if ((button || raw) && mouse_is_ours(h)) return button ? 0 : DefWindowProcW(h, m, w, l);
        }
    }
    return CallWindowProcW(g_wndproc, h, m, w, l);
}

static void fmt_time(char *out, size_t n, int s) {
    if (s < 0) s = 0;
    snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

static void panel() {
    const Ctl &c = g_ctl;
    ImGuiIO &io = ImGui::GetIO();
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 110 * k), ImGuiCond_FirstUseEver, ImVec2(0.5f, 1));
    ImGui::SetNextWindowSize(ImVec2(660 * k, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.88f);
    ImGui::Begin("##goh_replay", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings);
    if (c.state == ST_REWIND) {         // the replay is being reloaded: nothing to control yet
        ImGui::TextDisabled("%s", c.msg);
        ImGui::End();
        return;
    }

    if (ImGui::Button(c.paused ? TR("Пуск", "Play") : TR("Пауза", "Pause"), ImVec2(70 * k, 0)))
        rc_send(CMD_PAUSE, c.paused ? 0 : 1);
    for (int i = 0; i < (int)(sizeof SPEEDS / sizeof SPEEDS[0]); i++) {
        ImGui::SameLine(0, i ? 2 * k : 10 * k);
        bool cur = c.state == ST_REPLAY && c.speed == SPEEDS[i];
        if (cur) ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
        if (ImGui::Button(SPEED_LABELS[i])) rc_send(CMD_SPEED, SPEEDS[i]);
        if (cur) ImGui::PopStyleColor();
    }
    ImGui::SameLine(0, 10 * k);
    if (ImGui::Button(TR("+30с", "+30s"))) rc_send(CMD_SEEK, c.game_ms + 30000.0);
    ImGui::SameLine(0, 2 * k);
    if (ImGui::Button(TR("+2м", "+2m"))) rc_send(CMD_SEEK, c.game_ms + 120000.0);
    if (c.snap_state == 2) {             // snapshots: the whole replay can be made instant
        ImGui::SameLine(0, 10 * k);
        if (c.preparing) {
            if (ImGui::Button(TR("Стоп", "Stop"))) rc_send(CMD_PREPARE, 0);
        } else if (SHOW_PREPARE && (!c.duration_s || c.snap_to_ms < c.duration_s * 1000 - 30000)) {   // hidden for now
            if (ImGui::Button(TR("Подготовить", "Prepare"))) rc_send(CMD_PREPARE, 1);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", TR("Прогнать реплей до конца на максимальной скорости и вернуться сюда.\n"
                                         "После этого любая точка шкалы открывается сразу.",
                                         "Run the replay to its end at full speed and come back here.\n"
                                         "After that any point of the bar opens at once."));
        }
    }
    if (c.has_pov) {                    // our own camera was recorded for this game
        ImGui::SameLine(0, 10 * k);
        if (c.pov) ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
        if (ImGui::Button(TR("Вид игрока (работает только для вашего игрока)", "Player view (your own player only)"))) rc_send(CMD_POV, c.pov ? 0 : 1);
        if (c.pov) ImGui::PopStyleColor();
    }
    char now[16], total[16];
    fmt_time(now, sizeof now, c.game_ms / 1000);
    if (c.duration_s) fmt_time(total, sizeof total, c.duration_s); else strcpy(total, "--:--");
    ImGui::SameLine(0, 12 * k);
    ImGui::Text("%s / %s", now, total);

    // progress bar; a click seeks there
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = 12 * k;
    ImGui::InvisibleButton("##bar", ImVec2(w, h));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(58, 61, 64, 255), 3 * k);
    if (c.duration_s) {
        float f = c.game_ms / (c.duration_s * 1000.f);
        f = f < 0 ? 0 : f > 1 ? 1 : f;
        dl->AddRectFilled(p0, ImVec2(p0.x + w * f, p0.y + h), ACCENT, 3 * k);
        if (c.state == ST_SEEKING) {
            float t = c.seek_target_ms / (c.duration_s * 1000.f);
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            dl->AddLine(ImVec2(p0.x + w * t, p0.y), ImVec2(p0.x + w * t, p0.y + h), IM_COL32_WHITE, 2 * k);
        }
        if (ImGui::IsItemHovered()) {
            // where a click lands: inside the prepared stretch, the snapshot at or before the spot
            float x = (io.MousePos.x - p0.x) / w;
            int at = (int)(x * c.duration_s * 1000.0), snap = c.snap_state == 2 ? snap_best(at) : -1;
            char a[16], b[16];
            fmt_time(a, sizeof a, at / 1000);
            if (snap >= 0 && at < c.snap_to_ms + SNAP_EVERY_MS && !(snap <= c.game_ms && c.game_ms < at)) {
                fmt_time(b, sizeof b, snap / 1000);
                ImGui::SetTooltip(TR("%s → %s, сразу", "%s → %s, instantly"), a, b);
            } else {
                ImGui::SetTooltip("%s", a);
            }
        }
        if (ImGui::IsItemClicked()) {
            float x = (io.MousePos.x - p0.x) / w;
            rc_send(CMD_SEEK, x * c.duration_s * 1000.0);
        }
        // under the bar: the stretch covered by snapshots, where a click jumps at once
        if (c.snap_state == 2 && c.snap_from_ms >= 0) {
            float a = c.snap_from_ms / (c.duration_s * 1000.f), b = (c.snap_to_ms + SNAP_EVERY_MS) / (c.duration_s * 1000.f);
            a = a < 0 ? 0 : a > 1 ? 1 : a;
            b = b < a ? a : b > 1 ? 1 : b;
            dl->AddRectFilled(ImVec2(p0.x + w * a, p0.y + h + 2 * k), ImVec2(p0.x + w * b, p0.y + h + 5 * k), IM_COL32(90, 175, 120, 255), 1.5f * k);
        }
        ImGui::Dummy(ImVec2(w, 4 * k));
    }

    const char *name = strrchr(c.path, '/');
    name = name ? name + 1 : c.path;
    if (c.state == ST_SEEKING) {
        char t[16];
        fmt_time(t, sizeof t, c.seek_target_ms / 1000);
        int span = c.seek_target_ms - c.seek_from_ms, done = c.game_ms - c.seek_from_ms;
        int pct = span > 0 ? (int)((int64_t)done * 100 / span) : 0;
        pct = pct < 0 ? 0 : pct > 99 ? 99 : pct;
        if (c.preparing) {
            char at[16];
            fmt_time(at, sizeof at, c.game_ms / 1000);
            if (c.duration_s && c.rate >= 1) {
                int left = (int)((c.duration_s * 1000.f - c.game_ms) / 1000.f / c.rate / 60.f + 0.99f);
                ImGui::TextDisabled(TR("Готовлю перемотку: %s, %d%% · ×%.0f · ещё ~%d мин", "Preparing jumps: %s, %d%% · ×%.0f · ~%d min left"), at,
                                    (int)((int64_t)c.game_ms * 100 / (c.duration_s * 1000)), c.rate, left < 1 ? 1 : left);
            } else {
                ImGui::TextDisabled(TR("Готовлю перемотку: %s · ×%.0f", "Preparing jumps: %s · ×%.0f"), at, c.rate);
            }
        } else if (c.rate >= 1) {
            int left = (int)((c.seek_target_ms - c.game_ms) / 1000.f / c.rate + 0.5f);
            ImGui::TextDisabled(TR("Перематываю к %s… %d%% · ×%.0f · ещё ~%d с", "Seeking to %s… %d%% · ×%.0f · ~%d s left"), t, pct, c.rate, left < 0 ? 0 : left);
        } else {
            ImGui::TextDisabled(TR("Перематываю к %s… %d%%", "Seeking to %s… %d%%"), t, pct);
        }
    } else if (c.msg[0]) {
        ImGui::TextDisabled("%s", c.msg);
    } else {
        ImGui::TextDisabled("%s \xC2\xB7 %s", name, c.paused ? TR("пауза", "paused") : "");
        if (!c.paused) { ImGui::SameLine(0, 0); ImGui::TextDisabled("%g\xC3\x97", c.speed); }
        if (c.snap_state == 1) {
            ImGui::SameLine(0, 10 * k);
            ImGui::TextDisabled("%s", TR("· готовлю мгновенную перемотку…", "· preparing instant jumps…"));
        } else if (c.snap_state == 2 && c.snap_from_ms >= 0) {
            char a[16], b[16];
            fmt_time(a, sizeof a, c.snap_from_ms / 1000);
            fmt_time(b, sizeof b, c.snap_to_ms / 1000);
            ImGui::SameLine(0, 10 * k);
            ImGui::TextDisabled(TR("· мгновенно %s–%s, %d МБ", "· instant %s–%s, %d MB"), a, b, c.snap_mb);
        } else if (c.snap_state == 3) {
            ImGui::SameLine(0, 10 * k);
            ImGui::TextDisabled("%s", TR("· мало памяти: перемотка назад выключена", "· low memory: instant jumps are off"));
        }
    }
    if (c.snap_state) {
        const bool on = c.snap_state != 4;
        ImGui::SameLine(ImGui::GetWindowWidth() - 500 * k);
        if (ImGui::SmallButton(on ? TR("Перемотка: вкл", "Rewind: on") : TR("Перемотка: выкл", "Rewind: off"))) rewind_setting(!on);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Мгновенная перемотка назад. Выключи, если реплей лагает", "Instant jumps back. Turn it off if a replay stutters"));
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - 345 * k);
    if (ImGui::SmallButton(TR("Музыка (Shift+F10)", "Music (Shift+F10)"))) g_music_win = !g_music_win;
    ImGui::SameLine(ImGui::GetWindowWidth() - 230 * k);
    if (ImGui::SmallButton(TR("Графики (Shift+F9)", "Charts (Shift+F9)"))) g_charts = !g_charts;
    if (g_ms.n <= 1 && ImGui::IsItemHovered())      // they start over with the replay: the button stays, the window comes with the data
        ImGui::SetTooltip("%s", TR("Данные появятся, когда реплей дойдёт до первых покупок", "The data comes once the replay reaches the first purchases"));
    ImGui::SameLine(ImGui::GetWindowWidth() - 120 * k);
    ImGui::TextDisabled("%s", TR("Shift+F8 — скрыть", "Shift+F8 — hide"));
    ImGui::End();
}

// ---- match charts ------------------------------------------------------------------------------
static const ImU32 PLAYER_COL[MS_PLAYERS] = {
    IM_COL32(86, 152, 230, 255), IM_COL32(230, 120, 70, 255), IM_COL32(96, 190, 110, 255), IM_COL32(220, 80, 95, 255),
    IM_COL32(160, 120, 220, 255), IM_COL32(70, 195, 195, 255), IM_COL32(225, 195, 75, 255), IM_COL32(225, 120, 175, 255)};
static bool g_player_on[MS_PLAYERS] = {true, true, true, true, true, true, true, true};

static float nice_ceil(float v) {
    if (v <= 0) return 1;
    float p = powf(10, floorf(log10f(v))), m = v / p;
    return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5f ? 2.5f : m <= 5 ? 5 : 10) * p;
}

// one series for every player over game time; hovering shows the values at that moment
static void player_label(char *out, size_t n, const MatchStats &s, int p);

static void chart(const char *id, int series, const char *title, float height) {
    const MatchStats &s = g_ms;
    int n = (int)s.n, players = s.players;
    if (n < 2 || players <= 0) return;
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::TextUnformatted(title);
    height -= ImGui::GetTextLineHeightWithSpacing();
    float vmax = 0;
    for (int p = 0; p < players; p++)
        if (g_player_on[p])
            for (int i = 0; i < n; i++) vmax = fmaxf(vmax, s.v[series][p][i]);
    vmax = nice_ceil(vmax * 1.05f);
    float t0 = s.t_ms[0] / 1000.f, t1 = s.t_ms[n - 1] / 1000.f;
    if (t1 <= t0) t1 = t0 + 1;

    ImVec2 o = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, gutter = 52 * k, bottom = 20 * k;
    ImGui::InvisibleButton(id, ImVec2(w, height));
    bool hovered = ImGui::IsItemHovered();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 a(o.x + gutter, o.y + 6 * k), b(o.x + w - 8 * k, o.y + height - bottom);
    auto X = [&](float t) { return a.x + (t - t0) / (t1 - t0) * (b.x - a.x); };
    auto Y = [&](float v) { return b.y - v / vmax * (b.y - a.y); };
    const ImU32 grid = IM_COL32(255, 255, 255, 22), label = IM_COL32(200, 200, 200, 150);
    char buf[32];
    for (int g = 0; g <= 4; g++) {
        float v = vmax * g / 4, y = Y(v);
        dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), grid);
        snprintf(buf, sizeof buf, "%g", v);
        ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddText(ImVec2(a.x - ts.x - 6 * k, y - ts.y / 2), label, buf);
    }
    float span = t1 - t0, step = span <= 120 ? 15 : span <= 300 ? 30 : span <= 900 ? 60 : span <= 2400 ? 300 : 600;
    for (float t = ceilf(t0 / step) * step; t <= t1; t += step) {
        fmt_time(buf, sizeof buf, (int)t);
        ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddLine(ImVec2(X(t), a.y), ImVec2(X(t), b.y), grid);
        dl->AddText(ImVec2(X(t) - ts.x / 2, b.y + 2 * k), label, buf);
    }
    dl->PushClipRect(ImVec2(a.x - 2, a.y - 3), ImVec2(b.x + 2, b.y + 3), true);
    static ImVec2 pts[MS_SAMPLES];
    for (int p = 0; p < players; p++) {
        if (!g_player_on[p]) continue;
        for (int i = 0; i < n; i++) pts[i] = ImVec2(X(s.t_ms[i] / 1000.f), Y(s.v[series][p][i]));
        dl->AddPolyline(pts, n, PLAYER_COL[p], 0, 2 * k);
    }
    dl->PopClipRect();

    if (hovered) {
        float mx = ImGui::GetIO().MousePos.x, t = t0 + (mx - a.x) / (b.x - a.x) * (t1 - t0);
        int lo = 0, hi = n - 1;
        while (lo < hi) { int mid = (lo + hi) / 2; if (s.t_ms[mid] / 1000.f < t) lo = mid + 1; else hi = mid; }
        float x = X(s.t_ms[lo] / 1000.f);
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), IM_COL32(255, 255, 255, 90));
        ImGui::BeginTooltip();
        fmt_time(buf, sizeof buf, s.t_ms[lo] / 1000);
        ImGui::TextDisabled("%s", buf);
        for (int p = 0; p < players; p++) {
            if (!g_player_on[p]) continue;
            dl->AddCircleFilled(ImVec2(x, Y(s.v[series][p][lo])), 3.5f * k, PLAYER_COL[p]);
            char who[72];
            player_label(who, sizeof who, s, p);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(PLAYER_COL[p]), "%s: %.0f", who, s.v[series][p][lo]);
        }
        ImGui::EndTooltip();
    }
}

// a player's name from the replay, or their number until it is known
static void player_label(char *out, size_t n, const MatchStats &s, int p) {
    if (s.name[p][0]) snprintf(out, n, "%s", s.name[p]);
    else snprintf(out, n, TR("Игрок %d", "Player %d"), s.id[p]);
}

static void charts() {
    ImGuiIO &io = ImGui::GetIO();
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 24 * k, 70 * k), ImGuiCond_FirstUseEver, ImVec2(1, 0));
    ImGui::SetNextWindowSize(ImVec2(860 * k, 600 * k), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.94f);
    bool open = true;
    if (!ImGui::Begin(TR("Графики матча###goh_charts", "Match charts###goh_charts"), &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        g_charts = open;
        return;
    }
    const MatchStats &s = g_ms;
    for (int p = 0; p < s.players; p++) {        // legend: a click hides or shows that player's lines
        if (p) ImGui::SameLine(0, 16 * k);
        ImVec2 c = ImGui::GetCursorScreenPos();
        float h = ImGui::GetFontSize();
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(c.x, c.y + h * 0.35f), ImVec2(c.x + h * 0.9f, c.y + h * 0.65f + 2 * k),
                                                  g_player_on[p] ? PLAYER_COL[p] : IM_COL32(90, 90, 90, 255), 2 * k);
        ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine(0, 4 * k);
        char who[72], label[96];
        player_label(who, sizeof who, s, p);
        snprintf(label, sizeof label, "%s##pl%d", who, p);
        if (!g_player_on[p]) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (ImGui::Selectable(label, false, 0, ImGui::CalcTextSize(label, nullptr, true))) g_player_on[p] = !g_player_on[p];
        if (!g_player_on[p]) ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    if (ImGui::BeginTabBar("##tabs")) {
        float full = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 4 * k;
        float half = (full - ImGui::GetStyle().ItemSpacing.y) / 2;
        if (ImGui::BeginTabItem(TR("Траты###Spending", "Spending###Spending"))) {
            chart("##spent", MS_SPENT, TR("Потрачено очков, всего", "Points spent, total"), full);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Экономика###Economy", "Economy###Economy"))) {
            chart("##armymp", MS_ARMY_MP, TR("Стоимость армии на поле, ЛС (оценка)", "Army on the field, manpower (estimate)"), half);
            chart("##budget", MS_BUDGET, TR("Очки на руках", "Points in hand"), half);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Армия###Army", "Army###Army"))) {
            chart("##army", MS_ARMY, TR("Стоимость армии на поле (очки лимита)", "Army on the field (limit points)"), full);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Убийства###Kills", "Kills###Kills"))) {
            chart("##kills_inf", MS_KILLS_INF, TR("Убито пехоты противника, всего", "Enemy infantry killed, total"), half);
            chart("##kills_veh", MS_KILLS_VEH, TR("Уничтожено техники противника, всего", "Enemy vehicles destroyed, total"), half);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Потери###Losses", "Losses###Losses"))) {
            float third = (full - 2 * ImGui::GetStyle().ItemSpacing.y) / 3;
            chart("##deaths_inf", MS_DEATHS_INF, TR("Потеряно пехоты, всего", "Infantry lost, total"), third);
            chart("##deaths_veh", MS_DEATHS_VEH, TR("Потеряно техники, всего", "Vehicles lost, total"), third);
            chart("##lost", MS_LOST, TR("Потеряно стоимости армии (очки лимита), всего", "Army value lost (limit points), total"), third);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
    g_charts = open;
}

// ---- a replay being prepared: run through to its end, snapshots on the way ------------------------------------
static void prep_window() {
    const Ctl &c = g_ctl;
    ImGuiIO &io = ImGui::GetIO();
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.42f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.94f);
    ImGui::Begin("##goh_prep", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted(TR("Готовлю реплей к перемотке", "Preparing the replay for jumps"));
    // progress in snapshots, one per SNAP_EVERY_MS: the clock in between runs too fast to read and looked
    // as if every second were being saved
    int done = c.snap_to_ms > 0 ? c.snap_to_ms : 0;
    int shots = c.snap_from_ms >= 0 && c.snap_to_ms >= c.snap_from_ms ? (c.snap_to_ms - c.snap_from_ms) / SNAP_EVERY_MS + 1 : 0;
    char at[16], label[64];
    fmt_time(at, sizeof at, done / 1000);
    float f = c.duration_s ? done / (c.duration_s * 1000.f) : 0;
    f = f < 0 ? 0 : f > 1 ? 1 : f;
    if (c.duration_s) snprintf(label, sizeof label, TR("готово до %s · снимков %d · %d%%", "ready up to %s · %d snapshots · %d%%"), at, shots, (int)(f * 100));
    else snprintf(label, sizeof label, TR("готово до %s · снимков %d", "ready up to %s · %d snapshots"), at, shots);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.35f, 0.69f, 0.47f, 1));
    ImGui::ProgressBar(f, ImVec2(380 * k, 0), label);
    ImGui::PopStyleColor();
    if (c.duration_s && c.rate >= 1) {
        int left = (int)((c.duration_s * 1000.f - c.game_ms) / 1000.f / c.rate / 60.f + 0.99f);
        ImGui::TextDisabled(TR("×%.0f · ещё ~%d мин · звук выключен", "×%.0f · ~%d min left · sound off"), c.rate, left < 1 ? 1 : left);
    } else {
        ImGui::TextDisabled(TR("×%.0f · звук выключен", "×%.0f · sound off"), c.rate);
    }
    ImGui::TextDisabled(TR("Снимок раз в %d с. Бой между снимками игра всё равно считает целиком:",
                               "A snapshot every %d s. The game still plays the battle between them in full:"), SNAP_EVERY_MS / 1000);
    ImGui::TextDisabled("%s", TR("без этого следующий снимок не получить. Потом любая точка шкалы — сразу.",
                                     "the next snapshot needs it. Afterwards any point of the bar opens at once."));
    if (ImGui::Button(TR("Пропустить", "Skip"))) rc_send(CMD_PREPARE, 0);
    ImGui::End();
}

// ---- soap clips (soap.cpp) ----------------------------------------------------------------------------
#ifndef COMPETITIVE_ONLY
static ID3D11Texture2D *g_soap_tex;
static ID3D11ShaderResourceView *g_soap_srv;
static int g_soap_tw, g_soap_th;
static uint32_t *g_soap_px;             // 1280x1280 at most (soap.cpp scales clips to 720 and under)
static const int SOAP_PX_CAP = 1280 * 1280;

// the picture in the top left corner, on the background list: under our windows, never taking a click from the game
static void soap_video() {
    static LONG seq = -1;
    static int w, h;
    if (!g_soap.playing) { seq = -1; return; }
    if (!g_soap_px) g_soap_px = (uint32_t *)VirtualAlloc(nullptr, SOAP_PX_CAP * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (g_soap_px && soap_picture(g_soap_px, SOAP_PX_CAP, &w, &h, &seq)) {
        if (!g_soap_tex || w != g_soap_tw || h != g_soap_th) {
            if (g_soap_srv) { g_soap_srv->Release(); g_soap_srv = nullptr; }
            if (g_soap_tex) { g_soap_tex->Release(); g_soap_tex = nullptr; }
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DYNAMIC; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (SUCCEEDED(g_dev->CreateTexture2D(&td, nullptr, &g_soap_tex))) g_dev->CreateShaderResourceView(g_soap_tex, nullptr, &g_soap_srv);
            g_soap_tw = w; g_soap_th = h;
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (g_soap_tex && SUCCEEDED(g_ctx->Map(g_soap_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            for (int y = 0; y < h; y++) memcpy((uint8_t *)m.pData + (size_t)y * m.RowPitch, g_soap_px + (size_t)y * w, (size_t)w * 4);
            g_ctx->Unmap(g_soap_tex, 0);
        }
    }
    if (!g_soap_srv || g_soap_tw <= 0 || g_soap_th <= 0) return;
    ImGuiIO &io = ImGui::GetIO();
    float k = io.DisplaySize.y / 1080.f;
    float sh = io.DisplaySize.y * std::max(0.15f, std::min(0.7f, (float)g_soap.size));
    float sw = sh * g_soap_tw / g_soap_th;
    if (sw > io.DisplaySize.x * 0.45f) { sw = io.DisplaySize.x * 0.45f; sh = sw * g_soap_th / g_soap_tw; }
    // the corner the player chose (Shift+F5), 14 px of a 1080p screen off its edges
    float m = floorf(14 * k);
    int c = g_soap.corner & 3;
    ImVec2 a(c & 1 ? floorf(io.DisplaySize.x - m - sw) : m, c & 2 ? floorf(io.DisplaySize.y - m - sh) : m), b(a.x + sw, a.y + sh);
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(a.x - 2, a.y - 2), ImVec2(b.x + 2, b.y + 2), IM_COL32(20, 20, 20, 220));
    dl->AddImage((ImTextureID)g_soap_srv, a, b);
    dl->AddRect(ImVec2(a.x - 2, a.y - 2), ImVec2(b.x + 2, b.y + 2), IM_COL32(178, 135, 84, 255));
}

static void soap_window() {
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, 120 * k), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0));
    ImGui::SetNextWindowSize(ImVec2(470 * k, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.92f);
    bool open = true;
    if (!ImGui::Begin(TR("Мыло###goh_soap", "Soap###goh_soap"), &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                                                         ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        g_soap_win = open;
        return;
    }
    bool ld = g_soap.loading != 0, gm = g_soap.in_game != 0, mu = g_soap.muted != 0;
    if (ImGui::Checkbox(TR("Мыло во время загрузки", "Soap during loading"), &ld)) { g_soap.loading = ld; soap_save(); }
    if (ImGui::Checkbox(TR("Мыло во время игры", "Soap during the game"), &gm)) { g_soap.in_game = gm; soap_save(); }
    if (ImGui::Checkbox(TR("Без звука", "Muted"), &mu)) { g_soap.muted = mu; soap_save(); }
    float vol = g_soap.volume * 100, size = g_soap.size * 100;
    ImGui::SetNextItemWidth(260 * k);
    if (ImGui::SliderFloat(TR("Громкость", "Volume"), &vol, 0, 100, "%.0f%%")) g_soap.volume = vol / 100;
    if (ImGui::IsItemDeactivatedAfterEdit()) soap_save();
    ImGui::SetNextItemWidth(260 * k);
    if (ImGui::SliderFloat(TR("Размер", "Size"), &size, 15, 70, TR("%.0f%% экрана", "%.0f%% of the screen"))) g_soap.size = size / 100;
    if (ImGui::IsItemDeactivatedAfterEdit()) soap_save();
    // the corner: four buttons laid out like the screen's corners
    ImGui::TextUnformatted(TR("Угол экрана:", "Screen corner:"));
    static const char *const CORNER_RU[4] = {"Слева сверху", "Справа сверху", "Слева снизу", "Справа снизу"};
    static const char *const CORNER_EN[4] = {"Top left", "Top right", "Bottom left", "Bottom right"};
    for (int i = 0; i < 4; i++) {
        if (i & 1) ImGui::SameLine(200 * k);
        if (ImGui::RadioButton(TR(CORNER_RU[i], CORNER_EN[i]), (g_soap.corner & 3) == i)) { g_soap.corner = i; soap_save(); }
    }
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
    if (!g_soap.files) ImGui::TextWrapped("%s", TR("В папке soap нет видео: положите туда свои mp4", "No videos in the soap folder: put your mp4 files there"));
    else if (g_soap.playing) ImGui::TextWrapped(TR("Играет: %s", "Playing: %s"), g_soap.now);
    else ImGui::TextWrapped("%s", TR("Ждёт загрузки или боя", "Waiting for a loading screen or a battle"));
    ImGui::PopStyleColor();
    ImGui::TextDisabled(TR("Видео в папке: %d · видят только на этом ПК", "Videos in the folder: %d · seen on this PC only"), g_soap.files);
    if (ImGui::Button(TR("ОТКРЫТЬ ПАПКУ SOAP", "OPEN THE SOAP FOLDER"))) soap_open_folder();
    ImGui::SameLine();
    if (ImGui::Button(TR("ОБНОВИТЬ", "RESCAN"))) soap_rescan();
    if (g_soap.playing) { ImGui::SameLine(); if (ImGui::Button(TR("СЛЕДУЮЩЕЕ", "NEXT"))) g_soap.skip = 1; }
    ImGui::TextDisabled("%s", TR("mp4, mov, wmv · Shift+F5 — скрыть", "mp4, mov, wmv · Shift+F5 to hide"));
    ImGui::End();
    g_soap_win = open;
}
#endif

// ---- music --------------------------------------------------------------------------------------------
static void music_window() {
    ImGuiIO &io = ImGui::GetIO();
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(24 * k, 70 * k), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(470 * k, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.92f);
    bool open = true;
    (void)io;
    if (!ImGui::Begin(TR("Музыка###goh_music", "Music###goh_music"), &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                                                         ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        g_music_win = open;
        return;
    }
    bool on = g_music.enabled != 0;
    if (ImGui::Checkbox(TR("Своя музыка (меню и бои)", "Own music (menu and battles)"), &on)) { g_music.enabled = on; music_save(); }
    float vol = g_music.volume * 100;
    ImGui::SetNextItemWidth(260 * k);
    if (ImGui::SliderFloat(TR("Громкость", "Volume"), &vol, 0, 100, "%.0f%%")) g_music.volume = vol / 100;
    if (ImGui::IsItemDeactivatedAfterEdit()) music_save();

    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
    ImGui::TextWrapped("%s", g_music.now);
    ImGui::PopStyleColor();
    if (g_music.active) {
        const char *lv[4] = {"—", TR("спокойно", "calm"), TR("напряжение", "tension"), TR("бой", "battle")};
        ImGui::TextDisabled(TR("Бой требует: %s · накал %.1f", "Battle calls for: %s · heat %.1f"), lv[g_music.target & 3], g_music.heat);
    }
    ImGui::TextDisabled(TR("Треки: меню %d · спокойные %d · напряжение %d · бой %d", "Tracks: menu %d · calm %d · tension %d · battle %d"), g_music.tracks[MUS_MENU],
                        g_music.tracks[MUS_CALM], g_music.tracks[MUS_TENSION], g_music.tracks[MUS_BATTLE]);
    if (ImGui::Button(TR("Открыть папку music", "Open the music folder"))) music_open_folder();
    ImGui::SameLine();
    ImGui::TextDisabled("main theme / calm / tension / battle \xC2\xB7 mp3, flac, wav");
    ImGui::TextDisabled("%s", TR("Новые файлы подхватываются со следующего боя. Shift+F10 — скрыть", "New files are picked up from the next battle. Shift+F10 — hide"));
    ImGui::End();
    g_music_win = open;
}

// ---- competitive balance -------------------------------------------------------------------------------
static void balance_window() {
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(24 * k, 70 * k), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.92f);
    bool open = true;
    if (!ImGui::Begin(TR("Баланс###goh_balance", "Balance###goh_balance"), &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                                                         ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        g_balance_win = open;
        return;
    }
    if (!g_balance_ready) {
        ImGui::TextWrapped("%s", TR("Недоступно: версия игры или её файлы не те, под которые сделан мод (подробности в goh_replay.log).",
                                   "Unavailable: the game's version or files are not the ones the mod was made for (details in goh_replay.log)."));
    } else {
        bool on = g_balance_on != 0;
        ImGui::BeginDisabled(g_balance_locked != 0);
        if (ImGui::Checkbox(TR("Компетитив", "Competitive"), &on)) g_balance_on = on;
        ImGui::SameLine();
        ImGui::TextColored(ImColor(209, 120, 54), "%s", TR("WIP: не включайте в обычном мультиплеере", "WIP: don't use in regular multiplayer"));
        ImGui::EndDisabled();
        ImGui::TextDisabled("%s", TR("Германия, Оборонительная: т2 — 15 см NbW 41, т3 — 12 см sGrW 42", "Germany, Defensive: t2 — 15 cm NbW 41, t3 — 12 cm sGrW 42"));
        if (g_balance_locked) ImGui::TextDisabled("%s", TR("Идёт бой или реплей: переключить можно после него.", "A battle or replay is on: switch after it."));
        else ImGui::TextDisabled("%s", TR("Действует на следующий матч или реплей, который вы запустите.", "Applies to the next match or replay you start."));
        bool run = g_autorun;
        if (ImGui::Checkbox(TR("Автобег (тест): пехота бежит с одного ПКМ", "Auto-run (test): infantry runs on one right click"), &run)) g_autorun = run;
        ImGui::Separator();
        ImGui::PushFont(ui_button_font());
        bool can = g_doc_ready > 0;
        ImGui::BeginDisabled(!can);
        if (ImGui::Button(TR("СОЗДАТЬ ДОКТРИНУ", "CREATE DOCTRINE"), ImVec2(-FLT_MIN, 40 * k))) g_doc_win = !g_doc_win;
        ImGui::EndDisabled();
        ImGui::PopFont();
        if (!can) ImGui::TextDisabled("%s", g_doc_ready < 0 ? TR("Конструктор недоступен: файлы игры не те (goh_replay.log)", "No constructor: the game's files are not as expected (goh_replay.log)")
                                                           : TR("Конструктор загружается...", "The constructor is loading..."));
        else {
            int on = 0;
            for (int d = 0; d < DOCTRINE_N; d++) { DocDesign x; doc_get(d, &x); on += x.on; }
            if (on) ImGui::TextColored(ImColor(235, 178, 108), TR("Своих доктрин включено: %d (Германия и СССР, конец войны)", "Custom doctrines on: %d (Germany and the USSR, late war)"), on);
            else ImGui::TextDisabled("%s", TR("Германия и СССР, конец войны: соберите доктрину из любых юнитов", "Germany and the USSR, late war: build a doctrine from any units"));
        }
        ImGui::Separator();
        ImGui::Text(TR("Версия баланса: %s", "Balance version: %s"), g_balance_tag);
        ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
        ImGui::TextWrapped("%s", TR("Игры это пока не сверяют: у всех игроков матча должны быть эта же версия и галочка, иначе рассинхрон или вылет.",
                                   "The games do not check this yet: every player of the match needs this same version and the box ticked, "
                                   "or the game desyncs or crashes."));
        ImGui::PopStyleColor();
        if (g_balance_reads)
            ImGui::TextDisabled(TR("Игра читала файл баланса: %ld раз, последний — %s", "The game read the balance file: %ld times, last — %s"), g_balance_reads,
                                g_balance_last ? TR("компетитив", "competitive") : TR("ваниль", "vanilla"));
        // the REA replay fix (rea.c): without it replays drift from the battle on 1.069
        if (g_rea_state == REA_OURS || g_rea_state == REA_FILE_PORT)
            ImGui::TextDisabled("%s", TR("Исправление реплеев (REA): работает", "Replay fix (REA): on"));
        else if (g_rea_state == REA_FILE_OTHER)
            ImGui::TextDisabled("%s", TR("Исправление реплеев: работает xvidcore.dll другого мода (Replays Unlocked)",
                                         "Replay fix: another mod's xvidcore.dll runs it (Replays Unlocked)"));
        else
            ImGui::TextColored(ImColor(235, 90, 70), "%s", g_rea_state == REA_FILE_OLD
                ? TR("Исправление реплеев: старый xvidcore.dll, реплеи будут дёргаться. Мод уже поменял файлы: перезапустите игру.",
                     "Replay fix: an old xvidcore.dll, replays will jitter. The mod has swapped the files: restart the game.")
                : TR("Исправление реплеев выключено: реплеи могут расходиться с боем (goh_replay.log).",
                     "Replay fix off: replays may drift from the battle (goh_replay.log)."));
    }
    ImGui::TextDisabled("%s", TR("Shift+F7 — скрыть", "Shift+F7 — hide"));
    ImGui::End();
    g_balance_win = open;
}

// ---- who is online with the mod -----------------------------------------------------------------------
#define CONSENT_TEXT TR(CONSENT_RU, CONSENT_EN)
static const char *CONSENT_RU =
    "Мод отправляет на сервер мода (goh-online.goh-mod.workers.dev): раз в 2 минуты ваш SteamID, ник Steam "
    "и версию баланса (список онлайн), а после рейтингового матча (Ось против Союзников, «Зоны боевых действий» "
    "или «Превосходство») его итог из реплея игры: режим, карту, время, игроков (SteamID, ник, нация) и победителя. "
    "Больше ничего.";
static const char *CONSENT_EN =
    "The mod sends to its server (goh-online.goh-mod.workers.dev): every 2 minutes your SteamID, Steam name and "
    "balance version (the online list), and after a rated match (Axis vs Allies, \"Battle Zones\" or \"Domination\") "
    "its result from the game's replay: mode, map, time, players (SteamID, name, nation) and the winner. Nothing else.";

static void consent_window() {
    float k = ImGui::GetFontSize() / 18.f;
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.4f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(460 * k, 0));
    ImGui::SetNextWindowBgAlpha(0.96f);
    ImGui::Begin(TR(MOD_NAME ": онлайн и рейтинг PVP###goh_consent", MOD_NAME ": online and PVP rating###goh_consent"), nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                                                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    ImGui::TextWrapped("%s", TR("Показывать вас в списке игроков с модом и засчитывать ваши матчи в рейтинг PVP?",
                                   "Show you in the list of players with the mod and count your matches in the PVP rating?"));
    ImGui::Spacing();
    ImGui::TextDisabled("%s", CONSENT_TEXT);
    ImGui::Spacing();
    if (ImGui::Button(TR("Да, показывать", "Yes, show me"))) online_set_consent(1);
    ImGui::SameLine();
    if (ImGui::Button(TR("Нет", "No"))) online_set_consent(0);
    ImGui::TextDisabled("%s", TR("Поменять можно в окне Shift+F6.", "You can change it in the Shift+F6 window."));
    ImGui::End();
}

// ---- Steam sign-in (online.c, server/src/verify.js): asked at the start until the player signs in --------

// in the game's Steam overlay when it is on, else in the browser
static void open_login(const char *url, bool browser) {
    HMODULE h = GetModuleHandleA("steam_api64.dll");
    auto friends_if = h ? (void *(*)())GetProcAddress(h, "SteamAPI_SteamFriends_v017") : nullptr;
    auto utils_if = h ? (void *(*)())GetProcAddress(h, "SteamAPI_SteamUtils_v010") : nullptr;
    auto overlay = h ? (void (*)(void *, const char *, int))GetProcAddress(h, "SteamAPI_ISteamFriends_ActivateGameOverlayToWebPage") : nullptr;
    auto enabled = h ? (bool (*)(void *))GetProcAddress(h, "SteamAPI_ISteamUtils_IsOverlayEnabled") : nullptr;
    void *fr = friends_if ? friends_if() : nullptr, *ut = utils_if ? utils_if() : nullptr;
    if (!browser && fr && ut && overlay && enabled && enabled(ut)) overlay(fr, url, 0);
    else ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

#define LOGIN_WHY TR(LOGIN_WHY_RU, LOGIN_WHY_EN)
static const char *LOGIN_WHY_RU =
    "Чтобы ваши матчи засчитывались в рейтинг PVP, а в глобальном чате был виден ваш ник, подтвердите, что этот "
    "аккаунт Steam ваш.\n\n"
    "Откроется официальная страница steamcommunity.com (в оверлее Steam или в браузере): нажмите там «Войти». "
    "Steam сообщит серверу мода только ваш SteamID. Пароль, сессия и доступ к аккаунту моду не передаются, "
    "регистрироваться нигде не нужно.\n\n"
    "Без входа: в чате вы Anonymous, ваши матчи не отправляются в рейтинг, личная статистика недоступна.";
static const char *LOGIN_WHY_EN =
    "To have your matches count in the PVP rating and your name shown in the global chat, confirm that this "
    "Steam account is yours.\n\n"
    "Steam's official page steamcommunity.com opens (in the Steam overlay or a browser): press \"Sign In\" there. "
    "Steam tells the mod's server only your SteamID. No password, session or access to your account reaches the mod, "
    "and there is nothing to sign up for.\n\n"
    "Without it: you are Anonymous in the chat, your matches are not sent to the rating, your stats are unavailable.";

static void login_window() {
    float k = ImGui::GetFontSize() / 18.f;
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.4f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(520 * k, 0));
    ImGui::SetNextWindowBgAlpha(0.96f);
    ImGui::Begin(TR(MOD_NAME ": вход через Steam###goh_login", MOD_NAME ": sign in through Steam###goh_login"), nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                                                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    static char url[1024];
    bool have = online_login_url(url, sizeof url);
    if (g_steam_verified == 1) {
        ImGui::TextColored(ImColor(120, 200, 100), "%s", TR("Готово: аккаунт Steam подтверждён.", "Done: your Steam account is confirmed."));
        ImGui::TextWrapped("%s", TR("Ваши матчи теперь идут в рейтинг, в чате виден ваш ник.", "Your matches now count in the rating, and the chat shows your name."));
        if (ImGui::Button(TR("Закрыть", "Close"))) g_login_win = false;
        ImGui::End();
        return;
    }
    if (g_steam_verified == 2)
        ImGui::TextColored(ImColor(209, 120, 54), "%s", TR("Ваш SteamID на сервере мода занят другим ключом. Войдите через Steam, чтобы вернуть его.",
                                                         "Another key holds your SteamID on the mod's server. Sign in through Steam to get it back."));
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(LOGIN_WHY);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (!g_login_opened) {
        if (ImGui::Button(TR("Войти через Steam", "Sign in through Steam"))) { online_steam_login(); g_login_opened = true; }
        ImGui::SameLine();
        if (ImGui::Button(TR("Позже", "Later"))) g_login_win = false;
        bool remind = online_remind() != 0;
        if (ImGui::Checkbox(TR("Напоминать при запуске игры", "Remind me when the game starts"), &remind)) online_set_remind(remind);
    } else if (!have) {
        ImGui::TextDisabled("%s", TR("Получаем ссылку от сервера мода...", "Getting the link from the mod's server..."));
    } else {
        static bool auto_opened;
        if (!auto_opened) { auto_opened = true; open_login(url, false); }
        ImGui::TextColored(ImColor(ACCENT), "%s", TR("Ждём подтверждения от Steam...", "Waiting for Steam to confirm..."));
        ImGui::TextWrapped("%s", TR("Если страница не открылась, откройте её в браузере. Это страница входа самого Steam "
                                       "(steamcommunity.com), ссылка одноразовая и действует 15 минут:",
                                       "If the page did not open, open it in a browser. It is Steam's own sign-in page "
                                       "(steamcommunity.com); the link works once, for 15 minutes:"));
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##login_url", url, sizeof url, ImGuiInputTextFlags_ReadOnly);
        if (ImGui::Button(TR("Открыть в браузере", "Open in browser"))) open_login(url, true);
        ImGui::SameLine();
        if (ImGui::Button(TR("Скопировать ссылку", "Copy link"))) ImGui::SetClipboardText(url);
        ImGui::SameLine();
        if (ImGui::Button(TR("Позже", "Later"))) g_login_win = false;
    }
    ImGui::End();
}

// ---- bottom left, in the menus: is this DLL an official build (online.c integrity_check) ------------------
static void integrity_window() {
    g_integrity_top = 0;
    g_integrity_click = false;
    if (g_live_match || g_ctl.state != ST_IDLE) return;
    long st = g_integrity;
    if (st == INTEGRITY_CHECKING) return;
    ImGuiIO &io = ImGui::GetIO();
    float k = ImGui::GetFontSize() / 18.f;
    ImU32 col = IM_COL32(150, 150, 150, 255), bg = IM_COL32(16, 16, 15, 200);
    char line1[96], line2[160] = "";
    snprintf(line1, sizeof line1, MOD_NAME " %s", g_mod_version);
    if (st == INTEGRITY_CURRENT) snprintf(line2, sizeof line2, "%s", TR("Официальная сборка, последняя версия", "Official build, latest version"));
    else if (st == INTEGRITY_UNREACHABLE) snprintf(line2, sizeof line2, "%s", TR("Не удалось проверить сборку: сервер мода не отвечает", "Could not check the build: the mod's server does not answer"));
    else if (st == INTEGRITY_OLD) {
        col = IM_COL32(230, 160, 70, 255);
        snprintf(line2, sizeof line2, TR("Устаревшая версия: обновите мод%s%s", "Outdated version: update the mod%s%s"),
                 g_integrity_newest[0] ? TR(" до ", " to ") : "", g_integrity_newest);
    } else {            // not on the list: blinks red
        float a = 0.55f + 0.45f * sinf((float)ImGui::GetTime() * 6.f);
        col = IM_COL32(255, 70, 60, 255);
        bg = IM_COL32(110, 10, 8, (int)(90 + 140 * a));
        snprintf(line2, sizeof line2, "%s", TR("На вашем компьютере НЕ официальная DLL мода. Используйте на свой страх и риск.",
                                               "This is NOT an official DLL of the mod. Use it at your own risk."));
    }
    if (st == INTEGRITY_OLD || g_update_state != UPDATE_IDLE) {     // an old build: a box to click, with the update
        g_integrity_click = true;
        ImGui::SetNextWindowPos(ImVec2(12 * k, io.DisplaySize.y - 12 * k), ImGuiCond_Always, ImVec2(0, 1));
        ImGui::SetNextWindowBgAlpha(0.85f);
        ImGui::Begin("##goh_version", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::TextDisabled("%s", line1);
        long us = g_update_state;
        if (us == UPDATE_DONE) ImGui::TextColored(ImColor(120, 200, 100), "%s", g_update_msg);
        else {
            ImGui::TextColored(ImColor(col), "%s", line2);
            if (us == UPDATE_WORKING) ImGui::TextDisabled(TR("Скачиваю обновление... %ld%%", "Downloading the update... %ld%%"), g_update_pct);
            else {
                if (us == UPDATE_FAILED) ImGui::TextColored(ImColor(255, 90, 70), "%s", g_update_msg);
                if (ImGui::Button(TR("Обновить", "Update"))) update_start();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", TR("Скачает новую официальную версию с GitHub, проверит её подпись и поставит к следующему запуску игры.",
                                               "Downloads the new official build from GitHub, checks its signature and puts it in place for the next start of the game."));
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Скачать вручную", "Download by hand"))) update_open_release_page();
            }
        }
        g_integrity_top = ImGui::GetWindowPos().y;
        ImGui::End();
        return;
    }
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 t1 = ImGui::CalcTextSize(line1), t2 = ImGui::CalcTextSize(line2);
    float pad = 8 * k, w = (t1.x > t2.x ? t1.x : t2.x) + 2 * pad, h = t1.y + t2.y + 2 * pad + 2 * k;
    ImVec2 p0(12 * k, io.DisplaySize.y - 12 * k - h);
    g_integrity_top = p0.y;
    // all is well: 15 seconds, the last of them fading, and it goes; anything else stays. Its place stays for the "about" window.
    static double good_since;
    float fade = 1;
    if (st == INTEGRITY_CURRENT) {
        double now = ImGui::GetTime();
        if (good_since == 0) good_since = now;
        double left = 15 - (now - good_since);
        if (left <= 0) return;
        if (left < 1) fade = (float)left;
    } else good_since = 0;
    auto faded = [fade](ImU32 c) { return (c & 0x00ffffffu) | ((ImU32)((c >> 24) * fade) << 24); };
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), faded(bg), 4 * k);
    dl->AddText(ImVec2(p0.x + pad, p0.y + pad), faded(IM_COL32(120, 120, 120, 255)), line1);
    dl->AddText(ImVec2(p0.x + pad, p0.y + pad + t1.y + 2 * k), faded(col), line2);
}

// ---- bottom left, above the version: what the mod does and what the latest update changed -----------------
// Shown in the menus until "Got it", and again when NEWS_* below change. ABOUT_* and NEWS_*: kept up to date with each release.
static bool g_about_win = true;

static const char *ABOUT_RU[] = {
    "PVP-рейтинг (MMR) за «Ось против Союзников»: «Зоны боевых действий» и «Превосходство», 1×1 и команды",
    "Кнопка PVP на странице «Интернет»: кто онлайн с модом, ваша статистика, лидеры",
    "MMR под никами в лобби",
    "Глобальный чат RU / ENG: на странице «Интернет» и вкладка GLOBAL CHAT в лобби; /invite, упоминания",
    "Реплеи: вкладка в «Дополнительно», перемотка (Shift+F8), графики матча (Shift+F9)",
    "Вход через Steam: мод получает только SteamID, без пароля",
};
static const char *ABOUT_EN[] = {
    "PVP rating (MMR) for Axis vs Allies: Battle Zones and Domination, 1v1 and teams",
    "PVP button on the Internet page: who is online with the mod, your stats, leaders",
    "MMR under names in the lobby",
    "Global chat RU / ENG: on the Internet page and the GLOBAL CHAT tab in the lobby; /invite, mentions",
    "Replays: a tab in Extras, seeking (Shift+F8), match charts (Shift+F9)",
    "Sign in through Steam: the mod gets only your SteamID, no password",
};
static const char *NEWS_RU[] = {
    "Компетитив: пехота отзывается на приказы намного быстрее, группы разворачиваются вместе",
    "Компетитив работает и в мультиплеере: у всех игроков матча должна быть эта версия и галочка",
    "Автобег в окне Shift+F7: пехота бежит с одного ПКМ",
    "Компетитив: пехота снова разводится обычным ПКМ, как в оригинальной игре, без Alt",
    "Компетитив: убрано зелёное кольцо при клике ПКМ",
    "Компетитив: солдаты больше не приседают и не замирают на бегу",
    "Компетитив: исправлен вылет сервера хоста в бою",
    "Рейтинг: игра идёт в зачёт, только если открылся экран итогов",
    "Рейтинг: в зачёт идут и игры со свободным выбором наций, не только Ось против Союзников",
    "Рейтинг: новые правила. Вышел из боя: штраф. Хост закрыл бой: ему поражение, противникам победа",
    "Рейтинг: кикнутый из боя не получает штраф, такой бой не считается",
    "Рейтинг: исправлен учёт игр, где хост задаёт нацию каждой команде",
    "Моя статистика: вся история боёв по страницам, по 15 боёв",
    "Лидеры: страницы по 100 игроков. Статистика и лидеры сохраняются и открываются сразу",
    "Реплеи: перемотка назад убрана, реплеи больше не съедают гигабайты ОЗУ",
    "FPS: мод больше не тормозит бой, его работа занимает меньше 1% кадра",
    "Камуфляж: исправлен вылет «File not found» при подготовке камуфляжа",
    "Рейтинг: закрытие боя хостом засчитывается, даже если у хоста нет мода",
    "Рейтинг: уход игрока перед закрытием боя хостом теперь замечается — штраф получает ушедший, а не хост",
    "Мод работает с игрой 1.068; каждый матч снова записывается в реплей (в 1.068 игра перестала это делать сама)",
    "1.068: исправлен вылет в начале боя; при вылете мод пишет причину в свой лог",
    "Мод работает с игрой 1.069; каждый матч снова записывается в реплей, вылет в начале боя исправлен",
    "Реплеи: исправлен вылет при просмотре реплея (Always Day больше не меняет погоду в реплее)",
    "Окна мода в стиле игры: её текстуры и шрифты",
    "PVP: исправлен вылет при нажатии «Создать» с открытым блоком PVP",
    "Лобби: Always Day больше не перекрывает длинный список дек, деку снова можно выбрать мышью",
    "Лобби: кнопка «Камуфляж» выровнена по шапке окна",
    "Карточка игрока: калибровка рейтинга больше не наезжает на соседний рейтинг",
    "Камуфляж: у Финляндии появились трофейные Т-34 и КВ",
    "Реплеи: игра больше не вылетает и не зависает при выходе из реплея",
    "Реплеи: исправлено чтение за пределами таблицы ИИ в реплеях",
    "Реплеи: исправлен вылет при просмотре (ACCESS_VIOLATION в ia:call, урон от пробивающего попадания)",
    "Реплеи: фикс REA встроен в мод и работает на 1.069 — пехота и техника больше не дёргаются, реплей идёт как бой",
    "Реплеи: исправлен вылет посреди длинного реплея (EXCEPTION_ACCESS_VIOLATION в main_loop, 8d2bb0)",
    "Отдельный xvidcore.dll больше не нужен: старый из прошлых архивов мод сам меняет на родной файл игры",
};
static const char *NEWS_EN[] = {
    "Competitive: infantry answers orders much faster, groups turn together",
    "Competitive works in multiplayer too: every player of the match needs this version and the box on",
    "Auto-run in the Shift+F7 window: infantry runs on a single right click",
    "Competitive: infantry is laid out with a plain right drag again, as in the original game, no Alt",
    "Competitive: the green ring on a right click is gone",
    "Competitive: soldiers no longer squat and freeze on the run",
    "Competitive: fixed a crash of the host's server in battle",
    "Rating: a match counts only if its results screen opened",
    "Rating: matches with a free choice of nations count too, not only Axis against Allies",
    "Rating: new rules. Left a battle: a penalty. The host closed it: he loses, the enemies win",
    "Rating: a player kicked from a battle takes no penalty, and the battle does not count",
    "Rating: fixed matches where the host sets a nation for each team",
    "My stats: the whole match history in pages of 15",
    "Leaders: pages of 100 players. Stats and leaders are kept and open at once",
    "Replays: seeking back is gone, replays no longer eat gigabytes of RAM",
    "FPS: the mod no longer slows battles down, its work takes under 1% of a frame",
    "Camouflage: fixed the \"File not found\" crash while camouflage was prepared",
    "Rating: a host closing the battle counts even when the host has no mod",
    "Rating: a player leaving before the host closes the battle is now seen: the leaver is penalised, not the host",
    "The mod works with game 1.068; every match is recorded as a replay again (in 1.068 the game stopped doing it by itself)",
    "1.068: a crash at the start of a battle fixed; on a crash the mod writes its cause to its log",
    "The mod works with game 1.069; every match is recorded as a replay again, the crash at the start of a battle fixed",
    "Replays: fixed a crash while watching a replay (Always Day no longer changes the weather in a replay)",
    "The mod's windows in the game's style: its textures and fonts",
    "PVP: fixed a crash on CREATE with the PVP block open",
    "Lobby: Always Day no longer covers a long list of decks, a deck can be picked with the mouse again",
    "Lobby: the Camouflage button lines up with the window's header",
    "Player card: the rating calibration no longer runs into the other rating",
    "Camouflage: Finland's captured T-34s and KVs are in the list",
    "Replays: the game no longer crashes or hangs when you leave a replay",
    "Replays: fixed a read past the end of the AI table in replays",
    "Replays: fixed a crash while watching (ACCESS_VIOLATION in ia:call, damage of a piercing hit)",
    "Replays: the REA fix is built into the mod and works on 1.069: infantry and vehicles no longer jitter, the replay goes like the battle",
    "Replays: fixed a crash halfway through a long replay (EXCEPTION_ACCESS_VIOLATION in main_loop, 8d2bb0)",
    "No separate xvidcore.dll any more: the mod swaps the old one of earlier packs back to the game's own file",
};

// which news the player has read: by their text, so a build with the same news stays quiet
static int news_mark() {
    unsigned h = 2166136261u;
    for (const char *s : NEWS_EN) for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return (int)(h & 0x7fffffff);
}
static bool about_shown() {
    static bool asked;
    if (!g_about_win || g_live_match || g_ctl.state != ST_IDLE || g_integrity_top <= 0) return false;
    if (!asked) {
        asked = true;
        if (online_news_seen() == news_mark()) g_about_win = false;
    }
    return g_about_win;
}

static void about_window() {
    ImGuiIO &io = ImGui::GetIO();
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(12 * k, g_integrity_top - 6 * k), ImGuiCond_Always, ImVec2(0, 1));
    ImGui::SetNextWindowSize(ImVec2(520 * k, 0), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::Begin("##goh_about", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
    bool en = lang_en();
    ImGui::TextColored(ImColor(ACCENT), "%s", TR(MOD_NAME ": что добавляет мод", MOD_NAME ": what the mod adds"));
    ImGui::PushTextWrapPos(0);
    for (const char *s : en ? ABOUT_EN : ABOUT_RU) ImGui::BulletText("%s", s);
    ImGui::Spacing();
    ImGui::TextColored(ImColor(ACCENT), TR("Что нового (%s)", "What's new (%s)"), g_mod_version);
    for (const char *s : en ? NEWS_EN : NEWS_RU) ImGui::BulletText("%s", s);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button(TR("Понятно", "Got it"))) {
        g_about_win = false;
        online_set_news_seen(news_mark());
    }
    ImGui::End();
    (void)io;
}

// the players online with the mod; the table fills the height left but `bottom`
static void online_list(float bottom) {
    static OnlinePlayer list[ONLINE_MAX];
    int state = 0;
    int n = online_copy(list, ONLINE_MAX, &state);
    bool me = g_online_consent == 1;
    if (ImGui::Checkbox(TR("Показывать меня и засчитывать мои матчи", "Show me and count my matches"), &me)) online_set_consent(me);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", CONSENT_TEXT);
    if (g_online_held) {
        ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
        ImGui::TextWrapped("%s", TR("Ваш SteamID закреплён за другим ключом (goh_mod_key.txt в Документы\\My Games\\gates of hell): напишите автору мода.",
                                   "Your SteamID is held by another key (goh_mod_key.txt in Documents\\My Games\\gates of hell): write to the mod's author."));
        ImGui::PopStyleColor();
    }
    if (state == 0) ImGui::TextDisabled("%s", TR("Загрузка...", "Loading..."));
    else {
        if (state == 2) {
            ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
            ImGui::TextUnformatted(TR("Сервер не отвечает, список может быть старым.", "The server does not answer, the list may be old."));
            ImGui::PopStyleColor();
        }
        ImGui::Text(TR("Сейчас в игре с модом: %d", "Playing with the mod now: %d"), n);
        ImGui::Separator();
        const char *my = online_my_id();
        if (ImGui::BeginTable("##players", 2, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg, ImVec2(0, -bottom))) {
            ImGui::TableSetupColumn(TR("Игрок", "Player"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(TR("Баланс", "Balance"), ImGuiTableColumnFlags_WidthFixed);
            for (int i = 0; i < n; i++) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                bool self = !strcmp(list[i].id, my);
                if (self) ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
                if (ImGui::Selectable(list[i].name)) {
                    char url[64];
                    snprintf(url, sizeof url, "steam://url/SteamIDPage/%s", list[i].id);
                    ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
                }
                if (self) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Открыть профиль в Steam", "Open the Steam profile"));
                ImGui::TableNextColumn();
                bool same = !strcmp(list[i].version, g_balance_tag);
                if (same) ImGui::TextDisabled("%s", list[i].version);
                else ImGui::TextColored(ImVec4(0.9f, 0.4f, 0.35f, 1), "%s", list[i].version);
                if (!same && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Другая версия баланса: компетитив вместе не сыграть", "Another balance version: no competitive together"));
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
}

static void online_window() {
    float k = ImGui::GetFontSize() / 18.f;
    ImGui::SetNextWindowPos(ImVec2(24 * k, 260 * k), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380 * k, 360 * k), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.92f);
    bool open = true;
    if (!ImGui::Begin(TR("Онлайн###goh_online", "Online###goh_online"), &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        g_online_win = open;
        return;
    }
    online_list(ImGui::GetFrameHeightWithSpacing());
    ImGui::TextDisabled("%s", TR("Shift+F6 — скрыть", "Shift+F6 — hide"));
    ImGui::End();
    g_online_win = open;
}

// ---- the PVP block: over the game list of the Internet page, after its PVP button (pvp.c) ---------------
// Set like the page's own list (its frame and background stay, pvp.c takes its rows and column titles off):
// the game list's font and colours (skin main_menu_dark_skin, anka 15), its 32-unit rows, and columns where
// the list has Host / Game / Map / Players.
static const ImU32 VAN_TITLE = IM_COL32(195, 195, 195, 255);    // column titles
static const ImU32 VAN_TEXT = IM_COL32(232, 229, 208, 255);     // rows
static const ImU32 VAN_HOVER = IM_COL32(235, 178, 108, 255);    // listbox item, focused
static const ImU32 VAN_HOVER_BG = IM_COL32(44, 37, 30, 200);
static const ImU32 VAN_WARN = IM_COL32(209, 120, 54, 255);      // the skin's "disabled" orange
static const float VAN_COL[4] = {0.142f, 0.438f, 0.66f, 0.882f};
static const float VAN_COL_ONLINE[4] = {0.12f, 0.37f, 0.57f, 0.78f};   // the online tab: its last title is wide

static const ImU32 VAN_TAB = IM_COL32(240, 240, 240, 255);      // the page's tabs (ДРУЗЬЯ | ПОСЛЕДНЯЯ ИГРА)
static const ImU32 VAN_TAB_OFF = IM_COL32(150, 150, 150, 255);
static const ImU32 VAN_WIN = IM_COL32(120, 200, 100, 255);

static void van_text(ImDrawList *dl, float x, float y, ImU32 col, const char *s) { dl->AddText(ImVec2(floorf(x + 0.5f), floorf(y + 0.5f)), col, s); }

// cut at the right edge of its column
static void van_cell(ImDrawList *dl, float x, float y, float w, ImU32 col, const char *s) {
    ImVec4 clip(x, y - 2, x + w, y + ImGui::GetTextLineHeight() + 2);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(floorf(x + 0.5f), floorf(y + 0.5f)), col, s, nullptr, 0, &clip);
}

static void open_profile(const char *id) {
    if (!steam_id_ok(id)) return;
    char url[64];
    snprintf(url, sizeof url, "steam://url/SteamIDPage/%s", id);
    ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

// a text of the rating server cut into lines and tab-separated fields, in place
struct Doc { static const int MAXL = 160; char text[32768]; int n; char *f[MAXL][12]; int nf[MAXL]; int state; };

static void doc_get(Doc &d, int which) {
    online_want(which);
    online_doc(which, d.text, sizeof d.text, &d.state);
    d.n = 0;
    for (char *line = d.text; *line && d.n < Doc::MAXL;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        int k = 0;
        d.f[d.n][k++] = line;
        for (char *q = line; *q && k < 12; q++) if (*q == '\t') { *q = 0; d.f[d.n][k++] = q + 1; }
        d.nf[d.n++] = k;
        if (!end) break;
        line = end + 1;
    }
}

static const char *NATIONS[5][3] = {{"ger", "Рейх", "Germany"}, {"fin", "Финляндия", "Finland"}, {"eng", "Британия", "Britain"},
                                    {"usa", "США", "USA"}, {"rus", "СССР", "USSR"}};
static const char *nation_name(const char *n) {
    for (auto &x : NATIONS) if (!strcmp(x[0], n)) return TR(x[1], x[2]);
    return n;
}
static const char *mode_name(const char *m) {
    return !strcmp(m, "battle_zones") ? TR("Зоны боевых действий", "Battle Zones") : !strcmp(m, "ammunition") ? TR("Превосходство", "Domination") : m;
}
static void mmr_text(char *out, size_t n, const char *mmr, int games) {
    if (games <= 0) snprintf(out, n, "-");
    else if (games < 10) snprintf(out, n, TR("%s (калибровка %d/10)", "%s (calibration %d/10)"), mmr, games);
    else snprintf(out, n, "%s", mmr);
}

// what every tab draws in: the block's place, its line height, rows and scale
struct Pane { ImDrawList *dl; ImVec2 p0, size; float lh, row, sx, sy; };

static int g_pvp_tab;                   // 0 online, 1 my stats, 2 leaders
static int g_board_team = 1;            // leaders: 0 one on one, 1 teams

// a row that lights up under the mouse; true when clicked
static bool van_row(const Pane &p, ImDrawList *dl, ImVec2 r0, float h, bool *hot) {
    ImGui::SetCursorScreenPos(r0);
    bool click = ImGui::InvisibleButton("##row", ImVec2(p.size.x - 10 * p.sy, h));
    *hot = ImGui::IsItemHovered();
    if (*hot) dl->AddRectFilled(r0, ImVec2(r0.x + p.size.x - 10 * p.sy, r0.y + h), VAN_HOVER_BG);
    return click;
}

static void van_empty(const Pane &p, ImDrawList *dl, ImVec2 at, const char *msg) {
    float tw = ImGui::CalcTextSize(msg).x;
    van_text(dl, at.x + (p.size.x - tw) * 0.5f, at.y + p.row * 1.5f, VAN_TITLE, msg);
}

static ID3D11ShaderResourceView *steam_avatar(const char *id_text);    // below, with the leaders

static void tab_online(const Pane &p, float top, float bottom) {
    static OnlinePlayer list[ONLINE_MAX];
    static Doc rd;
    int state = 0, n = online_copy(list, ONLINE_MAX, &state);
    const char *my = online_my_id();
    char ids[16 * 18 + 1] = "";
    for (int i = 0; i < n && i < 16; i++) { if (i) strcat(ids, ","); strcat(ids, list[i].id); }
    online_doc_ids(DOC_RATINGS, ids);
    doc_get(rd, DOC_RATINGS);
    float col[4];
    for (int i = 0; i < 4; i++) col[i] = p.p0.x + VAN_COL_ONLINE[i] * p.size.x;
    float ty = top + (p.row - p.lh) * 0.5f;
    van_text(p.dl, col[0], ty, VAN_TITLE, TR("Игрок", "Player"));
    van_text(p.dl, col[1], ty, VAN_TITLE, TR("Версия баланса", "Balance version"));
    van_text(p.dl, col[2], ty, VAN_TITLE, TR("Совместимость", "Compatibility"));
    van_text(p.dl, col[3], ty, VAN_TITLE, TR("MMR 1×1 / ком.", "MMR 1×1 / team"));
    ImGui::SetCursorScreenPos(ImVec2(p.p0.x, top + p.row));
    ImGui::BeginChild("##online", ImVec2(p.size.x, bottom - top - p.row), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(p.sy);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    if (state != 1 || n == 0) van_empty(p, dl, o, state == 0 ? TR("Загрузка...", "Loading...") : state == 2 && !n ? TR("Сервер мода не отвечает", "The mod's server does not answer") :
                                                                                       TR("Сейчас никого нет", "Nobody right now"));
    for (int i = 0; i < n; i++) {
        ImGui::PushID(i);
        ImVec2 r0(o.x, o.y + i * p.row);
        bool hot, click = van_row(p, dl, r0, p.row, &hot);
        bool self = !strcmp(list[i].id, my), same = !strcmp(list[i].version, g_balance_tag);
        float yy = r0.y + (p.row - p.lh) * 0.5f;
        ImU32 c = hot ? VAN_HOVER : VAN_TEXT;
        if (self) dl->AddRectFilled(ImVec2(r0.x + 14 * p.sx, yy + p.lh * 0.3f), ImVec2(r0.x + 20 * p.sx, yy + p.lh * 0.3f + 6 * p.sy), ACCENT);
        float av = p.row * 0.8f;                 // the player's Steam avatar, left of the name (signed in ones)
        ID3D11ShaderResourceView *img = list[i].verified ? steam_avatar(list[i].id) : nullptr;
        if (img) dl->AddImage((ImTextureID)(intptr_t)img, ImVec2(col[0], r0.y + (p.row - av) * 0.5f), ImVec2(col[0] + av, r0.y + (p.row + av) * 0.5f));
        van_cell(dl, col[0] + av + 8 * p.sx, yy, col[1] - col[0] - av - 16 * p.sx, c, list[i].name);
        van_text(dl, col[1], yy, same ? c : VAN_WARN, list[i].version);
        van_text(dl, col[2], yy, self ? VAN_TITLE : same ? c : VAN_WARN, self ? TR("это вы", "that's you") : same ? TR("можно играть компетитив", "can play competitive") : TR("другая версия", "another version"));
        const char *m1 = "-", *mt = "-";
        for (int k = 0; k < rd.n; k++)
            if (rd.nf[k] >= 3 && !strcmp(rd.f[k][0], list[i].id)) (strcmp(rd.f[k][1], "1v1") ? mt : m1) = rd.f[k][2];
        char mm[48];
        snprintf(mm, sizeof mm, "%s / %s", m1, mt);
        van_text(dl, col[3], yy, c, mm);
        if (click && list[i].verified) open_profile(list[i].id);
        ImGui::PopID();
    }
    if (n) ImGui::Dummy(ImVec2(1, 0));
    ImGui::EndChild();
}

// page numbers centred in the last `pager` pixels above bottom; a click sets page
static void draw_pager(const Pane &p, float bottom, float pager, int &page, int pages, int id) {
    if (pages < 2) return;
    // Up to 15 pages all of them; past that the first three, two either side of this one and the last three,
    // dots for the rest: < 1 2 3 ... 40 41 [42] 43 44 ... 97 98 99 >
    int list[24], n = 0;
    for (int i = 1; i <= pages && n < 22; i++)
        if (pages <= 15 || i <= 3 || i > pages - 3 || (i >= page - 2 && i <= page + 2)) {
            if (n && i - list[n - 1] > 1) list[n++] = 0;        // 0: the dots
            list[n++] = i;
        }
    char item[26][16];
    int target[26], m = 0;
    snprintf(item[m], 16, "<"); target[m++] = page > 1 ? page - 1 : 0;
    for (int i = 0; i < n; i++) { if (list[i]) snprintf(item[m], 16, "%d", list[i]); else snprintf(item[m], 16, "..."); target[m++] = list[i] == page ? 0 : list[i]; }
    snprintf(item[m], 16, ">"); target[m++] = page < pages ? page + 1 : 0;
    float gap = p.lh * 0.9f, w = 0, iw[26];
    for (int i = 0; i < m; i++) { iw[i] = ImGui::CalcTextSize(item[i]).x; w += iw[i] + (i ? gap : 0); }
    float x = p.p0.x + (p.size.x - w) * 0.5f, py = bottom - pager + (pager - p.lh) * 0.5f;
    for (int i = 0; i < m; i++) {
        bool cur = item[i][0] != '<' && item[i][0] != '>' && item[i][0] != '.' && atoi(item[i]) == page;
        ImGui::PushID(id + i);
        ImGui::SetCursorScreenPos(ImVec2(x - gap * 0.3f, py));
        bool click = ImGui::InvisibleButton("##page", ImVec2(iw[i] + gap * 0.6f, p.lh)) && target[i];
        bool hot = ImGui::IsItemHovered() && target[i];
        van_text(p.dl, x, py, cur ? ACCENT : hot ? VAN_HOVER : target[i] ? VAN_TEXT : VAN_TITLE, item[i]);
        if (click) page = target[i];
        ImGui::PopID();
        x += iw[i] + gap;
    }
}

static void tab_stats(const Pane &p, float top, float bottom) {
    static Doc d;
    static int page = 1;                        // of the history, 15 matches each
    online_doc_page(DOC_PLAYER, page);
    doc_get(d, DOC_PLAYER);
    int pages = 1, shows = -1;                   // shows: the page the text holds; another one is on its way
    for (int k = 0; k < d.n; k++)
        if (d.nf[k] >= 3 && !strcmp(d.f[k][0], "H")) {
            shows = atoi(d.f[k][1]);
            pages = atoi(d.f[k][2]) > 0 ? atoi(d.f[k][2]) : 1;
            if (page > pages && shows == page) page = pages;     // the history got shorter (a match taken out)
        }
    bool turning = shows >= 0 && shows != page;     // no H line: a server without pages, the whole list
    ImDrawList *dl = p.dl;
    float x0 = p.p0.x + 0.03f * p.size.x, y = top + (p.row - p.lh) * 0.5f;
    if (g_steam_verified != 1) {            // only for players signed in with Steam: the stats are theirs then
        van_empty(p, dl, ImVec2(p.p0.x, top), TR("Личная статистика - после входа через Steam", "Your stats - after signing in through Steam"));
        const char *b = TR("ВОЙТИ ЧЕРЕЗ STEAM", "SIGN IN THROUGH STEAM");
        float tw = ImGui::CalcTextSize(b).x, bx = p.p0.x + (p.size.x - tw) * 0.5f, by = top + p.row * 2.6f;
        ImGui::SetCursorScreenPos(ImVec2(bx, by));
        if (ImGui::InvisibleButton("##login", ImVec2(tw, p.lh))) { g_login_win = true; online_steam_login(); g_login_opened = true; }
        van_text(dl, bx, by, ImGui::IsItemHovered() ? VAN_HOVER : ACCENT, b);
        return;
    }
    if (!online_my_id()[0] || d.state != 1) {
        van_empty(p, dl, ImVec2(p.p0.x, top), d.state == 2 ? TR("Сервер мода не отвечает", "The mod's server does not answer") : TR("Загрузка...", "Loading..."));
        return;
    }
    // the two ladders
    const char *lad[2] = {"1v1", "team"}, *lad_name[2] = {TR("1 НА 1", "1 VS 1"), TR("КОМАНДЫ (2×2, 3×3)", "TEAMS (2×2, 3×3)")};
    for (int l = 0; l < 2; l++) {
        float x = x0 + l * 0.5f * p.size.x;
        van_text(dl, x, y, VAN_TITLE, lad_name[l]);
        // two lines, each kept in its half: with the calibration in it one line ran into the other ladder's
        char line[128], line2[96] = "";
        snprintf(line, sizeof line, "%s", TR("Ещё не играл", "Not played yet"));
        for (int k = 0; k < d.n; k++)
            if (d.nf[k] >= 5 && !strcmp(d.f[k][0], "L") && !strcmp(d.f[k][1], lad[l])) {
                int g = atoi(d.f[k][3]), w = atoi(d.f[k][4]);
                char mm[64];
                mmr_text(mm, sizeof mm, d.f[k][2], g);
                snprintf(line, sizeof line, "MMR %s", mm);
                snprintf(line2, sizeof line2, TR("игр %d  ·  побед %d%%", "games %d  ·  won %d%%"), g, g ? w * 100 / g : 0);
            }
        float half = 0.5f * p.size.x - 12 * p.sx;
        van_cell(dl, x, y + p.lh * 1.3f, half, VAN_TEXT, line);
        if (line2[0]) van_cell(dl, x, y + p.lh * 2.15f, half, VAN_TEXT, line2);
    }
    // by nation
    float ny = y + p.lh * 3.2f, nrow = p.lh * 1.45f;
    float nc[3] = {x0, x0 + 0.22f * p.size.x, x0 + 0.58f * p.size.x};
    van_text(dl, nc[0], ny, VAN_TITLE, TR("Нация", "Nation"));
    van_text(dl, nc[1], ny, VAN_TITLE, TR("1 на 1: MMR · игр · побед", "1 vs 1: MMR · games · won"));
    van_text(dl, nc[2], ny, VAN_TITLE, TR("Команды: MMR · игр · побед", "Teams: MMR · games · won"));
    for (int i = 0; i < 5; i++) {
        float yy = ny + (i + 1) * nrow;
        van_text(dl, nc[0], yy, VAN_TEXT, TR(NATIONS[i][1], NATIONS[i][2]));
        for (int l = 0; l < 2; l++) {
            char cell[96] = "-";
            for (int k = 0; k < d.n; k++)
                if (d.nf[k] >= 6 && !strcmp(d.f[k][0], "N") && !strcmp(d.f[k][1], lad[l]) && !strcmp(d.f[k][2], NATIONS[i][0])) {
                    int g = atoi(d.f[k][4]), w = atoi(d.f[k][5]);
                    snprintf(cell, sizeof cell, "%s  \xC2\xB7  %d  \xC2\xB7  %d%%", d.f[k][3], g, g ? w * 100 / g : 0);
                }
            van_text(dl, nc[1 + l], yy, VAN_TEXT, cell);
        }
    }
    // history
    float hy = ny + 6 * nrow + p.lh * 0.6f;
    static const float HC[7] = {0.03f, 0.13f, 0.37f, 0.43f, 0.55f, 0.67f, 0.83f};
    const char *HT[7] = {TR("Дата", "Date"), TR("Режим · карта", "Mode · map"), TR("Бой", "Size"), TR("Нация", "Nation"),
                         TR("Итог", "Result"), TR("Союзники", "Allies"), TR("Противники", "Opponents")};
    float hc[8];
    for (int i = 0; i < 7; i++) hc[i] = p.p0.x + HC[i] * p.size.x;
    hc[7] = p.p0.x + 0.99f * p.size.x;
    for (int i = 0; i < 7; i++) van_text(dl, hc[i], hy, VAN_TITLE, HT[i]);
    float pager = pages > 1 ? p.row * 1.2f : 0;  // the page numbers under the history
    ImGui::SetCursorScreenPos(ImVec2(p.p0.x, hy + p.lh * 1.4f));
    ImGui::BeginChild("##history", ImVec2(p.size.x, bottom - hy - p.lh * 1.4f - pager), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(p.sy);
    ImDrawList *hl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    float hrow = p.row * 0.85f;
    int shown = 0;
    for (int k = 0; k < d.n && !turning; k++) {
        if (d.nf[k] < 12 || strcmp(d.f[k][0], "M")) continue;
        char **f = d.f[k];
        ImGui::PushID(k);
        ImVec2 r0(o.x, o.y + shown++ * hrow);
        bool hot;
        van_row(p, hl, r0, hrow, &hot);
        float yy = r0.y + (hrow - p.lh) * 0.5f;
        ImU32 c = hot ? VAN_HOVER : VAN_TEXT;
        char date[32] = "", what[160], size[16], result[48];
        time_t t = (time_t)atoll(f[2]);
        struct tm lt;
        if (!localtime_s(&lt, &t)) strftime(date, sizeof date, "%d.%m %H:%M", &lt);
        snprintf(what, sizeof what, "%s \xC2\xB7 %s", mode_name(f[3]), f[4]);
        snprintf(size, sizeof size, "%s\xC3\x97%s", f[5], f[5]);
        int res = atoi(f[7]);                   // 2: the match counted for others, not for this player
        bool won = res == 1, rated = !strcmp(f[9], "rated");
        const char *word = res == 2 ? TR("Ничья", "Draw") : won ? TR("Победа", "Win") : TR("Поражение", "Loss");
        int delta = atoi(f[8]);
        if (rated) snprintf(result, sizeof result, "%s %+d", word, delta);
        else snprintf(result, sizeof result, TR("%s (спорный)", "%s (disputed)"), word);
        van_cell(hl, hc[0], yy, hc[1] - hc[0] - 6, c, date);
        van_cell(hl, hc[1], yy, hc[2] - hc[1] - 6, c, what);
        van_cell(hl, hc[2], yy, hc[3] - hc[2] - 6, c, size);
        van_cell(hl, hc[3], yy, hc[4] - hc[3] - 6, c, nation_name(f[6]));
        van_cell(hl, hc[4], yy, hc[5] - hc[4] - 6, !rated || res == 2 ? VAN_TITLE : won ? VAN_WIN : VAN_WARN, result);
        van_cell(hl, hc[5], yy, hc[6] - hc[5] - 6, c, f[10][0] ? f[10] : "-");
        van_cell(hl, hc[6], yy, hc[7] - hc[6] - 6, c, f[11]);
        if (hot && (f[10][0] || f[11][0])) ImGui::SetTooltip(TR("Союзники: %s\nПротивники: %s", "Allies: %s\nOpponents: %s"), f[10][0] ? f[10] : "-", f[11]);
        ImGui::PopID();
    }
    if (turning) van_text(hl, o.x + 0.03f * p.size.x, o.y + p.lh * 0.5f, VAN_TITLE, TR("Загрузка...", "Loading..."));
    else if (!shown)
        van_text(hl, o.x + 0.03f * p.size.x, o.y + p.lh * 0.5f, VAN_TITLE,
                 TR("Рейтинговых игр пока нет. Засчитываются: «Зоны боевых действий» или «Превосходство», "
                     "равные команды без ботов, от 2 минут.",
                     "No rated games yet. Rated: \"Battle Zones\" or \"Domination\", even teams without bots, 2 minutes or longer."));
    else ImGui::Dummy(ImVec2(1, 0));
    ImGui::EndChild();
    draw_pager(p, bottom, pager, page, pages, 1000);
}

// ---- Steam avatars (32x32) by SteamID, through the game's own steam_api64.dll ----------------------------------
// Steam has them at once for friends and players met lately; anyone else is asked for (RequestUserInformation)
// and looked at again a little later. Made into textures on the render thread, kept for the session.
struct Avatar { uint64_t id; ID3D11ShaderResourceView *srv; DWORD next; int tries; };
static Avatar g_avatars[256];
static int g_navatars;

static ID3D11ShaderResourceView *steam_avatar(const char *id_text) {
    uint64_t id = _strtoui64(id_text, nullptr, 10);
    if (!id || !g_dev) return nullptr;
    Avatar *a = nullptr;
    for (int i = 0; i < g_navatars && !a; i++) if (g_avatars[i].id == id) a = &g_avatars[i];
    if (!a) {
        if (g_navatars >= 256) return nullptr;
        a = &g_avatars[g_navatars++];
        *a = Avatar{id, nullptr, 0, 0};
    }
    DWORD now = GetTickCount();
    if (a->srv || a->tries >= 20 || (a->next && (int)(now - a->next) < 0)) return a->srv;
    a->tries++;
    a->next = now + 1500;
    HMODULE h = GetModuleHandleA("steam_api64.dll");
    if (!h) return nullptr;
    auto friends_if = (void *(*)())GetProcAddress(h, "SteamAPI_SteamFriends_v017");
    auto utils_if = (void *(*)())GetProcAddress(h, "SteamAPI_SteamUtils_v010");
    auto small = (int (*)(void *, uint64_t))GetProcAddress(h, "SteamAPI_ISteamFriends_GetSmallFriendAvatar");
    auto request = (bool (*)(void *, uint64_t, bool))GetProcAddress(h, "SteamAPI_ISteamFriends_RequestUserInformation");
    auto size = (bool (*)(void *, int, uint32_t *, uint32_t *))GetProcAddress(h, "SteamAPI_ISteamUtils_GetImageSize");
    auto rgba = (bool (*)(void *, int, uint8_t *, int))GetProcAddress(h, "SteamAPI_ISteamUtils_GetImageRGBA");
    void *fr = friends_if ? friends_if() : nullptr, *ut = utils_if ? utils_if() : nullptr;
    if (!fr || !ut || !small || !request || !size || !rgba) return nullptr;
    int img = small(fr, id);
    if (img <= 0) { request(fr, id, false); return nullptr; }     // not there yet: Steam fetches it
    uint32_t w = 0, hh = 0;
    if (!size(ut, img, &w, &hh) || !w || !hh || w > 256 || hh > 256) return nullptr;
    static uint8_t px[256 * 256 * 4];
    if (!rgba(ut, img, px, (int)(w * hh * 4))) return nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = hh; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {px, w * 4, 0};
    ID3D11Texture2D *tex = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, &sd, &tex))) return nullptr;
    g_dev->CreateShaderResourceView(tex, nullptr, &a->srv);
    tex->Release();
    return a->srv;
}

static void tab_leaders(const Pane &p, float top, float bottom) {
    static Doc d;
    static int pages_of[2] = {1, 1}, page_of[2] = {1, 1};     // 100 players a page, each ladder its own
    int doc = g_board_team ? DOC_BOARD_TEAM : DOC_BOARD_1V1, &page = page_of[g_board_team ? 1 : 0];
    online_doc_page(doc, page);
    doc_get(d, doc);
    int pages = 1, shows = -1;
    for (int k = 0; k < d.n; k++)
        if (d.nf[k] >= 3 && !strcmp(d.f[k][0], "H")) {
            shows = atoi(d.f[k][1]);
            pages = atoi(d.f[k][2]) > 0 ? atoi(d.f[k][2]) : 1;
            if (page > pages && shows == page) page = pages;
        }
    pages_of[g_board_team ? 1 : 0] = pages;
    bool turning = shows >= 0 && shows != page;     // no H line: a server without pages, the whole list
    ImDrawList *dl = p.dl;
    float x0 = p.p0.x + 0.03f * p.size.x, y = top + (p.row - p.lh) * 0.5f;
    // which ladder, as the page's tabs do it
    const char *names[2] = {TR("1 на 1", "1 vs 1"), TR("Команды", "Teams")};
    float x = x0;
    for (int i = 0; i < 2; i++) {
        float tw = ImGui::CalcTextSize(names[i]).x;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::PushID(100 + i);
        if (ImGui::InvisibleButton("##lad", ImVec2(tw, p.lh))) g_board_team = i;
        bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        van_text(dl, x, y, g_board_team == i ? VAN_TAB : hot ? VAN_HOVER : VAN_TAB_OFF, names[i]);
        x += tw + 14 * p.sx;
        if (!i) { van_text(dl, x - 9 * p.sx, y, VAN_TAB_OFF, "|"); }
    }
    static const float LC[5] = {0.03f, 0.10f, 0.44f, 0.70f, 0.82f};     // MMR wide: "1674 (калибровка 5/10)"
    const char *LT[5] = {"#", TR("Игрок", "Player"), "MMR", TR("Игр", "Games"), TR("Побед", "Won")};
    float lc[5];
    for (int i = 0; i < 5; i++) lc[i] = p.p0.x + LC[i] * p.size.x;
    float hy = top + p.row;
    for (int i = 0; i < 5; i++) van_text(dl, lc[i], hy + (p.row - p.lh) * 0.5f, VAN_TITLE, LT[i]);
    float pager = pages > 1 ? p.row * 1.2f : 0;
    ImGui::SetCursorScreenPos(ImVec2(p.p0.x, hy + p.row));
    ImGui::BeginChild("##board", ImVec2(p.size.x, bottom - hy - p.row - pager), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(p.sy);
    ImDrawList *bl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    const char *my = online_my_id();
    int shown = 0;
    for (int k = 0; k < d.n && !turning; k++) {
        if (d.nf[k] < 6) continue;
        char **f = d.f[k];
        ImGui::PushID(k);
        ImVec2 r0(o.x, o.y + shown++ * p.row);
        bool hot, click = van_row(p, bl, r0, p.row, &hot);
        float yy = r0.y + (p.row - p.lh) * 0.5f;
        bool self = !strcmp(f[1], my);
        ImU32 c = hot ? VAN_HOVER : self ? ACCENT : VAN_TEXT;
        int g = atoi(f[4]), w = atoi(f[5]);
        char mm[64], wr[16];
        mmr_text(mm, sizeof mm, f[3], g);
        snprintf(wr, sizeof wr, "%d%%", g ? w * 100 / g : 0);
        van_text(bl, lc[0], yy, VAN_TITLE, f[0]);
        float av = p.row * 0.8f;                 // the player's Steam avatar, left of the name
        if (ID3D11ShaderResourceView *img = steam_avatar(f[1]))
            bl->AddImage((ImTextureID)(intptr_t)img, ImVec2(lc[1], r0.y + (p.row - av) * 0.5f), ImVec2(lc[1] + av, r0.y + (p.row + av) * 0.5f));
        van_cell(bl, lc[1] + av + 8 * p.sx, yy, lc[2] - lc[1] - av - 16 * p.sx, c, f[2]);
        van_text(bl, lc[2], yy, c, mm);
        van_text(bl, lc[3], yy, c, f[4]);
        van_text(bl, lc[4], yy, c, wr);
        if (click) open_profile(f[1]);
        ImGui::PopID();
    }
    if (!shown) van_empty(p, bl, o, d.state == 0 || turning ? TR("Загрузка...", "Loading...") : d.state == 2 ? TR("Сервер мода не отвечает", "The mod's server does not answer") :
                                                                                       TR("Пока никто не сыграл рейтинговых игр", "Nobody has played rated games yet"));
    else ImGui::Dummy(ImVec2(1, 0));
    ImGui::EndChild();
    draw_pager(p, bottom, pager, page, pages, 2000);
}

// ---- MMR under each name in the lobby's player list (pvp.c lobby_rows) ------------------------------------
static const ImU32 VAN_ITEM = IM_COL32(176, 151, 121, 255);     // the skin's listbox item text

static void lobby_overlay() {
    static LobbyRow rows[16];
    static Doc d;
    int n = lobby_rows(rows, 16);
    {   // the number of lines found changing back within a moment: what blinks, in the log
        static int last_n = -1, logged;
        static DWORD last_change;
        DWORD now = GetTickCount();
        if (n != last_n) {
            if (last_n >= 0 && now - last_change < 1000 && logged++ < 20)
                rc_log("ui: lobby lines found %d -> %d after %lu ms", last_n, n, now - last_change);
            last_n = n;
            last_change = now;
        }
    }
    if (!n || g_chat_tab) return;           // our global chat is over the panel
    {   // the players asked of the server: sorted, so the same lobby is the same question whatever the lines' order
        const char *sorted[16];
        for (int i = 0; i < n; i++) sorted[i] = rows[i].id;
        for (int a = 1; a < n; a++) for (int b = a; b > 0 && strcmp(sorted[b], sorted[b - 1]) < 0; b--) { const char *t = sorted[b]; sorted[b] = sorted[b - 1]; sorted[b - 1] = t; }
        char ids[16 * 18 + 1] = "";
        for (int i = 0; i < n; i++) { if (i) strcat(ids, ","); strcat(ids, sorted[i]); }
        online_doc_ids(DOC_LOBBY, ids);
    }
    // the ladder by the lobby's size, changed only when the size has held for a second
    static int ladder_n;
    static DWORD ladder_at;
    if (n != ladder_n && (!ladder_n || GetTickCount() - ladder_at > 1000)) { ladder_n = n; }
    if (n == ladder_n) ladder_at = GetTickCount();
    doc_get(d, DOC_LOBBY);
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = g_game_font_small ? g_game_font_small : ImGui::GetFont();
    for (int i = 0; i < n; i++) {
        const LobbyRow &r = rows[i];
        float sx = io.DisplaySize.x / r.root_w, sy = io.DisplaySize.y / r.root_h, size = font->FontSize * sy;
        const char *m1 = nullptr, *mt = nullptr;
        for (int k = 0; k < d.n; k++)
            if (d.nf[k] >= 3 && !strcmp(d.f[k][0], r.id)) (strcmp(d.f[k][1], "1v1") ? mt : m1) = d.f[k][2];
        // the lobby's own ladder: two players are a 1x1, more a team game; the other one if that is all there is
        const char *m = ladder_n == 2 ? (m1 ? m1 : mt) : (mt ? mt : m1);
        char text[32];
        snprintf(text, sizeof text, "MMR %s", m ? m : d.state == 1 ? "-" : "...");
        // right under the name, in the taller line (pvp.c makes the session list's lines taller)
        ImVec2 at(floorf(r.x * sx + 0.5f), floorf((r.y + r.h + 1) * sy + 0.5f));
        if (!g_card_open && ImGui::IsMouseClicked(0) && ImGui::IsMouseHoveringRect(ImVec2(r.x * sx, r.y * sy), ImVec2((r.x + r.w) * sx, (r.y + r.h) * sy), false))
            card_open(r.id, "");
        dl->AddText(font, size, ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 200), text);
        dl->AddText(font, size, at, VAN_ITEM, text);
    }
}

// ---- global chat: in the frame our layout puts over the friends on the Internet / LAN page (pvp.c) --------
// Tabs RU / ENG on top, the messages left, who is online with the mod right; a moderator gets a menu on any
// name (right click) and the list of punishments in force.
static int g_chat_ch;                  // 0 RU, 1 EN

struct ChatEcho { char text[CHAT_TEXT]; DWORD at; long long after; bool scroll; };
static ChatEcho g_chat_echo[2];         // the message just sent, shown at once

// the line being written, and asks for it from the menu on a name
static char g_chat_text[CHAT_TEXT];
static bool g_chat_focus;               // put the keyboard in the line, the cursor at its end

// the menu on a name (right click): mention them; their Steam profile; and for a moderator, the punishments
static bool g_name_menu;                // asked for on a name or a player's cell: opened where the menu is drawn
static void chat_mod_menu(const char *id, const char *name, bool mod) {
    if (g_name_menu) { g_name_menu = false; ImGui::OpenPopup("##chatmod"); }
    if (!ImGui::BeginPopup("##chatmod")) return;
    ImGui::TextDisabled("%s", name);
    ImGui::Separator();
    // an anonymous name stays anonymous: the card would show who it is
    if (strncmp(name, "Anonymous", 9) && ImGui::Selectable(TR("Карточка игрока", "Player card"))) {
        char clean[64];
        snprintf(clean, sizeof clean, "%s", name);
        size_t n = strlen(clean);
        if (n && clean[n - 1] == ':') clean[n - 1] = 0;
        card_open(id, clean);
    }
    if (ImGui::Selectable(TR("Упомянуть", "Mention"))) {           // "@name " at the end of the line being written
        char at[ONLINE_NAME + 4];
        size_t len = strlen(g_chat_text);
        snprintf(at, sizeof at, "%s@%s ", len && g_chat_text[len - 1] != ' ' ? " " : "", name);
        if (len + strlen(at) < 300 * 3) strcat(g_chat_text, at);
        g_chat_focus = true;
    }
    if (strncmp(name, "Anonymous", 9) && ImGui::Selectable(TR("Профиль Steam", "Steam profile"))) open_profile(id);
    if (!mod) { ImGui::EndPopup(); return; }
    ImGui::Separator();
    static const int DAYS[4] = {1, 3, 7, 30};
    for (int d : DAYS) {
        char t[48];
        snprintf(t, sizeof t, TR("Замутить на %d дн.", "Mute for %d days"), d);
        if (ImGui::Selectable(t)) chat_mod("mute", id, d);
    }
    if (ImGui::Selectable(TR("Удалить его сообщения", "Delete their messages"))) chat_mod("del", id, 0);
    if (ImGui::Selectable(TR("Забанить в чате", "Ban from the chat"))) chat_mod("ban", id, 0);
    if (ImGui::Selectable(TR("Разбанить", "Unban"))) chat_mod("unban", id, 0);
    ImGui::EndPopup();
}

// a name: left click the player's card (players signed in with Steam), right click the menu
static void chat_name(const char *id, const char *name, ImU32 col, bool verified, bool mod, char *menu_id, char *menu_name) {
    ImGui::PushStyleColor(ImGuiCol_Text, verified ? col : VAN_TAB_OFF);
    ImGui::TextUnformatted(name);
    ImGui::PopStyleColor();
    if (verified && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        char clean[64];
        snprintf(clean, sizeof clean, "%s", name);
        size_t n = strlen(clean);
        if (n && clean[n - 1] == ':') clean[n - 1] = 0;
        card_open(id, clean);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        snprintf(menu_id, 18, "%s", id);
        snprintf(menu_name, ONLINE_NAME, "%s", name);
        g_name_menu = true;
    }
}

// ---- /invite: a button in the chat that takes others to the sender's lobby ---------------------------------
// The game's lobbies are Steam lobbies (SteamMatchMaking009, "+connect_lobby"): the one the player is in comes
// from steamlobby.c, and steam://joinlobby/<app>/<lobby>/<player> makes the running game join it, as accepting
// a Steam invite does. The message is "/invite <lobby id>"; the sender is the one inviting.
static uint64_t my_lobby() { return steam_lobby_now(); }

static uint32_t steam_app() {
    HMODULE h = GetModuleHandleA("steam_api64.dll");
    auto utils_if = h ? (void *(*)())GetProcAddress(h, "SteamAPI_SteamUtils_v010") : nullptr;
    auto app = h ? (uint32_t (*)(void *))GetProcAddress(h, "SteamAPI_ISteamUtils_GetAppID") : nullptr;
    void *ut = utils_if ? utils_if() : nullptr;
    uint32_t id = ut && app ? app(ut) : 0;
    return id ? id : 400750;
}

// "/invite <lobby id>": the lobby, else 0
static uint64_t invite_lobby(const char *text) {
    if (strncmp(text, "/invite ", 8)) return 0;
    const char *d = text + 8;
    size_t n = strspn(d, "0123456789");
    return n >= 15 && n <= 20 && !d[n] ? _strtoui64(d, nullptr, 10) : 0;
}

static void join_lobby(uint64_t lobby, const char *inviter) {
    if (!lobby || !steam_id_ok(inviter)) return;
    char url[96];
    snprintf(url, sizeof url, "steam://joinlobby/%u/%llu/%s", steam_app(), (unsigned long long)lobby, inviter);
    rc_log("chat: joining lobby %llu of %s", (unsigned long long)lobby, inviter);
    ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

// ---- mentions: "@name" in a message; the one named hears the game's own chat sound ---------------------------
#include "wav_quiet.h"
static void mention_sound() {
    static unsigned char *wav;
    static bool tried;
    if (!tried) {
        tried = true;
        size_t n = 0;
        wav = pvp_sound_file("gui/multi/chat.wav", &n);       // IMA ADPCM
        if (!wav) rc_log("chat: the game's chat sound not found");
        else if (unsigned char *quiet = wav_quiet(wav, n, .5f)) { free(wav); wav = quiet; }
        else rc_log("chat: the chat sound stays as loud as it is");
    }
    if (wav) PlaySoundA((LPCSTR)wav, nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// "@name" in the text, the name in any case, not inside a longer one
static bool mentions(const char *text, const char *name) {
    size_t n = strlen(name);
    if (!n) return false;
    for (const char *p = strchr(text, '@'); p; p = strchr(p + 1, '@'))
        if (!_strnicmp(p + 1, name, n) && (!p[1 + n] || p[1 + n] == ' ' || p[1 + n] == ',' || p[1 + n] == '.' || p[1 + n] == '!' ||
                                            p[1 + n] == '?' || p[1 + n] == ':'))
            return true;
    return false;
}

// Messages naming the player, in both channels, also while the chat isn't what's open: the sound at once, and the count
// on the GLOBAL CHAT tab until the chat is opened. What was there when the watch began is not counted.
static int g_mentions;
static void mention_watch() {
    static DWORD next, began;
    static long long heard[2];
    DWORD now = GetTickCount();
    if (next && (LONG)(now - next) < 0) return;
    next = now + 500;
    if (!began) began = now;
    static OnlinePlayer online[ONLINE_MAX];
    static ChatMsg msgs[CHAT_MAX];
    static ChatStatus st;
    int state = 0, on = online_copy(online, ONLINE_MAX, &state);
    const char *my = online_my_id();
    const char *name = "";
    for (int i = 0; i < on; i++) if (!strcmp(online[i].id, my)) name = online[i].name;
    bool sound = false;
    for (int ch = 0; ch < 2; ch++) {
        int n = chat_copy(ch, msgs, CHAT_MAX, &st);
        long long newest = n ? msgs[n - 1].id : 0;
        if (!heard[ch]) {
            if (n) heard[ch] = newest;
            else if (now - began > 6000) heard[ch] = 1;      // the channel is empty
            continue;
        }
        if (newest <= heard[ch]) continue;
        for (int i = 0; i < n; i++)
            if (msgs[i].id > heard[ch] && mentions(msgs[i].text, name)) { g_mentions++; sound = true; }
        heard[ch] = newest;
    }
    if (sound) mention_sound();
}

static const char *CHAT_RULES_RU[] = {
    "0. Не быть мудаком.",
    "1. Старайтесь не обсуждать других и не переходить на личности и конфликты.",
    "2. Не выкладывайте материалы жестокого, насильственного или сексуального характера.",
    "3. Ссылки удаляются, кроме discord.gg и youtube.com.",
};
static const char *CHAT_RULES_EN[] = {
    "0. Don't be a jerk.",
    "1. Try not to talk about others, get personal or start conflicts.",
    "2. No cruel, violent or sexual content.",
    "3. Links are removed, except discord.gg and youtube.com.",
};

// The lobby's chat panel: a GLOBAL CHAT tab after the game's, ours over the channel while it is on; a click on
// one of the game's tabs gives the panel back. Over the channel our chat lays itself out as the game's session
// chat does (messages left, the people in a sunken box right, the line to write in at the bottom) on the
// panel's own background: the texture of its frame (window1, MenuChat.xml), tiled at its size from the panel's
// corner as the game does.
static ID3D11ShaderResourceView *g_panel_tex;
static int g_panel_tex_w, g_panel_tex_h;
static ImVec4 g_panel_rect;             // the panel on the screen (pixels): where the tiles start

static unsigned char *tga_bgra(const unsigned char *b, size_t n, int *w_out, int *h_out);   // below, with the fonts

static ID3D11ShaderResourceView *panel_texture() {
    static bool tried;
    if (g_panel_tex || tried || !g_dev) return g_panel_tex;
    tried = true;
    size_t n = 0;
    unsigned char *t = pvp_pak_file("skin/game/frame/window1/client.tga", &n);
    int w = 0, h = 0;
    unsigned char *px = t ? tga_bgra(t, n, &w, &h) : nullptr;
    free(t);
    if (!px) { rc_log("ui: panel texture not loaded"); return nullptr; }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
    ID3D11Texture2D *tex = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&td, &sd, &tex))) {
        g_dev->CreateShaderResourceView(tex, nullptr, &g_panel_tex);
        tex->Release();
        g_panel_tex_w = w; g_panel_tex_h = h;
    }
    free(px);
    return g_panel_tex;
}

// the panel's background over a part of it (pixels), the tiles lined up with the panel's corner
static void panel_background(ImDrawList *dl, ImVec2 a, ImVec2 b, float scale) {
    dl->AddRectFilled(a, b, IM_COL32(24, 27, 29, 255));
    ID3D11ShaderResourceView *t = panel_texture();
    if (!t) return;
    float tw = g_panel_tex_w * scale, th = g_panel_tex_h * scale, ox = g_panel_rect.x, oy = g_panel_rect.y;
    dl->PushClipRect(a, b, true);
    for (float y = oy + floorf((a.y - oy) / th) * th; y < b.y; y += th)
        for (float x = ox + floorf((a.x - ox) / tw) * tw; x < b.x; x += tw)
            dl->AddImage((ImTextureID)(intptr_t)t, ImVec2(x, y), ImVec2(x + tw, y + th));
    dl->PopClipRect();
}

// a box sunk into the panel, as the game's list of people in a session
static void sunken_box(ImDrawList *dl, ImVec2 a, ImVec2 b) {
    dl->AddRectFilled(a, b, IM_COL32(10, 11, 12, 140));
    dl->AddRect(a, b, IM_COL32(58, 58, 56, 255));
}

// "multi/3v3_trenches:ammunition" as a name: "Trenches"
static void map_title(const char *map, char *out, size_t n) {
    const char *s = strrchr(map, '/');
    s = s ? s + 1 : map;
    if (s[0] >= '0' && s[0] <= '9' && s[1] == 'v' && s[3] == '_') s += 4;
    snprintf(out, n, "%.*s", (int)strcspn(s, ":"), s);
    for (char *c = out; *c; c++) if (*c == '_') *c = ' ';
    if (out[0] >= 'a' && out[0] <= 'z') out[0] -= 32;
}
// ---- a player's card: what the server knows of them, on the game's own panel ---------------------------------------------
static void card_tile(ImDrawList *dl, ImFont *font, float size, ImVec2 a, ImVec2 b, float s, const char *title, const char *big, const char *line, float bar) {
    dl->AddRectFilled(a, b, IM_COL32(10, 11, 12, 150));
    dl->AddRect(a, b, IM_COL32(58, 58, 56, 255));
    dl->AddLine(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, a.y + 1), IM_COL32(178, 135, 84, 200));
    float x = a.x + 12 * s, room = b.x - a.x - 24 * s;
    // nothing leaves its tile: "1234 (calibration 3/10)" at the big size is wider than a tile and ran over the next one
    dl->PushClipRect(a, b, true);
    dl->AddText(font, size * .9f, ImVec2(x, a.y + 9 * s), VAN_TITLE, title);
    const char *tail = strstr(big, " (");
    const char *end = tail ? tail : big + strlen(big);
    float bs = size * 1.9f, bw = font->CalcTextSizeA(bs, FLT_MAX, 0, big, end).x;
    if (bw > room && bw > 0) bs *= room / bw;           // a long name of a nation: smaller, still whole
    dl->AddText(font, bs, ImVec2(x, a.y + 27 * s), ACCENT, big, end);
    if (tail) {                                          // the parenthesis on a line of its own, small, under the number
        float ts = size * .8f, tw = font->CalcTextSizeA(ts, FLT_MAX, 0, tail + 1).x;
        if (tw > room && tw > 0) ts *= room / tw;
        dl->AddText(font, ts, ImVec2(x, a.y + 27 * s + bs + 1 * s), VAN_TITLE, tail + 1);
    }
    dl->AddText(font, size * .9f, ImVec2(x, b.y - 36 * s), VAN_TEXT, line);
    dl->PopClipRect();
    if (bar >= 0) {
        float y = b.y - 13 * s, w = b.x - a.x - 24 * s;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + 4 * s), IM_COL32(50, 48, 44, 255));
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w * bar, y + 4 * s), bar >= .5f ? VAN_WIN : VAN_WARN);
    }
}
static void card_window() {
    static bool was_open;
    if (!g_card_open) { was_open = false; return; }
    if (g_live_match || g_ctl.state != ST_IDLE) { g_card_open = false; was_open = false; return; }
    const bool opening = !was_open;                   // focus only now: taken every frame it cancels every press on a button
    was_open = true;
    online_doc_ids(DOC_CARD, g_card_id);
    static Doc d;
    doc_get(d, DOC_CARD);
    ImGuiIO &io = ImGui::GetIO();
    const float s = io.DisplaySize.y / 1080.f, W = 780 * s, H = 660 * s;
    const ImGuiWindowFlags plain = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    // the page behind goes dark; a click there closes the card
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::SetNextWindowBgAlpha(.6f);
    if (opening) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
    ImGui::Begin("##goh_card_dim", nullptr, plain | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if ((ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) g_card_open = false;
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImVec2 p0(floorf((io.DisplaySize.x - W) * .5f), floorf((io.DisplaySize.y - H) * .5f)), p1(p0.x + W, p0.y + H);
    ImGui::SetNextWindowPos(p0);
    ImGui::SetNextWindowSize(ImVec2(W, H));
    if (opening) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8 * s);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(70, 66, 60, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(110, 98, 80, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(178, 135, 84, 255));
    ImGui::Begin("##goh_card", nullptr, plain | ImGuiWindowFlags_NoBackground);
    if (g_game_font) ImGui::PushFont(g_game_font);
    ImGui::SetWindowFontScale(s);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *font = ImGui::GetFont();
    const float size = ImGui::GetFontSize(), lh = ImGui::GetTextLineHeight();
    g_panel_rect = ImVec4(p0.x, p0.y, p1.x, p1.y);
    panel_background(dl, p0, p1, s);
    dl->AddRect(ImVec2(p0.x - 1, p0.y - 1), ImVec2(p1.x + 1, p1.y + 1), IM_COL32(0, 0, 0, 255));
    dl->AddRect(p0, p1, IM_COL32(88, 80, 66, 255));
    // the head: who
    const float head = 116 * s, pad = 22 * s, av = 80 * s;
    dl->AddRectFilledMultiColor(ImVec2(p0.x + 1, p0.y + 1), ImVec2(p1.x - 1, p0.y + head), IM_COL32(44, 37, 30, 235), IM_COL32(14, 14, 13, 235), IM_COL32(14, 14, 13, 235), IM_COL32(44, 37, 30, 235));
    dl->AddLine(ImVec2(p0.x + 1, p0.y + head), ImVec2(p1.x - 1, p0.y + head), IM_COL32(178, 135, 84, 255));
    ImVec2 a0(p0.x + pad, p0.y + (head - av) * .5f), a1(a0.x + av, a0.y + av);
    ID3D11ShaderResourceView *img = steam_avatar(g_card_id);
    if (img) dl->AddImage((ImTextureID)(intptr_t)img, a0, a1);
    else dl->AddRectFilled(a0, a1, IM_COL32(24, 24, 22, 255));
    dl->AddRect(ImVec2(a0.x - 1, a0.y - 1), ImVec2(a1.x + 1, a1.y + 1), IM_COL32(178, 135, 84, 255));
    const char *name = g_card_name;
    for (int k = 0; k < d.n; k++) if (d.nf[k] >= 2 && !strcmp(d.f[k][0], "P") && d.f[k][1][0]) name = d.f[k][1];
    float nx = a1.x + 18 * s;
    dl->AddText(font, size * 1.7f, ImVec2(nx, a0.y + 4 * s), VAN_TEXT, name[0] ? name : "...");
    int all_games = 0, all_wins = 0;
    for (int k = 0; k < d.n; k++) if (d.nf[k] >= 5 && !strcmp(d.f[k][0], "L")) { all_games += atoi(d.f[k][3]); all_wins += atoi(d.f[k][4]); }
    char line[128];
    if (all_games) snprintf(line, sizeof line, TR("Рейтинговых матчей: %d  \xC2\xB7  побед %d%%", "Rated matches: %d  \xC2\xB7  won %d%%"), all_games, all_wins * 100 / all_games);
    else snprintf(line, sizeof line, "%s", d.state == 2 ? TR("Сервер мода не отвечает", "The mod's server does not answer") : d.state == 0 ? TR("Загрузка...", "Loading...") : TR("Рейтинговых матчей ещё нет", "No rated matches yet"));
    dl->AddText(font, size, ImVec2(nx, a0.y + 40 * s), VAN_TITLE, line);
    const char *steam = TR("Профиль Steam", "Steam profile");
    ImGui::SetCursorScreenPos(ImVec2(nx, a0.y + 60 * s));
    float sw = ImGui::CalcTextSize(steam).x;
    if (ImGui::InvisibleButton("##steam", ImVec2(sw, lh))) open_profile(g_card_id);
    dl->AddText(font, size, ImVec2(nx, a0.y + 60 * s), ImGui::IsItemHovered() ? VAN_HOVER : ACCENT, steam);
    ImGui::SetCursorScreenPos(ImVec2(p1.x - 34 * s, p0.y + 8 * s));
    if (ImGui::InvisibleButton("##close", ImVec2(26 * s, 26 * s))) g_card_open = false;
    bool hot = ImGui::IsItemHovered();
    ImVec2 c(p1.x - 21 * s, p0.y + 21 * s);
    dl->AddLine(ImVec2(c.x - 7 * s, c.y - 7 * s), ImVec2(c.x + 7 * s, c.y + 7 * s), hot ? VAN_HOVER : VAN_TITLE, 2 * s);
    dl->AddLine(ImVec2(c.x + 7 * s, c.y - 7 * s), ImVec2(c.x - 7 * s, c.y + 7 * s), hot ? VAN_HOVER : VAN_TITLE, 2 * s);
    // the tiles: the two ladders and the nation played most
    float ty = p0.y + head + 16 * s, th = 112 * s, gap = 12 * s, tw = (W - 2 * pad - 2 * gap) / 3;
    const char *lad[2] = {"1v1", "team"}, *lad_name[2] = {TR("1 НА 1", "1 VS 1"), TR("КОМАНДЫ", "TEAMS")};
    for (int l = 0; l < 2; l++) {
        char mm[32] = "-", sub[96];
        int g = 0, w = 0;
        for (int k = 0; k < d.n; k++)
            if (d.nf[k] >= 5 && !strcmp(d.f[k][0], "L") && !strcmp(d.f[k][1], lad[l])) { g = atoi(d.f[k][3]); w = atoi(d.f[k][4]); mmr_text(mm, sizeof mm, d.f[k][2], g); }
        if (g) snprintf(sub, sizeof sub, TR("Игр %d  \xC2\xB7  побед %d%%", "Games %d  \xC2\xB7  won %d%%"), g, w * 100 / g);
        else snprintf(sub, sizeof sub, "%s", TR("Ещё не играл", "Not played yet"));
        ImVec2 a(p0.x + pad + l * (tw + gap), ty);
        card_tile(dl, font, size, a, ImVec2(a.x + tw, ty + th), s, lad_name[l], mm, sub, g ? (float)w / g : -1);
    }
    int per_games[5] = {}, per_wins[5] = {}, fav = -1;
    for (int k = 0; k < d.n; k++)
        if (d.nf[k] >= 6 && !strcmp(d.f[k][0], "N"))
            for (int i = 0; i < 5; i++) if (!strcmp(d.f[k][2], NATIONS[i][0])) { per_games[i] += atoi(d.f[k][4]); per_wins[i] += atoi(d.f[k][5]); }
    for (int i = 0; i < 5; i++) if (per_games[i] && (fav < 0 || per_games[i] > per_games[fav])) fav = i;
    {
        char sub[96];
        if (fav >= 0) snprintf(sub, sizeof sub, TR("Игр %d  \xC2\xB7  побед %d%%", "Games %d  \xC2\xB7  won %d%%"), per_games[fav], per_wins[fav] * 100 / per_games[fav]);
        else snprintf(sub, sizeof sub, "-");
        ImVec2 a(p0.x + pad + 2 * (tw + gap), ty);
        card_tile(dl, font, size, a, ImVec2(a.x + tw, ty + th), s, TR("ЛЮБИМАЯ НАЦИЯ", "FAVOURITE NATION"), fav >= 0 ? TR(NATIONS[fav][1], NATIONS[fav][2]) : "-", sub,
                  fav >= 0 ? (float)per_wins[fav] / per_games[fav] : -1);
    }
    // the nations, by how much they were played
    float ny = ty + th + 16 * s, cw = (W - 2 * pad) / 5;
    int most = 1;
    for (int i = 0; i < 5; i++) if (per_games[i] > most) most = per_games[i];
    for (int i = 0; i < 5; i++) {
        float x = p0.x + pad + i * cw, bw = cw - 12 * s;
        char n[32];
        snprintf(n, sizeof n, "%d", per_games[i]);
        dl->AddText(font, size * .9f, ImVec2(x, ny), i == fav ? ACCENT : VAN_TITLE, TR(NATIONS[i][1], NATIONS[i][2]));
        dl->AddText(font, size * .9f, ImVec2(x + bw - ImGui::CalcTextSize(n).x * .9f, ny), VAN_TEXT, n);
        dl->AddRectFilled(ImVec2(x, ny + lh + 2 * s), ImVec2(x + bw, ny + lh + 6 * s), IM_COL32(50, 48, 44, 255));
        dl->AddRectFilled(ImVec2(x, ny + lh + 2 * s), ImVec2(x + bw * per_games[i] / most, ny + lh + 6 * s), i == fav ? ACCENT : IM_COL32(150, 130, 100, 255));
    }
    // the last matches
    float hy = ny + lh + 22 * s;
    dl->AddText(font, size, ImVec2(p0.x + pad, hy), VAN_TAB, TR("ПОСЛЕДНИЕ МАТЧИ", "LAST MATCHES"));
    float ly = hy + lh + 6 * s;
    dl->AddLine(ImVec2(p0.x + pad, ly), ImVec2(p1.x - pad, ly), IM_COL32(70, 66, 60, 255));
    static const float COL[6] = {0, .15f, .56f, .65f, .78f, 1};
    float lw = W - 2 * pad;
    ImGui::SetCursorScreenPos(ImVec2(p0.x + pad, ly + 4 * s));
    ImGui::BeginChild("##card_matches", ImVec2(lw, p1.y - ly - 16 * s), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(s);
    ImDrawList *rl = ImGui::GetWindowDrawList();
    int rows = 0;
    for (int k = 0; k < d.n; k++) {
        if (d.nf[k] < 10 || strcmp(d.f[k][0], "M")) continue;
        char **f = d.f[k];
        ImVec2 at = ImGui::GetCursorScreenPos();
        float row = lh * 1.4f;
        ImGui::PushID(k);
        ImGui::InvisibleButton("##row", ImVec2(lw - 12 * s, row));
        bool over = ImGui::IsItemHovered();
        ImGui::PopID();
        if (over) rl->AddRectFilled(at, ImVec2(at.x + lw, at.y + row), VAN_HOVER_BG);
        else if (rows & 1) rl->AddRectFilled(at, ImVec2(at.x + lw, at.y + row), IM_COL32(0, 0, 0, 50));
        char date[32] = "", what[160], fight[16], result[48];
        time_t tt = (time_t)atoll(f[2]);
        struct tm lt;
        if (!localtime_s(&lt, &tt)) strftime(date, sizeof date, "%d.%m %H:%M", &lt);
        char place[96];
        map_title(f[4], place, sizeof place);
        snprintf(what, sizeof what, "%s \xC2\xB7 %s", mode_name(f[3]), place);
        snprintf(fight, sizeof fight, "%s\xC3\x97%s", f[5], f[5]);
        int res = atoi(f[7]);                   // 2: the match counted for others, not for this player
        bool won = res == 1, rated = !strcmp(f[9], "rated");
        const char *word = res == 2 ? TR("Ничья", "Draw") : won ? TR("Победа", "Win") : TR("Поражение", "Loss");
        if (rated) snprintf(result, sizeof result, "%s %+d", word, atoi(f[8]));
        else snprintf(result, sizeof result, "%s", word);
        const char *cell[5] = {date, what, fight, nation_name(f[6]), result};
        for (int i = 0; i < 5; i++) {
            ImU32 col = i == 4 ? (!rated || res == 2 ? VAN_TITLE : won ? VAN_WIN : VAN_WARN) : over ? VAN_HOVER : VAN_TEXT;
            float x = at.x + COL[i] * lw + 6 * s;
            van_cell(rl, x, at.y + (row - lh) * .5f, (COL[i + 1] - COL[i]) * lw - 10 * s, col, cell[i]);
        }
        rows++;
    }
    if (!rows) ImGui::TextColored(ImColor(VAN_TITLE), "%s", d.state == 0 ? TR("Загрузка...", "Loading...") : TR("Матчей пока нет", "No matches yet"));
    ImGui::EndChild();
    ImGui::SetWindowFontScale(1);
    if (g_game_font) ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(3);
}

static bool lobby_chat_tab(float *x, float *y, float *w, float *h, float *rw, float *rh) {
    ChatPanel cp;
    if (g_live_match || !chat_panel(&cp)) { g_chat_tab = g_lobby_list = false; return false; }
    ImGuiIO &io = ImGui::GetIO();
    float sx = io.DisplaySize.x / cp.root_w, sy = io.DisplaySize.y / cp.root_h;
    for (int i = 0; i < cp.ntabs; i++) {
        const float *t = cp.tab[i];
        if (ImGui::IsMouseClicked(0) && ImGui::IsMouseHoveringRect(ImVec2(t[0] * sx, t[1] * sy), ImVec2((t[0] + t[2]) * sx, (t[1] + t[3]) * sy), false))
            g_chat_tab = g_lobby_list = false;
    }
    if (g_game_font) ImGui::PushFont(g_game_font);
    const char *label = TR("ГЛОБАЛЬНЫЙ ЧАТ", "GLOBAL CHAT"), *label2 = TR("СПИСОК ЛОББИ", "LOBBY LIST");
    float size = (g_game_font ? g_game_font->FontSize : ImGui::GetFontSize()) * sy;
    ImFont *font = ImGui::GetFont();
    float tab_y = cp.y, tab_h = cp.body_y - cp.y;           // the game's tabs' own strip, when they were found
    for (int i = 0; i < cp.ntabs; i++) if (cp.tab[i][3] > 0) { tab_y = cp.tab[i][1]; tab_h = cp.tab[i][3]; break; }
    float tw = font->CalcTextSizeA(size, FLT_MAX, 0, label).x, tw2 = font->CalcTextSizeA(size, FLT_MAX, 0, label2).x, gap = 12 * sx;
    float dot = 8 * sy, dot_w = g_mentions ? 2 * dot + 4 * sx : 0;      // the red circle after GLOBAL CHAT
    float lx = cp.tabs_r * sx + gap, ly = floorf((tab_y + tab_h * 0.5f) * sy - size * 0.5f + 1 * sy);
    g_panel_rect = ImVec4(cp.x * sx, cp.y * sy, (cp.x + cp.w) * sx, (cp.y + cp.h) * sy);
    ImGui::SetNextWindowPos(ImVec2(lx - gap, cp.y * sy), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(tw + tw2 + 4 * gap + dot_w, (cp.body_y - cp.y) * sy), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##goh_chat_tab", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                              ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                              ImGuiWindowFlags_NoScrollbar);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(ImVec2(lx, ly));
    if (ImGui::InvisibleButton("##gtab", ImVec2(tw, size))) { g_chat_tab = true; g_lobby_list = false; }
    bool hot = ImGui::IsItemHovered();
    float mid = (tab_y + tab_h * 0.5f) * sy, sep = floorf(lx - gap * 0.5f);
    dl->AddLine(ImVec2(sep, mid - 6 * sy), ImVec2(sep, mid + 6 * sy), IM_COL32(120, 120, 120, 255));
    dl->AddText(font, size, ImVec2(floorf(lx), ly), g_chat_tab && !g_lobby_list ? IM_COL32(255, 255, 255, 255) : hot ? VAN_HOVER : IM_COL32(200, 200, 200, 255), label);
    if (g_mentions) {
        ImVec2 at(floorf(lx + tw + 4 * sx + dot), floorf(mid));
        dl->AddCircleFilled(at, dot, IM_COL32(205, 38, 38, 255), 20);
        if (g_mentions <= 9) {              // more than nine: the circle alone
            char count[2] = {(char)('0' + g_mentions), 0};
            float ds = size * .8f;
            ImVec2 cs = font->CalcTextSizeA(ds, FLT_MAX, 0, count);
            dl->AddText(font, ds, ImVec2(floorf(at.x - cs.x * .5f), floorf(at.y - cs.y * .5f)), IM_COL32(255, 255, 255, 255), count);
        }
    }
    float lx2 = lx + tw + 2 * gap + dot_w, sep2 = floorf(lx2 - gap);
    ImGui::SetCursorScreenPos(ImVec2(lx2, ly));
    if (ImGui::InvisibleButton("##ltab", ImVec2(tw2, size))) g_chat_tab = g_lobby_list = true;
    hot = ImGui::IsItemHovered();
    dl->AddLine(ImVec2(sep2, mid - 6 * sy), ImVec2(sep2, mid + 6 * sy), IM_COL32(120, 120, 120, 255));
    dl->AddText(font, size, ImVec2(floorf(lx2), ly), g_lobby_list ? IM_COL32(255, 255, 255, 255) : hot ? VAN_HOVER : IM_COL32(200, 200, 200, 255), label2);
    ImGui::End();
    ImGui::PopStyleVar(2);
    if (g_game_font) ImGui::PopFont();
    g_chat_drawn = true;            // the tab takes its clicks
    if (!g_chat_tab) return false;
    const float rim = 4;                    // the panel's own frame: the tabs' strip starts this far in, so do we
    *x = cp.x + rim; *y = cp.body_y; *w = cp.w - 2 * rim; *h = cp.y + cp.h - cp.body_y - rim; *rw = cp.root_w; *rh = cp.root_h;
    return true;
}

// the game's marks in a name: <c(7e5be4)>[Jubilee]</c> is a colour, any other <...> is left out
static void tagged_text(ImDrawList *dl, float x, float y, ImU32 base, bool keep_base, const char *s) {
    ImU32 col = base;
    y = floorf(y + 0.5f);
    while (*s) {
        const char *e = s;
        while (*e && *e != '<') e++;
        if (e > s) {
            dl->AddText(ImVec2(floorf(x + 0.5f), y), col, s, e);
            x += ImGui::CalcTextSize(s, e).x;
        }
        if (!*e) return;
        const char *close = strchr(e, '>');
        if (!close) { dl->AddText(ImVec2(floorf(x + 0.5f), y), col, e); return; }
        unsigned c;
        if (sscanf(e, "<c(%6x)>", &c) == 1) { if (!keep_base) col = IM_COL32(c >> 16 & 255, c >> 8 & 255, c & 255, 255); }
        else if (e[1] == '/' || !strncmp(e, "<c>", 3)) col = base;
        s = close + 1;
    }
}
static bool in_list(const char *csv, const char *key) {
    size_t n = strlen(key);
    for (const char *c = csv; (c = strstr(c, key)); c += n)
        if ((c == csv || c[-1] == ',') && (c[n] == 0 || c[n] == ',')) return true;
    return false;
}
// a mode on or off in the comma list
static void toggle_mode(char *csv, size_t size, const char *key) {
    char out[400] = "", copy[400];
    snprintf(copy, sizeof copy, "%s", csv);
    bool was = false;
    for (char *m = strtok(copy, ","); m; m = strtok(nullptr, ",")) {
        if (!strcmp(m, key)) { was = true; continue; }
        snprintf(out + strlen(out), sizeof out - strlen(out), "%s%s", out[0] ? "," : "", m);
    }
    if (!was) snprintf(out + strlen(out), sizeof out - strlen(out), "%s%s", out[0] ? "," : "", key);
    snprintf(csv, size, "%s", out);
}
// LOBBY LIST: the game's list of lobbies, as on its Internet page, for a player already in a session
static void lobby_list_block(float x, float y, float w, float h, float rw, float rh) {
    lobby_list_want();
    static LobbyLine lines[LOBBY_LINES];
    static bool read_filters, no_password, no_full, by_mode;
    static char mode[400];                  // the modes wanted, a comma between; "" all
    if (!read_filters) {
        read_filters = true;
        no_password = online_list_opt("no_password"); no_full = online_list_opt("no_full"); by_mode = online_list_opt("by_mode");
        online_list_mode(mode, sizeof mode);
    }
    lobby_list_filter(no_password, mode);
    int state = 0, all = lobby_list_copy(lines, LOBBY_LINES, &state), n = 0;
    static LobbyMode modes[48];
    int mode_n = lobby_modes_copy(modes, 48);
    for (int i = 0; i < all; i++) {
        // the filter just changed: the old answer stays on screen for a moment, without what is no longer wanted
        if ((no_full && lines[i].max > 0 && lines[i].players >= lines[i].max) || (no_password && lines[i].locked) ||
            (mode[0] && !in_list(mode, lines[i].mode_key))) continue;
        lines[n++] = lines[i];
    }
    if (by_mode) std::stable_sort(lines, lines + n, [](const LobbyLine &a, const LobbyLine &b) { return strcmp(a.mode, b.mode) < 0; });
    ImGuiIO &io = ImGui::GetIO();
    float sx = io.DisplaySize.x / rw, sy = io.DisplaySize.y / rh;
    ImVec2 p0(x * sx, y * sy), size(w * sx, h * sy);
    ImGui::SetNextWindowPos(p0, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8 * sy);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(70, 66, 60, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(110, 98, 80, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(178, 135, 84, 255));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    ImGui::Begin("##goh_lobby_list", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                              ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (g_game_font) ImGui::PushFont(g_game_font);
    ImGui::SetWindowFontScale(sy);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(19, 19, 18, 255));
    float lh = ImGui::GetTextLineHeight(), row = lh * 1.45f, head = lh * 1.7f;
    static const float COL[5] = {0.04f, 0.33f, 0.51f, 0.71f, 1};
    const char *TITLES[4] = {TR("Хост", "Host"), TR("Игра", "Game"), TR("Карта", "Map"), TR("Игроки", "Players")};
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + head), IM_COL32(12, 12, 11, 255));
    for (int i = 0; i < 4; i++) van_text(dl, p0.x + COL[i] * size.x, p0.y + (head - lh) * .5f, VAN_TITLE, TITLES[i]);
    // the filters: a word at the right of the titles, a small window under it
    bool filtered = no_password || no_full || by_mode || mode[0];
    const char *word = TR("ФИЛЬТРЫ", "FILTERS");
    float fw = ImGui::CalcTextSize(word).x, fx = p0.x + size.x - fw - 12 * sx;
    ImGui::SetCursorScreenPos(ImVec2(fx - 6 * sx, p0.y));
    if (ImGui::InvisibleButton("##filters", ImVec2(fw + 12 * sx, head))) ImGui::OpenPopup("##lobbyfilters");
    bool fhot = ImGui::IsItemHovered();
    dl->AddRectFilled(ImVec2(fx - 6 * sx, p0.y), ImVec2(fx + fw + 6 * sx, p0.y + head), fhot ? VAN_HOVER_BG : IM_COL32(12, 12, 11, 255));
    van_text(dl, fx, p0.y + (head - lh) * .5f, fhot ? VAN_HOVER : filtered ? ACCENT : VAN_TITLE, word);
    // and the list at once, beside it
    const char *again = TR("ОБНОВИТЬ", "REFRESH");
    static DWORD pressed;                   // the word answers the press; the list's own turns don't show on it
    bool busy = pressed && GetTickCount() - pressed < 1000;
    float rw2 = ImGui::CalcTextSize(again).x, rx = fx - rw2 - 18 * sx;
    ImGui::SetCursorScreenPos(ImVec2(rx - 6 * sx, p0.y));
    if (ImGui::InvisibleButton("##refresh", ImVec2(rw2 + 12 * sx, head)) && !busy) { lobby_list_refresh(); pressed = GetTickCount(); }
    bool rhot = ImGui::IsItemHovered();
    if (rhot) dl->AddRectFilled(ImVec2(rx - 6 * sx, p0.y), ImVec2(rx + rw2 + 6 * sx, p0.y + head), VAN_HOVER_BG);
    van_text(dl, rx, p0.y + (head - lh) * .5f, busy ? VAN_TAB_OFF : rhot ? VAN_HOVER : VAN_TITLE, again);
    ImGui::SetNextWindowPos(ImVec2(p0.x + size.x, p0.y + head), ImGuiCond_Appearing, ImVec2(1, 0));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(24, 23, 21, 250));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(70, 66, 60, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(16, 16, 15, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(44, 37, 30, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(44, 37, 30, 255));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, ACCENT);
    ImGui::PushStyleColor(ImGuiCol_Header, VAN_HOVER_BG);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, VAN_HOVER_BG);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, VAN_HOVER_BG);
    ImGui::PushStyleColor(ImGuiCol_Text, VAN_TEXT);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * sx, 8 * sy));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
    if (ImGui::BeginPopup("##lobbyfilters")) {
        ImGui::SetWindowFontScale(sy);
        if (ImGui::Checkbox(TR("Скрыть игры с паролем", "Hide games with a password"), &no_password)) online_set_list_opt("no_password", no_password);
        if (ImGui::Checkbox(TR("Скрыть заполненные игры", "Hide full games"), &no_full)) online_set_list_opt("no_full", no_full);
        if (ImGui::Checkbox(TR("Сортировать по режиму", "Sort by mode"), &by_mode)) online_set_list_opt("by_mode", by_mode);
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextUnformatted(TR("Режимы (ничего не выбрано: все)", "Modes (none chosen: all)"));
        for (int k = 0; k < mode_n; k++) {
            bool on = in_list(mode, modes[k].key);
            ImGui::PushID(k);
            if (ImGui::Checkbox(modes[k].name, &on)) { toggle_mode(mode, sizeof mode, modes[k].key); online_set_list_mode(mode); }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(10);
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + head));
    ImGui::BeginChild("##rows", ImVec2(size.x, size.y - head), false, 0);
    ImGui::SetWindowFontScale(sy);
    ImDrawList *rl = ImGui::GetWindowDrawList();
    if (!n) {
        ImVec2 at = ImGui::GetCursorScreenPos();
        van_text(rl, at.x + COL[0] * size.x, at.y + lh * .5f, VAN_TITLE, state == 2 ? TR("Steam не ответил, пробую ещё", "Steam did not answer, trying again") :
                 state == 1 ? (filtered ? TR("С такими фильтрами лобби нет", "No lobbies with these filters") : TR("Лобби не найдено", "No lobbies found")) : TR("Загружаю список...", "Loading the list..."));
    }
    for (int i = 0; i < n; i++) {
        const LobbyLine &l = lines[i];
        ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        ImGui::InvisibleButton("##row", ImVec2(size.x - 10 * sx, row));
        bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hot && ImGui::IsMouseDoubleClicked(0) && l.id != steam_lobby_now()) join_lobby(l.id, l.owner);
        if (!ImGui::IsItemVisible()) continue;
        if (hot) rl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + row), VAN_HOVER_BG);
        char players[48];
        if (l.max_spectators > 0) snprintf(players, sizeof players, "%d/%d [%d/%d]", l.players, l.max, l.spectators, l.max_spectators);
        else snprintf(players, sizeof players, "%d/%d", l.players, l.max);
        char host[80];
        snprintf(host, sizeof host, "%s%s", l.locked ? TR("[П] ", "[P] ") : "", l.host);
        const char *text[4] = {host, l.mode, l.map, players};
        ImU32 color = hot ? VAN_HOVER : VAN_TEXT;
        if (l.mods) {                       // a modded lobby: a small plate in the margin
            float b = lh * .78f, bx = at.x + (COL[0] * size.x - b) * .5f, by = at.y + (row - b) * .5f;
            rl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + b, by + b), IM_COL32(178, 118, 50, 255), 2 * sy);
            ImVec2 ms = ImGui::CalcTextSize("M");
            float k = b * .8f / ms.y;
            rl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * k, ImVec2(floorf(bx + (b - ms.x * k) * .5f), floorf(by + (b - ms.y * k) * .5f)), IM_COL32(20, 18, 15, 255), "M");
            if (hot) ImGui::SetTooltip(TR("Модовое лобби, модов: %d", "Modded lobby, mods: %d"), l.mods);
        }
        for (int c = 0; c < 4; c++) {
            float left = at.x + COL[c] * size.x, right = at.x + COL[c + 1] * size.x - 6 * sx;
            rl->PushClipRect(ImVec2(left, at.y), ImVec2(right, at.y + row), true);
            tagged_text(rl, left, at.y + (row - lh) * .5f, color, hot, text[c]);
            rl->PopClipRect();
        }
    }
    ImGui::EndChild();
    ImGui::SetWindowFontScale(1);
    if (g_game_font) ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(3);
    g_chat_drawn = true;
}

static void chat_block() {
    float x, y, w, h, rw, rh;
    g_chat_drawn = false;
    ChatPanel lobby_panel;                                      // the lobby's panel on screen wins: the page under it can look shown
    bool panel_up = chat_panel(&lobby_panel);
    bool own_frame = !panel_up && chat_rect(&x, &y, &w, &h, &rw, &rh);   // the Internet page: our empty frame
    if ((panel_up && !g_live_match) || own_frame) { chat_want(0); chat_want(1); mention_watch(); }
    if (!own_frame && !lobby_chat_tab(&x, &y, &w, &h, &rw, &rh)) return;   // the lobby: its GLOBAL CHAT tab
    if (!own_frame && g_lobby_list) { lobby_list_block(x, y, w, h, rw, rh); return; }
    g_mentions = 0;                         // the chat is open
    chat_want(g_chat_ch);
    static ChatMsg msgs[CHAT_MAX];
    static ChatStatus st;
    static OnlinePlayer online[ONLINE_MAX];
    int n = chat_copy(g_chat_ch, msgs, CHAT_MAX, &st), ostate = 0, on = online_copy(online, ONLINE_MAX, &ostate);
    const char *my = online_my_id();
    // my name in the chat (Anonymous#### until signed in): as the online list has it
    static char my_name[ONLINE_NAME];
    for (int i = 0; i < on; i++) if (!strcmp(online[i].id, my)) snprintf(my_name, sizeof my_name, "%s", online[i].name);
    ImGuiIO &io = ImGui::GetIO();
    float sx = io.DisplaySize.x / rw, sy = io.DisplaySize.y / rh, pad = 12 * sy;
    ImVec2 p0(x * sx, y * sy), size(w * sx, h * sy);
    ImGui::SetNextWindowPos(p0, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8 * sy);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5 * sx, 3 * sy));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(70, 66, 60, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(110, 98, 80, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(178, 135, 84, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(16, 16, 15, 230));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(22, 22, 20, 230));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(22, 22, 20, 230));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(70, 66, 60, 255));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(24, 23, 21, 245));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, VAN_HOVER_BG);
    ImGui::PushStyleColor(ImGuiCol_Text, VAN_TEXT);
    ImGui::Begin("##goh_chat", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                          ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (g_game_font) ImGui::PushFont(g_game_font);
    ImGui::SetWindowFontScale(sy);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    bool lobby = !own_frame;
    float lh = ImGui::GetTextLineHeight(), row = 32 * sy, m = 10 * sy;
    if (lobby) panel_background(dl, p0, ImVec2(p0.x + size.x, p0.y + size.y), sy);
    static char menu_id[18], menu_name[ONLINE_NAME];
    bool mod = st.moderator != 0;
    float input_h = lh + 12 * sy;
    // where everything goes: the Internet page's frame has its tabs on top and the people right of a line; over
    // the lobby's panel (its own tabs above) a small row for the channel, the people in a sunken box
    float box_x0 = lobby ? floorf(p0.x + size.x * 0.705f) : floorf(p0.x + size.x * 0.7f);
    ImVec2 list0, list1, msg0, msg1, in0;
    float bans_r, tabs_y;
    if (lobby) {
        ImVec2 b0(box_x0, p0.y + m), b1(p0.x + size.x - m, p0.y + size.y - m);
        sunken_box(dl, b0, b1);
        list0 = ImVec2(b0.x + 6 * sx, b0.y + 5 * sy); list1 = ImVec2(b1.x - 3 * sx, b1.y - 5 * sy);
        tabs_y = p0.y + m;
        bans_r = b0.x - m;
        msg0 = ImVec2(p0.x + m + 4 * sx, tabs_y + lh + 8 * sy);
        in0 = ImVec2(msg0.x, b1.y - input_h);
        msg1 = ImVec2(b0.x - m, in0.y - lh - 8 * sy);       // a line for notes above the one to write in
    } else {
        tabs_y = p0.y + (row - lh) * 0.5f;
        bans_r = p0.x + size.x - pad;
        float top = p0.y + row + 6 * sy, bottom = p0.y + size.y - pad, foot = input_h + lh + 14 * sy;
        list0 = ImVec2(box_x0 + 8 * sx, top); list1 = ImVec2(p0.x + size.x - pad * 0.5f, bottom);
        msg0 = ImVec2(p0.x + pad, top); msg1 = ImVec2(box_x0 - 8 * sx, bottom - foot);
        in0 = ImVec2(msg0.x, bottom - foot + 6 * sy);
        dl->AddLine(ImVec2(p0.x + pad, p0.y + row), ImVec2(p0.x + size.x - pad, p0.y + row), IM_COL32(70, 66, 60, 255));
        dl->AddLine(ImVec2(box_x0, top), ImVec2(box_x0, bottom), IM_COL32(70, 66, 60, 255));
    }

    // the channels, as the page's own tabs (ДРУЗЬЯ | ПОСЛЕДНЯЯ ИГРА)
    const char *TABS[2] = {TR("ЧАТ RU", "CHAT RU"), TR("ЧАТ ENG", "CHAT ENG")};
    float tx = lobby ? msg0.x : p0.x + pad, ty = tabs_y;
    for (int i = 0; i < 2; i++) {
        float tw = ImGui::CalcTextSize(TABS[i]).x;
        ImGui::SetCursorScreenPos(ImVec2(tx, ty));
        ImGui::PushID(300 + i);
        if (ImGui::InvisibleButton("##ctab", ImVec2(tw, lh))) g_chat_ch = i;
        bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        van_text(dl, tx, ty, g_chat_ch == i ? VAN_TAB : hot ? VAN_HOVER : VAN_TAB_OFF, TABS[i]);
        tx += tw + 18 * sx;
        if (!i) van_text(dl, tx - 11 * sx, ty, VAN_TAB_OFF, "|");
    }
    if (mod) {          // the punishments in force, for the moderator
        char t[48];
        snprintf(t, sizeof t, TR("Наказания: %d", "Punishments: %d"), st.bans);
        float tw = ImGui::CalcTextSize(t).x, bx = bans_r - tw;
        ImGui::SetCursorScreenPos(ImVec2(bx, ty));
        if (ImGui::InvisibleButton("##bans", ImVec2(tw, lh))) ImGui::OpenPopup("##chatbans");
        van_text(dl, bx, ty, ImGui::IsItemHovered() ? VAN_HOVER : VAN_TAB_OFF, t);
        if (ImGui::BeginPopup("##chatbans")) {
            if (!st.bans) ImGui::TextDisabled("%s", TR("никого", "none"));
            for (int i = 0; i < st.bans; i++) {
                const ChatBan &b = st.ban[i];
                char when[48];
                snprintf(when, sizeof when, "%s", TR("навсегда", "for good"));
                if (!b.ban) {
                    time_t u = (time_t)b.until;
                    struct tm tmv;
                    localtime_s(&tmv, &u);
                    strftime(when, sizeof when, TR("мут до %d.%m %H:%M", "muted until %d.%m %H:%M"), &tmv);
                }
                ImGui::PushID(i);
                ImGui::Text("%s  ·  %s", b.name, b.ban ? TR("бан", "ban") : when);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Разбанить", "Unban"))) chat_mod("unban", b.sid, 0);
                ImGui::PopID();
            }
            ImGui::EndPopup();
        }
    }

    // who is online, right
    ImGui::SetCursorScreenPos(list0);
    ImGui::BeginChild("##chat_online", ImVec2(list1.x - list0.x, list1.y - list0.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(sy);
    {
        ImGui::PushStyleColor(ImGuiCol_Text, VAN_TITLE);
        ImGui::Text(TR("Онлайн: %d", "Online: %d"), on);
        ImGui::PopStyleColor();
        // MMR under each name (1x1 and teams), for players signed in with Steam: the first 16 of the list
        static Doc rd;
        char ids[16 * 18 + 1] = "";
        for (int i = 0, k = 0; i < on && k < 16; i++)
            if (online[i].verified) { if (k++) strcat(ids, ","); strcat(ids, online[i].id); }
        online_doc_ids(DOC_CHAT, ids);
        doc_get(rd, DOC_CHAT);
        ImFont *small = g_game_font_small ? g_game_font_small : ImGui::GetFont();
        float small_size = small->FontSize * sy, av = lh + small_size + 2 * sy;
        for (int i = 0; i < on; i++) {
            ImGui::PushID(i);
            ImVec2 c = ImGui::GetCursorScreenPos();
            ID3D11ShaderResourceView *img = online[i].verified ? steam_avatar(online[i].id) : nullptr;
            if (img) ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)img, c, ImVec2(c.x + av, c.y + av));
            else ImGui::GetWindowDrawList()->AddRect(c, ImVec2(c.x + av, c.y + av), IM_COL32(70, 66, 60, 255));
            ImGui::SetCursorScreenPos(ImVec2(c.x + av + 6 * sx, c.y + 1 * sy));
            chat_name(online[i].id, online[i].name, !strcmp(online[i].id, my) ? ACCENT : VAN_TEXT, online[i].verified, mod, menu_id, menu_name);
            if (online[i].verified) {
                const char *m1 = "-", *mt = "-";
                for (int k = 0; k < rd.n; k++)
                    if (rd.nf[k] >= 3 && !strcmp(rd.f[k][0], online[i].id)) (strcmp(rd.f[k][1], "1v1") ? mt : m1) = rd.f[k][2];
                char mm[48];
                snprintf(mm, sizeof mm, "%s / %s", m1, mt);
                ImVec2 at(floorf(c.x + av + 6 * sx), floorf(c.y + lh + 1 * sy));
                ImGui::GetWindowDrawList()->AddText(small, small_size, at, VAN_ITEM, mm);
                if (ImGui::IsMouseHoveringRect(at, ImVec2(at.x + small->CalcTextSizeA(small_size, FLT_MAX, 0, mm).x, at.y + small_size)))
                    ImGui::SetTooltip("%s", TR("MMR: 1×1 / команды", "MMR: 1×1 / teams"));
            }
            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
                ImGui::IsMouseHoveringRect(c, ImVec2(c.x + ImGui::GetContentRegionAvail().x, c.y + av + 4 * sy))) {
                snprintf(menu_id, 18, "%s", online[i].id);
                snprintf(menu_name, ONLINE_NAME, "%s", online[i].name);
                g_name_menu = true;
            }
            ImGui::SetCursorScreenPos(ImVec2(c.x, c.y + av + 4 * sy));
            ImGui::Dummy(ImVec2(1, 0));
            ImGui::PopID();
        }
        chat_mod_menu(menu_id, menu_name, mod);
    }
    ImGui::EndChild();

    // the messages
    float mx = msg0.x, mw = msg1.x - msg0.x;
    ImGui::SetCursorScreenPos(msg0);
    ImGui::BeginChild("##chat_msgs", ImVec2(mw, msg1.y - msg0.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(sy);
    {
        static long long last_id[2];
        bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4;
        if (st.banned) ImGui::TextColored(ImColor(VAN_WARN), "%s", TR("Вы забанены в глобальном чате.", "You are banned from the global chat."));
        else if (st.state == 0 && !n) ImGui::TextColored(ImColor(VAN_TITLE), "%s", TR("Загрузка...", "Loading..."));
        else if (st.state == 2 && !n) ImGui::TextColored(ImColor(VAN_WARN), "%s", TR("Сервер мода не отвечает", "The mod's server does not answer"));
        if (!st.banned) {           // the rules, at the top: only here, every game
            ImGui::TextColored(ImColor(ACCENT), "%s", TR("Правила чата", "Chat rules"));
            ImGui::PushStyleColor(ImGuiCol_Text, VAN_TITLE);
            for (const char *r : lang_en() ? CHAT_RULES_EN : CHAT_RULES_RU) ImGui::TextWrapped("%s", r);
            ImGui::PopStyleColor();
            ImGui::Dummy(ImVec2(1, 4 * sy));
        }
        if (!st.banned && !n && st.state == 1) ImGui::TextColored(ImColor(VAN_TITLE), "%s", TR("Пока тихо. Сообщения стираются каждые два часа.", "Quiet so far. Messages are wiped every two hours."));
        for (int i = 0; i < n; i++) {
            const ChatMsg &m = msgs[i];
            ImGui::PushID((int)m.id);
            time_t t = (time_t)(m.at_ms / 1000);
            struct tm tmv;
            localtime_s(&tmv, &t);
            char hm[8];
            strftime(hm, sizeof hm, "%H:%M", &tmv);
            ImGui::TextColored(ImColor(VAN_TAB_OFF), "%s", hm);
            ImGui::SameLine();
            char nm[ONLINE_NAME + 2];
            snprintf(nm, sizeof nm, "%s:", m.name);
            chat_name(m.sid, nm, !strcmp(m.sid, my) ? ACCENT : VAN_HOVER, m.verified, mod, menu_id, menu_name);
            if (mod && !strcmp(menu_id, m.sid)) snprintf(menu_name, sizeof menu_name, "%s", m.name);
            ImGui::SameLine();
            if (uint64_t lobby = invite_lobby(m.text)) {       // an invite: a button to the sender's lobby
                if (!strcmp(m.sid, my)) ImGui::TextColored(ImColor(VAN_TAB_OFF), "%s", TR("приглашает в своё лобби", "invites to their lobby"));
                else if (ImGui::SmallButton(TR("Войти в лобби", "Join lobby"))) join_lobby(lobby, m.sid);
            } else if (my_name[0] && mentions(m.text, my_name)) {
                ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);       // naming me: in the accent colour
                ImGui::TextWrapped("%s", m.text);
                ImGui::PopStyleColor();
            } else
                ImGui::TextWrapped("%s", m.text);
            ImGui::PopID();
        }
        // what was just sent, until the server's copy comes back
        ChatEcho &echo = g_chat_echo[g_chat_ch];
        if (echo.text[0]) {
            bool back = st.sent[0] || GetTickCount() - echo.at > 15000;
            for (int i = 0; i < n; i++) back |= msgs[i].id > echo.after && !strcmp(msgs[i].sid, my);
            if (back) echo.text[0] = 0;
            else {
                time_t t = time(nullptr);
                struct tm tmv;
                localtime_s(&tmv, &t);
                char hm[8], nm[ONLINE_NAME + 2];
                strftime(hm, sizeof hm, "%H:%M", &tmv);
                snprintf(nm, sizeof nm, "%s:", my_name);
                ImGui::TextColored(ImColor(VAN_TAB_OFF), "%s", hm);
                ImGui::SameLine();
                ImGui::TextColored(ImColor(ACCENT), "%s", nm);
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, VAN_TITLE);
                ImGui::TextWrapped("%s", echo.text);
                ImGui::PopStyleColor();
                if (echo.scroll) { echo.scroll = false; ImGui::SetScrollHereY(1.0f); }
            }
        }
        chat_mod_menu(menu_id, menu_name, mod);
        long long newest = n ? msgs[n - 1].id : 0;
        if (newest != last_id[g_chat_ch] && (at_end || !last_id[g_chat_ch])) ImGui::SetScrollHereY(1.0f);
        last_id[g_chat_ch] = newest;
    }
    ImGui::EndChild();

    // writing
    char *text = g_chat_text;
    const size_t text_size = sizeof g_chat_text;
    float iy = in0.y;
    ImGui::SetCursorScreenPos(ImVec2(mx, iy));
    ImGui::SetNextItemWidth(mw);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6 * sx, 6 * sy));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    bool can = !st.banned && !st.muted_until && g_online_consent == 1;
    ImGui::BeginDisabled(!can);
    if (g_chat_focus && can) ImGui::SetKeyboardFocusHere();
    bool to_end = g_chat_focus;
    g_chat_focus = false;
    bool enter = ImGui::InputTextWithHint("##chat_in", can ? TR("Сообщение, Enter - отправить. /invite - позвать в своё лобби", "Message, Enter to send. /invite - invite to your lobby") : "", text, 300 * 3 + 1,
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways,
                                          [](ImGuiInputTextCallbackData *d) -> int {      // after a mention: cursor at the end
                                              if (*(bool *)d->UserData) { d->CursorPos = d->SelectionStart = d->SelectionEnd = d->BufTextLen; *(bool *)d->UserData = false; }
                                              return 0;
                                          }, &to_end);
    ImGui::EndDisabled();
    ImGui::PopStyleVar(2);
    static char local_note[160];
    if (enter) {
        if (!strcmp(text, "/invite") || !strcmp(text, "/инвайт")) {      // the player's own lobby, put in by us
            uint64_t lobby = my_lobby();
            rc_log("chat: /invite, lobby %llu", (unsigned long long)lobby);
            if (lobby) { snprintf(text, text_size, "/invite %llu", (unsigned long long)lobby); local_note[0] = 0; }
            else { snprintf(local_note, sizeof local_note, "%s", TR("Не вижу вашего лобби: зайдите в лобби игры и повторите /invite", "Can't see your lobby: join a game lobby and try /invite again")); text[0] = 0; }
        } else
            local_note[0] = 0;
        if (text[0]) {
            chat_send(g_chat_ch, text);
            ChatEcho &echo = g_chat_echo[g_chat_ch];
            if (strncmp(text, "/invite", 7)) snprintf(echo.text, sizeof echo.text, "%s", text);
            echo.at = GetTickCount(); echo.after = n ? msgs[n - 1].id : 0; echo.scroll = true;
        }
        text[0] = 0;
        ImGui::SetKeyboardFocusHere(-1);         // stay in the line for the next one
    }
    char note[128] = "";
    if (g_online_consent != 1) snprintf(note, sizeof note, "%s", TR("Чтобы писать, включите \"Показывать меня\" во вкладке PVP", "To write, turn on \"Show me\" in the PVP tab"));
    else if (st.banned) snprintf(note, sizeof note, "%s", TR("Вы забанены в чате", "You are banned from the chat"));
    else if (st.muted_until) {
        time_t u = (time_t)st.muted_until;
        struct tm tmv;
        localtime_s(&tmv, &u);
        strftime(note, sizeof note, TR("Вам запрещено писать до %d.%m %H:%M", "You may not write until %d.%m %H:%M"), &tmv);
    } else if (local_note[0]) snprintf(note, sizeof note, "%s", local_note);
    else if (st.sent[0]) snprintf(note, sizeof note, "%s", st.sent);
    else if (g_steam_verified != 1) snprintf(note, sizeof note, "%s", TR("Вы пишете как Anonymous: войдите через Steam (вкладка PVP > Моя статистика)",
                                              "You write as Anonymous: sign in through Steam (PVP tab > My stats)"));
    if (note[0]) {
        ImVec4 clip(mx, 0, mx + mw, io.DisplaySize.y);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(floorf(mx), floorf(lobby ? iy - lh - 4 * sy : iy + input_h + 4 * sy)), VAN_WARN, note,
                    nullptr, 0, &clip);
    }

    ImGui::SetWindowFontScale(1);
    if (g_game_font) ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleColor(11);
    ImGui::PopStyleVar(4);
    g_chat_drawn = true;
}

static void pvp_block() {
    float x, y, w, h, head, rw, rh;
    g_pvp_drawn = false;
    if (!g_pvp_on || !pvp_rect(&x, &y, &w, &h, &head, &rw, &rh)) return;
    ImGuiIO &io = ImGui::GetIO();
    float sx = io.DisplaySize.x / rw, sy = io.DisplaySize.y / rh;
    ImVec2 p0(x * sx, y * sy), size(w * sx, h * sy);
    ImGui::SetNextWindowPos(p0, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8 * sy);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(70, 66, 60, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(110, 98, 80, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(178, 135, 84, 255));
    ImGui::Begin("##goh_pvp", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (g_game_font) ImGui::PushFont(g_game_font);
    ImGui::SetWindowFontScale(sy);
    Pane p = {ImGui::GetWindowDrawList(), p0, size, ImGui::GetTextLineHeight(), 32 * sy, sx, sy};
    ImDrawList *dl = p.dl;
    float lh = p.lh, row = p.row, top = head * sy;
    float col0 = p0.x + VAN_COL[0] * size.x;

    // the tabs, where the page has its column titles
    const char *TABS[3] = {TR("ОНЛАЙН", "ONLINE"), TR("МОЯ СТАТИСТИКА", "MY STATS"), TR("ЛИДЕРЫ", "LEADERS")};
    float tx = p0.x + 0.03f * size.x, ty = p0.y + (top > lh ? (top - lh) * 0.5f : 0);
    for (int i = 0; i < 3; i++) {
        float tw = ImGui::CalcTextSize(TABS[i]).x;
        ImGui::SetCursorScreenPos(ImVec2(tx, ty));
        ImGui::PushID(200 + i);
        if (ImGui::InvisibleButton("##tab", ImVec2(tw, lh))) g_pvp_tab = i;
        bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        van_text(dl, tx, ty, g_pvp_tab == i ? VAN_TAB : hot ? VAN_HOVER : VAN_TAB_OFF, TABS[i]);
        tx += tw + 18 * sx;
        if (i < 2) van_text(dl, tx - 11 * sx, ty, VAN_TAB_OFF, "|");
    }

    float foot = row, content = p0.y + top, bottom = p0.y + size.y - foot;
    if (g_pvp_tab == 0) tab_online(p, content, bottom);
    else if (g_pvp_tab == 1) tab_stats(p, content, bottom);
    else tab_leaders(p, content, bottom);

    // bottom line: the server, our consent
    int state = 0;
    float fy = p0.y + size.y - foot + (foot - lh) * 0.5f;
    char line[160];
    static OnlinePlayer all[ONLINE_MAX];
    int online_n = online_copy(all, ONLINE_MAX, &state);
    if (g_online_held) snprintf(line, sizeof line, "%s", TR("Ваш SteamID закреплён за другим ключом: напишите автору мода", "Your SteamID is held by another key: write to the mod's author"));
    else snprintf(line, sizeof line, state == 2 ? TR("С модом онлайн: %d  ·  сервер не отвечает", "Online with the mod: %d  ·  the server does not answer") :
                                                  TR("С модом онлайн: %d", "Online with the mod: %d"), online_n);
    van_text(dl, col0, fy, state == 2 || g_online_held ? VAN_WARN : VAN_TITLE, line);
    const char *me_txt = TR("Показывать меня и засчитывать мои матчи", "Show me and count my matches");
    float box = lh * 0.7f, mw = ImGui::CalcTextSize(me_txt).x;
    ImVec2 b0(p0.x + VAN_COL[2] * size.x, fy + (lh - box) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(b0.x, fy));
    bool me = g_online_consent == 1;
    if (ImGui::InvisibleButton("##me", ImVec2(box + 8 * sx + mw, lh))) online_set_consent(!me);
    bool hot = ImGui::IsItemHovered();
    if (hot) ImGui::SetTooltip("%s", CONSENT_TEXT);
    dl->AddRect(b0, ImVec2(b0.x + box, b0.y + box), hot ? VAN_HOVER : VAN_TITLE);
    if (me) dl->AddRectFilled(ImVec2(b0.x + 3 * sy, b0.y + 3 * sy), ImVec2(b0.x + box - 3 * sy, b0.y + box - 3 * sy), ACCENT);
    van_text(dl, b0.x + box + 8 * sx, fy, hot ? VAN_HOVER : VAN_TITLE, me_txt);

    ImGui::SetWindowFontScale(1);
    if (g_game_font) ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(3);
    g_pvp_drawn = true;
}

// ---- the game's own font (a BMFont: .fnt + a 32-bit RLE .tga in interface.pak), for blocks set in its pages ----
// Glyphs are packed into the texture's channels (each glyph's chnl: 1 blue, 2 green, 4 red, 8 alpha). They go
// into ImGui's atlas as custom glyphs, their pixels copied in once the atlas is built.
struct GameGlyph { int rect, x, y, w, h, chnl, tex; };
static unsigned char *g_font_tex[8];        // each font's texture, BGRA, top row first, until the atlas has them
static int g_font_tex_w[8], g_font_texs;
static ImVector<GameGlyph> g_game_glyphs;

static unsigned char *tga_bgra(const unsigned char *b, size_t n, int *w_out, int *h_out) {
    if (n < 18 || (b[2] != 2 && b[2] != 10) || b[16] != 32 || b[1]) return nullptr;
    int w = b[12] | b[13] << 8, h = b[14] | b[15] << 8;
    size_t need = (size_t)w * h * 4, p = 18 + b[0], got = 0;
    unsigned char *out = (unsigned char *)malloc(need);
    if (!out) return nullptr;
    while (got < need) {
        if (b[2] == 2) { if (p + need > n) break; memcpy(out, b + p, need); got = need; break; }
        if (p >= n) break;
        int c = b[p++], k = (c & 0x7f) + 1;
        if (c & 0x80) { if (p + 4 > n) break; for (int i = 0; i < k && got < need; i++, got += 4) memcpy(out + got, b + p, 4); p += 4; }
        else { size_t m = (size_t)k * 4; if (p + m > n || got + m > need) break; memcpy(out + got, b + p, m); got += m; p += m; }
    }
    if (got < need) { free(out); return nullptr; }
    if (!(b[17] & 0x20))                    // bottom row first: turn it over
        for (int y = 0; y < h / 2; y++)
            for (int x = 0; x < w * 4; x++) { unsigned char t = out[y * w * 4 + x]; out[y * w * 4 + x] = out[(h - 1 - y) * w * 4 + x]; out[(h - 1 - y) * w * 4 + x] = t; }
    *w_out = w; *h_out = h;
    return out;
}

static ImFont *add_game_font(ImFontAtlas *atlas, const char *name) {
    char path[64];
    size_t fn = 0, tn = 0;
    snprintf(path, sizeof path, "font/%s.fnt", name);
    unsigned char *f = pvp_pak_file(path, &fn);
    if (!f || fn < 4 || memcmp(f, "BMF\x03", 4)) { free(f); return nullptr; }
    int line = 0, tw = 0, th = 0;
    const unsigned char *chars = nullptr;
    size_t nchars = 0;
    char page[64] = "";
    for (size_t p = 4; p + 5 <= fn;) {
        int type = f[p];
        uint32_t len;
        memcpy(&len, f + p + 1, 4);
        const unsigned char *blk = f + p + 5;
        if (p + 5 + len > fn) break;
        if (type == 2 && len >= 2) line = blk[0] | blk[1] << 8;
        if (type == 3) snprintf(page, sizeof page, "font/%.*s", (int)strnlen((const char *)blk, len), (const char *)blk);
        if (type == 4) { chars = blk; nchars = len / 20; }
        p += 5 + len;
    }
    unsigned char *t = page[0] && g_font_texs < 8 ? pvp_pak_file(page, &tn) : nullptr;
    unsigned char *tex = t ? tga_bgra(t, tn, &tw, &th) : nullptr;
    free(t);
    if (!tex || !chars || line <= 0) { free(tex); free(f); rc_log("ui: game font %s not loaded", name); return nullptr; }
    int ti = g_font_texs++;
    g_font_tex[ti] = tex;
    g_font_tex_w[ti] = tw;
    int before = g_game_glyphs.Size;
    ImFontConfig cfg;
    cfg.SizePixels = (float)line;
    static const ImWchar none[] = {0x20, 0x20, 0};
    cfg.GlyphRanges = none;
    snprintf(cfg.Name, sizeof cfg.Name, "%s", name);
    ImFont *font = atlas->AddFontDefault(&cfg);
    for (size_t i = 0; i < nchars; i++) {
        const unsigned char *c = chars + i * 20;
        uint32_t id;
        uint16_t x, y, w, h;
        int16_t xo, yo, adv;
        memcpy(&id, c, 4); memcpy(&x, c + 4, 2); memcpy(&y, c + 6, 2); memcpy(&w, c + 8, 2); memcpy(&h, c + 10, 2);
        memcpy(&xo, c + 12, 2); memcpy(&yo, c + 14, 2); memcpy(&adv, c + 16, 2);
        if (id > 0xffff || c[18] != 0 || x + w > tw || y + h > th) continue;
        GameGlyph g = {atlas->AddCustomRectFontGlyph(font, (ImWchar)id, w ? w : 1, h ? h : 1, adv, ImVec2(xo, yo)), x, y, w, h, c[19], ti};
        g_game_glyphs.push_back(g);
    }
    free(f);
    rc_log("ui: game font %s, %d glyphs", name, g_game_glyphs.Size - before);
    return font;
}

// once the atlas is built: the glyphs' pixels, white with the game's coverage as alpha
static void fill_game_glyphs(ImFontAtlas *atlas) {
    if (!g_font_texs) return;
    unsigned char *px;
    int w, h;
    atlas->GetTexDataAsRGBA32(&px, &w, &h);
    for (const GameGlyph &g : g_game_glyphs) {
        const ImFontAtlasCustomRect *r = atlas->GetCustomRectByIndex(g.rect);
        int ch = g.chnl == 1 ? 0 : g.chnl == 2 ? 1 : g.chnl == 4 ? 2 : 3;
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                const unsigned char *s = g_font_tex[g.tex] + ((size_t)(g.y + y) * g_font_tex_w[g.tex] + g.x + x) * 4;
                unsigned char a = g.chnl == 15 ? s[3] : s[ch];
                ((ImU32 *)px)[(size_t)(r->Y + y) * w + r->X + x] = IM_COL32(255, 255, 255, a);
            }
    }
    for (int i = 0; i < g_font_texs; i++) { free(g_font_tex[i]); g_font_tex[i] = nullptr; }
    g_font_texs = 0;
}


// ---- the game's own UI textures (interface.pak skin/game/...), drawn through ImGui's skin hooks -------------------
// window: the dotted cloth of frame/window/client.tga tiled, its header.tga band across the title; buttons: the
// three states of button/window/medium_*.tga (dark band, gold cloth under the mouse, gold lines pressed); checkboxes
// checkbox_00..03; the scrollbar's gold grip v_point_*.png; separators listbox/separator.tga.
extern "C" unsigned char *stbi_load_from_memory(const unsigned char *, int, int *, int *, int *, int);
extern "C" void stbi_image_free(void *);
struct SkinTex { ID3D11ShaderResourceView *srv; int w, h; };
enum { SK_CLIENT, SK_HEADER, SK_BTN0, SK_BTN1, SK_BTN2, SK_CHK_ON, SK_CHK_ON_HOT, SK_CHK_OFF, SK_CHK_OFF_HOT, SK_GRIP, SK_GRIP_HOT,
       SK_SEP, SK_COUNT };
static const char *SKIN_FILES[SK_COUNT] = {
    "skin/game/frame/window/client.tga", "skin/game/frame/window/header.tga",
    "skin/game/button/window/medium_00.tga", "skin/game/button/window/medium_01.tga", "skin/game/button/window/medium_02.tga",
    "skin/game/checkbox/checkbox_00.tga", "skin/game/checkbox/checkbox_01.tga", "skin/game/checkbox/checkbox_02.tga",
    "skin/game/checkbox/checkbox_03.tga", "skin/game/scrollbar/v_point_00.png", "skin/game/scrollbar/v_point_01.png",
    "skin/game/listbox/separator.tga"};
static SkinTex g_skin[SK_COUNT];
static bool g_skin_tried;

static void skin_load() {
    if (g_skin_tried || !g_dev) return;
    g_skin_tried = true;
    int got = 0;
    for (int i = 0; i < SK_COUNT; i++) {
        size_t n = 0;
        unsigned char *f = pvp_pak_file(SKIN_FILES[i], &n);
        if (!f) continue;
        int w = 0, h = 0, comp = 0;
        unsigned char *px;
        DXGI_FORMAT fmt;
        bool png = strstr(SKIN_FILES[i], ".png") != nullptr;
        if (png) { px = stbi_load_from_memory(f, (int)n, &w, &h, &comp, 4); fmt = DXGI_FORMAT_R8G8B8A8_UNORM; }
        else { px = tga_bgra(f, n, &w, &h); fmt = DXGI_FORMAT_B8G8R8A8_UNORM; }
        free(f);
        if (!px) continue;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
        ID3D11Texture2D *tex = nullptr;
        if (SUCCEEDED(g_dev->CreateTexture2D(&td, &sd, &tex))) {
            g_dev->CreateShaderResourceView(tex, nullptr, &g_skin[i].srv);
            tex->Release();
            g_skin[i].w = w; g_skin[i].h = h;
            got++;
        }
        if (png) stbi_image_free(px); else free(px);
    }
    rc_log("ui: %d of %d skin textures of the game", got, (int)SK_COUNT);
}
static bool sk(int i) { skin_load(); return g_skin[i].srv != nullptr; }
static ImTextureID skid(int i) { return (ImTextureID)g_skin[i].srv; }

// the cloth tiled from a's corner, cut at b, at the given strength
static void skin_tile(ImDrawList *dl, int i, ImVec2 a, ImVec2 b, int alpha) {
    float tw = (float)g_skin[i].w, th = (float)g_skin[i].h;
    dl->PushClipRect(a, b, true);
    for (float y = a.y; y < b.y; y += th)
        for (float x = a.x; x < b.x; x += tw) {
            float w = ImMin(tw, b.x - x), h = ImMin(th, b.y - y);
            dl->AddImage(skid(i), ImVec2(x, y), ImVec2(x + w, y + h), ImVec2(0, 0), ImVec2(w / tw, h / th), IM_COL32(255, 255, 255, alpha));
        }
    dl->PopClipRect();
}

static bool skin_window_bg(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, ImU32 col) {
    int alpha = (col >> IM_COL32_A_SHIFT) & 0xff;
    if (alpha < 8) return false;                        // a see-through window of ours over the game's page
    dl->AddRectFilled(a, b, col);
    if (sk(SK_CLIENT)) skin_tile(dl, SK_CLIENT, a, b, alpha);
    return true;
}
static bool skin_title_bg(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, bool active) {
    dl->AddRectFilled(a, b, IM_COL32(18, 18, 17, 250));
    if (sk(SK_CLIENT)) skin_tile(dl, SK_CLIENT, a, b, 200);
    if (sk(SK_HEADER)) dl->AddImage(skid(SK_HEADER), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, active ? 255 : 150));
    return true;
}
static bool skin_button(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, bool hovered, bool held) {
    int i = held ? SK_BTN2 : hovered ? SK_BTN1 : SK_BTN0;
    if (!sk(i)) return false;
    dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 120));
    dl->AddImage(skid(i), a, b);
    dl->AddRect(a, b, hovered ? IM_COL32(178, 135, 84, 170) : IM_COL32(74, 70, 62, 150));
    return true;
}
static bool skin_checkbox(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, bool checked, bool hovered) {
    int i = checked ? (hovered ? SK_CHK_ON_HOT : SK_CHK_ON) : (hovered ? SK_CHK_OFF_HOT : SK_CHK_OFF);
    if (!sk(i)) return false;
    dl->AddImage(skid(i), a, b);
    return true;
}
static bool skin_scroll_grab(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, bool vertical, bool hovered, bool held) {
    int i = hovered || held ? SK_GRIP_HOT : SK_GRIP;
    if (!vertical || !sk(i)) return false;
    dl->AddImage(skid(i), a, b);
    return true;
}
static bool skin_separator(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b) {
    if (!sk(SK_SEP)) return false;
    dl->AddImage(skid(SK_SEP), a, ImVec2(b.x, ImMax(b.y, a.y + 1)));
    return true;
}

// The game's menu skin (gamelogic.pak set/registry/main_menu_dark_skin.inc): dialogs 23,23,23 with a 20,20,20 frame,
// anka text, list rows 176,151,121 that turn 235,178,108 on 44,37,30 under the mouse, gold 178,135,84 / 216,164,104
// for what is hovered and pressed, inputs on near-black with 176,151,121 selection. Square corners, hairline borders.
static void goh_skin(float scale) {
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = st.ChildRounding = st.FrameRounding = st.PopupRounding = 0;
    st.ScrollbarRounding = st.GrabRounding = st.TabRounding = 0;
    st.WindowBorderSize = 1; st.ChildBorderSize = 1; st.PopupBorderSize = 1; st.FrameBorderSize = 1;
    st.WindowPadding = ImVec2(10, 8);
    st.FramePadding = ImVec2(6, 4);
    st.ItemSpacing = ImVec2(8, 5);
    st.ScrollbarSize = 10;
    st.GrabMinSize = 8;
    st.WindowTitleAlign = ImVec2(0, 0.5f);
    st.ScaleAllSizes(scale);
    auto c = [](int r, int g, int b, int a = 255) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, a / 255.f); };
    ImVec4 *k = st.Colors;
    k[ImGuiCol_Text] = c(220, 216, 206);
    k[ImGuiCol_TextDisabled] = c(128, 128, 128);
    k[ImGuiCol_WindowBg] = c(23, 23, 23, 238);
    k[ImGuiCol_ChildBg] = c(16, 16, 16, 150);
    k[ImGuiCol_PopupBg] = c(23, 23, 23, 248);
    k[ImGuiCol_Border] = c(58, 56, 52, 255);
    k[ImGuiCol_BorderShadow] = c(0, 0, 0, 0);
    k[ImGuiCol_FrameBg] = c(12, 12, 12, 220);
    k[ImGuiCol_FrameBgHovered] = c(44, 37, 30, 230);
    k[ImGuiCol_FrameBgActive] = c(60, 49, 37, 240);
    k[ImGuiCol_TitleBg] = c(14, 14, 14, 245);
    k[ImGuiCol_TitleBgActive] = c(30, 27, 23, 250);
    k[ImGuiCol_TitleBgCollapsed] = c(14, 14, 14, 200);
    k[ImGuiCol_MenuBarBg] = c(20, 20, 20, 255);
    k[ImGuiCol_ScrollbarBg] = c(16, 16, 16, 200);
    k[ImGuiCol_ScrollbarGrab] = c(70, 68, 63);
    k[ImGuiCol_ScrollbarGrabHovered] = c(120, 98, 70);
    k[ImGuiCol_ScrollbarGrabActive] = c(178, 135, 84);
    k[ImGuiCol_CheckMark] = c(216, 164, 104);
    k[ImGuiCol_SliderGrab] = c(178, 135, 84);
    k[ImGuiCol_SliderGrabActive] = c(216, 164, 104);
    k[ImGuiCol_Button] = c(0, 0, 0, 150);
    k[ImGuiCol_ButtonHovered] = c(44, 37, 30, 235);
    k[ImGuiCol_ButtonActive] = c(98, 74, 47, 255);
    k[ImGuiCol_Header] = c(44, 37, 30, 220);
    k[ImGuiCol_HeaderHovered] = c(56, 46, 35, 235);
    k[ImGuiCol_HeaderActive] = c(98, 74, 47, 255);
    k[ImGuiCol_Separator] = c(58, 56, 52);
    k[ImGuiCol_SeparatorHovered] = c(178, 135, 84);
    k[ImGuiCol_SeparatorActive] = c(216, 164, 104);
    k[ImGuiCol_ResizeGrip] = c(58, 56, 52, 120);
    k[ImGuiCol_ResizeGripHovered] = c(178, 135, 84, 200);
    k[ImGuiCol_ResizeGripActive] = c(216, 164, 104, 255);
    k[ImGuiCol_Tab] = c(0, 0, 0, 150);
    k[ImGuiCol_TabHovered] = c(93, 93, 93, 255);
    k[ImGuiCol_TabActive] = c(44, 37, 30, 255);
    k[ImGuiCol_TabUnfocused] = c(0, 0, 0, 150);
    k[ImGuiCol_TabUnfocusedActive] = c(44, 37, 30, 220);
    k[ImGuiCol_PlotLines] = c(178, 135, 84);
    k[ImGuiCol_PlotLinesHovered] = c(235, 178, 108);
    k[ImGuiCol_PlotHistogram] = c(178, 135, 84);
    k[ImGuiCol_PlotHistogramHovered] = c(235, 178, 108);
    k[ImGuiCol_TableHeaderBg] = c(20, 20, 20);
    k[ImGuiCol_TableBorderStrong] = c(58, 56, 52);
    k[ImGuiCol_TableBorderLight] = c(40, 40, 38);
    k[ImGuiCol_TableRowBg] = c(0, 0, 0, 0);
    k[ImGuiCol_TableRowBgAlt] = c(255, 255, 255, 8);
    k[ImGuiCol_TextSelectedBg] = c(176, 151, 121, 90);
    k[ImGuiCol_NavHighlight] = c(178, 135, 84);
    k[ImGuiCol_ModalWindowDimBg] = c(0, 0, 0, 140);
    GImGuiSkin.WindowBg = skin_window_bg;
    GImGuiSkin.TitleBg = skin_title_bg;
    GImGuiSkin.Button = skin_button;
    GImGuiSkin.Checkbox = skin_checkbox;
    GImGuiSkin.ScrollGrab = skin_scroll_grab;
    GImGuiSkin.Separator = skin_separator;
}

static void init_imgui(IDXGISwapChain *sc) {
    DXGI_SWAP_CHAIN_DESC d;
    if (FAILED(sc->GetDesc(&d)) || !d.OutputWindow || FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void **)&g_dev))) {
        g_failed = true;
        rc_log("ui: swapchain without a D3D11 device, panel off");
        return;
    }
    rc_log("ui: first frame of the game's window, setting up");
    g_dev->GetImmediateContext(&g_ctx);
    g_sc = sc;
    g_hwnd = d.OutputWindow;

    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // the game draws its own cursor; ImGui setting Windows' (on WM_SETCURSOR and each frame) replaced it
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    RECT r;
    GetClientRect(g_hwnd, &r);
    float scale = (r.bottom - r.top) / 1080.f;
    if (scale < 1) scale = 1;
    char font[MAX_PATH];
    GetWindowsDirectoryA(font, MAX_PATH);
    strcat(font, "\\Fonts\\segoeui.ttf");
    if (GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES)
        io.Fonts->AddFontFromFileTTF(font, 18 * scale, nullptr, io.Fonts->GetGlyphRangesCyrillic());
    else
        io.Fonts->AddFontDefault();
    g_game_font = add_game_font(io.Fonts, "anka_15");
    g_game_font_small = add_game_font(io.Fonts, "anka_12");
    g_title_font = add_game_font(io.Fonts, "anka_18");
    g_button_font = add_game_font(io.Fonts, "pobeda_21");
    if (g_game_font) io.FontDefault = g_game_font;      // every window of ours in the game's own letters

    rc_log("ui: font loaded");
    ImGui::StyleColorsDark();
    goh_skin(scale);

    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    // shaders (D3DCompile) and the font atlas are made on a thread of ours: the game presents from a
    // fiber with a small stack, and the shader compiler overflowed it (a crash in __chkstk, 2026-10-31)
    HANDLE t = CreateThread(nullptr, 8 << 20, [](LPVOID) -> DWORD {
                                ImFontAtlas *atlas = ImGui::GetIO().Fonts;
                                atlas->Build();
                                fill_game_glyphs(atlas);
                                for (ImFont *f : atlas->Fonts)          // anka and pobeda have no en or em dash
                                    if (f != atlas->Fonts[0] && f->FindGlyphNoFallback('-')) {
                                        if (!f->FindGlyphNoFallback(0x2014)) f->AddRemapChar(0x2014, '-');
                                        if (!f->FindGlyphNoFallback(0x2013)) f->AddRemapChar(0x2013, '-');
                                    }
                                return ImGui_ImplDX11_CreateDeviceObjects() ? 0 : 1;
                            },
                            nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    DWORD made = 1;
    if (t) { WaitForSingleObject(t, INFINITE); GetExitCodeThread(t, &made); CloseHandle(t); }
    if (made) { g_failed = true; rc_log("ui: shaders could not be made, panel off"); return; }
    rc_log("ui: renderer set up");
    g_wndproc = (WNDPROC)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)wndproc);
    g_ready = true;
    rc_log("ui: ready, window %p %ldx%ld, format %d", g_hwnd, r.right - r.left, r.bottom - r.top, d.BufferDesc.Format);
}

// the backbuffer's view is made for the frame and let go after it: holding it would make the game's
// ResizeBuffers fail, and hooking ResizeBuffers to let go of it hung the game (Steam overlay, 2026-10-31)
static bool make_rtv(IDXGISwapChain *sc) {
    ID3D11Texture2D *bb = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb))) return false;
    HRESULT hr = g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
    bb->Release();
    return SUCCEEDED(hr);
}

// the shot's distance by the sight's mark
static void farshoot_text() {
    int tenths, beyond;
    if (!farshoot_state(&tenths, &beyond)) return;
    ImGuiIO &io = ImGui::GetIO();
    char text[32];
    if (tenths < 0) snprintf(text, sizeof text, TR(">%.1f м", ">%.1f m"), -tenths / 10.);
    else snprintf(text, sizeof text, TR("%.1f м", "%.1f m"), tenths / 10.);
    ImFont *font = g_game_font ? g_game_font : ImGui::GetFont();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 at(floorf(io.DisplaySize.x * .5f + 34), floorf(io.DisplaySize.y * .5f - font->FontSize / 2));     // the sight's mark is the screen's middle
    dl->AddText(font, font->FontSize, ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 200), text);
    dl->AddText(font, font->FontSize, at, beyond ? IM_COL32(255, 70, 60, 255) : IM_COL32(245, 245, 240, 255), text);
}

// ---- the doctrine constructor (doctrine.c): a doctrine built from parts, as the game's own doctrine preview ------------
// Left the parts (doctrine units or infantry), right the design: three tiers of three units and ten infantry purchases.
// Drag a card onto a cell, or click it (it goes to the first free cell of its own tier); drag between cells to swap;
// right click a cell to empty it. Every change is saved (goh_doctrines.ini) and counts for the next match or replay
// started with the competitive switch on.
static const char *DOC_NAMES[DOCTRINE_N][2] = {{"Универсальная", "All-Round"}, {"Универсальная (Запад)", "All-Round (West)"},
                                              {"Оборонительная", "Defensive"}, {"Иррегулярная", "Irregular"},
                                              {"Наступательная", "Offensive"}, {"Поддержки", "Support"},
                                              {"Универсальная", "All-Round"}, {"Оборонительная", "Defensive"}, {"Иррегулярная", "Irregular"},
                                              {"Ленд-лиз", "Lend-Lease"}, {"Поддержки", "Support"}};
static const char *ARMY_NAMES[DOC_ARMY_N][2] = {{"ГЕРМАНИЯ", "GERMANY"}, {"СССР", "SOVIET UNION"}};
static const char *doc_name(int d) { return d >= 0 && d < DOCTRINE_N ? TR(DOC_NAMES[d][0], DOC_NAMES[d][1]) : "?"; }
static const char *ROMAN_T[5] = {"", "I", "II", "III", "IV"};
static const ImU32 DOC_GOLD = IM_COL32(178, 135, 84, 255), DOC_GOLD_HI = IM_COL32(235, 178, 108, 255);
static const ImU32 DOC_TIER = IM_COL32(178, 149, 87, 255);       // the game's tier mark (B29557)
static const ImU32 DOC_RED = IM_COL32(214, 78, 58, 255), DOC_GREEN = IM_COL32(126, 196, 112, 255), DOC_ORANGE = IM_COL32(232, 146, 60, 255);
static const ImU32 DOC_STAR = IM_COL32(246, 196, 84, 255);
// a five-pointed star (the game's font has no such glyph)
static void doc_star_shape(ImDrawList *dl, ImVec2 c, float r, ImU32 col, bool filled = true) {
    ImVec2 p[10];
    for (int i = 0; i < 10; i++) {
        float a = -IM_PI / 2 + i * IM_PI / 5, rr = i % 2 ? r * .45f : r;
        p[i] = ImVec2(c.x + cosf(a) * rr, c.y + sinf(a) * rr);
    }
    if (filled) for (int i = 0; i < 10; i++) dl->AddTriangleFilled(c, p[i], p[(i + 1) % 10], col);
    else dl->AddPolyline(p, 10, col, ImDrawFlags_Closed, 1.5f);
}
// a star in front of an ImGui text line
static void doc_star_inline(ImU32 col = DOC_STAR) {
    float h = ImGui::GetTextLineHeight();
    ImVec2 c = ImGui::GetCursorScreenPos();
    doc_star_shape(ImGui::GetWindowDrawList(), ImVec2(c.x + h * .5f, c.y + h * .5f), h * .45f, col);
    ImGui::Dummy(ImVec2(h, h));
    ImGui::SameLine(0, 4);
}

// the cards' pictures: the game's 144x72 unit icons, loaded once each
struct DocIcon { char path[96]; ID3D11ShaderResourceView *srv; bool tried; };
static DocIcon g_doc_icons[256];
static int g_doc_nicons;
static ID3D11ShaderResourceView *doc_icon(const char *path) {
    if (!path[0] || !g_dev) return nullptr;
    for (int i = 0; i < g_doc_nicons; i++) if (!strcmp(g_doc_icons[i].path, path)) return g_doc_icons[i].srv;
    if (g_doc_nicons >= 256) return nullptr;
    DocIcon &ic = g_doc_icons[g_doc_nicons++];
    snprintf(ic.path, sizeof ic.path, "%s", path);
    ic.tried = true;
    size_t n = 0;
    unsigned char *f = doc_scene_file(path, &n);
    int w = 0, h = 0;
    unsigned char *px = f ? tga_bgra(f, n, &w, &h) : nullptr;
    free(f);
    if (!px) return nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
    ID3D11Texture2D *tex = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&td, &sd, &tex))) { g_dev->CreateShaderResourceView(tex, nullptr, &ic.srv); tex->Release(); }
    free(px);
    return ic.srv;
}

static bool doc_shown() { return g_doc_win && g_doc_ready > 0; }

// what is dragged: a part (from the left) or a cell (from the right)
struct DocDrag { int kind; int part; int tier, slot; };   // kind 0 unit, 1 infantry; tier -1 = from the parts

enum { CARD_EMPTY = 1, CARD_HOT = 2, CARD_USED = 4, CARD_DROP = 8, CARD_MOVED = 16, CARD_OK = 32, CARD_BAD = 64, CARD_DIM = 128 };
// one card as the game's doctrine preview draws them: the picture, the tier in gold, the name, the price
static void doc_card(ImDrawList *dl, ImVec2 a, ImVec2 b, float s, const char *icon, int tier, const char *name, const char *price,
                     int flags, const char *empty_hint, int star = 0, int tax = 0, const char *badge = nullptr, ImU32 badge_col = 0) {
    dl->AddRectFilled(a, b, IM_COL32(16, 17, 18, 235));
    if (flags & CARD_EMPTY) {
        // a free cell: dashed gold frame, a plus and what goes there; while dragging green (it fits) or red (it does not)
        ImU32 c = flags & CARD_BAD ? DOC_RED : flags & CARD_OK ? DOC_GREEN : flags & CARD_DROP ? DOC_GOLD_HI : IM_COL32(90, 82, 70, 255);
        if (flags & (CARD_OK | CARD_BAD)) dl->AddRectFilled(a, b, flags & CARD_BAD ? IM_COL32(214, 78, 58, flags & CARD_DROP ? 60 : 26)
                                                                                      : IM_COL32(126, 196, 112, flags & CARD_DROP ? 60 : 26));
        float dash = 6 * s;
        for (float x = a.x; x < b.x; x += dash * 2) {
            dl->AddLine(ImVec2(x, a.y), ImVec2(ImMin(x + dash, b.x), a.y), c);
            dl->AddLine(ImVec2(x, b.y - 1), ImVec2(ImMin(x + dash, b.x), b.y - 1), c);
        }
        for (float y = a.y; y < b.y; y += dash * 2) {
            dl->AddLine(ImVec2(a.x, y), ImVec2(a.x, ImMin(y + dash, b.y)), c);
            dl->AddLine(ImVec2(b.x - 1, y), ImVec2(b.x - 1, ImMin(y + dash, b.y)), c);
        }
        ImVec2 m((a.x + b.x) * .5f, (a.y + b.y) * .5f - 8 * s);
        dl->AddLine(ImVec2(m.x - 9 * s, m.y), ImVec2(m.x + 9 * s, m.y), c, 2 * s);
        dl->AddLine(ImVec2(m.x, m.y - 9 * s), ImVec2(m.x, m.y + 9 * s), c, 2 * s);
        if (empty_hint) {
            ImFont *f = g_game_font_small ? g_game_font_small : ImGui::GetFont();
            float fs = f->FontSize, tw = f->CalcTextSizeA(fs, FLT_MAX, 0, empty_hint).x;
            dl->AddText(f, fs, ImVec2(floorf(m.x - tw * .5f), floorf(m.y + 14 * s)),
                        flags & CARD_BAD ? DOC_RED : flags & CARD_OK ? DOC_GREEN : IM_COL32(120, 112, 98, 255), empty_hint);
        }
        return;
    }
    float pad = 3 * s, ih = (b.x - a.x - 2 * pad) * 0.5f;          // the pictures are 2:1
    ImVec2 ia(a.x + pad, a.y + pad), ib(b.x - pad, a.y + pad + ih);
    ID3D11ShaderResourceView *t = doc_icon(icon);
    if (t) dl->AddImage((ImTextureID)t, ia, ib, ImVec2(0, 0), ImVec2(1, 1), flags & CARD_USED ? IM_COL32(255, 255, 255, 70) : IM_COL32_WHITE);
    else dl->AddRectFilled(ia, ib, IM_COL32(32, 33, 34, 255));
    ImFont *f = g_game_font ? g_game_font : ImGui::GetFont();
    float fs = f->FontSize;
    // the tier, as the game marks it: [ II ] in its gold
    char tt[16];
    snprintf(tt, sizeof tt, "[ %s ]", ROMAN_T[tier]);
    ImVec2 tsz = f->CalcTextSizeA(fs, FLT_MAX, 0, tt);
    if (tier > 0) {
        dl->AddRectFilled(ImVec2(ia.x, ia.y), ImVec2(ia.x + tsz.x + 8 * s, ia.y + tsz.y + 2 * s), IM_COL32(0, 0, 0, 170));
        dl->AddText(f, fs, ImVec2(ia.x + 4 * s, ia.y + 1 * s), flags & CARD_MOVED ? DOC_GOLD_HI : DOC_TIER, tt);
    }
    if (star) {                                                      // a doctrine star: right of the tier mark
        ImVec2 c(ia.x + tsz.x + 8 * s + 11 * s, ia.y + (tsz.y + 2 * s) * .5f);
        dl->AddCircleFilled(c, 10 * s, IM_COL32(0, 0, 0, 190));
        doc_star_shape(dl, c, 8 * s, DOC_STAR);
    }
    // the name under the picture, cut at the card
    ImVec4 clip(a.x + pad, ib.y, b.x - pad, b.y);
    dl->AddText(f, fs, ImVec2(a.x + 5 * s, ib.y + 3 * s), flags & CARD_USED ? IM_COL32(120, 118, 110, 255) : VAN_TEXT, name, nullptr, 0, &clip);
    if (price) {
        ImFont *g = g_game_font_small ? g_game_font_small : f;
        float ps = g->FontSize, pw = g->CalcTextSizeA(ps, FLT_MAX, 0, price).x;
        dl->AddText(g, ps, ImVec2(b.x - pw - 5 * s, b.y - ps - 3 * s), tax ? DOC_ORANGE : IM_COL32(170, 166, 150, 255), price);
    }
    if (badge && !tax) {                                             // an infantry class
        ImFont *g = g_game_font_small ? g_game_font_small : f;
        dl->AddText(g, g->FontSize, ImVec2(a.x + 5 * s, b.y - g->FontSize - 3 * s), badge_col, badge);
    }
    if (tax) {                                                       // the rules' extra on the price
        ImFont *g = g_game_font_small ? g_game_font_small : f;
        char pt[16];
        snprintf(pt, sizeof pt, "+%d%%", tax);
        dl->AddText(g, g->FontSize, ImVec2(a.x + 5 * s, b.y - g->FontSize - 3 * s), DOC_ORANGE, pt);
    }
    if (flags & CARD_DIM) dl->AddRectFilled(a, ImVec2(b.x, b.y - (g_game_font_small ? g_game_font_small->FontSize : 12) - 7 * s), IM_COL32(8, 8, 8, 150));
    if (flags & CARD_USED) {                                         // already in the design: a gold tick
        ImVec2 c(b.x - 14 * s, a.y + 13 * s);
        dl->AddCircleFilled(c, 9 * s, IM_COL32(20, 18, 14, 230));
        dl->AddLine(ImVec2(c.x - 4 * s, c.y), ImVec2(c.x - 1 * s, c.y + 3 * s), DOC_GOLD_HI, 2 * s);
        dl->AddLine(ImVec2(c.x - 1 * s, c.y + 3 * s), ImVec2(c.x + 5 * s, c.y - 4 * s), DOC_GOLD_HI, 2 * s);
    }
    ImU32 fc = flags & CARD_BAD ? DOC_RED : flags & CARD_OK ? DOC_GREEN : flags & (CARD_HOT | CARD_DROP) ? DOC_GOLD_HI : IM_COL32(58, 58, 56, 255);
    dl->AddRect(a, b, fc, 0, 0, flags & (CARD_HOT | CARD_DROP | CARD_OK | CARD_BAD) ? 2 * s : 1);
}

static void unit_price(const DocUnit &u, char *out, size_t n) { snprintf(out, n, TR("%d ОД", "%d DP"), u.cost); }
static void inf_price(const DocInf &f, char *out, size_t n) {
    if (f.cd > 0) snprintf(out, n, TR("с %d:%02d", "from %d:%02d"), f.cd / 60, f.cd % 60);
    else snprintf(out, n, "%s", TR("сразу", "at start"));
}

// a small tab-like toggle in the game's colours; true when clicked
static bool doc_chip(const char *label, bool on, float s) {
    ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(98 / 255.f, 74 / 255.f, 47 / 255.f, 1) : ImVec4(0, 0, 0, .55f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(120 / 255.f, 92 / 255.f, 58 / 255.f, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, on ? ImVec4(1, .9f, .75f, 1) : ImVec4(.75f, .74f, .7f, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8 * s, 3 * s));
    bool c = ImGui::SmallButton(label);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    return c;
}

static bool doc_has_unit(const DocDesign &g, int part) {
    for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) if (g.unit[t][k] == part) return true;
    return false;
}
static bool doc_has_inf(const DocDesign &g, int part) {
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) if (g.inf[k] == part) return true;
    return false;
}
static void doc_remove_unit(DocDesign &g, int part) {
    for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) if (g.unit[t][k] == part) g.unit[t][k] = -1;
}
static void doc_remove_inf(DocDesign &g, int part) {
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) if (g.inf[k] == part) g.inf[k] = -1;
}

// what dropping dd onto unit cell (tier, slot) makes of the design: a part in (out of its old cell), or two cells swapped
static void doc_place(DocDesign &n, const DocDrag &dd, int tier, int slot) {
    if (dd.tier < 0) { doc_remove_unit(n, dd.part); n.unit[tier][slot] = dd.part; }
    else { int was = n.unit[tier][slot]; n.unit[tier][slot] = n.unit[dd.tier][dd.slot]; n.unit[dd.tier][dd.slot] = was; }
}
// the roles of the template's cells (doctrine.c ROLES)
static const char *ROLE_NAMES[DOC_ROLE_N][2] = {
    {"лёгкая техника", "light vehicles"}, {"машина огневой поддержки", "fire-support vehicle"}, {"десант (251/17)", "drop (251/17)"},
    {"танк", "tank"}, {"орудие близкой поддержки", "close-support gun"}, {"полевая артиллерия", "field artillery"},
    {"реактивная артиллерия", "rocket artillery"}, {"ПТО / ПТ-САУ", "anti-tank"}, {"вызов (авиация, корректировщик)", "call-in (air, spotter)"},
    {"поддержка", "support"}};
static const char *ROLE_SHORT[DOC_ROLE_N][2] = {{"ЛЁГКАЯ", "LIGHT"}, {"ОГН. МАШИНА", "FIRE VEH."}, {"ДЕСАНТ", "DROP"}, {"ТАНК", "TANK"},
                                               {"БЛИЖН. ПОДД.", "CLOSE SUP."}, {"АРТА", "ARTY"}, {"РЕАКТ. АРТА", "ROCKETS"}, {"ПТО", "AT"},
                                               {"ВЫЗОВ", "CALL-IN"}, {"ПОДДЕРЖКА", "SUPPORT"}};
static const char *role_name(int r) { return r >= 0 && r < DOC_ROLE_N ? TR(ROLE_NAMES[r][0], ROLE_NAMES[r][1]) : "?"; }
// "ТАНК / ЛЁГКАЯ": what a cell of mask m takes
static void roles_text(int m, char *out, size_t cap, bool shortn) {
    out[0] = 0;
    for (int r = 0; r < DOC_ROLE_N; r++)
        if (m >> r & 1) {
            size_t n = strlen(out);
            snprintf(out + n, cap - n, "%s%s", n ? " / " : "", shortn ? TR(ROLE_SHORT[r][0], ROLE_SHORT[r][1]) : role_name(r));
        }
}
static const char *tpl_name(int t) { return t >= 0 && t < DOC_TPL_N ? TR(DOC_TPL[t].name_ru, DOC_TPL[t].name_en) : "?"; }
static void tiers_text(const DocUnit &u, char *out, size_t cap) {
    out[0] = 0;
    for (int t = 1; t <= 3; t++)
        if (u.tiers >> t & 1) { size_t n = strlen(out); snprintf(out + n, cap - n, "%s%s", n ? TR(" и ", " and ") : "", ROMAN_T[t]); }
}
// a template's cells, as a little table (its tooltip)
static void tpl_tooltip(int tp) {
    ImGui::BeginTooltip();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", tpl_name(tp));
    ImGui::TextUnformatted(TR(DOC_TPL[tp].what_ru, DOC_TPL[tp].what_en));
    for (int t = 0; t < 3; t++) {
        char row[200] = "";
        for (int k = 0; k < 3; k++) {
            char c[64];
            roles_text(DOC_TPL[tp].cell[t][k], c, sizeof c, true);
            size_t n = strlen(row);
            snprintf(row + n, sizeof row - n, "%s[%s]", k ? "  " : "", c);
        }
        ImGui::Text(TR("Тир %-3s %s", "Tier %-3s %s"), ROMAN_T[t + 1], row);
    }
    ImGui::EndTooltip();
}
// a design moved to template tp: every unit stays in its tier when a cell there takes it, else it goes
static void doc_use_template(DocDesign &g, int tp) {
    int had[3][3];
    memcpy(had, g.unit, sizeof had);
    for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) g.unit[t][k] = -1;
    g.tpl = tp;
    for (int t = 0; t < 3; t++)
        for (int k = 0; k < 3; k++) {
            int p = had[t][k];
            if (p < 0) continue;
            if (g.unit[t][k] < 0 && doc_cell_takes(tp, t + 1, k, p)) { g.unit[t][k] = p; continue; }
            for (int j = 0; j < 3; j++) if (g.unit[t][j] < 0 && doc_cell_takes(tp, t + 1, j, p)) { g.unit[t][j] = p; break; }
        }
}

// May the design g become n? Yes when n keeps the rules, or (an old design already out of them) breaks no new rule
// and no more cells. 0 = yes, else the DOC_BAD_* that says why not.
static int doc_viol(const DocScore &x) {
    int n = 0;
    for (int i = 0; i < 9; i++) n += x.cell_bad[i / 3][i % 3] != 0;
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) n += x.inf_bad[k] != 0;
    return n;
}
static unsigned doc_allowed(const DocDesign &g, const DocDesign &n, int d) {
    DocScore a, b;
    doc_score(&g, d, &a);
    doc_score(&n, d, &b);
    if (!b.bad) return 0;
    unsigned fresh = b.bad & ~a.bad;
    if (!fresh && doc_viol(b) <= doc_viol(a)) return 0;
    return fresh ? fresh : b.bad;
}
// why not, for the cell (t, k) the change put a unit in (or the first cell that breaks a rule)
static void doc_why(unsigned bad, const DocDesign &n, int d, int t, int k, char *out, size_t cap) {
    DocScore b;
    doc_score(&n, d, &b);
    if (t < 0 || !(b.cell_bad[t][k] & bad))
        for (int i = 0; i < 9; i++) if (b.cell_bad[i / 3][i % 3] & bad) { t = i / 3; k = i % 3; break; }
    int p = t >= 0 ? n.unit[t][k] : -1;
    const DocUnit *u = p >= 0 ? &g_doc_units[p] : nullptr;
    char rt[80];
    if (bad & DOC_BAD_TIER && u) { tiers_text(*u, rt, sizeof rt); snprintf(out, cap, TR("«%s» — только в тире %s", "\"%s\": only in tier %s"), u->name, rt); }
    else if (bad & DOC_BAD_ROLE && u) {
        roles_text(DOC_TPL[n.tpl >= 0 && n.tpl < DOC_TPL_N ? n.tpl : 0].cell[t][k], rt, sizeof rt, false);
        snprintf(out, cap, TR("Эта ячейка — под «%s», а «%s» — %s", "This cell takes %s; \"%s\" is %s"), rt, u->name, role_name(u->role));
    }
    else if (bad & DOC_BAD_STAR_TIER) snprintf(out, cap, TR("В тире %s уже есть звезда: одна звезда на тир", "Tier %s has a star already: one star per tier"), ROMAN_T[t + 1]);
    else if (bad & DOC_BAD_STARS) snprintf(out, cap, "%s", TR("Уже две звезды. Один тир должен остаться без звезды — это окно слабости доктрины", "Two stars already. One tier stays without a star: the doctrine's weak window"));
    else if (bad & DOC_BAD_PAIR && u && b.pair_with[t][k] >= 0) snprintf(out, cap, TR("«%s» и «%s» нельзя брать вместе", "\"%s\" and \"%s\" never go together"), u->name, g_doc_units[b.pair_with[t][k]].name);
    else snprintf(out, cap, "%s", TR("Этот юнит уже есть в доктрине", "This unit is already in the doctrine"));
}
static const char *doc_why_short(unsigned bad) {
    if (bad & DOC_BAD_TIER) return TR("не его тир", "not its tier");
    if (bad & DOC_BAD_ROLE) return TR("не та роль", "other role");
    if (bad & DOC_BAD_STAR_TIER) return TR("звезда уже в тире", "tier has a star");
    if (bad & DOC_BAD_STARS) return TR("уже 2 звезды", "two stars already");
    if (bad & DOC_BAD_PAIR) return TR("нельзя вместе", "banned pair");
    if (bad & DOC_BAD_INF_TIER) return TR("не его тир", "not its tier");
    if (bad & DOC_BAD_INF_MIX) return TR("не смешивать", "do not mix");
    if (bad & DOC_BAD_INF_ELITE) return TR("уже 2 имбы", "two elite already");
    if (bad & DOC_BAD_TWICE) return TR("уже есть", "already in");
    return TR("нельзя", "no");
}
// ---- infantry: even (good squads) or elite (up to two elite + normal), its own tier, once
static const char *INF_CLS_NAME[3][2] = {{"обычная", "normal"}, {"хорошая", "good"}, {"имба", "elite"}};
static const ImU32 INF_CLS_COL[3] = {IM_COL32(140, 136, 126, 255), IM_COL32(214, 190, 112, 255), IM_COL32(222, 74, 58, 255)};
static void doc_place_inf(DocDesign &n, const DocDrag &dd, int slot) {
    if (dd.tier < 0) { doc_remove_inf(n, dd.part); n.inf[slot] = dd.part; }
    else { int was = n.inf[slot]; n.inf[slot] = n.inf[dd.slot]; n.inf[dd.slot] = was; }
}
static void doc_why_inf(unsigned bad, const DocDesign &n, int d, int k, char *out, size_t cap) {
    DocScore b;
    doc_score(&n, d, &b);
    if (k < 0 || !(b.inf_bad[k] & bad))
        for (int i = 0; i < DOC_MAX_INF_SLOTS; i++) if (b.inf_bad[i] & bad) { k = i; break; }
    int p = k >= 0 ? n.inf[k] : -1;
    const DocInf *f = p >= 0 ? &g_doc_infs[p] : nullptr;
    if (bad & DOC_BAD_INF_TIER && f) snprintf(out, cap, TR("«%s» — отряд тира %s, а ячейка — тира %s", "\"%s\" is a tier %s squad, the cell is tier %s"), f->name, ROMAN_T[f->tier], ROMAN_T[DOC_INF_TIER[k]]);
    else if (bad & DOC_BAD_INF_MIX && f && f->cls == DOC_INF_ELITE) snprintf(out, cap, "%s", TR("В ростере есть хорошие отряды: имбовая пехота — только вместе с обычной", "The roster has good squads: elite squads go only with normal ones"));
    else if (bad & DOC_BAD_INF_MIX) snprintf(out, cap, "%s", TR("В ростере есть имбовые отряды: к ним — только обычная пехота", "The roster has elite squads: only normal ones go with them"));
    else if (bad & DOC_BAD_INF_ELITE) snprintf(out, cap, TR("Имбовых отрядов не больше %d", "At most %d elite squads"), DOC_INF_MAX_ELITE);
    else snprintf(out, cap, "%s", TR("Такой отряд уже есть в ростере", "This squad is in the roster already"));
}
// a free infantry cell: 0 found, 1 the cells of its tier are taken, 2 the rules (why)
static int doc_find_inf(const DocDesign &g, int d, int part, int *ok_, char *why, size_t cap) {
    int any_free = 0, bk = -1;
    unsigned first_bad = 0;
    DocDesign first_n = g;
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) {
        if (!doc_inf_takes(k, part) || g.inf[k] >= 0) continue;
        any_free = 1;
        DocDesign n = g;
        DocDrag dd = {1, part, -1, -1};
        doc_place_inf(n, dd, k);
        unsigned bad = doc_allowed(g, n, d);
        if (!bad) { *ok_ = k; return 0; }
        if (!first_bad) { first_bad = bad; first_n = n; bk = k; }
    }
    if (!any_free) { if (why) snprintf(why, cap, TR("Ячейки пехоты тира %s заняты: перетащите на занятую, чтобы заменить", "The tier %s infantry cells are taken: drop it on one to replace"), ROMAN_T[g_doc_infs[part].tier]); return 1; }
    if (why) doc_why_inf(first_bad, first_n, d, bk, why, cap);
    return 2;
}
// the roster's kind, in words
static void inf_mode_text(const DocScore &sc, char *out, size_t cap, ImU32 *col) {
    if (sc.inf_elite) { snprintf(out, cap, TR("ЭЛИТНЫЙ РОСТЕР: имбовых %d/%d, к ним только обычная пехота", "ELITE ROSTER: elite %d/%d, only normal squads with them"), sc.inf_elite, DOC_INF_MAX_ELITE); *col = INF_CLS_COL[2]; }
    else if (sc.inf_good) { snprintf(out, cap, "%s", TR("РОВНЫЙ РОСТЕР: хорошая пехота во всех тирах, без имбовой", "EVEN ROSTER: good squads in every tier, no elite")); *col = INF_CLS_COL[1]; }
    else { snprintf(out, cap, "%s", TR("Ростер: возьмите хорошие отряды (ровный) или до 2 имбовых с обычными (элитный)", "Roster: take good squads (even) or up to 2 elite with normal ones (elite)")); *col = IM_COL32(150, 144, 130, 255); }
}

// a free cell for a part: one that takes it (its tier, its role); 0 found, 1 such cells are all taken,
// 2 the rules (stars, pairs: why says which), 3 the template has no cell for it
static int doc_find_cell(const DocDesign &g, int d, int part, int *ot, int *ok_, char *why, size_t cap) {
    int any_cell = 0, any_free = 0, bt = -1, bk = -1;
    unsigned first_bad = 0;
    DocDesign first_n = g;
    for (int t = 0; t < 3; t++)
        for (int k = 0; k < 3; k++) {
            if (!doc_cell_takes(g.tpl, t + 1, k, part)) continue;
            any_cell = 1;
            if (g.unit[t][k] >= 0) continue;
            any_free = 1;
            DocDesign n = g;
            DocDrag dd = {0, part, -1, -1};
            doc_place(n, dd, t, k);
            unsigned bad = doc_allowed(g, n, d);
            if (!bad) { *ot = t; *ok_ = k; return 0; }
            if (!first_bad) { first_bad = bad; first_n = n; bt = t; bk = k; }
        }
    const DocUnit &u = g_doc_units[part];
    char tt[40];
    tiers_text(u, tt, sizeof tt);
    if (!any_cell) {
        if (why) snprintf(why, cap, TR("В шаблоне «%s» нет ячеек «%s» в тире %s", "Template \"%s\" has no %s cell in tier %s"), tpl_name(g.tpl), role_name(u.role), tt);
        return 3;
    }
    if (!any_free) {
        if (why) snprintf(why, cap, TR("Ячейки «%s» в тире %s заняты: перетащите на занятую, чтобы заменить", "The %s cells of tier %s are taken: drop it on one to replace"), role_name(u.role), tt);
        return 1;
    }
    if (why) doc_why(first_bad, first_n, d, bt, bk, why, cap);
    return 2;
}

static void doc_rules_text() {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI));
    ImGui::TextUnformatted(TR("Правила конструктора", "The constructor's rules"));
    ImGui::PopStyleColor();
    doc_star_inline();
    ImGui::TextUnformatted(TR("Звезда — главный юнит доктрины (самые сильные юниты игры)", "A star: a doctrine's centrepiece (the game's strongest units)"));
    ImGui::BulletText("%s", TR("Одна звезда на тир", "One star per tier"));
    ImGui::BulletText(TR("Не больше %d звёзд на доктрину: один тир всегда без звезды — окно слабости", "At most %d stars: one tier always without one, the weak window"), DOC_MAX_STARS);
    ImGui::BulletText(TR("Две звезды: звезда из другой доктрины дороже на %d%% в ОД и перезарядке, в соседних тирах — на %d%%", "Two stars: a star from another doctrine costs +%d%% DP and cooldown, +%d%% in neighbouring tiers"), DOC_TAX_STAR, DOC_TAX_STAR_NEAR);
    ImGui::BulletText("%s", TR("Шаблон (направление) задаёт, какая техника идёт в каждую ячейку: в шаблоне нет ячейки — нет и юнита", "The template (direction) says what goes in each cell: no cell, no unit"));
    ImGui::BulletText("%s", TR("Юнит ставится только в свой тир (15cm NbW 41 — во II или III)", "A unit only in its own tier (15cm NbW 41: II or III)"));
    ImGui::BulletText("%s", TR("Некоторые связки запрещены (подсказка юнита скажет, с кем)", "Some pairs are banned (a unit's tooltip says which)"));
    ImGui::Spacing();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", TR("Пехота", "Infantry"));
    ImGui::BulletText("%s", TR("Ровный ростер: хорошая пехота во всех тирах, без имбовой", "Even roster: good squads in every tier, no elite"));
    ImGui::BulletText(TR("Элитный ростер: до %d имбовых отрядов, остальное — обычная пехота", "Elite roster: up to %d elite squads, the rest normal ones"), DOC_INF_MAX_ELITE);
    ImGui::BulletText("%s", TR("Отряд — только в ячейку своего тира (I x2, II x3, III x3, IV x2), каждый отряд один раз", "A squad only in a cell of its tier (I x2, II x3, III x3, IV x2), each squad once"));
    ImGui::TextDisabled("%s", TR("Свои звёзды доктрины — как в игре, без наценки. Доктрина вне правил не применяется.", "A doctrine's own stars cost as in the game. A doctrine out of the rules is not used."));
}

static void doc_tooltip_unit(const DocUnit &u, int tier, int part, const char *why, int price, int cool, int tax) {
    ImGui::BeginTooltip();
    if (u.star) doc_star_inline();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI));
    ImGui::TextUnformatted(u.name);
    ImGui::PopStyleColor();
    ImGui::Text(TR("Из доктрины: %s, тир %s", "From: %s, tier %s"), doc_name(u.doctrine), ROMAN_T[u.tier]);
    if (tax) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_ORANGE), TR("Цена: %d ОД (в игре %d, +%d%%) · перезарядка %d:%02d", "Price: %d DP (game %d, +%d%%) · cooldown %d:%02d"), price, u.cost, tax, cool / 60, cool % 60);
    else ImGui::Text(TR("Цена: %d ОД · перезарядка %d:%02d", "Price: %d DP · cooldown %d:%02d"), price, cool / 60, cool % 60);
    if (tier != u.tier) ImGui::TextDisabled(TR("В тире %s перезарядка — как у тира", "In tier %s the cooldown is the tier's"), ROMAN_T[tier]);
    ImGui::Separator();
    if (u.star) {
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_STAR), "%s", TR("Звезда доктрины", "A doctrine star"));
        ImGui::TextDisabled("%s", TR("Одна на тир, две на доктрину", "One per tier, two per doctrine"));
    }
    {
        char tt[40];
        tiers_text(u, tt, sizeof tt);
        ImGui::Text(TR("Роль: %s · тир %s", "Role: %s · tier %s"), role_name(u.role), tt);
    }
    char with[256] = "";
    for (int i = 0; i < g_doc_nunits; i++)
        if (i != part && doc_banned(part, i)) { size_t w = strlen(with); snprintf(with + w, sizeof with - w, "%s%s", w ? ", " : "", g_doc_units[i].name); }
    if (with[0]) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_ORANGE), TR("Нельзя вместе с: %s", "Never with: %s"), with);
    if (why && why[0]) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_RED), "%s", why);
    ImGui::EndTooltip();
}
static int doc_tier_cool(const DocUnit &u, int tier) { return tier == u.tier ? u.cool : (tier == 1 ? 240 : tier == 2 ? 300 : 480); }
static void doc_tooltip_inf(const DocInf &f, const char *why = nullptr) {
    ImGui::BeginTooltip();
    if (f.cls == DOC_INF_ELITE) doc_star_inline(INF_CLS_COL[2]);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI));
    ImGui::TextUnformatted(f.name);
    ImGui::PopStyleColor();
    ImGui::Text(TR("Из доктрины: %s, тир %s", "From: %s, tier %s"), doc_name(f.doctrine), ROMAN_T[f.tier]);
    if (f.nlines > 1) ImGui::TextDisabled(TR("%d варианта, игра чередует их", "%d variants the game rotates"), f.nlines);
    char p[32];
    inf_price(f, p, sizeof p);
    ImGui::Text(TR("Доступен: %s · цена в ЛС — как в игре", "Available: %s · MP price as in the game"), p);
    ImGui::Separator();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(INF_CLS_COL[f.cls]), TR("Пехота: %s", "Infantry: %s"), TR(INF_CLS_NAME[f.cls][0], INF_CLS_NAME[f.cls][1]));
    if (f.cls == DOC_INF_ELITE) ImGui::TextDisabled(TR("Не больше %d в ростере, и только вместе с обычной пехотой", "At most %d per roster, only with normal squads"), DOC_INF_MAX_ELITE);
    else if (f.cls == DOC_INF_GOOD) ImGui::TextDisabled("%s", TR("Для ровного ростера: не вместе с имбовой пехотой", "For an even roster: not with elite squads"));
    else ImGui::TextDisabled("%s", TR("Подходит в любой ростер", "Fits any roster"));
    if (why && why[0]) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_RED), "%s", why);
    ImGui::EndTooltip();
}

static void doc_window() {
    static int cur = 2, tab = 0, src = -1, tier_f = 0;
    static DocDesign g;
    static long seen_rev = -1;
    static int seen_cur = -1;
    static char note[200];
    static double note_until;
    float s = ImGui::GetFontSize() / 18.f;
    if (seen_cur != cur || seen_rev != g_doc_rev) { doc_get(cur, &g); seen_cur = cur; seen_rev = g_doc_rev; }
    bool changed = false;

    ImGuiIO &io = ImGui::GetIO();
    ImVec2 size(1260 * s, 915 * s);
    if (size.x > io.DisplaySize.x - 40) size.x = io.DisplaySize.x - 40;
    if (size.y > io.DisplaySize.y - 40) size.y = io.DisplaySize.y - 40;
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * .5f, io.DisplaySize.y * .5f), ImGuiCond_Appearing, ImVec2(.5f, .5f));
    ImGui::SetNextWindowBgAlpha(.97f);
    bool open = true;
    ImGui::PushFont(ui_title_font());
    int army = DOC_ARMY[cur];
    char title[128];
    snprintf(title, sizeof title, TR("КОНСТРУКТОР ДОКТРИН — %s, КОНЕЦ ВОЙНЫ###goh_doctrine", "DOCTRINE CONSTRUCTOR — %s, LATE WAR###goh_doctrine"), TR(ARMY_NAMES[army][0], ARMY_NAMES[army][1]));
    bool vis = ImGui::Begin(title,
                            &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);
    ImGui::PopFont();
    if (!vis) { ImGui::End(); g_doc_win = open; return; }
    ImDrawList *dl = ImGui::GetWindowDrawList();

    // ---- the army, then which of its doctrines is rebuilt (tabs)
    ImGui::PushFont(ui_button_font());
    for (int a = 0; a < DOC_ARMY_N; a++) {
        if (a) ImGui::SameLine(0, 4 * s);
        ImGui::PushStyleColor(ImGuiCol_Button, a == army ? ImVec4(70 / 255.f, 44 / 255.f, 30 / 255.f, 1) : ImVec4(0, 0, 0, .6f));
        ImGui::PushStyleColor(ImGuiCol_Text, a == army ? ImVec4(1, .92f, .78f, 1) : ImVec4(.7f, .69f, .65f, 1));
        char al[64];
        snprintf(al, sizeof al, "%s###army%d", TR(ARMY_NAMES[a][0], ARMY_NAMES[a][1]), a);
        if (ImGui::Button(al, ImVec2(0, 34 * s)) && a != army) {
            for (int d = 0; d < DOCTRINE_N; d++) if (DOC_ARMY[d] == a) { cur = d; break; }
            army = a;
            src = -1;
        }
        ImGui::PopStyleColor(2);
    }
    ImGui::SameLine(0, 18 * s);
    bool first_tab = true;
    for (int d = 0; d < DOCTRINE_N; d++) {
        if (DOC_ARMY[d] != army) continue;
        DocDesign other;
        doc_get(d, &other);
        char label[96];
        DocScore osc;
        doc_score(&other, d, &osc);
        snprintf(label, sizeof label, "%s%s###doctab%d", doc_name(d), other.on ? (osc.bad ? "  !" : "  *") : "", d);
        if (!first_tab) ImGui::SameLine(0, 4 * s);
        first_tab = false;
        ImGui::PushStyleColor(ImGuiCol_Button, d == cur ? ImVec4(98 / 255.f, 74 / 255.f, 47 / 255.f, 1) : ImVec4(0, 0, 0, .6f));
        ImGui::PushStyleColor(ImGuiCol_Text, d == cur ? ImVec4(1, .92f, .78f, 1) : ImVec4(.78f, .77f, .73f, 1));
        if (ImGui::Button(label, ImVec2(0, 34 * s))) cur = d;
        ImGui::PopStyleColor(2);
        if (d == cur) {
            ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
            dl->AddRectFilled(ImVec2(r0.x, r1.y - 3 * s), r1, DOC_GOLD_HI);
        }
    }
    ImGui::PopFont();
    if (seen_cur != cur) { doc_get(cur, &g); seen_cur = cur; }

    // ---- this doctrine: custom or the game's, and the shortcuts
    ImGui::Dummy(ImVec2(0, 4 * s));
    bool on = g.on != 0;
    char onl[160];
    snprintf(onl, sizeof onl, TR("Своя доктрина вместо «%s»", "My own doctrine instead of \"%s\""), doc_name(cur));
    if (ImGui::Checkbox(onl, &on)) { g.on = on; changed = true; }
    ImGui::SameLine(0, 24 * s);
    if (ImGui::Button(TR("Очистить", "Clear"))) {
        for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) g.unit[t][k] = -1;
        for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) g.inf[k] = -1;
        for (int k = 0; k < DOC_MAX_DISC; k++) g.disc[k] = -1;
        changed = true;
    }
    ImGui::SameLine(0, 24 * s);
    DocScore sc_now;
    doc_score(&g, cur, &sc_now);
    if (!g_balance_on) ImGui::TextColored(ImColor(209, 120, 54), "%s", TR("Включите «Компетитив» в окне баланса — иначе доктрина не применится",
                                                                         "Turn \"Competitive\" on in the balance window, or the doctrine is not used"));
    else if (!g.on) ImGui::TextDisabled("%s", TR("Сейчас в игре — доктрина как у разработчиков", "In the game now: the developers' doctrine"));
    else if (sc_now.bad) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_RED), "%s", TR("Доктрина вне правил — в игре будет обычная (наведите на красную ячейку)", "Out of the rules: the game's doctrine is used (hover the red cell)"));
    else ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", TR("Применится к следующему матчу или реплею", "Counts for the next match or replay"));
    // the template: what kind of unit each cell takes
    ImGui::PushFont(ui_button_font());
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", TR("НАПРАВЛЕНИЕ", "DIRECTION"));
    ImGui::PopFont();
    for (int tp = 0; tp < DOC_TPL_N; tp++) {
        ImGui::SameLine(0, tp ? 4 * s : 12 * s);
        ImGui::PushID(900 + tp);
        ImGui::PushStyleColor(ImGuiCol_Button, tp == g.tpl ? ImVec4(98 / 255.f, 74 / 255.f, 47 / 255.f, 1) : ImVec4(0, 0, 0, .6f));
        ImGui::PushStyleColor(ImGuiCol_Text, tp == g.tpl ? ImVec4(1, .92f, .78f, 1) : ImVec4(.78f, .77f, .73f, 1));
        if (ImGui::Button(tpl_name(tp), ImVec2(0, 28 * s)) && tp != g.tpl) {
            int before = 0, after = 0;
            for (int i = 0; i < 9; i++) before += g.unit[i / 3][i % 3] >= 0;
            doc_use_template(g, tp);
            for (int i = 0; i < 9; i++) after += g.unit[i / 3][i % 3] >= 0;
            if (after < before) { snprintf(note, sizeof note, TR("Шаблон «%s»: убрано юнитов без своей ячейки: %d", "Template \"%s\": %d units without a cell taken out"), tpl_name(tp), before - after); note_until = ImGui::GetTime() + 4; }
            changed = true;
        }
        ImGui::PopStyleColor(2);
        if (tp == g.tpl) { ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax(); dl->AddRectFilled(ImVec2(r0.x, r1.y - 3 * s), r1, DOC_GOLD_HI); }
        if (ImGui::IsItemHovered()) tpl_tooltip(tp);
        ImGui::PopID();
    }
    ImGui::SameLine(0, 14 * s);
    ImGui::TextDisabled("%s", TR(DOC_TPL[g.tpl].what_ru, DOC_TPL[g.tpl].what_en));
    // the MP purchases this doctrine has cheaper
    ImGui::PushFont(ui_button_font());
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", TR("СКИДКИ ЗА ЛС", "MP DISCOUNTS"));
    ImGui::PopFont();
    for (int k = 0; k < DOC_MAX_DISC; k++) {
        ImGui::SameLine(0, k ? 4 * s : 12 * s);
        ImGui::PushID(950 + k);
        int m = g.disc[k];
        char l[128];
        if (m >= 0 && m < g_doc_nmps) {
            snprintf(l, sizeof l, TR("%s  -%d%%  x", "%s  -%d%%  x"), g_doc_mps[m].name, g_doc_mps[m].pct);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(42 / 255.f, 70 / 255.f, 38 / 255.f, 1));
            if (ImGui::Button(l, ImVec2(0, 26 * s))) { g.disc[k] = -1; changed = true; }
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("%s: %d -> %d ЛС в этой доктрине. Клик — убрать скидку", "%s: %d -> %d MP in this doctrine. Click to remove"), g_doc_mps[m].name, g_doc_mps[m].cost, doc_mp_price(m));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, .5f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.6f, .58f, .54f, 1));
            if (ImGui::Button(TR("+ свободно", "+ free"), ImVec2(0, 26 * s))) tab = 2;
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Выбрать покупку со скидкой (вкладка «Скидки за ЛС» слева)", "Pick a discounted purchase (the \"MP discounts\" tab on the left)"));
        }
        ImGui::PopID();
    }
    ImGui::SameLine(0, 14 * s);
    ImGui::TextDisabled("%s", TR("до 3: пушки, стационарные орудия, ханомаги, броневики · 10-15%", "up to 3: guns, emplacements, halftracks, armoured cars · 10-15%"));
    ImGui::Separator();

    float left_w = 560 * s, gap = 16 * s;
    ImVec2 body0 = ImGui::GetCursorScreenPos();
    float body_h = ImGui::GetContentRegionAvail().y - 34 * s;
    DocDrag *payload_now = nullptr;
    if (const ImGuiPayload *pl = ImGui::GetDragDropPayload()) if (pl->IsDataType("GOH_DOC")) payload_now = (DocDrag *)pl->Data;

    // ================= left: the parts
    ImGui::BeginChild("##parts", ImVec2(left_w, body_h), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushFont(ui_button_font());
    if (doc_chip(TR("ДОКТРИННЫЕ ЮНИТЫ", "DOCTRINE UNITS"), tab == 0, s)) tab = 0;
    ImGui::SameLine();
    if (doc_chip(TR("ПЕХОТА ЗА ЛС", "INFANTRY (MP)"), tab == 1, s)) tab = 1;
    ImGui::SameLine();
    if (doc_chip(TR("СКИДКИ ЗА ЛС", "MP DISCOUNTS"), tab == 2, s)) tab = 2;
    ImGui::PopFont();
    static int role_f = -1;
    static bool fit_only = true;
    if (tab == 0) {
        if (doc_chip(TR("Все роли", "All roles"), role_f < 0, s)) role_f = -1;
        ImGui::SameLine(0, 10 * s);
        if (doc_chip(TR("Только для шаблона", "Fits the template"), fit_only, s)) fit_only = !fit_only;
        float x_end = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        for (int r = 0; r < DOC_ROLE_N; r++) {
            const char *l = TR(ROLE_SHORT[r][0], ROLE_SHORT[r][1]);
            float w = ImGui::CalcTextSize(l).x + 16 * s;
            if (r) {
                ImGui::SameLine(0, 3 * s);
                if (ImGui::GetCursorScreenPos().x + w > x_end) ImGui::NewLine();
            }
            if (doc_chip(l, role_f == r, s)) role_f = role_f == r ? -1 : r;
        }
    } else if (tab == 1) {
        if (doc_chip(TR("Все", "All"), src < 0, s)) src = -1;
        for (int d = 0; d < DOCTRINE_N; d++) if (DOC_ARMY[d] == army) { ImGui::SameLine(0, 3 * s); if (doc_chip(doc_name(d), src == d, s)) src = d; }
    }
    if (tab != 2) {
        if (doc_chip(TR("Любой тир", "Any tier"), tier_f == 0, s)) tier_f = 0;
        for (int t = 1; t <= (tab ? 4 : 3); t++) {
            char l[16];
            snprintf(l, sizeof l, TR("Тир %s", "Tier %s"), ROMAN_T[t]);
            ImGui::SameLine(0, 3 * s);
            if (doc_chip(l, tier_f == t, s)) tier_f = t;
        }
    } else {
        if (g_game_font_small) ImGui::PushFont(g_game_font_small);
        ImGui::TextWrapped("%s", TR("Выберите до 3 покупок за ЛС: в этой доктрине они дешевле на 10-15%, в остальных — как в игре. Только пушки, стационарные орудия, ханомаги и броневики, без танков.",
                                    "Pick up to 3 MP purchases: 10-15% cheaper in this doctrine, as in the game in the others. Only guns, emplacements, halftracks and armoured cars, no tanks."));
        if (g_game_font_small) ImGui::PopFont();
    }
    if (tab == 0 && tier_f == 4) tier_f = 0;
    if (tab == 0) {             // the rules, in one glance
        if (g_game_font_small) ImGui::PushFont(g_game_font_small);
        doc_star_inline();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_STAR), "%s", TR("звезда: одна на тир, две на доктрину", "star: one per tier, two per doctrine"));
        ImGui::SameLine(0, 12 * s);
        ImGui::TextDisabled("%s", TR("(?) все правила", "(?) all rules"));
        if (ImGui::IsItemHovered()) { ImGui::BeginTooltip(); doc_rules_text(); ImGui::EndTooltip(); }
        ImGui::TextDisabled(TR("Юнит — только в свой тир и в ячейку своей роли · звезда из другой доктрины при двух: +%d%%, подряд +%d%%", "A unit: own tier, a cell of its role · a star from another doctrine with two: +%d%%, adjacent +%d%%"),
                            DOC_TAX_STAR, DOC_TAX_STAR_NEAR);
        if (g_game_font_small) ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, 2 * s));
    ImGui::BeginChild("##partlist", ImVec2(0, 0), false);
    {
        float cw = 172 * s, ch = cw * .5f + 34 * s, cg = 8 * s;
        int per = ImMax(1, (int)((ImGui::GetContentRegionAvail().x + cg) / (cw + cg)));
        ImDrawList *pl = ImGui::GetWindowDrawList();
        int n = tab == 2 ? 0 : tab ? g_doc_ninfs : g_doc_nunits, col = 0;
        // the MP purchases: a click takes the discount or gives it back
        for (int i = 0; tab == 2 && i < g_doc_nmps; i++) {
            const DocMp &m = g_doc_mps[i];
            if (m.army != army) continue;
            if (col) ImGui::SameLine(0, cg);
            ImGui::PushID(500 + i);
            ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cw, a.y + ch);
            bool click = ImGui::InvisibleButton("##mp", ImVec2(cw, ch));
            bool hot = ImGui::IsItemHovered();
            int on = -1, free_k = -1;
            for (int k = 0; k < DOC_MAX_DISC; k++) { if (g.disc[k] == i) on = k; if (g.disc[k] < 0 && free_k < 0) free_k = k; }
            char price[32], badge[16];
            snprintf(price, sizeof price, TR("%d ЛС", "%d MP"), on >= 0 ? doc_mp_price(i) : m.cost);
            snprintf(badge, sizeof badge, "-%d%%", m.pct);
            doc_card(pl, a, b, s, m.icon, 0, m.name, price, (hot ? CARD_HOT : 0) | (on >= 0 ? CARD_USED | CARD_OK : 0) | (on < 0 && free_k < 0 ? CARD_DIM : 0),
                     nullptr, 0, 0, badge, on >= 0 ? DOC_GREEN : IM_COL32(150, 176, 128, 255));
            if (hot) {
                ImGui::BeginTooltip();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", m.name);
                ImGui::Text(TR("В игре: %d ЛС (+ экипаж) · со скидкой: %d ЛС (-%d%%)", "In the game: %d MP (+ crew) · discounted: %d MP (-%d%%)"), m.cost, doc_mp_price(i), m.pct);
                ImGui::TextDisabled("%s", TR("Скидка только в этой доктрине; в остальных цена как в игре", "Only in this doctrine; the others pay as in the game"));
                if (on < 0 && free_k < 0) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_RED), "%s", TR("Уже 3 скидки: уберите одну", "Three discounts already: remove one"));
                ImGui::EndTooltip();
            }
            if (click) {
                if (on >= 0) { g.disc[on] = -1; changed = true; }
                else if (free_k >= 0) { g.disc[free_k] = i; changed = true; }
                else { snprintf(note, sizeof note, "%s", TR("Уже 3 скидки: уберите одну (клик по ней сверху)", "Three discounts already: remove one (click it above)")); note_until = ImGui::GetTime() + 4; }
            }
            ImGui::PopID();
            col = (col + 1) % per;
        }
        for (int i = 0; i < n; i++) {
            int dsrc = tab ? g_doc_infs[i].doctrine : g_doc_units[i].doctrine, tr = tab ? g_doc_infs[i].tier : g_doc_units[i].tier;
            if (DOC_ARMY[dsrc] != army) continue;
            if (tab == 1 && src >= 0 && dsrc != src) continue;
            if (tier_f && (tab ? tr != tier_f : !(g_doc_units[i].tiers >> tier_f & 1))) continue;
            if (tab == 0 && role_f >= 0 && g_doc_units[i].role != role_f) continue;
            if (tab == 0 && fit_only) {
                bool any = false;
                for (int c = 0; c < 9 && !any; c++) any = doc_cell_takes(g.tpl, c / 3 + 1, c % 3, i);
                if (!any) continue;
            }
            if (col) ImGui::SameLine(0, cg);
            ImGui::PushID(i);
            ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cw, a.y + ch);
            bool click = ImGui::InvisibleButton("##card", ImVec2(cw, ch));
            bool hot = ImGui::IsItemHovered();
            bool used = tab ? doc_has_inf(g, i) : doc_has_unit(g, i);
            char price[32], why[200] = "";
            int star = 0, ft = 0, fk = 0, found = 0;
            const char *badge = nullptr;
            ImU32 bcol = 0;
            if (!tab) {
                star = g_doc_units[i].star;
                if (!used) found = doc_find_cell(g, cur, i, &ft, &fk, why, sizeof why);
            } else {
                const DocInf &f = g_doc_infs[i];
                star = f.cls == DOC_INF_ELITE;
                badge = TR(INF_CLS_NAME[f.cls][0], INF_CLS_NAME[f.cls][1]);
                bcol = INF_CLS_COL[f.cls];
                if (!used) found = doc_find_inf(g, cur, i, &fk, why, sizeof why);
            }
            if (tab) inf_price(g_doc_infs[i], price, sizeof price); else unit_price(g_doc_units[i], price, sizeof price);
            doc_card(pl, a, b, s, tab ? g_doc_infs[i].icon : g_doc_units[i].icon, tr, tab ? g_doc_infs[i].name : g_doc_units[i].name, price,
                     (hot ? CARD_HOT : 0) | (used ? CARD_USED : 0) | (found >= 2 ? CARD_DIM : 0), nullptr, star, 0, badge, bcol);
            if (hot && !payload_now) {
                if (tab) doc_tooltip_inf(g_doc_infs[i], found >= 2 ? why : nullptr);
                else doc_tooltip_unit(g_doc_units[i], g_doc_units[i].tier, i, found >= 2 ? why : nullptr, g_doc_units[i].cost, g_doc_units[i].cool, 0);
            }
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                DocDrag dd = {tab, i, -1, -1};
                ImGui::SetDragDropPayload("GOH_DOC", &dd, sizeof dd);
                ImGui::EndDragDropSource();
            }
            if (click) {                    // a click: in (the first free cell of its tier, else any), or out if it is in
                if (tab == 0) {
                    if (used) { doc_remove_unit(g, i); changed = true; }
                    else if (!found) { g.unit[ft][fk] = i; changed = true; }
                    else { snprintf(note, sizeof note, "%s", why); note_until = ImGui::GetTime() + 4; }
                } else {
                    if (used) { doc_remove_inf(g, i); changed = true; }
                    else if (!found) { g.inf[fk] = i; changed = true; }
                    else { snprintf(note, sizeof note, "%s", why); note_until = ImGui::GetTime() + 4; }
                }
            }
            ImGui::PopID();
            col = (col + 1) % per;
        }
        // a cell dropped back over the parts: out of the design
        if (payload_now && payload_now->tier >= 0) {
            ImGuiWindow *w = ImGui::GetCurrentWindow();
            if (ImGui::BeginDragDropTargetCustom(w->InnerRect, ImGui::GetID("##partsdrop"))) {
                if (const ImGuiPayload *pl2 = ImGui::AcceptDragDropPayload("GOH_DOC")) {
                    DocDrag dd = *(DocDrag *)pl2->Data;
                    if (dd.kind == 0) g.unit[dd.tier][dd.slot] = -1; else g.inf[dd.slot] = -1;
                    changed = true;
                }
                ImGui::EndDragDropTarget();
            }
        }
    }
    ImGui::EndChild();
    ImGui::EndChild();

    // ================= right: the design
    ImGui::SetCursorScreenPos(ImVec2(body0.x + left_w + gap, body0.y));
    ImGui::BeginChild("##design", ImVec2(0, body_h), false, ImGuiWindowFlags_NoScrollbar);
    ImDrawList *rl = ImGui::GetWindowDrawList();
    float avail = ImGui::GetContentRegionAvail().x;
    static DocScore hover_sc;            // the design if the dragged card were dropped where the mouse is (last frame)
    static bool hover_on;
    static char hover_why[200];
    bool hover_now = false;
    ImGui::PushFont(ui_button_font());
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", TR("ДОКТРИННЫЕ ЮНИТЫ", "DOCTRINE UNITS"));
    ImVec2 h0 = ImGui::GetItemRectMin(), h1 = ImGui::GetItemRectMax();
    ImGui::PopFont();
    {
        float right = h0.x + avail, bh = h1.y - h0.y, sw = 190 * s;
        int st = hover_on ? hover_sc.stars : sc_now.stars;
        ImVec2 sa(right - sw, h0.y);
        // two star places: filled when taken, red when one too many
        for (int i = 0; i < DOC_MAX_STARS + (st > DOC_MAX_STARS); i++) {
            ImVec2 c(sa.x + 10 * s + i * 22 * s, h0.y + bh * .5f);
            if (i < st) doc_star_shape(rl, c, 9 * s, i >= DOC_MAX_STARS ? DOC_RED : hover_on && i >= sc_now.stars ? DOC_GREEN : DOC_STAR);
            else doc_star_shape(rl, c, 9 * s, IM_COL32(110, 98, 80, 255), false);
        }
        char sl[64];
        snprintf(sl, sizeof sl, TR("ЗВЁЗДЫ %d / %d", "STARS %d / %d"), st, DOC_MAX_STARS);
        ImFont *f = g_game_font_small ? g_game_font_small : ImGui::GetFont();
        rl->AddText(f, f->FontSize, ImVec2(sa.x + 10 * s + 3 * 22 * s, h0.y + (bh - f->FontSize) * .5f), st > DOC_MAX_STARS ? DOC_RED : DOC_GOLD_HI, sl);
        // the weak window: the tiers without a star
        const DocScore &w = hover_on ? hover_sc : sc_now;
        char ww[64] = "";
        for (int t = 0; t < 3; t++) if (!w.star_tier[t]) { size_t n = strlen(ww); snprintf(ww + n, sizeof ww - n, "%s%s", n ? ", " : "", ROMAN_T[t + 1]); }
        char wl[96];
        if (ww[0]) snprintf(wl, sizeof wl, TR("Окно слабости: тир %s", "Weak window: tier %s"), ww);
        else snprintf(wl, sizeof wl, "%s", TR("Нет окна слабости!", "No weak window!"));
        float wlw = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, wl).x;
        rl->AddText(f, f->FontSize, ImVec2(sa.x - 16 * s - wlw, h0.y + (bh - f->FontSize) * .5f), ww[0] ? IM_COL32(150, 144, 130, 255) : DOC_RED, wl);
        if (ImGui::IsMouseHoveringRect(ImVec2(sa.x - 16 * s - wlw, h0.y), ImVec2(right, h0.y + bh)) && !payload_now) { ImGui::BeginTooltip(); doc_rules_text(); ImGui::EndTooltip(); }
    }
    float lab = 54 * s, cw = (avail - lab - 2 * 8 * s) / 3, ch = cw * .5f + 34 * s;
    auto drop_into = [&](int kind, int tier, int slot) {
        if (!ImGui::BeginDragDropTarget()) return;
        if (const ImGuiPayload *pl = ImGui::AcceptDragDropPayload("GOH_DOC")) {
            DocDrag dd = *(DocDrag *)pl->Data;
            if (dd.kind == kind) {
                if (kind == 0) {
                    DocDesign n = g;
                    doc_place(n, dd, tier, slot);
                    unsigned bad = doc_allowed(g, n, cur);
                    if (!bad) g = n;
                    else { doc_why(bad, n, cur, tier, slot, note, sizeof note); note_until = ImGui::GetTime() + 4; }
                } else {
                    DocDesign n = g;
                    doc_place_inf(n, dd, slot);
                    unsigned bad = doc_allowed(g, n, cur);
                    if (!bad) g = n;
                    else { doc_why_inf(bad, n, cur, slot, note, sizeof note); note_until = ImGui::GetTime() + 4; }
                }
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    };
    for (int t = 0; t < 3; t++) {
        ImVec2 r = ImGui::GetCursorScreenPos();
        ImFont *tf = ui_title_font();
        char rt[8];
        snprintf(rt, sizeof rt, "%s", ROMAN_T[t + 1]);
        float tw = tf->CalcTextSizeA(tf->FontSize * 1.6f, FLT_MAX, 0, rt).x;
        rl->AddText(tf, tf->FontSize * 1.6f, ImVec2(r.x + (lab - tw) * .5f, r.y + ch * .5f - tf->FontSize * .8f), DOC_TIER, rt);
        const char *tl = TR("тир", "tier");
        float lw = ImGui::CalcTextSize(tl).x;
        rl->AddText(ImVec2(r.x + (lab - lw) * .5f, r.y + ch * .5f + tf->FontSize * .8f), IM_COL32(140, 134, 120, 255), tl);
        {
            float sy = r.y + ch * .5f + tf->FontSize * .8f + ImGui::GetFontSize() + 12 * s;
            if (sc_now.star_tier[t]) {
                doc_star_shape(rl, ImVec2(r.x + lab * .5f, sy), 9 * s, sc_now.star_tier[t] > 1 ? DOC_RED : DOC_STAR);
                if (t < 2 && sc_now.star_tier[t + 1]) {      // two stars in a row: a bracket down to the next tier
                    rl->AddLine(ImVec2(r.x + lab * .5f, sy + 11 * s), ImVec2(r.x + lab * .5f, sy + ch + 8 * s - 11 * s), DOC_ORANGE, 2 * s);
                }
            } else {
                const char *ns = TR("без звезды", "no star");
                ImFont *f = g_game_font_small ? g_game_font_small : ImGui::GetFont();
                float nw = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, ns).x;
                rl->AddText(f, f->FontSize, ImVec2(r.x + (lab - nw) * .5f, sy - f->FontSize * .5f), IM_COL32(120, 114, 100, 255), ns);
            }
        }
        for (int k = 0; k < 3; k++) {
            ImGui::SetCursorScreenPos(ImVec2(r.x + lab + k * (cw + 8 * s), r.y));
            ImGui::PushID(t * 3 + k);
            ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cw, a.y + ch);
            ImGui::InvisibleButton("##cell", ImVec2(cw, ch));
            bool hot = ImGui::IsItemHovered();
            int part = g.unit[t][k];
            bool drop = payload_now && payload_now->kind == 0 && ImGui::IsMouseHoveringRect(a, b);
            // while a unit is dragged: would it fit here? (empty cells always show it, a taken one when under the mouse)
            int fit = 0, delta = 0, dtax = 0;
            unsigned bad = 0;
            if (payload_now && payload_now->kind == 0 && !(payload_now->tier == t && payload_now->slot == k)) {
                DocDesign n = g;
                doc_place(n, *payload_now, t, k);
                bad = doc_allowed(g, n, cur);
                DocScore ns;
                doc_score(&n, cur, &ns);
                delta = ns.cost[t][k];
                dtax = ns.tax[t][k];
                if (part < 0 || drop) fit = !bad ? CARD_OK : drop || (bad & ~(unsigned)(DOC_BAD_TIER | DOC_BAD_ROLE)) ? CARD_BAD : 0;
                if (drop) { hover_now = true; hover_sc = ns; if (bad) doc_why(bad, n, cur, t, k, hover_why, sizeof hover_why); else hover_why[0] = 0; }
            }
            if (part >= 0) {
                const DocUnit &u = g_doc_units[part];
                char price[32];
                snprintf(price, sizeof price, TR("%d ОД", "%d DP"), sc_now.cost[t][k]);
                unsigned cb = sc_now.cell_bad[t][k];
                doc_card(rl, a, b, s, u.icon, t + 1, u.name, price,
                         (hot ? CARD_HOT : 0) | (drop ? CARD_DROP : 0) | (fit ? fit : cb ? CARD_BAD : 0) | (u.tier != t + 1 || u.doctrine != cur ? CARD_MOVED : 0),
                         nullptr, u.star, sc_now.tax[t][k]);
                if (hot && !payload_now) {
                    char why[200] = "";
                    if (cb) doc_why(cb, g, cur, t, k, why, sizeof why);
                    doc_tooltip_unit(u, t + 1, part, why, sc_now.cost[t][k], sc_now.cool[t][k], sc_now.tax[t][k]);
                }
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    DocDrag dd = {0, part, t, k};
                    ImGui::SetDragDropPayload("GOH_DOC", &dd, sizeof dd);
                    ImGui::EndDragDropSource();
                }
                if (hot && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { g.unit[t][k] = -1; changed = true; }
            } else {
                char hint[64];
                if (fit == CARD_OK && dtax) snprintf(hint, sizeof hint, TR("%d ОД (+%d%%)", "%d DP (+%d%%)"), delta, dtax);
                else if (fit == CARD_OK) snprintf(hint, sizeof hint, TR("%d ОД", "%d DP"), delta);
                else if (fit == CARD_BAD) snprintf(hint, sizeof hint, "%s", doc_why_short(bad));
                else roles_text(DOC_TPL[g.tpl].cell[t][k], hint, sizeof hint, true);
                doc_card(rl, a, b, s, "", t + 1, "", nullptr, CARD_EMPTY | (drop ? CARD_DROP : 0) | fit, hint);
            }
            drop_into(0, t, k);
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(r.x, r.y + ch + 8 * s));
    }
    ImGui::Dummy(ImVec2(0, 6 * s));
    ImGui::PushFont(ui_button_font());
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", TR("ПЕХОТА ДОКТРИНЫ (ЗА ЛС)", "DOCTRINE INFANTRY (MP)"));
    ImVec2 ih0 = ImGui::GetItemRectMin(), ih1 = ImGui::GetItemRectMax();
    ImGui::PopFont();
    {   // the roster's kind, right of the title
        char mt[200];
        ImU32 mc;
        inf_mode_text(sc_now, mt, sizeof mt, &mc);
        ImFont *f = g_game_font_small ? g_game_font_small : ImGui::GetFont();
        float mw = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, mt).x;
        rl->AddText(f, f->FontSize, ImVec2(ih0.x + avail - mw, ih0.y + (ih1.y - ih0.y - f->FontSize) * .5f), sc_now.bad & (DOC_BAD_INF_MIX | DOC_BAD_INF_ELITE) ? DOC_RED : mc, mt);
        if (ImGui::IsMouseHoveringRect(ImVec2(ih0.x + avail - mw, ih0.y), ImVec2(ih0.x + avail, ih1.y)) && !payload_now) { ImGui::BeginTooltip(); doc_rules_text(); ImGui::EndTooltip(); }
    }
    {
        // two rows: tiers I, II above, III, IV below, each group under its label
        float iw = (avail - 4 * 8 * s) / 5, ih = iw * .5f + 34 * s, lh = 17 * s;
        ImVec2 r = ImGui::GetCursorScreenPos();
        ImFont *lf = g_game_font_small ? g_game_font_small : ImGui::GetFont();
        for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) {
            ImVec2 a(r.x + (k % 5) * (iw + 8 * s), r.y + lh + (k / 5) * (ih + 8 * s + lh)), b(a.x + iw, a.y + ih);
            if (k == 0 || DOC_INF_TIER[k] != DOC_INF_TIER[k - 1]) {
                char tl[24];
                snprintf(tl, sizeof tl, TR("ТИР %s", "TIER %s"), ROMAN_T[DOC_INF_TIER[k]]);
                rl->AddText(lf, lf->FontSize, ImVec2(a.x + 2 * s, a.y - lh + 1 * s), DOC_TIER, tl);
            }
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(100 + k);
            ImGui::InvisibleButton("##icell", ImVec2(iw, ih));
            bool hot = ImGui::IsItemHovered();
            int part = g.inf[k];
            bool drop = payload_now && payload_now->kind == 1 && ImGui::IsMouseHoveringRect(a, b);
            int fit = 0;
            unsigned bad = 0;
            if (payload_now && payload_now->kind == 1 && !(payload_now->tier >= 0 && payload_now->slot == k)) {
                DocDesign n = g;
                doc_place_inf(n, *payload_now, k);
                bad = doc_allowed(g, n, cur);
                if (part < 0 || drop) fit = !bad ? CARD_OK : drop || (bad & ~(unsigned)DOC_BAD_INF_TIER) ? CARD_BAD : 0;
                if (drop) { hover_now = true; if (bad) doc_why_inf(bad, n, cur, k, hover_why, sizeof hover_why); else hover_why[0] = 0; }
            }
            if (part >= 0) {
                const DocInf &f = g_doc_infs[part];
                char price[32];
                inf_price(f, price, sizeof price);
                unsigned cb = sc_now.inf_bad[k];
                doc_card(rl, a, b, s, f.icon, f.tier, f.name, price,
                         (hot ? CARD_HOT : 0) | (drop ? CARD_DROP : 0) | (fit ? fit : cb ? CARD_BAD : 0) | (f.doctrine != cur ? CARD_MOVED : 0), nullptr,
                         f.cls == DOC_INF_ELITE, 0, TR(INF_CLS_NAME[f.cls][0], INF_CLS_NAME[f.cls][1]), INF_CLS_COL[f.cls]);
                if (hot && !payload_now) {
                    char why[200] = "";
                    if (cb) doc_why_inf(cb, g, cur, k, why, sizeof why);
                    doc_tooltip_inf(f, why);
                }
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    DocDrag dd = {1, part, 0, k};
                    ImGui::SetDragDropPayload("GOH_DOC", &dd, sizeof dd);
                    ImGui::EndDragDropSource();
                }
                if (hot && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { g.inf[k] = -1; changed = true; }
            } else {
                char hint[48];
                if (fit == CARD_OK) snprintf(hint, sizeof hint, "%s", TR("сюда", "here"));
                else if (fit == CARD_BAD) snprintf(hint, sizeof hint, "%s", doc_why_short(bad));
                else snprintf(hint, sizeof hint, TR("отряд тира %s", "tier %s squad"), ROMAN_T[DOC_INF_TIER[k]]);
                doc_card(rl, a, b, s, "", DOC_INF_TIER[k], "", nullptr, CARD_EMPTY | (drop ? CARD_DROP : 0) | fit, hint);
            }
            drop_into(1, 0, k);
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(r.x, r.y + 2 * (ih + 8 * s + lh)));
    }
    hover_on = hover_now;
    if (!hover_now) hover_why[0] = 0;
    ImGui::EndChild();

    // the card under the mouse while dragging
    if (payload_now) {
        ImDrawList *fg = ImGui::GetForegroundDrawList();
        ImVec2 m = io.MousePos;
        float w = 150 * s, h = w * .5f + 34 * s;
        ImVec2 a(m.x - w * .5f, m.y - h * .5f), b(a.x + w, a.y + h);
        char price[32];
        if (payload_now->kind == 0) {
            const DocUnit &u = g_doc_units[payload_now->part];
            unit_price(u, price, sizeof price);
            doc_card(fg, a, b, s, u.icon, u.tier, u.name, price, CARD_HOT, nullptr, u.star);
            if (hover_why[0]) {          // over a cell it does not fit: why, in red, under the card
                ImFont *f = g_game_font ? g_game_font : ImGui::GetFont();
                float fs = f->FontSize;
                ImVec2 ts = f->CalcTextSizeA(fs, 420 * s, 420 * s, hover_why);
                ImVec2 ta(floorf(m.x - ts.x * .5f), b.y + 6 * s);
                fg->AddRectFilled(ImVec2(ta.x - 8 * s, ta.y - 4 * s), ImVec2(ta.x + ts.x + 8 * s, ta.y + ts.y + 4 * s), IM_COL32(20, 10, 8, 235));
                fg->AddRect(ImVec2(ta.x - 8 * s, ta.y - 4 * s), ImVec2(ta.x + ts.x + 8 * s, ta.y + ts.y + 4 * s), DOC_RED);
                fg->AddText(f, fs, ta, IM_COL32(255, 190, 170, 255), hover_why, nullptr, 420 * s);
            }
        }
        else {
            const DocInf &f = g_doc_infs[payload_now->part];
            inf_price(f, price, sizeof price);
            doc_card(fg, a, b, s, f.icon, f.tier, f.name, price, CARD_HOT, nullptr, f.cls == DOC_INF_ELITE, 0, TR(INF_CLS_NAME[f.cls][0], INF_CLS_NAME[f.cls][1]), INF_CLS_COL[f.cls]);
        }
        if (payload_now->kind == 1 && hover_why[0]) {
            ImFont *f = g_game_font ? g_game_font : ImGui::GetFont();
            float fs = f->FontSize;
            ImVec2 ts = f->CalcTextSizeA(fs, 420 * s, 420 * s, hover_why);
            ImVec2 ta(floorf(m.x - ts.x * .5f), b.y + 6 * s);
            fg->AddRectFilled(ImVec2(ta.x - 8 * s, ta.y - 4 * s), ImVec2(ta.x + ts.x + 8 * s, ta.y + ts.y + 4 * s), IM_COL32(20, 10, 8, 235));
            fg->AddRect(ImVec2(ta.x - 8 * s, ta.y - 4 * s), ImVec2(ta.x + ts.x + 8 * s, ta.y + ts.y + 4 * s), DOC_RED);
            fg->AddText(f, fs, ta, IM_COL32(255, 190, 170, 255), hover_why, nullptr, 420 * s);
        }
    }

    // ---- the footer: what to do, and how full it is
    int nu = 0, ni = 0;
    for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) nu += g.unit[t][k] >= 0;
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) ni += g.inf[k] >= 0;
    ImGui::SetCursorScreenPos(ImVec2(body0.x, body0.y + body_h + 8 * s));
    if (note[0] && ImGui::GetTime() < note_until) ImGui::TextColored(ImColor(209, 120, 54), "%s", note);
    else ImGui::TextDisabled("%s", TR("Перетащите карточку в ячейку или кликните по ней · зелёная ячейка — встанет, красная — нет · ПКМ — убрать",
                                      "Drag a card onto a cell or click it · green cell: it fits, red: it does not · right click to empty"));
    ImGui::SameLine();
    char cnt[96];
    snprintf(cnt, sizeof cnt, TR("Звёзды %d/%d · юниты %d/9 · пехота %d/%d, имбовых %d", "Stars %d/%d · units %d/9 · infantry %d/%d, elite %d"), sc_now.stars, DOC_MAX_STARS, nu, ni, DOC_MAX_INF_SLOTS, sc_now.inf_elite);
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(cnt).x);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(DOC_GOLD_HI), "%s", cnt);
    ImGui::End();
    g_doc_win = open;
    if (changed) { doc_set(cur, &g); seen_rev = g_doc_rev; }
}

static void draw(IDXGISwapChain *sc) {
    if (!make_rtv(sc)) return;
    ImGuiIO &io = ImGui::GetIO();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    hotkeys();
#ifndef COMPETITIVE_ONLY
    soap_frame(GetForegroundWindow() == g_hwnd && !g_ctl.preparing);
    soap_video();
#endif
    camo_draw(g_dev, g_hwnd);
    farshoot_text();
    press_frame();
    static long results_was;
    if (g_ms_results != results_was) {         // the results page opens the charts and takes them along when it goes
        results_was = g_ms_results;
        g_charts = results_was != 0;
    }
    if (panel_shown()) panel();
    if (charts_shown()) charts();
    if (music_shown()) music_window();
#ifndef COMPETITIVE_ONLY
    if (g_soap_win) soap_window();
#endif
    if (balance_shown()) balance_window();
    if (doc_shown()) doc_window();
    pvp_block();
    chat_block();
    lobby_overlay();
    card_window();
    g_online_want = online_shown() || g_pvp_drawn || g_chat_drawn;
    if (online_shown()) online_window();
    integrity_window();
    if (about_shown()) about_window();
    if (consent_shown()) consent_window();
    else if (login_shown()) login_window();
    if (prep_shown()) {
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 120));
        prep_window();
    }
#ifdef GOH_DOOM
    if (doom_shown()) doom_window();
#endif
    ImGui::Render();
    hit_boxes();
    ImDrawData *dd = ImGui::GetDrawData();
    if (!dd->CmdListsCount) { g_rtv->Release(); g_rtv = nullptr; return; }
    ID3D11RenderTargetView *old_rtv = nullptr;
    ID3D11DepthStencilView *old_dsv = nullptr;
    g_ctx->OMGetRenderTargets(1, &old_rtv, &old_dsv);
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(dd);       // saves and restores the rest of the pipeline state
    g_ctx->OMSetRenderTargets(1, &old_rtv, old_dsv);
    if (old_rtv) old_rtv->Release();
    if (old_dsv) old_dsv->Release();
    g_rtv->Release();
    g_rtv = nullptr;
}

// Our frame is drawn when the game presents its own: the game's eRenderDevice present (4fc010, swapchain
// at +0xa8, see goh_replay.c) calls ui_present first. Nothing in DXGI is touched. Hooking
// IDXGISwapChain::Present itself broke the game without ReShade: a swapchain of our own made on a side
// thread hung it at start, and with the Steam overlay (it hooks Present too and called "the original"
// back through our slot) the stack ran out (2026-10-31).
extern "C" void ui_present(void *device) {
    IDXGISwapChain *sc = *(IDXGISwapChain **)((uint8_t *)device + 0xa8);
    perf_frame();
    if (!sc || !g_ui_draw) return;
    if (!g_ready && !g_failed) {
        DXGI_SWAP_CHAIN_DESC d;
        if (SUCCEEDED(sc->GetDesc(&d)) && IsWindowVisible(d.OutputWindow)) init_imgui(sc);
    }
    if (g_ready && sc == g_sc) {
        double at = g_uistat_on ? uistat_now() : 0;
        draw(sc);
        if (g_uistat_on) { uistat_add(UISTAT_DRAW, at); uistat_frame(); }
    }
}

extern "C" int g_ui_draw = 1;   // [debug] ui_draw=0 in goh_snapshots.ini: nothing drawn
