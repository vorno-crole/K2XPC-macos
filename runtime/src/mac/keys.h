// macOS: keys in kbm.cpp's terms (PS/2 set 1 scan codes, +0x100 for E0 keys) from SDL scancodes, and their letters. See keys.cpp.
#pragma once
#include <string>
namespace kz_mac {
int ps2_from_sdl(int sdl_scancode);   // 0: a key kbm.cpp does not know
int sdl_from_ps2(int ps2);
std::string key_char(int ps2);        // the key's character on the current layout, upper case (UTF-8); empty if it has none
}
