// macOS: keys in kbm.cpp's terms. kbm.cpp counts keys as Windows raw input gives them: PS/2 set 1 scan codes, 0x100 added for the
// E0 (extended) ones. SDL gives USB HID usages (SDL_Scancode). Both name the key's place on the keyboard, not its letter, so a
// binding means the same key on every layout; the letter shown is the layout's (key_char).
#include "keys.h"
#include <SDL3/SDL.h>
#include <cwctype>

namespace kz_mac {
static const struct { SDL_Scancode sdl; int ps2; } table[] = {
    { SDL_SCANCODE_A, 0x1E }, { SDL_SCANCODE_B, 0x30 }, { SDL_SCANCODE_C, 0x2E }, { SDL_SCANCODE_D, 0x20 }, { SDL_SCANCODE_E, 0x12 }, { SDL_SCANCODE_F, 0x21 },
    { SDL_SCANCODE_G, 0x22 }, { SDL_SCANCODE_H, 0x23 }, { SDL_SCANCODE_I, 0x17 }, { SDL_SCANCODE_J, 0x24 }, { SDL_SCANCODE_K, 0x25 }, { SDL_SCANCODE_L, 0x26 },
    { SDL_SCANCODE_M, 0x32 }, { SDL_SCANCODE_N, 0x31 }, { SDL_SCANCODE_O, 0x18 }, { SDL_SCANCODE_P, 0x19 }, { SDL_SCANCODE_Q, 0x10 }, { SDL_SCANCODE_R, 0x13 },
    { SDL_SCANCODE_S, 0x1F }, { SDL_SCANCODE_T, 0x14 }, { SDL_SCANCODE_U, 0x16 }, { SDL_SCANCODE_V, 0x2F }, { SDL_SCANCODE_W, 0x11 }, { SDL_SCANCODE_X, 0x2D },
    { SDL_SCANCODE_Y, 0x15 }, { SDL_SCANCODE_Z, 0x2C },
    { SDL_SCANCODE_1, 0x02 }, { SDL_SCANCODE_2, 0x03 }, { SDL_SCANCODE_3, 0x04 }, { SDL_SCANCODE_4, 0x05 }, { SDL_SCANCODE_5, 0x06 }, { SDL_SCANCODE_6, 0x07 },
    { SDL_SCANCODE_7, 0x08 }, { SDL_SCANCODE_8, 0x09 }, { SDL_SCANCODE_9, 0x0A }, { SDL_SCANCODE_0, 0x0B },
    { SDL_SCANCODE_RETURN, 0x1C }, { SDL_SCANCODE_ESCAPE, 0x01 }, { SDL_SCANCODE_BACKSPACE, 0x0E }, { SDL_SCANCODE_TAB, 0x0F }, { SDL_SCANCODE_SPACE, 0x39 },
    { SDL_SCANCODE_MINUS, 0x0C }, { SDL_SCANCODE_EQUALS, 0x0D }, { SDL_SCANCODE_LEFTBRACKET, 0x1A }, { SDL_SCANCODE_RIGHTBRACKET, 0x1B }, { SDL_SCANCODE_BACKSLASH, 0x2B },
    { SDL_SCANCODE_NONUSHASH, 0x2B }, { SDL_SCANCODE_SEMICOLON, 0x27 }, { SDL_SCANCODE_APOSTROPHE, 0x28 }, { SDL_SCANCODE_GRAVE, 0x29 }, { SDL_SCANCODE_COMMA, 0x33 },
    { SDL_SCANCODE_PERIOD, 0x34 }, { SDL_SCANCODE_SLASH, 0x35 }, { SDL_SCANCODE_CAPSLOCK, 0x3A }, { SDL_SCANCODE_NONUSBACKSLASH, 0x56 },
    { SDL_SCANCODE_F1, 0x3B }, { SDL_SCANCODE_F2, 0x3C }, { SDL_SCANCODE_F3, 0x3D }, { SDL_SCANCODE_F4, 0x3E }, { SDL_SCANCODE_F5, 0x3F }, { SDL_SCANCODE_F6, 0x40 },
    { SDL_SCANCODE_F7, 0x41 }, { SDL_SCANCODE_F8, 0x42 }, { SDL_SCANCODE_F9, 0x43 }, { SDL_SCANCODE_F10, 0x44 }, { SDL_SCANCODE_F11, 0x57 }, { SDL_SCANCODE_F12, 0x58 },
    { SDL_SCANCODE_PRINTSCREEN, 0x137 }, { SDL_SCANCODE_SCROLLLOCK, 0x46 }, { SDL_SCANCODE_INSERT, 0x152 }, { SDL_SCANCODE_HOME, 0x147 }, { SDL_SCANCODE_PAGEUP, 0x149 },
    { SDL_SCANCODE_DELETE, 0x153 }, { SDL_SCANCODE_END, 0x14F }, { SDL_SCANCODE_PAGEDOWN, 0x151 }, { SDL_SCANCODE_RIGHT, 0x14D }, { SDL_SCANCODE_LEFT, 0x14B },
    { SDL_SCANCODE_DOWN, 0x150 }, { SDL_SCANCODE_UP, 0x148 }, { SDL_SCANCODE_NUMLOCKCLEAR, 0x145 },
    { SDL_SCANCODE_KP_DIVIDE, 0x135 }, { SDL_SCANCODE_KP_MULTIPLY, 0x37 }, { SDL_SCANCODE_KP_MINUS, 0x4A }, { SDL_SCANCODE_KP_PLUS, 0x4E }, { SDL_SCANCODE_KP_ENTER, 0x11C },
    { SDL_SCANCODE_KP_1, 0x4F }, { SDL_SCANCODE_KP_2, 0x50 }, { SDL_SCANCODE_KP_3, 0x51 }, { SDL_SCANCODE_KP_4, 0x4B }, { SDL_SCANCODE_KP_5, 0x4C }, { SDL_SCANCODE_KP_6, 0x4D },
    { SDL_SCANCODE_KP_7, 0x47 }, { SDL_SCANCODE_KP_8, 0x48 }, { SDL_SCANCODE_KP_9, 0x49 }, { SDL_SCANCODE_KP_0, 0x52 }, { SDL_SCANCODE_KP_PERIOD, 0x53 }, { SDL_SCANCODE_KP_EQUALS, 0x59 },
    { SDL_SCANCODE_APPLICATION, 0x15D }, { SDL_SCANCODE_LCTRL, 0x1D }, { SDL_SCANCODE_LSHIFT, 0x2A }, { SDL_SCANCODE_LALT, 0x38 }, { SDL_SCANCODE_LGUI, 0x15B },
    { SDL_SCANCODE_RCTRL, 0x11D }, { SDL_SCANCODE_RSHIFT, 0x36 }, { SDL_SCANCODE_RALT, 0x138 }, { SDL_SCANCODE_RGUI, 0x15C } };

int ps2_from_sdl(int sdl) { for (auto& t : table) if (t.sdl == sdl) return t.ps2; return 0; }
int sdl_from_ps2(int ps2) { for (auto& t : table) if (t.ps2 == ps2) return t.sdl; return 0; }
std::string key_char(int ps2) { // the printable character of this key on the keyboard's own layout, upper case; empty if none
    const int sc = sdl_from_ps2(ps2); if (!sc) return {};
    const SDL_Keycode k = SDL_GetKeyFromScancode((SDL_Scancode)sc, SDL_KMOD_NONE, false);
    if (k & SDLK_SCANCODE_MASK || k <= 32 || k == 127 || k > 0x24F) return {};
    const uint32_t c = (uint32_t)std::towupper((wint_t)k); std::string o;
    if (c < 0x80) o += (char)c; else { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 63)); }
    return o;
}
}
