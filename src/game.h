// Comix Zone (USA) specific parts: cheats, widescreen strips, save states.
#pragma once
#include "../runtime/md.h"
#include <string>
constexpr uint32_t ROM_CRC = 0x17DA0354;
struct Cheats {
    bool energy, invincible, lives, items, onehit;
    int page;                        // 0: normal start, 1-6: a new game starts on this page
};
extern Cheats cheats;
extern MD md;
enum { ITEM_KINDS = 6 };
extern const uint16_t item_ids[ITEM_KINDS];
bool game_init(const std::vector<uint8_t>& rom, bool recompile = true);
// places in the game's code where this program steps in: the translated code calls game_code there
enum { HOOK_ON, HOOK_MOVED, HOOK_LEAVE };   // go on; the PC was changed; back to the runtime
bool game_hooked(uint32_t at);
int game_code(MD& m, uint32_t at);
void game_reset();
void game_wide(bool on);
void game_frame(uint16_t buttons);   // one 1/60 s frame
bool game_playing();                 // a comic page is being played
void game_next_page();
bool game_give(int kind);            // fill the three item boxes with one kind
bool game_save(std::vector<uint8_t>& out);
bool game_load(std::vector<uint8_t>& in);
