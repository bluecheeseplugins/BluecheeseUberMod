#pragma once

// ============================================================================
//  Engine.h
//  The complete DSP engine: parameter smoothing, LFOs, mode dispatch,
//  feedback gains, mono-bass protection and click-free mode switching.
//
//  This class knows nothing about JUCE, block buffers or hosts.  The
//  processor feeds it one sample pair at a time (at the internal,
//  possibly oversampled, rate) and reads back one wet sample pair.
//  Keeping the engine host-free is what makes it unit-testable and keeps
//  the audio thread free of framework calls.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <numbers>

#include "FractionalDelay.h"
#include "Lfo.h"
#include "ModDelayVoice.h"
#include "OnePole.h"
#include "OscillatorGainVoice.h"
#include "ParameterRanges.h"
#include "PhaserVoice.h"
#include "Safety.h"
#include "Smoother.h"

namespace bluecheese::dsp
{

enum class EffectMode { chorus, flanger, phaser, vibrato, tremolo, ringMod, count };

// Total number of playable modes (the count sentinel is never played).
inline constexpr int kEffectModeCount = static_cast<int> (EffectMode::count);

// Parameter targets handed to the engine once per block.  All smoothing
// towards these targets happens inside the engine, per sample.
struct EngineTargets final
{
    EffectMode mode = EffectMode::chorus;
    LfoWaveform waveform = LfoWaveform::sine;
    float rateHz = kDefaultRateHz;
    float depth = kDefaultDepth;
    float delayMs = kDefaultDelayMs;
    float feedback = kDefaultFeedback;
    float width = kDefaultWidth;
    bool stereo = true;
};

// Flanger centre-delay clamp (ms).  Shared with the processor, whose
// host-rate dry-reference must predict the same centre the engine uses.
inline constexpr float kFlangerCentreMinMs = 0.6f;
inline constexpr float kFlangerCentreMaxMs = 8.0f;

class ModEngine final
{
public:
    void prepare (double internalSampleRate, const KaiserSincTable& sincTable) noexcept
    {
        internalFs_ = internalSampleRate > 0.0 ? internalSampleRate : kFallbackSampleRateHz;

        delayVoiceL_.prepare (internalFs_, sincTable);
        delayVoiceR_.prepare (internalFs_, sincTable);
        phaserVoiceL_.prepare (internalFs_);
        phaserVoiceR_.prepare (internalFs_);
        oscVoiceL_.prepare (internalFs_);
        oscVoiceR_.prepare (internalFs_);
        monoBassLowPass_.prepare (kMonoBassCrossoverHz, internalFs_);

        rateSmoother_.prepare (kRateSmoothingTauSeconds, internalFs_);
        depthSmoother_.prepare (kDepthSmoothingTauSeconds, internalFs_);
        delaySmoother_.prepare (kDelaySmoothingTauSeconds, internalFs_);
        feedbackSmoother_.prepare (kFeedbackSmoothingTauSeconds, internalFs_);
        widthSmoother_.prepare (kWidthSmoothingTauSeconds, internalFs_);

        fadeDurationSamples_ = std::max (1, static_cast<int> (kModeFadeSeconds * internalFs_));
        // Note: phase accumulators and smoother states intentionally survive
        // prepare() (spec §3.6) — only coefficients are refreshed here.
    }

    // Clears every audio state (delay lines, filters, gains) but keeps the
    // LFO phase and smoother states.  Used after idle silence and on
    // internal-rate changes.
    void clearVoices() noexcept
    {
        delayVoiceL_.clear();
        delayVoiceR_.clear();
        phaserVoiceL_.clear();
        phaserVoiceR_.clear();
        oscVoiceL_.clear();
        oscVoiceR_.clear();
        monoBassLowPass_.reset();
        lfoVoiceL_.reset();
        lfoVoiceR_.reset();
    }

    void snapToTargets (const EngineTargets& targets) noexcept
    {
        targets_ = sanitised (targets);
        rateSmoother_.snap (targets_.rateHz);
        depthSmoother_.snap (targets_.depth);
        delaySmoother_.snap (targets_.delayMs);
        feedbackSmoother_.snap (targets_.feedback);
        widthSmoother_.snap (targets_.width);

        activeMode_ = pendingMode_ = targets_.mode;
        activeWaveform_ = pendingWaveform_ = targets_.waveform;
        fadeStage_ = FadeStage::stable;
        fadePhase_ = 1.0;
        wakePosition_ = wakeDurationSamples_;

        snapDelayVoices();
    }

    // Snaps both modulated-delay voices to the target delay implied by the
    // current parameters and LFO phases.  Called here and by the processor
    // after prepare()/rate changes, so the slew limiter never has to climb
    // back from the structural minimum through an audible pitch glide.
    void snapDelayVoices() noexcept
    {
        const float dt = static_cast<float> (rateSmoother_.current() / internalFs_);
        const float lfoL = shapeValueRaw (activeWaveform_, phaseL_.fraction, phaseL_.cycle, dt, kLfoSeedLeft);
        const PhaseState right = shiftedPhase (phaseL_, static_cast<double> (widthSmoother_.current()) * 0.5);
        const float lfoR = shapeValueRaw (activeWaveform_, right.fraction, right.cycle, dt, kLfoSeedRight);
        const float depth = depthSmoother_.current();
        const float delayMs = delaySmoother_.current();

        delayVoiceL_.snapDelaySamples (modDelayTargetSamples (activeMode_, lfoL, depth, delayMs));
        delayVoiceR_.snapDelaySamples (modDelayTargetSamples (activeMode_, lfoR, depth, delayMs));
    }

    // Called once per block before the sample loop: stores targets, detects
    // mode/waveform changes and refreshes the per-block feedback damping
    // coefficient from the (smoothed) feedback amount.
    void beginBlock (const EngineTargets& newTargets) noexcept
    {
        targets_ = sanitised (newTargets);

        if (targets_.mode != pendingMode_ || targets_.waveform != pendingWaveform_)
        {
            pendingMode_ = targets_.mode;
            pendingWaveform_ = targets_.waveform;

            if (fadeStage_ == FadeStage::stable)
                fadeStage_ = FadeStage::fadeOut;
        }

        // Reversal: if the pending configuration became the active one again
        // mid-fade, walk the envelope back from its current phase instead of
        // completing a pointless out-and-in fade.
        if ((fadeStage_ == FadeStage::fadeOut || fadeStage_ == FadeStage::fadeIn)
            && pendingMode_ == activeMode_ && pendingWaveform_ == activeWaveform_)
        {
            fadeStage_ = FadeStage::fadeIn;
        }

        const double fb = feedbackSmoother_.current();
        const double cutoffHz = std::exp (lerp (std::log (kFeedbackLowPassBrightHz), std::log (kFeedbackLowPassDarkHz), fb));
        feedbackLowPassCoeff_ = static_cast<float> (coeffFromCutoffHz (cutoffHz, internalFs_));
    }

    void requestWakeFadeIn (double seconds) noexcept
    {
        wakeDurationSamples_ = std::max (1, static_cast<int> (seconds * internalFs_));
        wakePosition_ = 0;
    }

    // Processes one sample pair.  When `stereo` is false the right voice is
    // not executed and outR mirrors outL (mono bus case).
    void processSample (float inputL, float inputR, bool stereo,
                        float& outL, float& outR) noexcept
    {
        const float rateHz = std::clamp (rateSmoother_.next (targets_.rateHz), kRateMinHz, kRateMaxHz);
        const float depth = std::clamp (depthSmoother_.next (targets_.depth), 0.0f, 1.0f);
        const float delayMs = std::clamp (delaySmoother_.next (targets_.delayMs), kDelayMinMs, kDelayMaxMs);
        const float feedback = std::clamp (feedbackSmoother_.next (targets_.feedback), 0.0f, 1.0f);

        const double increment = static_cast<double> (rateHz) / internalFs_;
        phaseL_.advance (increment);

        widthOffsetCycles_ = stereo ? widthSmoother_.next (targets_.width) * 0.5f : 0.0f;
        phaseR_ = shiftedPhase (phaseL_, static_cast<double> (widthOffsetCycles_));

        const auto dt = static_cast<float> (increment);
        const float lfoL = lfoVoiceL_.nextValue (phaseL_, activeWaveform_, dt, internalFs_);
        const float lfoR = stereo ? lfoVoiceR_.nextValue (phaseR_, activeWaveform_, dt, internalFs_) : lfoL;

        float wetL = 0.0f;
        float wetR = wetL;

        switch (activeMode_)
        {
            case EffectMode::chorus:
            case EffectMode::flanger:
            case EffectMode::vibrato:
            {
                // Vibrato is pure pitch: the same modulated delay with no feedback path.
                const float fbGain = activeMode_ == EffectMode::chorus ? feedbackGainChorus (feedback)
                                   : activeMode_ == EffectMode::flanger ? feedbackGainFlanger (feedback)
                                   : 0.0f;
                wetL = delayVoiceL_.process (inputL, modDelayTargetSamples (activeMode_, lfoL, depth, delayMs), fbGain, feedbackLowPassCoeff_);
                wetR = stereo ? delayVoiceR_.process (inputR, modDelayTargetSamples (activeMode_, lfoR, depth, delayMs), fbGain, feedbackLowPassCoeff_) : wetL;
                break;
            }
            case EffectMode::phaser:
            {
                const float fbGain = feedbackGainPhaser (feedback);
                wetL = phaserVoiceL_.process (inputL, allpassFreqFor (lfoL, depth), fbGain, feedbackLowPassCoeff_);
                wetR = stereo ? phaserVoiceR_.process (inputR, allpassFreqFor (lfoR, depth), fbGain, feedbackLowPassCoeff_) : wetL;
                break;
            }
            case EffectMode::tremolo:
            {
                wetL = oscVoiceL_.processTremolo (inputL, 1.0f - depth * (0.5f + 0.5f * lfoL));
                wetR = stereo ? oscVoiceR_.processTremolo (inputR, 1.0f - depth * (0.5f + 0.5f * lfoR)) : wetL;
                break;
            }
            case EffectMode::ringMod:
            {
                wetL = oscVoiceL_.processRingMod (inputL, lfoL * depth);
                wetR = stereo ? oscVoiceR_.processRingMod (inputR, lfoR * depth) : wetL;
                break;
            }
            case EffectMode::count:
                break; // sentinel: never a playable mode (callers clamp to kEffectModeCount)
        }

        if (stereo)
        {
            applyMonoBassProtection (wetL, wetR);
        }
        else
        {
            monoBassLowPass_.reset(); // no stale side energy survives into mono
        }

        const float envelope = nextEnvelope();
        outL = wetL * envelope;
        outR = wetR * envelope;
    }

    // ---- introspection for the editor / tests ----------------------------
    [[nodiscard]] double getInternalSampleRate() const noexcept { return internalFs_; }
    [[nodiscard]] double phaseFractionL() const noexcept { return phaseL_.fraction; }
    [[nodiscard]] double phaseFractionR() const noexcept { return phaseR_.fraction; }
    [[nodiscard]] std::int64_t phaseCycleL() const noexcept { return phaseL_.cycle; }
    [[nodiscard]] std::int64_t phaseCycleR() const noexcept { return phaseR_.cycle; }
    [[nodiscard]] float getWidthOffsetCycles() const noexcept { return widthOffsetCycles_; }
    [[nodiscard]] float getCurrentRateHz() const noexcept { return rateSmoother_.current(); }
    [[nodiscard]] EffectMode getActiveMode() const noexcept { return activeMode_; }
    [[nodiscard]] float getDelaySamplesL() const noexcept { return delayVoiceL_.currentDelaySamples(); }
    [[nodiscard]] float getDelaySamplesR() const noexcept { return delayVoiceR_.currentDelaySamples(); }

    // Feedback gain curves (spec §9.4) — also used by the processor trim.
    [[nodiscard]] static float feedbackGainChorus (float fb) noexcept
    {
        return kChorusFeedbackScale * std::pow (std::clamp (fb, 0.0f, 1.0f), kChorusFeedbackCurve); // float pow: hot loop
    }
    [[nodiscard]] static float feedbackGainFlanger (float fb) noexcept
    {
        return kFlangerFeedbackScale * std::pow (std::clamp (fb, 0.0f, 1.0f), kFlangerFeedbackCurve);
    }
    [[nodiscard]] static float feedbackGainPhaser (float fb) noexcept
    {
        return kPhaserFeedbackScale * std::pow (std::clamp (fb, 0.0f, 1.0f), kPhaserFeedbackCurve);
    }

private:
    enum class FadeStage { stable, fadeOut, fadeIn };

    // Smoothing time constants (seconds) and mode-switch fade length.
    static constexpr double kRateSmoothingTauSeconds = 0.050;
    static constexpr double kDepthSmoothingTauSeconds = 0.015;
    static constexpr double kDelaySmoothingTauSeconds = 0.020;
    static constexpr double kFeedbackSmoothingTauSeconds = 0.020;
    static constexpr double kWidthSmoothingTauSeconds = 0.020;
    static constexpr double kModeFadeSeconds = 0.006;
    static constexpr double kMonoBassCrossoverHz = 150.0;

    // Feedback damping low-pass sweep: bright at 0% feedback, dark at 100%.
    static constexpr double kFeedbackLowPassBrightHz = 14000.0;
    static constexpr double kFeedbackLowPassDarkHz = 5000.0;

    // Feedback gain curves: gain = scale * fb^curve (spec section 9.4).
    static constexpr float kChorusFeedbackScale = 0.60f;
    static constexpr float kChorusFeedbackCurve = 1.4f;
    static constexpr float kFlangerFeedbackScale = 0.90f;
    static constexpr float kFlangerFeedbackCurve = 1.3f;
    static constexpr float kPhaserFeedbackScale = 0.65f;
    static constexpr float kPhaserFeedbackCurve = 1.4f;

    // Modulated-delay and phaser sweep shapes.
    static constexpr float kChorusSweepMs = 5.0f;
    static constexpr float kChorusSweepCurve = 1.15f;
    static constexpr float kVibratoCentreMs = 10.0f;
    static constexpr float kVibratoSweepOctaves = 0.5f;
    static constexpr float kPhaserCentreHz = 600.0f;
    static constexpr float kPhaserSweepOctaves = 2.2f;
    static constexpr float kPhaserMinHz = 20.0f;
    static constexpr float kPhaserMaxHz = 6000.0f;
    static constexpr double kPhaserMaxRateFraction = 0.40; // of Fs (= 0.8 * Nyquist)

    static double lerp (double a, double b, double t) noexcept { return a + (b - a) * t; }

    static float finiteOr (float value, float fallback) noexcept
    {
        return std::isfinite (value) ? value : fallback;
    }

    static EngineTargets sanitised (EngineTargets t) noexcept
    {
        t.rateHz = std::clamp (finiteOr (t.rateHz, kDefaultRateHz), kRateMinHz, kRateMaxHz);
        t.depth = std::clamp (finiteOr (t.depth, kDefaultDepth), 0.0f, 1.0f);
        t.delayMs = std::clamp (finiteOr (t.delayMs, kDefaultDelayMs), kDelayMinMs, kDelayMaxMs);
        t.feedback = std::clamp (finiteOr (t.feedback, kDefaultFeedback), 0.0f, 1.0f);
        t.width = std::clamp (finiteOr (t.width, kDefaultWidth), 0.0f, 1.0f);
        return t;
    }

    static PhaseState shiftedPhase (const PhaseState& phase, double offsetCycles) noexcept
    {
        PhaseState shifted;
        shifted.fraction = phase.fraction + offsetCycles;
        shifted.cycle = phase.cycle;
        if (shifted.fraction >= 1.0)
        {
            shifted.fraction -= 1.0;
            ++shifted.cycle;
        }
        return shifted;
    }

    [[nodiscard]] float delaySamplesFor (float delayMs) const noexcept
    {
        return delayMs * (0.001f * static_cast<float> (internalFs_));
    }

    // Modulated-delay target (samples) for the delay-based modes.
    // Chorus keeps its centre at least one sweep above the structural
    // minimum delay: with a low centre and full depth the raw formula
    // would clamp against that floor for half of every LFO cycle,
    // flattening the pitch contour.  Normal settings (centre >> sweep)
    // are unaffected.
    [[nodiscard]] float modDelayTargetSamples (EffectMode mode, float lfoValue,
                                               float depth, float delayMs) const noexcept
    {
        float targetMs = 0.0f;

        switch (mode)
        {
            case EffectMode::chorus:
            {
                const float sweepMs = kChorusSweepMs * std::pow (depth, kChorusSweepCurve);
                const float structuralMinMs = static_cast<float> (1000.0 * kMinDelaySamples / internalFs_);
                const float centreMs = std::max (std::clamp (delayMs, kDelayMinMs, kDelayMaxMs), sweepMs + structuralMinMs);
                targetMs = centreMs + lfoValue * sweepMs;
                break;
            }
            case EffectMode::flanger:
            {
                // The minimum centre keeps centre * 2^-depth at or above the
                // structural minimum delay even at 44.1 kHz and full depth.
                const float centreMs = std::clamp (delayMs, kFlangerCentreMinMs, kFlangerCentreMaxMs);
                targetMs = centreMs * std::exp2 (lfoValue * depth);
                break;
            }
            case EffectMode::vibrato:
                targetMs = kVibratoCentreMs * std::exp2 (lfoValue * depth * kVibratoSweepOctaves);
                break;
            default:
                break;
        }

        return delaySamplesFor (targetMs);
    }

    // Phaser centre frequency (Hz) for a unit LFO value; the voice smooths
    // log2(frequency) before converting to an allpass coefficient.
    [[nodiscard]] float allpassFreqFor (float lfoValue, float depth) const noexcept
    {
        const float maxFrequency = static_cast<float> (std::min (static_cast<double> (kPhaserMaxHz),
                                                                 kPhaserMaxRateFraction * internalFs_));
        return std::clamp (kPhaserCentreHz * std::exp2 (lfoValue * depth * kPhaserSweepOctaves),
                           kPhaserMinHz, maxFrequency);
    }

    // Complementary M/S crossover: side is faded to zero below 150 Hz by
    // subtracting its low-passed copy, so (lp + hp == side) gives unity
    // gain at high frequencies and strict mono bass at DC (spec §12.1).
    void applyMonoBassProtection (float& wetL, float& wetR) noexcept
    {
        const float mid = 0.5f * (wetL + wetR);
        const float side = 0.5f * (wetL - wetR);
        const float sideHigh = side - monoBassLowPass_.process (side);
        wetL = mid + sideHigh;
        wetR = mid - sideHigh;
    }

    // Wet envelope for mode switches (§11) times the wake fade-in (§15).
    // The mode-switch envelope is a raised cosine over a phase in [0,1]
    // (0 = silent, 1 = full); fading out decrements the phase, fading in
    // increments it, so reversing direction mid-fade is continuous.
    // Configuration swaps happen exactly at envelope zero.
    [[nodiscard]] float nextEnvelope() noexcept
    {
        float envelope = 1.0f;

        if (fadeStage_ == FadeStage::fadeOut)
        {
            fadePhase_ -= 1.0 / static_cast<double> (fadeDurationSamples_);
            if (fadePhase_ <= 0.0)
            {
                fadePhase_ = 0.0;
                swapConfiguration();
                fadeStage_ = FadeStage::fadeIn;
            }
        }
        else if (fadeStage_ == FadeStage::fadeIn)
        {
            fadePhase_ += 1.0 / static_cast<double> (fadeDurationSamples_);
            if (fadePhase_ >= 1.0)
            {
                fadePhase_ = 1.0;
                fadeStage_ = FadeStage::stable;
            }
        }

        envelope = static_cast<float> (0.5 - 0.5 * std::cos (std::numbers::pi * fadePhase_));

        if (wakePosition_ < wakeDurationSamples_)
        {
            const double t = static_cast<double> (wakePosition_) / static_cast<double> (std::max (1, wakeDurationSamples_));
            envelope *= static_cast<float> (0.5 - 0.5 * std::cos (std::numbers::pi * t));
            ++wakePosition_;
        }

        return envelope;
    }

    [[nodiscard]] static bool isDelayBasedMode (EffectMode mode) noexcept
    {
        return mode == EffectMode::chorus || mode == EffectMode::flanger || mode == EffectMode::vibrato;
    }

    void swapConfiguration() noexcept
    {
        const bool wasDelayMode = isDelayBasedMode (activeMode_);
        activeMode_ = pendingMode_;
        activeWaveform_ = pendingWaveform_;
        const bool isDelayModeNow = isDelayBasedMode (activeMode_);

        if (activeMode_ == EffectMode::phaser)
        {
            phaserVoiceL_.clear();
            phaserVoiceR_.clear();
        }
        if (activeMode_ == EffectMode::ringMod)
        {
            // Also covers waveform-only changes while staying in RingMod.
            oscVoiceL_.resetRingModDc();
            oscVoiceR_.resetRingModDc();
        }
        if (activeMode_ == EffectMode::tremolo)
        {
            oscVoiceL_.resetTremoloGain();
            oscVoiceR_.resetTremoloGain();
        }
        if (isDelayModeNow && ! wasDelayMode)
        {
            // The delay voices sat idle during the previous mode, so their
            // lines hold stale audio from before it.  Clear them and snap
            // the read position to the current target: the swap happens at
            // envelope zero, so this is click-free, and the returning voice
            // starts from silence instead of echoing stale history through
            // a slew-climb glide.
            delayVoiceL_.clear();
            delayVoiceR_.clear();
            snapDelayVoices();
        }
        // Between delay-based modes the lines and delay state intentionally
        // survive (spec §11): chorus/flanger/vibrato share the same voices,
        // so their history must carry over instead of resetting.
    }

    double internalFs_ = kFallbackSampleRateHz;

    ModDelayVoice delayVoiceL_, delayVoiceR_;
    PhaserVoice phaserVoiceL_, phaserVoiceR_;
    OscillatorGainVoice oscVoiceL_, oscVoiceR_;
    OnePoleLowPass monoBassLowPass_;

    LfoVoice lfoVoiceL_ { kLfoSeedLeft };
    LfoVoice lfoVoiceR_ { kLfoSeedRight };
    PhaseState phaseL_, phaseR_;

    LogSmoother rateSmoother_ { LogSmoother::Domain::log };
    OnePoleSmoother depthSmoother_;
    LogSmoother delaySmoother_ { LogSmoother::Domain::log1p };
    OnePoleSmoother feedbackSmoother_;
    OnePoleSmoother widthSmoother_;

    EngineTargets targets_;
    EffectMode activeMode_ = EffectMode::chorus;
    EffectMode pendingMode_ = EffectMode::chorus;
    LfoWaveform activeWaveform_ = LfoWaveform::sine;
    LfoWaveform pendingWaveform_ = LfoWaveform::sine;

    FadeStage fadeStage_ = FadeStage::stable;
    double fadePhase_ = 1.0; // raised-cosine phase: 0 = silent, 1 = full
    int fadeDurationSamples_ = 288; // 6 ms at the fallback rate, until prepare() runs
    int wakePosition_ = 0;
    int wakeDurationSamples_ = 0;

    float feedbackLowPassCoeff_ = 0.5f;
    float widthOffsetCycles_ = 0.0f;
};

} // namespace bluecheese::dsp
