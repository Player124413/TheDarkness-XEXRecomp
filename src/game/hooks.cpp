#include <windows.h>
#include <atomic>
#include <chrono>

#include "xdk/hle.h"

PPC_EXTERN_FUNC(__imp__sub_822360B8);
PPC_FUNC(sub_822360B8) {
    uint32_t from = uint32_t(ctx.lr);
    __imp__sub_822360B8(ctx, base);
    if (from == SYM_Job_PumpReturn) Sleep(1);
}

namespace {
constexpr uint32_t kTaken = 0x01000000;  // 1, big-endian

void TakeSpinlock(uint8_t* base, uint32_t lock) {
    auto& word = *reinterpret_cast<std::atomic<uint32_t>*>(base + lock);
    for (uint32_t spins = 0;; spins++) {
        uint32_t free = 0;
        if (word.load(std::memory_order_relaxed) == 0 &&
            word.compare_exchange_weak(free, kTaken, std::memory_order_acquire, std::memory_order_relaxed))
            return;
        if (spins < 64) YieldProcessor();
        else if (spins < 128) SwitchToThread();
        else kernel::SleepHost(50000);
    }
}
}  // namespace

PPC_FUNC(sub_820CB5C0) {
    const uint32_t release = SYM_Spin_GuardRelease;
    uint32_t guard = uint32_t(ctx.r[3]), lock = uint32_t(ctx.r[4]);
    TakeSpinlock(base, lock);
    kernel::W32(guard, lock);
    kernel::W32(guard + 4, release);
    ctx.r[11] = release;
}

PPC_FUNC(sub_82170478) {
    uint32_t lock = uint32_t(ctx.r[3]);
    uint32_t self = kernel::R32(kernel::R32(uint32_t(ctx.r[13]) + 256) + 332);  // 828A7CF8, the thread's id
    if (kernel::R32(lock + 4) == self) {
        kernel::W32(lock + 8, kernel::R32(lock + 8) + 1);
    } else {
        TakeSpinlock(base, lock);
        kernel::W32(lock + 4, self);
        kernel::W32(lock + 8, 1);
    }
    ctx.r[3] = self;
}

// the same spinlock written inline in the job batch 8222CFA8 ([[hook]] in config/game.toml): the lock in r7 at 8222D6FC, in r6 at 8222E270; the code after reads r5 as the word's old value, 0

bool TakeJobLockA(PPCContext& ctx, uint8_t* base) {
    TakeSpinlock(base, uint32_t(ctx.r[7]));
    ctx.r[5] = 0;
    ctx.r[11] = 0;
    return true;
}

bool TakeJobLockB(PPCContext& ctx, uint8_t* base) {
    TakeSpinlock(base, uint32_t(ctx.r[6]));
    ctx.r[5] = 0;
    return true;
}

PPC_EXTERN_FUNC(__imp__sub_822322A8);
PPC_EXTERN_FUNC(__imp__sub_828A9F20);
PPC_FUNC(sub_821F1548) {
    uint32_t id = uint32_t(ctx.r[3]) & 0xFFFF;
    uint32_t loader = kernel::R32(kernel::R32(SYM_Loader_Global) + 64) + 128;
    uint32_t queue = loader + 384;
    uint32_t sp = uint32_t(ctx.r[1]);
    ctx.r[1] = sp - 112;
    for (uint32_t spins = 0;; ) {
        if (!kernel::R8(kernel::R32(loader)) || id == 0xFFFF ||
            !kernel::R8(kernel::R32(loader + 396) + id))  // its count of pending loads
            break;
        if (kernel::R16(queue + 34) == kernel::R16(queue + 32) || !kernel::R8(kernel::R32(loader))) {
            _ReadWriteBarrier();  // the reads above come back from memory each pass
            if (++spins < 64) YieldProcessor();
            else if (spins < 1024) SwitchToThread();
            else Sleep(1);
            continue;
        }
        spins = 0;
        ctx.r[3] = queue;
        ctx.r[4] = 0;
        ctx.r[5] = 1;
        ctx.lr = SYM_Loader_RunJobReturn;
        __imp__sub_822322A8(ctx, base);
        if (kernel::R16(queue + 34) != kernel::R16(queue + 32)) continue;
        ctx.r[3] = kernel::R32(kernel::R32(loader) + 20);
        ctx.lr = SYM_Loader_WaitReturn;
        __imp__sub_828A9F20(ctx, base);
    }
    ctx.r[1] = sp;
}

PPC_EXTERN_FUNC(__imp__sub_828A7CF0);
PPC_FUNC(sub_828A7CF0) {
    uint32_t from = uint32_t(ctx.lr);
    if (uint32_t(ctx.r[3]) == 1 && from == SYM_Sleep_LoaderRead) {
        uint32_t request = uint32_t(ctx.r[26]), lock = uint32_t(ctx.r[30]); // the read (r26) is done as the loop at 822068D8 tests it: its I/O object's error (60) or result (52) set, or its pending count (16) back to 0 while not deferred (56); without one, the lock's byte 102 clear
        auto ready = [&] {
            if (kernel::R32(request + 8)) return true;
            uint32_t io = kernel::R32(request);
            if (!io) return kernel::R8(lock + 102) == 0;
            if (kernel::R32(io + 60) || kernel::R32(io + 52)) return true;
            if (kernel::R32(io + 56)) return false;
            return kernel::R32(io + 16) == 0;
        };
        auto t0 = std::chrono::steady_clock::now();
        if (ready()) {
            ::SwitchToThread();
        } else {
            while (!ready()) {
                if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(1)) {
                    kernel::SleepHost(250000);
                    break;
                }
                ::SwitchToThread();
            }
        }
        ctx.r[3] = 0;
        return;
    }
    if (uint32_t(ctx.r[3]) == 1 && (from == SYM_Sleep_JobWait || from == SYM_Sleep_LoaderWait)) {
        kernel::SleepHost(250000);
        ctx.r[3] = 0;
        return;
    }
    __imp__sub_828A7CF0(ctx, base);
}
