// macOS: controllers through SDL3 gamepads, for input.cpp. PlayStation 4 and 5 controllers answer the ds4_* functions of pad.h (with
// their motion sensors); every other gamepad answers XInputGetState / XInputSetState (include/xinput.h). On Windows ds4.cpp reads the
// PlayStation controllers' HID reports itself; SDL does that here, and gives the sensors in SI units on the controller's own axes,
// which this file turns into PS3 units as ds4_decode does (512 = zero, 113 per g, 123 per 90 deg/s).
// Unchecked so far: the signs of the sensor axes against a real controller (docs/MACOS.md, "What we learned").
#include "app.h"
#include "../pad.h"
#include <windows.h>
#include <xinput.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

void kz_log(const char* fmt, ...);

namespace {
struct Pad { SDL_JoystickID id; SDL_Gamepad* g; bool ps; const char* kind; bool sensors; };
std::mutex lock; std::vector<Pad> pads; // in the order they came, PlayStation and others alike
bool started;
uint16_t ps3_axis(float v) { return (uint16_t)std::clamp(512.0f + v, 0.0f, 1023.0f); }
Pad* nth(bool ps, int n) { for (auto& p : pads) if (p.ps == ps && !n--) return &p; return nullptr; }
void on_event(const void* ev) {
    const SDL_Event& e = *(const SDL_Event*)ev;
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
        SDL_Gamepad* g = SDL_OpenGamepad(e.gdevice.which); if (!g) return;
        const SDL_GamepadType t = SDL_GetGamepadType(g); const bool ps = t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5;
        bool sensors = false; if (ps) sensors = SDL_SetGamepadSensorEnabled(g, SDL_SENSOR_ACCEL, true) && SDL_SetGamepadSensorEnabled(g, SDL_SENSOR_GYRO, true);
        std::lock_guard l(lock); pads.push_back({ e.gdevice.which, g, ps, t == SDL_GAMEPAD_TYPE_PS5 ? "PS5" : t == SDL_GAMEPAD_TYPE_PS4 ? "PS4" : "other", sensors });
        kz_log("controller connected: %s (%s%s)", SDL_GetGamepadName(g), ps ? pads.back().kind : "XInput-like", ps ? (sensors ? ", motion sensors" : ", no motion sensors") : "");
    } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
        std::lock_guard l(lock); for (auto i = pads.begin(); i != pads.end(); ++i) if (i->id == e.gdevice.which) { kz_log("controller disconnected: %s", i->kind); SDL_CloseGamepad(i->g); pads.erase(i); break; }
    }
}
uint8_t axis8(Sint16 v) { return (uint8_t)((v + 32768) >> 8); }
void read_buttons(SDL_Gamepad* g, PadState& p) {
    auto on = [g](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b) ? 1 : 0; };
    const Sint16 lt = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), rt = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    p.l2 = (uint8_t)std::min(255, lt / 128); p.r2 = (uint8_t)std::min(255, rt / 128);
    p.d1 = (uint8_t)(on(SDL_GAMEPAD_BUTTON_BACK) | on(SDL_GAMEPAD_BUTTON_LEFT_STICK) << 1 | on(SDL_GAMEPAD_BUTTON_RIGHT_STICK) << 2 | on(SDL_GAMEPAD_BUTTON_START) << 3 |
        on(SDL_GAMEPAD_BUTTON_DPAD_UP) << 4 | on(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) << 5 | on(SDL_GAMEPAD_BUTTON_DPAD_DOWN) << 6 | on(SDL_GAMEPAD_BUTTON_DPAD_LEFT) << 7);
    p.d2 = (uint8_t)((p.l2 > 30) | (p.r2 > 30) << 1 | on(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) << 2 | on(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) << 3 |
        on(SDL_GAMEPAD_BUTTON_NORTH) << 4 | on(SDL_GAMEPAD_BUTTON_EAST) << 5 | on(SDL_GAMEPAD_BUTTON_SOUTH) << 6 | on(SDL_GAMEPAD_BUTTON_WEST) << 7);
    // SDL's sticks, like the PS3's, count down and right as positive
    p.lx = axis8(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX)); p.ly = axis8(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
    p.rx = axis8(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX)); p.ry = axis8(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
}
}

void pad_tilt(PadState& s, float t) { // as ds4.cpp: a pad without sensors, turned by -1 .. 1 (90 degrees either way)
    float a = std::clamp(t, -1.0f, 1.0f) * 1.5707963f; s.sx = ps3_axis(113.0f * std::sin(a)); s.sy = ps3_axis(-113.0f * std::cos(a));
}
// The main thread opens and closes gamepads as they come and go, from the start: XInput pads need no start call on Windows either.
static const bool listening = (kz_mac::add_event_listener(on_event), true);
void ds4_start() { std::lock_guard l(lock); started = true; }
int ds4_count() { std::lock_guard l(lock); return (int)std::count_if(pads.begin(), pads.end(), [](const Pad& p) { return p.ps; }); }
bool ds4_get(int index, PadState& out) {
    std::lock_guard l(lock); Pad* p = nth(true, index); if (!p) return false;
    out = {}; read_buttons(p->g, out);
    if (p->sensors) {
        float acc[3] = {}, gyro[3] = {};
        if (SDL_GetGamepadSensorData(p->g, SDL_SENSOR_ACCEL, acc, 3) && SDL_GetGamepadSensorData(p->g, SDL_SENSOR_GYRO, gyro, 3)) {
            const float per_g = -113.0f / SDL_STANDARD_GRAVITY;
            out.sx = ps3_axis(acc[0] * per_g); out.sy = ps3_axis(acc[1] * per_g); out.sz = ps3_axis(acc[2] * per_g);
            out.sg = ps3_axis(-(123.0f / 90.0f) * gyro[1] * 57.2957795f); out.motion = true;
        }
    }
    return true;
}
void ds4_rumble(int index, uint8_t small_on, uint8_t large) {
    std::lock_guard l(lock); if (Pad* p = nth(true, index)) SDL_RumbleGamepad(p->g, (Uint16)(large * 257), small_on ? 0xFFFF : 0, 60000); // until the next call, as on Windows
}
const char* ds4_kind(int index) { std::lock_guard l(lock); Pad* p = nth(true, index); return p ? p->kind : nullptr; }

DWORD XInputGetState(DWORD user, XINPUT_STATE* s) {
    std::lock_guard l(lock); Pad* p = nth(false, (int)user); if (!p) return ERROR_DEVICE_NOT_CONNECTED;
    SDL_Gamepad* g = p->g; auto on = [g](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); }; XINPUT_GAMEPAD& x = s->Gamepad; x = {};
    static const struct { SDL_GamepadButton b; WORD m; } map[] = { { SDL_GAMEPAD_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT }, { SDL_GAMEPAD_BUTTON_START, XINPUT_GAMEPAD_START },
        { SDL_GAMEPAD_BUTTON_BACK, XINPUT_GAMEPAD_BACK }, { SDL_GAMEPAD_BUTTON_LEFT_STICK, XINPUT_GAMEPAD_LEFT_THUMB }, { SDL_GAMEPAD_BUTTON_RIGHT_STICK, XINPUT_GAMEPAD_RIGHT_THUMB },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER }, { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER }, { SDL_GAMEPAD_BUTTON_SOUTH, XINPUT_GAMEPAD_A },
        { SDL_GAMEPAD_BUTTON_EAST, XINPUT_GAMEPAD_B }, { SDL_GAMEPAD_BUTTON_WEST, XINPUT_GAMEPAD_X }, { SDL_GAMEPAD_BUTTON_NORTH, XINPUT_GAMEPAD_Y } };
    for (auto& m : map) if (on(m.b)) x.wButtons |= m.m;
    x.bLeftTrigger = (BYTE)std::min(255, SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 128); x.bRightTrigger = (BYTE)std::min(255, SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 128);
    auto up = [](Sint16 v) { return (SHORT)std::clamp(-(int)v - 1, -32768, 32767); }; // XInput counts up as positive, SDL down
    x.sThumbLX = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX); x.sThumbLY = up(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
    x.sThumbRX = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX); x.sThumbRY = up(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
    static DWORD packet; s->dwPacketNumber = ++packet; return ERROR_SUCCESS;
}
DWORD XInputSetState(DWORD user, XINPUT_VIBRATION* v) {
    std::lock_guard l(lock); Pad* p = nth(false, (int)user); if (!p) return ERROR_DEVICE_NOT_CONNECTED;
    SDL_RumbleGamepad(p->g, v->wLeftMotorSpeed, v->wRightMotorSpeed, 60000); return ERROR_SUCCESS;
}
