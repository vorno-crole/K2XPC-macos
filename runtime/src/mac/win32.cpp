// macOS only: the implementation of win32.h. See that file for the rules.
#include "win32.h"
#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <atomic>
#include <condition_variable>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
extern "C" {
#include <mach/thread_state.h> // declared without extern "C" in the SDK
}
#include <mutex>
#include <os/os_sync_wait_on_address.h>
#include <pthread/qos.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <thread>
#include <vector>

[[noreturn]] void kz_win32_unsupported(const char* what) {
    fprintf(stderr, "FATAL: %s is not available on macOS (runtime/src/mac/win32.cpp)\n", what); fflush(stderr); abort();
}

// ---- errors
static thread_local DWORD tl_error;
DWORD GetLastError() { return tl_error; }
void SetLastError(DWORD e) { tl_error = e; }
DWORD kz_win32_error(int e) {
    switch (e) {
    case 0: return ERROR_SUCCESS;
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EISDIR: case EROFS: return ERROR_ACCESS_DENIED;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case ENOSPC: case EDQUOT: return ERROR_DISK_FULL;
    case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case ENAMETOOLONG: return ERROR_FILENAME_EXCED_RANGE;
    case EBADF: return ERROR_INVALID_HANDLE;
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    case EMFILE: case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
    case EBUSY: case ETXTBSY: return ERROR_SHARING_VIOLATION;
    case ETIMEDOUT: return ERROR_TIMEOUT;
    case ENOTSUP: return ERROR_NOT_SUPPORTED;
    default: return 0x20000000u | (DWORD)e; // the customer bit: a macOS error with no Windows twin, visible as such in logs
    }
}
static BOOL fail_errno() { tl_error = kz_win32_error(errno); return FALSE; }

// ---- strings
std::string kz_utf8(const wchar_t* s) {
    std::string o; if (!s) return o;
    for (; *s; s++) {
        uint32_t c = (uint32_t)*s; if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
        else { o += (char)(0xF0 | c >> 18); o += (char)(0x80 | (c >> 12 & 63)); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
    }
    return o;
}
static std::wstring wide_n(const char* s, size_t n) {
    std::wstring o; const unsigned char* p = (const unsigned char*)s, *e = p + n;
    while (p < e) {
        uint32_t c = *p++; int more = c < 0x80 ? 0 : c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
        if (more < 0) { o += (wchar_t)0xFFFD; continue; }
        if (more) c &= 0x3F >> more;
        for (int i = 0; i < more; i++) { if (p >= e || (*p & 0xC0) != 0x80) { c = 0xFFFD; break; } c = c << 6 | (*p++ & 63); }
        o += (wchar_t)c;
    }
    return o;
}
std::wstring kz_wide(const char* s) { return s ? wide_n(s, strlen(s)) : std::wstring(); }
int MultiByteToWideChar(UINT cp, DWORD, const char* s, int n, wchar_t* out, int out_n) {
    if (cp != CP_UTF8 && cp != CP_ACP) kz_win32_unsupported("MultiByteToWideChar with a code page other than UTF-8");
    const size_t len = n < 0 ? strlen(s) + 1 : (size_t)n; const std::wstring w = wide_n(s, len);
    if (!out_n) return (int)w.size();
    if ((int)w.size() > out_n) { tl_error = ERROR_INSUFFICIENT_BUFFER; return 0; }
    memcpy(out, w.data(), w.size() * sizeof(wchar_t)); return (int)w.size();
}
int WideCharToMultiByte(UINT cp, DWORD, const wchar_t* s, int n, char* out, int out_n, const char*, BOOL* used_def) {
    if (cp != CP_UTF8 && cp != CP_ACP) kz_win32_unsupported("WideCharToMultiByte with a code page other than UTF-8");
    const std::wstring w = n < 0 ? std::wstring(s, wcslen(s) + 1) : std::wstring(s, (size_t)n);
    std::string u; for (size_t i = 0; i < w.size(); i++) { if (w[i]) { wchar_t one[2] = { w[i], 0 }; u += kz_utf8(one); } else u += '\0'; }
    if (used_def) *used_def = FALSE;
    if (!out_n) return (int)u.size();
    if ((int)u.size() > out_n) { tl_error = ERROR_INSUFFICIENT_BUFFER; return 0; }
    memcpy(out, u.data(), u.size()); return (int)u.size();
}
FILE* _wfopen(const char* path, const wchar_t* mode) { FILE* f = fopen(path, kz_utf8(mode).c_str()); if (!f) tl_error = kz_win32_error(errno); return f; }
FILE* _wfopen(const wchar_t* path, const wchar_t* mode) { return _wfopen(kz_utf8(path).c_str(), mode); }
FILE* _wfsopen(const char* path, const wchar_t* mode, int) { return _wfopen(path, mode); } // no share modes on macOS
FILE* _wfsopen(const wchar_t* path, const wchar_t* mode, int) { return _wfopen(path, mode); }
static std::mutex env_lock; static std::map<std::string, std::wstring> env_wide;
const wchar_t* _wgetenv(const wchar_t* name) {
    const std::string n = kz_utf8(name); const char* v = getenv(n.c_str()); if (!v) return nullptr;
    std::lock_guard g(env_lock); std::wstring& w = env_wide[n]; const std::wstring now = kz_wide(v); if (w != now) w = now; return w.c_str();
}
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value) {
    const std::string n = kz_utf8(name); return (value ? setenv(n.c_str(), kz_utf8(value).c_str(), 1) : unsetenv(n.c_str())) ? fail_errno() : TRUE;
}

// ---- time. mach_absolute_time counts nanoseconds on Intel Macs; the time base is applied anyway.
static mach_timebase_info_data_t timebase() { static const mach_timebase_info_data_t t = [] { mach_timebase_info_data_t i; mach_timebase_info(&i); return i; }(); return t; }
static uint64_t now_ns() { const auto t = timebase(); return (uint64_t)((unsigned __int128)mach_absolute_time() * t.numer / t.denom); }
static uint64_t ns_to_abs(uint64_t ns) { const auto t = timebase(); return (uint64_t)((unsigned __int128)ns * t.denom / t.numer); }
BOOL QueryPerformanceCounter(LARGE_INTEGER* c) { c->QuadPart = (LONGLONG)now_ns(); return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) { f->QuadPart = 1000000000; return TRUE; }
ULONGLONG GetTickCount64() { return now_ns() / 1000000; }
void Sleep(DWORD ms) {
    if (!ms) { sched_yield(); return; }
    if (ms == INFINITE) for (;;) pause();
    timespec t{ (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 }; while (nanosleep(&t, &t) && errno == EINTR) {}
}
static constexpr uint64_t kEpochDiff = 11644473600ull; // seconds from 1601 to 1970
static FILETIME to_filetime(uint64_t v) { return FILETIME{ (DWORD)v, (DWORD)(v >> 32) }; }
static uint64_t from_filetime(const FILETIME& f) { return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime; }
static uint64_t filetime_of(const timespec& t) { return ((uint64_t)t.tv_sec + kEpochDiff) * 10000000ull + (uint64_t)t.tv_nsec / 100; }
void GetSystemTimePreciseAsFileTime(FILETIME* f) { timespec t; clock_gettime(CLOCK_REALTIME, &t); *f = to_filetime(filetime_of(t)); }
void GetSystemTimeAsFileTime(FILETIME* f) { GetSystemTimePreciseAsFileTime(f); }
static void to_systemtime(const tm& t, int ms, SYSTEMTIME* s) {
    s->wYear = (WORD)(t.tm_year + 1900); s->wMonth = (WORD)(t.tm_mon + 1); s->wDayOfWeek = (WORD)t.tm_wday; s->wDay = (WORD)t.tm_mday;
    s->wHour = (WORD)t.tm_hour; s->wMinute = (WORD)t.tm_min; s->wSecond = (WORD)t.tm_sec; s->wMilliseconds = (WORD)ms;
}
void GetLocalTime(SYSTEMTIME* s) { timespec t; clock_gettime(CLOCK_REALTIME, &t); tm x; localtime_r(&t.tv_sec, &x); to_systemtime(x, (int)(t.tv_nsec / 1000000), s); }
void GetSystemTime(SYSTEMTIME* s) { timespec t; clock_gettime(CLOCK_REALTIME, &t); tm x; gmtime_r(&t.tv_sec, &x); to_systemtime(x, (int)(t.tv_nsec / 1000000), s); }
BOOL FileTimeToSystemTime(const FILETIME* f, SYSTEMTIME* s) {
    const uint64_t v = from_filetime(*f); const int64_t sec = (int64_t)(v / 10000000ull) - (int64_t)kEpochDiff; const time_t tt = (time_t)sec; tm x;
    if (!gmtime_r(&tt, &x)) return fail_errno(); to_systemtime(x, (int)(v % 10000000ull / 10000), s); return TRUE;
}
BOOL SystemTimeToFileTime(const SYSTEMTIME* s, FILETIME* f) {
    tm x{}; x.tm_year = s->wYear - 1900; x.tm_mon = s->wMonth - 1; x.tm_mday = s->wDay; x.tm_hour = s->wHour; x.tm_min = s->wMinute; x.tm_sec = s->wSecond;
    const time_t t = timegm(&x); *f = to_filetime(((uint64_t)t + kEpochDiff) * 10000000ull + (uint64_t)s->wMilliseconds * 10000); return TRUE;
}
DWORD GetTimeZoneInformation(TIME_ZONE_INFORMATION* z) {
    memset(z, 0, sizeof *z); const time_t now = time(nullptr); tm x; localtime_r(&now, &x);
    const long dst = x.tm_isdst > 0 ? 3600 : 0; z->Bias = (LONG)(-(x.tm_gmtoff - dst) / 60); z->DaylightBias = -60;
    const std::wstring sn = kz_wide(tzname[0]), dn = kz_wide(tzname[1]); wcsncpy(z->StandardName, sn.c_str(), 31); wcsncpy(z->DaylightName, dn.c_str(), 31);
    return x.tm_isdst > 0 ? TIME_ZONE_ID_DAYLIGHT : TIME_ZONE_ID_STANDARD;
}
BOOL SystemTimeToTzSpecificLocalTime(const TIME_ZONE_INFORMATION*, const SYSTEMTIME* utc, SYSTEMTIME* local) { // the system's zone, which is what the runtime asks for
    tm x{}; x.tm_year = utc->wYear - 1900; x.tm_mon = utc->wMonth - 1; x.tm_mday = utc->wDay; x.tm_hour = utc->wHour; x.tm_min = utc->wMinute; x.tm_sec = utc->wSecond;
    const time_t t = timegm(&x); tm l; localtime_r(&t, &l); to_systemtime(l, utc->wMilliseconds, local); return TRUE;
}

// ---- kernel objects
namespace {
struct KObj {
    enum Kind { THREAD, EVENT, TIMER, FILE } kind;
    std::atomic<int> refs{ 1 };
    std::mutex m; std::condition_variable cv;
    bool signaled = false, manual = false;   // events and threads; a thread is signaled when it ends
    bool armed = false; uint64_t due = 0;    // timers: due in now_ns()
    int fd = -1;                             // files
    unsigned (*start)(void*) = nullptr; void* arg = nullptr; unsigned code = 0; size_t stack = 0;
    explicit KObj(Kind k) : kind(k) {}
};
}
static void release(KObj* o) { if (--o->refs == 0) { if (o->kind == KObj::FILE && o->fd >= 0) close(o->fd); delete o; } }
static KObj* obj(HANDLE h, KObj::Kind want) {
    if (!h || h == INVALID_HANDLE_VALUE || h == GetCurrentThread()) kz_win32_unsupported("a wait or operation on a pseudo handle");
    KObj* o = (KObj*)h; if (o->kind != want) kz_win32_unsupported("an operation on a handle of the wrong kind"); return o;
}
BOOL CloseHandle(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) { tl_error = ERROR_INVALID_HANDLE; return FALSE; }
    if (h == GetCurrentThread() || h == GetCurrentProcess()) return TRUE;
    release((KObj*)h); return TRUE;
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    if (!h || h == INVALID_HANDLE_VALUE || h == GetCurrentThread() || h == GetCurrentProcess()) kz_win32_unsupported("WaitForSingleObject on a pseudo handle");
    KObj* o = (KObj*)h;
    if (o->kind == KObj::TIMER) { // precise: mach_wait_until sleeps to the due time itself
        std::unique_lock g(o->m);
        if (!o->armed) { g.unlock(); if (ms == INFINITE) kz_win32_unsupported("an endless wait on a timer that was never set"); Sleep(ms); return WAIT_TIMEOUT; }
        const uint64_t due = o->due, limit = ms == INFINITE ? UINT64_MAX : now_ns() + (uint64_t)ms * 1000000; g.unlock();
        const uint64_t until = due < limit ? due : limit; const uint64_t n = now_ns();
        if (until > n) mach_wait_until(mach_absolute_time() + ns_to_abs(until - n));
        if (due > limit) return WAIT_TIMEOUT;
        g.lock(); o->armed = false; return WAIT_OBJECT_0;
    }
    if (o->kind == KObj::FILE) kz_win32_unsupported("WaitForSingleObject on a file");
    std::unique_lock g(o->m);
    auto ready = [o] { return o->signaled; };
    if (ms == INFINITE) o->cv.wait(g, ready);
    else if (!o->cv.wait_for(g, std::chrono::milliseconds(ms), ready)) return WAIT_TIMEOUT;
    if (o->kind == KObj::EVENT && !o->manual) o->signaled = false; // auto-reset: this waiter takes it
    return WAIT_OBJECT_0;
}
HANDLE CreateEventW(SECURITY_ATTRIBUTES*, BOOL manual_reset, BOOL initial, LPCWSTR name) {
    if (name) kz_win32_unsupported("named events");
    auto* o = new KObj(KObj::EVENT); o->manual = manual_reset; o->signaled = initial; return o;
}
BOOL SetEvent(HANDLE h) { KObj* o = obj(h, KObj::EVENT); { std::lock_guard g(o->m); o->signaled = true; } if (o->manual) o->cv.notify_all(); else o->cv.notify_one(); return TRUE; }
BOOL ResetEvent(HANDLE h) { KObj* o = obj(h, KObj::EVENT); std::lock_guard g(o->m); o->signaled = false; return TRUE; }
HANDLE CreateWaitableTimerExW(SECURITY_ATTRIBUTES*, LPCWSTR name, DWORD flags, DWORD) {
    if (name) kz_win32_unsupported("named timers");
    if (flags & CREATE_WAITABLE_TIMER_MANUAL_RESET) kz_win32_unsupported("manual-reset timers");
    return new KObj(KObj::TIMER);
}
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE apc, void*, BOOL) {
    if (period || apc) kz_win32_unsupported("periodic timers or timer callbacks");
    KObj* o = obj(h, KObj::TIMER); uint64_t at;
    if (due->QuadPart < 0) at = now_ns() + (uint64_t)(-due->QuadPart) * 100; // relative, in 100 ns
    else { FILETIME f; GetSystemTimePreciseAsFileTime(&f); const int64_t d = due->QuadPart - (int64_t)from_filetime(f); at = now_ns() + (d > 0 ? (uint64_t)d * 100 : 0); }
    std::lock_guard g(o->m); o->armed = true; o->due = at; return TRUE;
}

// ---- threads
static thread_local KObj* tl_thread_obj;
static void* thread_entry(void* p) {
    auto* o = (KObj*)p; tl_thread_obj = o; kz_win32_signal_stack();
    const unsigned code = o->start(o->arg); _endthreadex(code);
}
uintptr_t _beginthreadex(void*, unsigned stack, unsigned (*start)(void*), void* arg, unsigned flags, unsigned* id) {
    if (flags & ~STACK_SIZE_PARAM_IS_A_RESERVATION) kz_win32_unsupported("_beginthreadex flags other than STACK_SIZE_PARAM_IS_A_RESERVATION");
    auto* o = new KObj(KObj::THREAD); o->refs = 2; o->start = start; o->arg = arg; // one for the handle, one for the running thread
    size_t size = stack ? stack : 8u << 20; size = (size + 0x3FFF) & ~(size_t)0x3FFF; if (size < (64u << 10)) size = 64u << 10;
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, size); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t t; const int e = pthread_create(&t, &a, thread_entry, o); pthread_attr_destroy(&a);
    if (e) { delete o; errno = e; tl_error = kz_win32_error(e); return 0; }
    if (id) { uint64_t tid = 0; pthread_threadid_np(t, &tid); *id = (unsigned)tid; }
    return (uintptr_t)o;
}
[[noreturn]] void _endthreadex(unsigned code) {
    if (KObj* o = tl_thread_obj) { { std::lock_guard g(o->m); o->code = code; o->signaled = true; } o->cv.notify_all(); tl_thread_obj = nullptr; release(o); }
    pthread_exit(nullptr);
}
DWORD GetCurrentThreadId() { uint64_t t = 0; pthread_threadid_np(nullptr, &t); return (DWORD)t; }
DWORD GetCurrentProcessorNumber() { // the initial APIC id; only timelines and statistics ask
    unsigned a, b, c, d; __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0)); return b >> 24;
}
BOOL SetThreadPriority(HANDLE thread, int p) {
    if (thread != GetCurrentThread()) kz_win32_unsupported("SetThreadPriority on another thread");
    const qos_class_t q = p >= THREAD_PRIORITY_ABOVE_NORMAL ? QOS_CLASS_USER_INTERACTIVE : p == THREAD_PRIORITY_NORMAL ? QOS_CLASS_USER_INITIATED : QOS_CLASS_UTILITY;
    return pthread_set_qos_class_self_np(q, 0) ? FALSE : TRUE;
}
HRESULT SetThreadDescription(HANDLE thread, LPCWSTR name) {
    if (thread != GetCurrentThread()) kz_win32_unsupported("SetThreadDescription on another thread");
    pthread_setname_np(kz_utf8(name).c_str()); return S_OK;
}
[[noreturn]] BOOL TerminateProcess(HANDLE process, UINT code) {
    if (process != GetCurrentProcess()) kz_win32_unsupported("TerminateProcess on another process");
    fflush(stdout); fflush(stderr); _exit((int)code);
}
[[noreturn]] void ExitProcess(UINT code) { exit((int)code); }
BOOL GetProcessAffinityMask(HANDLE, DWORD_PTR* process_mask, DWORD_PTR* system_mask) { // macOS has no affinity: every logical processor
    long n = sysconf(_SC_NPROCESSORS_ONLN); if (n < 1) n = 1; if (n > 64) n = 64;
    const DWORD_PTR all = n == 64 ? ~(DWORD_PTR)0 : ((DWORD_PTR)1 << n) - 1; *process_mask = all; *system_mask = all; return TRUE;
}
BOOL SetProcessAffinityMask(HANDLE, DWORD_PTR) {
    static std::once_flag once; std::call_once(once, [] { fprintf(stderr, "macOS: processor affinity cannot be set; KZ_AFFINITY is ignored\n"); });
    tl_error = ERROR_NOT_SUPPORTED; return FALSE;
}
// An asymmetric barrier: every thread of the process passes a serialising point before this returns. Lowering the protection of a
// page this process has touched makes the kernel shoot down that page's TLB entries on every processor that runs the process, by
// interrupt, which drains their store buffers (the method .NET uses on Linux). KZ_FLUSH=threads asks every thread for its registers
// instead (the method .NET uses on Apple silicon): slower, for comparison.
void FlushProcessWriteBuffers() {
    static const bool by_threads = [] { const char* e = getenv("KZ_FLUSH"); return e && !strcmp(e, "threads"); }();
    if (by_threads) {
        thread_act_array_t ts; mach_msg_type_number_t n; if (task_threads(mach_task_self(), &ts, &n) != KERN_SUCCESS) kz_win32_unsupported("task_threads");
        for (mach_msg_type_number_t i = 0; i < n; i++) { uintptr_t sp; uintptr_t regs[128]; size_t count = 128; thread_get_register_pointer_values(ts[i], &sp, &count, regs); mach_port_deallocate(mach_task_self(), ts[i]); }
        vm_deallocate(mach_task_self(), (vm_address_t)ts, n * sizeof(thread_act_t)); return;
    }
    static std::mutex m; static volatile int* page = [] {
        void* p = mmap(nullptr, (size_t)getpagesize(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); if (p == MAP_FAILED) kz_win32_unsupported("the barrier page"); mlock(p, (size_t)getpagesize()); return (volatile int*)p; }();
    std::lock_guard g(m);
    if (mprotect((void*)page, (size_t)getpagesize(), PROT_READ | PROT_WRITE)) kz_win32_unsupported("mprotect of the barrier page");
    __atomic_fetch_add(page, 1, __ATOMIC_SEQ_CST); // in the TLB of this processor at least
    if (mprotect((void*)page, (size_t)getpagesize(), PROT_NONE)) kz_win32_unsupported("mprotect of the barrier page");
}

// ---- locks and waiting
BOOL SleepConditionVariableSRW(CONDITION_VARIABLE* cv, SRWLOCK* l, DWORD ms, ULONG flags) {
    if (flags) kz_win32_unsupported("shared-mode condition variable waits");
    if (ms == INFINITE) { pthread_cond_wait(&cv->c, &l->m); return TRUE; }
    timespec t{ (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 };
    if (pthread_cond_timedwait_relative_np(&cv->c, &l->m, &t) == ETIMEDOUT) { tl_error = ERROR_TIMEOUT; return FALSE; }
    return TRUE;
}
BOOL WaitOnAddress(volatile void* address, void* compare, SIZE_T size, DWORD ms) {
    if (size != 4) kz_win32_unsupported("WaitOnAddress on other than 4 bytes"); // the wakes below are 4 bytes wide, and must match
    const uint32_t want = *(const uint32_t*)compare;
    if (__atomic_load_n((volatile uint32_t*)address, __ATOMIC_SEQ_CST) != want) return TRUE;
    const int r = ms == INFINITE ? os_sync_wait_on_address((void*)address, want, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE)
                                 : ms == 0 ? (errno = ETIMEDOUT, -1)
                                 : os_sync_wait_on_address_with_timeout((void*)address, want, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE, OS_CLOCK_MACH_ABSOLUTE_TIME, (uint64_t)ms * 1000000);
    if (r < 0 && errno == ETIMEDOUT) { tl_error = ERROR_TIMEOUT; return FALSE; }
    return TRUE; // woken, changed, or interrupted: Windows allows a spurious return too
}
void WakeByAddressSingle(void* address) { os_sync_wake_by_address_any(address, 4, OS_SYNC_WAKE_BY_ADDRESS_NONE); }
void WakeByAddressAll(void* address) { os_sync_wake_by_address_all(address, 4, OS_SYNC_WAKE_BY_ADDRESS_NONE); }

// ---- files
static KObj* file(HANDLE h) { if (!h || h == INVALID_HANDLE_VALUE) kz_win32_unsupported("a file operation on an invalid handle"); return obj(h, KObj::FILE); }
HANDLE CreateFileW(const char* path, DWORD access, DWORD, SECURITY_ATTRIBUTES*, DWORD disposition, DWORD flags, HANDLE templ) {
    if (templ || (flags & FILE_FLAG_OVERLAPPED)) kz_win32_unsupported("CreateFileW with a template or overlapped I/O");
    int o = (access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disposition) {
    case CREATE_NEW: o |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: o |= O_CREAT | O_TRUNC; break;
    case OPEN_EXISTING: break;
    case OPEN_ALWAYS: o |= O_CREAT; break;
    case TRUNCATE_EXISTING: o |= O_TRUNC; break;
    default: kz_win32_unsupported("CreateFileW disposition");
    }
    const int fd = open(path, o | O_CLOEXEC, 0644);
    if (fd < 0) { tl_error = errno == EEXIST && disposition == CREATE_NEW ? ERROR_FILE_EXISTS : kz_win32_error(errno); return INVALID_HANDLE_VALUE; }
    struct stat st; if (!(flags & FILE_FLAG_BACKUP_SEMANTICS) && !fstat(fd, &st) && S_ISDIR(st.st_mode)) { close(fd); tl_error = ERROR_ACCESS_DENIED; return INVALID_HANDLE_VALUE; }
    auto* k = new KObj(KObj::FILE); k->fd = fd; tl_error = ERROR_SUCCESS; return k;
}
HANDLE CreateFileW(const wchar_t* path, DWORD a, DWORD s, SECURITY_ATTRIBUTES* sa, DWORD d, DWORD f, HANDLE t) { return CreateFileW(kz_utf8(path).c_str(), a, s, sa, d, f, t); }
BOOL ReadFile(HANDLE h, void* b, DWORD n, DWORD* done, OVERLAPPED* ov) {
    if (ov) kz_win32_unsupported("overlapped ReadFile");
    const int fd = file(h)->fd; DWORD got = 0;
    while (got < n) { const ssize_t r = read(fd, (char*)b + got, n - got); if (r < 0) { if (errno == EINTR) continue; if (done) *done = got; return fail_errno(); } if (!r) break; got += (DWORD)r; }
    if (done) *done = got; return TRUE; // at the end of the file: TRUE with fewer bytes, as on Windows
}
BOOL WriteFile(HANDLE h, const void* b, DWORD n, DWORD* done, OVERLAPPED* ov) {
    if (ov) kz_win32_unsupported("overlapped WriteFile");
    const int fd = file(h)->fd; DWORD put = 0;
    while (put < n) { const ssize_t r = write(fd, (const char*)b + put, n - put); if (r < 0) { if (errno == EINTR) continue; if (done) *done = put; return fail_errno(); } put += (DWORD)r; }
    if (done) *done = put; return TRUE;
}
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, LARGE_INTEGER* now, DWORD method) {
    const int w = method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END;
    const off_t r = lseek(file(h)->fd, (off_t)dist.QuadPart, w); if (r < 0) return fail_errno();
    if (now) now->QuadPart = r; return TRUE;
}
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* size) { struct stat st; if (fstat(file(h)->fd, &st)) return fail_errno(); size->QuadPart = st.st_size; return TRUE; }
BOOL FlushFileBuffers(HANDLE h) { const int fd = file(h)->fd; if (fcntl(fd, F_FULLFSYNC) && fsync(fd)) return fail_errno(); return TRUE; } // to the medium, as Windows does
BOOL SetEndOfFile(HANDLE h) { const int fd = file(h)->fd; const off_t at = lseek(fd, 0, SEEK_CUR); if (at < 0 || ftruncate(fd, at)) return fail_errno(); return TRUE; }
static timeval timeval_of(const FILETIME& f) { const uint64_t v = from_filetime(f); return timeval{ (time_t)(v / 10000000ull - kEpochDiff), (suseconds_t)(v % 10000000ull / 10) }; }
BOOL SetFileTime(HANDLE h, const FILETIME*, const FILETIME* accessed, const FILETIME* written) {
    const int fd = file(h)->fd; struct stat st; if (fstat(fd, &st)) return fail_errno();
    timeval tv[2] = { { st.st_atimespec.tv_sec, (suseconds_t)(st.st_atimespec.tv_nsec / 1000) }, { st.st_mtimespec.tv_sec, (suseconds_t)(st.st_mtimespec.tv_nsec / 1000) } };
    if (accessed) tv[0] = timeval_of(*accessed); if (written) tv[1] = timeval_of(*written);
    return futimes(fd, tv) ? fail_errno() : TRUE;
}
DWORD GetFileAttributesW(const char* path) {
    struct stat st; if (stat(path, &st)) { tl_error = kz_win32_error(errno); return INVALID_FILE_ATTRIBUTES; }
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
DWORD GetFileAttributesW(const wchar_t* path) { return GetFileAttributesW(kz_utf8(path).c_str()); }
BOOL GetFileAttributesExW(const char* path, GET_FILEEX_INFO_LEVELS, void* out) {
    struct stat st; if (stat(path, &st)) return fail_errno();
    auto* a = (WIN32_FILE_ATTRIBUTE_DATA*)out; a->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    a->ftCreationTime = to_filetime(filetime_of(st.st_birthtimespec)); a->ftLastAccessTime = to_filetime(filetime_of(st.st_atimespec)); a->ftLastWriteTime = to_filetime(filetime_of(st.st_mtimespec));
    const uint64_t size = S_ISDIR(st.st_mode) ? 0 : (uint64_t)st.st_size; a->nFileSizeHigh = (DWORD)(size >> 32); a->nFileSizeLow = (DWORD)size; return TRUE;
}
BOOL GetFileAttributesExW(const wchar_t* path, GET_FILEEX_INFO_LEVELS l, void* out) { return GetFileAttributesExW(kz_utf8(path).c_str(), l, out); }
BOOL CreateDirectoryW(const char* path, SECURITY_ATTRIBUTES*) { return mkdir(path, 0755) ? fail_errno() : TRUE; }
BOOL CreateDirectoryW(const wchar_t* path, SECURITY_ATTRIBUTES* s) { return CreateDirectoryW(kz_utf8(path).c_str(), s); }
BOOL RemoveDirectoryW(const char* path) { return rmdir(path) ? fail_errno() : TRUE; }
BOOL RemoveDirectoryW(const wchar_t* path) { return RemoveDirectoryW(kz_utf8(path).c_str()); }
BOOL DeleteFileW(const char* path) { return unlink(path) ? fail_errno() : TRUE; }
BOOL DeleteFileW(const wchar_t* path) { return DeleteFileW(kz_utf8(path).c_str()); }
BOOL MoveFileExW(const char* from, const char* to, DWORD flags) {
    struct stat st; if (!(flags & MOVEFILE_REPLACE_EXISTING) && !lstat(to, &st)) { tl_error = ERROR_ALREADY_EXISTS; return FALSE; }
    if (rename(from, to)) return fail_errno();
    if (flags & MOVEFILE_WRITE_THROUGH) { const int fd = open(to, O_RDONLY | O_CLOEXEC); if (fd >= 0) { fcntl(fd, F_FULLFSYNC); close(fd); } }
    return TRUE;
}
BOOL MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD flags) { return MoveFileExW(kz_utf8(from).c_str(), kz_utf8(to).c_str(), flags); }

// ---- memory
static int prot_of(DWORD p) {
    switch (p & 0xFF) {
    case PAGE_NOACCESS: return PROT_NONE;
    case PAGE_READONLY: return PROT_READ;
    case PAGE_READWRITE: return PROT_READ | PROT_WRITE;
    case PAGE_EXECUTE_READ: return PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: kz_win32_unsupported("this page protection");
    }
}
static std::mutex res_lock; static std::map<uintptr_t, size_t> reservations; // what VirtualFree(MEM_RELEASE) gives back
static size_t page_up(size_t n) { const size_t p = (size_t)getpagesize(); return (n + p - 1) & ~(p - 1); }
void* VirtualAlloc(void* address, SIZE_T size, DWORD type, DWORD protect) {
    if (!size) { tl_error = ERROR_INVALID_PARAMETER; return nullptr; }
    if ((type & MEM_RESERVE) || !address) { // a new reservation, committed as well if asked
        const size_t n = page_up(size); void* p = mmap(address, n, (type & MEM_COMMIT) ? prot_of(protect) : PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED) { fail_errno(); return nullptr; }
        if (address && p != address) { munmap(p, n); tl_error = ERROR_INVALID_PARAMETER; return nullptr; } // Windows does not move a reservation either
        std::lock_guard g(res_lock); reservations[(uintptr_t)p] = n; return p;
    }
    if (!(type & MEM_COMMIT)) kz_win32_unsupported("VirtualAlloc without MEM_RESERVE or MEM_COMMIT");
    // Commit inside a reservation: pages keep their contents if they were committed already, and are zero otherwise (anonymous memory)
    const uintptr_t lo = (uintptr_t)address & ~(uintptr_t)(getpagesize() - 1), hi = page_up((uintptr_t)address + size);
    if (mprotect((void*)lo, hi - lo, prot_of(protect))) { fail_errno(); return nullptr; }
    return address;
}
BOOL VirtualFree(void* address, SIZE_T size, DWORD type) {
    if (type == MEM_RELEASE) {
        std::lock_guard g(res_lock); auto i = reservations.find((uintptr_t)address); if (i == reservations.end() || size) { tl_error = ERROR_INVALID_PARAMETER; return FALSE; }
        munmap(address, i->second); reservations.erase(i); return TRUE;
    }
    if (type == MEM_DECOMMIT) { // back to reserved: the contents go
        const uintptr_t lo = (uintptr_t)address & ~(uintptr_t)(getpagesize() - 1), hi = page_up((uintptr_t)address + size);
        return mmap((void*)lo, hi - lo, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED ? fail_errno() : TRUE;
    }
    kz_win32_unsupported("VirtualFree with these flags (placeholders have macOS code of their own in runtime.cpp)");
}
BOOL VirtualProtect(void* address, SIZE_T size, DWORD protect, DWORD* old) {
    MEMORY_BASIC_INFORMATION m; if (old) *old = VirtualQuery(address, &m, sizeof m) ? m.Protect : PAGE_NOACCESS;
    const uintptr_t lo = (uintptr_t)address & ~(uintptr_t)(getpagesize() - 1), hi = page_up((uintptr_t)address + size);
    return mprotect((void*)lo, hi - lo, prot_of(protect)) ? fail_errno() : TRUE;
}
SIZE_T VirtualQuery(const void* address, MEMORY_BASIC_INFORMATION* info, SIZE_T) {
    const mach_vm_address_t page = (uintptr_t)address & ~(uintptr_t)(getpagesize() - 1); mach_vm_address_t at = page; mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t b; mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64; mach_port_t object = MACH_PORT_NULL;
    const kern_return_t k = mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&b, &count, &object);
    memset(info, 0, sizeof *info); info->BaseAddress = (void*)page;
    if (k != KERN_SUCCESS || at > page) { info->State = MEM_FREE; info->Protect = PAGE_NOACCESS; info->RegionSize = k == KERN_SUCCESS ? at - page : (SIZE_T)getpagesize(); return sizeof *info; }
    info->AllocationBase = (void*)at; info->RegionSize = at + size - page;
    const int p = b.protection; info->Protect = !(p & VM_PROT_READ) ? PAGE_NOACCESS : (p & VM_PROT_EXECUTE) ? ((p & VM_PROT_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ) : (p & VM_PROT_WRITE) ? PAGE_READWRITE : PAGE_READONLY;
    info->State = info->Protect == PAGE_NOACCESS ? MEM_RESERVE : MEM_COMMIT; info->AllocationProtect = info->Protect; info->Type = 0x20000; // MEM_PRIVATE
    return sizeof *info;
}
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* m) {
    uint64_t total = 0; size_t n = sizeof total; sysctlbyname("hw.memsize", &total, &n, nullptr, 0);
    vm_statistics64_data_t vs; mach_msg_type_number_t c = HOST_VM_INFO64_COUNT; uint64_t avail = total / 2;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vs, &c) == KERN_SUCCESS) avail = ((uint64_t)vs.free_count + vs.inactive_count + vs.purgeable_count) * (uint64_t)getpagesize();
    m->ullTotalPhys = total; m->ullAvailPhys = avail; m->dwMemoryLoad = total ? (DWORD)(100 - avail * 100 / total) : 0;
    m->ullTotalPageFile = total; m->ullAvailPageFile = avail; m->ullTotalVirtual = 1ull << 47; m->ullAvailVirtual = 1ull << 46; m->ullAvailExtendedVirtual = 0; return TRUE;
}

// ---- fibers
namespace {
struct Fiber { void* sp = nullptr; void* param = nullptr; LPFIBER_START_ROUTINE start = nullptr; uint8_t* map = nullptr; size_t map_size = 0, guard = 0; bool converted = false; };
}
static thread_local Fiber* tl_fiber;
extern "C" void kz_fiber_switch(void** save_sp, void* new_sp);
extern "C" void kz_fiber_start();
// Callee-saved registers of the System V ABI, MXCSR and the x87 control word go on the old stack; the new one's come off.
// A new fiber's stack holds a frame that "returns" into kz_fiber_start, which calls kz_fiber_entry(fiber) with r12 = fiber, r13 = entry.
__asm__(R"(
    .text
    .globl _kz_fiber_switch
    .p2align 4
_kz_fiber_switch:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    subq $8, %rsp
    stmxcsr (%rsp)
    fnstcw 4(%rsp)
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    ldmxcsr (%rsp)
    fldcw 4(%rsp)
    addq $8, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    retq
    .globl _kz_fiber_start
    .p2align 4
_kz_fiber_start:
    movq %r12, %rdi
    callq *%r13
    ud2
)");
extern "C" [[noreturn]] void kz_fiber_entry(Fiber* f) {
    f->start(f->param);
    fprintf(stderr, "FATAL: a fiber's start routine returned (on Windows that ends the thread)\n"); fflush(stderr); abort();
}
void* ConvertThreadToFiberEx(void* param, DWORD) {
    if (tl_fiber) { tl_error = 1280; return nullptr; } // ERROR_ALREADY_FIBER
    auto* f = new Fiber; f->param = param; f->converted = true; tl_fiber = f; return f;
}
BOOL ConvertFiberToThread() { if (!tl_fiber || !tl_fiber->converted) { tl_error = 1281; return FALSE; } delete tl_fiber; tl_fiber = nullptr; return TRUE; } // ERROR_NOT_A_FIBER
void* CreateFiberEx(SIZE_T, SIZE_T reserve, DWORD, LPFIBER_START_ROUTINE start, void* param) {
    const size_t guard = 16u << 10, size = page_up(reserve ? reserve : (1u << 20)), total = size + guard;
    auto* m = (uint8_t*)mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); if (m == MAP_FAILED) { fail_errno(); return nullptr; }
    mprotect(m, guard, PROT_NONE); // overflow runs into this
    auto* f = new Fiber; f->param = param; f->start = start; f->map = m; f->map_size = total; f->guard = guard;
    uint8_t* top = m + total; uint64_t* s = (uint64_t*)(top - 80); memset(s, 0, 80);
    uint32_t csr = _mm_getcsr(); uint16_t cw; __asm__ volatile("fnstcw %0" : "=m"(cw)); memcpy(s, &csr, 4); memcpy((uint8_t*)s + 4, &cw, 2);
    s[3] = (uint64_t)(void*)kz_fiber_entry; s[4] = (uint64_t)f; s[7] = (uint64_t)(void*)kz_fiber_start; // r13, r12, return address
    f->sp = s; return f;
}
void DeleteFiber(void* p) {
    auto* f = (Fiber*)p; if (f == tl_fiber) kz_win32_unsupported("DeleteFiber on the running fiber");
    if (f->map) munmap(f->map, f->map_size); delete f;
}
void SwitchToFiber(void* p) {
    auto* to = (Fiber*)p; Fiber* me = tl_fiber; if (!me) kz_win32_unsupported("SwitchToFiber from a thread that is not a fiber");
    if (to == me) return; tl_fiber = to; kz_fiber_switch(&me->sp, to->sp);
}
void* GetCurrentFiber() { return tl_fiber; }
BOOL IsThreadAFiber() { return tl_fiber != nullptr; }

// ---- vectored exception handlers
static constexpr int kMaxHandlers = 8;
static std::atomic<PVECTORED_EXCEPTION_HANDLER> handlers[kMaxHandlers]; static std::atomic<int> handler_count; static std::mutex handler_lock;
static bool on_guard(uintptr_t a) { // a stack overflow: the address is in the guard below the running stack
    if (Fiber* f = tl_fiber; f && f->map) return a >= (uintptr_t)f->map && a < (uintptr_t)f->map + f->guard;
    const uintptr_t top = (uintptr_t)pthread_get_stackaddr_np(pthread_self()), lo = top - pthread_get_stacksize_np(pthread_self());
    return a < lo && a + (64u << 10) >= lo;
}
static void on_signal(int sig, siginfo_t* si, void* u) {
    const int saved_errno = errno; const DWORD saved_error = tl_error;
    auto* uc = (ucontext_t*)u; const auto& ss = uc->uc_mcontext->__ss; const uint32_t err = uc->uc_mcontext->__es.__err; const uintptr_t a = (uintptr_t)si->si_addr;
    EXCEPTION_RECORD r{}; r.ExceptionCode = on_guard(a) ? EXCEPTION_STACK_OVERFLOW : EXCEPTION_ACCESS_VIOLATION; r.ExceptionAddress = (void*)ss.__rip;
    r.NumberParameters = 2; r.ExceptionInformation[0] = (err & 0x10) ? 8 : (err & 2) ? 1 : 0; r.ExceptionInformation[1] = a; // x86 page fault error code: bit 1 write, bit 4 fetch
    CONTEXT c{}; c.Rax = ss.__rax; c.Rcx = ss.__rcx; c.Rdx = ss.__rdx; c.Rbx = ss.__rbx; c.Rsp = ss.__rsp; c.Rbp = ss.__rbp; c.Rsi = ss.__rsi; c.Rdi = ss.__rdi;
    c.R8 = ss.__r8; c.R9 = ss.__r9; c.R10 = ss.__r10; c.R11 = ss.__r11; c.R12 = ss.__r12; c.R13 = ss.__r13; c.R14 = ss.__r14; c.R15 = ss.__r15; c.Rip = ss.__rip;
    EXCEPTION_POINTERS p{ &r, &c };
    for (int i = 0, n = handler_count.load(std::memory_order_acquire); i < n; i++)
        if (PVECTORED_EXCEPTION_HANDLER h = handlers[i].load(std::memory_order_acquire); h && h(&p) == EXCEPTION_CONTINUE_EXECUTION) { tl_error = saved_error; errno = saved_errno; return; }
    signal(sig, SIG_DFL); errno = saved_errno; // nobody took it: the access runs again and ends the program the ordinary way, with a crash report
}
void kz_win32_signal_stack() {
    static thread_local bool done; if (done) return; done = true;
    const size_t size = 256u << 10; void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); if (p == MAP_FAILED) return;
    stack_t s{}; s.ss_sp = p; s.ss_size = size; sigaltstack(&s, nullptr);
}
void* AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER h) {
    std::lock_guard g(handler_lock); const int n = handler_count.load();
    if (n == kMaxHandlers) kz_win32_unsupported("more than 8 vectored exception handlers");
    if (first) { for (int i = n; i > 0; i--) handlers[i].store(handlers[i - 1].load()); handlers[0].store(h); } else handlers[n].store(h);
    handler_count.store(n + 1, std::memory_order_release);
    if (!n) {
        kz_win32_signal_stack();
        struct sigaction sa{}; sa.sa_sigaction = on_signal; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&sa.sa_mask);
        sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
    }
    return (void*)h;
}

// ---- modules
HMODULE GetModuleHandleW(LPCWSTR name) { return name ? nullptr : (HMODULE)_dyld_get_image_header(0); } // only the program itself is known by name here
DWORD GetModuleFileNameW(HMODULE module, wchar_t* out, DWORD n) {
    std::string path;
    if (!module || module == (HMODULE)_dyld_get_image_header(0)) { char b[4096]; uint32_t size = sizeof b; if (_NSGetExecutablePath(b, &size)) { tl_error = ERROR_INSUFFICIENT_BUFFER; return 0; } char r[PATH_MAX]; path = realpath(b, r) ? r : b; }
    else { Dl_info i; if (!dladdr(module, &i) || !i.dli_fname) { tl_error = ERROR_INVALID_HANDLE; return 0; } path = i.dli_fname; }
    const std::wstring w = kz_wide(path.c_str()); if (!n) return 0;
    const DWORD k = (DWORD)std::min<size_t>(w.size(), n - 1); wmemcpy(out, w.data(), k); out[k] = 0;
    if (k < w.size()) { tl_error = ERROR_INSUFFICIENT_BUFFER; return n; } return k;
}
LANGID GetUserDefaultUILanguage() {
    LANGID id = MAKELANGID(LANG_ENGLISH, 1);
    if (CFArrayRef langs = CFLocaleCopyPreferredLanguages()) {
        if (CFArrayGetCount(langs) > 0) {
            char b[16] = {}; CFStringGetCString((CFStringRef)CFArrayGetValueAtIndex(langs, 0), b, sizeof b, kCFStringEncodingUTF8);
            static const struct { const char* code; WORD lang; } map[] = { { "zh", LANG_CHINESE }, { "da", LANG_DANISH }, { "de", LANG_GERMAN }, { "en", LANG_ENGLISH }, { "es", LANG_SPANISH },
                { "fi", LANG_FINNISH }, { "fr", LANG_FRENCH }, { "it", LANG_ITALIAN }, { "ja", LANG_JAPANESE }, { "ko", LANG_KOREAN }, { "nl", LANG_DUTCH }, { "nb", LANG_NORWEGIAN },
                { "no", LANG_NORWEGIAN }, { "pl", LANG_POLISH }, { "pt", LANG_PORTUGUESE }, { "ru", LANG_RUSSIAN }, { "sv", LANG_SWEDISH } };
            for (auto& m : map) if (!strncmp(b, m.code, 2)) { id = MAKELANGID(m.lang, 1); if (m.lang == LANG_PORTUGUESE && strstr(b, "BR")) id = MAKELANGID(LANG_PORTUGUESE, 1); else if (m.lang == LANG_PORTUGUESE) id = MAKELANGID(LANG_PORTUGUESE, 2); break; }
        }
        CFRelease(langs);
    }
    return id;
}

// ---- random numbers and hashes
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE, PUCHAR out, ULONG n, ULONG) { arc4random_buf(out, n); return 0; }
namespace { enum class Alg { SHA256, MD5 }; struct Hash { Alg alg; CC_SHA256_CTX sha; CC_MD5_CTX md5; }; }
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE* alg, LPCWSTR id, LPCWSTR, ULONG) {
    if (!wcscmp(id, BCRYPT_SHA256_ALGORITHM)) *alg = (void*)new Alg(Alg::SHA256); else if (!wcscmp(id, BCRYPT_MD5_ALGORITHM)) *alg = (void*)new Alg(Alg::MD5); else kz_win32_unsupported("this BCrypt algorithm");
    return 0;
}
NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE alg, ULONG) { delete (Alg*)alg; return 0; }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // CC_MD5: the runtime uses it for identities, not for security
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE alg, BCRYPT_HASH_HANDLE* h, PUCHAR, ULONG, PUCHAR secret, ULONG, ULONG) {
    if (secret) kz_win32_unsupported("keyed BCrypt hashes");
    auto* x = new Hash{ *(Alg*)alg, {}, {} }; if (x->alg == Alg::SHA256) CC_SHA256_Init(&x->sha); else CC_MD5_Init(&x->md5); *h = x; return 0;
}
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, PUCHAR in, ULONG n, ULONG) { auto* x = (Hash*)h; if (x->alg == Alg::SHA256) CC_SHA256_Update(&x->sha, in, n); else CC_MD5_Update(&x->md5, in, n); return 0; }
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, PUCHAR out, ULONG n, ULONG) {
    auto* x = (Hash*)h;
    if (x->alg == Alg::SHA256) { if (n != CC_SHA256_DIGEST_LENGTH) return (NTSTATUS)0xC000000D; CC_SHA256_Final(out, &x->sha); }
    else { if (n != CC_MD5_DIGEST_LENGTH) return (NTSTATUS)0xC000000D; CC_MD5_Final(out, &x->md5); }
    return 0;
}
#pragma clang diagnostic pop
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h) { delete (Hash*)h; return 0; }

// ---- more files
#include <copyfile.h>
#include <sys/mount.h>
BOOL CopyFileW(const char* from, const char* to, BOOL fail_if_exists) {
    struct stat st; if (fail_if_exists && !lstat(to, &st)) { tl_error = ERROR_FILE_EXISTS; return FALSE; }
    return copyfile(from, to, nullptr, COPYFILE_ALL) ? fail_errno() : TRUE;
}
BOOL CopyFileW(const wchar_t* from, const wchar_t* to, BOOL f) { return CopyFileW(kz_utf8(from).c_str(), kz_utf8(to).c_str(), f); }
BOOL GetDiskFreeSpaceExW(const char* path, ULARGE_INTEGER* caller, ULARGE_INTEGER* total, ULARGE_INTEGER* all_free) {
    struct statfs s; if (statfs(path, &s)) return fail_errno();
    if (caller) caller->QuadPart = (uint64_t)s.f_bavail * s.f_bsize; if (total) total->QuadPart = (uint64_t)s.f_blocks * s.f_bsize; if (all_free) all_free->QuadPart = (uint64_t)s.f_bfree * s.f_bsize; return TRUE;
}
BOOL GetDiskFreeSpaceExW(const wchar_t* path, ULARGE_INTEGER* a, ULARGE_INTEGER* b, ULARGE_INTEGER* c) { return GetDiskFreeSpaceExW(kz_utf8(path).c_str(), a, b, c); }
BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION* i) {
    struct stat st; if (fstat(file(h)->fd, &st)) return fail_errno();
    memset(i, 0, sizeof *i); i->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    i->ftCreationTime = to_filetime(filetime_of(st.st_birthtimespec)); i->ftLastAccessTime = to_filetime(filetime_of(st.st_atimespec)); i->ftLastWriteTime = to_filetime(filetime_of(st.st_mtimespec));
    i->dwVolumeSerialNumber = (DWORD)st.st_dev; i->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32); i->nFileSizeLow = (DWORD)st.st_size; i->nNumberOfLinks = (DWORD)st.st_nlink;
    i->nFileIndexHigh = (DWORD)(st.st_ino >> 32); i->nFileIndexLow = (DWORD)st.st_ino; return TRUE;
}

// ---- console: the signal only writes a byte; a thread of its own calls the handler, as Windows does
static PHANDLER_ROUTINE console_handler; static int console_pipe[2] = { -1, -1 };
BOOL SetConsoleCtrlHandler(PHANDLER_ROUTINE handler, BOOL add) {
    if (!handler || !add) kz_win32_unsupported("SetConsoleCtrlHandler other than adding one handler");
    if (console_handler) kz_win32_unsupported("a second console handler");
    console_handler = handler; if (pipe(console_pipe)) return fail_errno();
    std::thread([] { for (unsigned char b; read(console_pipe[0], &b, 1) == 1;) console_handler(b); }).detach();
    struct sigaction sa{}; sa.sa_flags = SA_RESTART; sigemptyset(&sa.sa_mask);
    sa.sa_handler = [](int sig) { const unsigned char b = sig == SIGINT ? CTRL_C_EVENT : CTRL_CLOSE_EVENT; const int e = errno; (void)!write(console_pipe[1], &b, 1); errno = e; };
    sigaction(SIGINT, &sa, nullptr); sigaction(SIGTERM, &sa, nullptr); sigaction(SIGHUP, &sa, nullptr); return TRUE;
}

// ---- more modules
BOOL GetModuleHandleExW(DWORD flags, LPCWSTR address, HMODULE* module) {
    if (!(flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)) kz_win32_unsupported("GetModuleHandleExW by name");
    Dl_info i; if (!dladdr((const void*)address, &i) || !i.dli_fbase) { *module = nullptr; tl_error = ERROR_INVALID_PARAMETER; return FALSE; }
    *module = (HMODULE)i.dli_fbase; return TRUE;
}
HMODULE LoadLibraryExW(const char* path, HANDLE, DWORD) { void* h = dlopen(path, RTLD_NOW | RTLD_GLOBAL); if (!h) { fprintf(stderr, "dlopen %s: %s\n", path, dlerror()); tl_error = ERROR_FILE_NOT_FOUND; } return (HMODULE)h; }
HMODULE LoadLibraryExW(const wchar_t* path, HANDLE h, DWORD f) { return LoadLibraryExW(kz_utf8(path).c_str(), h, f); }
void* GetProcAddress(HMODULE module, const char* name) { return dlsym(module ? module : RTLD_DEFAULT, name); }
