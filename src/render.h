// Direct3D 11 output: draws the 428 x 224 picture at the chosen resolution and style, then the menu over it.
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
constexpr int TEX_W = 428, TEX_H = 224, TEX_SIDE = 54;
struct Picture {
    const uint32_t* px;              // TEX_W x TEX_H, 0xAARRGGBB: strip, 320 pixels, strip
    float side;                      // visible game pixels beside the picture on each side (0: none)
    RECT game;                       // where the 320 x 224 picture goes in the window
    int style; bool scan;            // 0 sharp pixels, 1 smooth, 2 redrawn edges
    const uint32_t* ui; RECT ui_at; bool ui_changed; float dim;
};
bool render_init(HWND, std::string& error);
void render_resize(int w, int h);
bool render_set_lines(int lines);    // height of the drawn picture: 224 to 2160
bool render_present(const Picture&, int sync);
bool render_shot(std::wstring path); // the window as a BMP
