#include "game.h"
#include "../runtime/state.h"
#include "translate.h"
#include <algorithm>
#include <memory>
Cheats cheats;
MD md;
static MD dec;                       // a second machine: only runs the game's own tile decompressor
static std::vector<uint8_t> rom_image;

static int rw(uint32_t a) { return md.ram[a & 0xFFFF] << 8 | md.ram[(a + 1) & 0xFFFF]; }
static void ww(uint32_t a, int v) { md.ram[a & 0xFFFF] = uint8_t(v >> 8); md.ram[(a + 1) & 0xFFFF] = uint8_t(v); }
static uint32_t rl(uint32_t a) { return uint32_t(rw(a)) << 16 | rw(a + 2); }

// ---- where the game keeps things ----
enum { ENERGY = 0xBF04, ENERGY_MAX = 0x4FF, LIVES = 0xBF06, HUD = 0xBF1C, NO_HURT = 0xBEE7, START_PAGE = 0xBFD0, PAGE_END = 0xBFD7, SLOTS = 0xBEFA,
       MAP = 0x82DE, MAP_GFX = 0x82E2, MAP_W = 0x82EA, MAP_H = 0x82EC, MAP_X = 0x82F6, MAP_Y = 0x82F8, PANEL = 0xC024 };

bool game_playing() { return md.ram[HUD] != 0; }
void game_next_page() { if (game_playing()) md.ram[PAGE_END] = 6; }

// ---- the item boxes ----
// an item is remembered as the game does it between two pages (its routine at $1CF1AA)
const uint16_t item_ids[ITEM_KINDS] = { 0xE21D, 0x86BA, 0x877A, 0x85C5, 0x8852, 0x8961 };
static uint16_t slot_id(int s) {        // 0: not one of the six
    const int o = rw(SLOTS + 2 * s); const uint32_t script = o ? rl(o + 0x16) & 0xFFFFFF : 0; if (script < 0x200 || script >= 0x1FFFF0 || script & 1) return 0;
    const uint16_t n = uint16_t(((uint32_t(bus_r16(md.cpu, script + 12)) << 16 | bus_r16(md.cpu, script + 14)) - 0x1E2284) >> 1);
    for (auto k : item_ids) if (k == n) return n;
    return 0;
}
static uint16_t want[3]; static bool want_set; static uint16_t kept[3]; static int wait;   // wait: given items take a moment to reach their boxes
static void items_forget() { want_set = false; wait = 0; std::fill_n(kept, 3, 0); }
bool game_give(int k) { if (!game_playing()) return false; for (auto& w : want) w = item_ids[k]; want_set = true; return true; }

// ---- places in the game's code where this program steps in ----
static bool game_hook(MD& m, uint32_t at) {
    M68K& c = m.cpu;
    switch (at) {
    case 0x1E4750:                                       // the game's main loop, once per round
        if (wait > 0) {                                  // have they all arrived?  (there is only one rat)
            int have = 0, due = 0; for (int s = 0; s < 3; s++) { have += rw(SLOTS + 2 * s) != 0; due += want[s] != 0; }
            if (have >= due) wait = 0; else if (!--wait) for (int s = 0; s < 3; s++) kept[s] = slot_id(s);
        } else if (cheats.items && !want_set) {          // a box just became empty: fill it again
            bool gone = false; for (int s = 0; s < 3; s++) { if (rw(SLOTS + 2 * s)) { if (const uint16_t n = slot_id(s)) kept[s] = n; } else if (kept[s]) gone = true; }
            if (gone) { for (int s = 0; s < 3; s++) want[s] = kept[s]; want_set = true; }
        } else if (!cheats.items) std::fill_n(kept, 3, 0);
        if (want_set) {                                  // call the game's own "fill the boxes" routine, then come back here
            want_set = false; wait = 150; for (int s = 0; s < 3; s++) { kept[s] = want[s]; c.d[s] = want[s]; }
            push32(c, 0x1E4750); c.cyc = 0; c.pc = 0x1CF1C4; return true;
        }
        return false;
    case 0x308C:                                         // an enemy or object loses energy
        if (cheats.onehit) { const uint16_t e = bus_r16(c, c.a[0] + 0x4C); if (int16_t(e) > 0) c.d[0] = (c.d[0] & 0xFFFF0000u) | uint16_t(e + 1); }
        return false;
    case 0x3068:
        if (cheats.onehit) { c.pc = 0x308C; c.d[0] = 1; return true; }
        return false;
    }
    return false;
}

// ---- widescreen ----
static struct {
    uint32_t map = 0, gfx = 0; int w = 0, h = 0;
    std::vector<uint8_t> px;                             // the page: palette number and colour per pixel, bit 6: in front of sprites
    std::vector<uint8_t> have;                           // per cell: 1 from the ROM, 2 as last seen on the screen
    std::vector<uint32_t> look; std::vector<uint8_t> age; // per cell: what the screen shows there, and for how many frames
    std::vector<uint8_t> tiles; std::vector<uint8_t> tile_have;
    std::vector<uint8_t> front, front_look, front_age;   // things on the front plane that stand in the water, as last seen: pixel, now, for how many frames
    bool ok = false, known = false; int x0 = 0, y0 = 0, cx = 0, cy = 0, yr = 0; int p0, p1, p2, p3;
} wm;
static int16_t true_x[2][81]; static bool true_x_ok;
static bool tile_block(int n) {
    M68K& c = dec.cpu; for (auto& r : c.d) r = 0;
    c.sr = 0x2700; c.stopped = c.halted = false; c.d[0] = uint32_t(n); c.a[0] = wm.gfx; c.a[1] = 0xFFFF03B4; c.a[7] = 0xFFFFFF00;
    push32(c, 0x00FFFFF0); c.pc = 0x279C;
    for (int i = 0; i < 100000; i++) { if ((c.pc & 0xFFFFFF) == 0xFFFFF0) { std::memcpy(&wm.tiles[size_t(n) * 1024], dec.ram + 0x3B4, 1024); return true; } m68k_step(c); }
    return false;
}
static void put_cell(int X, int Y, const uint8_t* t, int e, uint8_t extra) {     // e: a plane entry
    const int pal = e >> 9 & 0x30;
    for (int y = 0; y < 8; y++) { uint8_t* o = &wm.px[size_t(Y * 8 + y) * wm.w * 8 + X * 8]; const uint8_t* r = t + (e & 0x1000 ? 7 - y : y) * 4;
        for (int x = 0; x < 8; x++) { const int q = e & 0x800 ? 7 - x : x; const int p = q & 1 ? r[q >> 1] & 15 : r[q >> 1] >> 4; o[x] = uint8_t((p ? pal | p : 0) | extra); } }
}
static int map_entry(int X, int Y) { const uint32_t a = wm.map + 2 * (Y * wm.w + X); const int v = bus_r16(md.cpu, a); return (v >> 1 & 0x3800) | (v & 0x8000) | (v & 0xFFF) << 16; }
static const uint8_t* rom_tile(int t) { const int b = t >> 5; if (!wm.tile_have[b]) { wm.tile_have[b] = 1; tile_block(b); } return &wm.tiles[size_t(t) * 32]; }
static void need_cell(int X, int Y) {
    uint8_t& h = wm.have[size_t(Y) * wm.w + X]; if (h) return; h = 1;
    const int v = map_entry(X, Y); put_cell(X, Y, rom_tile(v >> 16), v & 0xFFFF, v & 0x8000 ? 0x40 : 0);
}
static void wide_begin(MD& m) {                          // before the first line of a frame
    wm.ok = false; const uint32_t mp = rl(MAP) & 0xFFFFFF, g = rl(MAP_GFX) & 0xFFFFFF; const int w = rw(MAP_W), h = rw(MAP_H);
    if (mp < 0x1000 || mp >= 0x200000 || g < 0x1000 || g >= 0x200000 || w < 41 || h < 29 || w > 512 || h > 512 || mp + 2u * w * h > 0x200000 || !m.vdp_h40()) return;
    if (mp != wm.map || g != wm.gfx || w != wm.w || h != wm.h) { wm.map = mp; wm.gfx = g; wm.w = w; wm.h = h; wm.px.assign(size_t(w) * h * 64, 0); wm.have.assign(size_t(w) * h, 0); wm.look.assign(size_t(w) * h, 0); wm.age.assign(size_t(w) * h, 0); wm.known = false; wm.tiles.assign(4096 * 32, 0); wm.tile_have.assign(128, 0); wm.front.assign(size_t(w) * h * 64, 0); wm.front_look = wm.front_age = wm.front; }
    const VDP& v = m.vdp; if ((v.reg[4] & 7) != 7 || (v.reg[16] & 0x33) != 1) return;
    auto near = [](int value, int mod, int about) { int d = (value - about) % mod; if (d < 0) d += mod; if (d >= mod / 2) d -= mod; return about + d; };
    const uint32_t hs = uint32_t(v.reg[13] & 0x3F) << 10; int cx = int16_t(rw(MAP_X)), cy = int16_t(rw(MAP_Y));
    if (cx < -100 && wm.known) { cx = wm.cx; cy = wm.cy; }   // the game is redrawing the page: keep the last position
    wm.x0 = near(-((v.vram[hs + 2] << 8 | v.vram[hs + 3]) & 0x3FF), 512, cx * 8 + 4); wm.y0 = near(v.vsram[1], 256, cy * 8 + 4); wm.yr = v.reg[11] & 4 ? near(v.vsram[39], 256, cy * 8 + 4) : wm.y0;   // swaying picture: each column has its own height
    // is the page what the background plane shows?  remember the cells on the screen as they are now
    int same = 0, seen = 0; const int X0 = wm.x0 >> 3, Y0 = wm.y0 >> 3;
    auto entry = [&](int X, int Y) { const int a = 0xE000 + 2 * ((Y & 31) * 64 + (X & 63)); return v.vram[a] << 8 | v.vram[a + 1]; };
    for (int Y = Y0; Y <= Y0 + 28; Y += 3) for (int X = X0 + (Y & 3); X <= X0 + 40; X += 5) if (X >= 0 && Y >= 0 && X < w && Y < h) { seen++; same += !std::memcmp(rom_tile(map_entry(X, Y) >> 16), v.vram + (entry(X, Y) & 0x7FF) * 32, 32); }
    if (seen < 20 || same * 10 < seen * (wm.known ? 2 : 6)) return;
    wm.known = true; wm.cx = cx; wm.cy = cy;
    const int blank = rw(0x8304) & 0x7FF;
    for (int Y = std::max(0, Y0); Y <= Y0 + 27 && Y < h; Y++) for (int X = std::max(0, X0 + 1); X <= X0 + 39 && X < w; X++) {
        // a cell that differs from the ROM (something broke, a door opened) is remembered once it has stayed so for a while
        const int e = entry(X, Y); if ((e & 0x7FF) == blank) continue; const size_t k = size_t(Y) * w + X; const uint8_t* t = v.vram + (e & 0x7FF) * 32; const int me = map_entry(X, Y);
        if (!((e ^ me) & 0x3800) && !std::memcmp(t, rom_tile(me >> 16), 32)) { wm.age[k] = 0; if (wm.have[k] == 2) wm.have[k] = 0; continue; }
        uint32_t q = uint32_t(e & 0x7800); for (int i = 0; i < 32; i++) q = (q ^ t[i]) * 16777619u;
        if (q != wm.look[k]) { wm.look[k] = q; wm.age[k] = 0; } else if (wm.age[k] < 20 && ++wm.age[k] == 20) { put_cell(X, Y, t, e, me & 0x8000 ? 0x40 : 0); wm.have[k] = 2; }
    }
    wm.p0 = int16_t(rw(PANEL)); wm.p1 = int16_t(rw(PANEL + 2)); wm.p2 = int16_t(rw(PANEL + 4)); wm.p3 = int16_t(rw(PANEL + 6));
    wm.ok = true;
}
static uint32_t rgb(uint16_t c) { auto ch = [](int v) { return uint32_t(v * 2 * 255 / 14); }; return ch(c >> 1 & 7) << 16 | ch(c >> 5 & 7) << 8 | ch(c >> 9 & 7); }
// the page at strip or picture position x (0 = left edge of the picture); sway: how far the water moves this line
static int page_pixel(int x, int Y, int sway, bool& front) {
    front = true; if (Y < 0 || Y >= wm.h * 8) return 0;
    auto at = [&](int X, int& b) {                       // true: part of the page's lines and borders, which stand still
        b = 0; if (X < 0 || X >= wm.w * 8) return true;
        const int cx = X >> 3, cy = Y >> 3; need_cell(cx, cy); b = wm.px[size_t(Y) * wm.w * 8 + X]; return (b & 0x40) || cx < wm.p0 || cy < wm.p1 || cx > wm.p2 || cy > wm.p3; };
    int b, c; const int X = wm.x0 + x; front = at(X, b);
    if (sway && !front) { if (!at(X + sway, c)) b = c; else if (!at(X - sway, c)) b = c; }   // at the border the water sways back
    return b & 0x3F;
}
static void side_line(MD& m, int y) {
    if (y == 0) wide_begin(m);
    VDP& v = m.vdp; m.edge_line = -1; if (!wm.ok || y >= 224) return; v.side_ok = true;
    int sway = 0; const uint8_t* fore = nullptr;
    if (const int mode = v.reg[11] & 3) {                // water: each line has its own scroll position
        const uint32_t hs = (uint32_t(v.reg[13] & 0x3F) << 10) + 4 * (mode == 2 ? y & ~7 : mode == 3 ? y : y & 7); 
        auto pos = [&](int k) { int d = (-((v.vram[hs + k] << 8 | v.vram[hs + k + 1]) & 0x3FF) - (wm.cx * 8 + 4)) % 512; if (d < 0) d += 512; if (d >= 256) d -= 512; return wm.cx * 8 + 4 + d; };
        const int back = pos(2), still = pos(0); wm.x0 = back; if (std::abs(back - still) <= 16) { wm.x0 = still; sway = back - still; }
        const int Y = m.edge_cover && mode == 3 && wm.x0 == still ? wm.y0 + y : -1;
        if (Y >= 0 && Y < wm.h * 8) { const size_t row = size_t(Y) * wm.w * 8; fore = &wm.front[row]; const int vy = v.vsram[0] + y;
            for (int x = 0; x < 320; x++) { const int X = still + x; if (X < 0 || X >= wm.w * 8) continue;
                const int a = ((v.reg[2] & 0x38) << 10) + 2 * ((vy >> 3 & 31) * 64 + (X >> 3 & 63)), e = v.vram[a] << 8 | v.vram[a + 1], q = e & 0x800 ? 7 - (X & 7) : X & 7, b = v.vram[(e & 0x7FF) * 32 + (e & 0x1000 ? 7 - (vy & 7) : vy & 7) * 4 + (q >> 1)], c = q & 1 ? b & 15 : b >> 4;
                const uint8_t p = uint8_t(c ? (e >> 9 & 0x30) | c | (e & 0x8000 ? 0x40 : 0) : 0); uint8_t &look = wm.front_look[row + X], &age = wm.front_age[row + X];
                if (p != look) { look = p; age = 0; } else if (age < 20 && ++age == 20) wm.front[row + X] = p; } } }   // the front plane has the page's lines and stands still
    for (int x = 0; x < 16; x++) { bool f; const int c = page_pixel(x, wm.y0 + y, sway, f); m.edge[x] = uint8_t(c ? c : v.reg[7] & 0x3F); } m.edge_line = y;
    uint32_t* out = v.side[y]; const uint32_t bg = rgb(v.cram[v.reg[7] & 0x3F]);
    if (!(v.reg[1] & 0x40)) { std::fill_n(out, 2 * SIDE_W, bg); return; }
    uint8_t spr[2 * SIDE_W] = {};                        // colour, bit 6: priority
    const uint32_t sat = uint32_t(v.reg[5] & 0x7E) << 9; int idx = 0; bool masked = false, seen_x = false;
    for (int i = 0; i < 80; i++) {
        const uint16_t w0 = v.sat_cache[idx * 4], w1 = v.sat_cache[idx * 4 + 1]; const int sy = (w0 & 0x1FF) - 128, vs = (w1 >> 8 & 3) + 1, hz = (w1 >> 10 & 3) + 1;
        if (y >= sy && y < sy + vs * 8) {
            const uint8_t* e = v.vram + sat + idx * 8 + 4; const int w2 = e[0] << 8 | e[1], raw = (e[2] << 8 | e[3]) & 0x1FF; int sx = raw - 128;
            if (raw == 0) { if (seen_x) masked = true; } else seen_x = true;
            if (true_x_ok && (true_x[0][idx] & 0x1FF) == raw) sx = true_x[0][idx] - 128;   // the full position: the table only has 9 bits
            if (!masked && (sx < 0 || sx + hz * 8 > 320)) { int row = y - sy; if (w2 & 0x1000) row = vs * 8 - 1 - row;
                for (int c = 0; c < hz * 8; c++) { const int x = sx + c; const int o = x >= -SIDE_W && x < 0 ? x + SIDE_W : x >= 320 && x < 320 + SIDE_W ? x - 320 + SIDE_W : -1; if (o < 0 || spr[o]) continue;
                    const int cc = w2 & 0x800 ? hz * 8 - 1 - c : c, t = (w2 & 0x7FF) + (cc >> 3) * vs + (row >> 3); const uint8_t b = v.vram[(t * 32 + (row & 7) * 4 + (cc >> 1 & 3)) & 0xFFFF]; const int p = cc & 1 ? b & 15 : b >> 4; if (p) spr[o] = uint8_t((w2 >> 9 & 0x30) | p | (w2 & 0x8000 ? 0x40 : 0)); } }
        }
        idx = w1 & 0x7F; if (!idx || idx >= 80) break;
    }
    for (int o = 0; o < 2 * SIDE_W; o++) {
        const int Y = (o < SIDE_W || !(v.reg[11] & 4) ? wm.y0 : wm.yr) + y;
        bool front; int b = page_pixel(o < SIDE_W ? o - SIDE_W : 320 + o - SIDE_W, Y, sway, front);
        if (const int X = wm.x0 + (o < SIDE_W ? o - SIDE_W : 320 + o - SIDE_W); fore && !front && X >= 0 && X < wm.w * 8 && fore[X]) { b = fore[X] & 0x3F; front = fore[X] & 0x40; }
        const int s = spr[o]; const int c = s && ((s & 0x40) || !front || !b) ? s & 0x3F : b;
        out[o] = c ? rgb(v.cram[c]) : bg;
    }
}
static void game_wide_x(int index, int x) { if (index >= 0 && index < 81) true_x[1][index] = int16_t(x); }
bool game_hooked(uint32_t at) { return at == 0x1E4750 || at == 0x308C || at == 0x3068 || at == 0x1CD2F8 || at == 0x1CD2DE || at == 0x1CD374; }
int game_code(MD& m, uint32_t at) {
    M68K& c = m.cpu;
    if (at == 0x1CD374) { game_wide_x(int(c.d[6] & 0xFF) - 1, int16_t(c.d[0])); return HOOK_ON; }
    if (at == 0x1CD2F8 || at == 0x1CD2DE) {              // the left edge: draw objects up to 54 pixels outside
        if (!m.wide) return HOOK_ON;
        const int x = int16_t(c.d[0]); c.pc = (at == 0x1CD2F8 ? x <= -SIDE_W : x >= SIDE_W) ? 0x1CD2B4 : at + 2;
        m.t += 10 * m.cpu_t; m.n_native++; return m.t >= m.next ? HOOK_LEAVE : HOOK_MOVED;
    }
    return game_hook(m, at) ? HOOK_MOVED : HOOK_ON;
}
static void sat_sent(MD&) { std::memcpy(true_x[0], true_x[1], sizeof true_x[0]); true_x_ok = true; }
void game_wide(bool on) {
    md.wide = on; md.side_line = side_line; md.sat_dma = sat_sent;
    // the game leaves out objects beyond 320 pixels: let it draw them up to the edge of the strips
    const int lim = 0x140 + (on ? SIDE_W : 0);
    auto p = [&](uint32_t a, int v) { md.rom[a] = uint8_t(v >> 8); md.rom[a + 1] = uint8_t(v); };
    p(0x1CD2EA, -lim); p(0x1CD304, lim);
}
// ---- the machine ----
Translation translation;
bool game_init(const std::vector<uint8_t>& rom, bool recompile) { rom_image = rom; md.init(rom, M_NTSC_U, 0, "rom"); dec.init(rom, M_NTSC_U, 0, "rom"); md.sound.stream(53693175.0); if (recompile) translate(md, translation); return true; }
static void forget() { items_forget(); true_x_ok = false; wm.map = 0; }
void game_reset() { md.reset(); md.sound.stream(53693175.0); forget(); }
void game_frame(uint16_t buttons) {
    md.pad[0].buttons = buttons; md.pad[0].six = true;
    if (cheats.page) md.ram[START_PAGE] = uint8_t(cheats.page - 1);
    if (game_playing()) {
        if (cheats.energy && rw(ENERGY) > 0 && rw(ENERGY) < 0x8000) ww(ENERGY, ENERGY_MAX);
        if (cheats.lives && md.ram[LIVES] < 3) md.ram[LIVES] = 3;
    } else items_forget();
    static bool was; if (cheats.invincible) md.ram[NO_HURT] = 0xFF; else if (was) md.ram[NO_HURT] = 0; was = cheats.invincible;
    md.run_frame_native();
    md.sound.sync(md.t);
}
static const char MAGIC[8] = { 'C', 'Z', 'S', 'T', 'A', 'T', '0', '1' };
bool game_save(std::vector<uint8_t>& out) { out.assign(MAGIC, MAGIC + 8); StateIO s{ out, true }; md.state(s); return true; }
bool game_load(std::vector<uint8_t>& in) {
    std::vector<uint8_t> back; game_save(back); if (in.size() != back.size() || std::memcmp(in.data(), MAGIC, 8)) return false;
    StateIO s{ in, false, 8 }; md.state(s); if (!s.ok) { StateIO r{ back, false, 8 }; md.state(r); return false; } forget(); return true;
}
