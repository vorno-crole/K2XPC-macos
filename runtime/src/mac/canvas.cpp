// macOS: see canvas.h.
#include "canvas.h"
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <ImageIO/ImageIO.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

namespace kz_mac {
// Font faces by family and weight, cached; families that macOS lacks fall back to Helvetica
static CTFontRef font_of(const Font& f) {
    static std::mutex m; static std::map<std::string, CTFontRef> cache; std::lock_guard g(m);
    char key[128]; snprintf(key, sizeof key, "%s|%d|%.2f", f.family, (int)f.bold, f.px); auto i = cache.find(key); if (i != cache.end()) return i->second;
    static const struct { const char* family; const char* regular; const char* bold; } faces[] = {
        { "Arial", "ArialMT", "Arial-BoldMT" }, { "Arial Narrow", "ArialNarrow", "ArialNarrow-Bold" },
        { "Avenir Next Condensed", "AvenirNextCondensed-Regular", "AvenirNextCondensed-DemiBold" } };
    const char* name = f.bold ? "Helvetica-Bold" : "Helvetica";
    for (auto& x : faces) if (!strcmp(x.family, f.family)) { name = f.bold ? x.bold : x.regular; break; }
    CFStringRef n = CFStringCreateWithCString(nullptr, name, kCFStringEncodingUTF8); CTFontRef r = CTFontCreateWithName(n, f.px, nullptr); CFRelease(n);
    cache[key] = r; return r;
}
static CTLineRef line_of(const std::string& s, const Font& f, uint32_t rgb) {
    CFStringRef str = CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), (CFIndex)s.size(), kCFStringEncodingUTF8, false); if (!str) str = CFSTR("?");
    const CGFloat comp[4] = { (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, 1 };
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CGColorRef color = CGColorCreate(cs, comp); CGColorSpaceRelease(cs);
    const void* keys[] = { kCTFontAttributeName, kCTForegroundColorAttributeName }; const void* vals[] = { font_of(f), color };
    CFDictionaryRef attr = CFDictionaryCreate(nullptr, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef as = CFAttributedStringCreate(nullptr, str, attr); CTLineRef line = CTLineCreateWithAttributedString(as);
    CFRelease(as); CFRelease(attr); CGColorRelease(color); CFRelease(str); return line;
}
float text_width(const std::string& s, const Font& f) { CTLineRef l = line_of(s, f, 0xFFFFFF); const double w = CTLineGetTypographicBounds(l, nullptr, nullptr, nullptr); CFRelease(l); return (float)w; }
float text_height(const Font& f) { CTFontRef r = font_of(f); return (float)(CTFontGetAscent(r) + CTFontGetDescent(r)); }

Canvas::Canvas(uint32_t w, uint32_t h) : w_(w), h_(h) {
    px_ = (uint8_t*)calloc((size_t)w * h, 4);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(px_, w, h, 8, (size_t)w * 4, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little); // B, G, R, A in memory
    CGColorSpaceRelease(cs);
    CGContextTranslateCTM(c, 0, h); CGContextScaleCTM(c, 1, -1); // y down, as GDI and Direct2D
    CGContextSetShouldSmoothFonts(c, false); CGContextSetAllowsFontSmoothing(c, false); // greyscale antialiasing, as the Windows code asks for
    cg_ = c;
}
Canvas::~Canvas() { CGContextRelease((CGContextRef)cg_); free(px_); }
void Canvas::clear() { memset(px_, 0, (size_t)w_ * h_ * 4); }
void Canvas::fill(float x0, float y0, float x1, float y1, uint32_t rgb, float a) {
    CGContextRef c = (CGContextRef)cg_; CGContextSetRGBFillColor(c, (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, a);
    CGContextFillRect(c, CGRectMake(x0, y0, x1 - x0, y1 - y0));
}
void Canvas::text(const std::string& s, const Font& f, float x0, float y, float x1, uint32_t rgb, Align a) {
    CGContextRef c = (CGContextRef)cg_; CTLineRef l = line_of(s, f, rgb); CGFloat asc = 0, desc = 0; const double w = CTLineGetTypographicBounds(l, &asc, &desc, nullptr);
    const double x = a == Align::LEFT ? x0 : a == Align::RIGHT ? x1 - w : (x0 + x1 - w) / 2;
    CGContextSaveGState(c); CGContextClipToRect(c, CGRectMake(x0, y, x1 - x0, h_ - y));
    // Core Text draws upwards from the baseline: flip back for the glyphs, with the line's top at y
    CGContextTranslateCTM(c, x, y + asc); CGContextScaleCTM(c, 1, -1); CGContextSetTextPosition(c, 0, 0); CTLineDraw(l, c);
    CGContextRestoreGState(c); CFRelease(l);
}
void Canvas::image(const uint8_t* src, uint32_t w, uint32_t h, int x, int y) {
    for (uint32_t r = 0; r < h; r++) { const int py = y + (int)r; if (py < 0 || py >= (int)h_) continue;
        for (uint32_t c = 0; c < w; c++) { const int px = x + (int)c; if (px < 0 || px >= (int)w_) continue; const uint8_t* s = src + ((size_t)r * w + c) * 4; uint8_t* d = px_ + ((size_t)py * w_ + px) * 4; const unsigned k = 255 - s[3]; for (int i = 0; i < 4; i++) d[i] = (uint8_t)(s[i] + (d[i] * k + 127) / 255); } }
}
std::string upper(const std::string& s) {
    CFStringRef in = CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), (CFIndex)s.size(), kCFStringEncodingUTF8, false); if (!in) return s;
    CFMutableStringRef m = CFStringCreateMutableCopy(nullptr, 0, in); CFRelease(in); CFStringUppercase(m, nullptr);
    std::string out((size_t)CFStringGetMaximumSizeForEncoding(CFStringGetLength(m), kCFStringEncodingUTF8) + 1, 0); CFIndex used = 0;
    CFStringGetBytes(m, CFRangeMake(0, CFStringGetLength(m)), kCFStringEncodingUTF8, '?', false, (UInt8*)out.data(), (CFIndex)out.size(), &used); CFRelease(m); out.resize((size_t)used); return out;
}
bool png_bgra(const std::vector<uint8_t>& png, uint32_t size, std::vector<uint8_t>& out) {
    if (png.empty() || !size) return false; CFDataRef data = CFDataCreate(nullptr, png.data(), (CFIndex)png.size()); CGImageSourceRef src = CGImageSourceCreateWithData(data, nullptr); CFRelease(data); if (!src) return false;
    CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, nullptr); CFRelease(src); if (!img) return false;
    out.assign((size_t)size * size * 4, 0); CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(out.data(), size, size, 8, (size_t)size * 4, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little); CGColorSpaceRelease(cs); // B, G, R, A; row 0 is the top
    if (!c) { CGImageRelease(img); return false; } CGContextSetInterpolationQuality(c, kCGInterpolationHigh); CGContextDrawImage(c, CGRectMake(0, 0, size, size), img); CGContextRelease(c); CGImageRelease(img); return true;
}
}
