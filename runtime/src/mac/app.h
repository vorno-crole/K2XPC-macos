// macOS only (docs/MACOS.md): the process's main thread, the game window and the Vulkan surface. AppKit works only on the main
// thread, so main() here keeps it for the window and its events, and runs the runtime's own main (kz_main in main.cpp) on a thread
// of its own with a 16 MiB stack. Calls from other threads are carried out on the main thread and waited for.
#pragma once
#include <vulkan/vulkan.h>

namespace kz_mac {
struct WindowEvent { enum Kind { SIZE, TOGGLE_FULLSCREEN, BUG_KEY, CLOSE } kind; int w = 0, h = 0; }; // SIZE: in pixels
// The game window, 1280x720 points to begin with, its contents in the display's own pixels. on_event runs on the main thread.
void* window_create(const char* title, int w, int h, void (*on_event)(const WindowEvent&));
void window_fullscreen(bool on);
void window_shape(float aspect);          // width = height x aspect, within the screen
void window_title(const char* s);
VkResult vulkan_surface(VkInstance inst, VkSurfaceKHR* out); // on the window's CAMetalLayer, through our own Vulkan loader
const char* last_error();
// Every SDL event goes to these on the main thread, before the window's own handling: keyboard, mouse (kbm.cpp) and controllers (pads.cpp).
// May be called before main() (static initialisers).
void add_event_listener(void (*listener)(const void* sdl_event));
// Calls f on the main thread and waits for it (at once when already there).
void run_on_main(void (*f)(void*), void* arg);
void* sdl_window(); // the SDL_Window*, or nullptr before window_create
}
