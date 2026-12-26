#pragma once

// ============================================================================
//  PluginEditor.h
//  WebView editor (JUCE 8 WebBrowserComponent) following the supplied UI
//  prototype (1060x616, this layout replaces the former native JUCE widgets):
//    header   — logo badge, brand, oversampling segment, preset, power
//    left     — MODULATION panel: Mode dropdown, knobs Rate/Depth,
//               Mix/Delay/Feedback
//    right    — WAVEFORM panel: Waveform dropdown, Stereo switch,
//               Width slider with scale, live LFO preview
//
//  The HTML/CSS/JS frontend (Assets/index.html) is embedded as BinaryData
//  and served to the WebView through a resource provider. Communication is
//  event-based in both directions (window.__JUCE__.backend):
//    JS -> native  "bluecheeseCommand" events (parameter gestures, presets,
//                  oversampling, bypass, folder)
//    native -> JS  "bluecheeseState" events (parameter values + formatted
//                  text, preset list/state, oversampling, LFO curves)
//  Initial state travels as initialisationData plus a "ready" snapshot, so
//  the first paint is already in sync on every platform. If the platform
//  WebView runtime is unavailable (e.g. no WebView2 runtime on Windows),
//  no browser component is created and paint() draws an install hint
//  instead of a blank window.
// ============================================================================

#include <JuceHeader.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "PluginProcessor.h"

class UberModAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                          private juce::AudioProcessorValueTreeState::Listener,
                                          private juce::Timer
{
public:
    explicit UberModAudioProcessorEditor (UberModAudioProcessor& processorToEdit);
    ~UberModAudioProcessorEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void parameterChanged (const juce::String& parameterID, float newValue) override;

    void handleCommand (const juce::var& payload);
    [[nodiscard]] juce::var buildFullState();
    [[nodiscard]] juce::var buildPresetListVar() const;
    [[nodiscard]] juce::var buildPresetStateVar() const;
    [[nodiscard]] int presetComboId() const;
    [[nodiscard]] juce::String sampleRateText() const;
    void refreshUserPresetFiles();

    void sendFullState();
    void sendPresetList();
    void sendPresetState (bool force);
    void sendOversamplingState (bool force);
    void emitToJS (const juce::var& payload);

    [[nodiscard]] std::optional<juce::WebBrowserComponent::Resource>
        loadResource (const juce::String& url) const;

    UberModAudioProcessor& processor_;
    std::unique_ptr<juce::WebBrowserComponent> webView_;
    std::vector<juce::File> userPresetFiles_;

    // Change-detection caches for the 30 Hz timer refresh (preset identity
    // and oversampling are not APVTS parameters, so they are polled).
    std::optional<int> lastPresetComboId_;
    juce::String lastPresetDisplayName_;
    bool lastPresetModified_ = false;
    bool lastCanDeletePreset_ = false;
    bool presetStateSent_ = false;

    int lastOversamplingFactor_ = 0;
    juce::String lastSampleRateText_;
    bool oversamplingSent_ = false;

    // LFO curve cache: points are re-sent only when the underlying cycle,
    // waveform or rate changes; phase markers are sent every tick.
    bool curveCacheValid_ = false;
    std::int64_t lastCurveCycleL_ = 0;
    std::int64_t lastCurveCycleR_ = 0;
    int lastCurveWaveform_ = -1;
    float lastCurveRateHz_ = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UberModAudioProcessorEditor)
};
