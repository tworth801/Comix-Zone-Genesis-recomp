// The recompiler: turns the 68000 code in the player's own ROM into x86-64 machine code, in memory, when the program starts.
#pragma once
#include "../runtime/md.h"
struct Translation { int instructions = 0, bytes = 0; double ms = 0; };
extern Translation translation;            // of the running game
bool translate(MD& m, Translation& info);   // false: no memory for it; the game then runs in the interpreter
void translate_off(MD& m);
int translate_list(const std::vector<uint8_t>& rom, std::vector<std::pair<uint32_t, int>>& code);   // address, length (for the tests)
