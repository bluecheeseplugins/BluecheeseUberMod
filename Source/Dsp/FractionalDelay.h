#pragma once

// ============================================================================
//  FractionalDelay.h
//  Windowed-sinc fractional-delay line.
//
//  Why a custom kernel instead of juce::dsp::DelayLine?
//  Measured frequency-response error (worst case over all fractional phases,
//  48 kHz, see Bluecheese_UberMod_DEEP_RESEARCH_RU.md §4.1):
//      linear            ~ -14 dB @10 kHz      (audible HF loss)
//      Lagrange 4-point  ~  -8 dB @15 kHz      (audible HF loss)
//      Lanczos a=8 (16t)   -47 dB <=15k, -41 dB <=18k
//      Kaiser R=12,B=9(24t)-90 dB <=15k, -83 dB <=18k   <-- chosen
//  The 24-tap Kaiser kernel costs a few extra MACs per sample and buys
//  roughly 40 dB of extra accuracy where the ear can hear the difference.
//
//  Weights live in a precomputed table: 2048 fractional phases x 24 taps.
//  Adjacent phases are linearly interpolated at read time; with 2048 steps
//  the interpolation error of the weights themselves is negligible.
//
//  Read semantics (matching the release specification §6):
//    read(delaySamples) returns the signal at absolute position
//    (writePos - delaySamples), where writePos is the index of the next
//    sample to be written.  Callers read *before* writing the current input
//    sample.  Integer delays are exact (sinc of integers is a delta), so a
//    zero delay with an integer value returns the previous sample through
//    the delta tap — see Engine/Processor usage notes.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace bluecheese::dsp
{

[[nodiscard]] inline int nextPow2 (int value) noexcept
{
    int result = 1;
    while (result < value)
        result <<= 1;
    return result;
}

// Modified Bessel function I0(x) via its (fast-converging) power series.
// Only used while building the weight table, never in the audio thread loop.
[[nodiscard]] inline double besselI0 (double x) noexcept
{
    double sum = 1.0;
    double term = 1.0;
    const double quarterX2 = (x * x) * 0.25;

    constexpr int kMaxSeriesTerms = 64;
    constexpr double kConvergenceEpsilon = 1.0e-15;

    for (int k = 1; k < kMaxSeriesTerms; ++k)
    {
        term *= quarterX2 / (static_cast<double> (k) * static_cast<double> (k));
        sum += term;
        if (term < sum * kConvergenceEpsilon)
            break;
    }

    return sum;
}

[[nodiscard]] inline double sinc (double x) noexcept
{
    if (std::abs (x) < 1.0e-12)
        return 1.0;

    const double piX = std::numbers::pi * x;
    return std::sin (piX) / piX;
}

// ============================================================================
//  Kaiser windowed-sinc weight table, kRadius 12, kBeta 9, 24 taps.
//  Tap j corresponds to integer offset k = j - 11 (range -11..+12) relative
//  to the floor of the read position.
// ============================================================================
class KaiserSincTable final
{
public:
    static constexpr int kRadius = 12;
    static constexpr int kTapCount = 2 * kRadius;          // 24
    static constexpr int kPhaseSteps = 2048;              // fractional phases
    static constexpr double kBeta = 9.0;

    KaiserSincTable() { build(); }

    [[nodiscard]] const float* data() const noexcept { return weights.data(); }

    // Weight of tap `tap` at fractional phase index `phase` (0..kPhaseSteps).
    [[nodiscard]] float weight (int phase, int tap) const noexcept
    {
        return weights[static_cast<std::size_t> (phase) * kTapCount + static_cast<std::size_t> (tap)];
    }

private:
    void build()
    {
        weights.assign (static_cast<std::size_t> (kPhaseSteps + 1) * kTapCount, 0.0f);
        const double normalisation = besselI0 (kBeta);

        for (int phase = 0; phase <= kPhaseSteps; ++phase)
        {
            const double frac = static_cast<double> (phase) / kPhaseSteps;
            double sum = 0.0;

            for (int tap = 0; tap < kTapCount; ++tap)
            {
                const double k = static_cast<double> (tap - (kRadius - 1)); // -11..+12
                const double d = k - frac;

                double w = 0.0;
                if (std::abs (d) < kRadius)
                {
                    const double ratio = d / kRadius;
                    const double window = besselI0 (kBeta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio)))
                                        / normalisation;
                    w = sinc (d) * window;
                }

                weights[static_cast<std::size_t> (phase) * kTapCount + static_cast<std::size_t> (tap)]
                    = static_cast<float> (w);
                sum += w;
            }

            // Normalise so DC gain is exactly 1 for every fractional phase.
            if (sum != 0.0)
            {
                const float scale = static_cast<float> (1.0 / sum);
                for (int tap = 0; tap < kTapCount; ++tap)
                    weights[static_cast<std::size_t> (phase) * kTapCount + static_cast<std::size_t> (tap)] *= scale;
            }
        }
    }

    std::vector<float> weights;
};

// ============================================================================
//  Circular fractional-delay line.  All operations are allocation-free after
//  prepare(); prepare() itself is only called from prepareToPlay / suspend.
// ============================================================================
class FractionalDelayLine final
{
public:
    void prepare (int capacityPow2, const float* sincWeights) noexcept
    {
        buffer_.assign (static_cast<std::size_t> (capacityPow2), 0.0f);
        mask_ = capacityPow2 - 1;
        weights_ = sincWeights;
        writePos_ = 0;
        ready_ = sincWeights != nullptr && capacityPow2 >= kMinCapacityPow2;
    }

    void clear() noexcept
    {
        std::fill (buffer_.begin(), buffer_.end(), 0.0f);
        writePos_ = 0;
    }

    void pushSample (float sample) noexcept
    {
        buffer_[static_cast<std::size_t> (writePos_ & mask_)] = sample;
        ++writePos_;
    }

    // Signal at absolute position (writePos_ - delaySamples), sinc-interpolated.
    // Caller contract: read before pushing the current input sample.
    [[nodiscard]] float read (float delaySamples) const noexcept
    {
        if (! ready_)
            return 0.0f;

        const double readPos = static_cast<double> (writePos_) - static_cast<double> (delaySamples);
        const double baseDouble = std::floor (readPos);
        const auto base = static_cast<std::int64_t> (baseDouble);

        const float scaledPhase = static_cast<float> (readPos - baseDouble) * static_cast<float> (KaiserSincTable::kPhaseSteps);
        const int phaseIndex = std::min (KaiserSincTable::kPhaseSteps - 1, static_cast<int> (scaledPhase));
        const float phaseRemainder = scaledPhase - static_cast<float> (phaseIndex);

        float sum = 0.0f;
        const float* row0 = weights_ + static_cast<std::size_t> (phaseIndex) * KaiserSincTable::kTapCount;
        const float* row1 = row0 + KaiserSincTable::kTapCount;

        for (int tap = 0; tap < KaiserSincTable::kTapCount; ++tap)
        {
            const float w = (1.0f - phaseRemainder) * row0[tap] + phaseRemainder * row1[tap];
            const auto sampleIndex = base + static_cast<std::int64_t> (tap - (KaiserSincTable::kRadius - 1));
            sum += buffer_[static_cast<std::size_t> (sampleIndex & mask_)] * w;
        }

        return sum;
    }

private:
    static constexpr int kMinCapacityPow2 = 64; // must cover kernel kRadius + read look-ahead

    std::vector<float> buffer_;
    const float* weights_ = nullptr;
    std::int64_t writePos_ = 0;
    std::int64_t mask_ = 0;
    bool ready_ = false;
};

} // namespace bluecheese::dsp
