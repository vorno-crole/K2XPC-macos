# K2XPC on an Intel Mac

Status (23 December 2026): **the campaign plays at ~55 fps on the beach**, and **K2XPC.app** builds the game from the player's own copy
on first use ("The app", below). MACOS-STATUS.md has the details. The branch `macos-intel`
sits on `v1.0.7` (rebased 23 Dec from `v1.0.4`). Windows behaviour is unchanged: macOS code is in `__APPLE__` branches and macOS-only files.

## Goal and approach

Run K2XPC natively on an Intel Mac with an AMD graphics card, through MoltenVK (Vulkan on Metal). Apple silicon is a different
project (arm64, 16 KiB pages) and is not attempted; Rosetta is untried.

K2XPC is a good fit for this in one respect and a hard one in another:

- **The game code is already x86-64.** The PPU and SPU programs are translated ahead of time to C++ (`tools/ppurecomp`,
  `tools/spurecomp`) and compiled for x86-64-v3. Nothing is interpreted or translated while the game runs, so an Intel Mac runs the
  same code a Windows PC does. The recompilers contain no Windows calls.
- **The runtime is Windows-only, and there is no Linux port to follow.** 38 files under `runtime/` include `windows.h`. The usual
  way of porting (a macOS file that mirrors the Linux one) does not apply. Instead, each Windows-only piece gets a macOS piece next
  to it: whole files where the file is all platform (audio output, HID, launcher, vertical blank), `#if defined(__APPLE__)` branches
  where only a few lines are (memory, faults, threads). No restructuring, so that new K2XPC releases can be rebased onto.

The game files are needed exactly as on Windows (README, "What you need"): the disc, update 1.29's EBOOT decrypted to `EBOOT.elf`,
and update 1.28's data. None of it is part of the repository.

## Target machine

| | |
|---|---|
| Processor | Intel Core i7-9700K, 8 cores, 8 threads. AVX2, BMI1/2, FMA, MOVBE, F16C: x86-64-v3 is safe |
| Graphics | AMD Radeon RX 6600 XT, 8 GB (RDNA 2), Metal 3 |
| Memory | 32 GB |
| System | macOS 15.4 (24E248) |
| Displays | 2560x1440 and 1920x1080 |

## Toolchain

All from Homebrew, Intel (`/usr/local`):

| Tool | Version | Use |
|---|---|---|
| LLVM (clang, lld) | 23.1.4 | the same compiler family as clang-cl on Windows; `[[clang::musttail]]` is needed |
| MoltenVK | 1.4.2 | 1.4.2 or newer is required (1.2.x reports Vulkan 1.2 and samples R8_UNORM as zero on AMD) |
| Vulkan loader, headers, SPIRV-Tools | 1.4.363.0 | the version the Windows build uses (VULKAN_SDK 1.4.363.0) |
| glslang | 16.6.0 | the renderer's own GLSL (`runtime/src/gpu/glsl`) |
| SDL3 | 3.4.18 | window, input, possibly audio |
| CMake, Ninja | 4.4.4, 1.13.2 | |
| Python | 3.15.2 | shader and SPU tools |

The minimum macOS is 14.4, for `os_sync_wait_on_address`.

## Measured on this machine

`tools/macos/memprobe.cpp` (no game, no graphics card; build line at its top) tests what `runtime.cpp`, `spu.cpp` and
`gpu/watch.cpp` do on Windows. Each test was run with a POSIX signal handler and with a Mach exception port.

| Test | Windows does | macOS | Result |
|---|---|---|---|
| A. Reserve 4 GiB + 64 KiB of guest space, commit parts on demand | `VirtualAlloc2` reserve, `VirtualAlloc` commit | `mmap` PROT_NONE, `mprotect` to commit | works |
| B. One shared memory object at two guest addresses (one read-only), and unmapped back into the reservation | placeholders, `MapViewOfFile3`, `UnmapViewOfFile2` | `shm_open` + `mmap(MAP_FIXED \| MAP_SHARED)`; `mmap(MAP_FIXED, PROT_NONE)` to give back | works; `mach_vm_remap` works too |
| C. A write to a write-protected page: fault, handler, `mprotect`, carry on | vectored exception handler | signal handler | **6 µs a fault** (5.9, 6.2, 6.2 over three rounds of 20,000) |
| | | Mach exception port | 17 to 18 µs a fault |
| | | `mprotect` of one 4 KiB page alone | 1.1 µs |
| D. Threads that touch a page the GPU owns wait until the queue thread releases it, then read the GPU's data | the handler waits on a condition variable | signal: wait in the handler. Mach: the reply is held back until the page is served, and no thread waits | both work: 6 threads x 50 rounds, every value right. Wait 2.4 ms for a 2 ms hold |
| E. Read fault or write fault | `ExceptionInformation[0]` | bit 1 of the x86 page-fault error code (`__es.__err`, from the signal context or `thread_get_state(x86_EXCEPTION_STATE64)`) | right every time |
| F. Wait on an address | `WaitOnAddress`, `WakeByAddress*` | `os_sync_wait_on_address`, `os_sync_wake_by_address_*` | works |

Decisions taken from these:

- **Guest memory:** a PROT_NONE reservation. Shared memory objects become `shm_open` file descriptors (unlinked at once), mapped
  with `MAP_FIXED` into the shared area 0x30000000..0xC0000000. That area needs no placeholders: on macOS, mapping over a reserved
  range and mapping PROT_NONE back is enough.
- **Faults:** a signal handler (SIGBUS and SIGSEGV) is the first choice. It works the way the vectored handler does on Windows,
  with each faulting thread handling its own fault, and is three times faster than a Mach exception port. The Mach exception port
  with replies held back is the fallback if waiting inside a signal handler ever deadlocks. Under lldb, the signal route needs
  `process handle SIGBUS SIGSEGV -s false -n false`.
- `watch.cpp` opens a whole 64 KiB group (16 pages) per write fault and stops arming pages that fault often (`HOT`). At 6 µs a fault
  the fault count matters less than it would at 18 µs. To be compared with the counters (`stat_write_faults`) once the game runs.

## Graphics: what the renderer needs, against MoltenVK 1.4.2 on this card

The renderer asks for Vulkan 1.1 and enables only what it finds (`vk_init`, `gpu/vk.cpp`). Not yet checked on the card itself
(`vkcaps`); the MoltenVK column comes from earlier ports measured on the same card, macOS and MoltenVK.

| Need | Where | MoltenVK on AMD | Rating |
|---|---|---|---|
| Vulkan 1.1, BC1-3, independent blend (required) | `vk_init` | yes | fine |
| D24S8 depth, with D32S8 when it is missing | `vk_init` | D24S8 on AMD | fine |
| Extended dynamic state | `vk_init` | yes | fine |
| Logic ops | `gpu/state.cpp`: **fatal** when the game enables them and the card lacks them | no | unknown whether the game uses them; the first boot tells |
| Depth bounds test | `gpu/state.cpp`: **fatal** the same way | no | probably used by deferred lights; needs an emulation, or the lights may reach past their volume |
| A1R5G5B5, R4G4B4A4, R5G6B5 textures; R5G6B5 colour targets | `gpu/texture.cpp`, `gpu/state.cpp` | none on AMD | needs work: RGBA8 with expansion on upload and packing on read-back |
| Conditional rendering (lights hidden by occlusion) | `RENDERER.md` 5 | no | existing fallback (`KZ_NO_CONDITIONAL=1` passes the renderer tests); costs waits on the queue thread |
| Triangle fans (RSX primitives 7 and 10) | `native_topology` | emulated with a compute pass per draw | needs work: lists through `to_lists`, which exists |
| 3D textures | sampled only, as far as read | sampled 3D works; 2D views of 3D images do not | check |
| Vertex strides that are not multiples of 4 | vertices are read from a storage buffer mirror | MoltenVK's stride limit does not apply to that | probably fine |
| Fullscreen exclusive | `VK_EXT_full_screen_exclusive` | Windows only, optional | fine |
| Win32 surface | `vkCreateWin32SurfaceKHR` | no | needs work: Metal surface; portability enumeration on the instance and `VK_KHR_portability_subset` on the device |
| 16 texture units per fragment program | RSX limit | 16 samplers per stage with direct binding | at the limit; watch for refused pipelines |

## Windows-only pieces of the runtime

| Area | Files | Windows | macOS |
|---|---|---|---|
| Guest memory, shared memory objects | `runtime.cpp` | `VirtualAlloc2`, placeholders, `MapViewOfFile3` | `mmap`, `shm_open` (measured) |
| Faults: guest, SPU local store guard, GPU write watch | `runtime.cpp`, `spu.cpp`, `gpu/watch.cpp` | vectored exception handlers, `VirtualProtect`, `VirtualQuery` | signal handler, `mprotect`, `mach_vm_region` (measured) |
| Threads | `runtime.cpp`, `spu.cpp`, `spurs.cpp`, ... | `_beginthreadex` with 64 MiB stack reservations, `SetThreadPriority`, `SetThreadDescription` | pthreads with set stack sizes, QoS classes, `pthread_setname_np` |
| Waiting | `spu.cpp`, `imports.cpp`, `spurs.cpp`, `gpu/watch.cpp` | `WaitOnAddress`, SRW locks, condition variables, events | `os_sync_wait_on_address` (measured), std or pthread |
| Time | 9 files | `QueryPerformanceCounter`, waitable timers, `timeBeginPeriod` | `mach_absolute_time`, `mach_wait_until` |
| The engine's cooperative threads | `fiber.cpp`, `spurs.cpp` | fibers with float state, reused through `longjmp` | a small x86-64 context switch that also saves MXCSR and the x87 control word |
| Game module | `game_link.cpp`, `runtime/game`, `CMakeLists.txt` | DLL, delay-loaded; the exe exports functions to it (`exe_exports.txt`, `.def`) | none: kz2 is linked whole on the player's Mac, the runtime from static libraries ("The app") |
| Compiler dialect | `runtime/include/kz/*.h`, `fltused.cpp` | `__declspec`, `__forceinline`, `__vectorcall`, Microsoft `_setjmp`, `__chkstk` | macros for clang on macOS; `__chkstk` not needed |
| Build | `CMakeLists.txt`, `game_build.cpp` | clang-cl flags, the launcher runs clang-cl on the player's PC | clang flags; the app runs Apple's clang (`tools/macos/app/k2xpc_mac.py`) |
| Window and Vulkan surface | `gpu/vk.cpp` | Win32 window on its own thread | SDL3 window on the main thread (AppKit requires it); the game on another thread |
| Mouse and keyboard | `kbm.cpp` | raw input, `ClipCursor` | SDL3 relative mouse |
| Controllers | `input.cpp`, `ds4.cpp` | XInput; DualShock 4 and DualSense through HID | SDL3 gamepads, with sensors and rumble |
| Sound | `audio_out.cpp` | WASAPI, 5.1 and 7.1 | Core Audio (AudioUnit) or SDL3 audio |
| Movies | `h264.cpp` | Media Foundation H.264 | VideoToolbox. AC-3 (`ac3.cpp`) is K2XPC's own and needs nothing |
| System font fallback | `font.cpp` | DirectWrite | Core Text |
| Vertical blank | `display_sync.cpp` | `D3DKMTWaitForVerticalBlankEvent` | CVDisplayLink, or the timer it already falls back to |
| Hashes | `game_build.cpp` and 3 others | BCrypt SHA-256 | CommonCrypto |
| Launcher, dialogs, updater | `launcher.cpp`, `dialogs.cpp`, `updater.cpp` | Direct2D, DirectWrite, WIC, WinHTTP | K2XPC.app's own window (`tools/macos/app/launcher.m`); the updater is off |
| Profilers, stack dumps | `sampler.cpp`, `profile.cpp`, `rsx_main.cpp` | `SuspendThread`, `GetThreadContext`, `RtlVirtualUnwind` | `thread_suspend`, `thread_get_state`; not needed to play |
| Paths and text | 38 files | `wchar_t`, UTF-16 | UTF-8; `wchar_t` is 4 bytes on macOS |

The recompilers, the shader translators and the generated code's headers use no `long` that assumes Windows' 32 bits.

## Risks, most likely to matter first

1. **Logic ops and the depth bounds test.** Both stop the game with a message when it uses them and the card lacks them. Which ones
   the game uses is known only after the first boot.
2. **Waiting inside the signal handler** in `gpu/watch.cpp` on real game threads, where the probe had only test threads. Fallback
   measured (Mach, replies held back).
3. **Packed 16-bit formats**, as textures and as a colour target: dark or missing textures until they are expanded.
4. **Speed without conditional rendering**, on 8 threads where the tested PCs had 16 (`cpus.h` gives 6 SPUs from 8 threads on).
5. **The engine's cooperative threads** (fibers reused through `longjmp`) on a hand-written context switch.

## Phases

| Phase | Done when | State |
|---|---|---|
| 0. Assessment | requirements checked against this card; memory and fault costs measured | done |
| 1. Toolchain | `ppurecomp` builds with clang on macOS and translates the 1.29 EBOOT | done |
| 2. Runtime builds | it links, and the SPURS, services and renderer tests pass | links; the macOS layer's tests pass |
| 3. Boot | window, Vulkan device, title screen | done |
| 4. Correct | the opening cutscene matches the PS3 reference as on Windows | not compared yet |
| 5. Play | a whole mission at 60 fps; saves written and read back | the campaign plays, ~55 fps at the beach |
| 6. Package | an `.app` that starts from Finder | done: K2XPC.app ("The app") |

## Next steps

1. Graphics correctness against a PS3 reference (depth bounds are left out on macOS; 16-bit texture formats).
2. The remaining 100-300 ms frames at the beach.
3. Mouse feel (macOS gives accelerated pointer motion, not raw counts) and the motion sensor axes of PS4/PS5 controllers.

## Other routes considered

- **Windows on the same PC.** K2XPC 1.0.4 runs as released. The README's tested AMD card, an RX 6700 XT, is close to this one.
  This is the quickest way to play; it is not a Mac port.
- **The Windows build under Wine or CrossOver.** Wine passes Vulkan to MoltenVK, so the same logic op and depth bounds stops can
  happen. Whether Wine handles placeholder memory and the launcher's own compiler is unknown. Not tried.
- **K2XMac** (github.com/sub0x0ne/K2XMac, looked at 23 Dec): another macOS port of K2XPC, for **Apple Silicon only** (arm64, 16 KiB
  pages, SIMDe for the x86 vector intrinsics; "not intended for x86 hosts"), on upstream 1.0.3, last pushed 22 Dec. Locked 60 fps on an
  M5 Pro over Homebrew's MoltenVK. No licence file, like upstream: read for ideas, nothing copied. What it shows us:
  - **Why it never met our slowest problem:** MoltenVK sets `mtlCopyBufferAlignment` to 1 on Apple GPUs and 4 on AMD, so unaligned
    `vkCmdCopyBuffer` regions take the one-thread compute kernel only on Intel Macs (our fix of 23 Dec).
  - Its game-side hooks (visibility waits 4FAA0, post effects 54CE18, the animation skeleton, muzzle flashes, surround sound, the
    just-in-time camera 6977E0) are all upstream's and in our 1.0.7 already.
  - Ideas we lack: a **launcher `.app`** that bundles ppurecomp and builds the game code and the shader cache on first run with
    Apple's Command Line Tools (our phase 6); **rumble through CoreHaptics** (ours goes through SDL); an **L1+R1 + left stick tilt**
    for the Sixaxis moments on controllers without a gyro; films decoded with its own reordering by picture order count, because the
    game's films carry broken timestamps (ours relies on VideoToolbox's temporal processing: worth checking that B-frames come out
    in order).

## How the runtime is ported

- **Windows compatibility layer** (`runtime/src/mac/win32.h`, `win32.cpp`), found as `<windows.h>` through `runtime/src/mac/include`,
  which is on the include path of macOS builds only. It covers what carries over with the same meaning: types, time, locks,
  `WaitOnAddress`, threads, events, waitable timers, file handles, memory reserve and commit, vectored exception handlers, fibers,
  BCrypt hashes. Anything outside what the runtime passes stops the program with a message (`kz_win32_unsupported`). Upstream
  files stay as they are where the meaning carries over, which keeps rebases cheap.
- **`__APPLE__` branches** where the behaviour differs: placeholder memory and shared views (`runtime.cpp`), the window.
- **macOS files of their own** for what is all platform: window and input (SDL3), sound output (Core Audio), movies (VideoToolbox),
  system font (Core Text), launcher, dialogs, updater, profilers.
- **Game code linked into the program** for now: `kz_game_attach(nullptr)` already supports that (the Windows test programs use it).
  A separate game module was the plan for packaging: on macOS a bundle linked with `-bundle_loader`, with `dlsym` stubs for the exe's
  calls into it (`kz_game_link`, the `orig_*` hooks in `k2xpc_game.def`), since dyld binds every import at launch. The app links
  the whole of kz2 on the player's Mac instead ("The app"), which needs no change to shared code.

## What we learned

Dated, newest last. Lessons marked **(skill)** go into the porting skill at the end.

- 22 Dec. **(skill)** A Windows-only project with no Linux port: inventory its Windows use by compiling every file against
  empty stand-ins for the Windows headers (`-ferror-limit=0`) and listing the undeclared names, per file. That gave 574 names, and
  showed which files are all platform (the launcher: 124 names) and which need only basic types and locks (most core files: 1 to
  20). About 20 files built untouched.
- 22 Dec. **(skill)** A stand-in `windows.h` on the macOS include path keeps upstream files untouched where the meaning carries
  over. On macOS `wchar_t` is 32 bits and `std::filesystem::path::c_str()` is `char`, so the path functions need both overloads.
  Keep `DWORD`, `LONG` and `ULONG` at 32 bits as on Windows: code relies on them wrapping and on `FILETIME` halves.
- 22 Dec. The generated game code needed only six macros on macOS: `__forceinline`, `__declspec(noinline / dllimport /
  dllexport)`, `__vectorcall`, `__cdecl` (`kz/base.h`). `_setjmp` exists under that name in the macOS C library. Its
  only warning is a harmless duplicate `inline` (`__forceinline inline`).
- 22 Dec. ppurecomp and spurecomp are fully portable. On the Mac they convert the 1.29 EBOOT in 10 s and 7 s: 49,798 functions and
  58 SPU programs, nothing unhandled. Compiling all 553 generated files with the launcher's flags takes 3 min 44 s on the
  i7-9700K with 8 threads.
- 22 Dec. `FlushProcessWriteBuffers` (an asymmetric barrier in the SPU sleep path) has no macOS call. On Intel, lowering the
  protection of a touched page makes the kernel send TLB-shootdown interrupts to every processor running the process, which
  serialises them (as .NET does on Linux). `KZ_FLUSH=threads` uses `thread_get_register_pointer_values` on every thread instead
  (as .NET does on Apple silicon). To be measured once SPURS runs.
- 22 Dec. **(skill)** `os_sync_wait_on_address` takes the size on the wake side too (`os_sync_wake_by_address_any(addr, size,
  flags)`), where Windows' `WakeByAddress*` takes none. A wake must match the waiters' size, so a stand-in that waits on 4 bytes
  must wake with 4 and refuse other sizes.
- 22 Dec. **(skill)** The skill's single-file 4 GiB reservation and signal handler (`tools/macos/memprobe.cpp`) carried over to
  emulating Windows vectored exception handlers: build the `EXCEPTION_RECORD` from the signal (`__es.__err` bit 1 = write, bit 4 =
  instruction fetch), call the handlers in order, return on `EXCEPTION_CONTINUE_EXECUTION`. Give each thread a signal stack, or a
  stack overflow cannot be reported.
- 22 Dec. `tests/macos/run.sh` tests the compatibility layer (fibers, fault handlers from 8 threads, events, timers,
  `WaitOnAddress`, condition variables, cmpxchg16b, files, time, UTF-8, memory, SHA-256): all pass, three runs out of three. A
  fiber switch takes 11 ns, a `WaitOnAddress` round trip between two threads 0.7 to 5 µs, and `FlushProcessWriteBuffers` (page
  protection) 2.6 to 3 µs.
- 22 Dec. **(skill)** macOS timers are late by design (coalescing): a 2 ms `mach_wait_until` arrives on average 0.24 ms late,
  0.68 ms at worst, and raising QoS to user-interactive does not change that (0.25 / 0.60). Only the time-constraint (real-time)
  thread policy makes them precise: 0.03 ms on average, 0.11 at worst. K2XPC's frame pacing (`gcm.cpp`) sleeps until 0.5 to 0.6 ms
  before the deadline and spins the rest, a margin sized for Windows. Phase 5: give the vertical blank thread the time-constraint
  policy, or widen the margin, and measure frame times.
- 22 Dec. `<mach/thread_state.h>` declares `thread_get_register_pointer_values` without `extern "C"`. Include it inside one.
- 22 Dec. **(skill)** Leaving a Windows-only file out of the macOS build and replacing it is only safe when nothing in it
  registers itself. Here `input.cpp` and `font.cpp` register PS3 library functions through static objects (`HLE(cellPadGetData)`,
  `HLE(cellFontOpenFontset)` and so on), and `kbm.cpp` holds 22 of the game's own functions that K2XPC replaces (`HOOK(000819E8)`).
  The link showed the hooks, but registrations would only have failed in play ("unimplemented import"). So grep left-out files for
  self-registration before replacing them. These three keep their logic and get `__APPLE__` branches for their input source.
- 22 Dec. The generated `generated/spu/CMakeLists.txt` hard-codes clang-cl flags (`/O2`, `/arch:AVX2`). The macOS build lists the
  SPU files itself.
- 22 Dec. Vulkan on macOS needs `VK_KHR_portability_enumeration` and `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR` on every
  instance, including the probe in `gpu_integrated()`, or MoltenVK is not offered. `VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME` is
  in the beta header: name the extension by its string. The surface is made through our own loader (`vkCreateMetalSurfaceEXT`
  on SDL's `CAMetalLayer`), not `SDL_Vulkan_CreateSurface`, because SDL may load a different `libvulkan`.
- 22 Dec. A Python edit that replaced text up to a line's middle left `#endif if (caps2) ...` on one line, and the preprocessor
  ignores everything after `#endif`. When inserting preprocessor lines, end them with a newline of their own.
- 22 Dec. **The program links.** Files kept with `__APPLE__` branches, because they hold game logic or registrations next to their
  Windows code: `kbm.cpp` (input source: SDL events as scan codes and mouse counts), `input.cpp` (unchanged: `xinput.h` stand-in
  over SDL gamepads), `font.cpp` (Core Text outlines; OpenType cubics split into four quadratics each), `audio_out.cpp` (the
  pacing loop stays shared; a Core Audio output unit pulls from a lock-free ring), `h264.cpp` (VideoToolbox), and the three GPU
  overlays (`runtime/src/mac/canvas`: Core Text into BGRA). Replaced: launcher, dialogs, display sync, game build and profilers
  (`runtime/src/mac/stand_ins.cpp`), DualShock HID (`runtime/src/mac/pads.cpp`).
- 22 Dec. **(skill)** VideoToolbox pulls in QuickDraw's `Picture` type, which clashes with a project type of that name. Rename
  Apple's with `#define Picture X` around the include.
- 22 Dec. **(skill)** SDL3's mouse wheel on macOS reports "natural scrolling" as `SDL_MOUSEWHEEL_FLIPPED`; a game wants the
  wheel's physical direction, so turn it back. SDL's relative mouse motion on macOS is the accelerated pointer's, not raw counts:
  fine to boot with, but aiming wants GameController's `GCMouse` or IOKit (phase 5).
- 22 Dec. **(skill)** Event listeners that other threads add while the main thread walks them need fixed slots with an atomic
  count, not a growing vector.
- 22 Dec. **First start.** Without graphics (`KZ_GPU=null KZ_MUTE=1`): 60 s at 60 fps, SPURS on 6 SPUs with 9 workloads, the
  disc read from a mounted ISO and the update from an SMB share, audio without underruns, saves written, and a clean quit on
  SIGINT through the console handler. With the window: the game's first-start language menu at 60 fps, 3.7 ms of GPU time and
  254 draws a frame. MoltenVK warns on every pipeline that Metal cannot disable primitive restart; harmless, since the renderer
  resolves restart indices itself and rebases indices below 0xFFFF.
- 22 Dec. **(skill)** **Triangle fans broke the game's text.** Killzone 2 draws its menu font as filled outlines with fans and
  polygons; through MoltenVK's fan emulation the letters came out as spiky fragments, every frame. Drawing fans and polygons
  as triangle lists (in Vulkan's fan order, i-1, i, 0, so that winding and provoking vertex are those of a native fan) fixed it
  at once. The skill listed fans as a speed trap only: it is also a correctness trap. Convert them before looking anywhere else.
- 22 Dec. Capabilities through MoltenVK 1.4.2 on the RX 6600 XT, measured (`vkcaps.sh` and `vulkaninfo`): logicOp,
  depthBounds, geometry shaders, float64, wide lines and the six 16-bit packed formats are missing, as are conditional rendering,
  custom border colours and the provoking-vertex extension. Present: depth clamp, non-solid fill, sample-rate shading, BC
  formats, anisotropy, extended dynamic state (1 and 3), push descriptors, present wait, memory budget.
- 22 Dec. Shader preparation (`tools/shaders/prepare.py`) is plain Python and runs on the Mac as it is: 3,629 programs and
  4,534 pipelines from the 1.29 EBOOT and the disc's archive (with `--patches` for update 1.28's data), 1 min 50 s over SMB.
  `runtime/game/shaders/pipelines.k2x` is the list it fills in.

## How to run

Build (`cmake/macos.cmake`), translate the game code (`ppurecomp`, `spurecomp.py`) and prepare the shaders once:

    python3 -E -s tools/shaders/prepare.py <disc>/PS3_GAME/USRDIR/data_ps3.psarc <update>/USRDIR/EBOOT.elf \
        runtime/game/shaders/pipelines.k2x gamedata/shaders/programs.bin build/mac/gpu --jobs 8 --patches <update>/USRDIR/patch_data_ps3

Then `KZ_DISC=<disc folder> tools/macos/play.sh <update folder> [user folder]`. A mounted ISO works as the disc folder.
F11, Alt+Enter or Cmd+Ctrl+F switch between a window and fullscreen; F9 records a bug report.
- 22 Dec. First play test by the user. **The game uses the depth bounds test** (deferred lights, at the first cut scene of the
  campaign) and stopped there, as K2XPC does on purpose when a card lacks it. On macOS it is now left out (every pixel passes):
  a light may then reach past its volume where its own falloff does not end it. To compare with a reference; if it shows, emulate
  it (in the light shaders, or a stencil pass). The opening film plays: VideoToolbox decodes the 720p H.264, the AC-3 sound has
  no underruns.
- 22 Dec. **(skill)** Fullscreen frame pacing on MoltenVK: it offers FIFO and IMMEDIATE but no MAILBOX, so a renderer that prefers
  MAILBOX ends up on FIFO. With the engine on its own 60 Hz timer and the display at 60 Hz, the two clocks sit almost in phase,
  and in fullscreen (direct to the display) about 1 frame in 20 waits a whole extra refresh: 95th percentile 33 ms at an average
  of 60 fps. In a window the compositor hid it (19.5 ms). The fix is the engine's vertical blank following the display's (a
  display link). A 59 Hz second monitor was a red herring: the game was on the 60 Hz one. Ask which display before blaming one.
- 22 Dec. macOS starts in a window until the player chooses otherwise (`port_settings.cpp`): fullscreen takes a Space of its own
  on macOS, which a player may not expect.
- 22 Dec. **Frame pacing fixed: a Core Video display link** (`runtime/src/mac/display_link.mm`) gives the engine's vertical blank the
  refresh of the window's display, as `D3DKMTWaitForVerticalBlankEvent` does on Windows. The "60 Hz" display really runs at
  59.951 Hz. In a window: 95th percentile 33 -> 17.5 ms, longest frame 18 ms. The link moves with the window between displays.
- 22 Dec. **Mission speed: measure with `tools/macos/bench.py`** (sands.py for the Mac: a copy of a save, windowless, muted, 32 s of
  standing, turning, firing and walking; frame times from `KZ_FRAMES`). Baseline in the first mission: 26 fps, median 17 ms,
  95th percentile 155 ms, GPU 69 ms a frame; **720 lines no faster than 1440**: not pixels.
- 22 Dec. **(skill)** **The upload ring lived in system RAM.** The renderer's ring (constants, index buffers, texture uploads) was
  host-visible coherent memory, which on a discrete AMD card through MoltenVK is system RAM read across PCIe on every draw. On
  macOS the CPU now writes a stage and each batch copies its part into a ring in graphics memory first (as the renderer already did
  for vertices): **26 -> 36 fps, GPU 69 -> 27 ms a frame.** Check every buffer the GPU reads often for its memory type.
- 22 Dec. **Conditional rendering without the extension** was suspected next (the renderer waits for the pixel count on the CPU,
  ~3 times a frame). Measured three ways: drawing as if visible (8 fps: the test culls a lot of light work), GPU-side predication
  through indirect draws and a compute pass (`runtime/src/mac/predicate.*`, `KZ_COND=gpu`: 21 fps, as every culled light's draws
  are now recorded and batches split mid-condition), and last frame's count from the report (`KZ_COND=late`: median 16 -> 10 ms,
  but the same 95th percentile). Neither changes the spikes; the waiting path stays the default. **Measure before believing.**
- 22 Dec. **(skill)** The renderer's own per-pass GPU timer (`KZ_GPU_PASSES`) put 17.6 of 27.9 ms on "copies", but only
  0.1-0.4 GB/s crossed PCIe (`KZ_COPY_LOG=1`), and the link carries ~7 GB/s: MoltenVK's timestamps on AMD fall on encoder
  boundaries and took in the gaps. **A Metal System Trace** (`xcrun xctrace record --template 'Metal System Trace' --attach PID
  --time-limit 4s`, then `xctrace export` of `metal-gpu-intervals`, IDs resolved) gave the truth: per frame ~16 ms of the game's
  render passes, **~14 ms of "Post-render-pass" encoders** (MoltenVK summing occlusion-query results after every Metal render pass
  that had a query open: ~46 render -> compute -> render switches a frame), ~2.8 ms of texture uploads, ~2 ms of query resets.
  Killzone 2 counts pixels nearly all the time, so nearly every pass has a query open.
- 22 Dec. Next for speed: MoltenVK 1.4.2 sums visibility results in `MVKOcclusionQueryCommandEncoderState::endMetalRenderPass`
  (`MVKCommandEncoderState.mm`). Summing once per command buffer, or before a query is read or reset, would remove most of those
  switches; it needs a MoltenVK built from source (Apache 2.0) and shipped beside kz2.
- 22 Dec. **Film stutter: present at once in a window.** With the engine following the display, FIFO still showed the film's
  frames in pairs for the user (median 31.6 ms at an average of 16.7). MoltenVK offers FIFO and IMMEDIATE only; in a window the
  compositor keeps frames whole, so macOS now presents at once there (`KZ_FIFO=1` brings FIFO back). Film with the window in front:
  95th percentile 33.7 ms (FIFO) -> 17.5 ms. Fullscreen keeps FIFO.
- 22 Dec. **(skill)** **A test window that is not in front hides presentation stutter.** macOS does not hold a hidden window's
  frames to the refresh, so FIFO looked perfect in test runs with `KZ_FOCUS=0` and stuttered for the player. Time presentation with
  the window raised. And a fresh profile never reaches the intro film (it stops at the language menu): test with a copy of a real
  profile.

## The app

`tools/macos/make_app.sh` makes **K2XPC.app** and a zip of it for a release (6.6 MB). Like the Windows package (docs/K2XPC.md) it
contains nothing of the game: the player's Mac builds the game from their own copy on first use.

- **What the app carries** (`Contents/Resources`): the runtime as two static libraries (`libkz_rt.a`, `libkz_gpu.a`, built in
  `build/mac/pkg` with an empty folder of generated code, so no game code can get in), the headers the game code needs, `ppurecomp`,
  the SPU converter and the shader tools (Python), SDL3, the Vulkan loader and our patched MoltenVK, `required.txt` (the EBOOT's
  segment hash and `kShaderTranslator`, read from `game_build.h`), and the window the player sees (`tools/macos/app/launcher.m`).
- **The build on the player's Mac** (`tools/macos/app/k2xpc_mac.py`, Python 3.9 from Apple's Command Line Tools, standard library
  only): it finds the disc, update 1.29 and 1.28's data in the chosen folder as `launcher.cpp` does, links 1.28's data and 1.29
  together under `update/<TITLE_ID>` when they are in separate folders, converts the code, compiles it with Apple's clang (the flags
  of `cmake/macos.cmake`), **links kz2 itself** against the runtime libraries, puts it in `K2XPC Game.app` with the dylibs, then
  collects the shaders (`prepare.py`) and prepares the pipelines (`kz2 --prepare-shaders`, which on macOS starts no window).
  Everything goes to `~/Library/Application Support/K2XPC`; `game.stamp` says what the game was built from, so a new app or another
  EBOOT builds it again.
- 23 Dec. First full build from the app, from the European copy: **11 min 11 s** on the i7-9700K (8 threads): converting ~20 s,
  compiling 554 files ~4 min, linking a few seconds, collecting the shaders ~2 min, preparing 4,694 pipelines for the card ~4 min.
  It leaves 131 MB of pipeline cache and 4.4 MB of shaders; the 300 MB of sources and objects are deleted.
- **Why kz2 is linked on the player's Mac** rather than loading a game module as on Windows: the runtime calls game functions
  directly (`k2xpc_game.def`), which on Windows the delay-loaded import resolves. Linking the whole program needs no change to shared
  code. The Command Line Tools are needed anyway, for the compiler and the SDK.
- **Apple's clang compiles the game code** (Apple clang 17 here): the generated code uses only compiler built-ins, as for clang-cl.
  The runtime libraries are built with Homebrew's LLVM and link with Apple's linker.
- 23 Dec. **(skill)** **Apple's clang splits cold code by default** (`HotColdSplittingPass`, which upstream LLVM leaves off), and it
  moved a `[[clang::musttail]]` call into an outlined `f_10800.cold.1`, where it cannot be a tail call: "fatal error: error in
  backend: failed to perform tail call elimination on a call site marked musttail", in 4 of the 254 SPU files. `-mllvm
  -hot-cold-split=false` does not stop it; `-Xclang -fno-split-cold-code` does (Apple's own switch). The pass was found with
  `-mllvm -opt-bisect-limit=N`, bisecting N: the first failing pass named the `.cold.1` function. Code built with Apple's clang
  that relies on `musttail` should always pass that switch.
- **PLAY** opens `K2XPC Game.app` with the game's arguments and its `KZ_` variables (disc, shaders, cache, map packs, `KZ_LOG`), so
  the game has the app's name and icon in the Dock, and its log goes to `userdata/last_run.log` (the run before is `.1`).
- The app is signed ad hoc, not by a registered developer: macOS blocks it the first time (System Settings > Privacy & Security >
  Open Anyway). What it builds on the player's Mac is not quarantined.

## MoltenVK

kz2 loads the MoltenVK beside it (`build/mac/rel/libMoltenVK.dylib` with `MoltenVK_icd.json`), set by `runtime/src/mac/app.cpp`
through `VK_DRIVER_FILES` before Vulkan starts, unless the player names a driver. `tools/macos/build_moltenvk.sh` builds it: MoltenVK
v1.4.2 (Apache-2.0, its LICENSE beside the library) with the patches in `tools/macos/moltenvk/`:

- `occlusion-accumulate.patch`: a query that ends inside a render pass no longer forces MoltenVK to sum the visibility results in
  a compute pass after that render pass. The results wait in the visibility buffer and are summed at the end of the command buffer,
  before a reset or copy of the queries, or when the buffer runs short (MoltenVK's own checks). 18 lines in 4 files.

- 22 Dec. **The patch halves the mission's GPU time** (27 -> 12-19 ms a frame) with the same picture, but the benchmark's frame rate
  stays at 37 fps: the 100-300 ms spikes are neither GPU time nor the conditional-rendering waits (`KZ_COND=late` takes those from
  22,132 to 2,702 and the spikes stay). Next suspect: the CPU (8 threads; K2XPC gives 6 SPU workers from 8 threads on). Also: the
  benchmark's stretch of the opening level includes in-game cut scenes, which run at 30 fps by default; a scene of play is needed.
- 22 Dec. **(skill)** Building MoltenVK from source on an Intel Mac: `fetchDependencies --macos` 6.5 min, `make macos` 1.2 min
  (universal dylib). Ship it beside the executable with an ICD json that says `is_portability_driver`, and set `VK_DRIVER_FILES`
  from the program; `VK_LOADER_DEBUG=driver` shows which one the loader really took.
- 22 Dec. **The CPU is not the limit.** In the mission the game uses ~0.5-1 of 8 cores (`top`). A 5 s `sample` of the process: the
  engine's main thread spends ~83 % in `sys_timer_usleep` called from `sub_00048AE8`, which polls an RSX label (table at
  [0xFE1180 + 20], stride [+24]) until it reaches a value: the engine waiting for the GPU to catch up. With the conditional-rendering
  waits in place, the queue thread sits in `conditional()` -> `batch_wait()` -> `vkWaitForFences` 74 % of the time; without them
  (`KZ_COND=late`) it idles. SPU workers idle in `__ulock_wait2`.
- 22 Dec. `KZ_TIMELINE=<flip>` (it switches on per-job timing and slows the game, but keeps the order): labels went "held" at 0.8 ms
  and "late" at 90.5 ms, behind **one GPU batch of 69 ms** (`gpu batch` events); the batches around it took 1-3 ms. The averages
  (12-19 ms of GPU a frame) hid it.
- 22 Dec. **(skill)** **Averages hide the frames that matter.** `KZ_GPU_PASSES` now also prints each pass's longest time. The
  game's own passes stay under 5 ms at their longest; **K2XPC's conversions of the two 2x multisampled colour targets** to
  readable textures (`convert()` with `ms_to_texel.frag`, gpu/surface.cpp) average 0.15-1 ms but reach **80-140 ms**, as do the
  copy groups before them. A Metal System Trace agrees: single render encoders of 44 and 117 ms. Converting the whole surface
  instead of the changed part (`KZ_PART_CONVERT=0`) changes nothing; the renderer never makes the GPU wait on the CPU.
- 22 Dec. **The slow passes, narrowed down.** A Metal System Trace with the patched MoltenVK sorts render encoders into two classes:
  ~1.2 ms (most), and a near-constant **~40 ms** (82 in 5 s, up to 117 ms), reported on other hardware channels ("ComputeUQ5",
  "Channel 7") than the graphics one. The unpatched MoltenVK has them too (p95 56 ms, longest 100 ms). Ruled out, each measured:
  the CPU (~1 of 8 cores used); GPU power management (`ioreg` IOAccelerator `PerformanceStatistics`: core clock 2,650 MHz, its
  maximum, at ~16 % utilisation); MoltenVK's barrier fences (`MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=0`: no change); my MoltenVK
  patch (the same with Homebrew's); partial conversions (`KZ_PART_CONVERT=0`); App Nap and timer coalescing (kz2 now declares a
  latency-critical activity, `runtime/src/mac/activity.mm`: no change). MoltenVK's synchronous submission
  (`MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1`) makes every frame ~300-400 ms, with either MoltenVK: something costs a fixed delay per
  command buffer.
- 22 Dec. **(skill)** Polling the GPU driver's statistics (`ioreg -c IOAccelerator`) twice a second slowed the game from ~37 to 4.6
  fps: read them sparingly, or not during a timing run.
- 22 Dec. The benchmark stretch of the user's save is the scripted opening on the cruiser, with in-game cut scenes (30 fps by
  default) whose timing varies: the same settings gave 16.5 and 37 fps. Timing needs a scene of play from a later checkpoint.
- 22 Dec. **The beach (Corinth Sands), a repeatable scene of play: 7.3-8.5 fps**, against ~37 on the cruiser. The benchmark
  (`tools/macos/bench.py`) now starts from a checkpoint with or without a scene. Per frame (`KZ_SLOW=0.01`, which now also counts
  indices, vertex ranges and vertex bytes): ~1,500 draws, ~47 passes, ~17 batches, **GPU 123 ms**, of which the CPU waits 116 ms on
  the GPU. Frames of ~930 draws take 19 ms of GPU, frames of ~1,670 take 222 ms: the cost grows far faster than the work.
  The user saw the same on the cruiser: looking out of the window (sky, few objects) runs above 60 fps, looking back inside 10-20.
- 22 Dec. **(skill)** **Test what the slow GPU time scales with, by taking things away.** Measured at the beach:
  | run | fps | GPU ms a frame | |
  |---|---|---|---|
  | as is (2560x1440) | 7.3-8.5 | 109-123 | |
  | 1280x720 | 8.2 | 149 | **not pixels**: resolution changes nothing |
  | MSAA off (`KZ_MSAA=1`) | 3.4 | 292 | worse: 80 passes a frame instead of 47 |
  | no shadow-map draws (`KZ_SKIP_DRAWS=2048x2048c0,512x512c0`) | 14.2 | 69 | batches 17 -> 12.8 |
  | no G-buffer draws (`KZ_SKIP_DRAWS=2560x1440c4`) | 12.5 | 71 | batches 17 -> 12.8 |
  | no lighting draws (`KZ_SKIP_DRAWS=2560x1440c1`) | 8.5 | 122 | 15 fewer passes, no change |
  | no occlusion queries on the GPU (`KZ_NO_QUERY=1`, all counts "visible") | 6.7 | 148 | not the queries |

  Also ruled out: vertex load (~1.5 million indices a frame, largest draw 13,000: ordinary), video memory (`ioreg`
  `PerformanceStatistics`: 2.3 GB of 8 free throughout, `vramEvictionWaitTime` 0, nothing paged in or out). A Metal System Trace
  (`tools/macos/metal_intervals.py` sums one by encoder) shows single render encoders, and even texture-upload blits
  (`vkCmdCopyBufferToImage`), "active" for **~23, ~41-45 or ~112-116 ms**, back to back; a texture upload cannot take 41 ms of work.
  Taking away the draw-heavy passes (shadows, G-buffer) helps, the pixel-heavy one (lighting) does not; the GPU time follows the
  number of submissions and their dependencies rather than any one kind of work. Not settled: what the encoders wait for inside
  the GPU. Candidates: Metal's automatic hazard tracking between encoders on different hardware channels (MoltenVK's resources are
  tracked, and the whole ring is one buffer that copies write and every draw reads), or a fixed cost per command buffer (see
  `MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1` above). The Instruments shader profiler records nothing on this AMD GPU.
- 23 Dec. **Three more ideas for the beach's GPU time, each measured in interleaved runs, none of them it:**
  - **Splitting the ring.** Two rings in graphics memory taken in turn by batch, so a batch's copy never writes a buffer the previous
    batch's draws still read: 6.6 and 7.4 fps, against 7.4 and 7.2 with one. Taken out again.
  - **Metal's hazard tracking.** Buffer memory created untracked (a test switch in MoltenVK's `MVKDeviceMemory::getMTLResourceOptions`,
    MoltenVK's own barrier fences ordering the work instead): 5.8 and 2.9 fps, against 7.7 tracked. Not kept.
  - **Exact vertex arithmetic.** **(skill)** SPIRV-Cross writes every `NoContraction` add and multiply in Metal as a call to a
    `[[clang::optnone]]` helper (`spvFAdd`, `spvFMul`); a position marked `Invariant` already makes MoltenVK compile with
    `preserveInvariance`. Without the marks (`KZ_VP_EXACT=0`, gpu/shader_vp.cpp, new pipelines compiled): 7.2, 3.2, 7.9 fps, against
    7.3. Not the cost here, but worth knowing on any port that marks vertex maths exact.

  With the CPU's waits for conditional rendering gone (`KZ_COND=late`: 0.2 waits a frame instead of 13) a frame still takes ~145 ms of
  GPU time: the GPU really is busy, not idle between round trips. Some runs fall into a mode of flat 260-350 ms frames (about 17-20
  batches of ~15 ms each), whatever the setting: the same as with `MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1`.
- 23 Dec. **(skill)** **The cause, found with a Metal GPU capture: unaligned buffer copies. The beach went from 7.5 to 53.6 fps.**
  Xcode's profile of one beach frame (322.8 ms on replay) put **39.8 % in a single `vkCmdCopyBuffer`** that MoltenVK had turned
  into its `cmdCopyBufferBytes` compute kernel, **dispatched as one threadgroup of one thread**. MoltenVK 1.4.2 does this whenever a
  region's source offset, destination offset or size is not a multiple of `mtlCopyBufferAlignment` (4 on this GPU;
  `MVKCmdCopyBuffer::encode`, Commands/MVKCmdTransfer.mm); otherwise it uses a blit. The per-batch copies of the ring and of the
  vertex ring (whose pieces start at the guest address's byte phase on purpose) were nearly never whole words, so ~33 MB a frame
  went through one GPU thread. Everything measured before fits: the cost followed the vertex data and the number of batches,
  not pixels; the other encoders were "active" while waiting for it; texture uploads waited 41 ms behind it. The copies are now
  widened to whole words (`words()`, gpu/vk.cpp, macOS). Beach, two runs: **53.6 and 53.5 fps** (median 18 ms, 95th percentile
  24-25 ms), GPU **14 ms a frame instead of ~123**; the picture unchanged. What is left: the CPU waits ~10 ms a frame for the GPU
  (11 waits). **Lesson for any MoltenVK port: keep every `vkCmdCopyBuffer` region 4-byte aligned, or check for
  `cmdCopyBufferBytes` in a capture.** An hour of a GPU capture would have saved two days of measuring around it.
- 23 Dec. **The CPU's waits: conditional rendering, now mostly gone.** `KZ_WAIT_LOG=1` (gpu/vk.cpp) sums the front end's waits for the
  GPU by the function and line that waited, every 5 s. At the beach nearly all of it is `conditional` (state.cpp): 500-900 waits in
  5 s, **2.0-2.6 s of every 5**; nothing else matters (one surface copy, the two-frames-ahead limit). The engine draws some things
  only if a pixel count says they are visible, and the exact count needs the GPU to finish the batch. `KZ_COND=check` compares the
  count already in the report (last frame's, the engine reuses the slot) with the exact one: out of ~600 tests in 5 s it would hide
  0-3 visible things for a frame and draw 4-32 hidden ones. So the new macOS default (`KZ_COND=sure`) draws at once when the old count
  says visible, and waits for the exact count only when it says hidden: nothing visible is ever left out. Beach, runs interleaved
  in one session: waiting every time (`KZ_COND=wait`, the old way) 49.2, 48.0, 33.5, 49.8, 44.4 fps (~45); `sure` 55.1, 45.5, 61.0, 58.9,
  50.6, 42.5, 54.6 (~53); `late` (the old count alone, which can hide a visible thing for a frame) 59.7, 64.0, 53.6, 51.2, 63.2,
  57.6 (~58); the GPU deciding by itself (`KZ_COND=gpu`) 52.7, 49.7. The scene varies (enemies, explosions), and the first run
  after a build is often the slowest: compare several interleaved runs, never one.
- 23 Dec. **Rebased onto upstream 1.0.7** (from 1.0.4; backup `backup/macos-intel-pre-1.0.7`). 22 commits, **3 conflicts, all where
  upstream and we edited the same line**: kbm.cpp (aim assist next to the SDL input), port_settings.cpp (MSAA OFF in the row where macOS
  starts windowed), gpu/state.cpp (the pixel-count readback where `KZ_NO_QUERY` sits). Checked first on a throwaway worktree, then the
  files changed against the old base and against the new one compared (the same 58 files, the same line counts). What 1.0.5-1.0.7
  added that macOS needed: **gpu/trophies.cpp** (pop-up and icons through Direct2D, DirectWrite and WIC) now draws through
  `runtime/src/mac/canvas` (new: `Canvas::image`, `upper`, `png_bgra` through ImageIO; a name too long for one line is cut off, where
  Windows wraps it); **ps3pad.cpp** (the PS3 controller's WinUSB driver, set up as administrator) joins the Windows-only files, SDL reads
  the controller here; **the map packs' three helpers** (`pack_check`, `packs_id`, `packs_prepared`) are copied into `mac/stand_ins.cpp`,
  because game_build.cpp starts processes the Windows way. A new hook in `tools/ppurecomp/hooks.txt` means the game code is converted
  again (9 s) and compiled (~4 min); the shader translator's version went to 3, so the first start compiles every pipeline again
  (~1 min here). Beach afterwards: 50.2 (first start), then **54.1, 56.8, 56.0 fps** (before: ~53). The game-free tests pass.
- 23 Dec. **(skill)** **A Metal GPU capture of one chosen frame, without Xcode running the game:** `KZ_GPU_CAPTURE=SECONDS,FILE.gputrace`
  (or `KZ_GPU_CAPTURE_GO=PATH`: the first flip after that file appears; `tools/macos/bench.py` with `CAPTURE=FILE` touches it while
  turning at the beach). `runtime/src/mac/gpu_capture.mm` captures the whole `MTLDevice` from one flip to the next, after waiting
  for that frame's batches (the recorder thread submits late). Learned on the way: Metal captures outside Xcode only with
  `METAL_CAPTURE_ENABLED=1` in the environment before Metal starts (app.cpp sets it); under the capture layer MoltenVK rebuilds
  every cached pipeline from source, so the start takes ~5 minutes (`INTRO_WAIT=1200`); one beach frame is 2.5 GB (19 batches,
  48 passes); MoltenVK's encoders are all named alike, so with the switch set the renderer turns on `VK_EXT_debug_utils` and names
  each render pass ("batch N pass M: colour target, depth, size, colour targets") and each copy or conversion (the C++ function
  and line that recorded it): they show as debug groups in Xcode.
