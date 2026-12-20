#include "pch.h"
#include "cull_view.h"

#include "hw_breakpoint.h"
#include "core/debug_log.h"

#include <cameraunlock/hooks/hw_breakpoint.h>

namespace NMSHT {

namespace {

uintptr_t g_testAddr = 0;
int g_stateReg = 0;
std::uint32_t g_drawn = 0;
std::uint32_t g_cull = 0;
volatile long g_hits = 0;

constexpr int kSlot = kSlotCullView;
constexpr DWORD kRearmIntervalMs = 2000;

LONG CALLBACK OnCullTest(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT* ctx = info->ContextRecord;
    // DR6 can be cleared while the exception is pending, so the hit is told by
    // the armed execute slot and the faulting instruction, as the commit hook
    // tells its own: declining it would leave a single step nobody handles.
    static_assert(kSlot == 3, "the register read below is Dr3");
    const std::uint64_t field = (0xFull << (16 + 4 * kSlot)) | (1ull << (2 * kSlot));
    const std::uint64_t armed = 1ull << (2 * kSlot);
    if (ctx->Rip != g_testAddr || ctx->Dr3 != g_testAddr ||
        reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress) != g_testAddr ||
        (ctx->Dr7 & field) != armed) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    ctx->Dr6 &= ~Dr6BitFor(kSlot);
    InterlockedIncrement(&g_hits);
    CullWithDrawnView(reinterpret_cast<std::uint8_t*>(
                          cameraunlock::hooks::hw_breakpoint::GeneralRegister(*ctx, g_stateReg)),
                      g_drawn, g_cull);
    ctx->EFlags |= kEFlagsResumeFlag;
    return EXCEPTION_CONTINUE_EXECUTION;
}

void ArmThread() {
    if (AddVectoredExceptionHandler(1, OnCullTest) == nullptr) {
        HT_LOG("ERROR: the cull camera hook could not install its exception handler, "
               "so scenery can pop at the edges of a hard head turn.");
        return;
    }
    bool announced = false;
    for (;;) {
        const int n = SetBreakpointOnAllThreads(kSlot, g_testAddr, BreakKind::Execute, true);
        if (!announced) {
            HT_LOG("Culling: hook armed at RVA 0x%08llX on %d threads. Where it is hit the "
                   "scene is culled with the head-tracked camera it is drawn from.",
                   (unsigned long long)(g_testAddr - reinterpret_cast<uintptr_t>(
                                            GetModuleHandleW(nullptr))),
                   n);
            announced = true;
        }
        Sleep(kRearmIntervalMs);
    }
}

}  // namespace

void InstallCullView(std::uint32_t testRva, int stateReg, std::uint32_t drawnFromState,
                     std::uint32_t cullFromState) {
    g_testAddr = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + testRva;
    g_stateReg = stateReg;
    g_drawn = drawnFromState;
    g_cull = cullFromState;
    std::thread(ArmThread).detach();
}

std::uint64_t CullViewCount() {
    return static_cast<std::uint64_t>(InterlockedCompareExchange(&g_hits, 0, 0));
}

}  // namespace NMSHT
