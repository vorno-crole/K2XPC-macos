// Phase 2 probe for the K2XPC Intel Mac port: can macOS do what runtime.cpp, spu.cpp and gpu/watch.cpp do on Windows?
//   A. reserve 4 GiB + 64 KiB of guest space, commit pieces on demand
//   B. shared memory objects mapped at two guest addresses inside the reservation (Windows placeholders), and unmapped back
//   C. cost of a write fault + mprotect (write watch), at 4 KiB, signal handler vs Mach exception handler
//   D. a fault on a page the "GPU" owns blocks until another thread releases it (signal: wait in the handler; Mach: deferred reply)
//   E. telling a read fault from a write fault (Windows gives ExceptionInformation[0])
//   F. os_sync_wait_on_address (WaitOnAddress)
// macOS only; no game files and no GPU needed. Results and what they decided: docs/MACOS.md, "Measured on this machine".
// Build: /usr/local/opt/llvm/bin/clang++ -std=c++20 -O2 -mmacosx-version-min=14.4 tools/macos/memprobe.cpp -o build/macprobe/memprobe
// Run:   build/macprobe/memprobe signal    and    build/macprobe/memprobe mach
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <os/os_sync_wait_on_address.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using u8 = uint8_t; using u32 = uint32_t; using u64 = uint64_t;
static u8* g_mem; static const u64 ALL = (1ull << 32) + 0x10000;
static bool g_mach;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf(" (errno %d %s)\n", errno, strerror(errno)); exit(1); } } while (0)
static double now_us() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- page states for C/D, as in watch.cpp
enum : u8 { FREE, ARMED, GPU };
static const u32 PAGES = 1u << 20; static u8 state[PAGES];
static std::mutex lock; static std::condition_variable served;
static std::atomic<u64> faults_write{0}, faults_read{0}, faults_wrong_kind{0};
static std::atomic<int> expect_write{-1}; // -1: don't check
static void prot(u32 p, u32 n, int how) { CHECK(!mprotect(g_mem + ((u64)p << 12), (u64)n << 12, how), "mprotect %X", p); }

// Mach deferred replies for D
struct Pending { mach_msg_header_t head; u32 page; };
static std::vector<Pending> pending;
static void send_reply(const mach_msg_header_t& req, kern_return_t rc);

// The shared decision: returns 1 = continue, 0 = not ours, 2 = (Mach only) parked until the page is served
static int on_fault(u64 addr, bool write, const mach_msg_header_t* mreq) {
    u64 a = addr - (u64)g_mem; if (a >= 1ull << 32) return 0;
    u32 p = (u32)(a >> 12);
    int ew = expect_write.load(); if (ew >= 0 && ew != (int)write) faults_wrong_kind++;
    std::unique_lock g(lock);
    if (state[p] == GPU) {
        faults_read++;
        if (mreq) { pending.push_back({ *mreq, p }); return 2; } // the faulting thread stays stopped in the kernel; no thread blocks here
        served.wait(g, [&] { return state[p] != GPU; });          // signal: the faulting thread waits in its own handler
        return 1;
    }
    if (state[p] == ARMED && write) { faults_write++; prot(p, 1, PROT_READ | PROT_WRITE); state[p] = FREE; return 1; }
    return 0;
}
static void gpu_release(u32 p) { // the "queue thread" hands a page back
    std::vector<Pending> wake;
    { std::lock_guard g(lock); state[p] = FREE; prot(p, 1, PROT_READ | PROT_WRITE);
      for (size_t i = 0; i < pending.size();) if (pending[i].page == p) { wake.push_back(pending[i]); pending.erase(pending.begin() + i); } else i++; }
    served.notify_all();
    for (auto& w : wake) send_reply(w.head, KERN_SUCCESS);
}

// ---- signal handler
static void on_signal(int sig, siginfo_t* si, void* uc_) {
    auto* uc = (ucontext_t*)uc_; bool write = uc->uc_mcontext->__es.__err & 2; // x86 page fault error code, bit 1 = write
    if (on_fault((u64)si->si_addr, write, nullptr) == 1) return;
    signal(sig, SIG_DFL); // not ours: crash for real
}

// ---- Mach exception handler (mach_exception_raise, EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES)
#pragma pack(push, 4)
struct ExcRequest { mach_msg_header_t head; mach_msg_body_t body; mach_msg_port_descriptor_t thread, task; NDR_record_t ndr; exception_type_t exc; mach_msg_type_number_t ncode; int64_t code[2]; };
struct ExcReply { mach_msg_header_t head; NDR_record_t ndr; kern_return_t rc; };
#pragma pack(pop)
static mach_port_t exc_port;
static void send_reply(const mach_msg_header_t& req, kern_return_t rc) {
    ExcReply r{}; r.head.msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(req.msgh_bits), 0); r.head.msgh_remote_port = req.msgh_remote_port;
    r.head.msgh_size = sizeof r; r.head.msgh_id = req.msgh_id + 100; r.ndr = NDR_record; r.rc = rc;
    kern_return_t k = mach_msg(&r.head, MACH_SEND_MSG, sizeof r, 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL); CHECK(k == KERN_SUCCESS, "reply %d", k);
}
static void mach_server() {
    pthread_setname_np("exc");
    for (;;) {
        union { ExcRequest req; u8 buf[1024]; } m;
        kern_return_t k = mach_msg(&m.req.head, MACH_RCV_MSG, 0, sizeof m, exc_port, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL); CHECK(k == KERN_SUCCESS, "recv %d", k);
        thread_t th = m.req.thread.name;
        x86_exception_state64_t es; mach_msg_type_number_t n = x86_EXCEPTION_STATE64_COUNT;
        k = thread_get_state(th, x86_EXCEPTION_STATE64, (thread_state_t)&es, &n); CHECK(k == KERN_SUCCESS, "get_state %d", k);
        int r = m.req.exc == EXC_BAD_ACCESS ? on_fault((u64)m.req.code[1], es.__err & 2, &m.req.head) : 0;
        mach_port_deallocate(mach_task_self(), th); mach_port_deallocate(mach_task_self(), m.req.task.name);
        if (r != 2) send_reply(m.req.head, r == 1 ? KERN_SUCCESS : KERN_FAILURE);
    }
}

int main(int argc, char** argv) {
    g_mach = argc > 1 && !strcmp(argv[1], "mach");
    printf("mode: %s\n", g_mach ? "Mach exception port" : "signal handler");

    // A. reservation
    g_mem = (u8*)mmap(nullptr, ALL, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0); CHECK(g_mem != MAP_FAILED, "reserve");
    CHECK(!mprotect(g_mem + 0x10000, 0x100000, PROT_READ | PROT_WRITE), "commit"); g_mem[0x10000] = 1; g_mem[0x10FFFF] = 2;
    CHECK(!mprotect(g_mem + 0x20000000, 0x10000000, PROT_READ | PROT_WRITE), "commit 256 MB heap");
    printf("A ok: 4 GiB + 64 KiB reserved at %p, commit by mprotect works\n", g_mem);

    // B. shared views
    char name[64]; snprintf(name, sizeof name, "/kzprobe.%d", getpid());
    int fd = shm_open(name, O_CREAT | O_RDWR | O_EXCL, 0600); CHECK(fd >= 0, "shm_open"); shm_unlink(name); CHECK(!ftruncate(fd, 0x100000), "ftruncate");
    u8* v1 = (u8*)mmap(g_mem + 0x30000000, 0x100000, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0); CHECK(v1 == g_mem + 0x30000000, "view 1");
    u8* v2 = (u8*)mmap(g_mem + 0x40010000, 0x100000, PROT_READ, MAP_SHARED | MAP_FIXED, fd, 0); CHECK(v2 == g_mem + 0x40010000, "view 2 (read-only, 64 KiB aligned)");
    CHECK(v2[0x1234] == 0, "shared memory starts zeroed"); v1[0x1234] = 0x5A; CHECK(v2[0x1234] == 0x5A, "views share pages");
    CHECK(mmap(v2, 0x100000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == v2, "unmap view 2 back to reserved");
    v1[0x10] = 7; CHECK(v1[0x10] == 7, "view 1 still alive");
    CHECK(mmap(v1, 0x100000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == v1, "unmap view 1"); close(fd);
    // the same with mach_vm_remap (no fd; works on any committed range)
    mach_vm_address_t dst = (mach_vm_address_t)(g_mem + 0x50000000); vm_prot_t cur, max;
    kern_return_t k = mach_vm_remap(mach_task_self(), &dst, 0x10000, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(), (mach_vm_address_t)(g_mem + 0x10000), FALSE, &cur, &max, VM_INHERIT_NONE);
    CHECK(k == KERN_SUCCESS, "mach_vm_remap %d", k); g_mem[0x10010] = 0x77; CHECK(g_mem[0x50000010] == 0x77, "remap shares pages");
    printf("B ok: shm object mapped at two guest addresses (one read-only), unmapped back to reservation; mach_vm_remap aliasing works too\n");

    // install the handler
    if (g_mach) {
        CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &exc_port) == KERN_SUCCESS, "port");
        CHECK(mach_port_insert_right(mach_task_self(), exc_port, exc_port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS, "right");
        k = task_set_exception_ports(mach_task_self(), EXC_MASK_BAD_ACCESS, exc_port, EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES, THREAD_STATE_NONE); CHECK(k == KERN_SUCCESS, "set ports %d", k);
        std::thread(mach_server).detach();
    } else {
        struct sigaction sa{}; sa.sa_sigaction = on_signal; sa.sa_flags = SA_SIGINFO; sigemptyset(&sa.sa_mask);
        sigaction(SIGBUS, &sa, nullptr); sigaction(SIGSEGV, &sa, nullptr);
    }

    // C. write-watch fault cost: arm N pages read-only, write each once
    const u32 base = 0x20000000 >> 12, N = 20000;
    for (int round = 0; round < 3; round++) {
        { std::lock_guard g(lock); prot(base, N, PROT_READ); memset(state + base, ARMED, N); }
        expect_write = 1; u64 before = faults_write;
        double t0 = now_us(); for (u32 i = 0; i < N; i++) g_mem[((u64)(base + i) << 12) + 8] = (u8)i; double t1 = now_us();
        CHECK(faults_write - before == N, "expected %u write faults, got %llu", N, faults_write - before);
        printf("C round %d: %u write faults, %.2f us each (fault + handler + mprotect + resume)\n", round, N, (t1 - t0) / N);
    }
    double t0 = now_us(); for (u32 i = 0; i < N; i++) prot(base + i, 1, PROT_READ); double t1 = now_us();
    printf("C   mprotect alone: %.2f us per 4 KiB page\n", (t1 - t0) / N);
    prot(base, N, PROT_READ | PROT_WRITE); memset(state + base, FREE, N);

    // E. read vs write: a read of an ARMED page must not count as a write (it doesn't fault); a GPU page read is a read
    expect_write = 0;
    // D. threads touching GPU-owned pages block until the queue thread serves them; 6 threads (as the SPU workers), 50 rounds
    const int T = 6, ROUNDS = 50; std::atomic<int> done{0}; std::vector<double> waits(T * ROUNDS);
    const u32 gp = 0x21000000 >> 12;
    for (int r = 0; r < ROUNDS; r++) {
        { std::lock_guard g(lock); for (int t = 0; t < T; t++) { state[gp + t] = GPU; prot(gp + t, 1, PROT_NONE); } }
        std::vector<std::thread> th;
        for (int t = 0; t < T; t++) th.emplace_back([&, t] {
            double a = now_us(); volatile u8 v = g_mem[((u64)(gp + t) << 12) + 64]; double b = now_us();
            CHECK(v == (u8)(r + t), "thread %d read %u, the GPU wrote %u", t, v, (u8)(r + t)); waits[r * T + t] = b - a; done++; });
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        for (int t = 0; t < T; t++) { // the GPU finishes: the queue thread writes through its own mapping (here: open, write) and releases
            { std::lock_guard g(lock); prot(gp + t, 1, PROT_READ | PROT_WRITE); g_mem[((u64)(gp + t) << 12) + 64] = (u8)(r + t); }
            gpu_release(gp + t);
        }
        for (auto& x : th) x.join();
    }
    double mx = 0, sum = 0; for (double w : waits) { mx = std::max(mx, w); sum += w; }
    printf("D ok: %d threads x %d rounds blocked on GPU pages and resumed with the GPU's data; wait avg %.0f us, max %.0f us (2 ms hold)\n", T, ROUNDS, sum / waits.size(), mx);
    printf("E %s: read/write told apart from the x86 page-fault error code (%llu wrong)\n", faults_wrong_kind ? "FAIL" : "ok", faults_wrong_kind.load());

    // F. os_sync_wait_on_address
    std::atomic<u32> word{0}; std::thread w([&] { while (word.load() == 0) os_sync_wait_on_address(&word, 0, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE); });
    std::this_thread::sleep_for(std::chrono::milliseconds(5)); double f0 = now_us(); word = 1; os_sync_wake_by_address_all(&word, 4, OS_SYNC_WAKE_BY_ADDRESS_NONE); w.join(); double f1 = now_us();
    printf("F ok: os_sync_wait_on_address / wake works (wake to join %.0f us)\n", f1 - f0);
    return faults_wrong_kind ? 1 : 0;
}
