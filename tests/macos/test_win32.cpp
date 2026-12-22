// Tests of runtime/src/mac/win32.cpp, the Windows compatibility layer for macOS. No game, no graphics card. bash tests/macos/run.sh
// Each test checks the Windows behaviour the runtime relies on, under contention where the runtime has it.
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static double ms_now() { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return c.QuadPart * 1000.0 / f.QuadPart; }

// ---- fibers: ping-pong with float state, many fibers, deep stacks
static void* main_fiber; static void* fibers[8]; static int order[64], order_n;
static void CALLBACK ping(void* p) {
    const int id = (int)(intptr_t)p;
    for (int round = 0; round < 4; round++) { order[order_n++] = id * 10 + round; SwitchToFiber(id + 1 < 8 ? fibers[id + 1] : main_fiber); }
    for (;;) SwitchToFiber(main_fiber);
}
static void CALLBACK float_fiber(void*) {
    _mm_setcsr((_mm_getcsr() & ~0x6000u) | 0x6000u); // round toward zero, on this fiber only
    volatile float a = 1.0f, b = 3.0f; volatile float r = a / b; (void)r; SwitchToFiber(main_fiber);
    CHECK((_mm_getcsr() & 0x6000u) == 0x6000u, "the fiber's rounding mode did not survive a switch"); SwitchToFiber(main_fiber);
}
static int depth(int n) { volatile char pad[512]; pad[0] = 1; return n ? depth(n - 1) + pad[0] : 0; }
static void CALLBACK deep_fiber(void*) { CHECK(depth(8000) == 8000, "deep recursion: 8000 frames of 512 bytes on a 16 MiB fiber stack"); SwitchToFiber(main_fiber); }
static void test_fibers() {
    printf("fibers\n");
    main_fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH); CHECK(main_fiber && IsThreadAFiber() && GetCurrentFiber() == main_fiber, "convert");
    for (int i = 0; i < 8; i++) fibers[i] = CreateFiberEx(0x10000, 1 << 20, FIBER_FLAG_FLOAT_SWITCH, ping, (void*)(intptr_t)i);
    for (int round = 0; round < 4; round++) SwitchToFiber(fibers[0]);
    CHECK(order_n == 32, "ran %d of 32 steps", order_n);
    for (int i = 0; i < 32; i++) CHECK(order[i] == (i % 8) * 10 + i / 8, "step %d was %d", i, order[i]);
    const unsigned csr = _mm_getcsr(); void* f = CreateFiberEx(0x10000, 1 << 20, FIBER_FLAG_FLOAT_SWITCH, float_fiber, nullptr);
    SwitchToFiber(f); CHECK(_mm_getcsr() == csr, "the main fiber's MXCSR changed: %08X -> %08X", csr, _mm_getcsr()); SwitchToFiber(f);
    void* d = CreateFiberEx(0x10000, 16 << 20, FIBER_FLAG_FLOAT_SWITCH, deep_fiber, nullptr); SwitchToFiber(d);
    for (void* x : fibers) DeleteFiber(x); DeleteFiber(f); DeleteFiber(d);
    CHECK(ConvertFiberToThread() && !IsThreadAFiber(), "convert back");
    // a million switches, timed
    main_fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    static void* other; other = CreateFiberEx(0, 1 << 16, 0, [](void*) { for (;;) SwitchToFiber(main_fiber); }, nullptr);
    const double t0 = ms_now(); for (int i = 0; i < 1000000; i++) SwitchToFiber(other); const double t1 = ms_now();
    printf("  2,000,000 switches: %.1f ns each\n", (t1 - t0) * 1e6 / 2e6); DeleteFiber(other); ConvertFiberToThread();
}

// ---- vectored exception handlers: the write watch of gpu/watch.cpp, from many threads at once
static u_int8_t* region; static const int kPages = 256; static std::atomic<int> faults{ 0 }, wrong_kind{ 0 }; static int expect = -1;
static LONG CALLBACK watch_handler(EXCEPTION_POINTERS* e) {
    auto& r = *e->ExceptionRecord; if (r.ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t a = r.ExceptionInformation[1]; if (a < (uintptr_t)region || a >= (uintptr_t)region + kPages * 4096) return EXCEPTION_CONTINUE_SEARCH;
    if (expect >= 0 && (int)r.ExceptionInformation[0] != expect) wrong_kind++;
    DWORD old; VirtualProtect((void*)(a & ~4095ull), 4096, PAGE_READWRITE, &old); faults++; SetLastError(1234); // the handler must not leak its last error
    return EXCEPTION_CONTINUE_EXECUTION;
}
static LONG CALLBACK second_handler(EXCEPTION_POINTERS*) { return EXCEPTION_CONTINUE_SEARCH; }
static void test_faults() {
    printf("vectored exception handlers\n");
    AddVectoredExceptionHandler(1, watch_handler); AddVectoredExceptionHandler(1, second_handler); // the second runs first and passes it on
    region = (u_int8_t*)VirtualAlloc(nullptr, kPages * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); CHECK(region, "alloc");
    DWORD old; VirtualProtect(region, kPages * 4096, PAGE_READONLY, &old); expect = 1; SetLastError(77);
    std::vector<std::thread> t; for (int k = 0; k < 8; k++) t.emplace_back([k] { for (int p = k; p < kPages; p += 8) region[p * 4096 + 5] = (u_int8_t)p; });
    for (auto& x : t) x.join();
    CHECK(faults == kPages, "%d write faults, want %d", faults.load(), kPages); CHECK(!wrong_kind, "%d faults of the wrong kind", wrong_kind.load()); CHECK(GetLastError() == 77, "last error changed by the handler");
    for (int p = 0; p < kPages; p++) CHECK(region[p * 4096 + 5] == (u_int8_t)p, "page %d", p);
    VirtualProtect(region, kPages * 4096, PAGE_NOACCESS, &old); expect = 0; faults = 0; volatile u_int8_t v = region[4096 * 3]; (void)v;
    CHECK(faults == 1, "a read fault"); CHECK(!wrong_kind, "the read was taken for a write");
    MEMORY_BASIC_INFORMATION m; VirtualQuery(region + 4096 * 3, &m, sizeof m); CHECK(m.State == MEM_COMMIT && m.Protect == PAGE_READWRITE, "VirtualQuery: state %X protect %X", m.State, m.Protect);
    VirtualQuery(region + 4096 * 9, &m, sizeof m); CHECK(m.Protect == PAGE_NOACCESS, "VirtualQuery of a no-access page: %X", m.Protect);
    CHECK(VirtualFree(region, 0, MEM_RELEASE), "release");
}

// ---- threads, events, timers, waiting on addresses, condition variables
static std::atomic<uint32_t> word{ 0 };
static void test_sync() {
    printf("threads, events, timers, WaitOnAddress, SRW and condition variables\n");
    static int ran = 0; HANDLE th = (HANDLE)_beginthreadex(nullptr, 64 << 20, [](void* p) -> unsigned { ran = *(int*)p; SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); SetThreadDescription(GetCurrentThread(), L"test thread"); return 7; }, (void*)new int(42), STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    CHECK(th && WaitForSingleObject(th, INFINITE) == WAIT_OBJECT_0 && ran == 42, "thread ran"); CHECK(WaitForSingleObject(th, 0) == WAIT_OBJECT_0, "an ended thread stays signaled"); CloseHandle(th);
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); CHECK(WaitForSingleObject(ev, 20) == WAIT_TIMEOUT, "unset event");
    std::thread s([ev] { Sleep(10); SetEvent(ev); }); double t0 = ms_now(); CHECK(WaitForSingleObject(ev, 1000) == WAIT_OBJECT_0, "set event"); s.join();
    CHECK(ms_now() - t0 > 8, "the event came too early"); CHECK(WaitForSingleObject(ev, 0) == WAIT_TIMEOUT, "auto-reset"); CloseHandle(ev);
    HANDLE tm = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS); double worst = 0;
    for (int i = 0; i < 50; i++) { LARGE_INTEGER due; due.QuadPart = -20000; t0 = ms_now(); SetWaitableTimer(tm, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(tm, INFINITE); const double late = ms_now() - t0 - 2.0; CHECK(late > -0.01, "the timer fired %.3f ms early", -late); worst = std::max(worst, late); }
    printf("  2 ms timer, 50 times: at most %.3f ms late\n", worst); CloseHandle(tm);
    // WaitOnAddress: a ping-pong between two threads, 20,000 times
    std::thread p([] { for (uint32_t i = 1; i < 20000; i += 2) { uint32_t want = i - 1; while (word.load() == want) WaitOnAddress(&word, &want, 4, INFINITE); word.store(i + 1); WakeByAddressSingle(&word); } });
    t0 = ms_now(); for (uint32_t i = 0; i < 20000; i += 2) { word.store(i + 1); WakeByAddressSingle(&word); uint32_t want = i + 1; while (word.load() == want) WaitOnAddress(&word, &want, 4, INFINITE); } p.join();
    printf("  WaitOnAddress round trip: %.1f us\n", (ms_now() - t0) * 1000 / 10000); CHECK(word.load() == 20000, "ping-pong ended at %u", word.load());
    uint32_t same = word.load(); t0 = ms_now(); CHECK(!WaitOnAddress(&word, &same, 4, 15) && GetLastError() == ERROR_TIMEOUT, "WaitOnAddress timeout"); CHECK(ms_now() - t0 > 13, "returned early");
    static SRWLOCK l = SRWLOCK_INIT; static CONDITION_VARIABLE cv = CONDITION_VARIABLE_INIT; static int state = 0;
    std::thread q([] { Sleep(5); AcquireSRWLockExclusive(&l); state = 1; ReleaseSRWLockExclusive(&l); WakeAllConditionVariable(&cv); });
    AcquireSRWLockExclusive(&l); while (!state) SleepConditionVariableSRW(&cv, &l, 1000, 0); ReleaseSRWLockExclusive(&l); q.join(); CHECK(state == 1, "condition variable");
    AcquireSRWLockExclusive(&l); CHECK(!SleepConditionVariableSRW(&cv, &l, 5, 0) && GetLastError() == ERROR_TIMEOUT, "condition variable timeout"); ReleaseSRWLockExclusive(&l);
    alignas(16) LONG64 d[2] = { 1, 2 }, c[2] = { 1, 2 }; CHECK(_InterlockedCompareExchange128(d, 4, 3, c) && d[0] == 3 && d[1] == 4, "cmpxchg16b swap");
    CHECK(!_InterlockedCompareExchange128(d, 6, 5, c) && c[0] == 3 && c[1] == 4, "cmpxchg16b mismatch");
    t0 = ms_now(); for (int i = 0; i < 1000; i++) FlushProcessWriteBuffers(); printf("  FlushProcessWriteBuffers: %.1f us\n", (ms_now() - t0));
}

// ---- files, time, strings, memory reservations
static void test_files_and_rest() {
    printf("files, time, strings, memory\n");
    char dir[] = "/tmp/kzw32XXXXXX"; CHECK(mkdtemp(dir), "temp dir"); const std::string f = std::string(dir) + "/a.bin";
    HANDLE h = CreateFileW(f.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr); CHECK(h != INVALID_HANDLE_VALUE, "create");
    CHECK(CreateFileW(f.c_str(), GENERIC_READ, 0, nullptr, CREATE_NEW, 0, nullptr) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS, "CREATE_NEW on an existing file");
    DWORD n = 0; CHECK(WriteFile(h, "hello world", 11, &n, nullptr) && n == 11, "write");
    LARGE_INTEGER at{}, now{}; at.QuadPart = 6; CHECK(SetFilePointerEx(h, at, &now, FILE_BEGIN) && now.QuadPart == 6, "seek"); char b[16] = {};
    CHECK(ReadFile(h, b, 16, &n, nullptr) && n == 5 && !memcmp(b, "world", 5), "short read at the end of the file: %u", n);
    at.QuadPart = 5; SetFilePointerEx(h, at, nullptr, FILE_BEGIN); CHECK(SetEndOfFile(h), "truncate"); LARGE_INTEGER size; CHECK(GetFileSizeEx(h, &size) && size.QuadPart == 5, "size");
    CHECK(FlushFileBuffers(h), "flush"); CloseHandle(h);
    WIN32_FILE_ATTRIBUTE_DATA a; CHECK(GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow == 5, "attributes");
    CHECK(GetFileAttributesW(dir) == FILE_ATTRIBUTE_DIRECTORY, "directory"); CHECK(GetFileAttributesW((std::string(dir) + "/none").c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND, "missing file");
    const std::string g = std::string(dir) + "/b.bin"; CHECK(MoveFileExW(f.c_str(), g.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH), "move");
    CHECK(DeleteFileW(g.c_str()) && RemoveDirectoryW(dir), "clean up");
    FILETIME ft; GetSystemTimePreciseAsFileTime(&ft); SYSTEMTIME st; CHECK(FileTimeToSystemTime(&ft, &st) && st.wYear >= 2026, "system time %u", st.wYear);
    FILETIME back; SystemTimeToFileTime(&st, &back); CHECK(((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000 == ((uint64_t)back.dwHighDateTime << 32 | back.dwLowDateTime) / 10000, "FILETIME round trip");
    TIME_ZONE_INFORMATION z; GetTimeZoneInformation(&z); printf("  time zone bias %d min, language %04X\n", z.Bias, GetUserDefaultUILanguage());
    wchar_t w[8]; CHECK(MultiByteToWideChar(CP_UTF8, 0, "\xC3\xA9t\xC3\xA9", -1, w, 8) == 4 && w[0] == 0xE9 && w[3] == 0, "UTF-8 to wide");
    char u[8]; CHECK(WideCharToMultiByte(CP_UTF8, 0, L"\u00E9t\u00E9", -1, u, 8, nullptr, nullptr) == 6 && !strcmp(u, "\xC3\xA9t\xC3\xA9"), "wide to UTF-8");
    _putenv_s("KZ_W32_TEST", "\xC3\xA9"); CHECK(_wgetenv(L"KZ_W32_TEST") && _wgetenv(L"KZ_W32_TEST")[0] == 0xE9, "_wgetenv");
    wchar_t exe[1024]; CHECK(GetModuleFileNameW(nullptr, exe, 1024) > 0 && wcsstr(exe, L"test_win32"), "GetModuleFileNameW");
    u_int8_t* r = (u_int8_t*)VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS); CHECK(r, "4 GiB reservation");
    CHECK(VirtualAlloc(r + 0x10000, 0x20000, MEM_COMMIT, PAGE_READWRITE) == r + 0x10000, "commit"); r[0x10000] = 5; r[0x2FFFF] = 6;
    CHECK(VirtualAlloc(r + 0x10000, 0x20000, MEM_COMMIT, PAGE_READWRITE) && r[0x10000] == 5, "commit again keeps the contents");
    CHECK(VirtualFree(r + 0x10000, 0x10000, MEM_DECOMMIT), "decommit"); CHECK(VirtualAlloc(r + 0x10000, 0x10000, MEM_COMMIT, PAGE_READWRITE) && r[0x10000] == 0, "decommitted pages come back zero");
    CHECK(VirtualFree(r, 0, MEM_RELEASE), "release"); BYTE rnd[16] = {}; BCryptGenRandom(nullptr, rnd, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    BCRYPT_ALG_HANDLE alg; BCRYPT_HASH_HANDLE hh; UCHAR dg[32]; BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0); BCryptCreateHash(alg, &hh, nullptr, 0, nullptr, 0, 0);
    BCryptHashData(hh, (PUCHAR)"abc", 3, 0); BCryptFinishHash(hh, dg, 32, 0); CHECK(dg[0] == 0xBA && dg[1] == 0x78 && dg[31] == 0xAD, "SHA-256 of abc"); BCryptDestroyHash(hh); BCryptCloseAlgorithmProvider(alg, 0);
}

int main() {
    test_fibers(); test_faults(); test_sync(); test_files_and_rest();
    printf(failures ? "%d FAILED\n" : "all passed\n", failures); return failures ? 1 : 0;
}
