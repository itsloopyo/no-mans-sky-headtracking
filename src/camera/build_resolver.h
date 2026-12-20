#pragma once

#include "build_profile.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <cameraunlock/memory/pe_image.h>

namespace NMSHT {

// Derives a profile for a build the registry has never seen, by recognising
// engine structure in the image rather than by pinned address.
//
// This runs ONLY after SelectProfile has returned nothing. A pinned profile is
// always authoritative: it was verified in a running game.
//
// The camera manager, the projection helper and the first-person commit are
// required, and any of them failing returns nullptr and leaves the mod dormant.
// Everything else is optional and costs only the feature that reads it; each
// miss is logged with its reason.
//
// A resolved profile decouples aim through the camera's own row blocks
// (BuildProfile::decoupleByRowBlock) and not through caller lists: which callers
// aim is a judgement nobody can make from the image, while which block each
// reader takes is the engine's own layout.
//
// `out` is filled and returned on success. Its storage is the caller's.
const BuildProfile* ResolveProfileFromImage(void* moduleBase, BuildProfile& out);

// The same over any image laid out as the loader lays it out: the running
// game's, or an exe mapped from its file. `notes` gets one line per finding and
// per miss. False when a required step fails, with the reason last in `notes`.
bool ResolveProfile(const cameraunlock::memory::pe::Image& image, BuildProfile& out,
                    std::vector<std::string>& notes);

// The camera commit behind the gate whose first byte is `code[0]`.
//
// The engine writes this frame's rows to the camera's render block, then to the
// camera's own block only when a byte of a global is zero (the game's
// FreezeCulling debug option sets it), and the jump that skips that write lands
// just after it:
//
//     cmp byte [reg + gate], 0 ; jne after
//     movups [cam + 0x00], xmm ... five rows ... movups [cam + 0x40], xmm
//   after:
//
// The gate's displacement is not part of the match. It was 0x4FF on every
// build to October 2026 and 0x603 from the November 2026 update, and a resolver
// that looked for 0x4FF found no commit on the later builds and left the mod
// dormant. What identifies the commit is the five row stores, 0x10 apart from
// +0x00, through one register.
struct CommitGate {
    std::uint32_t after = 0;  // RVA of the instruction the jump lands on
    int cameraReg = -1;       // the register the rows are stored through, rax = 0
};
// `code` sits at `rva` and has `avail` readable bytes. False when the bytes are
// not that shape.
bool MatchCommitGate(const std::uint8_t* code, std::size_t avail, std::uint32_t rva,
                     CommitGate& out);

}  // namespace NMSHT
