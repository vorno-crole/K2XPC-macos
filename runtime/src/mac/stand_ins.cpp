// macOS: what launcher.cpp, dialogs.cpp, display_sync.cpp, game_build.cpp, profile.cpp and sampler.cpp provide on Windows, where those files
// are all platform. Each either does the same with macOS means or says plainly that it is not there yet; none pretends.
#include "app.h"
#include "../dialogs.h"
#include "../display_sync.h"
#include "../game_build.h"
#include "../launcher.h"
#include "../runtime.h"
#include <windows.h>
#include <SDL3/SDL.h>
#include <atomic>
#include <thread>

// ---- dialogs.cpp
std::wstring widen(const std::string& utf8) { return kz_wide(utf8.c_str()); }
int dialog_pick(const wchar_t* title, const wchar_t* text, const std::vector<std::wstring>& rows, const wchar_t* ok, const wchar_t* cancel) {
    // A message box with a button for each row, and one to cancel. (Windows shows a list; there are few rows here: saves to delete.)
    struct Ask { std::string title, text, cancel; std::vector<std::string> rows; int chosen = -1; } a{ kz_utf8(title), kz_utf8(text) + "\n\n" + kz_utf8(ok) + ":", kz_utf8(cancel), {} };
    for (auto& r : rows) a.rows.push_back(kz_utf8(r.c_str()));
    kz_mac::run_on_main([](void* p) {
        Ask& a = *(Ask*)p; std::vector<SDL_MessageBoxButtonData> b;
        for (size_t i = 0; i < a.rows.size(); i++) b.push_back({ 0, (int)i, a.rows[i].c_str() });
        b.push_back({ SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, -1, a.cancel.c_str() });
        SDL_MessageBoxData d{ SDL_MESSAGEBOX_WARNING, (SDL_Window*)kz_mac::sdl_window(), a.title.c_str(), a.text.c_str(), (int)b.size(), b.data(), nullptr };
        int id = -1; if (SDL_ShowMessageBox(&d, &id)) a.chosen = id;
    }, &a);
    return a.chosen;
}
TextResult dialog_text(const wchar_t* prompt, std::wstring&, size_t) {
    kz_log("dialogs: the game asked for text (\"%s\"); text entry is not on macOS yet, so it is cancelled", kz_utf8(prompt).c_str()); return TextResult::cancelled;
}
void dialog_text_abort() {}
bool kz_mac_trash(const char* path); // trash.mm
bool recycle(const std::filesystem::path& p) { return kz_mac_trash(p.c_str()); }

// ---- display_sync.cpp: the window's display mode through SDL, looked up on the main thread once a second. Following the display's own
// refresh (display_wait) is not ported yet: false, so gcm.cpp keeps to its timer, as on a Windows system without the driver's call.
static std::atomic<int> mode_w{ 0 }, mode_h{ 0 }; static std::atomic<float> mode_hz{ 0 };
static void look() {
    static std::atomic<uint64_t> next{ 0 }; const uint64_t now = GetTickCount64(); if (now < next) return; next = now + 1000;
    kz_mac::run_on_main([](void*) {
        SDL_Window* w = (SDL_Window*)kz_mac::sdl_window(); const SDL_DisplayID d = w ? SDL_GetDisplayForWindow(w) : SDL_GetPrimaryDisplay();
        if (const SDL_DisplayMode* m = d ? SDL_GetCurrentDisplayMode(d) : nullptr) { mode_w = (int)(m->w * m->pixel_density); mode_h = (int)(m->h * m->pixel_density); mode_hz = m->refresh_rate; }
    }, nullptr);
}
void display_window(void*) { look(); }
void display_size(int& w, int& h) { look(); w = mode_w; h = mode_h; }
double display_hz() { look(); return mode_hz; }
double display_follow(bool* sync) { look(); if (sync) *sync = false; return mode_hz; }
bool display_wait() { return false; }

// ---- launcher.cpp: not on macOS yet. kz2 starts with the EBOOT's path instead (docs/MACOS.md, "How to run").
LaunchChoice launcher_run(bool) {
    fprintf(stderr, "The launcher is not on macOS yet. Start the game with its EBOOT:\n  kz2 <update 1.29>/USRDIR/EBOOT.elf [user folder]   (KZ_DISC names the disc's folder)\n");
    return {};
}

// ---- game_build.cpp: on macOS the game code is built by CMake (cmake/macos.cmake), not by the launcher
std::filesystem::path game_install_root() {
    if (const wchar_t* e = _wgetenv(L"KZ_SDK_ROOT")) return kz_utf8(e);
    wchar_t b[1024]; GetModuleFileNameW(nullptr, b, 1024); return std::filesystem::path(kz_utf8(b)).parent_path();
}
bool game_build_run(GameBuild& b) {
    std::lock_guard g(b.lock); b.error = "building the game code from the launcher is not on macOS yet: it is built with CMake (docs/MACOS.md, \"Build\")"; b.stage = BuildStage::failed; return false;
}

// ---- profile.cpp, sampler.cpp: Windows debug-help profilers. On macOS: Instruments, or `sample <pid> 10`.
void profile_start() { if (getenv("KZ_PROFILE") || getenv("KZ_SAMPLE")) kz_log("profiler: KZ_PROFILE and KZ_SAMPLE are not on macOS; use `sample <pid> 10` or Instruments"); }
std::atomic<u64> main_loop_start{ 0 };
