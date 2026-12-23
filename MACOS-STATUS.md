# K2XPC Intel Mac port: status

**Updated:** 23 Dec 2026, 16:30 · **Branch:** `macos-intel` · **Overall: about 65 % complete**

`████████████████████░░░░░░░░░░` 65 %

**Now:** **K2XPC.app**: a double-clickable app that builds the game from the player's own copy on first use, as the Windows launcher does ([docs](docs/MACOS.md#the-app)). Earlier today: **rebased onto upstream K2XPC 1.0.7** (pause freeze fix, faster effects on AMD, aim assist switch, trophy pop-ups, map packs). The beach runs at **~55 fps** on it (54.1, 56.8, 56.0). Earlier today: buffer copies aligned for MoltenVK (GPU 123 -> 14 ms a frame) and conditional rendering without most waits.
**Next:** your play test at 60 Hz in a window; then the remaining spikes (the occasional 100-300 ms frame) and graphics correctness against a PS3 reference.
**Can you play yet?** Yes: open K2XPC.app (README, "Setup"), or `tools/macos/play.sh` from a development build. ~55 fps on the beach.

## Phases

The percentage is a rough estimate. It weights each phase by how much work it is likely to be, using the earlier Mac ports
as a guide. Phases 4 and 5 have the most unknowns, so expect the estimate to move.

| # | Phase | Weight | Done | Done when |
|---|---|---|---|---|
| 0 | Assessment | 5 % | ✅ 100 % | requirements checked, memory design measured |
| 1 | Toolchain and game code | 10 % | ✅ 100 % | converters run on the Mac; all game code compiles (linking comes with the runtime) |
| 2 | Runtime builds | 30 % | 🟡 85 % | the runtime links on macOS; the SPURS, services and renderer tests pass |
| 3 | Boot | 10 % | ✅ 100 % | window, Vulkan device, title screen |
| 4 | Correct graphics | 20 % | 🟡 10 % | the opening cutscene matches the PS3 reference |
| 5 | Play | 20 % | 🟡 40 % | movies, sound, controls; a whole mission at 60 fps; saves work |
| 6 | Package | 5 % | ✅ 100 % | an `.app` that starts from Finder |

## Done so far

| Date | What | Result |
|---|---|---|
| 23 Dec | **K2XPC.app** (`tools/macos/make_app.sh`) | 6.6 MB, nothing of the game: it builds the game on the player's Mac with Apple's Command Line Tools and links kz2 there |
| 23 Dec | **Rebased onto upstream 1.0.7** (backup branch kept) | 3 small conflicts; trophy pop-ups drawn through Core Text, PS3 controller driver left out (SDL), map-pack helpers copied; beach ~55 fps, tests pass |
| 23 Dec | **Conditional rendering without most waits** (`KZ_WAIT_LOG`, `KZ_COND=sure` default) | beach ~45 -> ~53 fps on average; nothing visible left out |
| 23 Dec | **Beach speed: 7.5 -> 53.6 fps** (Metal GPU capture, `KZ_GPU_CAPTURE`) | one `vkCmdCopyBuffer` took 40 % of the frame: MoltenVK copies unaligned regions with a single GPU thread; per-batch copies now 4-byte aligned. GPU 123 -> 14 ms a frame |
| 23 Dec | Beach: ring split in two, untracked buffers, inexact vertex maths (`KZ_VP_EXACT=0`) | **no gain** from any; the GPU is busy ~145 ms a frame even without the CPU waiting ([docs](docs/MACOS.md)) |
| 22 Dec | **Beach benchmark** (`bench.py` from `build/mac/saves/beach`; `KZ_SKIP_DRAWS`, `KZ_NO_QUERY`, `metal_intervals.py`) | 7.3-8.5 fps, GPU ~120 ms a frame; resolution, MSAA, vertices, memory, queries ruled out; shadow and G-buffer draws are the expensive part ([docs](docs/MACOS.md)) |
| 22 Dec | Assessment ([docs/MACOS.md](docs/MACOS.md)) | feasible. Windows-only runtime (38 files), no Linux port to copy from. The game code is already x86-64 |
| 22 Dec | Memory test ([tools/macos/memprobe.cpp](tools/macos/memprobe.cpp)) | everything works: 4 GB game memory, shared memory, write tracking at 6 µs a fault |
| 22 Dec | Game files ready | the disc, updates 1.28 and 1.29; `EBOOT.elf` is the right version |
| 22 Dec | PPU converter (`ppurecomp`) built with clang on macOS | builds cleanly in 11 s |
| 22 Dec | PPU code converted | 49,798 functions, **0 unhandled instructions**, 10 s |
| 22 Dec | SPU code converted | 58 programs, 459,584 instructions, **0 unhandled**, 7 s |
| 22 Dec | Microsoft keywords mapped for macOS ([base.h](runtime/include/kz/base.h)) | game code passes clang's checks on macOS |
| 22 Dec | Full compile of the game code | **all 553 files compile** for macOS, no errors or warnings, 3 min 44 s on 8 threads |
| 22 Dec | Inventory of the runtime's Windows use | 574 Windows names; about 20 files already compile untouched (most of the renderer, AC-3, codecs) |
| 22 Dec | Windows compatibility layer for macOS written | types, time, locks, WaitOnAddress, threads, events, timers, files, memory, fault handlers, fibers, hashes |
| 22 Dec | **Patched MoltenVK** (`tools/macos/build_moltenvk.sh`) | occlusion results summed once per command buffer: GPU 27 -> 12-19 ms a frame; loaded from beside kz2 automatically |
| 22 Dec | **Film stutter fixed** | in a window frames are shown at once (MoltenVK has no MAILBOX; FIFO showed frames in pairs): film 95th percentile 33.7 -> 17.5 ms with the window in front |
| 22 Dec | **Frame pacing fixed** (display link) | the engine follows the display's real refresh (59.951 Hz): 95th percentile 33 -> 17.5 ms, longest frame 18 ms |
| 22 Dec | **Mission speed: 26 -> 36 fps** | the ring (constants, indices, uploads) moves to graphics memory through a stage; GPU 69 -> 27 ms a frame. Remaining: MoltenVK's occlusion-query sums after every pass (~14 ms a frame) |
| 22 Dec | First play test (user) | opening film plays; stutter measured (95th percentile 33 ms in fullscreen); **campaign start stopped on the depth bounds test** at the first cut scene, now left out on macOS; window by default on macOS |
| 22 Dec | **First start, with a window** | the language menu at 60 fps (3.7 ms GPU); menu text was broken until fans and polygons were drawn as lists (MoltenVK's fan emulation); Japanese, Chinese and Korean names through Core Text |
| 22 Dec | First start without graphics (`KZ_GPU=null`) | 60 s at 60 fps: SPURS on 6 SPUs, 9 workloads, files over the network, audio (muted) without underruns, saves, clean quit |
| 22 Dec | Graphics capabilities (MoltenVK 1.4.2, RX 6600 XT) | as expected: no logicOp, no depthBounds, no 16-bit packed formats, no conditional rendering; everything else the renderer asks for is there |
| 22 Dec | Shaders translated on the Mac | 3,629 programs, 4,534 pipelines, 1 min 50 s over the network |
| 22 Dec | **The program links** | keyboard and mouse (SDL3, PS/2 scan codes), controllers (SDL3: Xbox through an XInput stand-in, PS4/PS5 with motion), sound (Core Audio ring), movies (VideoToolbox), system font (Core Text), pause screen, key caps and FPS counter (Core Text), display mode, dialogs, Trash |
| 22 Dec | macOS build (`cmake/macos.cmake`), window and Vulkan surface (SDL3, `runtime/src/mac/app.cpp`) | **everything compiles**: 553 game files, the renderer, the core runtime. Link: 75 symbols to go, all from files due for macOS versions |
| 22 Dec | Tests of the compatibility layer ([tests/macos](tests/macos/test_win32.cpp)) | **all pass** (3 of 3 runs). Fiber switch 11 ns; WaitOnAddress round trip 0.7 to 5 µs; timers 0.24 ms late on average (precise only with the real-time policy: noted for frame pacing) |

## Risks to watch

| Risk | Rating | When it's settled |
|---|---|---|
| Mouse feel: macOS's relative motion is the accelerated pointer's, not raw counts | 🟡 known, fix later (GameController's GCMouse or IOKit) | phase 5 |
| PS4/PS5 motion sensor axes and signs through SDL are unchecked | 🟡 | phase 5 with a controller |
| Depth bounds: **used** by the game (first cut scene); left out on macOS | 🟡 lights may reach past their volume: compare with a reference | phase 4 |
| Logic ops: Metal lacks them; the game stops if it uses them | 🔴 not seen yet | first mission |
| Frame pacing: frames shown twice (FIFO, the engine's timer not following the display) | 🟢 fixed (display link) | |
| Mission speed: MoltenVK sums occlusion queries after every render pass | 🟢 patched MoltenVK: GPU time halved | |
| Mission speed: unaligned buffer copies ran on one GPU thread in MoltenVK (7-8 fps at the beach) | 🟢 fixed: ~54 fps | |
| Mission speed: the CPU waited for conditional rendering (2-2.6 s of every 5) | 🟢 mostly fixed: waits only when last frame said hidden | |
| Occasional 100-300 ms frames at the beach | 🟡 | next |
| Waiting inside the fault handler on real game threads | 🟡 test passed | phase 2 stress test |
| 16-bit texture formats missing on AMD | 🟡 known fix | phase 4 |
| Speed without conditional rendering, on 8 threads | 🟡 | phase 5 |
| The engine's cooperative threads on a hand-written context switch | 🟢 tests pass (11 ns a switch, float state kept) | phase 2 with the game |
| macOS timer lateness (0.24 ms average) against frame pacing | 🟡 measured, fix known | phase 5 |
