#pragma once

// ============================================================================
//  OscillatorGainVoice.h
//  Amplitude-domain effects: tremolo and ring modulation.
//
//  Tremolo gain moves are slew-limited (full range within 0.5 ms) to avoid
//  clicks on square LFO edges.  Ring modulation is a true balanced
//  modulator: the 5 Hz high-pass only removes the DC that asymmetric
//  carrier shapes can create; silent input stays silent (0 * carrier == 0).
// ============================================================================

#include <algorithm>
#include <cmath>

#include "OnePole.h"
#include "ParameterRanges.h"
#include "Safety.h"

namespace bluecheese::dsp
{

class OscillatorGainVoice final
{
public:
    void prepare (double internalSampleRate) noexcept
    {
        sampleRate_ = internalSampleRate;
        dcBlockHighPass_.prepare (kDcBlockCutoffHz, internalSampleRate);
        clear();
    }

    void clear() noexcept
    {
        gainState_ = 1.0f;
        dcBlockHighPass_.reset();
    }

    [[nodiscard]] float processTremolo (float input, float targetGain) noexcept
    {
        const float maxStep = sampleRate_ > 0.0 ? static_cast<float> (1.0 / (kTremoloFullRangeSeconds * sampleRate_)) : 1.0f;
        const float delta = std::clamp (targetGain - gainState_, -maxStep, maxStep);
        gainState_ = std::clamp (gainState_ + delta, 0.0f, 1.0f);

        return sanitizeSample (input) * gainState_;
    }

    [[nodiscard]] float processRingMod (float input, float carrier) noexcept
    {
        return dcBlockHighPass_.process (sanitizeSample (input) * carrier);
    }

    void resetRingModDc() noexcept { dcBlockHighPass_.reset(); }
    void resetTremoloGain() noexcept { gainState_ = 1.0f; }

private:
    static constexpr double kDcBlockCutoffHz = 5.0;
    static constexpr double kTremoloFullRangeSeconds = 0.0005; // 0.5 ms for a 0->1 gain sweep

    OnePoleHighPass dcBlockHighPass_;
    float gainState_ = 1.0f;
    double sampleRate_ = kFallbackSampleRateHz;
};

} // namespace bluecheese::dsp
