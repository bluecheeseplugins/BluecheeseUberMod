#pragma once

// ============================================================================
//  Lfo.h
//  Low-frequency oscillator waveforms for the modulation engine.
//
//  * sine / triangle            — analytic shapes (triangle corners get a
//                                 tiny one-pole smoothing, see LfoVoice).
//  * square / sawtooth          — PolyBLEP band-limited discontinuities,
//                                 so fast rates do not spray aliasing into
//                                 the audio band.  Sign convention verified
//                                 numerically against the naive waveforms.
//  * random                     — deterministic hash of the segment index:
//                                 reproducible renders on any sample rate or
//                                 block size, smooth cosine interpolation
//                                 between segment values.
//
//  Phase is kept in double precision (fraction + cycle counter) so that
//  changing the rate never causes a phase jump.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "OnePole.h"
#include "Smoother.h"

namespace bluecheese::dsp
{

enum class LfoWaveform { sine, triangle, square, sawtooth, random, count };

// Total number of playable waveforms (the count sentinel is never played).
inline constexpr int kLfoWaveformCount = static_cast<int> (LfoWaveform::count);

// Fixed per-voice seeds (shared by the engine and the editor preview).
inline constexpr std::uint64_t kLfoSeedLeft = 0x5eed0001ULL;
inline constexpr std::uint64_t kLfoSeedRight = 0x5eed0002ULL;

struct PhaseState final
{
    double fraction = 0.0;   // [0, 1)
    std::int64_t cycle = 0;  // completed cycles

    void advance (double increment) noexcept
    {
        fraction += increment;
        if (fraction >= 1.0)
        {
            fraction -= 1.0;
            ++cycle;
        }
    }

    void reset() noexcept
    {
        fraction = 0.0;
        cycle = 0;
    }
};

// PolyBLEP correction term.  `phase` is in [0,1), `dt` is the phase increment
// per sample.  Returns 0 away from the discontinuity at phase 0/1.
[[nodiscard]] inline float polyBlep (float phase, float dt) noexcept
{
    if (dt <= 0.0f)
        return 0.0f; // degenerate increment: no correction (defensive; engine rates are clamped > 0)

    if (phase < dt)
    {
        const float u = phase / dt;
        return 2.0f * u - u * u - 1.0f;
    }

    if (phase > 1.0f - dt)
    {
        const float u = (phase - 1.0f) / dt;
        return u * u + 2.0f * u + 1.0f;
    }

    return 0.0f;
}

// Deterministic pseudo-random value in [-1, 1) for a segment index.
// splitmix64 finaliser over (seed, cycle) — no RNG state required.
[[nodiscard]] inline float randomSegmentValue (std::int64_t cycle, std::uint64_t seed) noexcept
{
    std::uint64_t z = seed + 0x9e3779b97f4a7c15ULL * (static_cast<std::uint64_t> (cycle) + 1ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    z = z ^ (z >> 31);

    constexpr double scale = 1.0 / 16777216.0; // 2^24
    const double unit = static_cast<double> (z >> 40) * scale; // [0, 1)
    return static_cast<float> (unit * 2.0 - 1.0);
}

// Raw (stateless) waveform value.  Triangle is returned unsmoothed here;
// LfoVoice applies the corner smoothing.  dt is only used by square/saw.
[[nodiscard]] inline float shapeValueRaw (LfoWaveform waveform, double phaseFraction,
                                          std::int64_t cycle, float dt, std::uint64_t seed) noexcept
{
    const auto p = static_cast<float> (phaseFraction);

    switch (waveform)
    {
        case LfoWaveform::sine:
        {
            // Float sine: the argument lies in [0, 2*pi), where float has
            // ~1e-7 relative accuracy — far below audibility, and several
            // times cheaper than the double version in the per-sample loop.
            return std::sin (2.0f * std::numbers::pi_v<float> * static_cast<float> (phaseFraction));
        }
        case LfoWaveform::triangle:
            return p < 0.5f ? (-1.0f + 4.0f * p) : (3.0f - 4.0f * p);

        case LfoWaveform::square:
        {
            const float naive = p < 0.5f ? 1.0f : -1.0f;
            const float wrapped = p + 0.5f >= 1.0f ? p - 0.5f : p + 0.5f;
            return naive + polyBlep (p, dt) - polyBlep (wrapped, dt);
        }
        case LfoWaveform::sawtooth:
            return (2.0f * p - 1.0f) - polyBlep (p, dt);

        case LfoWaveform::random:
        {
            const float previous = randomSegmentValue (cycle - 1, seed);
            const float current = randomSegmentValue (cycle, seed);
            const double blend = 0.5 - 0.5 * std::cos (std::numbers::pi * phaseFraction);
            return static_cast<float> (previous + (static_cast<double> (current) - static_cast<double> (previous)) * blend);
        }

        case LfoWaveform::count:
            break; // sentinel: not a playable waveform
    }

    return 0.0f;
}

// ============================================================================
//  Stateful per-voice LFO evaluator (adds triangle-corner smoothing).
// ============================================================================
class LfoVoice final
{
public:
    explicit LfoVoice (std::uint64_t seedToUse) noexcept : seed_ (seedToUse) {}

    void reset() noexcept
    {
        triangleState_ = 0.0f;
        triangleReady_ = false;
    }

    [[nodiscard]] float nextValue (const PhaseState& phase, LfoWaveform waveform,
                                   float phaseIncrement, double internalSampleRate) noexcept
    {
        float value = shapeValueRaw (waveform, phase.fraction, phase.cycle, phaseIncrement, seed_);

        if (waveform == LfoWaveform::triangle)
        {
            // Smooth only the corners: tau = period * 0.002 clamped to
            // [0.1 ms, 2 ms] (release specification §8.2).
            double coefficient = 1.0;
            if (phaseIncrement > 0.0f && internalSampleRate > 0.0)
            {
                const double periodSeconds = 1.0 / (static_cast<double> (phaseIncrement) * internalSampleRate);
                const double tau = std::clamp (periodSeconds * kTriangleTauPeriodFraction,
                                               kTriangleTauMinSeconds, kTriangleTauMaxSeconds);
                coefficient = coeffFromTimeConstant (tau, internalSampleRate);
            }

            if (! triangleReady_)
            {
                triangleState_ = value;
                triangleReady_ = true;
            }
            else
            {
                triangleState_ += static_cast<float> (coefficient * (static_cast<double> (value) - triangleState_));
            }

            value = triangleState_;
        }

        return value;
    }

private:
    static constexpr double kTriangleTauPeriodFraction = 0.002;
    static constexpr double kTriangleTauMinSeconds = 0.0001;
    static constexpr double kTriangleTauMaxSeconds = 0.002;

    std::uint64_t seed_;
    float triangleState_ = 0.0f;
    bool triangleReady_ = false;
};

} // namespace bluecheese::dsp
