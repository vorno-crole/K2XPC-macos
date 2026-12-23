// macOS only: see app.h.
#define VK_USE_PLATFORM_METAL_EXT
#include "app.h"
#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED // main() is ours: no SDL_main
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_metal.h>
#include <mach-o/dyld.h>
#include <climits>
#include <pthread.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int kz_main(int argc, char** argv); // main.cpp's main, renamed on macOS
void kz_log(const char* fmt, ...);

namespace kz_mac {
// Fixed slots: listeners are added from other threads while the main thread walks them
static std::atomic<void (*)(const void*)> listener[8]; static std::atomic<int> listener_count;
void add_event_listener(void (*l)(const void*)) { const int i = listener_count.fetch_add(1); if (i >= 8) { fprintf(stderr, "FATAL: more than 8 event listeners\n"); abort(); } listener[i].store(l, std::memory_order_release); }
static SDL_Window* win; static SDL_MetalView view; static void* layer; static void (*window_event)(const WindowEvent&); static std::string error;
const char* last_error() { return error.c_str(); }

// Runs f on the main thread and waits for it; on the main thread itself it runs at once.
template <class F> static void on_main(F&& f) {
    struct Call { F* f; } c{ &f };
    if (!SDL_RunOnMainThread([](void* p) { (*static_cast<Call*>(p)->f)(); }, &c, true)) { error = SDL_GetError(); kz_log("macOS: a call on the main thread failed: %s", error.c_str()); }
}
static void send_size() { int w = 0, h = 0; SDL_GetWindowSizeInPixels(win, &w, &h); if (window_event) window_event({ WindowEvent::SIZE, w, h }); }

void* window_create(const char* title, int w, int h, void (*on_event)(const WindowEvent&)) {
    window_event = on_event;
    on_main([&] {
        win = SDL_CreateWindow(title, w, h, SDL_WINDOW_METAL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!win) { error = SDL_GetError(); return; }
        view = SDL_Metal_CreateView(win); layer = view ? SDL_Metal_GetLayer(view) : nullptr;
        if (!layer) { error = std::string("no Metal layer: ") + SDL_GetError(); SDL_DestroyWindow(win); win = nullptr; return; }
        const char* f = getenv("KZ_FOCUS"); if (!f || *f == '1') SDL_RaiseWindow(win);
        send_size();
    });
    return win;
}
void run_on_main(void (*f)(void*), void* arg) { on_main([f, arg] { f(arg); }); }
void* sdl_window() { return win; }
void window_fullscreen(bool on) { on_main([on] { if (win) SDL_SetWindowFullscreen(win, on); }); }
void window_shape(float aspect) {
    on_main([aspect] {
        if (!win || (SDL_GetWindowFlags(win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED)) || aspect <= 0) return;
        int w = 0, h = 0; SDL_GetWindowSize(win, &w, &h); SDL_Rect usable{}; SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(win), &usable);
        int nw = (int)(h * aspect + .5f); if (usable.w && nw > usable.w) { nw = usable.w; h = (int)(nw / aspect + .5f); }
        SDL_SetWindowSize(win, nw, h);
    });
}
void window_title(const char* s) { std::string t = s; on_main([t] { if (win) SDL_SetWindowTitle(win, t.c_str()); }); }
VkResult vulkan_surface(VkInstance inst, VkSurfaceKHR* out) {
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    on_main([&] {
        auto create = (PFN_vkCreateMetalSurfaceEXT)vkGetInstanceProcAddr(inst, "vkCreateMetalSurfaceEXT");
        if (!create || !layer) { error = "vkCreateMetalSurfaceEXT or the Metal layer is missing"; return; }
        VkMetalSurfaceCreateInfoEXT ci{ VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT }; ci.pLayer = (const CAMetalLayer*)layer; r = create(inst, &ci, nullptr, out);
    });
    return r;
}

static void handle(const SDL_Event& e) {
    for (int i = 0, n = std::min(listener_count.load(), 8); i < n; i++) if (auto l = listener[i].load(std::memory_order_acquire)) l(&e);
    switch (e.type) {
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: if (win && e.window.windowID == SDL_GetWindowID(win)) send_size(); break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: case SDL_EVENT_QUIT: if (window_event) window_event({ WindowEvent::CLOSE }); else { fflush(nullptr); _exit(0); } break;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat || !window_event) break;
        if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)) || (e.key.key == SDLK_F && (e.key.mod & SDL_KMOD_GUI) && (e.key.mod & SDL_KMOD_CTRL))) window_event({ WindowEvent::TOGGLE_FULLSCREEN });
        else if (e.key.key == SDLK_F9) window_event({ WindowEvent::BUG_KEY });
        break;
    default: break;
    }
}
}

// The process's main thread: the runtime's main runs on a thread of its own; this one serves the window until it ends.
static std::atomic<bool> game_done{ false }; static int game_code;
struct Args { int argc; char** argv; };
void kz_mac_latency_critical(); // activity.mm
int main(int argc, char** argv) {
    // Started from the package's app (tools/macos/app) there is no terminal: KZ_LOG names the log file; the run before keeps its log as .1
    if (const char* log = getenv("KZ_LOG"); log && *log) {
        rename(log, (std::string(log) + ".1").c_str());
        if (freopen(log, "w", stderr)) { setvbuf(stderr, nullptr, _IONBF, 0); dup2(fileno(stderr), fileno(stdout)); }
    }
    kz_mac_latency_critical(); // no App Nap, no timer coalescing (docs/MACOS.md)
    // MoltenVK encodes Metal on its own queue thread (docs/MACOS.md): set before the driver loads, unless the player chose otherwise
    setenv("MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS", "0", 0);
    if (getenv("KZ_GPU_CAPTURE")) setenv("METAL_CAPTURE_ENABLED", "1", 1); // gpu_capture.mm: Metal captures outside Xcode only with this, set before Metal starts
    // The MoltenVK beside kz2, built with K2XPC's patches (tools/macos/build_moltenvk.sh), unless the player names a driver themselves
    if (!getenv("VK_DRIVER_FILES") && !getenv("VK_ICD_FILENAMES")) {
        char exe[4096]; uint32_t size = sizeof exe; char real[PATH_MAX];
        if (!_NSGetExecutablePath(exe, &size) && realpath(exe, real)) {
            std::string icd = real; icd = icd.substr(0, icd.rfind('/') + 1) + "MoltenVK_icd.json";
            if (FILE* f = fopen(icd.c_str(), "r")) { fclose(f); setenv("VK_DRIVER_FILES", icd.c_str(), 1); }
        }
    }
    SDL_SetMainReady();
    if (argc >= 2 && !strcmp(argv[1], "--prepare-shaders")) return kz_main(argc, argv); // the package's build (tools/macos/app): no window, no Dock icon
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) { fprintf(stderr, "FATAL: SDL cannot start: %s\n", SDL_GetError()); return 1; }
    static Args a{ argc, argv };
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 16u << 20); pthread_t t;
    if (pthread_create(&t, &at, [](void*) -> void* { pthread_setname_np("game main"); game_code = kz_main(a.argc, a.argv); game_done = true; SDL_Event q{}; q.type = SDL_EVENT_USER; SDL_PushEvent(&q); return nullptr; }, nullptr)) {
        fprintf(stderr, "FATAL: the game thread cannot start\n"); return 1;
    }
    pthread_detach(t);
    while (!game_done) { SDL_Event e; if (SDL_WaitEventTimeout(&e, 100)) kz_mac::handle(e); }
    fflush(nullptr); SDL_Quit(); return game_code;
}
