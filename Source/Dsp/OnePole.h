#pragma once

// ============================================================================
//  OnePole.h
//  First-order low-pass / high-pass filters used in the feedback damping
//  paths and in the stereo mono-bass crossover.
//
//  The high-pass is implemented as  y = x - lowpass(x),  which makes the
//  low-pass + high-pass pair exactly complementary (lp + hp == x).  The
//  mono-bass crossover in Engine.h relies on that identity for unity gain.
// ============================================================================

#include <cmath>
#include <numbers>

namespace bluecheese::dsp
{

// One-pole coefficient for a -3 dB cutoff frequency fc (Hz) at rate fs:
//   coeff = 1 - exp(-2*pi*fc/fs)
[[nodiscard]] inline double coeffFromCutoffHz (double cutoffHz, double sampleRateHz) noexcept
{
    if (cutoffHz <= 0.0 || sampleRateHz <= 0.0)
        return 1.0;

    return 1.0 - std::exp (-2.0 * std::numbers::pi * cutoffHz / sampleRateHz);
}

// ============================================================================
class OnePoleLowPass final
{
public:
    void prepare (double cutoffHz, double sampleRateHz) noexcept
    {
        coefficient_ = static_cast<float> (coeffFromCutoffHz (cutoffHz, sampleRateHz));
    }

    void setCoefficient (float newCoefficient) noexcept { coefficient_ = newCoefficient; }
    [[nodiscard]] float getCoefficient() const noexcept { return coefficient_; }

    void reset (float initialValue = 0.0f) noexcept { state_ = initialValue; }

    [[nodiscard]] float process (float input) noexcept
    {
        state_ += coefficient_ * (input - state_);
        return state_;
    }

    [[nodiscard]] float current() const noexcept { return state_; }

private:
    float coefficient_ = 1.0f;
    float state_ = 0.0f;
};

// ============================================================================
class OnePoleHighPass final
{
public:
    void prepare (double cutoffHz, double sampleRateHz) noexcept
    {
        coefficient_ = static_cast<float> (coeffFromCutoffHz (cutoffHz, sampleRateHz));
    }

    void reset (float lowPassState = 0.0f) noexcept { lpState_ = lowPassState; }

    [[nodiscard]] float process (float input) noexcept
    {
        lpState_ += coefficient_ * (input - lpState_);
        return input - lpState_;
    }

private:
    float coefficient_ = 1.0f;
    float lpState_ = 0.0f;
};

} // namespace bluecheese::dsp
