// Shared by the runtime and the game code. The game code is built on the player's PC by the launcher (K2XPC), with clang's own
// headers only (no C or C++ library; -D__MM_MALLOC_H keeps out the one clang header that wants one): these headers use compiler
// built-ins instead of <cmath>, <bit> or <atomic>. The build stays hosted, so that clang treats _setjmp as the library's (it passes
// the frame Microsoft's longjmp unwinds to, and knows the call returns twice); -ffreestanding would lose that.
//   KZ_RUNTIME   the runtime (the exe, and the test programs)
//   KZ_GAME_DLL  the game module, a DLL without a C library that calls into the exe
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <immintrin.h>

#if defined(__APPLE__)
// macOS (docs/MACOS.md): clang without Microsoft extensions. The Microsoft keywords these headers and the generated code use are
// mapped to their clang forms. The game module is a dylib that the exe loads; its calls into the exe are resolved when it is loaded,
// so nothing is imported or exported by name here: everything keeps default visibility.
#define __forceinline inline __attribute__((always_inline))
#define __declspec(x) KZ_DECLSPEC_##x
#define KZ_DECLSPEC_noinline __attribute__((noinline))
#define KZ_DECLSPEC_dllimport
#define KZ_DECLSPEC_dllexport __attribute__((visibility("default")))
#define __vectorcall
#define __cdecl
#define __stdcall
#endif

// The runtime's functions the game code calls: exported by the exe, imported by the game module
#if defined(KZ_GAME_DLL)
#define KZ_RT __declspec(dllimport)
#elif defined(KZ_RUNTIME)
#define KZ_RT __declspec(dllexport)
#else
#define KZ_RT
#endif

#if __has_include(<setjmp.h>)
#include <setjmp.h>
#else
// The layout and call of the Microsoft x64 C library's (16 blocks of 16 bytes); clang passes the frame itself, as for its own header.
struct alignas(16) KzJumpBlock { unsigned long long part[2]; };
typedef KzJumpBlock jmp_buf[16];
extern "C" int __cdecl _setjmp(jmp_buf);
#endif
