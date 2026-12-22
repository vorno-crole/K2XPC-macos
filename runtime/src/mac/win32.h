// macOS only (docs/MACOS.md, "How the runtime is ported"). A stand-in for the part of <windows.h> the runtime uses, so that the
// Windows code builds unchanged where the meaning carries over: types, time, locks, waiting on addresses, threads, events, timers,
// files, memory, fibers and vectored exception handlers. runtime/src/mac/include/windows.h (and the other Windows header names)
// lead here; that folder is on the include path of macOS builds only.
//
// Rules: a function here does what the Windows one does for the arguments the runtime passes. Anything else fails loudly
// (kz_win32_unsupported), never quietly. wchar_t is 32 bits on macOS: wide strings are UTF-32 here and are turned into UTF-8 for
// the system. std::filesystem::path::c_str() is a char string on macOS, so the path functions take both kinds.
#pragma once
#if !defined(__APPLE__)
#error "runtime/src/mac is for macOS builds only"
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <pthread.h>
#include <setjmp.h>
#include <immintrin.h>
#include <string>

// ---- calling conventions and keywords (see also kz/base.h)
#ifndef __stdcall
#define __stdcall
#endif
#ifndef __cdecl
#define __cdecl
#endif
#define WINAPI
#define CALLBACK
#define APIENTRY
#define VOID void

// ---- types. DWORD, LONG and ULONG are 32 bits as on Windows (LLP64); code that relies on that keeps working.
typedef int BOOL;
typedef unsigned char BYTE, UCHAR, *PUCHAR;
typedef unsigned char UINT8;
typedef uint16_t WORD, USHORT;
typedef int16_t SHORT;
typedef uint32_t DWORD, ULONG, UINT, UINT32;
typedef int32_t LONG, INT;
typedef int64_t LONGLONG, LONG64, INT_PTR, LONG_PTR;
typedef uint64_t ULONGLONG, DWORD64, ULONG64, DWORD_PTR, ULONG_PTR, UINT_PTR, SIZE_T;
typedef void* HANDLE;
typedef void* HMODULE;
typedef void* HINSTANCE;
typedef void* PVOID;
typedef void* LPVOID;
typedef const void* LPCVOID;
typedef DWORD* LPDWORD;
typedef char* LPSTR;
typedef const char* LPCSTR;
typedef wchar_t WCHAR;
typedef wchar_t* LPWSTR, *PWSTR;
typedef const wchar_t* LPCWSTR;
typedef LONG HRESULT;
typedef WORD LANGID;
typedef union _LARGE_INTEGER { struct { DWORD LowPart; LONG HighPart; }; struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef union _ULARGE_INTEGER { struct { DWORD LowPart; DWORD HighPart; }; struct { DWORD LowPart; DWORD HighPart; } u; ULONGLONG QuadPart; } ULARGE_INTEGER;
typedef struct _FILETIME { DWORD dwLowDateTime, dwHighDateTime; } FILETIME, *LPFILETIME;
typedef struct _SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME, *LPSYSTEMTIME;
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; void* lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES;
typedef struct _OVERLAPPED OVERLAPPED;

#define TRUE 1
#define FALSE 0
#define INFINITE 0xFFFFFFFFu
#define MAX_PATH 260
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xFFFFFFFFu
#define S_OK ((HRESULT)0)
#define SUCCEEDED(h) ((HRESULT)(h) >= 0)
#define FAILED(h) ((HRESULT)(h) < 0)
#define LOWORD(l) ((WORD)((DWORD_PTR)(l) & 0xFFFF))
#define HIWORD(l) ((WORD)(((DWORD_PTR)(l) >> 16) & 0xFFFF))

// ---- errors. GetLastError holds the Windows code the call set; the macOS errno it came from is translated (kz_win32_error).
#define ERROR_SUCCESS 0u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_PATH_NOT_FOUND 3u
#define ERROR_TOO_MANY_OPEN_FILES 4u
#define ERROR_ACCESS_DENIED 5u
#define ERROR_INVALID_HANDLE 6u
#define ERROR_NOT_ENOUGH_MEMORY 8u
#define ERROR_OUTOFMEMORY 14u
#define ERROR_NOT_READY 21u
#define ERROR_SHARING_VIOLATION 32u
#define ERROR_LOCK_VIOLATION 33u
#define ERROR_HANDLE_EOF 38u
#define ERROR_NOT_SUPPORTED 50u
#define ERROR_FILE_EXISTS 80u
#define ERROR_INVALID_PARAMETER 87u
#define ERROR_DISK_FULL 112u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_INVALID_NAME 123u
#define ERROR_DIR_NOT_EMPTY 145u
#define ERROR_ALREADY_EXISTS 183u
#define ERROR_FILENAME_EXCED_RANGE 206u
#define ERROR_OPERATION_ABORTED 995u
#define ERROR_IO_PENDING 997u
#define ERROR_NOACCESS 998u
#define ERROR_TIMEOUT 1460u
DWORD GetLastError();
void SetLastError(DWORD e);
DWORD kz_win32_error(int posix_errno); // errno -> ERROR_*
[[noreturn]] void kz_win32_unsupported(const char* what);

// ---- time
BOOL QueryPerformanceCounter(LARGE_INTEGER* c);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f);
ULONGLONG GetTickCount64();
inline DWORD GetTickCount() { return (DWORD)GetTickCount64(); }
void Sleep(DWORD ms);
inline BOOL SwitchToThread() { sched_yield(); return TRUE; }
#define YieldProcessor() _mm_pause()
inline UINT timeBeginPeriod(UINT) { return 0; } // macOS timers are precise already
inline UINT timeEndPeriod(UINT) { return 0; }
void GetSystemTimePreciseAsFileTime(FILETIME* f);
void GetSystemTimeAsFileTime(FILETIME* f);
void GetLocalTime(SYSTEMTIME* t);
void GetSystemTime(SYSTEMTIME* t);
BOOL FileTimeToSystemTime(const FILETIME* f, SYSTEMTIME* t);
BOOL SystemTimeToFileTime(const SYSTEMTIME* t, FILETIME* f);
typedef struct _TIME_ZONE_INFORMATION { LONG Bias; WCHAR StandardName[32]; SYSTEMTIME StandardDate; LONG StandardBias; WCHAR DaylightName[32]; SYSTEMTIME DaylightDate; LONG DaylightBias; } TIME_ZONE_INFORMATION;
#define TIME_ZONE_ID_UNKNOWN 0u
#define TIME_ZONE_ID_STANDARD 1u
#define TIME_ZONE_ID_DAYLIGHT 2u
DWORD GetTimeZoneInformation(TIME_ZONE_INFORMATION* z);
BOOL SystemTimeToTzSpecificLocalTime(const TIME_ZONE_INFORMATION* z, const SYSTEMTIME* utc, SYSTEMTIME* local);

// ---- handles: threads, events, waitable timers, files. One table of kernel objects; CloseHandle releases.
BOOL CloseHandle(HANDLE h);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
HANDLE CreateEventW(SECURITY_ATTRIBUTES*, BOOL manual_reset, BOOL initial, LPCWSTR name);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
#define CREATE_WAITABLE_TIMER_MANUAL_RESET 0x1u
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2u
#define TIMER_ALL_ACCESS 0x1F0003u
typedef void (*PTIMERAPCROUTINE)(void*, DWORD, DWORD);
HANDLE CreateWaitableTimerExW(SECURITY_ATTRIBUTES*, LPCWSTR name, DWORD flags, DWORD access);
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE, void*, BOOL resume);
inline HANDLE CreateWaitableTimerW(SECURITY_ATTRIBUTES* sa, BOOL manual_reset, LPCWSTR name) { return CreateWaitableTimerExW(sa, name, manual_reset ? CREATE_WAITABLE_TIMER_MANUAL_RESET : 0, TIMER_ALL_ACCESS); }

// ---- threads
#define STACK_SIZE_PARAM_IS_A_RESERVATION 0x10000u
uintptr_t _beginthreadex(void* security, unsigned stack, unsigned (*start)(void*), void* arg, unsigned flags, unsigned* id);
[[noreturn]] void _endthreadex(unsigned code);
#define GetCurrentThread() ((HANDLE)(intptr_t)-2)
#define GetCurrentProcess() ((HANDLE)(intptr_t)-1)
DWORD GetCurrentThreadId();
inline DWORD GetCurrentProcessId() { return (DWORD)getpid(); }
DWORD GetCurrentProcessorNumber();
#define THREAD_PRIORITY_IDLE (-15)
#define THREAD_PRIORITY_LOWEST (-2)
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_ABOVE_NORMAL 1
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15
BOOL SetThreadPriority(HANDLE thread, int priority); // the current thread only: macOS sets quality of service for itself
HRESULT SetThreadDescription(HANDLE thread, LPCWSTR name);
inline BOOL SetThreadStackGuarantee(ULONG*) { return TRUE; } // the fault handler runs on its own signal stack (win32.cpp)
#define THREAD_POWER_THROTTLING_CURRENT_VERSION 1u
#define THREAD_POWER_THROTTLING_EXECUTION_SPEED 0x1u
typedef struct _THREAD_POWER_THROTTLING_STATE { ULONG Version, ControlMask, StateMask; } THREAD_POWER_THROTTLING_STATE;
enum THREAD_INFORMATION_CLASS { ThreadMemoryPriority, ThreadAbsoluteCpuPriority, ThreadDynamicCodePolicy, ThreadPowerThrottling };
inline BOOL SetThreadInformation(HANDLE, THREAD_INFORMATION_CLASS, void*, DWORD) { return TRUE; } // no such control on macOS
[[noreturn]] BOOL TerminateProcess(HANDLE process, UINT code);
[[noreturn]] void ExitProcess(UINT code);
void FlushProcessWriteBuffers();
BOOL GetProcessAffinityMask(HANDLE process, DWORD_PTR* process_mask, DWORD_PTR* system_mask);
BOOL SetProcessAffinityMask(HANDLE process, DWORD_PTR mask);

// ---- locks and waiting
typedef struct { pthread_mutex_t m; } SRWLOCK, *PSRWLOCK; // used exclusively only (gpu/watch.cpp); a mutex keeps SleepConditionVariableSRW simple
#define SRWLOCK_INIT { PTHREAD_MUTEX_INITIALIZER }
inline void AcquireSRWLockExclusive(SRWLOCK* l) { pthread_mutex_lock(&l->m); }
inline void ReleaseSRWLockExclusive(SRWLOCK* l) { pthread_mutex_unlock(&l->m); }
typedef struct { pthread_cond_t c; } CONDITION_VARIABLE, *PCONDITION_VARIABLE;
#define CONDITION_VARIABLE_INIT { PTHREAD_COND_INITIALIZER }
BOOL SleepConditionVariableSRW(CONDITION_VARIABLE* cv, SRWLOCK* l, DWORD ms, ULONG flags);
inline void WakeAllConditionVariable(CONDITION_VARIABLE* cv) { pthread_cond_broadcast(&cv->c); }
inline void WakeConditionVariable(CONDITION_VARIABLE* cv) { pthread_cond_signal(&cv->c); }
BOOL WaitOnAddress(volatile void* address, void* compare, SIZE_T size, DWORD ms); // os_sync_wait_on_address (macOS 14.4)
void WakeByAddressSingle(void* address);
void WakeByAddressAll(void* address);

// ---- intrinsics
inline unsigned char _InterlockedCompareExchange128(volatile LONG64* dest, LONG64 hi, LONG64 lo, LONG64* comparand) {
    const unsigned __int128 want = (unsigned __int128)(uint64_t)comparand[1] << 64 | (uint64_t)comparand[0], put = (unsigned __int128)(uint64_t)hi << 64 | (uint64_t)lo;
    const unsigned __int128 was = __sync_val_compare_and_swap((volatile unsigned __int128*)dest, want, put); // lock cmpxchg16b
    comparand[0] = (LONG64)(uint64_t)was; comparand[1] = (LONG64)(uint64_t)(was >> 64); return was == want;
}
inline LONG _InterlockedCompareExchange(volatile LONG* d, LONG x, LONG c) { return __sync_val_compare_and_swap(d, c, x); }

#include "msvc.h"
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value);
#define CP_ACP 0u
#define CP_UTF8 65001u
int MultiByteToWideChar(UINT cp, DWORD flags, const char* s, int n, wchar_t* out, int out_n);
int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t* s, int n, char* out, int out_n, const char* def, BOOL* used_def);

// ---- files: descriptors behind HANDLEs. Paths as char (std::filesystem on macOS) or wchar_t (literals).
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x1u
#define FILE_SHARE_WRITE 0x2u
#define FILE_SHARE_DELETE 0x4u
#define FILE_WRITE_ATTRIBUTES 0x100u
#define CREATE_NEW 1u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define TRUNCATE_EXISTING 5u
#define FILE_ATTRIBUTE_READONLY 0x1u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u
#define FILE_FLAG_OVERLAPPED 0x40000000u
#define FILE_BEGIN 0u
#define FILE_CURRENT 1u
#define FILE_END 2u
#define MOVEFILE_REPLACE_EXISTING 0x1u
#define MOVEFILE_WRITE_THROUGH 0x8u
typedef struct _WIN32_FILE_ATTRIBUTE_DATA { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow; } WIN32_FILE_ATTRIBUTE_DATA;
enum GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard };
HANDLE CreateFileW(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES*, DWORD disposition, DWORD flags, HANDLE templ);
HANDLE CreateFileW(const wchar_t* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES*, DWORD disposition, DWORD flags, HANDLE templ);
BOOL ReadFile(HANDLE h, void* b, DWORD n, DWORD* done, OVERLAPPED* o);
BOOL WriteFile(HANDLE h, const void* b, DWORD n, DWORD* done, OVERLAPPED* o);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, LARGE_INTEGER* now, DWORD method);
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* size);
BOOL FlushFileBuffers(HANDLE h);
BOOL SetEndOfFile(HANDLE h);
BOOL SetFileTime(HANDLE h, const FILETIME* created, const FILETIME* accessed, const FILETIME* written);
DWORD GetFileAttributesW(const char* path);
DWORD GetFileAttributesW(const wchar_t* path);
inline DWORD GetFileAttributesA(const char* path) { return GetFileAttributesW(path); }
BOOL GetFileAttributesExW(const char* path, GET_FILEEX_INFO_LEVELS, void* out);
BOOL GetFileAttributesExW(const wchar_t* path, GET_FILEEX_INFO_LEVELS, void* out);
BOOL CreateDirectoryW(const char* path, SECURITY_ATTRIBUTES*);
BOOL CreateDirectoryW(const wchar_t* path, SECURITY_ATTRIBUTES*);
BOOL RemoveDirectoryW(const char* path);
BOOL RemoveDirectoryW(const wchar_t* path);
BOOL DeleteFileW(const char* path);
BOOL DeleteFileW(const wchar_t* path);
BOOL MoveFileExW(const char* from, const char* to, DWORD flags);
BOOL MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD flags);
inline BOOL MoveFileExA(const char* from, const char* to, DWORD flags) { return MoveFileExW(from, to, flags); }
BOOL CopyFileW(const char* from, const char* to, BOOL fail_if_exists);
BOOL CopyFileW(const wchar_t* from, const wchar_t* to, BOOL fail_if_exists);
BOOL GetDiskFreeSpaceExW(const char* path, ULARGE_INTEGER* free_to_caller, ULARGE_INTEGER* total, ULARGE_INTEGER* free_total);
BOOL GetDiskFreeSpaceExW(const wchar_t* path, ULARGE_INTEGER* free_to_caller, ULARGE_INTEGER* total, ULARGE_INTEGER* free_total);
typedef struct _BY_HANDLE_FILE_INFORMATION { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD dwVolumeSerialNumber, nFileSizeHigh, nFileSizeLow, nNumberOfLinks, nFileIndexHigh, nFileIndexLow; } BY_HANDLE_FILE_INFORMATION;
BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION* i);

// ---- memory: reserve, commit, protect, query. Placeholders (VirtualAlloc2, MapViewOfFile3) have their own macOS code in runtime.cpp.
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_DECOMMIT 0x4000u
#define MEM_RELEASE 0x8000u
#define MEM_FREE 0x10000u
#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_EXECUTE_READ 0x20u
#define PAGE_EXECUTE_READWRITE 0x40u
#define PAGE_GUARD 0x100u
typedef struct _MEMORY_BASIC_INFORMATION { void* BaseAddress; void* AllocationBase; DWORD AllocationProtect; SIZE_T RegionSize; DWORD State, Protect, Type; } MEMORY_BASIC_INFORMATION;
void* VirtualAlloc(void* address, SIZE_T size, DWORD type, DWORD protect);
BOOL VirtualFree(void* address, SIZE_T size, DWORD type);
BOOL VirtualProtect(void* address, SIZE_T size, DWORD protect, DWORD* old);
SIZE_T VirtualQuery(const void* address, MEMORY_BASIC_INFORMATION* info, SIZE_T size);
typedef struct _MEMORYSTATUSEX { DWORD dwLength, dwMemoryLoad; ULONGLONG ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual; } MEMORYSTATUSEX;
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* m);

// ---- vectored exception handlers, on SIGSEGV and SIGBUS. Each faulting thread runs the handlers itself, as on Windows.
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_STACK_OVERFLOW 0xC00000FDu
#define EXCEPTION_CONTINUE_EXECUTION (-1)
#define EXCEPTION_CONTINUE_SEARCH 0
#define EXCEPTION_MAXIMUM_PARAMETERS 15
typedef struct _EXCEPTION_RECORD { DWORD ExceptionCode, ExceptionFlags; struct _EXCEPTION_RECORD* ExceptionRecord; void* ExceptionAddress; DWORD NumberParameters; ULONG_PTR ExceptionInformation[EXCEPTION_MAXIMUM_PARAMETERS]; } EXCEPTION_RECORD;
typedef struct _CONTEXT { DWORD ContextFlags; DWORD64 Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8, R9, R10, R11, R12, R13, R14, R15, Rip; } CONTEXT; // read-only copy: handlers here never change it
typedef struct _EXCEPTION_POINTERS { EXCEPTION_RECORD* ExceptionRecord; CONTEXT* ContextRecord; } EXCEPTION_POINTERS;
typedef LONG (*PVECTORED_EXCEPTION_HANDLER)(EXCEPTION_POINTERS*);
void* AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER handler);
void kz_win32_signal_stack(); // gives the calling thread a stack for the fault handler (threads made here and the main thread get one)

// ---- fibers (fiber.cpp, spurs.cpp): a context switch of our own that also carries MXCSR and the x87 control word, as
// FIBER_FLAG_FLOAT_SWITCH asks.
#define FIBER_FLAG_FLOAT_SWITCH 0x1u
typedef void (*LPFIBER_START_ROUTINE)(void*);
void* ConvertThreadToFiberEx(void* param, DWORD flags);
inline void* ConvertThreadToFiber(void* param) { return ConvertThreadToFiberEx(param, 0); }
BOOL ConvertFiberToThread();
void* CreateFiberEx(SIZE_T commit, SIZE_T reserve, DWORD flags, LPFIBER_START_ROUTINE start, void* param);
void DeleteFiber(void* fiber);
void SwitchToFiber(void* fiber);
void* GetCurrentFiber();
BOOL IsThreadAFiber();

// ---- console (sysutil.cpp: Ctrl+C or a closed terminal asks the game to quit; main.cpp)
#define CTRL_C_EVENT 0u
#define CTRL_BREAK_EVENT 1u
#define CTRL_CLOSE_EVENT 2u
typedef BOOL (*PHANDLER_ROUTINE)(DWORD);
BOOL SetConsoleCtrlHandler(PHANDLER_ROUTINE handler, BOOL add); // on SIGINT, SIGTERM and SIGHUP, run on a thread of its own as on Windows
inline DWORD GetConsoleProcessList(DWORD* ids, DWORD) { ids[0] = (DWORD)getpid(); return 2; } // "not alone": a terminal started us, keep it
inline HANDLE GetConsoleWindow() { return nullptr; }
#define SW_HIDE 0
#define SW_SHOW 5
inline BOOL ShowWindow(HANDLE, int) { return FALSE; }

// ---- modules
HMODULE GetModuleHandleW(LPCWSTR name); // nullptr: the program itself
DWORD GetModuleFileNameW(HMODULE module, wchar_t* out, DWORD n);
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x2u
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 0x4u
BOOL GetModuleHandleExW(DWORD flags, LPCWSTR address, HMODULE* module); // FROM_ADDRESS only: the image that holds the address
#define LOAD_WITH_ALTERED_SEARCH_PATH 0x8u
HMODULE LoadLibraryExW(const char* path, HANDLE, DWORD flags);
HMODULE LoadLibraryExW(const wchar_t* path, HANDLE, DWORD flags);
void* GetProcAddress(HMODULE module, const char* name);
LANGID GetUserDefaultUILanguage();
#define MAKELANGID(p, s) ((((WORD)(s)) << 10) | (WORD)(p))
#define PRIMARYLANGID(l) ((WORD)(l) & 0x3FF)
#define LANG_NEUTRAL 0x00
#define LANG_CHINESE 0x04
#define LANG_DANISH 0x06
#define LANG_GERMAN 0x07
#define LANG_ENGLISH 0x09
#define LANG_SPANISH 0x0A
#define LANG_FINNISH 0x0B
#define LANG_FRENCH 0x0C
#define LANG_ITALIAN 0x10
#define LANG_JAPANESE 0x11
#define LANG_KOREAN 0x12
#define LANG_DUTCH 0x13
#define LANG_NORWEGIAN 0x14
#define LANG_POLISH 0x15
#define LANG_PORTUGUESE 0x16
#define LANG_RUSSIAN 0x19
#define LANG_SWEDISH 0x1D

// ---- random numbers and hashes (sysutil.cpp, game_build.cpp)
typedef LONG NTSTATUS;
typedef void* BCRYPT_ALG_HANDLE;
typedef void* BCRYPT_HASH_HANDLE;
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x2u
#define BCRYPT_SHA256_ALGORITHM L"SHA256"
#define BCRYPT_MD5_ALGORITHM L"MD5"
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE, PUCHAR out, ULONG n, ULONG flags);
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE* alg, LPCWSTR id, LPCWSTR impl, ULONG flags);
NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE alg, ULONG flags);
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE alg, BCRYPT_HASH_HANDLE* h, PUCHAR obj, ULONG obj_n, PUCHAR secret, ULONG secret_n, ULONG flags);
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, PUCHAR in, ULONG n, ULONG flags);
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, PUCHAR out, ULONG n, ULONG flags);
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h);
