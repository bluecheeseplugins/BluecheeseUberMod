#pragma once

// ============================================================================
//  ModDelayVoice.h
//  One modulated-delay voice (chorus / flanger / vibrato share this class).
//
//  Per sample:  read (sinc interpolation at the slewed delay) -> feedback
//  damping filters -> write input + feedback.
//
//  The delay trajectory is slew-limited to kModDelayMaxSlew samples/sample,
//  which bounds the instantaneous pitch ratio to [0.65, 1.35] and
//  guarantees the read position never moves backwards.
// ============================================================================

#include <algorithm>
#include <cmath>

#include "FractionalDelay.h"
#include "OnePole.h"
#include "ParameterRanges.h"
#include "Safety.h"

namespace bluecheese::dsp
{

// Structural minimum delay (samples): the sinc kernel looks 12 samples
// ahead of the read position and the line is read before the current
// input is written, so anything below 13 samples would read
// not-yet-written samples.
inline constexpr float kMinDelaySamples = 13.0f;

// Maximum delay slew (samples per sample).  The processor's host-rate
// dry-reference line uses the same bound so its read position can never
// run backwards either.
inline constexpr float kModDelayMaxSlew = 0.35f;

class ModDelayVoice final
{
public:
    void prepare (double internalSampleRate, const KaiserSincTable& sincTable) noexcept
    {
        const int capacity = nextPow2 (static_cast<int> (std::ceil (kCapacitySeconds * internalSampleRate)) + kCapacitySlackSamples);
        line_.prepare (capacity, sincTable.data());
        highPass12Hz_.prepare (kFeedbackHighPassHz, internalSampleRate);
        maxDelaySamples_ = static_cast<float> (kMaxDelaySeconds * internalSampleRate);
        clear();
    }

    // Clears the audio history but deliberately preserves the delay
    // trajectory: resetting it to the minimum would force the slew limiter
    // to climb through an audible pitch glide after every prepare or
    // idle-clear.  The state is only clamped into the valid range for the
    // (possibly new) sample rate.
    void clear() noexcept
    {
        line_.clear();
        highPass12Hz_.reset();
        feedbackLowPass_.reset();
        delayStateSamples_ = std::clamp (delayStateSamples_, kMinDelaySamples, maxDelaySamples_);
    }

    // Snaps the read position to a target delay (used after prepare / rate
    // changes, while the host is suspended or the output is faded).
    void snapDelaySamples (float targetDelaySamples) noexcept
    {
        delayStateSamples_ = std::clamp (targetDelaySamples, kMinDelaySamples, maxDelaySamples_);
    }

    // Reads the wet sample at the (slewed) target delay, then writes
    // input + fbGain * dampedFeedback.  The soft-safety saturator acts on
    // the feedback component only, so the dry input entering the line is
    // never coloured at normal levels.
    [[nodiscard]] float process (float input, float targetDelaySamples,
                                 float feedbackGain, float feedbackLowPassCoeff) noexcept
    {
        const float delta = std::clamp (targetDelaySamples - delayStateSamples_, -kModDelayMaxSlew, kModDelayMaxSlew);
        delayStateSamples_ = std::clamp (delayStateSamples_ + delta, kMinDelaySamples, maxDelaySamples_);

        const float wet = line_.read (delayStateSamples_);

        feedbackLowPass_.setCoefficient (feedbackLowPassCoeff);
        const float damped = feedbackLowPass_.process (highPass12Hz_.process (wet));
        const float feedbackComponent = softSafetyLoop (damped);

        const float toWrite = sanitizeSample (input) + feedbackGain * feedbackComponent;
        line_.pushSample (sanitizeSample (toWrite));

        return wet;
    }

    [[nodiscard]] float currentDelaySamples() const noexcept { return delayStateSamples_; }

private:
    static constexpr double kMaxDelaySeconds = 0.040;    // longest centre + sweep the line must hold
    static constexpr double kCapacitySeconds = 0.045;    // max delay plus headroom
    static constexpr int kCapacitySlackSamples = 64;     // read/write margin on top

    FractionalDelayLine line_;
    OnePoleHighPass highPass12Hz_;
    OnePoleLowPass feedbackLowPass_;
    float delayStateSamples_ = kMinDelaySamples;
    float maxDelaySamples_ = 1920.0f; // 40 ms at the fallback rate, until prepare() runs
};

} // namespace bluecheese::dsp
