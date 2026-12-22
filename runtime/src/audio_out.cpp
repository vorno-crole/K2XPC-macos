// WASAPI shared mode, written by one thread. Every 5.33 ms it fetches a block from the ports and appends it to the device buffer.
// Latency is the Windows engine period plus half of one, half a block, and a reserve for scheduling jitter that starts at 4 ms and grows only
// if the device actually ran dry. Without a device the clock keeps running, because the engine times itself by it.
#include "audio_out.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <pthread/qos.h>
#else
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#endif
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")
void kz_log(const char* fmt, ...);

static constexpr float M3 = 0.70710678f; // -3 dB, the usual weight of centre and surrounds in a two-channel fold-down
void mix_down(const float* b, int cc, Downmix dm, int dc, float* o, int n) {
    for (int f = 0; f < n; f++, b += BUS, o += dc) {
        float c[BUS] = {}; // console output
        if (dm == Downmix::stereo || cc == 2) {
            // The engine selects no down-mixer and mixes its own sounds to two channels, but its movie player always spreads movies over L, R, Ls and
            // Rs. In a recording of a PS3 in stereo the movie has the level that results when the console folds the surrounds in at -3 dB (0.563 times the
            // original left channel; this gives 0.572, leaving them out 0.276), so two-channel output always folds.
            c[0] = b[0] + M3 * (b[2] + b[4] + b[6]); c[1] = b[1] + M3 * (b[2] + b[5] + b[7]); cc = 2;
        } else if (cc == 6 || dm == Downmix::surround) {
            for (int i = 0; i < 6; i++) c[i] = b[i]; if (dm == Downmix::surround) { c[4] += M3 * b[6]; c[5] += M3 * b[7]; } cc = 6;
        } else for (int i = 0; i < 8; i++) c[i] = b[i];
        // console output -> device, when Windows was switched to another layout after the game asked
        for (int i = 0; i < dc; i++) o[i] = 0;
        if (dc == 1) { o[0] = 0.5f * (c[0] + c[1]) + M3 * c[2] + 0.5f * M3 * (c[4] + c[5] + c[6] + c[7]); continue; }
        o[0] = c[0]; o[1] = c[1];
        if (cc == 2) continue;
        if (dc < 6) { o[0] += M3 * c[2]; o[1] += M3 * c[2]; float l = M3 * (c[4] + c[6]), r = M3 * (c[5] + c[7]); if (dc >= 4) { o[2] = l; o[3] = r; } else { o[0] += l; o[1] += r; } continue; }
        o[2] = c[2]; o[3] = c[3]; o[4] = c[4]; o[5] = c[5];
        if (dc >= 8) { o[6] = c[4]; o[7] = c[5]; o[4] = c[6]; o[5] = c[7]; } // the console has the sides at 4 and 5 and the back at 6 and 7, Windows the other way round. 5.1 surrounds belong to the sides too
        else if (cc == 8) { o[4] += M3 * c[6]; o[5] += M3 * c[7]; }
    }
}

void Limiter::run(float* s, int n, int ch) {
    float peak = 0; for (int i = 0; i < n * ch; i++) { float a = std::fabs(s[i]); if (!(a < 1e6f)) { s[i] = 0; a = 0; } peak = std::max(peak, a); }
    float want = peak > 1 ? 1 / peak : 1, from = gain, to = want < from ? want : std::min(want, from + (1 - from) * 0.027f + 1e-4f);
    if (from == 1 && to == 1) return; int ramp = want < from ? 32 : n;
    for (int f = 0; f < n; f++) { float g = f < ramp ? from + (to - from) * (f + 1) / ramp : to; for (int c = 0; c < ch; c++) s[f * ch + c] = std::clamp(s[f * ch + c] * g, -1.0f, 1.0f); }
    gain = to;
}

double BlockClock::advance(double buffered, double target) {
    const double nominal = (double)BLOCK / RATE;
    if (!primed) { level = buffered; primed = true; }
    level += (buffered - level) * 0.01;                                // the device empties its buffer in steps of one engine period; average over about 0.5 s
    double e = std::clamp((level - target) / RATE, -0.02, 0.02), p = nominal * (1 + std::clamp(e * 0.5, -0.005, 0.005)); // 10 ms off -> 0.5 % until corrected
    next += p; return p;
}

#if defined(__APPLE__)
// ---- device (macOS): the default output unit of Core Audio pulls from a ring that the block thread below fills, as WASAPI's buffer is
// filled on Windows: "padding" is what waits in the ring, "period" the device's I/O buffer. The callback runs on Core Audio's real-time
// thread, so the ring is lock-free (one writer, one reader). The unit follows the system's default output by itself; a change of device
// reopens it, for its channel count.
static std::atomic<bool> device_changed{ false };
static AudioObjectID default_output() { AudioObjectID d = 0; UInt32 n = sizeof d; AudioObjectPropertyAddress a{ kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain }; return AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &n, &d) == noErr ? d : 0; }
static int device_channels(AudioObjectID d) {
    AudioObjectPropertyAddress a{ kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain }; UInt32 n = 0;
    if (!d || AudioObjectGetPropertyDataSize(d, &a, 0, nullptr, &n) != noErr || !n) return 0; std::vector<uint8_t> b(n); auto* l = (AudioBufferList*)b.data();
    if (AudioObjectGetPropertyData(d, &a, 0, nullptr, &n, l) != noErr) return 0; int ch = 0; for (UInt32 i = 0; i < l->mNumberBuffers; i++) ch += (int)l->mBuffers[i].mNumberChannels; return ch;
}
static UInt32 device_u32(AudioObjectID d, AudioObjectPropertySelector s) { UInt32 v = 0, n = sizeof v; AudioObjectPropertyAddress a{ s, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain }; AudioObjectGetPropertyData(d, &a, 0, nullptr, &n, &v); return v; }
struct MacClient {
    AudioComponentInstance unit = nullptr; std::vector<float> ring; UInt32 frames = 0; int ch = 2; std::atomic<uint64_t> written{ 0 }, read{ 0 };
    HRESULT Start() { return AudioOutputUnitStart(unit) == noErr ? S_OK : (HRESULT)0x80004005; }
    void Stop() { if (unit) AudioOutputUnitStop(unit); }
    ~MacClient() { if (unit) { AudioOutputUnitStop(unit); AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit); } }
    static OSStatus pull(void* me, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 n, AudioBufferList* io) {
        auto& c = *(MacClient*)me; float* out = (float*)io->mBuffers[0].mData; const uint64_t w = c.written.load(std::memory_order_acquire), r = c.read.load(std::memory_order_relaxed);
        const UInt32 have = (UInt32)std::min<uint64_t>(w - r, n);
        for (UInt32 f = 0; f < have; f++) memcpy(out + (size_t)f * c.ch, &c.ring[((r + f) % c.frames) * c.ch], (size_t)c.ch * 4);
        if (have < n) memset(out + (size_t)have * c.ch, 0, (size_t)(n - have) * c.ch * 4); // ran dry: the block thread sees an empty ring
        c.read.store(r + have, std::memory_order_release); return noErr;
    }
};
struct Device {
    MacClient* client = nullptr; UINT32 size = 0; int ch = 2, period = 480; double latency = 0;
    ~Device() { delete client; }
    bool open(void*) {
        delete client; client = nullptr; const AudioObjectID d = default_output(); const int mc = device_channels(d); if (!d || !mc) return false;
        ch = mc == 1 || mc == 2 || mc == 4 || mc == 6 || mc == 8 ? mc : 2;
        AudioComponentDescription cd{ kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0 }; AudioComponent comp = AudioComponentFindNext(nullptr, &cd); if (!comp) return false;
        auto* c = new MacClient; c->ch = ch; size = c->frames = RATE / 10; c->ring.assign((size_t)c->frames * ch, 0.0f); // room for 100 ms, as on Windows
        AudioStreamBasicDescription f{}; f.mSampleRate = RATE; f.mFormatID = kAudioFormatLinearPCM; f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked; f.mChannelsPerFrame = (UInt32)ch;
        f.mBitsPerChannel = 32; f.mFramesPerPacket = 1; f.mBytesPerFrame = f.mBytesPerPacket = (UInt32)ch * 4; AURenderCallbackStruct cb{ MacClient::pull, c };
        if (AudioComponentInstanceNew(comp, &c->unit) != noErr || AudioUnitSetProperty(c->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f) != noErr ||
            AudioUnitSetProperty(c->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb) != noErr || AudioUnitInitialize(c->unit) != noErr) { delete c; return false; }
        client = c; const double rate = std::max(1.0, [&] { Float64 r = 0; UInt32 n = sizeof r; AudioObjectPropertyAddress a{ kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain }; AudioObjectGetPropertyData(d, &a, 0, nullptr, &n, &r); return (double)r; }());
        const UInt32 buf = device_u32(d, kAudioDevicePropertyBufferFrameSize), lat = device_u32(d, kAudioDevicePropertyLatency), safety = device_u32(d, kAudioDevicePropertySafetyOffset);
        period = (int)std::lround(buf * RATE / rate); if (period < 64) period = 480; latency = (buf + lat + safety) / rate;
        kz_log("audio: %d channels (device %d at %.0f Hz), I/O buffer %.1f ms, device latency %.1f ms", ch, mc, rate, buf * 1e3 / rate, latency * 1e3); return true;
    }
    bool padding(UINT32& p) { if (!client) return false; p = (UINT32)(client->written.load(std::memory_order_relaxed) - client->read.load(std::memory_order_acquire)); return true; }
    bool write(const float* s, UINT32 n) {
        if (!client) return false; MacClient& c = *client; const uint64_t w = c.written.load(std::memory_order_relaxed); if (w + n - c.read.load(std::memory_order_acquire) > c.frames) return false;
        for (UINT32 f = 0; f < n; f++) { float* d = &c.ring[((w + f) % c.frames) * c.ch]; if (s) memcpy(d, s + (size_t)f * c.ch, (size_t)c.ch * 4); else memset(d, 0, (size_t)c.ch * 4); }
        c.written.store(w + n, std::memory_order_release); return true;
    }
};
int audio_device_channels() {
    if (static const char* e = getenv("KZ_AUDIO_CHANNELS"); e) return atoi(e) >= 8 ? 8 : atoi(e) >= 6 ? 6 : 2; // tests: what the game is told, whatever the device has
    const int ch = device_channels(default_output()); return ch >= 8 ? 8 : ch >= 6 ? 6 : 2;
}
#else
// ---- device
template <class T> struct Com { T* p = nullptr; ~Com() { reset(); } void reset() { if (p) p->Release(); p = nullptr; } T* operator->() { return p; } T** put() { reset(); return &p; } explicit operator bool() const { return p; } };
static std::atomic<bool> device_changed{ false };
struct Notify final : IMMNotificationClient {
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; } ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i, void** o) override { if (i == __uuidof(IUnknown) || i == __uuidof(IMMNotificationClient)) { *o = this; return S_OK; } *o = nullptr; return E_NOINTERFACE; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; } HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow f, ERole r, LPCWSTR) override { if (f == eRender && r == eConsole) device_changed = true; return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

struct Device {
    Com<IAudioClient> client; Com<IAudioRenderClient> render; UINT32 size = 0; int ch = 2, period = 480; double latency = 0;
    bool open(IMMDeviceEnumerator* en) {
        Com<IMMDevice> dev; WAVEFORMATEX* mf = nullptr; render.reset(); client.reset();
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, dev.put())) || FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client.put())) || FAILED(client->GetMixFormat(&mf))) return false;
        int mc = mf->nChannels; DWORD mask = mf->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? ((WAVEFORMATEXTENSIBLE*)mf)->dwChannelMask : 0; CoTaskMemFree(mf);
        if (mc == 1 || mc == 2 || mc == 4 || mc == 6 || mc == 8) ch = mc; else { ch = 2; mask = 0; }
        static const DWORD std_mask[9] = { 0, 4, 3, 0, 0x33, 0, 0x3F, 0, 0x63F }; if (!mask) mask = std_mask[ch];
        WAVEFORMATEXTENSIBLE w{}; w.Format = { WAVE_FORMAT_EXTENSIBLE, (WORD)ch, RATE, (DWORD)(RATE * ch * 4), (WORD)(ch * 4), 32, 22 }; w.Samples.wValidBitsPerSample = 32; w.dwChannelMask = mask; w.SubFormat = { 3, 0, 0x10, { 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 } };
        REFERENCE_TIME def = 100000, lat = 0; client->GetDevicePeriod(&def, nullptr);
        HRESULT h = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST, 1000000, 0, &w.Format, nullptr); // room for 100 ms, filled only as far as needed
        if (FAILED(h) || FAILED(client->GetBufferSize(&size)) || FAILED(client->GetService(__uuidof(IAudioRenderClient), (void**)render.put()))) { client.reset(); return false; }
        client->GetStreamLatency(&lat); latency = lat / 1e7; period = (int)(def * RATE / 10000000); kz_log("audio: %d channels, engine period %.1f ms, stream latency %.1f ms", ch, def / 1e4, lat / 1e4); return true;
    }
    bool padding(UINT32& p) { return client && SUCCEEDED(client->GetCurrentPadding(&p)); }
    bool write(const float* s, UINT32 n) { BYTE* b; if (FAILED(render->GetBuffer(n, &b))) return false; if (s) memcpy(b, s, n * ch * 4); return SUCCEEDED(render->ReleaseBuffer(n, s ? 0 : AUDCLNT_BUFFERFLAGS_SILENT)); }
};

int audio_device_channels() {
    if (static const char* e = getenv("KZ_AUDIO_CHANNELS"); e) return atoi(e) >= 8 ? 8 : atoi(e) >= 6 ? 6 : 2; // tests: what the game is told, whatever the device has
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); int ch = 2; // the matching CoUninitialize is left out on purpose: the calling thread keeps COM
    Com<IMMDeviceEnumerator> en; Com<IMMDevice> dev; Com<IAudioClient> c; WAVEFORMATEX* f = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)en.put())) && SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, dev.put())) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)c.put())) && SUCCEEDED(c->GetMixFormat(&f))) { ch = f->nChannels; CoTaskMemFree(f); }
    return ch >= 8 ? 8 : ch >= 6 ? 6 : 2;
}

#endif
static std::atomic<int> cfg_ch{ 2 }; static std::atomic<Downmix> cfg_dm{ Downmix::none }; static std::atomic<bool> running{ false };
static std::thread worker; static std::mutex stat_lock; static AudioOutStats stats;
void audio_out_config(int c, Downmix d) { cfg_ch = c; cfg_dm = d; }
AudioOutStats audio_out_stats() { std::lock_guard g(stat_lock); return stats; }

static void audio_main(std::function<void(float*, double)> render) {
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); SetThreadDescription(GetCurrentThread(), L"audio out");
    static bool listening; if (!listening) { listening = true; AudioObjectPropertyAddress a{ kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain }; AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &a, nullptr, ^(UInt32, const AudioObjectPropertyAddress*) { device_changed = true; }); }
#else
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); DWORD task = 0; HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
#endif
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS); if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf); auto now = [&] { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / qf.QuadPart; };
    const char* me = getenv("KZ_MUTE"); bool mute = me && *me == '1'; if (mute) kz_log("audio: muted by KZ_MUTE=1");
    const char* df = getenv("KZ_AUDIO_DUMP"); FILE* dump = df ? fopen(df, "wb") : nullptr; if (df) kz_log("audio: writing the 8-channel mix to %s (32-bit float, 48 kHz)", df);
#if defined(__APPLE__)
    { struct { void* p = nullptr; explicit operator bool() const { return true; } } en; // no enumerator on macOS: the default output unit follows the system
#else
    { Com<IMMDeviceEnumerator> en; Notify note; CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)en.put()); if (en) en->RegisterEndpointNotificationCallback(&note);
#endif
    Device dev; bool have = false; double retry = 0; int reserve = 192; Limiter lim; BlockClock clock; AudioOutStats st{}; std::vector<float> bus(BLOCK * BUS), out(BLOCK * BUS); clock.start(now());
    while (running) {
        double t = now(); UINT32 opened = 0;
        if (device_changed.exchange(false)) { have = false; retry = 0; }
        if (!have && en && t >= retry) {
            have = dev.open(en.p); retry = t + 1;
            if (have) { UINT32 pre = opened = (UINT32)(dev.period * 5 / 2 + BLOCK / 2 + reserve); have = dev.write(nullptr, pre) && SUCCEEDED(dev.client->Start()); clock.start(now()); t = clock.next; } // silence; one period more than the target, because Windows takes two at once when a stream starts
            else if (!st.blocks) kz_log("audio: no output device, the clock runs without one");
        }
        double wait = clock.next - t;
        if (wait > 0) { LARGE_INTEGER d; d.QuadPart = -(LONGLONG)(wait * 1e7); SetWaitableTimer(timer, &d, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 100); }
        else if (wait < -0.1) { st.late++; clock.start(now()); }         // the whole process was stopped; do not replay the gap
        UINT32 pad = 0; double target = dev.period * 1.5 + BLOCK / 2 + reserve;
        if (have && !dev.padding(pad)) have = false; if (opened) pad = opened; // the device reports nothing until it has really started
        if (have && !pad) { st.underruns++; kz_log("audio: ran dry at block %llu, %.1f ms after the last one", st.blocks, (now() - t) * 1e3); reserve = std::min(reserve + 96, 2400); target = dev.period * 1.5 + BLOCK / 2 + reserve; pad = (UINT32)target - BLOCK; have = dev.write(nullptr, pad); clock.primed = false; }
        std::fill(bus.begin(), bus.end(), 0.0f); render(bus.data(), have ? (double)pad / RATE + dev.latency : 0);
        if (dump) fwrite(bus.data(), 4, bus.size(), dump);
        if (have && pad + BLOCK <= dev.size) { mix_down(bus.data(), cfg_ch, cfg_dm, dev.ch, out.data(), BLOCK); lim.run(out.data(), BLOCK, dev.ch); have = dev.write(mute ? nullptr : out.data(), BLOCK); }
        double p = clock.advance(have ? pad + BLOCK : target, target); st.blocks++;
        st.level = clock.level; st.target = target; st.period_ppm = (p * RATE / BLOCK - 1) * 1e6; st.channels = dev.ch; st.engine_period = dev.period; st.device = have; { std::lock_guard g(stat_lock); stats = st; }
    }
#if defined(__APPLE__)
    if (dev.client) dev.client->Stop(); }
    CloseHandle(timer);
#else
    if (dev.client) dev.client->Stop(); if (en) en->UnregisterEndpointNotificationCallback(&note); }
    CloseHandle(timer); if (mm) AvRevertMmThreadCharacteristics(mm); CoUninitialize();
#endif
}
void audio_out_start(std::function<void(float*, double)> r) { if (!running.exchange(true)) worker = std::thread(audio_main, std::move(r)); }
void audio_out_stop() { if (running.exchange(false)) worker.join(); }
