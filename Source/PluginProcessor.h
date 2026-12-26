#pragma once

// ============================================================================
//  PluginProcessor.h
//  JUCE/VST3 glue around the host-free DSP engine (see Dsp/Engine.h).
//
//  Responsibilities:
//    * parameter definitions and state (APVTS + GLOBAL oversampling tree)
//    * prepare/process lifecycle, oversampling, latency reporting
//    * dry-reference line (phase-aligned parallel dry for the mix and for
//      thru-zero flanging), latency-exact bypass line, bypass crossfades
//    * idle-silence gating so a silent input costs almost no CPU
//
//  The audio thread performs no allocation, locking or logging.  All
//  buffers are sized in prepareToPlay().
// ============================================================================

#include <JuceHeader.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "Dsp/Engine.h"
#include "Dsp/FractionalDelay.h"
#include "Dsp/OnePole.h"
#include "Dsp/Smoother.h"
#include "Parameters.h"

class UberModAudioProcessorEditor;

class UberModAudioProcessor final : public juce::AudioProcessor,
                                    private juce::AudioProcessorValueTreeState::Listener,
                                    private juce::AsyncUpdater
{
public:
    UberModAudioProcessor();
    ~UberModAudioProcessor() override;

    // ---- AudioProcessor identity / MIDI / programs ------------------------
    // Pure-virtual interface needing no behaviour beyond making the class
    // instantiable: no MIDI in/out and a single host program at index 0
    // (our presets are internal, see applyPreset(), not host programs).
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    // ---- AudioProcessor lifecycle ----------------------------------------
    void prepareToPlay (double sampleRate, int maximumBlockSize) override;
    void releaseResources() override;
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    double getTailLengthSeconds() const override { return kTailLengthSeconds; }

    // JUCE 8 bypass contract: returning a parameter means processBlock is
    // responsible for honouring it; processBlockBypassed is kept as a
    // defensive path for hosts/wrappers that call it anyway.
    juce::AudioProcessorParameter* getBypassParameter() const override;

    // ---- State ------------------------------------------------------------
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- Editor -----------------------------------------------------------
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    // ---- Plugin-specific API used by the editor ---------------------------
    [[nodiscard]] juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    void setOversamplingFactor (int factor); // one of {1, 2, 4, 8}; message thread
    [[nodiscard]] int getOversamplingFactor() const noexcept { return oversamplingFactor_.load(); }
    [[nodiscard]] double getHostSampleRate() const noexcept { return hostSampleRate_.load(); }
    [[nodiscard]] double getInternalSampleRate() const noexcept
    {
        return hostSampleRate_.load() * static_cast<double> (oversamplingFactor_.load());
    }

    void applyPreset (int presetIndex); // message thread
    [[nodiscard]] int getCurrentPresetIndex() const noexcept { return presetIndex_.load(); }
    [[nodiscard]] bool isPresetModified() const noexcept { return presetModified_.load(); }

    // ---- User presets (message thread only) ------------------------------
    // Stored as XML documents in <userAppData>/Bluecheese/UberMod/Presets.
    // The file format mirrors the session state tree (PARAMETERS + GLOBAL)
    // under a dedicated root element, so loading a user preset exercises
    // exactly the same restore path as a DAW session recall.
    // Pure path query (creates nothing); ensureUserPresetsDirectory()
    // additionally creates the directory and returns the same path.
    [[nodiscard]] juce::File getUserPresetsDirectory() const;
    [[nodiscard]] juce::File ensureUserPresetsDirectory() const;
    [[nodiscard]] std::vector<juce::File> getUserPresetFiles() const;
    bool saveCurrentStateAsUserPreset (const juce::File& file);
    bool loadUserPreset (const juce::File& file);
    bool deleteUserPreset (const juce::File& file);
    [[nodiscard]] juce::File getCurrentUserPresetFile() const { return currentUserPresetFile_; }
    [[nodiscard]] bool isUserPresetActive() const noexcept { return currentUserPresetFile_ != juce::File{}; }
    // Message-thread only (name is mutated by applyPreset / state restore).
    [[nodiscard]] const juce::String& getCurrentPresetName() const noexcept { return presetName_; }

    // Published by the audio thread once per block; read by the LFO preview.
    [[nodiscard]] float getPublishedPhaseFractionL() const noexcept { return publishedPhaseL_.load(); }
    [[nodiscard]] float getPublishedPhaseFractionR() const noexcept { return publishedPhaseR_.load(); }
    [[nodiscard]] std::int64_t getPublishedCycleL() const noexcept { return publishedCycleL_.load(); }
    [[nodiscard]] std::int64_t getPublishedCycleR() const noexcept { return publishedCycleR_.load(); }
    [[nodiscard]] float getPublishedWidthOffsetCycles() const noexcept { return publishedWidthOffset_.load(); }
    [[nodiscard]] float getPublishedRateHz() const noexcept { return publishedRateHz_.load(); }

    // Current choices (for editor preview/dimming).  Audio thread safe:
    // plain atomic loads, clamped to the playable enum range.
    [[nodiscard]] bluecheese::dsp::EffectMode getMode() const noexcept
    {
        return static_cast<bluecheese::dsp::EffectMode> (choiceIndex (modeParam_, bluecheese::dsp::kEffectModeCount - 1));
    }
    [[nodiscard]] bluecheese::dsp::LfoWaveform getWaveform() const noexcept
    {
        return static_cast<bluecheese::dsp::LfoWaveform> (choiceIndex (waveformParam_, bluecheese::dsp::kLfoWaveformCount - 1));
    }
    [[nodiscard]] bool getIsBypassed() const noexcept
    {
        return bypassParam_ != nullptr && bypassParam_->load (std::memory_order_relaxed) > 0.5f;
    }

private:
    // Integer ring buffer used for the latency-exact bypass path.
    struct BypassLine final
    {
        void prepare (int capacityPow2);
        void clear() noexcept;
        void push (float sample) noexcept;
        [[nodiscard]] float readDelayed (int latencySamples) const noexcept;

        std::vector<float> buffer_;
        int mask_ = 0;
        std::int64_t writePos_ = 0;
    };

    // APVTS listener: any user tweak marks the preset as modified.
    void parameterChanged (const juce::String& parameterID, float newValue) override;

    // Applies a pending oversampling factor on the message thread
    // (setStateInformation is not guaranteed to run there).
    void handleAsyncUpdate() override;

    [[nodiscard]] bluecheese::dsp::EngineTargets readTargets() const noexcept;
    [[nodiscard]] float readClamped (const std::atomic<float>* parameter, float fallback,
                                     float minimum, float maximum) const noexcept;
    [[nodiscard]] static int choiceIndex (const std::atomic<float>* parameter, int maximumIndex) noexcept;

    void computeDryReference (const juce::AudioBuffer<float>& input, int numChannels,
                              int numSamples, const bluecheese::dsp::EngineTargets& targets) noexcept;
    void computeBypassDelayed (const juce::AudioBuffer<float>& input, int numChannels,
                               int numSamples) noexcept;
    [[nodiscard]] std::array<float*, 2> processWetEngine (juce::AudioBuffer<float>& buffer, int numChannels,
                                                          int numSamples,
                                                          const bluecheese::dsp::EngineTargets& targets) noexcept;
    void applyMix (juce::AudioBuffer<float>& buffer, int numChannels, int numSamples,
                   const std::array<float*, 2>& wetPointers) noexcept;
    void stageWetSamples (const float* src0, const float* src1, int numChannels, int numSamples) noexcept;
    void advanceTransition (juce::AudioBuffer<float>& buffer, int numChannels, int numSamples) noexcept;
    void applyPostPrepareFade (juce::AudioBuffer<float>& buffer, int numChannels, int numSamples) noexcept;
    void publishEngineState() noexcept;
    void snapHostSmoothers (const bluecheese::dsp::EngineTargets& targets) noexcept;

    // Builds the <PARAMETERS> + <GLOBAL> state tree.  includeSessionSettings
    // selects the session flavour (root BluecheeseUberModState, GLOBAL also
    // carries oversampling/presetModified/userPreset) versus the user-preset
    // flavour (root BluecheeseUberModPreset, GLOBAL carries only the name:
    // the oversampling factor is a machine/host preference and must never
    // travel inside a preset file).
    [[nodiscard]] juce::ValueTree createStateTree (bool includeSessionSettings) const;

    // Mutable because getStateInformation() is const by the JUCE host
    // contract, yet correct snapshotting must go through copyState(), which
    // is non-const in JUCE 8 (it locks and flushes pending parameter values
    // into the tree).  Logical constness is preserved: the flush only
    // mirrors the parameters' current values into the tree copy.
    mutable juce::AudioProcessorValueTreeState apvts;

    // Cached raw parameter pointers (JUCE 8: std::atomic<float>*).
    std::atomic<float>* modeParam_ = nullptr;
    std::atomic<float>* waveformParam_ = nullptr;
    std::atomic<float>* rateParam_ = nullptr;
    std::atomic<float>* depthParam_ = nullptr;
    std::atomic<float>* mixParam_ = nullptr;
    std::atomic<float>* delayParam_ = nullptr;
    std::atomic<float>* feedbackParam_ = nullptr;
    std::atomic<float>* widthParam_ = nullptr;
    std::atomic<float>* stereoParam_ = nullptr;
    std::atomic<float>* bypassParam_ = nullptr;

    bluecheese::dsp::KaiserSincTable kernelTable_;
    bluecheese::dsp::ModEngine engine_;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampler_;

    juce::AudioBuffer<float> wetBuffer_;     // oversampling input staging
    juce::AudioBuffer<float> dryReference_;  // phase-aligned parallel dry
    juce::AudioBuffer<float> bypassDelayed_; // scratch for bypass/crossfades

    std::array<bluecheese::dsp::FractionalDelayLine, 2> dryLines_;
    std::array<BypassLine, 2> bypassLines_;
    std::array<BypassLine, 2> wetDelayLines_; // holds the wet path back by the look-ahead (in prepareToPlay)
    float dryExtraStateSamples_ = 0.0f;       // slew-limited dry-reference offset

    // Host-rate smoothers for the parts of the graph that live outside the
    // oversampled engine (dry-reference centre, mix, trim).
    bluecheese::dsp::OnePoleSmoother dryExtraSmoother_;
    bluecheese::dsp::OnePoleSmoother mixSmoother_;
    bluecheese::dsp::OnePoleSmoother feedbackSmoother_;
    bluecheese::dsp::LogSmoother delaySmoother_ { bluecheese::dsp::LogSmoother::Domain::log1p };

    std::atomic<int> oversamplingFactor_ { bluecheese::dsp::kDefaultOversamplingFactor };
    std::atomic<int> pendingOversamplingFactor_ { -1 };
    std::atomic<double> hostSampleRate_ { bluecheese::dsp::kFallbackSampleRateHz };
    std::atomic<int> maximumBlockSize_ { 1024 };
    std::atomic<bool> snapRequested_ { true };
    std::atomic<int> presetIndex_ { 0 };
    std::atomic<bool> presetModified_ { false };

    std::atomic<float> publishedPhaseL_ { 0.0f };
    std::atomic<float> publishedPhaseR_ { 0.0f };
    std::atomic<std::int64_t> publishedCycleL_ { 0 };
    std::atomic<std::int64_t> publishedCycleR_ { 0 };
    std::atomic<float> publishedWidthOffset_ { 0.0f };
    std::atomic<float> publishedRateHz_ { 0.8f };

    juce::String presetName_ { bluecheese::param::kPresets.front().name };
    juce::File currentUserPresetFile_; // message thread only; empty for factory presets
    bool loadingPreset_ = false; // message thread only

    int latencySamples_ = 0; // total reported latency = oversampler latency + look-ahead
    int oversamplingLatencySamples_ = 0;
    static constexpr int kWetLookaheadSamples = 12;
    static constexpr double kTailLengthSeconds = 2.0;
    double preparedInternalSampleRate_ = 0.0;
    bool prepared_ = false; // true between prepareToPlay and releaseResources (host-synchronised)
    bool engineClearedAfterSilence_ = false;
    std::int64_t samplesSinceNonSilentInput_ = 0;

    // Bypass crossfade state (audio thread only).
    bool bypassCommitted_ = false;
    bool transitionActive_ = false;
    bool transitionToBypass_ = false;
    int transitionPosition_ = 0;
    int transitionDurationSamples_ = 1;
    int postPrepareFadePosition_ = 0;       // anti-click fade after rate/OS changes
    int postPrepareFadeDurationSamples_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UberModAudioProcessor)
};
