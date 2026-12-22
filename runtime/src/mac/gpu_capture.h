#pragma once
// macOS: a Metal GPU capture of one frame for Xcode (KZ_GPU_CAPTURE=SECONDS,FILE.gputrace; gpu_capture.mm)
namespace kz_mac {
bool gpu_capture_wanted();   // KZ_GPU_CAPTURE is set: the renderer names its passes and copies
bool gpu_capture_flip();     // once per flip, after the frame is submitted; true: wait for its batches, then gpu_capture_stop()
void gpu_capture_stop();
}
