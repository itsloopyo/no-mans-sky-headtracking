// Transform suite: the row-vector camera maths the commit hook writes into the
// engine's live transform.
//
// Every number here was measured in game (see .lab/NOTES.md - yaw is negated at
// the boundary, the basis rows are right/up/BACKWARD, a forward lean is negative
// z). These cases lock the composition, the signs and the row layout so a
// restructure cannot quietly turn the view the other way.

#include "camera/camera_math.h"

#include <cameraunlock/ads/ads_fade.h>
#include <cameraunlock/ads/aim_mode.h>
#include <cameraunlock/data/position_settings.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

using NMSHT::BasisEqual;
using NMSHT::BuildHeadRot3x3;
using NMSHT::ComposeTrackedRows;
using NMSHT::CopyTransform;
using NMSHT::kTransformFloats;
using NMSHT::PreMultiplyRotation;
using NMSHT::AppliedPose;
using NMSHT::WeaponCameraRows;
using NMSHT::kDegToRad;
using NMSHT::kUnzoomedCameraField;
using NMSHT::ScalePoseForStockSights;
using NMSHT::ScalePoseForZoom;
using cameraunlock::ads::AdsFade;
using cameraunlock::ads::AimMode;
using cameraunlock::ads::IsFreeLook;
using cameraunlock::ads::StockSightsEngaged;
using NMSHT::ZoomFactor;
using NMSHT::WriteBasisAndPosition;

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    if (ok) return;
    ++g_failures;
    std::printf("FAIL: %s\n", what);
}

void CheckNear(float actual, float expected, float tolerance, const char* what) {
    if (std::fabs(actual - expected) <= tolerance) return;
    ++g_failures;
    std::printf("FAIL: %s (expected %.5f, got %.5f)\n", what, expected, actual);
}

constexpr float kTol = 1e-5f;

// An arbitrary but valid camera: a 30 degree yaw about world up, sitting at a
// position with a cell part, so anything that trampled row 4 would show up.
void MakeCamera(float* rows) {
    const float c = std::cos(30.0f * NMSHT::kDegToRad);
    const float s = std::sin(30.0f * NMSHT::kDegToRad);
    const float src[kTransformFloats] = {
           c, 0.0f,   -s, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
           s, 0.0f,    c, 0.0f,
        4.0f, 5.0f, 6.0f, 1.25f,
        -320512.0f, 116736.0f, 743424.0f, 1024.0f,
    };
    CopyTransform(rows, src);
}

void ZeroRotationIsIdentity() {
    float h[9];
    BuildHeadRot3x3(0.0f, 0.0f, 0.0f, h);
    const float identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    for (int i = 0; i < 9; ++i) {
        CheckNear(h[i], identity[i], kTol, "zero head pose is the identity");
    }
}

void HeadRotationIsOrthonormal() {
    float h[9];
    BuildHeadRot3x3(23.0f, -14.0f, 9.0f, h);
    for (int i = 0; i < 3; ++i) {
        float len = 0.0f;
        for (int k = 0; k < 3; ++k) len += h[i * 3 + k] * h[i * 3 + k];
        CheckNear(len, 1.0f, kTol, "head rotation rows are unit length");
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = i + 1; j < 3; ++j) {
            float dot = 0.0f;
            for (int k = 0; k < 3; ++k) dot += h[i * 3 + k] * h[j * 3 + k];
            CheckNear(dot, 0.0f, kTol, "head rotation rows are orthogonal");
        }
    }
    const float det = h[0] * (h[4] * h[8] - h[5] * h[7])
                    - h[1] * (h[3] * h[8] - h[5] * h[6])
                    + h[2] * (h[3] * h[7] - h[4] * h[6]);
    CheckNear(det, 1.0f, kTol, "head rotation is a rotation, not a reflection");
}

// The row-vector form is the transpose of the column-vector composition
// C = Ry * Rx * Rz. Locking a single axis at a known angle is what catches a
// sign flip, which is the failure that reaches the player as "the view turns
// the wrong way".
void SingleAxisSigns() {
    float h[9];

    BuildHeadRot3x3(90.0f, 0.0f, 0.0f, h);
    const float yaw90[9] = { 0, 0, -1,
                             0, 1,  0,
                             1, 0,  0 };
    for (int i = 0; i < 9; ++i) CheckNear(h[i], yaw90[i], kTol, "yaw 90 matrix");

    BuildHeadRot3x3(0.0f, 90.0f, 0.0f, h);
    const float pitch90[9] = { 1,  0, 0,
                               0,  0, 1,
                               0, -1, 0 };
    for (int i = 0; i < 9; ++i) CheckNear(h[i], pitch90[i], kTol, "pitch 90 matrix");

    BuildHeadRot3x3(0.0f, 0.0f, 90.0f, h);
    const float roll90[9] = {  0, 1, 0,
                              -1, 0, 0,
                               0, 0, 1 };
    for (int i = 0; i < 9; ++i) CheckNear(h[i], roll90[i], kTol, "roll 90 matrix");
}

// Composition order is yaw, then pitch, then roll - the shared YPR doctrine.
// Built here from the three single-axis matrices so the test states the order
// independently of the closed form the implementation uses.
void CompositionOrderIsYawPitchRoll() {
    float y[9], p[9], r[9], combined[9];
    BuildHeadRot3x3(17.0f, 0.0f, 0.0f, y);
    BuildHeadRot3x3(0.0f, -11.0f, 0.0f, p);
    BuildHeadRot3x3(0.0f, 0.0f, 25.0f, r);
    BuildHeadRot3x3(17.0f, -11.0f, 25.0f, combined);

    // Row-vector transposition reverses the product: (Ry Rx Rz)^T = Rz^T Rx^T Ry^T.
    float rp[9];
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) sum += r[i * 3 + k] * p[k * 3 + j];
            rp[i * 3 + j] = sum;
        }
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) sum += rp[i * 3 + k] * y[k * 3 + j];
            CheckNear(combined[i * 3 + j], sum, kTol,
                      "combined pose is roll * pitch * yaw in row-vector form");
        }
    }
}

void PreMultiplyByIdentityLeavesTheBasisAlone() {
    float rows[kTransformFloats], original[kTransformFloats];
    MakeCamera(rows);
    CopyTransform(original, rows);

    float h[9];
    BuildHeadRot3x3(0.0f, 0.0f, 0.0f, h);
    PreMultiplyRotation(rows, h);
    for (int i = 0; i < kTransformFloats; ++i) {
        CheckNear(rows[i], original[i], kTol, "identity pose leaves the transform alone");
    }
}

// The head rotation is applied in the camera's own frame: H * M, never M * H.
// The two differ the moment the camera is not axis-aligned, which is every
// frame in world.
void PreMultiplyIsCameraLocal() {
    float rows[kTransformFloats], camera[kTransformFloats];
    MakeCamera(rows);
    MakeCamera(camera);

    float h[9];
    BuildHeadRot3x3(-35.0f, 12.0f, 4.0f, h);
    PreMultiplyRotation(rows, h);

    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) sum += h[i * 3 + k] * camera[k * 4 + j];
            CheckNear(rows[i * 4 + j], sum, kTol, "rotated basis is h * basis");
        }
    }
    // Position and the fourth column ride through untouched.
    for (int i : { 3, 7, 11, 12, 13, 14, 15, 16, 17, 18, 19 }) {
        CheckNear(rows[i], camera[i], kTol, "pre-multiply touches only the basis");
    }
}

void WriteBasisAndPositionLeavesTheCellPartAlone() {
    float dst[kTransformFloats], src[kTransformFloats];
    MakeCamera(src);
    for (int i = 0; i < kTransformFloats; ++i) dst[i] = -1.0f;

    WriteBasisAndPosition(dst, src);

    for (int i : { 0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14 }) {
        CheckNear(dst[i], src[i], kTol, "basis and fractional position are written");
    }
    for (int i : { 3, 7, 11, 15, 16, 17, 18, 19 }) {
        CheckNear(dst[i], -1.0f, kTol, "row 4 and the fourth column are left alone");
    }
}

void BasisEqualComparesOnlyTheOrientation() {
    float a[kTransformFloats], b[kTransformFloats];
    MakeCamera(a);
    MakeCamera(b);
    Check(BasisEqual(a, b), "identical transforms have equal bases");

    b[12] = 999.0f;
    b[3] = 999.0f;
    Check(BasisEqual(a, b), "position is not part of the basis comparison");

    b[5] = 0.5f;
    Check(!BasisEqual(a, b), "a changed orientation float is seen");
}

// ---------------------------------------------------------------------------
// The engine boundary. These signs are the ones AGENTS.md names as the
// fleet's recurring first-in-game report, and each was measured in this game
// (.lab/NOTES.md): +yaw swings the view RIGHT, +x moves the eye LEFT, -z is the
// forward lean, and all three only work out because the basis rows are
// right / up / BACKWARD. Nothing above this line would notice if a boundary
// negation were deleted, which is how they used to be untested.

// The camera's forward direction. Row 2 points BACKWARD, so forward is -row2.
void ForwardOf(const float* rows, float* out) {
    out[0] = -rows[8];
    out[1] = -rows[9];
    out[2] = -rows[10];
}

// A camera looking down world -Z, with world +X to its right and +Y up, placed
// away from the origin so a position term cannot hide in a zero.
void MakeLevelCamera(float* rows) {
    const float src[kTransformFloats] = {
        1.0f, 0.0f, 0.0f, 0.0f,   // right   = +X
        0.0f, 1.0f, 0.0f, 0.0f,   // up      = +Y
        0.0f, 0.0f, 1.0f, 0.0f,   // BACKWARD = +Z, so forward is -Z
        4.0f, 5.0f, 6.0f, 1.25f,
        -320512.0f, 116736.0f, 743424.0f, 1024.0f,
    };
    CopyTransform(rows, src);
}

void APositiveYawSwingsTheViewRight() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 30.0f, 0.0f, 0.0f, false, 0, 0, 0, rows);

    float fwd[3];
    ForwardOf(rows, fwd);
    // Forward started at (0,0,-1). Turning right about world up takes it toward
    // +X. If the boundary negation on yaw were dropped it would go to -X.
    CheckNear(fwd[0], std::sin(30.0f * NMSHT::kDegToRad), 1e-4f,
              "a positive yaw swings the view to the camera's RIGHT");
    CheckNear(fwd[1], 0.0f, 1e-4f, "a pure yaw does not tilt the view");
    CheckNear(fwd[2], -std::cos(30.0f * NMSHT::kDegToRad), 1e-4f,
              "a positive yaw keeps the view mostly forward");
}

void APositivePitchLooksUp() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 0.0f, 25.0f, 0.0f, false, 0, 0, 0, rows);

    float fwd[3];
    ForwardOf(rows, fwd);
    CheckNear(fwd[1], std::sin(25.0f * NMSHT::kDegToRad), 1e-4f,
              "a positive pitch looks UP, so pitch passes through unnegated");
}

void APositiveRollTiltsTheHorizonClockwise() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 0.0f, 0.0f, 25.0f, false, 0, 0, 0, rows);

    // Asserted as what the player sees, not as a matrix element, because that is
    // how it was verified: a +25 roll tilted the horizon clockwise, right end
    // down. Take a world point out to the camera's right at eye level and
    // project it with the row-vector basis - screen x is its dot with row 0,
    // screen y its dot with row 1. Right end DOWN means positive x, negative y.
    const float right[3] = { 1.0f, 0.0f, 0.0f };
    const float screenX = right[0] * rows[0] + right[1] * rows[1] + right[2] * rows[2];
    const float screenY = right[0] * rows[4] + right[1] * rows[5] + right[2] * rows[6];
    CheckNear(screenX, std::cos(25.0f * NMSHT::kDegToRad), 1e-4f,
              "a point to the camera's right stays on the right under roll");
    CheckNear(screenY, -std::sin(25.0f * NMSHT::kDegToRad), 1e-4f,
              "a positive roll puts the horizon's right end DOWN, as measured in game");

    float fwd[3];
    ForwardOf(rows, fwd);
    CheckNear(fwd[2], -1.0f, 1e-4f, "a pure roll does not change where the view points");
}

void APositiveXMovesTheEyeLeft() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 0.0f, 0.0f, 0.0f, true, 0.30f, 0.0f, 0.0f, rows);

    // The camera's right is +X, so moving LEFT is -X. x is mirrored at the
    // boundary; without that negation the eye would go the other way and
    // leaning would look like it works while going backwards.
    CheckNear(rows[12], clean[12] - 0.30f, 1e-5f,
              "a positive tracker x moves the eye to the camera's LEFT");
    CheckNear(rows[13], clean[13], 1e-5f, "a pure x lean does not move the eye up");
    CheckNear(rows[14], clean[14], 1e-5f, "a pure x lean does not move the eye forward");
}

void APositiveYMovesTheEyeUp() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 0.0f, 0.0f, 0.0f, true, 0.0f, 0.20f, 0.0f, rows);

    CheckNear(rows[13], clean[13] + 0.20f, 1e-5f,
              "a positive tracker y moves the eye UP, so y passes through");
}

void ANegativeZMovesTheEyeForward() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 0.0f, 0.0f, 0.0f, true, 0.0f, 0.0f, -0.40f, rows);

    // Forward is -Z for this camera, so a forward lean must DECREASE z. The
    // processor's forward lean is negative z and it is added along row 2
    // unnegated - which only lands forward because row 2 points backward. This
    // is the case that established the basis convention in the first place.
    float fwd[3];
    ForwardOf(clean, fwd);
    CheckNear(rows[14], clean[14] - 0.40f, 1e-5f,
              "a negative tracker z leans the eye FORWARD along -row2");
    CheckNear(fwd[2], -1.0f, 1e-5f, "and forward really is -row2 for that camera");
}

void TheLeanIsResolvedAgainstTheCleanBasisNotTheRotatedOne() {
    float clean[kTransformFloats];
    MakeLevelCamera(clean);

    // A big yaw, so a lean resolved against the rotated basis would land
    // somewhere obviously different from one resolved against the clean basis.
    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 90.0f, 0.0f, 0.0f, true, 0.30f, 0.0f, 0.0f, rows);

    // Still straight along the CLEAN camera's right axis, negated. If the lean
    // followed the head instead of the body it would have moved along z.
    CheckNear(rows[12], clean[12] - 0.30f, 1e-5f,
              "the lean follows the body, not the head-rotated view");
    CheckNear(rows[14], clean[14], 1e-5f,
              "and a yaw does not leak the lean onto another axis");
}

void ComposingWithoutPositionLeavesTheEyeWhereItWas() {
    float clean[kTransformFloats];
    MakeCamera(clean);

    float rows[kTransformFloats];
    ComposeTrackedRows(clean, 17.0f, -8.0f, 4.0f, false, 9.0f, 9.0f, 9.0f, rows);

    for (int i : { 12, 13, 14, 15 }) {
        CheckNear(rows[i], clean[i], kTol,
                  "rotation-only tracking never moves the eye");
    }
    for (int i : { 16, 17, 18, 19 }) {
        CheckNear(rows[i], clean[i], kTol, "and never touches the cell part");
    }
}

void YawModesPreservePositionAndUseDifferentAxes() {
    const float up[3] = {0, 1, 0};
    float clean[kTransformFloats], local[kTransformFloats], world[kTransformFloats];
    MakeCamera(clean);
    ComposeTrackedRows(clean, 25, -12, 7, true, 0.1f, 0.2f, -0.3f, local);
    ComposeTrackedRows(clean, 25, -12, 7, true, 0.1f, 0.2f, -0.3f, world, up);
    for (int i = 0; i < kTransformFloats; ++i)
        CheckNear(world[i], local[i], kTol, "yaw modes agree with a level clean camera");

    float tilt[9];
    BuildHeadRot3x3(0, 50, 20, tilt);
    PreMultiplyRotation(clean, tilt);
    ComposeTrackedRows(clean, 35, 0, 0, true, 0.1f, 0.2f, -0.3f, local);
    ComposeTrackedRows(clean, 35, 0, 0, true, 0.1f, 0.2f, -0.3f, world, up);
    Check(!BasisEqual(local, world), "yaw modes differ when the clean camera is tilted");
    for (int i : {1, 5, 9})
        CheckNear(world[i], clean[i], kTol, "world yaw preserves each basis vector's world Y");
    for (int i = 12; i < kTransformFloats; ++i)
        CheckNear(world[i], local[i], kTol, "yaw mode leaves lean and floating-origin cells unchanged");

    float restored[kTransformFloats];
    ComposeTrackedRows(clean, 35, 0, 0, true, 0.1f, 0.2f, -0.3f, restored);
    for (int i = 0; i < kTransformFloats; ++i)
        CheckNear(restored[i], local[i], kTol, "switching back restores camera-local composition");
}

void GravityYawPreservesElevationAtThePoles() {
    const float up[3] = {0.36f, 0.48f, 0.8f};
    for (float pitch : {-90.0f, -89.9f, 0.0f, 89.9f, 90.0f}) {
        float clean[kTransformFloats], rows[kTransformFloats], tilt[9];
        MakeCamera(clean);
        BuildHeadRot3x3(0, pitch, 23, tilt);
        PreMultiplyRotation(clean, tilt);
        ComposeTrackedRows(clean, 63, 0, 0, false, 0, 0, 0, rows, up);
        for (int row : {0, 4, 8}) {
            float before = 0, after = 0, norm = 0;
            for (int j = 0; j < 3; ++j) {
                before += clean[row + j] * up[j];
                after += rows[row + j] * up[j];
                norm += rows[row + j] * rows[row + j];
            }
            CheckNear(after, before, kTol, "gravity yaw preserves elevation about arbitrary up");
            CheckNear(norm, 1, kTol, "gravity yaw stays normalized at vertical camera pitch");
        }
        for (int i = 12; i < kTransformFloats; ++i)
            CheckNear(rows[i], clean[i], kTol, "gravity yaw leaves the eye and cell unchanged");
    }
}

// Sights locked places the multitool at the leaned eye, true free look at the
// clean one, and both with the clean basis for the same pose.
void TheWeaponEyeFollowsTheMode() {
    float clean[kTransformFloats], applied[kTransformFloats];
    float locked[kTransformFloats], freeLook[kTransformFloats];
    MakeCamera(clean);
    ComposeTrackedRows(clean, 20, -10, 5, true, 0.25f, 0.1f, -0.2f, applied);
    WeaponCameraRows(clean, applied, 1.0f, locked);
    WeaponCameraRows(clean, applied, 0.0f, freeLook);
    for (int i = 12; i < 15; ++i) {
        CheckNear(locked[i], applied[i], kTol, "sights locked: the weapon's eye is the leaned eye");
        CheckNear(freeLook[i], clean[i], kTol, "true free look: the weapon's eye is the clean eye");
    }
    Check(BasisEqual(locked, clean) && BasisEqual(freeLook, clean),
          "both modes place the weapon with the clean basis");
    for (int i = 15; i < kTransformFloats; ++i) {
        CheckNear(locked[i], clean[i], kTol, "sights locked leaves the floating-origin cell alone");
        CheckNear(freeLook[i], clean[i], kTol, "true free look leaves the floating-origin cell alone");
    }
}

// Between the two modes, while the toggle's transition runs, the weapon's eye
// sits that share of the way from the clean eye to the leaned one.
void TheWeaponEyeSlidesBetweenTheModes() {
    float clean[kTransformFloats], applied[kTransformFloats], rows[kTransformFloats];
    MakeCamera(clean);
    ComposeTrackedRows(clean, 20, -10, 5, true, 0.25f, 0.1f, -0.2f, applied);
    WeaponCameraRows(clean, applied, 0.25f, rows);
    for (int i = 12; i < 15; ++i)
        CheckNear(rows[i], clean[i] + 0.25f * (applied[i] - clean[i]), kTol,
                  "a quarter of the way through, the eye is a quarter of the lean from the clean eye");
    Check(BasisEqual(rows, clean), "mid-transition the weapon keeps the clean basis");
}

// 1.0000 at the un-zoomed field whatever FOV the player picked; under a zoom
// yaw, pitch and the lateral lean scale, and roll and the lean along the view
// do not.
void ZoomScalesYawPitchAndTheLateralLeanOnly() {
    for (float scale : {0.8f, 1.0f, 1.2667f, 1.3333f, 1.6f})
        CheckNear(ZoomFactor(kUnzoomedCameraField, scale), 1.0f, 1e-6f, "the factor is 1 when nothing is zoomed");

    const float factor = ZoomFactor(40.0f, 1.0f);
    Check(factor > 0.0f && factor < 1.0f, "a narrower field shrinks the factor");
    CheckNear(factor, std::tan(10.0f * kDegToRad) / std::tan(18.75f * kDegToRad), 1e-6f,
              "the factor is the ratio of the vertical half-angle tangents");

    AppliedPose pose{12.0f, -8.0f, 15.0f, 0.2f, -0.1f, -0.3f};
    ScalePoseForZoom(factor, pose);
    CheckNear(std::tan(pose.yaw * kDegToRad), std::tan(12.0f * kDegToRad) * factor, 1e-5f,
              "yaw scales by the factor");
    CheckNear(std::tan(pose.pitch * kDegToRad), std::tan(-8.0f * kDegToRad) * factor, 1e-5f,
              "pitch scales by the factor");
    CheckNear(pose.x, 0.2f * factor, 1e-6f, "x scales linearly");
    CheckNear(pose.y, -0.1f * factor, 1e-6f, "y scales linearly");
    Check(pose.z == -0.3f, "the lean along the view is never scaled");
    Check(pose.roll == 15.0f, "roll is never touched");

    AppliedPose unzoomed{12.0f, -8.0f, 15.0f, 0.2f, -0.1f, -0.3f};
    ScalePoseForZoom(1.0f, unzoomed);
    CheckNear(unzoomed.yaw, 12.0f, 1e-4f, "a factor of 1 leaves yaw alone");
    CheckNear(unzoomed.pitch, -8.0f, 1e-4f, "a factor of 1 leaves pitch alone");
}

// Leaning in is never cut short by a zoom: a forward lean of the whole
// PositionLimitZ moves the eye that far along the view at any zoom factor.
void AForwardLeanIsAppliedInFullAtAnyZoom() {
    const float limitZ = cameraunlock::PositionSettings{}.limit_z;
    float clean[kTransformFloats], applied[kTransformFloats];
    MakeCamera(clean);
    for (float factor : {1.0f, ZoomFactor(40.0f, 1.0f), ZoomFactor(10.0f, 1.3333f)}) {
        AppliedPose pose{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -limitZ};
        ScalePoseForZoom(factor, pose);
        ComposeTrackedRows(clean, pose.yaw, pose.pitch, pose.roll, true, pose.x, pose.y, pose.z, applied);
        float travel = 0.0f;
        for (int i = 0; i < 3; ++i) travel += (applied[12 + i] - clean[12 + i]) * -clean[8 + i];
        CheckNear(travel, limitZ, kTol, "the eye travels the whole forward limit along the view");
    }
}

// The pose as the commit hook shapes it for one frame: the stock sights share
// first, then the zoom.
AppliedPose ShapedPose(AdsFade& fade, AimMode mode, bool aiming, unsigned long long nowMs, float zoom = 1.0f) {
    AppliedPose pose{20.0f, -10.0f, 7.0f, 0.25f, 0.1f, -0.4f};
    ScalePoseForStockSights(fade.Update(StockSightsEngaged(mode, aiming), nowMs), pose);
    ScalePoseForZoom(zoom, pose);
    return pose;
}

bool PoseUntouched(const AppliedPose& p) {
    return p.yaw == 20.0f && p.pitch == -10.0f && p.roll == 7.0f && p.x == 0.25f && p.y == 0.1f && p.z == -0.4f;
}

// At the hip stock sights passes the pose through. With the aim zoom in, yaw,
// pitch and all three lean axes are gone and roll is the tracker's roll.
void StockSightsTakesTheHeadOutOfTheAimAndKeepsRoll() {
    AdsFade fade;
    Check(PoseUntouched(ShapedPose(fade, AimMode::StockSights, false, 1000)), "stock sights at the hip passes the pose through");
    ShapedPose(fade, AimMode::StockSights, true, 2000);
    const AppliedPose up = ShapedPose(fade, AimMode::StockSights, true, 2000 + AdsFade::kLowerMs);
    Check(up.yaw == 0.0f && up.pitch == 0.0f, "aim zoom in: yaw and pitch are gone");
    Check(up.x == 0.0f && up.y == 0.0f && up.z == 0.0f, "aim zoom in: the whole lean is gone, the part along the view too");
    Check(up.roll == 7.0f, "aim zoom in: roll is the tracker's roll");
}

// Part way through, yaw, pitch and the lean carry the same share and roll is
// whole. A reversal, from the aim button or from the mode key, continues from
// where the transition is.
void StockSightsEasesAndReversesWithoutAStep() {
    AdsFade fade;
    ShapedPose(fade, AimMode::StockSights, true, 1000);
    const AppliedPose mid = ShapedPose(fade, AimMode::StockSights, true, 1000 + AdsFade::kLowerMs / 2);
    const float share = mid.yaw / 20.0f;
    Check(share > 0.0f && share < 1.0f, "mid-transition the share is between the ends");
    CheckNear(mid.pitch, -10.0f * share, kTol, "pitch carries the same share as yaw");
    CheckNear(mid.x, 0.25f * share, kTol, "x carries the same share");
    CheckNear(mid.y, 0.1f * share, kTol, "y carries the same share");
    CheckNear(mid.z, -0.4f * share, kTol, "z carries the same share");
    Check(mid.roll == 7.0f, "roll is untouched mid-transition");

    const AppliedPose released = ShapedPose(fade, AimMode::StockSights, false, 1001 + AdsFade::kLowerMs / 2);
    CheckNear(released.yaw, mid.yaw, 0.5f, "releasing the aim button continues from where the transition was");

    AdsFade keyed;
    ShapedPose(keyed, AimMode::StockSights, true, 1000);
    const AppliedPose before = ShapedPose(keyed, AimMode::StockSights, true, 1000 + AdsFade::kLowerMs / 2);
    const AppliedPose after = ShapedPose(keyed, AimMode::SightsLocked, true, 1001 + AdsFade::kLowerMs / 2);
    CheckNear(after.yaw, before.yaw, 0.5f, "the mode key mid-aim continues from where the transition was");
    const AppliedPose back = ShapedPose(keyed, AimMode::SightsLocked, true, 5000);
    Check(PoseUntouched(back), "and eases the whole pose back in");
}

// In the other three modes the share is 1 with the aim zoom in or out, and
// modes 2 and 3 give the same pose and the same weapon eye.
void TheOtherModesNeverEaseThePose() {
    for (AimMode mode : {AimMode::SightsLocked, AimMode::FreeLookMarker, AimMode::TrueFreeLook}) {
        AdsFade fade;
        Check(PoseUntouched(ShapedPose(fade, mode, false, 1000)), "hip: the pose passes through");
        Check(PoseUntouched(ShapedPose(fade, mode, true, 2000)), "aim zoom in: rotation and lean are untouched");
        Check(PoseUntouched(ShapedPose(fade, mode, true, 9000)), "and stay untouched");
    }
    Check(IsFreeLook(AimMode::FreeLookMarker) && IsFreeLook(AimMode::TrueFreeLook),
          "modes 2 and 3 place the weapon from the same eye");
    Check(!IsFreeLook(AimMode::SightsLocked), "sights locked places the weapon from the leaned eye");
    Check(!IsFreeLook(cameraunlock::ads::DecodeAimMode(true, false, true)),
          "stock sights places the weapon as sights locked does, with TrueFreeLook set beside it too");
}

// Leaning in with the aim zoom in: in modes 1 to 3 the whole forward limit is
// applied at any zoom, and in stock sights none of it is.
void TheForwardLeanThroughTheAimZoom() {
    const float tight = ZoomFactor(10.0f, 1.0f);
    for (AimMode mode : {AimMode::SightsLocked, AimMode::FreeLookMarker, AimMode::TrueFreeLook}) {
        AdsFade fade;
        ShapedPose(fade, mode, true, 1000, tight);
        Check(ShapedPose(fade, mode, true, 5000, tight).z == -0.4f, "modes 1 to 3: the forward lean is whole through the tightest zoom");
    }
    AdsFade fade;
    ShapedPose(fade, AimMode::StockSights, true, 1000, tight);
    Check(ShapedPose(fade, AimMode::StockSights, true, 5000, tight).z == 0.0f, "stock sights: no forward lean with the aim zoom in");
}

}  // namespace

int main() {
    ZeroRotationIsIdentity();
    YawModesPreservePositionAndUseDifferentAxes();
    GravityYawPreservesElevationAtThePoles();
    HeadRotationIsOrthonormal();
    SingleAxisSigns();
    CompositionOrderIsYawPitchRoll();
    PreMultiplyByIdentityLeavesTheBasisAlone();
    PreMultiplyIsCameraLocal();
    WriteBasisAndPositionLeavesTheCellPartAlone();
    BasisEqualComparesOnlyTheOrientation();
    APositiveYawSwingsTheViewRight();
    APositivePitchLooksUp();
    APositiveRollTiltsTheHorizonClockwise();
    APositiveXMovesTheEyeLeft();
    APositiveYMovesTheEyeUp();
    ANegativeZMovesTheEyeForward();
    TheLeanIsResolvedAgainstTheCleanBasisNotTheRotatedOne();
    ComposingWithoutPositionLeavesTheEyeWhereItWas();
    TheWeaponEyeFollowsTheMode();
    TheWeaponEyeSlidesBetweenTheModes();
    ZoomScalesYawPitchAndTheLateralLeanOnly();
    AForwardLeanIsAppliedInFullAtAnyZoom();
    StockSightsTakesTheHeadOutOfTheAimAndKeepsRoll();
    StockSightsEasesAndReversesWithoutAStep();
    TheOtherModesNeverEaseThePose();
    TheForwardLeanThroughTheAimZoom();

    if (g_failures != 0) {
        std::printf("camera_math_test: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("camera_math_test: all cases passed\n");
    return EXIT_SUCCESS;
}
