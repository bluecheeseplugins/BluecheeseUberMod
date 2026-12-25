#pragma once

// ============================================================================
//  PhaserVoice.h
//  Four cascaded first-order allpass sections (classic phaser topology).
//
//  g = (1 - tan(pi*f/Fs)) / (1 + tan(pi*f/Fs))   (bilinear transform)
//  per stage:  y = g*u + s ;  s = u - g*y
//
//  The moving parameter is the *frequency*, smoothed in the log2 domain
//  with a 0.8 ms one-pole before conversion to g.  Smoothing the frequency
//  (rather than the coefficient) keeps equal musical intervals equal and,
//  more importantly, removes the clicks that square/saw LFO edges would
//  otherwise inject through a per-sample coefficient jump (the lag at the
//  maximum 20 Hz LFO rate is ~6 degrees of the modulation cycle —
//  inaudible).  A static frequency snaps instantly on the first sample
//  after clear(), so steady-state measurements are exact.
//
//  Feedback is taken from the previous sample's damped output, so the loop
//  is never delay-free.  Every stage has exactly unity magnitude response;
//  only the phase (and therefore the notch positions) moves.
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "OnePole.h"
#include "ParameterRanges.h"
#include "Safety.h"
#include "Smoother.h"

namespace bluecheese::dsp
{

class PhaserVoice final
{
public:
    static constexpr int kNumStages = 4;

    void prepare (double internalSampleRate) noexcept
    {
        sampleRate_ = internalSampleRate > 0.0 ? internalSampleRate : kFallbackSampleRateHz;
        frequencySmoother_.prepare (kFrequencySmoothingTauSeconds, sampleRate_);
        highPass12Hz_.prepare (kFeedbackHighPassHz, sampleRate_);
        clear();
    }

    void clear() noexcept
    {
        stages_.fill (0.0f);
        highPass12Hz_.reset();
        feedbackLowPass_.reset();
        feedbackFromPreviousSample_ = 0.0f;
        frequencyReady_ = false;
    }

    [[nodiscard]] float process (float input, float targetFrequencyHz,
                                 float feedbackGain, float feedbackLowPassCoeff) noexcept
    {
        const float frequency = coefficientForFrequency (targetFrequencyHz);

        float u = sanitizeSample (input) + feedbackGain * feedbackFromPreviousSample_;

        for (float& state : stages_)
        {
            const float y = frequency * u + state;
            state = u - frequency * y;
            u = y;
        }

        feedbackLowPass_.setCoefficient (feedbackLowPassCoeff);
        const float damped = feedbackLowPass_.process (highPass12Hz_.process (u));
        feedbackFromPreviousSample_ = softSafetyLoop (damped);

        return u;
    }

private:
    // Smooths log2(frequency) and converts to the allpass coefficient g.
    [[nodiscard]] float coefficientForFrequency (float targetFrequencyHz) noexcept
    {
        const float clamped = std::clamp (targetFrequencyHz, 1.0f, static_cast<float> (kMaxFrequencyRateFraction * sampleRate_));
        const float targetLog = std::log2 (clamped); // clamped is >= 1 Hz by construction

        if (! frequencyReady_)
        {
            frequencySmoother_.snap (targetLog);
            frequencyReady_ = true;
        }

        const float smoothedLog = frequencySmoother_.next (targetLog);
        const float frequencyHz = std::exp2 (smoothedLog);
        const float w = std::tan (std::numbers::pi_v<float> * frequencyHz / static_cast<float> (sampleRate_));
        return (1.0f - w) / (1.0f + w);
    }

    static constexpr double kFrequencySmoothingTauSeconds = 0.0008; // 0.8 ms, log2 domain
    static constexpr double kMaxFrequencyRateFraction = 0.45;       // of Fs: keeps tan() and g=-1 safely away

    std::array<float, kNumStages> stages_ {};
    OnePoleHighPass highPass12Hz_;
    OnePoleLowPass feedbackLowPass_;
    OnePoleSmoother frequencySmoother_;
    float feedbackFromPreviousSample_ = 0.0f;
    double sampleRate_ = kFallbackSampleRateHz;
    bool frequencyReady_ = false;
};

} // namespace bluecheese::dsp
