#pragma once

// ============================================================================
//  ParameterRanges.h
//  Single source of truth for the parameter ranges/defaults and for the
//  few DSP constants that more than one translation unit must agree on
//  (the feedback-path filter frequency, the oversampling default, ...).
//
//  Deliberately JUCE-free: the host-free DSP engine, the JUCE parameter
//  layout and the processor all read their numbers from here, so a range
//  can never be edited in one place and silently diverge in another.
// ============================================================================

namespace bluecheese::dsp
{

// Rate (Hz; logarithmic feel comes from the layout skew).
inline constexpr float kRateMinHz = 0.01f;
inline constexpr float kRateMaxHz = 20.0f;
inline constexpr float kDefaultRateHz = 0.8f;

// Centre delay (ms).
inline constexpr float kDelayMinMs = 0.0f;
inline constexpr float kDelayMaxMs = 30.0f;
inline constexpr float kDefaultDelayMs = 5.0f;

// Normalised parameters (0..1) and their defaults.
inline constexpr float kDefaultDepth = 0.45f;
inline constexpr float kDefaultMix = 0.40f;
inline constexpr float kDefaultFeedback = 0.25f;
inline constexpr float kDefaultWidth = 0.5f;

// Oversampling factor of a fresh instance.
inline constexpr int kDefaultOversamplingFactor = 2;

// Sample rate assumed before the first prepare() (placeholder only; the
// host rate replaces it in prepareToPlay).
inline constexpr double kFallbackSampleRateHz = 48000.0;

// Feedback-path damping filters (spec section 9.4): the high-pass removes
// DC / subsonic build-up inside every feedback loop.
inline constexpr double kFeedbackHighPassHz = 12.0;

} // namespace bluecheese::dsp
