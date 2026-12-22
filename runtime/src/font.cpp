// cellFont, as far as the engine uses it: glyph outlines from a system font set.
// The game draws its own text with vector fonts from its archive and turns to the system font for characters those lack. The console's
// system fonts are part of its firmware, not of the game, so installed Windows fonts stand in. Such characters therefore look slightly different
// from a PS3; each one is logged the first time it is used.
#include "hle.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <mutex>
#include <set>
#include <vector>
#pragma comment(lib, "gdi32.lib")

static constexpr u32 ARENA = 0xE1000000, SLOT = 0x4000, SLOTS = 256; // one glyph per slot
static constexpr u32 NO_GLYPH = 0x80540023;
static constexpr int EM = 2048;
static std::mutex lock; static std::vector<u32> free_slots;

struct Pt { float x, y; u8 on; };
struct Glyph { float w, h, bx, by, adv; std::vector<Pt> pts; std::vector<u16> ends; };

#if defined(__APPLE__)
// macOS: Core Text stands in for GDI. Its outlines are paths of lines, quadratic and (in the OpenType fonts of Japanese, Chinese and
// Korean) cubic curves; a cubic is split into four quadratics, which at an em of 2048 stays well within a font unit of the curve.
// Fonts, in order: the system font, Hiragino Sans, Apple SD Gothic Neo, PingFang SC, Apple Symbols.
#include <CoreText/CoreText.h>
static bool load_glyph(wchar_t ch, Glyph& g) { // in font units, y up
    static std::vector<CTFontRef> fonts;
    if (fonts.empty()) {
        if (CTFontRef sys = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, EM, nullptr)) fonts.push_back(sys);
        for (const char* n : { "Hiragino Sans", "Apple SD Gothic Neo", "PingFang SC", "Apple Symbols" }) {
            CFStringRef name = CFStringCreateWithCString(nullptr, n, kCFStringEncodingUTF8); if (CTFontRef f = CTFontCreateWithName(name, EM, nullptr)) fonts.push_back(f); CFRelease(name);
        }
    }
    const UniChar c = (UniChar)ch;
    for (CTFontRef f : fonts) {
        CGGlyph gi = 0; if (!CTFontGetGlyphsForCharacters(f, &c, &gi, 1) || !gi) continue;
        const CGRect box = CTFontGetBoundingRectsForGlyphs(f, kCTFontOrientationHorizontal, &gi, nullptr, 1); CGSize adv; CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal, &gi, &adv, 1);
        g = { (float)box.size.width, (float)box.size.height, (float)box.origin.x, (float)(box.origin.y + box.size.height), (float)adv.width, {}, {} }; // GDI: the box's top left, y up
        CGPathRef path = CTFontCreatePathForGlyph(f, gi, nullptr); if (!path) return true; // a space: metrics only
        struct Walk { Glyph* g; size_t first; CGPoint at; }; __block Walk w{ &g, 0, {} }; // __block: the block below changes it
        auto close = [](Walk& w) { auto& p = w.g->pts; while (p.size() > w.first + 1 && p.back().on && p.back().x == p[w.first].x && p.back().y == p[w.first].y) p.pop_back(); if (p.size() > w.first) w.g->ends.push_back((u16)(p.size() - 1)); w.first = p.size(); };
        CGPathApplyWithBlock(path, ^(const CGPathElement* e) {
            auto& p = w.g->pts; const CGPoint* q = e->points;
            switch (e->type) {
            case kCGPathElementMoveToPoint: if (p.size() > w.first) close(w); p.push_back({ (float)q[0].x, (float)q[0].y, 1 }); w.at = q[0]; break;
            case kCGPathElementAddLineToPoint: p.push_back({ (float)q[0].x, (float)q[0].y, 1 }); w.at = q[0]; break;
            case kCGPathElementAddQuadCurveToPoint: p.push_back({ (float)q[0].x, (float)q[0].y, 0 }); p.push_back({ (float)q[1].x, (float)q[1].y, 1 }); w.at = q[1]; break;
            case kCGPathElementAddCurveToPoint: { // cubic -> four quadratics: each quarter's control point where its end tangents meet, approximated by the midpoint rule
                const CGPoint p0 = w.at, p1 = q[0], p2 = q[1], p3 = q[2];
                auto at = [&](double t) { const double u = 1 - t; return CGPoint{ u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x, u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y }; };
                for (int i = 0; i < 4; i++) { const double t0 = i / 4.0, t1 = (i + 1) / 4.0; const CGPoint a = at(t0), b = at(t1), m = at((t0 + t1) / 2); // control so that the quadratic passes through m
                    p.push_back({ (float)(2 * m.x - (a.x + b.x) / 2), (float)(2 * m.y - (a.y + b.y) / 2), 0 }); p.push_back({ (float)b.x, (float)b.y, 1 }); }
                w.at = p3; break; }
            case kCGPathElementCloseSubpath: close(w); break;
            }
        });
        if (g.pts.size() > w.first) close(w);
        CGPathRelease(path); return true;
    }
    return false;
}
#else
static bool load_glyph(wchar_t ch, Glyph& g) { // in font units, y up
    static HDC dc = CreateCompatibleDC(nullptr); static std::vector<HFONT> fonts;
    if (fonts.empty()) for (auto n : { L"Segoe UI", L"Yu Gothic UI", L"Malgun Gothic", L"Microsoft YaHei UI", L"Segoe UI Symbol" })
        fonts.push_back(CreateFontW(-EM, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, 0, 0, 0, n));
    for (HFONT f : fonts) {
        SelectObject(dc, f); WORD gi = 0xFFFF;
        if (GetGlyphIndicesW(dc, &ch, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR || gi == 0xFFFF) continue;
        GLYPHMETRICS m; MAT2 id = { {0, 1}, {0, 0}, {0, 0}, {0, 1} }; UINT fmt = GGO_NATIVE | GGO_UNHINTED | GGO_GLYPH_INDEX;
        DWORD n = GetGlyphOutlineW(dc, gi, fmt, &m, 0, nullptr, &id); if (n == GDI_ERROR) continue;
        std::vector<u8> b(n); if (n && GetGlyphOutlineW(dc, gi, fmt, &m, n, b.data(), &id) == GDI_ERROR) continue;
        auto fx = [](FIXED v) { return v.value + v.fract / 65536.0f; };
        g = { (float)(n ? m.gmBlackBoxX : 0), (float)(n ? m.gmBlackBoxY : 0), (float)m.gmptGlyphOrigin.x, (float)m.gmptGlyphOrigin.y, (float)m.gmCellIncX, {}, {} };
        for (size_t at = 0; at + sizeof(TTPOLYGONHEADER) <= n;) {
            auto* h = (TTPOLYGONHEADER*)&b[at]; size_t end = at + h->cb, first = g.pts.size(); if (h->cb < sizeof *h || end > n) return false;
            g.pts.push_back({ fx(h->pfxStart.x), fx(h->pfxStart.y), 1 });
            for (size_t p = at + sizeof *h; p < end;) {
                auto* c = (TTPOLYCURVE*)&b[p]; if (c->wType != TT_PRIM_LINE && c->wType != TT_PRIM_QSPLINE) return false;
                for (int i = 0; i < c->cpfx; i++) g.pts.push_back({ fx(c->apfx[i].x), fx(c->apfx[i].y), (u8)(c->wType == TT_PRIM_LINE || i == c->cpfx - 1) });
                p += sizeof(TTPOLYCURVE) + (c->cpfx - 1) * sizeof(POINTFX);
            }
            while (g.pts.size() > first + 1 && g.pts.back().on && g.pts.back().x == g.pts[first].x && g.pts.back().y == g.pts[first].y) g.pts.pop_back(); // contours close implicitly
            g.ends.push_back((u16)(g.pts.size() - 1)); at = end;
        }
        return true;
    }
    return false;
}
#endif
static float rf(u32 a) { return std::bit_cast<float>(ld32(P(a))); }
static void wf(u32 a, float v) { st32(P(a), std::bit_cast<u32>(v)); }
static void put_metrics(u32 o, const Glyph& g, float sx, float sy) { // {w, h, horizontal {x, y, advance}, vertical {x, y, advance}}
    wf(o, g.w * sx); wf(o + 4, g.h * sy); wf(o + 8, g.bx * sx); wf(o + 12, g.by * sy); wf(o + 16, g.adv * sx);
    wf(o + 20, -g.w * sx / 2); wf(o + 24, 0); wf(o + 28, EM * sy);
}

HLE(cellFontInitializeWithRevision) {
    std::lock_guard g(lock); if (free_slots.empty()) { mem_commit(ARENA, SLOT * SLOTS); for (u32 i = SLOTS; i--;) free_slots.push_back(ARENA + i * SLOT); } RET(OK);
}
HLE(cellFontEnd) { RET(OK); }
HLE(cellFontInitLibraryFreeTypeWithRevision) { st32(P(A(2)), ARENA); RET(OK); } // (revision, config*, library**): an opaque non-null handle
HLE(cellFontEndLibrary) { RET(OK); }
HLE(cellFontOpenFontset) { // (library, {type, map}*, font*): the font keeps its scale at +4 and +8
    u32 t = A32(1), f = A32(2); if (ld32(P(t + 4)) != 1) kz_fatal(&ctx, "cellFontOpenFontset: character map %u is not Unicode", ld32(P(t + 4)));
    kz_log("system font set %X opened: Windows fonts stand in for the console's", ld32(P(t))); wf(f + 4, 16); wf(f + 8, 16); RET(OK);
}
HLE(cellFontCloseFont) { RET(OK); }
HLE(cellFontSetScalePixel) { u32 f = A32(0); wf(f + 4, (float)ctx.f[1].d); wf(f + 8, (float)ctx.f[2].d); RET(OK); }
HLE(cellFontGetCharGlyphMetrics) { // (font, code, metrics*)
    std::lock_guard l(lock); Glyph g; if (A32(1) > 0xFFFF || !load_glyph((wchar_t)A32(1), g)) RET(NO_GLYPH);
    put_metrics(A32(2), g, rf(A32(0) + 4) / EM, rf(A32(0) + 8) / EM); RET(OK);
}
HLE(cellFontGenerateCharGlyph) { // (font, code, glyph**)
    std::lock_guard l(lock); u32 code = A32(1); Glyph g; bool ok = code <= 0xFFFF && load_glyph((wchar_t)code, g);
    static std::set<u32> seen; if (seen.insert(code).second) kz_log("system font used for character U+%04X%s", code, ok ? "" : " (no glyph)");
    if (!ok) RET(NO_GLYPH);
    size_t nv = g.pts.size(), nc = g.ends.size(); if (0x40 + nv * 9 + nc * 2 + 2 > SLOT) { kz_log("glyph U+%04X is too complex (%zu points)", code, nv); RET(NO_GLYPH); }
    if (free_slots.empty()) kz_fatal(&ctx, "all %u glyph slots are in use", SLOTS);
    u32 o = free_slots.back(); free_slots.pop_back(); float sx = rf(A32(0) + 4) / EM, sy = rf(A32(0) + 8) / EM;
    u32 vx = o + 0x40, ci = vx + (u32)nv * 8, tg = ci + (u32)nc * 2; memset(P(o), 0, 0x40);
    put_metrics(o + 8, g, sx, sy);
    st16(P(o + 0x28), (u16)nc); st16(P(o + 0x2A), (u16)nv); st32(P(o + 0x2C), vx); st32(P(o + 0x30), tg); st32(P(o + 0x34), ci);
    for (u32 i = 0; i < nv; i++) { wf(vx + i * 8, g.pts[i].x * sx); wf(vx + i * 8 + 4, g.pts[i].y * sy); st8(P(tg + i), g.pts[i].on); }
    for (u32 i = 0; i < nc; i++) st16(P(ci + i * 2), g.ends[i]);
    st32(P(A(2)), o); RET(OK);
}
HLE(cellFontDeleteGlyph) { // (font, glyph*)
    std::lock_guard l(lock); u32 g = A32(1); if (g < ARENA || g >= ARENA + SLOT * SLOTS || g % SLOT || std::count(free_slots.begin(), free_slots.end(), g)) kz_fatal(&ctx, "cellFontDeleteGlyph: %08X is not a live glyph", g);
    free_slots.push_back(g); RET(OK);
}
