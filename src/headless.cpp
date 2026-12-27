// Test program without a window: headless ROM MODE [page] [frames] [outdir]
#include "game.h"
#include "translate.h"
#include <cstdio>
#include <cstdlib>
#include <chrono>
static void ppm(const std::string& p) { FILE* f = fopen(p.c_str(), "wb"); const int S = md.vdp.side_out_ok ? SIDE_W : 0; fprintf(f, "P6 %d 224 255\n", 320 + 2 * SIDE_W);
    for (int y = 0; y < 224; y++) for (int x = -SIDE_W; x < 320 + SIDE_W; x++) { uint32_t c = 0x202020; if (x >= 0 && x < 320) c = md.vdp.out[y * MAX_W + x]; else if (S) c = md.vdp.side_out[y][x < 0 ? x + SIDE_W : x - 320 + SIDE_W]; fputc(c >> 16 & 255, f); fputc(c >> 8 & 255, f); fputc(c & 255, f); } fclose(f); }
static uint16_t md_monkey(uint64_t frame, uint32_t seed) {   // a player that presses at random, the same way every time
    uint32_t x = seed * 2654435761u ^ uint32_t(frame / 6) * 40503u ^ 0x9E3779B9u; for (int i = 0; i < 4; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; }
    static const uint16_t dirs[8] = { 0, 1, 2, 4, 8, 8, 5, 9 }; const uint64_t f = frame % 600; return uint16_t(((frame > 90 && f < 4) || (frame < 400 && frame % 120 < 3) ? 0x80 : 0) | (x & 3) << 4 | ((x & 12) == 12 ? 0x40 : 0) | dirs[x >> 4 & 7]);
}
static int w(int a) { return md.ram[a] << 8 | md.ram[a + 1]; }
int main(int n, char** v) {
    std::vector<uint8_t> rom(2097152); FILE* f = fopen(v[1], "rb"); if (!f || fread(rom.data(), 1, rom.size(), f) != rom.size()) return 1; fclose(f);
    const std::string mode = v[2]; const int page = n > 3 ? atoi(v[3]) : 0, N = n > 4 ? atoi(v[4]) : 6000; const std::string out = n > 5 ? v[5] : ".";
    if (mode == "list") { std::vector<std::pair<uint32_t, int>> l; translate_list(rom, l); for (auto& x : l) printf("%06X %d\n", x.first, x.second); return 0; }
    game_init(rom, mode != "interpreter"); fprintf(stderr, "%d instructions translated to %d bytes in %.1f ms\n", translation.instructions, translation.bytes, translation.ms); static MD ref; if (mode == "lockstep") ref.init(rom, M_NTSC_U, 0, "rom");
    if (mode != "lockstep") cheats.page = page;
    if (mode == "wide" || mode == "all") game_wide(true);
    if (mode == "all" || mode == "wide") { cheats.energy = cheats.lives = cheats.invincible = true; }
    if (mode == "all") { cheats.items = cheats.onehit = true; md.no_flicker = true; md.cpu_t = 3; }
    if (mode == "fast") md.cpu_t = n > 6 ? atoi(v[6]) : 3;
    int last = 0, gap = 0, slow = 0, rounds = 0, given = 0; long sides = 0, play = 0; std::vector<uint8_t> st, a, b; std::vector<int16_t> pcm; size_t samples = 0; const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; i++) {
        uint16_t k = md_monkey(i, page + 11); if (mode != "lockstep") { if (!game_playing()) k = i > 200 && i % 40 < 4 ? 0x80 : 0; else k &= ~0x80; }
        if (mode == "items" && game_playing() && ++given % 300 == 100) game_give(given / 300 % 6);
        if (mode == "lockstep") { md.pad[0].buttons = ref.pad[0].buttons = k; md.run_frame_native(); ref.run_frame();
            if (md.t != ref.t || memcmp(md.ram, ref.ram, 65536) || memcmp(md.vdp.vram, ref.vdp.vram, 65536) || memcmp(md.vdp.out, ref.vdp.out, sizeof md.vdp.out) || memcmp(md.zram, ref.zram, 8192)) { printf("DIFFERENT at frame %d pc %06X/%06X\n", i, md.cpu.pc, ref.cpu.pc); return 1; } }
        else game_frame(k);
        md.sound.take(pcm); samples += pcm.size() / 2;
        if (game_playing()) { play++; sides += md.vdp.side_out_ok; gap++; if (w(0xC03E) != last) { rounds++; if (gap > 1) slow++; gap = 0; } last = w(0xC03E); } else gap = -1;
        if (mode == "state" && i == N / 2) { game_save(st); }
        if (mode == "state" && i == N - 1) { game_save(a); std::vector<uint8_t> c = st; if (!game_load(c)) { puts("load FAILED"); return 1; } for (int j = N / 2 + 1; j < N; j++) { uint16_t q = md_monkey(j, page + 11); if (!game_playing()) q = j > 200 && j % 40 < 4 ? 0x80 : 0; else q &= ~0x80; game_frame(q); } game_save(b); printf("state: replay after loading %s (%zu bytes)\n", a == b ? "IDENTICAL" : "different", a.size()); }
        if (N >= 12 && i % (N / 12) == N / 12 - 1 && mode != "lockstep" && mode != "state") { char s[99]; snprintf(s, 99, "/%s%d_%05d.ppm", mode.c_str(), page, i); ppm(out + s); }
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint32_t hash = 2166136261u; for (auto* p : { md.ram, md.vdp.vram }) for (int i = 0; i < 65536; i++) hash = (hash ^ p[i]) * 16777619u; for (int i = 0; i < 224 * MAX_W; i++) hash = (hash ^ md.vdp.out[i]) * 16777619u; if (md.vdp.side_out_ok) for (auto& l : md.vdp.side_out) for (uint32_t x : l) hash = (hash ^ x) * 16777619u; printf("%08X %llu ", hash, (unsigned long long)md.t);
    printf("%s page %d: %d frames %.0f fps, native %.2f%%, playing %ld, strips %ld, rounds %d of which slow %d, energy %04X lives %d, sound %.0f/s\n", mode.c_str(), page, N, N / s, 100. * md.n_native / (md.n_native + md.n_interp), play, sides, rounds, slow, w(0xBF04), md.ram[0xBF06], samples / (N / 59.9227));
}
