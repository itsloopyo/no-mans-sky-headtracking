// The resolver is what keeps the mod alive on a build nobody has pinned, and
// the one way it has failed is by matching on a number that a patch moved. The
// camera commit used to be found by its gate byte's displacement, 0x4FF; the
// November 2026 update made it 0x603 and the mod went dormant.
//
// With NMS_GAME_EXES set to one or more NMS.exe paths (semicolon separated),
// each is mapped from disk and resolved in full as well.
#include "../src/camera/build_resolver.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <cameraunlock/memory/exe_mapper.h>

namespace {
int checks = 0;
int failures = 0;

void Check(bool passed, const char* label) {
    ++checks;
    if (!passed) {
        std::printf("FAIL: %s\n", label);
        ++failures;
    }
}

using Bytes = std::vector<std::uint8_t>;

void Append(Bytes& b, std::initializer_list<std::uint8_t> more) { b.insert(b.end(), more); }

// cmp byte [rax + gate], 0 ; jne over
Bytes Gate(std::uint32_t gate, std::uint8_t skip) {
    Bytes b{0x80, 0xB8};
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(gate >> (8 * i)));
    Append(b, {0x00, 0x75, skip});
    return b;
}

// movups xmm0, [rsp + 0x20 + 0x10k] ; movups [reg + 0x10k], xmm0, for k in rows.
// `reg` is rcx (1) or rsi (6).
Bytes RowStores(std::uint8_t reg, std::initializer_list<int> rows) {
    Bytes b;
    for (const int k : rows) {
        Append(b, {0x0F, 0x10, 0x44, 0x24, static_cast<std::uint8_t>(0x20 + 0x10 * k)});
        if (k == 0) Append(b, {0x0F, 0x11, reg});
        else Append(b, {0x0F, 0x11, static_cast<std::uint8_t>(0x40 | reg), static_cast<std::uint8_t>(0x10 * k)});
    }
    return b;
}

Bytes Commit(std::uint32_t gate, std::uint8_t reg, std::initializer_list<int> rows = {0, 1, 2, 3, 4}) {
    const Bytes stores = RowStores(reg, rows);
    Bytes b = Gate(gate, static_cast<std::uint8_t>(stores.size()));
    b.insert(b.end(), stores.begin(), stores.end());
    b.push_back(0xC3);
    return b;
}

bool Match(const Bytes& b, NMSHT::CommitGate& out) {
    return NMSHT::MatchCommitGate(b.data(), b.size(), 0x1000, out);
}

void GateTests() {
    NMSHT::CommitGate g;

    const Bytes old = Commit(0x4FF, 6);
    Check(Match(old, g), "the commit behind the gate byte at +0x4FF is found");
    Check(g.cameraReg == 6, "its camera register is the one the rows are stored through (rsi)");
    Check(g.after == 0x1000 + old.size() - 1, "the commit is the instruction the gate's jump lands on");

    const Bytes moved = Commit(0x603, 6);
    Check(Match(moved, g), "the commit behind the gate byte at +0x603 is found");
    Check(g.cameraReg == 6 && g.after == 0x1000 + moved.size() - 1,
          "and resolves to the same place as it did behind +0x4FF");

    Check(Match(Commit(0x12345, 1), g) && g.cameraReg == 1,
          "any gate displacement matches, with the camera in rcx");

    // cmp byte [r9 + 0x603], 0: one REX.B byte ahead of the same gate.
    Bytes high = Commit(0x603, 6);
    high[1] = 0xB9;
    high.insert(high.begin(), 0x41);
    Check(Match(high, g), "a gate whose global is in r8 to r15 is found");
    Check(g.cameraReg == 6 && g.after == 0x1000 + high.size() - 1,
          "and its commit is still the instruction the jump lands on");

    Check(!Match(Commit(0x603, 6, {0, 1, 2, 3}), g), "four row stores are not a commit");
    Check(!Match(Commit(0x603, 6, {1, 2, 3, 4, 5}), g), "rows that do not start at +0x00 are not a commit");
    Check(!Match(Commit(0x603, 6, {0, 1, 2, 4, 3}), g), "rows out of order are not a commit");

    Bytes twoBases = Gate(0x603, 0);
    const Bytes a = RowStores(6, {0, 1, 2}), c = RowStores(1, {3, 4});
    twoBases.insert(twoBases.end(), a.begin(), a.end());
    twoBases.insert(twoBases.end(), c.begin(), c.end());
    twoBases[8] = static_cast<std::uint8_t>(a.size() + c.size());
    twoBases.push_back(0xC3);
    Check(!Match(twoBases, g), "rows stored through two registers are not a commit");

    Bytes je = Commit(0x603, 6);
    je[7] = 0x74;
    Check(!Match(je, g), "a gate that jumps when the byte is zero is not the commit's");

    Bytes nonZero = Commit(0x603, 6);
    nonZero[6] = 0x01;
    Check(!Match(nonZero, g), "a gate that compares against something other than zero is not the commit's");

    Bytes cut = Commit(0x603, 6);
    cut.resize(cut.size() - 6);
    Check(!Match(cut, g), "a gate whose jump lands past the readable bytes does not match");

    Bytes midInstruction = Commit(0x603, 6);
    midInstruction[8] = static_cast<std::uint8_t>(midInstruction[8] - 1);
    Check(!Match(midInstruction, g), "a jump that lands inside an instruction does not match");
}

void InstalledExe(const std::string& path) {
    std::printf("resolving %s\n", path.c_str());
    const cameraunlock::memory::MappedExe exe =
        cameraunlock::memory::MapExe(path, cameraunlock::memory::PointersAt::WhereItLies);
    NMSHT::BuildProfile p{};
    std::vector<std::string> notes;
    const cameraunlock::memory::pe::Image image(exe.At(), exe.SizeOfImage(), exe.PointerBase());
    const bool ok = NMSHT::ResolveProfile(image, p, notes);
    for (const std::string& n : notes) std::printf("  %s\n", n.c_str());
    Check(ok, "the installed game resolves");
    if (!ok) return;
    Check(p.cameraCommitRva != 0 && p.cameraTransformRva != 0, "with a camera commit and a camera accessor");
    Check(p.cameraFovFromTransform - p.renderRowsFromTransform == 0xA0u,
          "with the FOV field 0xA0 past the render rows");
    Check(p.decoupleByRowBlock == 1, "decoupled through the camera's row blocks");
}
}  // namespace

int main() {
    GateTests();

    if (const char* exes = std::getenv("NMS_GAME_EXES")) {
        std::string list = exes;
        std::size_t from = 0;
        while (from <= list.size()) {
            const std::size_t to = list.find(';', from);
            const std::string one = list.substr(from, to == std::string::npos ? to : to - from);
            if (!one.empty()) InstalledExe(one);
            if (to == std::string::npos) break;
            from = to + 1;
        }
    }

    std::printf("build_resolver_test: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
