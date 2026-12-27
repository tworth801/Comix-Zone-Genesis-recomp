// Windows program: window, Xbox controllers (XInput), keyboard, sound and the F1 menu (same style as Crypt Killer).
#include "render.h"
#include "game.h"
#include "translate.h"
#include "../third_party/miniz/miniz.h"
#include <windowsx.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <shellapi.h>
#include <xinput.h>
#include <algorithm>
#include <cmath>
#include <iterator>
static HWND wnd; static bool quit, active = true, menu, menu_dirty, full, want_restart, keys[256], hit[256]; static std::wstring dir, data, ini, note;   // the program's folder; where settings and saves go
static bool couch;   // started from a launcher's full-screen mode: full screen this time, without changing the setting
static int note_ticks, client_w, client_h; static WINDOWPLACEMENT place{ sizeof place };
static void say(const std::wstring& s, int t = 150) { note = s; note_ticks = t; }

// ---- program settings (comixzone.ini) ----
struct Opt { const wchar_t* key; int value, lo, hi; };
static struct {
    Opt energy{ L"InfiniteEnergy", 0, 0, 1 }, inv{ L"Invincible", 0, 0, 1 }, lives{ L"InfiniteLives", 0, 0, 1 }, items{ L"InfiniteItems", 0, 0, 1 }, onehit{ L"OneHitKnockout", 0, 0, 1 }, page{ L"StartPage", 0, 0, 6 }, give{ L"GiveItem", 0, 0, 5 }, speed{ L"GameSpeed", 100, 50, 200 },
        wide{ L"Widescreen", 1, 0, 1 }, res{ L"Resolution", 0, 0, 5 }, full{ L"Fullscreen", 0, 0, 1 }, style{ L"PictureStyle", 0, 0, 2 }, scan{ L"Scanlines", 0, 0, 1 }, flick{ L"NoFlicker", 0, 0, 1 }, slow{ L"NoSlowdown", 0, 0, 1 }, sync{ L"ScreenSync", 1, 0, 1 }, fps{ L"ShowFPS", 0, 0, 1 }, rumble{ L"Rumble", 1, 0, 1 }, volume{ L"Volume", 100, 0, 300 };
} opt;
static Opt* const all_opts[] = { &opt.energy, &opt.inv, &opt.lives, &opt.items, &opt.onehit, &opt.page, &opt.give, &opt.speed, &opt.wide, &opt.res, &opt.full, &opt.style, &opt.scan, &opt.flick, &opt.slow, &opt.sync, &opt.fps, &opt.rumble, &opt.volume };
static void opts_load() { for (auto* o : all_opts) o->value = std::clamp<int>(GetPrivateProfileIntW(L"ComixZone", o->key, o->value, ini.c_str()), o->lo, o->hi); }
static bool opts_save() { bool ok = true; for (auto* o : all_opts) if (!couch || o != &opt.full) ok &= WritePrivateProfileStringW(L"ComixZone", o->key, std::to_wstring(o->value).c_str(), ini.c_str()) != 0; return ok; }
static void apply() { cheats = { opt.energy.value != 0, opt.inv.value != 0, opt.lives.value != 0, opt.items.value != 0, opt.onehit.value != 0, opt.page.value }; md.no_flicker = opt.flick.value; md.cpu_t = opt.slow.value ? 3 : 7; }
static const struct { int lines; const wchar_t* name; } RES[] = { { 224, L"original" }, { 480, L"" }, { 720, L"HD" }, { 1080, L"Full HD" }, { 1440, L"QHD" }, { 2160, L"4K" } };

// ---- sound: waveOut with a short queue; the console's 53267 Hz is converted to 48000 ----
static struct { HWAVEOUT h; WAVEHDR hdr[16]; int16_t buf[16][8192]; bool used[16]; int n[16]; } wo;
static void sound_open() { WAVEFORMATEX f{ WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0 }; if (waveOutOpen(&wo.h, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) wo.h = nullptr; }
static int sound_queued() { int n = 0; for (int i = 0; i < 16; i++) { if (wo.used[i] && (wo.hdr[i].dwFlags & WHDR_DONE)) { waveOutUnprepareHeader(wo.h, &wo.hdr[i], sizeof(WAVEHDR)); wo.used[i] = false; } if (wo.used[i]) n += wo.n[i]; } return n; }   // stereo samples waiting
static void sound_block(const int16_t* d, int n) {       // n stereo samples; null = silence
    for (int i = 0; i < 16; i++) if (!wo.used[i]) { n = std::min(n, 4096); for (int k = 0; k < 2 * n; k++) wo.buf[i][k] = d ? (int16_t)std::clamp(d[k] * opt.volume.value / 100, -32768, 32767) : 0;
        wo.n[i] = n; wo.hdr[i] = {}; wo.hdr[i].lpData = (LPSTR)wo.buf[i]; wo.hdr[i].dwBufferLength = n * 4; if (waveOutPrepareHeader(wo.h, &wo.hdr[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR && waveOutWrite(wo.h, &wo.hdr[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) wo.used[i] = true; return; } }
static void sound_frame(double speed) {
    static std::vector<int16_t> in, out; static double pos; static int16_t last[2]; md.sound.take(in); if (!wo.h || in.empty()) return;
    const int q = sound_queued(); if (!q) { sound_block(nullptr, 2000); }
    const double fix = q > 3600 ? 1.006 : q > 2800 ? 1.002 : q < 1200 ? .994 : q < 2000 ? .998 : 1, step = 53267.0 / 48000 * speed * fix; const int n = (int)in.size() / 2; out.clear();
    auto s = [&](int i, int c) { return i < 0 ? last[c] : in[2 * i + c]; };
    for (; pos < n; pos += step) { const int i = (int)std::floor(pos); const double f = pos - i; for (int c = 0; c < 2; c++) out.push_back((int16_t)(s(i - 1, c) * (1 - f) + s(i, c) * f)); }
    pos -= n; last[0] = in[2 * n - 2]; last[1] = in[2 * n - 1]; if (q < 9600 && !out.empty()) sound_block(out.data(), (int)out.size() / 2);
}

// ---- controllers ----
typedef DWORD(WINAPI* GetState)(DWORD, XINPUT_STATE*); typedef DWORD(WINAPI* SetState)(DWORD, XINPUT_VIBRATION*); static GetState xget; static SetState xset;
static struct { bool on; XINPUT_GAMEPAD g, old; int buzz; } pads[4];
static void pads_open() { HMODULE m = nullptr; for (auto n : { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" }) if (!m) m = LoadLibraryW(n); if (m) { xget = (GetState)(void*)GetProcAddress(m, "XInputGetState"); xset = (SetState)(void*)GetProcAddress(m, "XInputSetState"); } }
static void pads_poll() { static int tick; tick++; if (!xget) return; for (int i = 0; i < 4; i++) { auto& p = pads[i]; if (!p.on && tick % 32 != i * 8 && tick > 1) continue;   // asking for absent pads is slow
    XINPUT_STATE s{}; const bool on = xget(i, &s) == ERROR_SUCCESS; p.old = p.on ? p.g : s.Gamepad; p.g = s.Gamepad; if (on != p.on) say(on ? L"Controller connected" : L"Controller disconnected"); p.on = on; } }
static void buzz_stop(bool now) { if (xset) for (int i = 0; i < 4; i++) if (pads[i].buzz && (now || !--pads[i].buzz)) { pads[i].buzz = 0; XINPUT_VIBRATION v{}; if (pads[i].on) xset(i, &v); } }
static void buzz() { if (!opt.rumble.value || !xset) return; for (int i = 0; i < 4; i++) if (pads[i].on) { XINPUT_VIBRATION v{ 30000, 16000 }; xset(i, &v); pads[i].buzz = 9; } }
static int pad_dirs(const XINPUT_GAMEPAD& g, int dead) { int w = g.wButtons & 15; if (g.sThumbLY > dead) w |= XINPUT_GAMEPAD_DPAD_UP; if (g.sThumbLY < -dead) w |= XINPUT_GAMEPAD_DPAD_DOWN; if (g.sThumbLX < -dead) w |= XINPUT_GAMEPAD_DPAD_LEFT; if (g.sThumbLX > dead) w |= XINPUT_GAMEPAD_DPAD_RIGHT; return w; }
enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, A = 16, B = 32, C = 64, START = 128, X = 256, Y = 512, Z = 1024 };
static uint16_t buttons() {
    int b = 0; static const struct { int key, bit; } K[] = { { VK_UP, UP }, { VK_DOWN, DOWN }, { VK_LEFT, LEFT }, { VK_RIGHT, RIGHT }, { 'A', A }, { 'S', B }, { 'D', C }, { 'Q', X }, { 'W', Y }, { 'E', Z }, { VK_RETURN, START } };
    for (auto& k : K) if (keys[k.key] || hit[k.key]) b |= k.bit; memset(hit, 0, sizeof hit);
    for (auto& p : pads) if (p.on) { const int w = p.g.wButtons, d = pad_dirs(p.g, 12000); if (d & XINPUT_GAMEPAD_DPAD_UP) b |= UP; if (d & XINPUT_GAMEPAD_DPAD_DOWN) b |= DOWN; if (d & XINPUT_GAMEPAD_DPAD_LEFT) b |= LEFT; if (d & XINPUT_GAMEPAD_DPAD_RIGHT) b |= RIGHT;
        if (w & XINPUT_GAMEPAD_X) b |= A; if (w & XINPUT_GAMEPAD_A) b |= B; if (w & XINPUT_GAMEPAD_B) b |= C; if (w & XINPUT_GAMEPAD_LEFT_SHOULDER) b |= X; if (w & XINPUT_GAMEPAD_Y) b |= Y; if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) b |= Z; if (w & XINPUT_GAMEPAD_START) b |= START; }
    if ((b & 3) == 3) b &= ~3; if ((b & 12) == 12) b &= ~12; return (uint16_t)b;         // opposite directions cannot be pressed on the console
}

// ---- picture ----
static RECT game_rect() { int w = client_w, h = client_h; if (w * 3 > h * 4) w = h * 4 / 3; else h = w * 3 / 4; RECT r{ (client_w - w) / 2, (client_h - h) / 2, 0, 0 }; r.right = r.left + w; r.bottom = r.top + h; return r; }
static float side_px() { const RECT r = game_rect(); const int w = r.right - r.left; return opt.wide.value && w > 0 ? std::clamp(r.left * 320.f / w, 0.f, (float)SIDE_W) : 0; }
static uint32_t picture[TEX_W * TEX_H];
static bool make_picture() {                             // true: the strips show something
    const VDP& v = md.vdp; const bool s = v.side_out_ok && opt.wide.value;
    for (int y = 0; y < TEX_H; y++) { uint32_t* o = picture + y * TEX_W; for (int x = 0; x < 320; x++) o[TEX_SIDE + x] = 0xFF000000 | v.out[y * MAX_W + (v.out_w == 256 ? x * 4 / 5 : x)]; for (int x = 0; x < SIDE_W; x++) { o[x] = 0xFF000000 | (s ? v.side_out[y][x] : 0); o[TEX_SIDE + 320 + x] = 0xFF000000 | (s ? v.side_out[y][SIDE_W + x] : 0); } }
    return s;
}

// ---- save state ----
static std::wstring sav() { return data + L"comixzone.sav"; }
static void state_save() { std::vector<uint8_t> d; game_save(d); FILE* f = _wfopen(sav().c_str(), L"wb"); bool ok = f && fwrite(d.data(), 1, d.size(), f) == d.size(); if (f) ok &= fclose(f) == 0; say(ok ? L"Game saved (F8 loads it)" : L"Could not save the game"); }
static void state_load() { std::vector<uint8_t> d; if (FILE* f = _wfopen(sav().c_str(), L"rb")) { uint8_t b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n); fclose(f); } say(d.empty() ? L"There is no saved game yet (F5 saves)" : game_load(d) ? L"Saved game loaded" : L"This saved game does not fit this version"); game_wide(opt.wide.value); }

// ---- F1 menu ----
enum Item { H_CHEATS, ENERGY, INVINC, LIVES, ITEMS_, ONEHIT, GIVE, PAGE, NEXTPAGE, SPEED, H_PICTURE, WIDE, RESOL, FULLSC, STYLE, SCAN, FLICK, H_GAME, SLOW, SYNC, FPS, VOLUME, RUMBLE, SAVE, LOAD, RESTART, RESUME, QUIT, ITEMS };
static int sel = ENERGY, row_h, row_top; static RECT panel; static std::vector<uint32_t> panel_px;
static bool header(int i) { return i == H_CHEATS || i == H_PICTURE || i == H_GAME; }
static const wchar_t* const NAMES[ITEMS] = { L"CHEATS", L"Infinite energy", L"Invincible (hits do no damage)", L"Infinite lives", L"Infinite items", L"One-hit knockouts", L"Fill item boxes with", L"New game starts on", L"Skip to the next page", L"Game speed", L"PICTURE", L"Widescreen (see more of the page)", L"Resolution", L"Full screen", L"Picture style", L"Scanlines (old TV)", L"No sprite flicker", L"GAME", L"No slowdown (steady 60 fps)", L"Match the screen's refresh rate", L"Show frames per second", L"Volume", L"Controller rumble when hit", L"Save game (F5)", L"Load saved game (F8)", L"Restart game", L"Resume", L"Quit" };
static const wchar_t* const GOODS[] = { L"Iced tea (energy)", L"Superhero fist", L"Grenades", L"Knives", L"Dynamite", L"Roadkill the rat" };
static int goods_kind(int i) { static const int K[] = { 2, 1, 5, 4, 3, 0 }; return K[i]; }
static std::wstring value(int i) {
    auto yn = [](bool b) { return std::wstring(b ? L"On" : L"Off"); };
    switch (i) { case ENERGY: return yn(opt.energy.value); case INVINC: return yn(opt.inv.value); case LIVES: return yn(opt.lives.value); case ITEMS_: return yn(opt.items.value); case ONEHIT: return yn(opt.onehit.value); case GIVE: return GOODS[opt.give.value];
        case PAGE: { static const wchar_t* const P[] = { L"Episode 1, page 1 (normal)", L"Episode 1, page 1", L"Episode 1, page 2", L"Episode 2, page 1", L"Episode 2, page 2", L"Episode 3, page 1", L"Episode 3, page 2" }; return P[opt.page.value]; }
        case SPEED: return std::to_wstring(opt.speed.value) + L"%"; case WIDE: return yn(opt.wide.value); case RESOL: { auto& q = RES[opt.res.value]; const int w = q.lines == 224 ? 320 + (int)std::lround(2 * side_px()) : (int)std::lround(q.lines * (4 / 3.) * (320 + 2 * side_px()) / 320); return std::to_wstring(w) + L" × " + std::to_wstring(q.lines) + (*q.name ? std::wstring(L" (") + q.name + L")" : L""); }
        case FULLSC: return yn(full); case STYLE: return opt.style.value == 0 ? L"Sharp pixels (original)" : opt.style.value == 1 ? L"Smooth" : L"Enhanced (redrawn edges)"; case SCAN: return !opt.scan.value ? L"Off" : opt.res.value ? L"On" : L"On, but needs a higher resolution"; case FLICK: return yn(opt.flick.value); case SLOW: return opt.slow.value ? L"On" : L"Off (original)"; case SYNC: return yn(opt.sync.value); case FPS: return yn(opt.fps.value); case VOLUME: return std::to_wstring(opt.volume.value) + L"%"; case RUMBLE: return yn(opt.rumble.value); }
    return L"";
}
static void set_full(bool on) {
    if (on == full) return; full = on; opt.full.value = on;
    if (on) { GetWindowPlacement(wnd, &place); MONITORINFO mi{ sizeof mi }; GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST), &mi); SetWindowLongW(wnd, GWL_STYLE, WS_POPUP | WS_VISIBLE); auto& r = mi.rcMonitor; SetWindowPos(wnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED); }
    else { SetWindowLongW(wnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE); SetWindowPlacement(wnd, &place); SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED); }
    menu_dirty = true;
}
static void set_res(int i) { const int old = opt.res.value; opt.res.value = i; if (!render_set_lines(RES[i].lines)) { opt.res.value = old; if (!render_set_lines(RES[old].lines)) { opt.res.value = 0; render_set_lines(224); } say(L"This graphics card cannot do that resolution", 240); } }
static void fit_window() {                               // give a normal window the shape of the picture
    WINDOWPLACEMENT wp{ sizeof wp }; if (full || !GetWindowPlacement(wnd, &wp) || wp.showCmd != SW_SHOWNORMAL) return; MONITORINFO mi{ sizeof mi }; GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST), &mi); RECT &wa = mi.rcWork, o; GetWindowRect(wnd, &o);
    const int bw = o.right - o.left - client_w, bh = o.bottom - o.top - client_h; int h = client_h, w = opt.wide.value ? h * 16 / 9 : h * 4 / 3; const int room = wa.right - wa.left - bw; if (w > room) { h = h * room / w; w = room; }
    const int x = std::clamp<int>((o.left + o.right - w - bw) / 2, wa.left, std::max<int>(wa.left, wa.right - w - bw)); SetWindowPos(wnd, nullptr, x, o.top, w + bw, h + bh, SWP_NOZORDER | SWP_NOACTIVATE);
}
static void close_menu() { menu = false; memset(keys, 0, sizeof keys); memset(hit, 0, sizeof hit); if (!opts_save()) say(L"Could not save the settings", 300); }
static void change(int i, int d, bool pressed) {         // d = -1 / +1; pressed = chosen with Enter, A or a click
    auto cyc = [&](Opt& o, int step = 1) { int v = o.value + d * step; if (o.hi == 1) v = !o.value; o.value = v > o.hi ? (pressed ? o.lo : o.hi) : v < o.lo ? (pressed ? o.hi : o.lo) : v; };
    switch (i) { case ENERGY: cyc(opt.energy); break; case INVINC: cyc(opt.inv); break; case LIVES: cyc(opt.lives); break; case ITEMS_: cyc(opt.items); break; case ONEHIT: cyc(opt.onehit); break; case PAGE: cyc(opt.page); if (opt.page.value == 1) opt.page.value += pressed || d > 0 ? 1 : -1; break; case SPEED: cyc(opt.speed, 10); break;
        case GIVE: if (!pressed) cyc(opt.give); else { say(game_give(goods_kind(opt.give.value)) ? L"Item boxes filled" : L"This only works while you are on a page"); close_menu(); } break;
        case NEXTPAGE: if (pressed) { if (game_playing()) game_next_page(); else say(L"This only works while you are on a page"); close_menu(); } break;
        case WIDE: cyc(opt.wide); game_wide(opt.wide.value); fit_window(); break; case RESOL: { const int o = opt.res.value; cyc(opt.res); const int n = opt.res.value; opt.res.value = o; set_res(n); break; } case FULLSC: couch = false; set_full(!full); break; case STYLE: cyc(opt.style); break; case SCAN: cyc(opt.scan); break; case FLICK: cyc(opt.flick); break;
        case SLOW: cyc(opt.slow); break; case SYNC: cyc(opt.sync); break; case FPS: cyc(opt.fps); break; case VOLUME: cyc(opt.volume, 25); break; case RUMBLE: cyc(opt.rumble); break;
        case SAVE: if (pressed) { state_save(); close_menu(); } break; case LOAD: if (pressed) { state_load(); close_menu(); } break; case RESTART: if (pressed) { want_restart = true; close_menu(); } break; case RESUME: if (pressed) close_menu(); break; case QUIT: if (pressed) { close_menu(); quit = true; } break; }
    apply(); menu_dirty = true;
}
static void move(int d) { do sel = (sel + ITEMS + d) % ITEMS; while (header(sel)); menu_dirty = true; }
static void draw_panel(bool is_menu, const std::wstring& text) {
    const float k = std::max(.55f, std::min(client_w / 960.f, client_h / 720.f)); int W = (int)((is_menu ? 760 : 520) * k), H; row_h = (int)(21 * k); row_top = (int)(56 * k); H = is_menu ? row_top + row_h * ITEMS + (int)(56 * k) : (int)(44 * k);
    panel = { (client_w - W) / 2, is_menu ? std::max(0, (client_h - H) / 2) : client_h - H - (int)(40 * k), 0, 0 }; panel.right = panel.left + W; panel.bottom = panel.top + H;
    BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB }; void* bits; HDC dc = CreateCompatibleDC(nullptr); HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); if (!bm) { DeleteDC(dc); return; } HGDIOBJ ob = SelectObject(dc, bm);
    auto box = [&](RECT r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }; auto font = [&](float px, int w) { return CreateFontW(-(int)(px * k), 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); };
    HFONT big = font(26, 700), mid = font(16, 400), bold = font(16, 700), small_ = font(14, 400), tag = font(13, 700); HGDIOBJ of = SelectObject(dc, mid); SetBkMode(dc, TRANSPARENT); box({ 0, 0, W, H }, RGB(18, 20, 28)); const int m = (int)(26 * k);
    auto put = [&](RECT r, const std::wstring& s, HFONT f, COLORREF c, UINT a) { SelectObject(dc, f); SetTextColor(dc, c); DrawTextW(dc, s.c_str(), -1, &r, a | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX); };
    if (!is_menu) put({ m, 0, W - m, H }, text, mid, RGB(240, 240, 240), DT_CENTER);
    else { box({ 0, 0, W, (int)(4 * k) }, RGB(200, 40, 32)); put({ m, (int)(8 * k), W - m, row_top }, L"Settings", big, RGB(255, 255, 255), DT_LEFT);
        for (int i = 0; i < ITEMS; i++) { RECT r{ m / 2, row_top + i * row_h, W - m / 2, row_top + (i + 1) * row_h }; if (i == sel) box(r, RGB(150, 32, 28)); r.left = m; r.right = W - m;
            if (header(i)) { put(r, NAMES[i], tag, RGB(226, 72, 60), DT_LEFT); RECT l{ m + (int)(80 * k), (r.top + r.bottom) / 2, W - m, (r.top + r.bottom) / 2 + std::max(1, (int)k) }; box(l, RGB(58, 62, 76)); continue; }
            const std::wstring v = value(i); put(r, NAMES[i], i == sel ? bold : mid, i == sel ? RGB(255, 255, 255) : RGB(205, 208, 216), DT_LEFT); if (!v.empty()) put(r, i == sel ? L"‹  " + v + L"  ›" : v, i == sel ? bold : mid, i == sel ? RGB(255, 255, 255) : RGB(255, 200, 90), DT_RIGHT); }
        const int y = row_top + ITEMS * row_h + (int)(6 * k), l = (int)(22 * k); const bool tip = sel == PAGE || sel == GIVE; put({ m, y, W - m, y + l }, sel == PAGE ? L"Works for the next new game: choose \"Restart game\" to use it now." : sel == GIVE ? L"Left/right chooses the item, Enter or A fills the boxes (there is only one rat)." : L"Controller: left/right changes, A selects, B closes.  Mouse: click to change.  Keyboard: arrows and Enter.", small_, tip ? RGB(255, 200, 90) : RGB(150, 155, 168), DT_LEFT);
        put({ m, y + l, W - m, y + 2 * l }, L"In game: arrows, A/S/D = punch/jump/C button, Q/W/E = item 1/2/3, Enter = start, F11 = full screen.", small_, RGB(150, 155, 168), DT_LEFT); }
    GdiFlush(); panel_px.assign((uint32_t*)bits, (uint32_t*)bits + W * H);
    for (auto& p : panel_px) { const uint32_t a = (p & 0xffffff) == 0x12141c ? 232 : 255; p = (((p & 0xff00ff) * a >> 8) & 0xff00ff) | (((p & 0xff00) * a >> 8) & 0xff00) | a << 24; }
    SelectObject(dc, of); for (HFONT f : { big, mid, bold, small_, tag }) DeleteObject(f); SelectObject(dc, ob); DeleteObject(bm); DeleteDC(dc);
}
static int row_at(int x, int y) { if (x < panel.left || x >= panel.right || y < panel.top + row_top) return -1; const int r = (y - panel.top - row_top) / std::max(1, row_h); return r < ITEMS && !header(r) ? r : -1; }
static void menu_open() { menu = menu_dirty = true; memset(keys, 0, sizeof keys); buzz_stop(true); }
static void menu_pads() {
    static int hold; int b = 0, nb = 0; for (auto& p : pads) if (p.on) { const int c = pad_dirs(p.g, 18000) | (p.g.wButtons & ~15), o = pad_dirs(p.old, 18000) | (p.old.wButtons & ~15); b |= c; nb |= c & ~o; }
    const int dirs = b & 15; hold = dirs ? hold + 1 : 0; if (hold > 24 && hold % 6 == 0) nb |= dirs;
    if (nb & XINPUT_GAMEPAD_DPAD_UP) move(-1); if (nb & XINPUT_GAMEPAD_DPAD_DOWN) move(1);
    if (nb & XINPUT_GAMEPAD_DPAD_LEFT) change(sel, -1, false); else if (nb & XINPUT_GAMEPAD_DPAD_RIGHT) change(sel, 1, false); else if (nb & XINPUT_GAMEPAD_A) change(sel, 1, true); else if (nb & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK)) close_menu();
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
    switch (m) {
    case WM_CLOSE: quit = true; return 0; case WM_ERASEBKGND: return 1; case WM_PAINT: ValidateRect(h, nullptr); return 0;
    case WM_SIZE: if (w != SIZE_MINIMIZED) { client_w = LOWORD(l); client_h = HIWORD(l); render_resize(client_w, client_h); menu_dirty = true; } return 0;
    case WM_ACTIVATE: active = LOWORD(w) != WA_INACTIVE; if (!active) { memset(keys, 0, sizeof keys); buzz_stop(true); } return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = { 480, 400 }; return 0;
    case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) { SetCursor(menu || !full ? LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW) : nullptr); return TRUE; } break;
    case WM_SYSKEYDOWN: if (w == VK_RETURN) { if (!(l & (1 << 30))) set_full(!full); return 0; } if (w == VK_F10) return 0; break;
    case WM_KEYDOWN: { const bool rep = l & (1 << 30);
        if (w == VK_F1 || w == VK_ESCAPE) { if (!rep) { if (menu) close_menu(); else menu_open(); } return 0; } if (w == VK_F11) { if (!rep) set_full(!full); return 0; } if (w == VK_F5) { if (!rep) state_save(); return 0; } if (w == VK_F8) { if (!rep) state_load(); return 0; }
        if (menu) { switch (w) { case VK_UP: move(-1); break; case VK_DOWN: move(1); break; case VK_LEFT: change(sel, -1, false); break; case VK_RIGHT: change(sel, 1, false); break; case VK_RETURN: case VK_SPACE: if (!rep) change(sel, 1, true); break; } }
        else if (w < 256) { keys[w] = true; if (!rep) hit[w] = true; } return 0; }
    case WM_KEYUP: if (w < 256) keys[w] = false; return 0;
    case WM_MOUSEMOVE: if (menu) { static int ox, oy; const int r = row_at(x, y); if ((x != ox || y != oy) && r >= 0 && r != sel) { sel = r; menu_dirty = true; } ox = x; oy = y; } return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: if (menu) { const bool left = m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK; const int r = row_at(x, y); if (r >= 0) { sel = r; change(r, left ? 1 : -1, left && r != GIVE ? true : left && x < (panel.left + panel.right) / 2); } } return 0; }
    return DefWindowProcW(h, m, w, l);
}
static int fail(const std::wstring& m) { MessageBoxW(wnd, m.c_str(), L"Comix Zone", MB_ICONERROR); return 1; }
static double now() { static LARGE_INTEGER f; LARGE_INTEGER c; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / f.QuadPart; }

// ---- your own ROM: .md / .gen / .bin / .smd or .zip ----
static bool is_rom(std::vector<uint8_t>& d) { return d.size() == 2097152 && mz_crc32(MZ_CRC32_INIT, d.data(), d.size()) == ROM_CRC; }
static bool read_rom(const std::wstring& path, std::vector<uint8_t>& rom) {
    std::vector<uint8_t> d; FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return false; uint8_t buf[65536]; size_t got; while ((got = fread(buf, 1, sizeof buf, f)) > 0 && d.size() < 16u << 20) d.insert(d.end(), buf, buf + got); fclose(f);
    if (d.size() > 4 && !memcmp(d.data(), "PK\3\4", 4)) {
        mz_zip_archive z{}; if (!mz_zip_reader_init_mem(&z, d.data(), d.size(), 0)) return false; bool found = false;
        for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && !found; i++) { mz_zip_archive_file_stat t; if (!mz_zip_reader_file_stat(&z, i, &t) || t.m_uncomp_size != 2097152) continue; rom.resize(2097152); found = mz_zip_reader_extract_to_mem(&z, i, rom.data(), rom.size(), 0) && is_rom(rom); }
        mz_zip_reader_end(&z); return found; }
    if (d.size() == 2097152 + 512) { std::vector<uint8_t> o(2097152); for (size_t b = 0; b < o.size(); b += 16384) for (size_t i = 0; i < 8192; i++) { o[b + 2 * i + 1] = d[512 + b + i]; o[b + 2 * i] = d[512 + b + 8192 + i]; } d.swap(o); }   // .smd
    if (!is_rom(d)) return false; rom.swap(d); return true;
}
static bool search_rom(const std::wstring& folder, std::vector<uint8_t>& rom) {
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((folder + L"*").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return false; bool found = false;
    do { const std::wstring n = fd.cFileName; const size_t dot = n.rfind(L'.'); if (dot == std::wstring::npos || fd.nFileSizeHigh || fd.nFileSizeLow > 16u << 20) continue; std::wstring e = n.substr(dot + 1); for (auto& c : e) c = towlower(c);
        if (e == L"md" || e == L"gen" || e == L"bin" || e == L"smd" || e == L"zip") found = read_rom(folder + n, rom); } while (!found && FindNextFileW(h, &fd));
    FindClose(h); return found;
}
static const wchar_t WRONG[] = L"This is not the ROM that is needed: Comix Zone for the Genesis / Mega Drive, USA version (CRC32 17DA0354).\n\nThe European and Japanese versions do not work.";
static bool ask_rom(std::vector<uint8_t>& rom) {         // the player points at the file; the place is remembered, nothing is copied
    if (MessageBoxW(nullptr, L"This program does not contain the game. You need your own Comix Zone ROM (Genesis / Mega Drive, USA version).\n\nChoose OK to point to the file (.md, .bin, .gen, .smd or .zip).", L"Comix Zone", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return false;
    for (;;) { wchar_t file[2048] = L""; OPENFILENAMEW o{}; o.lStructSize = sizeof o; o.lpstrFilter = L"Genesis / Mega Drive ROM\0*.md;*.bin;*.gen;*.smd;*.zip\0All files\0*.*\0"; o.lpstrFile = file; o.nMaxFile = 2048; o.lpstrTitle = L"Your Comix Zone ROM (USA)"; o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&o)) return false; if (read_rom(file, rom)) { WritePrivateProfileStringW(L"ComixZone", L"GamePath", file, ini.c_str()); return true; }
        if (MessageBoxW(nullptr, WRONG, L"Comix Zone", MB_RETRYCANCEL | MB_ICONERROR) != IDRETRY) return false; }
}
static std::wstring env(const wchar_t* n) { wchar_t b[2048]; const DWORD k = GetEnvironmentVariableW(n, b, 2048); return k && k < 2048 ? std::wstring(b, k) : L""; }
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
    wchar_t p[1024]; GetModuleFileNameW(nullptr, p, 1024); dir = p; dir.resize(dir.find_last_of(L"\\/") + 1); 
    std::wstring game, prefix; int test = 0; data = env(L"RECOMPLAUNCHER_DATA"); couch = env(L"RECOMPLAUNCHER_MODE") == L"bigpicture";
    int argc = 0; if (LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &argc)) { for (int i = 1; i < argc; i++) { const std::wstring a = v[i]; if (a == L"--game" && i + 1 < argc) game = v[++i]; else if (a == L"--data" && i + 1 < argc) data = v[++i];
        else if (a == L"--test" && i + 2 < argc) { test = _wtoi(v[++i]); prefix = v[++i]; } } LocalFree(v); }   // --test FRAMES PREFIX: plays by itself and writes screenshots (used to check a build)
    if (data.empty()) data = dir; else { CreateDirectoryW(data.c_str(), nullptr); if (data.back() != L'\\' && data.back() != L'/') data += L'\\'; wchar_t f[2048]; const DWORD k = GetFullPathNameW(data.c_str(), 2048, f, nullptr); if (k && k < 2048) data = f; }
    ini = data + L"comixzone.ini"; const int sh = GetSystemMetrics(SM_CYSCREEN), sw = GetSystemMetrics(SM_CXSCREEN); for (auto& r : RES) if (r.lines <= std::max(480, sh)) opt.res.value = (int)(&r - RES); opts_load(); if (opt.page.value == 1) opt.page.value = 0;
    std::vector<uint8_t> rom; if (!game.empty()) { if (!read_rom(game, rom)) return fail(WRONG); }
    else { wchar_t known[2048]; GetPrivateProfileStringW(L"ComixZone", L"GamePath", L"", known, 2048, ini.c_str()); if (!(*known && read_rom(known, rom)) && !search_rom(dir, rom) && !search_rom(data, rom) && !ask_rom(rom)) return 0; }
    game_init(rom); game_wide(opt.wide.value); apply();
    WNDCLASSW wc{}; wc.style = CS_DBLCLKS; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"ComixZone"; wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); RegisterClassW(&wc);
    int ch = std::max(480, sh * 3 / 4), cw = opt.wide.value ? ch * 16 / 9 : ch * 4 / 3; if (cw > sw * 9 / 10) { ch = ch * (sw * 9 / 10) / cw; cw = sw * 9 / 10; } RECT r{ 0, 0, cw, ch }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE); const int ww = r.right - r.left, wh = r.bottom - r.top;
    wnd = CreateWindowW(L"ComixZone", L"Comix Zone Recomp – F1 for settings and cheats", WS_OVERLAPPEDWINDOW, std::max(0, (sw - ww) / 2), std::max(0, (sh - wh) / 2), ww, wh, nullptr, nullptr, inst, nullptr); if (!wnd) return fail(L"Could not create the window."); ShowWindow(wnd, SW_SHOW); GetClientRect(wnd, &r); client_w = r.right; client_h = r.bottom;
    std::string e; if (!render_init(wnd, e)) return fail(L"Could not start the graphics card: " + std::wstring(e.begin(), e.end()));
    render_resize(client_w, client_h); if (opt.full.value || couch) { opt.full.value = 0; set_full(true); } set_res(opt.res.value); pads_open(); sound_open(); timeBeginPeriod(1);
    int frames = 0;
    double next = now(), fps_at = now(); int fps_n = 0, rounds = 0, energy = 0; uint16_t round_was = 0; bool was_ui = false; std::wstring shown, meter; int ret = 0; say(L"F1 opens the settings and cheats", 240);
    while (!quit) {
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } if (quit) break;
        pads_poll(); if (menu) menu_pads(); else for (auto& g : pads) if (g.on && (g.g.wButtons & ~g.old.wButtons & XINPUT_GAMEPAD_BACK)) { menu_open(); break; }
        if (want_restart) { want_restart = false; game_reset(); game_wide(opt.wide.value); }
        const double speed = opt.speed.value / 100.;
        if (!menu) { uint16_t b = buttons(); if (test) b = !game_playing() ? (frames > 200 && frames % 40 < 4 ? START : 0) : frames / 50 % 3 == 0 ? RIGHT : frames % 30 < 8 ? A : 0; game_frame(b); sound_frame(speed); buzz_stop(false);
            const int en = game_playing() ? md.ram[0xBF04] << 8 | md.ram[0xBF05] : 0; if (en > 0 && en < energy - 8) buzz(); energy = en; const uint16_t rd = md.ram[0xC03E] << 8 | md.ram[0xC03F]; if (rd != round_was) rounds++; round_was = rd; }
        make_picture(); fps_n++; if (now() - fps_at >= 1) { const double t = now() - fps_at; meter = std::to_wstring((int)std::lround(fps_n / t)) + L" fps on screen, " + (game_playing() ? std::to_wstring((int)std::lround(rounds / t)) + L" game steps per second" : L"not on a page"); fps_n = rounds = 0; fps_at = now(); }
        std::wstring text = note_ticks > 0 ? note : opt.fps.value ? meter : L""; if (note_ticks > 0) note_ticks--;
        const bool ui = menu || !text.empty(); bool ch2 = false; if (ui && (menu ? menu_dirty : text != shown || menu_dirty || !was_ui)) { draw_panel(menu, text); ch2 = true; menu_dirty = false; shown = menu ? L"" : text; } was_ui = ui && !menu;
        // a screen at 60, 120, 180 or 240 Hz can pace the game itself: the smoothest scrolling
        static int hz = 0, hz_age = 0; if (!hz_age--) { hz_age = 120; MONITORINFOEXW mi{}; mi.cbSize = sizeof mi; DEVMODEW dm{}; dm.dmSize = sizeof dm; hz = GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST), &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) ? (int)dm.dmDisplayFrequency : 0; }
        const int every = (hz + 1) / 60; const bool lock = opt.sync.value && !test && !IsIconic(wnd) && opt.speed.value == 100 && every >= 1 && every <= 4 && std::abs(hz - 60 * every) <= every;
        if (test) { frames++; if (frames == test / 2) menu_open(); if (frames == test / 2 + 5) { render_shot(prefix + L"_menu.bmp"); } if (frames == test / 2 + 6) close_menu(); if (frames % (test / 4) == test / 4 - 1) render_shot(prefix + L"_" + std::to_wstring(frames) + L".bmp"); if (frames >= test) quit = true; }
        const Picture pic{ picture, side_px(), game_rect(), opt.style.value, opt.scan.value != 0, ui ? panel_px.data() : nullptr, panel, ch2, menu ? .45f : 1.f }; if (!render_present(pic, lock ? every : 0)) { ret = fail(L"The graphics card stopped responding. Please start the program again."); break; }
        next += 1 / 59.9227 / (menu ? 1 : speed); double t = now(); if (lock) { if (t < next - .012) Sleep(1); if (t > next + .1 || t < next - .1) next = t; if (t < next - .03) while (now() < next) Sleep(1); }
        else if (!test) { if (t > next + .1 || t < next - .1) next = t; while ((t = now()) < next) if (next - t > .002) Sleep(1); else YieldProcessor(); }
        if (IsIconic(wnd)) Sleep(10);
    }
    buzz_stop(true); if (!test) opts_save(); if (wo.h) waveOutReset(wo.h); timeEndPeriod(1); return ret;
}
