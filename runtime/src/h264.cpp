#include "h264.h"
#if defined(__APPLE__)
// macOS: VideoToolbox in place of Media Foundation. Access units come with start codes (Annex B); VideoToolbox wants the parameter sets
// as a format description and the other NAL units with 4-byte lengths. Pictures come out in display order (temporal processing), as
// NV12 in video range, cropped to the stream's display size, each with the tag of its access unit as its presentation time.
#define Picture KzQuickDrawPicture // VideoToolbox brings in QuickDraw, whose Picture would clash with h264.h's
#include <VideoToolbox/VideoToolbox.h>
#undef Picture
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>
struct H264Decoder::State {
    VTDecompressionSessionRef session = nullptr; CMVideoFormatDescriptionRef format = nullptr; std::vector<uint8_t> sps, pps; char err[96];
    std::mutex m; std::vector<Picture> ready; OSStatus failed = noErr;
    const char* bad(const char* what, OSStatus r) { snprintf(err, sizeof err, "%s failed (%d)", what, (int)r); return err; }
    ~State() { close(); }
    void close() { if (session) { VTDecompressionSessionWaitForAsynchronousFrames(session); VTDecompressionSessionInvalidate(session); CFRelease(session); session = nullptr; } if (format) { CFRelease(format); format = nullptr; } }
    static void done(void* me, void*, OSStatus st, VTDecodeInfoFlags, CVImageBufferRef img, CMTime pts, CMTime) {
        auto& s = *(State*)me; if (st != noErr || !img) { std::lock_guard g(s.m); if (st != noErr) s.failed = st; return; }
        CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
        int w = (int)CVPixelBufferGetWidth(img), h = (int)CVPixelBufferGetHeight(img);
        if (s.format) { const CGSize d = CMVideoFormatDescriptionGetPresentationDimensions(s.format, false, true); if (d.width > 0 && d.width < w) w = (int)d.width; if (d.height > 0 && d.height < h) h = (int)d.height; } // the stream's cropping
        Picture pic; pic.width = w; pic.height = h; pic.tag = (uint64_t)pts.value; pic.y.resize((size_t)w * h); const int cw = (w + 1) / 2 * 2, chh = (h + 1) / 2; pic.uv.resize((size_t)cw * chh);
        const uint8_t* y = (const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(img, 0); const size_t ys = CVPixelBufferGetBytesPerRowOfPlane(img, 0);
        const uint8_t* uv = (const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(img, 1); const size_t uvs = CVPixelBufferGetBytesPerRowOfPlane(img, 1);
        for (int i = 0; i < h; i++) memcpy(&pic.y[(size_t)i * w], y + i * ys, (size_t)w); for (int i = 0; i < chh; i++) memcpy(&pic.uv[(size_t)i * cw], uv + i * uvs, (size_t)cw);
        CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
        std::lock_guard g(s.m); s.ready.push_back(std::move(pic));
    }
    const char* make_session() {
        close(); const uint8_t* sets[2] = { sps.data(), pps.data() }; const size_t sizes[2] = { sps.size(), pps.size() };
        if (OSStatus r = CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr, 2, sets, sizes, 4, &format)) return bad("reading the stream's parameter sets", r);
        const int32_t nv12 = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange; CFNumberRef n = CFNumberCreate(nullptr, kCFNumberSInt32Type, &nv12);
        const void* k[] = { kCVPixelBufferPixelFormatTypeKey }; const void* v[] = { n }; CFDictionaryRef attr = CFDictionaryCreate(nullptr, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        VTDecompressionOutputCallbackRecord cb{ done, this }; const OSStatus r = VTDecompressionSessionCreate(nullptr, format, nullptr, attr, &cb, &session); CFRelease(attr); CFRelease(n);
        return r ? bad("creating the VideoToolbox H.264 decoder", r) : nullptr;
    }
    void deliver(const std::function<void(Picture&&)>& out) { std::vector<Picture> v; { std::lock_guard g(m); v.swap(ready); } for (auto& p : v) out(std::move(p)); }
};
H264Decoder::H264Decoder() : s_(new State) {}
H264Decoder::~H264Decoder() = default;
const char* H264Decoder::open() { return nullptr; } // the session needs the stream's parameter sets: it is made with the first access unit
const char* H264Decoder::decode(const uint8_t* d, size_t n, uint64_t tag, const std::function<void(Picture&&)>& out) {
    State& s = *s_; std::vector<uint8_t> avcc; std::vector<uint8_t> sps = s.sps, pps = s.pps;
    for (size_t i = 0; i + 3 < n;) { // NAL units between start codes (00 00 01 or 00 00 00 01)
        size_t at = i; while (at + 3 <= n && !(d[at] == 0 && d[at + 1] == 0 && d[at + 2] == 1)) at++; if (at + 3 > n) break; at += 3;
        size_t end = at; while (end + 3 <= n && !(d[end] == 0 && d[end + 1] == 0 && (d[end + 2] == 1 || (d[end + 2] == 0 && end + 3 < n && d[end + 3] == 1)))) end++; if (end + 3 > n) end = n;
        const int type = d[at] & 31; const size_t len = end - at;
        if (type == 7) sps.assign(d + at, d + end); else if (type == 8) pps.assign(d + at, d + end);
        else if (type != 9 && len) { const uint32_t be = __builtin_bswap32((uint32_t)len); avcc.insert(avcc.end(), (const uint8_t*)&be, (const uint8_t*)&be + 4); avcc.insert(avcc.end(), d + at, d + end); } // 9: access unit delimiter
        i = end;
    }
    if (sps.empty() || pps.empty()) return "no parameter sets before the first picture";
    if (!s.session || sps != s.sps || pps != s.pps) { if (s.session) { VTDecompressionSessionFinishDelayedFrames(s.session); VTDecompressionSessionWaitForAsynchronousFrames(s.session); s.deliver(out); } s.sps = sps; s.pps = pps; if (auto e = s.make_session()) return e; }
    if (avcc.empty()) return nullptr;
    CMBlockBufferRef block = nullptr; if (OSStatus r = CMBlockBufferCreateWithMemoryBlock(nullptr, nullptr, avcc.size(), nullptr, nullptr, 0, avcc.size(), 0, &block)) return s.bad("making a sample", r);
    CMBlockBufferReplaceDataBytes(avcc.data(), block, 0, avcc.size());
    CMSampleBufferRef sample = nullptr; CMSampleTimingInfo t{ kCMTimeInvalid, CMTimeMake((int64_t)tag, 1), kCMTimeInvalid }; const size_t size = avcc.size();
    OSStatus r = CMSampleBufferCreateReady(nullptr, block, s.format, 1, 1, &t, 1, &size, &sample); CFRelease(block); if (r) return s.bad("making a sample", r);
    r = VTDecompressionSessionDecodeFrame(s.session, sample, kVTDecodeFrame_EnableTemporalProcessing, nullptr, nullptr); CFRelease(sample);
    s.deliver(out); if (r) return s.bad("decoding", r);
    { std::lock_guard g(s.m); if (s.failed) { const OSStatus f = s.failed; s.failed = noErr; return s.bad("decoding a picture", f); } }
    return nullptr;
}
const char* H264Decoder::finish(const std::function<void(Picture&&)>& out) {
    State& s = *s_; if (!s.session) return nullptr; VTDecompressionSessionFinishDelayedFrames(s.session); VTDecompressionSessionWaitForAsynchronousFrames(s.session); s.deliver(out); return nullptr;
}
#else
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "wmcodecdspuuid.lib")

template <class T> struct Ref { T* p = nullptr; Ref() = default; Ref(const Ref&) = delete; ~Ref() { if (p) p->Release(); } T** put() { if (p) p->Release(); p = nullptr; return &p; } T* operator->() { return p; } explicit operator bool() const { return p; } };
struct H264Decoder::State {
    Ref<IMFTransform> t; int w = 0, h = 0, stride = 0, lines = 0, x = 0, y = 0; bool started = false; char err[96];
    const char* bad(const char* what, HRESULT r) { snprintf(err, sizeof err, "%s failed (%08lX)", what, r); return err; }
    const char* output_type() {
        Ref<IMFMediaType> m; for (DWORD i = 0;; i++) { HRESULT r = t->GetOutputAvailableType(0, i, m.put()); if (FAILED(r)) return bad("choosing the picture format", r); GUID g; if (SUCCEEDED(m->GetGUID(MF_MT_SUBTYPE, &g)) && g == MFVideoFormat_NV12) break; }
        if (HRESULT r = t->SetOutputType(0, m.p, 0); FAILED(r)) return bad("setting the picture format", r);
        UINT32 cw = 0, ch = 0; MFGetAttributeSize(m.p, MF_MT_FRAME_SIZE, &cw, &ch); stride = (int)MFGetAttributeUINT32(m.p, MF_MT_DEFAULT_STRIDE, cw); lines = (int)ch; w = (int)cw; h = (int)ch; x = y = 0;
        MFVideoArea a; UINT32 n = 0; if (SUCCEEDED(m->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&a, sizeof a, &n)) && n == sizeof a) { x = a.OffsetX.value; y = a.OffsetY.value; w = a.Area.cx; h = a.Area.cy; } return nullptr;
    }
    const char* pull(const std::function<void(Picture&&)>& out) {
        for (;;) {
            MFT_OUTPUT_STREAM_INFO si{}; t->GetOutputStreamInfo(0, &si); Ref<IMFSample> own; Ref<IMFMediaBuffer> buf; MFT_OUTPUT_DATA_BUFFER d{}; DWORD st = 0;
            if (!(si.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) { MFCreateSample(own.put()); MFCreateMemoryBuffer(std::max<DWORD>(si.cbSize, 1920 * 1088 * 3 / 2), buf.put()); own->AddBuffer(buf.p); d.pSample = own.p; }
            HRESULT r = t->ProcessOutput(0, 1, &d, &st); if (d.pEvents) d.pEvents->Release();
            if (r == MF_E_TRANSFORM_NEED_MORE_INPUT) return nullptr; if (r == MF_E_TRANSFORM_STREAM_CHANGE) { if (auto e = output_type()) return e; continue; } if (FAILED(r)) return bad("decoding", r);
            LONGLONG tm = 0; d.pSample->GetSampleTime(&tm); Ref<IMFMediaBuffer> b; d.pSample->ConvertToContiguousBuffer(b.put()); BYTE* p; DWORD len; if (FAILED(b->Lock(&p, nullptr, &len))) return "cannot read a decoded picture";
            Picture pic; pic.width = w; pic.height = h; pic.tag = (uint64_t)(tm / 10000); pic.y.resize((size_t)w * h); pic.uv.resize((size_t)((w + 1) / 2) * 2 * ((h + 1) / 2)); bool ok = len >= (DWORD)(stride * lines * 3 / 2);
            if (ok) { for (int i = 0; i < h; i++) memcpy(&pic.y[(size_t)i * w], p + (size_t)(y + i) * stride + x, w); int cw = (w + 1) / 2 * 2; for (int i = 0; i < (h + 1) / 2; i++) memcpy(&pic.uv[(size_t)i * cw], p + (size_t)stride * lines + (size_t)(y / 2 + i) * stride + x / 2 * 2, cw); }
            b->Unlock(); if (!(si.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {} else d.pSample->Release(); if (!ok) return "decoded picture is too small"; out(std::move(pic));
        }
    }
};
H264Decoder::H264Decoder() : s_(new State) {}
H264Decoder::~H264Decoder() = default;

const char* H264Decoder::open() {
    State& s = *s_; CoInitializeEx(nullptr, COINIT_MULTITHREADED); static const HRESULT mf = MFStartup(MF_VERSION, MFSTARTUP_LITE); if (FAILED(mf)) return s.bad("starting Media Foundation", mf);
    HRESULT r = CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(s.t.put())); if (FAILED(r)) return s.bad("creating the Windows H.264 decoder", r); // missing on "N" editions without the Media Feature Pack
    { Ref<IMFAttributes> a; if (SUCCEEDED(s.t->GetAttributes(a.put()))) a->SetUINT32(MF_LOW_LATENCY, TRUE); } // otherwise it works on some 36 pictures at once and the first comes out more than a second late
    Ref<IMFMediaType> m; MFCreateMediaType(m.put()); m->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); m->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264); m->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive); // the size comes from the stream
    r = s.t->SetInputType(0, m.p, 0); if (FAILED(r)) return s.bad("setting the video format", r); return s.output_type();
}
const char* H264Decoder::decode(const uint8_t* d, size_t n, uint64_t tag, const std::function<void(Picture&&)>& out) {
    State& s = *s_; if (!s.t) return "decoder is not open"; if (!s.started) { s.t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0); s.t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0); s.started = true; }
    Ref<IMFMediaBuffer> b; Ref<IMFSample> smp; BYTE* p; MFCreateMemoryBuffer((DWORD)n, b.put()); b->Lock(&p, nullptr, nullptr); memcpy(p, d, n); b->Unlock(); b->SetCurrentLength((DWORD)n); MFCreateSample(smp.put()); smp->AddBuffer(b.p); smp->SetSampleTime((LONGLONG)tag * 10000);
    for (;;) { HRESULT r = s.t->ProcessInput(0, smp.p, 0); if (r == MF_E_NOTACCEPTING) { if (auto e = s.pull(out)) return e; continue; } if (FAILED(r)) return s.bad("feeding the decoder", r); break; }
    return s.pull(out);
}
const char* H264Decoder::finish(const std::function<void(Picture&&)>& out) {
    State& s = *s_; if (!s.t || !s.started) return nullptr; s.t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0); s.t->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); auto e = s.pull(out); s.t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0); s.started = false; return e;
}

#endif
size_t picture_bytes(const Picture& p, PicFormat f) { size_t n = (size_t)p.width * p.height; return f == PicFormat::yuv420 ? n + 2 * (size_t)((p.width + 1) / 2) * ((p.height + 1) / 2) : f == PicFormat::uyvy ? n * 2 : n * 4; }
void picture_convert(const Picture& p, PicFormat f, bool hd, uint8_t alpha, uint8_t* out) {
    const int w = p.width, h = p.height, cw = (w + 1) / 2, ch = (h + 1) / 2; const uint8_t* uv = p.uv.data();
    if (f == PicFormat::yuv420) { memcpy(out, p.y.data(), (size_t)w * h); uint8_t *u = out + (size_t)w * h, *v = u + (size_t)cw * ch; for (int i = 0; i < cw * ch; i++) { u[i] = uv[2 * i]; v[i] = uv[2 * i + 1]; } return; }
    // Chroma samples sit on the left pixel of a pair and between two lines (the H.264 default), so they are interpolated accordingly.
    std::vector<float> line((size_t)cw * 2 + 2); const float kr = hd ? 1.5748f : 1.402f, kgu = hd ? 0.1873f : 0.344136f, kgv = hd ? 0.4681f : 0.714136f, kb = hd ? 1.8556f : 1.772f, ys = 255.0f / 219, cs = 255.0f / 224;
    for (int yy = 0; yy < h; yy++) {
        int c0 = yy / 2, c1 = std::clamp(c0 + (yy & 1 ? 1 : -1), 0, ch - 1); const uint8_t *a = uv + (size_t)c0 * cw * 2, *b = uv + (size_t)c1 * cw * 2, *y = &p.y[(size_t)yy * w];
        for (int i = 0; i < cw * 2; i++) line[i] = 0.75f * a[i] + 0.25f * b[i]; line[cw * 2] = line[cw * 2 - 2]; line[cw * 2 + 1] = line[cw * 2 - 1];
        if (f == PicFormat::uyvy) { uint8_t* o = out + (size_t)yy * w * 2; for (int i = 0; i + 1 < w; i += 2) { o[2 * i] = (uint8_t)(line[i] + 0.5f); o[2 * i + 1] = y[i]; o[2 * i + 2] = (uint8_t)(line[i + 1] + 0.5f); o[2 * i + 3] = y[i + 1]; } continue; }
        uint8_t* o = out + (size_t)yy * w * 4; int r0 = f == PicFormat::argb ? 1 : 0, a0 = f == PicFormat::argb ? 0 : 3;
        for (int i = 0; i < w; i++) {
            int c = i & ~1; float u = line[c], v = line[c + 1]; if (i & 1) { u = 0.5f * (u + line[c + 2]); v = 0.5f * (v + line[c + 3]); }
            float l = (y[i] - 16.0f) * ys + 0.5f, cu = (u - 128) * cs, cv = (v - 128) * cs; auto clip = [](float q) { return (uint8_t)std::clamp(q, 0.0f, 255.0f); };
            o[i * 4 + r0] = clip(l + kr * cv); o[i * 4 + r0 + 1] = clip(l - kgu * cu - kgv * cv); o[i * 4 + r0 + 2] = clip(l + kb * cu); o[i * 4 + a0] = alpha;
        }
    }
}
