#pragma once

// ============================================================================
//  Safety.h
//  Transparent-until-needed soft limiting helpers.
//
//  These functions are the identity below their threshold and only bend the
//  signal far above the normal operating range.  They exist so that feedback
//  loops and extreme automation can never produce NaN/Inf or unbounded
//  growth, without colouring normal material.
// ============================================================================

#include <algorithm>
#include <cmath>

namespace bluecheese::dsp
{

[[nodiscard]] inline float sanitizeSample (float value) noexcept
{
    return std::isfinite (value) ? value : 0.0f;
}

// Soft knee saturator: identity for |v| <= threshold, then approaches
// threshold + knee asymptotically (tanh shoulder).
[[nodiscard]] inline float softSafety (float value, float threshold, float knee) noexcept
{
    const float magnitude = std::abs (value);

    if (magnitude <= threshold)
        return value;

    const float bent = threshold + knee * std::tanh ((magnitude - threshold) / knee);
    return std::copysign (bent, value);
}

// Feedback-loop safety used in the release specification (§9.4 of the spec):
// identity below 0.85, asymptote at 1.0.
[[nodiscard]] inline float softSafetyLoop (float value) noexcept
{
    return softSafety (value, 0.85f, 0.15f);
}

// Final master safety: identity below 2.0, asymptote at 2.5 (§10 of the spec).
[[nodiscard]] inline float softSafetyMaster (float value) noexcept
{
    return softSafety (value, 2.0f, 0.5f);
}

} // namespace bluecheese::dsp
