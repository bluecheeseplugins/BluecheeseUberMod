#pragma once

// ============================================================================
//  Parameters.h
//  Single source of truth for parameter IDs, ranges, defaults and the
//  factory preset table.  The processor, editor and tests all read from
//  here — no string literals are scattered through the code base.
//
//  IDs carry an explicit version (ParameterID{"rate", 1}) so that a future
//  incompatible layout change can be migrated instead of silently breaking
//  saved sessions.
// ============================================================================

#include <JuceHeader.h>

#include <array>

#include "Dsp/ParameterRanges.h"

namespace bluecheese::param
{

inline constexpr const char* kMode = "mode";
inline constexpr const char* kWaveform = "waveform";
inline constexpr const char* kRate = "rate";
inline constexpr const char* kDepth = "depth";
inline constexpr const char* kMix = "mix";
inline constexpr const char* kDelay = "delay";
inline constexpr const char* kFeedback = "feedback";
inline constexpr const char* kWidth = "width";
inline constexpr const char* kStereo = "stereo";
inline constexpr const char* kBypass = "bypass";

// Choice indices must stay in sync with dsp::EffectMode / dsp::LfoWaveform.
inline const juce::StringArray kModeNames { "Chorus", "Flanger", "Phaser", "Vibrato", "Tremolo", "Ring Mod" };
inline const juce::StringArray kWaveformNames { "Sine", "Triangle", "Square", "Sawtooth", "Random" };

struct Preset final
{
    const char* name;
    float rateHz;
    float depth;     // 0..1
    float mix;       // 0..1
    float delayMs;   // 0..30
    float feedback;  // 0..1
    float width = bluecheese::dsp::kDefaultWidth; // 0..1
    int modeIndex;
    int waveformIndex;
    bool stereo = true;
};

// Factory presets (release specification §16).  Entry 0 is built from the
// same default constants as the parameter layout — it is the "Init" state
// of a fresh instance and cannot drift away from the defaults.
inline constexpr std::array<Preset, 7> kPresets
{
    Preset { "Init — Chorus", bluecheese::dsp::kDefaultRateHz, bluecheese::dsp::kDefaultDepth,
             bluecheese::dsp::kDefaultMix, bluecheese::dsp::kDefaultDelayMs, bluecheese::dsp::kDefaultFeedback,
             bluecheese::dsp::kDefaultWidth, 0, 0 },
    Preset { "Chorus",        0.6f, 0.40f, 0.45f, 14.0f, 0.20f, 0.60f, 0, 0 },
    Preset { "Flanger",       0.4f, 0.55f, 0.38f, 3.0f, 0.62f, 0.50f, 1, 0 },
    Preset { "Phaser",        0.35f, 0.48f, 0.42f, 0.0f, 0.38f, 0.50f, 2, 1 },
    Preset { "Vibrato",       5.5f, 0.55f, 1.00f, 0.0f, 0.0f, 0.50f, 3, 0 },
    Preset { "Tremolo",       4.0f, 0.60f, 0.55f, 0.0f, 0.0f, 0.50f, 4, 0 },
    Preset { "Ring Mod",      3.2f, 0.70f, 0.50f, 0.0f, 0.0f, 0.50f, 5, 2 },
};

[[nodiscard]] juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace bluecheese::param
