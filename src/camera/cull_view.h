#pragma once

#include <cstdint>
#include <cstring>

#include "camera_math.h"

namespace NMSHT {

// On a build that decouples aim through the camera's row blocks, the camera's
// own rows stay clean and only its render rows carry the head. The play state
// copies both into itself each frame and hands the renderer the first to draw
// from and the second to cull with, so the scene is culled for the view the
// mouse points and scenery is missing at the edge of a head turn.
//
// This traps the first instruction of the state's row-by-row test of its cull
// copy against its drawn copy and makes the cull copy the drawn one, so the
// renderer culls with the camera it draws from. The camera object itself is
// not touched: everything that asks the engine for the camera still reads the
// clean rows.
//
// An execute hardware breakpoint, like the commit hook, because the site is an
// instruction inside a function. `stateReg` is the general register holding the
// state there (rax = 0).
void InstallCullView(std::uint32_t testRva, int stateReg, std::uint32_t drawnFromState,
                     std::uint32_t cullFromState);

// Frames that have reached the test.
std::uint64_t CullViewCount();

// The state's cull copy becomes its drawn copy, all five rows.
inline void CullWithDrawnView(std::uint8_t* state, std::uint32_t drawnFromState,
                              std::uint32_t cullFromState) {
    std::memcpy(state + cullFromState, state + drawnFromState, kTransformFloats * sizeof(float));
}

}  // namespace NMSHT
