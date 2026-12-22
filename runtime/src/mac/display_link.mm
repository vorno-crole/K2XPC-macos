// macOS: display_sync.h. The engine's vertical blank (gcm.cpp) follows the refresh of the display the window is on, through a Core Video display
// link, as it follows D3DKMTWaitForVerticalBlankEvent on Windows: each frame then starts on a refresh and is shown for one refresh each. Without
// it the engine's own 60 Hz timer and the display drift against each other, and with FIFO presentation (MoltenVK has no MAILBOX) about one frame
// in twenty waited a whole extra refresh in fullscreen (docs/MACOS.md). The link moves with the window to another display.
#import <AppKit/AppKit.h>
#import <CoreVideo/CoreVideo.h>
#include "app.h"
#include "../display_sync.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

void kz_log(const char* fmt, ...);
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // CVDisplayLink: deprecated in macOS 15 in favour of NSScreen and CAMetalDisplayLink, still supported

namespace {
std::mutex m; std::condition_variable cv; uint64_t ticks = 0;          // display link ticks, under m
CVDisplayLinkRef link_ = nullptr; CGDirectDisplayID linked = 0;         // the vertical blank thread only
std::atomic<CGDirectDisplayID> on_display{ 0 };                         // the window's display, looked up on the main thread
std::atomic<int> size_w{ 0 }, size_h{ 0 }; std::atomic<double> rate{ 0 };
CVReturn tick(CVDisplayLinkRef, const CVTimeStamp*, const CVTimeStamp*, CVOptionFlags, CVOptionFlags*, void*) {
    { std::lock_guard g(m); ticks++; } cv.notify_all(); return kCVReturnSuccess;
}
void look() { // once a second: which display the window is on, and its mode
    static std::atomic<uint64_t> next{ 0 }; const uint64_t now = (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now < next) return; next = now + 1000;
    kz_mac::run_on_main([](void*) {
        CGDirectDisplayID d = CGMainDisplayID();
        if (SDL_Window* w = (SDL_Window*)kz_mac::sdl_window()) {
            NSWindow* nw = (__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
            NSScreen* s = nw.screen ? nw.screen : NSScreen.mainScreen; if (NSNumber* n = s.deviceDescription[@"NSScreenNumber"]) d = n.unsignedIntValue;
        }
        on_display = d;
    }, nullptr);
    const CGDirectDisplayID d = on_display; if (!d) return;
    if (CGDisplayModeRef mode = CGDisplayCopyDisplayMode(d)) { size_w = (int)CGDisplayModeGetPixelWidth(mode); size_h = (int)CGDisplayModeGetPixelHeight(mode); if (!rate) rate = CGDisplayModeGetRefreshRate(mode); CGDisplayModeRelease(mode); }
}
}

void display_window(void*) { look(); }
void display_size(int& w, int& h) { look(); w = size_w; h = size_h; }
double display_hz() { look(); return rate; }
double display_follow(bool* sync) { // the vertical blank thread
    look(); const CGDirectDisplayID d = on_display;
    if (d && d != linked) {
        if (link_) { CVDisplayLinkStop(link_); CVDisplayLinkRelease(link_); link_ = nullptr; } linked = d;
        if (CVDisplayLinkCreateWithCGDisplay(d, &link_) == kCVReturnSuccess && CVDisplayLinkSetOutputCallback(link_, tick, nullptr) == kCVReturnSuccess && CVDisplayLinkStart(link_) == kCVReturnSuccess) {
            const CVTime p = CVDisplayLinkGetNominalOutputVideoRefreshPeriod(link_); if (p.timeValue && !(p.flags & kCVTimeIsIndefinite)) rate = (double)p.timeScale / p.timeValue;
            kz_log("display: following display %u, %.3f Hz", d, rate.load());
        } else { if (link_) CVDisplayLinkRelease(link_); link_ = nullptr; kz_log("display: no display link for display %u; frames keep to a timer", d); }
    }
    if (link_) { const double actual = CVDisplayLinkGetActualOutputVideoRefreshPeriod(link_); if (actual > 0.002 && actual < 0.1) rate = 1.0 / actual; } // measured, rather than the nominal 60
    if (sync) *sync = link_ != nullptr && rate > 0; // a display link ticks at a fixed refresh
    return rate;
}
bool display_wait() { // the next refresh of the followed display; false when there is no link or it stopped ticking
    if (!link_) return false; std::unique_lock g(m); const uint64_t seen = ticks;
    return cv.wait_for(g, std::chrono::milliseconds(100), [&] { return ticks != seen; });
}
