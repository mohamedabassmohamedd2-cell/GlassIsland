#pragma once
#include <algorithm>
#include <cmath>
#include "Spring.h"

// Motion vocabulary shared by every surface, built on the damped spring in Spring.h
// (x'' = -k (x - target) - c x', fixed sub-steps <= 1/240 s, dt clamped to 1/30 s).
// Springs keep position and velocity when retargeted, so interrupted motion never jumps.
namespace Anim {

// A spring described by natural frequency (rad/s) and damping ratio: k = w0^2, c = 2 zeta w0.
struct SpringParams {
    float omega;
    float zeta;
};

// Hover highlights, focus rings, tab switches: ~135 ms, no visible overshoot.
inline constexpr SpringParams kMicroSnap{28.f, 0.88f};
// Island pill <-> card, launcher reveal, quick settings: ~185 ms with a hint of elasticity.
inline constexpr SpringParams kSurfaceMorph{22.f, 0.82f};
// Drag-and-drop shelf expansion and snap overlays.
inline constexpr SpringParams kShelfCatch{18.f, 0.90f};

// Strict rest threshold used to stop the render loop.
inline constexpr float kRestEpsilon = 0.001f;

inline void Configure(Spring& s, SpringParams p, float epsilon = kRestEpsilon) {
    s.Configure(p.omega * p.omega, 2.f * p.zeta * p.omega, epsilon);
}

inline bool AtRest(const Spring& s, float epsilon = kRestEpsilon) {
    return std::fabs(s.value - s.target) < epsilon && std::fabs(s.velocity) < epsilon;
}

using Spring1D = Spring;

struct Spring2D {
    Spring x, y;

    void Configure(SpringParams p, float epsilon = kRestEpsilon) {
        Anim::Configure(x, p, epsilon);
        Anim::Configure(y, p, epsilon);
    }
    void SetTarget(float tx, float ty) { x.target = tx, y.target = ty; }
    void SetImmediate(float vx, float vy) { x.SetImmediate(vx), y.SetImmediate(vy); }
    void Step(float dt) { x.Step(dt), y.Step(dt); }
    bool AtRest(float epsilon = kRestEpsilon) const { return Anim::AtRest(x, epsilon) && Anim::AtRest(y, epsilon); }
};

// Choreographed content reveal: the container moves first, then children fade in from 6 px
// below, one after another, 25 ms apart. `elapsed` is seconds since the container's reveal
// clock started (negative before it starts).
struct Reveal {
    float opacity;
    float offsetY;  // DIP; draw the child this far below its resting place
};
inline constexpr float kRevealStagger = 0.025f, kRevealDuration = 0.14f, kRevealRise = 6.f;

inline Reveal ChildReveal(float elapsed, int index) {
    const float t = std::clamp((elapsed - kRevealStagger * static_cast<float>(std::max(0, index))) / kRevealDuration, 0.f, 1.f);
    const float eased = 1.f - (1.f - t) * (1.f - t) * (1.f - t);  // ease-out cubic
    return {eased, kRevealRise * (1.f - eased)};
}

// True once the last of `count` children has finished revealing.
inline bool RevealDone(float elapsed, int count) {
    return elapsed >= kRevealStagger * static_cast<float>(std::max(0, count - 1)) + kRevealDuration;
}
}  // namespace Anim
