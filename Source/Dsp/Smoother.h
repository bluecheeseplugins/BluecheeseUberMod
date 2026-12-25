#pragma once

// ============================================================================
//  Smoother.h
//  One-pole parameter smoothers used throughout the DSP core.
//
//  Two flavours are provided:
//    * OnePoleSmoother — linear-domain smoothing (depth, feedback, width…).
//    * LogSmoother     — smoothing in a logarithmic domain (rates, delays),
//                        so that automation sweeps feel like pitch/tempo ratios.
//
//  The classes are deliberately tiny, allocation-free and JUCE-independent:
//  they are used per-sample in the audio thread and unit-tested standalone.
// ============================================================================

#include <algorithm>
#include <cmath>

namespace bluecheese::dsp
{

// One-pole coefficient for a desired time constant tau (seconds) at rate fs:
//   coeff = 1 - exp(-1 / (tau * fs))
// After tau seconds the state has moved (1 - 1/e) ≈ 63.2% towards the target.
[[nodiscard]] inline double coeffFromTimeConstant (double tauSeconds, double sampleRateHz) noexcept
{
    if (tauSeconds <= 0.0 || sampleRateHz <= 0.0)
        return 1.0;

    return 1.0 - std::exp (-1.0 / (tauSeconds * sampleRateHz));
}

// ============================================================================
class OnePoleSmoother final
{
public:
    void prepare (double timeConstantSeconds, double sampleRateHz) noexcept
    {
        coefficient_ = coeffFromTimeConstant (timeConstantSeconds, sampleRateHz);
    }

    void snap (float value) noexcept { state_ = value; }

    [[nodiscard]] float next (float target) noexcept
    {
        state_ += static_cast<float> (coefficient_ * (static_cast<double> (target) - state_));
        return state_;
    }

    [[nodiscard]] float current() const noexcept { return state_; }

private:
    double coefficient_ = 1.0;
    float state_ = 0.0f;
};

// ============================================================================
//  Smooths in log(x) space (mode = Log) or log1p(x) space (mode = Log1p).
//  Log1p is used for the delay parameter because 0 ms must be representable.
inline constexpr float kMinLogInput = 1.0e-6f; // floor guarding log(0)

class LogSmoother final
{
public:
    enum class Domain { log, log1p };

    explicit LogSmoother (Domain domainToUse) noexcept : domain_ (domainToUse) {}

    void prepare (double timeConstantSeconds, double sampleRateHz) noexcept
    {
        coefficient_ = coeffFromTimeConstant (timeConstantSeconds, sampleRateHz);
    }

    void snap (float value) noexcept { logState_ = toLogDomain (value); }

    [[nodiscard]] float next (float target) noexcept
    {
        const double targetLog = toLogDomain (target);
        logState_ += coefficient_ * (targetLog - logState_);
        return fromLogDomain (logState_);
    }

    [[nodiscard]] float current() const noexcept { return fromLogDomain (logState_); }

private:
    [[nodiscard]] double toLogDomain (float value) const noexcept
    {
        return domain_ == Domain::log1p ? std::log1p (static_cast<double> (std::max (value, 0.0f)))
                                        : std::log (static_cast<double> (std::max (value, kMinLogInput)));
    }

    [[nodiscard]] float fromLogDomain (double logValue) const noexcept
    {
        return static_cast<float> (domain_ == Domain::log1p ? std::expm1 (logValue)
                                                             : std::exp (logValue));
    }

    Domain domain_;
    double coefficient_ = 1.0;
    double logState_ = 0.0;
};

} // namespace bluecheese::dsp
