#include "pch.h"
#include "build_resolver.h"

#include "core/debug_log.h"

#include <cstdarg>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include <cameraunlock/diagnostics/fail.h>
#include <cameraunlock/memory/pe_fingerprint.h>
#include <cameraunlock/memory/x64_analysis.h>
#include <cameraunlock/memory/x86_decode.h>

namespace NMSHT {

namespace {

namespace pe = cameraunlock::memory::pe;
namespace x64 = cameraunlock::memory::x64;
using cameraunlock::memory::DecodeX64;
using cameraunlock::memory::Insn;

// Registers by encoding number.
constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kRsi = 6, kR10 = 10;

constexpr int kRows = 5;
constexpr std::int64_t kRowBytes = 0x10;

std::string Fmt(const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return buf;
}

// Up to `max` instructions from `rva`, stopping at the end of .text or where
// the decoder cannot go on.
std::vector<Insn> Decode(const pe::Image& img, std::uint32_t rva, int max) {
    std::vector<Insn> out;
    const pe::Section& text = img.Text();
    while (static_cast<int>(out.size()) < max && text.Contains(rva)) {
        Insn in;
        if (!DecodeX64(img.At(rva), text.rva + text.size - rva, rva, in)) break;
        out.push_back(in);
        rva += in.len;
    }
    return out;
}

// Every instruction of the function starting at `root`, part by part.
std::vector<Insn> FunctionCode(const pe::Image& img, std::uint32_t root) {
    std::vector<Insn> out;
    for (const auto& [begin, end] : img.Parts(root)) {
        std::uint32_t rva = begin;
        while (rva < end) {
            Insn in;
            if (!DecodeX64(img.At(rva), end - rva, rva, in)) break;
            out.push_back(in);
            rva += in.len;
        }
    }
    return out;
}

bool IsRet(const Insn& in);

// A function's own instructions, `max` at most: every part of it where it has
// unwind data, and up to its first `ret` where it has none (a leaf). Never the
// function the linker put after it, where the same shapes mean something else.
std::vector<Insn> Body(const pe::Image& img, std::uint32_t fn, int max) {
    std::vector<Insn> out;
    if (img.RootOf(fn) == fn) {
        out = FunctionCode(img, fn);
        if (static_cast<int>(out.size()) > max) out.resize(static_cast<std::size_t>(max));
        return out;
    }
    for (const Insn& in : Decode(img, fn, max)) {
        out.push_back(in);
        if (IsRet(in)) break;
    }
    return out;
}

bool IsCallRel(const Insn& in) { return in.map == 0 && in.opcode == 0xE8 && in.relative; }
bool IsRet(const Insn& in) { return in.map == 0 && in.opcode == 0xC3; }
// call qword [base + disp]
bool IsCallThrough(const Insn& in, int base) {
    return in.map == 0 && in.opcode == 0xFF && in.has_modrm && in.reg == 2 && in.IsMem(base);
}
// lea r64, [mem]
bool IsLea(const Insn& in, int dst) {
    return in.map == 0 && in.opcode == 0x8D && in.rex_w && in.reg == dst && in.HasMemory();
}
// mov r64, [rip + d], and where it points.
bool IsRipLoad(const Insn& in, int dst, std::uint32_t& target) {
    if (!(in.map == 0 && in.opcode == 0x8B && in.rex_w && in.reg == dst && in.IsRipRelative())) return false;
    target = in.RipTarget();
    return true;
}
// add r64, imm32
bool IsAddImm(const Insn& in, int reg, std::uint32_t& imm) {
    if (!(in.map == 0 && in.opcode == 0x81 && in.has_modrm && in.mod == 3 && in.reg == 0 && in.rm == reg &&
          in.rex_w && in.has_imm)) return false;
    imm = static_cast<std::uint32_t>(in.imm);
    return true;
}
// cmp byte [base + disp], imm8
bool IsCmpByteMem(const Insn& in, int base) {
    return in.map == 0 && in.opcode == 0x80 && in.has_modrm && in.reg == 7 && in.IsMem(base) && in.has_imm;
}
// A legacy packed-single SSE form with a memory operand on an object: 0F `op`
// [base + disp], no prefix, no index, not the stack and not a global.
bool IsSseOnObject(const Insn& in, std::uint8_t op) {
    return in.map == 1 && in.opcode2 == op && !in.vex && in.rep == 0 && !in.opsize16 && in.HasMemory() &&
           in.index == Insn::kNone && in.base != kRsp && in.base != Insn::kRip;
}
constexpr std::uint8_t kMovupsLoad = 0x10, kMovupsStore = 0x11, kSubps = 0x5C;

bool FindVtable(const pe::Image& img, const char* cls, std::uint32_t& vtable, std::string& why) {
    cameraunlock::diagnostics::Fail fail(why);
    return x64::FindVtable(img, x64::MangledClass(cls), vtable, fail);
}

// The function in slot `i` of the vtable at `vtable`, or 0 when the slot does
// not point into .text, which is where a vtable ends.
std::uint32_t Slot(const pe::Image& img, std::uint32_t vtable, int i) {
    const std::uint32_t at = vtable + static_cast<std::uint32_t>(i) * 8u;
    if (!img.Has(at, 8)) return 0;
    const std::optional<std::uint32_t> rva = img.RvaOf(img.U64(at));
    return rva && img.Text().Contains(*rva) ? *rva : 0;
}

constexpr int kMaxSlots = 256;

std::vector<std::uint32_t> Slots(const pe::Image& img, std::uint32_t vtable) {
    std::vector<std::uint32_t> out;
    for (int i = 0; i < kMaxSlots; ++i) {
        const std::uint32_t fn = Slot(img, vtable, i);
        if (fn == 0) break;
        out.push_back(fn);
    }
    return out;
}

// The distinct functions of a class's vtable.
bool SlotFunctions(const pe::Image& img, const char* cls, std::set<std::uint32_t>& out, std::string& why) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, cls, vtable, why)) return false;
    for (const std::uint32_t fn : Slots(img, vtable)) out.insert(fn);
    return true;
}

// ---------------------------------------------------------------------------
// The camera manager.
//
// Slot 9 of cGcCameraManager hands back the live camera, a choice between the
// two the manager holds by its selector byte:
//
//     cmp byte [rcx + selector], 0
//     lea rdx, [rcx + second] ; lea rax, [rcx + first]   (either order)
//     cmovne rax, rdx ; ret
//
// It has been slot 9 on every build, which is why it is the anchor and the
// shape is the check. The copy accessor is the slot from 10 on that calls it,
// `call [rax + 0x48]`: September 2026 put a second copy accessor ahead of it and
// moved it from slot 10 to 11 without changing that. The weapon accessor is the
// bare `lea rax, [rcx + first]; ret`, the first camera whatever the selector.
// ---------------------------------------------------------------------------

constexpr int kLiveSlot = 9;
constexpr int kLastAccessorSlot = 20;

struct LiveCameras {
    std::uint32_t selector = 0, first = 0, second = 0;
};

bool LiveAccessorShape(const pe::Image& img, std::uint32_t fn, LiveCameras& out) {
    const std::vector<Insn> in = Body(img, fn, 5);
    if (in.size() < 5) return false;
    if (!IsCmpByteMem(in[0], kRcx) || in[0].imm != 0) return false;
    std::optional<std::uint32_t> first, second;
    for (int i = 1; i <= 2; ++i) {
        if (IsLea(in[i], kRax) && in[i].IsMem(kRcx)) first = static_cast<std::uint32_t>(in[i].disp);
        else if (IsLea(in[i], kRdx) && in[i].IsMem(kRcx)) second = static_cast<std::uint32_t>(in[i].disp);
    }
    const Insn& cmov = in[3];
    const bool cmovneRaxRdx = cmov.map == 1 && cmov.opcode2 == 0x45 && cmov.has_modrm && cmov.mod == 3 &&
                              cmov.reg == kRax && cmov.rm == kRdx;
    if (!first || !second || !cmovneRaxRdx || !IsRet(in[4])) return false;
    out = {static_cast<std::uint32_t>(in[0].disp), *first, *second};
    return true;
}

bool ResolveCameraManager(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    std::uint32_t vtable = 0;
    std::string why;
    if (!FindVtable(img, "cGcCameraManager", vtable, why)) {
        notes.push_back("no cGcCameraManager vtable: " + why);
        return false;
    }
    const std::vector<std::uint32_t> slots = Slots(img, vtable);
    if (static_cast<int>(slots.size()) <= kLiveSlot + 1) {
        notes.push_back(Fmt("cGcCameraManager's vtable has only %zu entries", slots.size()));
        return false;
    }
    LiveCameras live;
    if (!LiveAccessorShape(img, slots[kLiveSlot], live)) {
        notes.push_back(Fmt("cGcCameraManager slot %d (RVA 0x%08X) no longer picks one of two cameras by a "
                            "selector byte", kLiveSlot, slots[kLiveSlot]));
        return false;
    }

    int copySlot = -1, weaponSlot = -1;
    for (int s = kLiveSlot + 1; s < static_cast<int>(slots.size()) && s < kLastAccessorSlot; ++s) {
        const std::vector<Insn> in = Body(img, slots[s], 32);
        if (copySlot < 0) {
            for (const Insn& x : in) {
                if (IsRet(x)) break;
                if (IsCallThrough(x, kRax) && x.disp == kLiveSlot * 8) {
                    copySlot = s;
                    break;
                }
            }
        }
        if (weaponSlot < 0 && in.size() >= 2 && IsLea(in[0], kRax) && in[0].IsMem(kRcx) &&
            static_cast<std::uint32_t>(in[0].disp) == live.first && IsRet(in[1])) {
            weaponSlot = s;
        }
    }
    if (copySlot < 0) {
        notes.push_back("no cGcCameraManager slot calls the live camera accessor");
        return false;
    }

    p.activeTransformVfunc = kLiveSlot;
    p.copyTransformVfunc = copySlot;
    p.cameraTransformRva = slots[copySlot];
    p.weaponCameraRva = weaponSlot < 0 ? 0u : slots[weaponSlot];
    notes.push_back(Fmt("cGcCameraManager: live camera slot %d picks manager+0x%X or +0x%X by the byte at +0x%X; "
                        "copy accessor slot %d (RVA 0x%08X); weapon accessor %s",
                        kLiveSlot, live.first, live.second, live.selector, copySlot, p.cameraTransformRva,
                        weaponSlot < 0 ? "not found, so the multitool is not decoupled"
                                       : Fmt("slot %d (RVA 0x%08X)", weaponSlot, p.weaponCameraRva).c_str()));
    return true;
}

// ---------------------------------------------------------------------------
// The engine's own camera world-to-screen helper, which is where four values
// come from at once:
//
//     movss xmm6, [rip + scale]   ; the global camera FOV scale
//     mulss xmm6, [rax + D1]      ; that camera's own FOV field
//     ...
//     lea   r8,   [rax + D2]      ; the rows it hands the projection
//
// D1 - D2 has been 0xA0 on every build: June is 0xB0/0x10, every later build
// 0xF0/0x50. That difference is the check that the two displacements came from
// one camera object. The two globals it loads just before are the globals
// block and the graphics manager, in that order.
// ---------------------------------------------------------------------------

struct HelperReads {
    std::uint32_t scale, field, rows, globals, graphics;
    bool operator==(const HelperReads& o) const {
        return scale == o.scale && field == o.field && rows == o.rows && globals == o.globals &&
               graphics == o.graphics;
    }
};

constexpr std::uint32_t kMulssWithin = 0x30, kRowsWithin = 0x50, kLoadsBefore = 0x80;
constexpr std::uint32_t kFovPastRows = 0xA0;

std::optional<HelperReads> ReadHelper(const pe::Image& img, std::uint32_t movss) {
    const pe::Section& text = img.Text();
    const std::uint8_t kMulssRax[] = {0xF3, 0x0F, 0x59, 0xB0};  // mulss xmm6, [rax + d32]
    std::uint32_t mulss = 0;
    for (std::uint32_t i = movss + 8; i < movss + kMulssWithin && text.Contains(i, 8); ++i) {
        if (std::memcmp(img.At(i), kMulssRax, sizeof(kMulssRax)) == 0) {
            mulss = i;
            break;
        }
    }
    if (mulss == 0) return std::nullopt;
    const std::uint32_t field = img.U32(mulss + 4);

    std::optional<std::uint32_t> rows;
    for (std::uint32_t i = mulss + 8; i < mulss + kRowsWithin && text.Contains(i, 7); ++i) {
        // lea r8, [rax + d32] or [rax + d8]
        if (img.U8(i) != 0x4C || img.U8(i + 1) != 0x8D) continue;
        if (img.U8(i + 2) == 0x80) rows = img.U32(i + 3);
        else if (img.U8(i + 2) == 0x40) rows = img.U8(i + 3);
        else continue;
        break;
    }
    if (!rows || field < *rows || field - *rows != kFovPastRows) return std::nullopt;

    // mov r64, [rip + d]: the first two distinct targets. Which registers take
    // them differs between the Steam and Game Pass compilers, so any register.
    std::vector<std::uint32_t> loads;
    for (std::uint32_t i = movss > kLoadsBefore ? movss - kLoadsBefore : 0; i < movss; ++i) {
        if (!text.Contains(i, 7)) continue;
        if (img.U8(i) != 0x48 || img.U8(i + 1) != 0x8B || (img.U8(i + 2) & 0xC7) != 0x05) continue;
        const std::uint32_t target = pe::Rel32(img, i + 3);
        if (loads.size() < 2 && (loads.empty() || loads[0] != target)) loads.push_back(target);
    }
    if (loads.size() != 2) return std::nullopt;
    return HelperReads{pe::Rel32(img, movss + 4), field, *rows, loads[0], loads[1]};
}

bool ResolveFovHelper(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    const std::uint8_t kMovssRip[] = {0xF3, 0x0F, 0x10, 0x35};  // movss xmm6, [rip + d]
    std::optional<HelperReads> found;
    std::uint32_t at = 0;
    for (const std::uint32_t movss : img.Find(img.Text(), kMovssRip, sizeof(kMovssRip))) {
        const std::optional<HelperReads> h = ReadHelper(img, movss);
        if (!h) continue;
        // The engine has more than one helper of this shape. Two that read
        // different things leave which is the camera's a guess.
        if (found && !(*found == *h)) {
            notes.push_back(Fmt("two camera projection helpers disagree (RVA 0x%08X and 0x%08X)", at, movss));
            return false;
        }
        if (!found) {
            found = h;
            at = movss;
        }
    }
    if (!found) {
        notes.push_back("no camera projection helper reads the FOV scale, the camera's field and its rows");
        return false;
    }
    p.fovScaleRva = found->scale;
    p.cameraFovFromTransform = found->field;
    p.renderRowsFromTransform = found->rows;
    p.gameGlobalsPtrRva = found->globals;
    p.gfxManagerPtrRva = found->graphics;
    notes.push_back(Fmt("camera projection helper at RVA 0x%08X: FOV at camera+0x%X scaled by RVA 0x%08X, render "
                        "rows at camera+0x%X, globals pointer RVA 0x%08X, graphics manager pointer RVA 0x%08X",
                        at, found->field, found->scale, found->rows, found->globals, found->graphics));
    return true;
}

// ---------------------------------------------------------------------------
// The camera commits, which are the addresses this mod writes through.
// ---------------------------------------------------------------------------

struct CommitSite {
    std::uint32_t rva;
    int cameraReg;
    std::uint32_t function;
};

// Every commit in the image, each once.
std::vector<CommitSite> CommitSites(const pe::Image& img) {
    std::vector<CommitSite> out;
    std::set<std::uint32_t> seen;
    const pe::Section& text = img.Text();
    const std::uint32_t end = text.rva + text.size;
    for (std::uint32_t i = text.rva; i + 10 <= end; ++i) {
        CommitGate gate;
        if (!MatchCommitGate(img.At(i), end - i, i, gate)) continue;
        // The gate and the instruction after the stores belong to one function.
        const std::uint32_t function = img.RootOf(gate.after);
        if (function == 0 || img.RootOf(i) != function) continue;
        if (seen.insert(gate.after).second) out.push_back({gate.after, gate.cameraReg, function});
    }
    return out;
}

BuildProfile::CommitCameraReg CameraRegOf(int reg) {
    if (reg == kRcx) return BuildProfile::CommitCameraReg::Rcx;
    if (reg == kRsi) return BuildProfile::CommitCameraReg::Rsi;
    return BuildProfile::CommitCameraReg::None;
}

// The commits that sit in one of `cls`'s own functions.
std::vector<CommitSite> CommitsOf(const pe::Image& img, const std::vector<CommitSite>& all, const char* cls,
                                  std::string& why) {
    std::set<std::uint32_t> functions;
    std::vector<CommitSite> out;
    if (!SlotFunctions(img, cls, functions, why)) return out;
    for (const CommitSite& s : all) {
        if (functions.count(s.function)) out.push_back(s);
    }
    return out;
}

// The first-person behaviour's commit is the one that matters: the Steam image
// inlines the row write into each camera behaviour's update, so that is the
// copy that runs while the player looks through their own eyes. The third-person
// cameras share one update on every Steam build seen, so the first of their
// classes that holds a commit carries all three.
//
// The Game Pass image does not inline it: every behaviour calls one shared
// writer, so no commit sits in a behaviour's own function. That writer's gated
// block is the last thing it does, so its jump lands on the writer's own `ret`.
// Measured on the September 2026 Game Pass images, where exactly one gate in
// the binary does that and it is the address their profiles pin. Not measured
// on a later Game Pass build.
bool ResolveCommits(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes, bool& sharedWriter) {
    sharedWriter = false;
    const std::vector<CommitSite> all = CommitSites(img);
    std::string why;
    const std::vector<CommitSite> first = CommitsOf(img, all, "cGcCameraBehaviourFirstPerson", why);
    if (!why.empty()) {
        notes.push_back("no cGcCameraBehaviourFirstPerson vtable: " + why);
        return false;
    }
    if (first.size() > 1) {
        notes.push_back(Fmt("cGcCameraBehaviourFirstPerson's functions hold %zu camera commits, not one",
                            first.size()));
        return false;
    }
    if (first.empty()) {
        std::vector<CommitSite> shared;
        for (const CommitSite& s : all) {
            if (img.U8(s.rva) == 0xC3) shared.push_back(s);
        }
        if (shared.size() != 1) {
            notes.push_back(Fmt("none of the %zu camera commits in this image sits in "
                                "cGcCameraBehaviourFirstPerson, and %zu of them end a shared writer, not one",
                                all.size(), shared.size()));
            return false;
        }
        // Nothing but the camera register ties this writer to the camera, so a
        // register the commit hook cannot read is not good enough here.
        if (CameraRegOf(shared[0].cameraReg) == BuildProfile::CommitCameraReg::None) {
            notes.push_back(Fmt("the one shared writer at RVA 0x%08X holds its camera in register %d, which the "
                                "commit hook does not read", shared[0].rva, shared[0].cameraReg));
            return false;
        }
        sharedWriter = true;
        p.cameraCommitRva = shared[0].rva;
        p.commitCameraReg = CameraRegOf(shared[0].cameraReg);
        notes.push_back(Fmt("camera commit at RVA 0x%08X, the one shared writer every behaviour calls (camera in "
                            "register %d)", shared[0].rva, shared[0].cameraReg));
        return true;
    }

    p.cameraCommitRva = first[0].rva;
    p.commitCameraReg = CameraRegOf(first[0].cameraReg);
    notes.push_back(Fmt("first-person camera commit at RVA 0x%08X in the function at RVA 0x%08X (camera in "
                        "register %d); %zu commits in the image",
                        first[0].rva, first[0].function, first[0].cameraReg, all.size()));
    if (p.commitCameraReg == BuildProfile::CommitCameraReg::None) {
        notes.push_back(Fmt("the commit holds its camera in register %d, which the commit hook does not read, so "
                            "a camera that is not the one drawn is told apart by its rows alone",
                            first[0].cameraReg));
    }

    for (const char* cls : {"cGcCameraBehaviourThirdPerson", "cGcCameraBehaviourPlayerThirdPerson",
                            "cGcCameraBehaviourSpacewalkThirdPerson"}) {
        std::string missing;
        const std::vector<CommitSite> third = CommitsOf(img, all, cls, missing);
        if (third.size() == 1 && third[0].function == first[0].function) {
            notes.push_back(Fmt("%s commits through the first-person site, so one site serves both", cls));
            return true;
        }
        if (third.size() != 1) continue;
        if (third[0].cameraReg != first[0].cameraReg) {
            notes.push_back(Fmt("%s commits its camera through register %d where first person uses %d, so the "
                                "third-person cameras are left alone", cls, third[0].cameraReg,
                                first[0].cameraReg));
            return true;
        }
        p.cameraCommitThirdPersonRva = third[0].rva;
        notes.push_back(Fmt("third-person camera commit at RVA 0x%08X, in %s", third[0].rva, cls));
        return true;
    }
    notes.push_back("no third-person camera commit, so the view follows your head in first person only");
    return true;
}

// ---------------------------------------------------------------------------
// What the gates read. Each is the game's own answer to the question, found in
// the section condition class that asks it, in whichever slot holds the test.
// ---------------------------------------------------------------------------

// The distinct answers `read` gives over the functions of `cls`.
template <class T, class Read>
std::vector<T> InEachSlot(const pe::Image& img, const char* cls, std::string& why, Read read) {
    std::vector<T> out;
    std::set<std::uint32_t> functions;
    if (!SlotFunctions(img, cls, functions, why)) return out;
    for (const std::uint32_t fn : functions) {
        const std::optional<T> v = read(fn);
        if (!v) continue;
        bool seen = false;
        for (const T& have : out) seen = seen || have == *v;
        if (!seen) out.push_back(*v);
    }
    return out;
}

// "Is a menu up": mov rcx, [rip + globals]; add rcx, base; mov eax, [rcx + field].
// The page is at base + field.
void ResolveMenuPage(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    std::string why;
    const std::uint32_t globals = p.gameGlobalsPtrRva;
    const std::vector<std::uint32_t> pages = InEachSlot<std::uint32_t>(
        img, "cGcGenericSectionConditionInventoryOpen", why, [&](std::uint32_t fn) -> std::optional<std::uint32_t> {
            const std::vector<Insn> in = Body(img, fn, 24);
            for (std::size_t i = 0; i + 2 < in.size(); ++i) {
                std::uint32_t g = 0, base = 0;
                if (!IsRipLoad(in[i], kRcx, g) || g != globals || !IsAddImm(in[i + 1], kRcx, base)) continue;
                const Insn& m = in[i + 2];
                if (m.map == 0 && m.opcode == 0x8B && !m.rex_w && m.reg == kRax && m.IsMem(kRcx)) {
                    return base + static_cast<std::uint32_t>(m.disp);
                }
            }
            return std::nullopt;
        });
    if (pages.size() != 1) {
        notes.push_back(Fmt("no menu page (%s), so head tracking keeps moving the view while an in-game menu is "
                            "open", why.empty() ? Fmt("the inventory condition reads %zu pages from the globals "
                                                      "block, not one", pages.size()).c_str()
                                                : why.c_str()));
        return;
    }
    p.menuPageModeOffset = pages[0];
    notes.push_back(Fmt("menu page at globals+0x%X", pages[0]));
}

// "Is another explorer here": a walk over the slots between two offsets of the
// globals block, counting each whose byte is at least a threshold:
//
//     mov rax, [rip + globals] ... lea r10, [rax + end] ; lea rcx, [rax + begin]
//     loop: mov rax, [rcx] ; ... cmp byte [rax + connected], n
struct PlayerSlots {
    std::uint32_t begin, end, connected;
    std::int64_t atLeast;
    bool operator==(const PlayerSlots& o) const {
        return begin == o.begin && end == o.end && connected == o.connected && atLeast == o.atLeast;
    }
};
constexpr std::uint32_t kMaxPlayerSlotBytes = 0x800;
// game_state.cpp counts a slot whose byte is above 1.
constexpr std::int64_t kConnectedAtLeast = 2;

void ResolvePlayers(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    std::string why;
    const std::uint32_t globals = p.gameGlobalsPtrRva;
    const std::vector<PlayerSlots> found = InEachSlot<PlayerSlots>(
        img, "cGcGenericSectionConditionInMultiplayer", why, [&](std::uint32_t fn) -> std::optional<PlayerSlots> {
            bool loaded = false;
            std::optional<std::uint32_t> begin, end;
            for (const Insn& in : Body(img, fn, 48)) {
                std::uint32_t g = 0;
                if (IsRipLoad(in, kRax, g) && g == globals) loaded = true;
                if (in.map == 0 && in.opcode == 0x8D && in.rex_w && in.IsMem(kRax) && in.disp > 0) {
                    if (in.reg == kR10) end = static_cast<std::uint32_t>(in.disp);
                    else if (in.reg == kRcx) begin = static_cast<std::uint32_t>(in.disp);
                }
                if (!loaded || !begin || !end || !IsCmpByteMem(in, kRax) || in.disp <= 0) continue;
                if (*end <= *begin || (*end - *begin) % 8 != 0 || *end - *begin > kMaxPlayerSlotBytes) {
                    return std::nullopt;
                }
                return PlayerSlots{*begin, *end, static_cast<std::uint32_t>(in.disp), in.imm};
            }
            return std::nullopt;
        });
    const char* const cost = "so head tracking is not held off when another explorer joins";
    if (found.size() != 1) {
        notes.push_back(Fmt("no player slots (%s), %s",
                            why.empty() ? Fmt("the multiplayer condition walks %zu slot arrays, not one",
                                              found.size()).c_str()
                                        : why.c_str(), cost));
        return;
    }
    if (found[0].atLeast != kConnectedAtLeast) {
        notes.push_back(Fmt("the multiplayer condition counts a slot whose byte is at least %lld, not %lld, %s",
                            static_cast<long long>(found[0].atLeast),
                            static_cast<long long>(kConnectedAtLeast), cost));
        return;
    }
    p.netPlayerSlotsBegin = found[0].begin;
    p.netPlayerSlotsEnd = found[0].end;
    p.netPlayerConnectedByte = found[0].connected;
    notes.push_back(Fmt("player slots at globals+0x%X..+0x%X, connected byte at +0x%X", found[0].begin,
                        found[0].end, found[0].connected));
}

// The player and the game's own "the ship the player is in" getter, from the
// ship engine condition, which asks first:
//
//     mov rcx, [rip + globals] ; add rcx, player ; call getter
//
// Exactly one such ask in the function: a second would leave which is the
// ship's a guess.
struct ShipAsk {
    std::uint32_t player, getter;
    bool operator==(const ShipAsk& o) const { return player == o.player && getter == o.getter; }
};

void ResolveShip(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    std::string why;
    const std::uint32_t globals = p.gameGlobalsPtrRva;
    const std::vector<ShipAsk> found = InEachSlot<ShipAsk>(
        img, "cGcGenericSectionConditionShipEngineStatus", why, [&](std::uint32_t fn) -> std::optional<ShipAsk> {
            const std::vector<Insn> in = Body(img, fn, 96);
            std::vector<ShipAsk> asks;
            for (std::size_t i = 0; i + 2 < in.size(); ++i) {
                std::uint32_t g = 0, player = 0;
                if (!IsRipLoad(in[i], kRcx, g) || g != globals || !IsAddImm(in[i + 1], kRcx, player) ||
                    !IsCallRel(in[i + 2])) continue;
                asks.push_back({player, in[i + 2].target});
            }
            if (asks.size() != 1) return std::nullopt;
            return asks[0];
        });
    if (found.size() != 1) {
        notes.push_back(Fmt("no ship getter (%s), so the walking horizon and the crosshair, which both need to "
                            "know whether you are in a ship, are off",
                            why.empty() ? Fmt("the ship engine condition asks for the player's ship %zu ways, not "
                                              "one", found.size()).c_str()
                                        : why.c_str()));
        return;
    }
    p.playerFromGlobals = found[0].player;
    p.playerShipRva = found[0].getter;
    notes.push_back(Fmt("the player at globals+0x%X, its ship from RVA 0x%08X", found[0].player, found[0].getter));
}

// ---------------------------------------------------------------------------
// The crosshair's draw. The HUD loads UI\HUD\HUDCROSSHAIR.MXML into a gui of
// its own:
//
//     lea rdx, [rip + name] ; lea rcx, [hud + gui] ; call load
//
// and draws that gui from one other place, `lea rcx, [hud + gui] ; call render`.
// The render is the toolkit's and draws every gui in the game, so the hook on
// it claims the one call by its return address.
// ---------------------------------------------------------------------------

void ResolveCrosshair(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    static const char kName[] = "UI\\HUD\\HUDCROSSHAIR.MXML";
    const char* const cost = "so the crosshair stays where the game draws it";
    if (p.playerShipRva == 0) {
        notes.push_back(Fmt("no crosshair correction: without the ship getter the multitool's crosshair cannot be "
                            "told from a ship's sights, %s", cost));
        return;
    }
    const std::vector<std::uint32_t> names = img.Find(img.Rdata(), kName, sizeof(kName));
    if (names.size() != 1) {
        notes.push_back(Fmt("no crosshair correction: %zu copies of %s, %s", names.size(), kName, cost));
        return;
    }
    const pe::Section& text = img.Text();
    const std::uint32_t end = text.rva + text.size;
    std::vector<std::uint32_t> refs;
    for (std::uint32_t i = text.rva; i + 7 <= end; ++i) {
        // lea r64, [rip + name]
        const std::uint8_t rex = img.U8(i);
        if ((rex != 0x48 && rex != 0x4C) || img.U8(i + 1) != 0x8D || (img.U8(i + 2) & 0xC7) != 0x05) continue;
        if (pe::Rel32(img, i + 3) == names[0]) refs.push_back(i);
    }
    if (refs.size() != 1) {
        notes.push_back(Fmt("no crosshair correction: the gui's name is used from %zu places, %s", refs.size(), cost));
        return;
    }
    const std::vector<Insn> load = Decode(img, refs[0], 3);
    if (load.size() < 3 || !IsLea(load[1], kRcx) || load[1].index != Insn::kNone || load[1].base == Insn::kRip ||
        load[1].disp <= 0 || !IsCallRel(load[2])) {
        notes.push_back(Fmt("no crosshair correction: the HUD no longer loads the gui into one of its own, %s", cost));
        return;
    }
    const std::uint32_t gui = static_cast<std::uint32_t>(load[1].disp);
    const std::uint32_t loader = img.RootOf(refs[0]);

    std::vector<std::pair<std::uint32_t, std::uint32_t>> draws;  // render, return address
    for (const std::uint32_t hit : img.Find(text, &gui, sizeof(gui))) {
        // REX.W 8D ModRM, then the displacement.
        if (hit < text.rva + 3) continue;
        const std::uint32_t at = hit - 3;
        const std::vector<Insn> two = Decode(img, at, 2);
        if (two.size() < 2 || !IsLea(two[0], kRcx) || two[0].index != Insn::kNone ||
            two[0].base == Insn::kRip || static_cast<std::uint32_t>(two[0].disp) != gui) continue;
        if (!IsCallRel(two[1]) || img.RootOf(at) == loader) continue;
        draws.emplace_back(two[1].target, two[1].rva + two[1].len);
    }
    if (draws.size() != 1) {
        notes.push_back(Fmt("no crosshair correction: the gui at HUD+0x%X is drawn from %zu places outside its "
                            "loader, %s", gui, draws.size(), cost));
        return;
    }
    p.nguiRenderRva = draws[0].first;
    p.reticleRenderReturnRva = draws[0].second;
    notes.push_back(Fmt("the crosshair gui at HUD+0x%X is drawn by RVA 0x%08X from the call returning to RVA "
                        "0x%08X", gui, draws[0].first, draws[0].second));
}

// ---------------------------------------------------------------------------
// The camera the renderer culls with.
//
// The play state's update copies the live camera into itself, its render rows
// and then its own rows:
//
//     call [rax + slot] ; movups xmmN, [rax + rows + 0x10k] ; movups [S + drawn + 0x10k], xmmN
//     call [rax + slot] ; movups xmmN, [rax + 0x10k]        ; movups [S + cull + 0x10k], xmmN
//
// and its render, before handing both to the graphics manager's view, tests
// them against each other row by row:
//
//     movups xmmA, [S + cull + 0x10k] ; (up to two others) ; subps xmmA, [S + drawn + 0x10k]
//
// The renderer draws from the first and culls with the second. They differ only
// when the game's FreezeCulling debug option has stopped the commit writing the
// camera's own rows, which is the same split a row-block profile makes on
// purpose. The trap goes on the lowest of the five reads.
// ---------------------------------------------------------------------------

struct RowCopy {
    int base;
    std::int64_t from, to;
};
struct RowTest {
    std::uint32_t rva, function;
    int base;
    std::int64_t cull, drawn;
};
constexpr std::uint32_t kCullTestSpan = 0x100;

void CopiesAndTests(const std::vector<Insn>& code, std::uint32_t function, std::vector<RowCopy>& copies,
                    std::vector<RowTest>& tests) {
    std::map<int, std::int64_t> loaded;  // xmm register -> the offset in [rax] it was loaded from
    for (std::size_t i = 0; i < code.size(); ++i) {
        const Insn& x = code[i];
        if (IsCallRel(x) || (x.map == 0 && x.opcode == 0xFF && x.has_modrm && x.reg == 2)) {
            loaded.clear();
            continue;
        }
        if (IsSseOnObject(x, kMovupsStore)) {
            const auto l = loaded.find(x.reg);
            if (l != loaded.end()) copies.push_back({x.base, l->second, x.disp});
            continue;
        }
        if (IsSseOnObject(x, kMovupsLoad)) {
            for (std::size_t j = i + 1; j < code.size() && j <= i + 3; ++j) {
                const Insn& y = code[j];
                if (IsSseOnObject(y, kSubps) && y.reg == x.reg && y.base == x.base) {
                    tests.push_back({x.rva, function, x.base, x.disp, y.disp});
                    break;
                }
                if (y.map == 1 && y.has_modrm && y.reg == x.reg) break;
            }
            if (x.base == kRax) loaded[x.reg] = x.disp;
            else loaded.erase(x.reg);
            continue;
        }
        // Anything else that names an xmm register in ModRM.reg may write it.
        if (x.map == 1 && x.has_modrm) loaded.erase(x.reg);
    }
}

void ResolveCullView(const pe::Image& img, BuildProfile& p, std::vector<std::string>& notes) {
    const char* const cost = "so scenery past the edge of the un-turned view can be culled on a hard head turn";
    std::string why;
    std::set<std::uint32_t> functions;
    if (!SlotFunctions(img, "cGcApplicationSimulationState", functions, why)) {
        notes.push_back(Fmt("no cull camera (%s), %s", why.c_str(), cost));
        return;
    }
    std::vector<RowCopy> copies;
    std::vector<RowTest> tests;
    for (const std::uint32_t fn : functions) {
        const std::uint32_t root = img.RootOf(fn);
        if (root != fn) continue;  // a slot that is not a function with unwind data holds no such code
        CopiesAndTests(FunctionCode(img, fn), fn, copies, tests);
    }

    const auto copied = [&](int base, std::int64_t from, std::int64_t to) {
        for (const RowCopy& c : copies) {
            if (c.base == base && c.from == from && c.to == to) return true;
        }
        return false;
    };
    const std::int64_t rows = p.renderRowsFromTransform;
    std::set<std::pair<std::int64_t, std::int64_t>> blocks;  // drawn, cull
    for (const RowCopy& d : copies) {
        if (d.from != rows) continue;
        for (const RowCopy& c : copies) {
            if (c.base != d.base || c.from != 0) continue;
            bool all = true;
            for (int k = 0; k < kRows && all; ++k) {
                all = copied(d.base, rows + kRowBytes * k, d.to + kRowBytes * k) &&
                      copied(d.base, kRowBytes * k, c.to + kRowBytes * k);
            }
            if (all) blocks.emplace(d.to, c.to);
        }
    }
    if (blocks.size() != 1) {
        notes.push_back(Fmt("no cull camera: the play state copies the live camera's render rows and own rows into "
                            "%zu pairs of places, not one, %s", blocks.size(), cost));
        return;
    }
    const std::int64_t drawn = blocks.begin()->first, cull = blocks.begin()->second;

    std::map<std::pair<std::uint32_t, int>, std::vector<std::uint32_t>> reads;  // (function, register) -> reads
    for (int k = 0; k < kRows; ++k) {
        for (const RowTest& t : tests) {
            if (t.cull != cull + kRowBytes * k || t.drawn != drawn + kRowBytes * k) continue;
            std::vector<std::uint32_t>& r = reads[{t.function, t.base}];
            if (static_cast<int>(r.size()) == k) r.push_back(t.rva);
        }
    }
    std::vector<std::pair<std::uint32_t, int>> found;  // trap RVA, state register
    for (const auto& [key, r] : reads) {
        if (static_cast<int>(r.size()) != kRows) continue;
        std::uint32_t lo = r[0], hi = r[0];
        for (const std::uint32_t rva : r) {
            if (rva < lo) lo = rva;
            if (rva > hi) hi = rva;
        }
        if (hi - lo > kCullTestSpan) continue;
        found.emplace_back(lo, key.second);
    }
    if (found.size() != 1) {
        notes.push_back(Fmt("no cull camera: %zu places in the play state test its cull camera against the drawn "
                            "one, not one, %s", found.size(), cost));
        return;
    }
    p.cullTestRva = found[0].first;
    p.cullStateReg = found[0].second;
    p.cullDrawnFromState = static_cast<std::uint32_t>(drawn);
    p.cullOwnFromState = static_cast<std::uint32_t>(cull);
    notes.push_back(Fmt("the play state keeps the drawn view at +0x%X and the cull camera at +0x%X, and tests one "
                        "against the other at RVA 0x%08X (state in register %d)",
                        p.cullDrawnFromState, p.cullOwnFromState, p.cullTestRva, p.cullStateReg));
}

}  // namespace

bool MatchCommitGate(const std::uint8_t* code, std::size_t avail, std::uint32_t rva, CommitGate& out) {
    // How far the gate's jump may skip: five row stores and the loads between
    // them fit well inside it.
    constexpr std::uint32_t kSkipMax = 0x80;
    constexpr std::size_t kGateBytes = 9;  // 80 /7 modrm disp32 imm8, then 75 rel8

    std::size_t at = 0;
    if (avail > 0 && code[0] == 0x41) at = 1;  // REX.B: the gate's global is in r8..r15
    if (avail < at + kGateBytes) return false;
    const std::uint8_t* g = code + at;
    // cmp byte [reg + disp32], 0 (no SIB), then jne rel8.
    if (g[0] != 0x80 || (g[1] & 0xF8) != 0xB8 || (g[1] & 7) == 4 || g[6] != 0x00 || g[7] != 0x75) return false;
    const std::int8_t rel = static_cast<std::int8_t>(g[8]);
    if (rel <= 0 || static_cast<std::uint32_t>(rel) > kSkipMax) return false;
    const std::size_t first = at + kGateBytes;
    const std::size_t after = first + static_cast<std::size_t>(rel);
    if (after > avail) return false;

    int base = -1, stores = 0;
    std::size_t pc = first;
    while (pc < after) {
        Insn in;
        if (!DecodeX64(code + pc, after - pc, rva + static_cast<std::uint32_t>(pc), in)) return false;
        const bool store = in.map == 1 && in.opcode2 == kMovupsStore && !in.vex && in.rep == 0 && !in.opsize16 &&
                           in.HasMemory() && in.index == Insn::kNone;
        if (store) {
            if (base < 0) base = in.base;
            if (in.base != base || in.disp != kRowBytes * stores) return false;
            ++stores;
        }
        pc += in.len;
    }
    if (pc != after || stores != kRows || base < 0 || base == kRsp || base == Insn::kRip) return false;
    out.after = rva + static_cast<std::uint32_t>(after);
    out.cameraReg = base;
    return true;
}

bool ResolveProfile(const pe::Image& img, BuildProfile& out, std::vector<std::string>& notes) {
    out = BuildProfile{};
    out.name = "resolved-at-runtime";
    if (!img.Is64() || !img.HasUnwindTable()) {
        notes.push_back("the image is not an x64 one with an unwind table");
        return false;
    }

    // What head tracking cannot run without: where the camera is, where its
    // rows are, and where to write them.
    if (!ResolveCameraManager(img, out, notes)) return false;
    if (!ResolveFovHelper(img, out, notes)) return false;
    bool sharedWriter = false;
    if (!ResolveCommits(img, out, notes, sharedWriter)) return false;

    // Each of these costs only its own feature, a read past the image included.
    using Step = void (*)(const pe::Image&, BuildProfile&, std::vector<std::string>&);
    const auto optional = [&](const char* what, Step step) {
        try {
            step(img, out, notes);
        } catch (const std::exception& e) {
            notes.push_back(Fmt("%s could not be looked for (%s), so what it serves is off", what, e.what()));
        }
    };
    optional("the menu page", &ResolveMenuPage);
    optional("the player slots", &ResolvePlayers);
    optional("the ship getter", &ResolveShip);

    // The shared-writer image (Game Pass, September 2026) has only ever run with
    // the head in both of the camera's row blocks. Keeping the camera's own rows
    // clean there is not measured, so it keeps the behaviour it had: the view
    // follows the head and the aim follows the view.
    if (sharedWriter) {
        notes.push_back("on a shared-writer image aim is not decoupled and the crosshair is not moved: the aim "
                        "follows the view");
        out.appStateSlotRva = out.gameGlobalsPtrRva - 0x28u;
        return true;
    }
    optional("the crosshair", &ResolveCrosshair);
    optional("the cull camera", &ResolveCullView);

    // The application-state slot sits a fixed 0x28 below the globals pointer on
    // every build this mod pins. It is the one value here taken from a
    // relationship, so game_state re-validates it by scan and falls back if it
    // does not walk named states.
    out.appStateSlotRva = out.gameGlobalsPtrRva - 0x28u;

    // The camera's own rows stay clean for everything that asks the manager for
    // the camera, and the render rows carry the head.
    out.decoupleByRowBlock = 1;
    return true;
}

const BuildProfile* ResolveProfileFromImage(void* moduleBase, BuildProfile& out) {
    std::vector<std::string> notes;
    bool found = false;
    try {
        const pe::Image img(static_cast<const std::uint8_t*>(moduleBase),
                            reinterpret_cast<std::uintptr_t>(moduleBase));
        found = ResolveProfile(img, out, notes);
    } catch (const std::exception& e) {
        notes.push_back(std::string("the image could not be read: ") + e.what());
    }
    for (const std::string& note : notes) HT_LOG("Resolver: %s.", note.c_str());
    if (!found) return nullptr;
    cameraunlock::memory::ReadPeFingerprint(moduleBase, out.fingerprint);
    return &out;
}

}  // namespace NMSHT
