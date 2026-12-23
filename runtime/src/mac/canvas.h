// macOS: text and boxes in a BGRA picture, top row first, alpha premultiplied: what GDI and Direct2D draw on Windows for the pause screen
// (gpu/pause_screen.cpp), the key caps (gpu/icons.cpp), the FPS counter (gpu/counter.cpp) and the trophies (gpu/trophies.cpp). Core Text and Core Graphics.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace kz_mac {
enum class Align { LEFT, CENTER, RIGHT };
struct Font { const char* family; float px; bool bold; }; // px: the em height in pixels, as CreateFontW(-px) and DirectWrite sizes
class Canvas {
public:
    Canvas(uint32_t w, uint32_t h);
    ~Canvas();
    Canvas(const Canvas&) = delete; Canvas& operator=(const Canvas&) = delete;
    uint8_t* bits() const { return px_; } uint32_t w() const { return w_; } uint32_t h() const { return h_; }
    void clear();
    void fill(float x0, float y0, float x1, float y1, uint32_t rgb, float alpha = 1); // rgb as 0xRRGGBB
    // One line of text with its top at y, aligned between x0 and x1 (cut off outside)
    void text(const std::string& utf8, const Font& f, float x0, float y, float x1, uint32_t rgb, Align a);
    // A premultiplied BGRA picture with its top left at x, y, laid over what is there
    void image(const uint8_t* bgra, uint32_t w, uint32_t h, int x, int y);
private:
    uint32_t w_, h_; uint8_t* px_; void* cg_;
};
float text_width(const std::string& utf8, const Font& f);      // in pixels
float text_height(const Font& f);                              // ascent + descent, in pixels: GDI's line height
std::string upper(const std::string& utf8);                     // capitals in any language (LCMapStringEx with LCMAP_UPPERCASE on Windows)
bool png_bgra(const std::vector<uint8_t>& png, uint32_t size, std::vector<uint8_t>& out); // a PNG scaled to size x size, premultiplied BGRA, top row first
}
