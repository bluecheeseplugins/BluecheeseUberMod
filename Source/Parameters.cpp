#include "Parameters.h"

namespace bluecheese::param
{
namespace
{

[[nodiscard]] juce::String formatPercent (float value, int /*decimalPlaces*/)
{
    return juce::String (static_cast<int> (std::round (value * 100.0f))) + " %";
}

[[nodiscard]] juce::String formatHz (float value, int /*decimalPlaces*/)
{
    return juce::String (value, 2) + " Hz";
}

[[nodiscard]] juce::String formatMs (float value, int /*decimalPlaces*/)
{
    return juce::String (value, 1) + " ms";
}

} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    using namespace juce;

    // Rate: logarithmic feel via range skew.  Bounds and defaults come
    // from Dsp/ParameterRanges.h — the single source the DSP engine and
    // the processor clamps also read.
    auto rateRange = NormalisableRange<float> (bluecheese::dsp::kRateMinHz, bluecheese::dsp::kRateMaxHz, 0.0001f, 0.30f);
    // Delay: 0-30 ms. JUCE skew=0.5 maps normalised x to 30*x^2 ms
    // (convertFrom0to1 uses the 1/skew exponent; convertTo0to1 takes the
    // root): 0 stays reachable, and the musically dense 0.6-8 ms flanger
    // range gets half of the knob travel instead of about 7 percent.
    auto delayRange = NormalisableRange<float> (bluecheese::dsp::kDelayMinMs, bluecheese::dsp::kDelayMaxMs, 0.01f, 0.50f);
    auto percentRange = NormalisableRange<float> (0.0f, 1.0f);

    const auto percentAttributes = AudioParameterFloatAttributes()
                                       .withStringFromValueFunction (formatPercent)
                                       .withLabel ("%");

    return {
        std::make_unique<AudioParameterChoice> (ParameterID { kMode, 1 }, "Mode", kModeNames, 0),
        std::make_unique<AudioParameterChoice> (ParameterID { kWaveform, 1 }, "Waveform", kWaveformNames, 0),

        std::make_unique<AudioParameterFloat> (ParameterID { kRate, 1 }, "Rate", rateRange, bluecheese::dsp::kDefaultRateHz,
                                               AudioParameterFloatAttributes()
                                                   .withStringFromValueFunction (formatHz)
                                                   .withLabel ("Hz")),

        std::make_unique<AudioParameterFloat> (ParameterID { kDepth, 1 }, "Depth", percentRange, bluecheese::dsp::kDefaultDepth, percentAttributes),
        std::make_unique<AudioParameterFloat> (ParameterID { kMix, 1 }, "Mix", percentRange, bluecheese::dsp::kDefaultMix, percentAttributes),

        std::make_unique<AudioParameterFloat> (ParameterID { kDelay, 1 }, "Delay", delayRange, bluecheese::dsp::kDefaultDelayMs,
                                               AudioParameterFloatAttributes()
                                                   .withStringFromValueFunction (formatMs)
                                                   .withLabel ("ms")),

        std::make_unique<AudioParameterFloat> (ParameterID { kFeedback, 1 }, "Feedback", percentRange, bluecheese::dsp::kDefaultFeedback, percentAttributes),
        std::make_unique<AudioParameterFloat> (ParameterID { kWidth, 1 }, "Width", percentRange, bluecheese::dsp::kDefaultWidth, percentAttributes),

        std::make_unique<AudioParameterBool> (ParameterID { kStereo, 1 }, "Stereo", true),

        // The JUCE bypass parameter: getBypassParameter() returns it, the
        // host drives it, and processBlock honours it (JUCE 8 contract).
        std::make_unique<AudioParameterBool> (ParameterID { kBypass, 1 }, "Bypass", false),
    };
}

} // namespace bluecheese::param
