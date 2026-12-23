// macOS: what launcher.cpp, dialogs.cpp, display_sync.cpp, game_build.cpp, profile.cpp and sampler.cpp provide on Windows, where those files
// are all platform. Each either does the same with macOS means or says plainly that it is not there yet; none pretends.
#include "app.h"
#include "../dialogs.h"
#include "../game_build.h"
#include "../launcher.h"
#include "../runtime.h"
#include <windows.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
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

// ---- display_sync.cpp: runtime/src/mac/display_link.mm

// ---- launcher.cpp: not on macOS yet. kz2 starts with the EBOOT's path instead (docs/MACOS.md, "How to run").
LaunchChoice launcher_run(bool) {
    fprintf(stderr, "The launcher is not on macOS yet. Start the game with its EBOOT:\n  kz2 <update 1.29>/USRDIR/EBOOT.elf [user folder]   (KZ_DISC names the disc's folder)\n");
    return {};
}

// ---- game_build.cpp: on macOS the game code is built by CMake (cmake/macos.cmake), not by the launcher
// The map packs (fs.cpp, main.cpp): copied unchanged from game_build.cpp, the rest of which starts processes the Windows way. Keep them the same as there.
namespace fs = std::filesystem;
std::string packs_id(const fs::path* files) { std::string s; std::error_code ec; for (int n = 1; n <= 9; n++) if (!files[n].empty()) if (const auto z = fs::file_size(files[n], ec); !ec) s += (s.empty() ? "" : " ") + std::to_string(n) + ":" + std::to_string(z); return s; }
bool packs_prepared(const fs::path& programs, const std::string& id, bool tried) {
    if (id.empty()) return true; std::vector<std::string> have; { std::ifstream f(programs.parent_path() / "packs.txt"); for (std::string s; f >> s;) have.push_back(s); }
    std::istringstream want(id); for (std::string s; want >> s;) if (std::find(have.begin(), have.end(), s) == have.end() && !(tried && std::find(have.begin(), have.end(), s + "!") != have.end())) return false; return true;
}
PackState pack_check(const fs::path& file) {
    std::error_code ec; const uint64_t size = fs::file_size(file, ec); if (ec || size < 32) return PackState::damaged; std::ifstream f(file, std::ios::binary); std::vector<uint8_t> h(32); if (!f.read((char*)h.data(), 32)) return PackState::damaged;
    if (!memcmp(h.data(), "NPD", 4) || !memcmp(h.data(), "SCE", 4)) return PackState::encrypted; if (memcmp(h.data(), "PSAR", 4)) return PackState::damaged;
    auto be = [&](size_t at, int n) { uint64_t v = 0; while (n--) v = v << 8 | h[at++]; return v; }; const uint64_t toc = be(12, 4), each = be(16, 4), count = be(20, 4), block = be(24, 4);
    if (each != 30 || !count || !block || toc > size || toc > (64u << 20) || 32 + count * each > toc) return PackState::damaged;
    h.resize((size_t)toc); if (!f.read((char*)h.data() + 32, (std::streamsize)toc - 32)) return PackState::damaged;
    const int w = block <= 0x10000 ? 2 : block <= 0x1000000 ? 3 : 4; const size_t sizes = 32 + (size_t)(count * each), blocks = (h.size() - sizes) / w; // after the entries: the packed size of every block, 0 for a full one
    for (uint64_t i = 0; i < count; i++) { const size_t e = 32 + (size_t)(i * each); uint64_t b = be(e + 16, 4), left = be(e + 20, 5), at = be(e + 25, 5);
        for (; left; b++) { if (b >= blocks) return PackState::damaged; const uint64_t n = be(sizes + (size_t)b * w, w), want = std::min(left, block); at += n ? n : block; if (at > size) return PackState::damaged; left -= want; } }
    return PackState::whole;
}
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
