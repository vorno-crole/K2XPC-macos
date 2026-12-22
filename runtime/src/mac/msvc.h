// macOS only (docs/MACOS.md). The Microsoft C library names the runtime uses without including <windows.h>, and the standard
// headers Microsoft's compiler makes visible without being asked. Every runtime file gets this on macOS (-include in CMake), so
// upstream files need no change for it. Only C library names here: the Windows API is win32.h.
#pragma once
#if !defined(__APPLE__)
#error "runtime/src/mac is for macOS builds only"
#endif
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <immintrin.h>
#ifdef __cplusplus
#include <cstdlib>
#include <cstring>
#include <string>

inline int _stricmp(const char* a, const char* b) { return strcasecmp(a, b); }
inline int _strnicmp(const char* a, const char* b, size_t n) { return strncasecmp(a, b, n); }
inline int _wcsicmp(const wchar_t* a, const wchar_t* b) { return wcscasecmp(a, b); }
inline unsigned long long _wcstoui64(const wchar_t* s, wchar_t** e, int base) { return wcstoull(s, e, base); }
inline int _fseeki64(FILE* f, int64_t o, int w) { return fseeko(f, o, w); }
inline int64_t _ftelli64(FILE* f) { return ftello(f); }
inline int _fileno(FILE* f) { return fileno(f); }
inline int _chsize_s(int fd, int64_t size) { return ftruncate(fd, size) ? errno : 0; }
inline int _dup2(int a, int b) { return dup2(a, b); }
inline int _putenv_s(const char* name, const char* value) { return setenv(name, value, 1) ? errno : 0; }
inline int localtime_s(struct tm* out, const time_t* t) { return localtime_r(t, out) ? 0 : EINVAL; }
#define _SH_DENYNO 0x40
#define _SH_DENYWR 0x20
inline uint64_t _byteswap_uint64(uint64_t v) { return __builtin_bswap64(v); }
inline unsigned long _byteswap_ulong(unsigned long v) { return __builtin_bswap32((uint32_t)v); }
inline unsigned short _byteswap_ushort(unsigned short v) { return __builtin_bswap16(v); }
inline uint64_t _umul128(uint64_t a, uint64_t b, uint64_t* hi) { const unsigned __int128 p = (unsigned __int128)a * b; *hi = (uint64_t)(p >> 64); return (uint64_t)p; }
inline int64_t __popcnt64(uint64_t v) { return __builtin_popcountll(v); }
inline unsigned __popcnt(unsigned v) { return (unsigned)__builtin_popcount(v); }
inline FILE* _fsopen(const char* path, const char* mode, int) { return fopen(path, mode); } // no share modes on macOS
std::string kz_utf8(const wchar_t* s);            // UTF-32 -> UTF-8
std::wstring kz_wide(const char* s);              // UTF-8 -> UTF-32
FILE* _wfopen(const wchar_t* path, const wchar_t* mode);
FILE* _wfopen(const char* path, const wchar_t* mode);
FILE* _wfsopen(const wchar_t* path, const wchar_t* mode, int share);
FILE* _wfsopen(const char* path, const wchar_t* mode, int share);
const wchar_t* _wgetenv(const wchar_t* name);     // the value as UTF-32, kept until the variable changes
#endif
