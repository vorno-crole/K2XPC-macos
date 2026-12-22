// macOS: KZ_GPU_CAPTURE=SECONDS,FILE.gputrace writes a Metal GPU capture of one frame, SECONDS after the first frame, for Xcode
// (docs/MACOS.md, "How to run"). KZ_GPU_CAPTURE_GO=PATH: instead, the first flip after that file appears. Metal captures outside Xcode only with METAL_CAPTURE_ENABLED=1, which app.cpp sets when this is asked for.
// The whole device is captured from the flip that follows SECONDS to the next one; the caller waits for that frame's batches first.
#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <time.h>
#include <unistd.h>

void kz_log(const char* fmt, ...);

namespace kz_mac {
static double at = -1; static std::string file; static int state; // 0 waiting, 1 capturing, 2 done
static bool configured() {
    static const bool on = [] { const char* e = getenv("KZ_GPU_CAPTURE"); if (!e) return false; char f[512] = ""; if (sscanf(e, "%lf,%511s", &at, f) != 2) { kz_log("KZ_GPU_CAPTURE=%s: expected SECONDS,FILE.gputrace", e); return false; } file = f; return true; }();
    return on;
}
bool gpu_capture_wanted() { return getenv("KZ_GPU_CAPTURE") != nullptr; }
static id<MTLDevice> device() { // the discrete GPU, the one MoltenVK uses here
    id<MTLDevice> pick = nil; for (id<MTLDevice> d in MTLCopyAllDevices()) if (!pick || (!d.lowPower && !d.removable)) pick = d; return pick;
}
// Called once per flip after the frame is submitted. Returns true when the caller must wait for the frame's batches and then call gpu_capture_stop().
bool gpu_capture_flip() {
    if (!configured() || state == 2) return false;
    static double t0 = -1; const double now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; if (t0 < 0) t0 = now;
    if (state == 1) return true;
    static const char* go = getenv("KZ_GPU_CAPTURE_GO"); // or when this file exists (tools/macos/bench.py, CAPTURE=FILE)
    if (go ? access(go, F_OK) != 0 : now - t0 < at) return false;
    @autoreleasepool {
        MTLCaptureManager* m = [MTLCaptureManager sharedCaptureManager];
        if (![m supportsDestination:MTLCaptureDestinationGPUTraceDocument]) { kz_log("gpu capture: not supported here (METAL_CAPTURE_ENABLED=1 must be set before Metal starts)"); state = 2; return false; }
        MTLCaptureDescriptor* d = [MTLCaptureDescriptor new]; d.captureObject = device(); d.destination = MTLCaptureDestinationGPUTraceDocument;
        remove(file.c_str()); d.outputURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:file.c_str()]];
        NSError* err = nil; if (![m startCaptureWithDescriptor:d error:&err]) { kz_log("gpu capture: could not start: %s", err.localizedDescription.UTF8String); state = 2; return false; }
        kz_log("gpu capture: started at %.1f s, device %s", now - t0, device().name.UTF8String); state = 1;
    }
    return false;
}
void gpu_capture_stop() {
    if (state != 1) return; [[MTLCaptureManager sharedCaptureManager] stopCapture]; state = 2; kz_log("gpu capture: one frame written to %s", file.c_str());
}
}
