#pragma once
#include <algorithm>
#include <cmath>

// Damped harmonic spring. Motion is physical and preserves velocity when targets
// change mid-flight, so interrupted animations never jump.
struct Spring {
    enum class Preset { Snappy, Fluid, Bouncy, Critical };

    float value = 0.f;
    float target = 0.f;
    float velocity = 0.f;
    float stiffness = 400.f;
    float damping = 28.f;
    float epsilon = 0.01f;

    void Configure(float k, float d, float eps) { stiffness = k; damping = d; epsilon = eps; }

    void ConfigurePreset(Preset preset, float eps = 0.01f) {
        float k = 400.f, ratio = 1.f;
        switch (preset) {
        case Preset::Snappy: k = 900.f; ratio = 0.88f; break;
        case Preset::Fluid: k = 360.f; ratio = 1.f; break;
        case Preset::Bouncy: k = 520.f; ratio = 0.62f; break;
        case Preset::Critical: k = 400.f; ratio = 1.f; break;
        }
        Configure(k, 2.f * std::sqrt(k) * ratio, eps);
    }

    static float ExponentialDecay(float value, float target, float rate, float dt) {
        dt = std::clamp(dt, 0.f, 1.f / 30.f);
        return target + (value - target) * std::exp(-std::max(0.f, rate) * dt);
    }

    void SetImmediate(float v) { value = target = v; velocity = 0.f; }
    void Snap() { value = target; velocity = 0.f; }

    void SnapToPixels(float dpiScale) {
        if (!Settled() || dpiScale <= 0.f) return;
        value = target = std::round(target * dpiScale) / dpiScale;
        velocity = 0.f;
    }

    void Step(float dt) {
        dt = std::clamp(dt, 0.f, 1.f / 30.f);
        // Fixed sub-steps (<= 1/240 s) keep stiff springs stable at any frame rate.
        int n = static_cast<int>(std::ceil(dt * 240.f));
        if (n < 1) n = 1;
        if (n > 8) n = 8;
        const float h = dt / static_cast<float>(n);
        for (int i = 0; i < n; ++i) {
            const float force = -stiffness * (value - target) - damping * velocity;
            velocity += force * h;
            value += velocity * h;
        }
    }

    bool Settled() const {
        return std::fabs(value - target) < epsilon && std::fabs(velocity) < epsilon * 20.f;
    }
};