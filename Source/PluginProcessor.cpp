#include "PluginProcessor.h"

#include "Parameters.h"
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace
{
// ---- State-tree vocabulary -------------------------------------------------
// Every type/property name that is written by one function and read back by
// another is defined exactly once, here.
const juce::Identifier kSessionRootId { "BluecheeseUberModState" };
const juce::Identifier kUserPresetRootId { "BluecheeseUberModPreset" };
const juce::Identifier kParametersId { "PARAMETERS" };
const juce::Identifier kGlobalId { "GLOBAL" };
const juce::Identifier kVersionPropertyId { "version" };
const juce::Identifier kOversamplingPropertyId { "oversampling" };
const juce::Identifier kPresetNamePropertyId { "presetName" };
const juce::Identifier kPresetModifiedPropertyId { "presetModified" };
const juce::Identifier kUserPresetPropertyId { "userPreset" };
constexpr int kStateFormatVersion = 1;

// ---- Timing / sizing constants ----------------------------------------------
constexpr double kBypassCrossfadeSeconds = 0.005;
constexpr double kWakeFadeInSeconds = 0.010;
constexpr double kPostPrepareFadeSeconds = 0.005;
constexpr double kSilenceGateSeconds = 2.0;
constexpr double kDryHeadroomSeconds = 0.008;
constexpr int kDelayLineSlackSamples = 4096;
constexpr int kWetDelayCapacityPow2 = 64; // power of two, comfortably above kWetLookaheadSamples
constexpr float kChorusTrimCurve = 0.45f;  // trim = 1 / (1 + curve * feedbackGain)
constexpr float kFlangerTrimCurve = 0.60f;

// Raised-cosine ramp: 0 at t = 0, 1 at t = 1 (bypass crossfade, fades).
[[nodiscard]] float raisedCosine (double t) noexcept
{
    return static_cast<float> (0.5 - 0.5 * std::cos (std::numbers::pi * t));
}

// RAII guard for the "a preset load is in flight" flag: set on construction,
// cleared on destruction, so the pairing cannot be missed on any path.
class ScopedFlag final
{
public:
    explicit ScopedFlag (bool& flagToSet) noexcept : flag_ (flagToSet) { flag_ = true; }
    ~ScopedFlag() { flag_ = false; }

    ScopedFlag (const ScopedFlag&) = delete;
    ScopedFlag& operator= (const ScopedFlag&) = delete;

private:
    bool& flag_;
};

// Parses a state document and validates its root type and format version.
// Returns an invalid tree for anything that is not exactly the expected
// document kind (session state vs. user preset).
[[nodiscard]] juce::ValueTree parseStateTree (const juce::XmlElement& xml, const juce::Identifier& expectedRootType)
{
    juce::ValueTree tree = juce::ValueTree::fromXml (xml);
    if (! tree.isValid() || ! tree.hasType (expectedRootType))
        return {};

    if (static_cast<int> (tree.getProperty (kVersionPropertyId, 0)) != kStateFormatVersion)
        return {};

    return tree;
}

bool isValidOversamplingFactor (int factor) noexcept
{
    return factor == 1 || factor == 2 || factor == 4 || factor == 8;
}

int exponentForFactor (int factor) noexcept
{
    int exponent = 0;
    for (int f = factor; f > 1; f >>= 1)
        ++exponent;
    return exponent;
}
} // namespace

// ============================================================================
//  BypassLine
// ============================================================================

void UberModAudioProcessor::BypassLine::prepare (int capacityPow2)
{
    buffer_.assign (static_cast<std::size_t> (capacityPow2), 0.0f);
    mask_ = capacityPow2 - 1;
    writePos_ = 0;
}

void UberModAudioProcessor::BypassLine::clear() noexcept
{
    std::fill (buffer_.begin(), buffer_.end(), 0.0f);
    writePos_ = 0;
}

void UberModAudioProcessor::BypassLine::push (float sample) noexcept
{
    if (buffer_.empty())
        return; // never touch memory before prepareToPlay
    buffer_[static_cast<std::size_t> (writePos_ & mask_)] = sample;
    ++writePos_;
}

float UberModAudioProcessor::BypassLine::readDelayed (int latencySamples) const noexcept
{
    if (buffer_.empty())
        return 0.0f;
    const std::int64_t index = writePos_ - 1 - latencySamples;
    return buffer_[static_cast<std::size_t> (index & mask_)];
}

// ============================================================================
//  Construction
// ============================================================================

UberModAudioProcessor::UberModAudioProcessor()
    : juce::AudioProcessor (juce::AudioProcessor::BusesProperties()
                                .withInput ("Input", juce::AudioChannelSet::stereo())
                                .withOutput ("Output", juce::AudioChannelSet::stereo())),
      apvts (*this, nullptr, kParametersId, bluecheese::param::createParameterLayout())
{
    using namespace bluecheese::param;

    modeParam_ = apvts.getRawParameterValue (kMode);
    waveformParam_ = apvts.getRawParameterValue (kWaveform);
    rateParam_ = apvts.getRawParameterValue (kRate);
    depthParam_ = apvts.getRawParameterValue (kDepth);
    mixParam_ = apvts.getRawParameterValue (kMix);
    delayParam_ = apvts.getRawParameterValue (kDelay);
    feedbackParam_ = apvts.getRawParameterValue (kFeedback);
    widthParam_ = apvts.getRawParameterValue (kWidth);
    stereoParam_ = apvts.getRawParameterValue (kStereo);
    bypassParam_ = apvts.getRawParameterValue (kBypass);

    // Every parameter except bypass (which the host owns) marks the preset
    // as modified when touched.  IDs are listed explicitly: in JUCE 8,
    // addParameterListener("") registers nothing.
    for (const char* id : { kMode, kWaveform, kRate, kDepth, kMix, kDelay, kFeedback, kWidth, kStereo })
        apvts.addParameterListener (id, this);
}

UberModAudioProcessor::~UberModAudioProcessor() = default;

juce::AudioProcessorParameter* UberModAudioProcessor::getBypassParameter() const
{
    return apvts.getParameter (bluecheese::param::kBypass);
}

// ============================================================================
//  Lifecycle
// ============================================================================

void UberModAudioProcessor::prepareToPlay (double sampleRate, int maximumBlockSize)
{
    if (sampleRate <= 0.0 || maximumBlockSize <= 0)
        return; // a zero rate/block size can only be a host error; ignore it

    hostSampleRate_.store (sampleRate);
    maximumBlockSize_.store (maximumBlockSize);

    const int factor = oversamplingFactor_.load();
    const double internalRate = sampleRate * static_cast<double> (factor);
    const int channels = juce::jmax (1, getTotalNumInputChannels());
    const bool internalRateChanged = preparedInternalSampleRate_ != internalRate;

    oversamplingLatencySamples_ = 0;
    oversampler_.reset();

    if (factor > 1)
    {
        oversampler_ = std::make_unique<juce::dsp::Oversampling<float>> (
            static_cast<std::size_t> (channels),
            static_cast<std::size_t> (exponentForFactor (factor)),
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,
            true,  // maximum quality FIRs
            true); // integer latency: dry/bypass lines stay sample-exact

        oversampler_->reset();
        oversampler_->initProcessing (static_cast<std::size_t> (maximumBlockSize));
        oversamplingLatencySamples_ = static_cast<int> (std::lround (static_cast<double> (oversampler_->getLatencyInSamples())));
    }

    wetBuffer_.setSize (channels, maximumBlockSize, false, false);
    dryReference_.setSize (channels, maximumBlockSize, false, false);
    bypassDelayed_.setSize (channels, maximumBlockSize, false, false);

    engine_.prepare (internalRate, kernelTable_);

    // Total reported latency = oversampler latency + look-ahead: the wet
    // path is held back by the same kWetLookaheadSamples the fractional
    // dry-reference needs for its sinc taps, so dry and wet stay
    // sample-aligned in every oversampling mode.
    latencySamples_ = oversamplingLatencySamples_ + kWetLookaheadSamples;

    const int dryCapacity = bluecheese::dsp::nextPow2 (latencySamples_
                                                        + static_cast<int> (kDryHeadroomSeconds * sampleRate)
                                                        + kDelayLineSlackSamples);
    for (auto& line : dryLines_)
        line.prepare (dryCapacity, kernelTable_.data());

    const int bypassCapacity = bluecheese::dsp::nextPow2 (latencySamples_ + kDelayLineSlackSamples);
    for (auto& line : bypassLines_)
        line.prepare (bypassCapacity);

    for (auto& line : wetDelayLines_)
        line.prepare (kWetDelayCapacityPow2);

    dryExtraSmoother_.prepare (0.004, sampleRate);
    mixSmoother_.prepare (0.010, sampleRate);
    feedbackSmoother_.prepare (0.020, sampleRate);
    delaySmoother_.prepare (0.020, sampleRate);

    setLatencySamples (latencySamples_);

    if (internalRateChanged)
    {
        engine_.clearVoices();
        engine_.snapDelayVoices(); // no slew-climb pitch glide at the new rate

        if (preparedInternalSampleRate_ > 0.0)
        {
            // 5 ms raised-cosine fade-in of the whole output: with every
            // delay/dry line cleared, the first post-resume samples would
            // otherwise step from full level to near-zero (audio audit).
            postPrepareFadeDurationSamples_ = std::max (1, static_cast<int> (kPostPrepareFadeSeconds * sampleRate));
            postPrepareFadePosition_ = 0;
        }
    }

    preparedInternalSampleRate_ = internalRate;

    if (snapRequested_.exchange (false))
    {
        const auto targets = readTargets();
        engine_.snapToTargets (targets);
        snapHostSmoothers (targets);
    }

    prepared_ = true;
}

void UberModAudioProcessor::releaseResources()
{
    prepared_ = false;
    oversampler_.reset();
    wetBuffer_.setSize (0, 0, false, false);
    dryReference_.setSize (0, 0, false, false);
    bypassDelayed_.setSize (0, 0, false, false);
}

bool UberModAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto mainInput = layouts.getMainInputChannelSet();
    const auto mainOutput = layouts.getMainOutputChannelSet();

    return layouts.inputBuses.size() == 1
        && layouts.outputBuses.size() == 1
        && mainInput == mainOutput
        && (mainInput == juce::AudioChannelSet::mono() || mainInput == juce::AudioChannelSet::stereo());
}

void UberModAudioProcessor::setOversamplingFactor (int factor)
{
    if (! isValidOversamplingFactor (factor) || factor == oversamplingFactor_.load())
        return;

    suspendProcessing (true);
    oversamplingFactor_.store (factor);
    prepareToPlay (hostSampleRate_.load(), maximumBlockSize_.load());
    suspendProcessing (false);
}

// ============================================================================
//  Parameter access (audio-thread safe: atomic loads + clamps only)
// ============================================================================

float UberModAudioProcessor::readClamped (const std::atomic<float>* parameter, float fallback,
                                          float minimum, float maximum) const noexcept
{
    if (parameter == nullptr)
        return fallback;

    const float value = parameter->load (std::memory_order_relaxed);
    return std::isfinite (value) ? std::clamp (value, minimum, maximum) : fallback;
}

int UberModAudioProcessor::choiceIndex (const std::atomic<float>* parameter, int maximumIndex) noexcept
{
    if (parameter == nullptr)
        return 0;

    const float value = parameter->load (std::memory_order_relaxed);
    if (! std::isfinite (value))
        return 0;

    return std::clamp (static_cast<int> (std::lround (value)), 0, maximumIndex);
}

bluecheese::dsp::EngineTargets UberModAudioProcessor::readTargets() const noexcept
{
    using namespace bluecheese::dsp;

    EngineTargets targets;
    targets.mode = static_cast<EffectMode> (choiceIndex (modeParam_, kEffectModeCount - 1));
    targets.waveform = static_cast<LfoWaveform> (choiceIndex (waveformParam_, kLfoWaveformCount - 1));
    targets.rateHz = readClamped (rateParam_, kDefaultRateHz, kRateMinHz, kRateMaxHz);
    targets.depth = readClamped (depthParam_, kDefaultDepth, 0.0f, 1.0f);
    targets.delayMs = readClamped (delayParam_, kDefaultDelayMs, kDelayMinMs, kDelayMaxMs);
    targets.feedback = readClamped (feedbackParam_, kDefaultFeedback, 0.0f, 1.0f);
    targets.width = readClamped (widthParam_, kDefaultWidth, 0.0f, 1.0f);
    targets.stereo = stereoParam_ != nullptr && stereoParam_->load (std::memory_order_relaxed) > 0.5f;
    return targets;
}

void UberModAudioProcessor::snapHostSmoothers (const bluecheese::dsp::EngineTargets& targets) noexcept
{
    const double hostRate = hostSampleRate_.load();

    delaySmoother_.snap (targets.delayMs);
    const float centreSamples = targets.mode == bluecheese::dsp::EffectMode::flanger
                                    ? std::clamp (targets.delayMs, bluecheese::dsp::kFlangerCentreMinMs,
                                                  bluecheese::dsp::kFlangerCentreMaxMs) * static_cast<float> (0.001 * hostRate)
                                    : 0.0f;
    dryExtraSmoother_.snap (centreSamples);
    dryExtraStateSamples_ = centreSamples;
    mixSmoother_.snap (readClamped (mixParam_, bluecheese::dsp::kDefaultMix, 0.0f, 1.0f));
    feedbackSmoother_.snap (readClamped (feedbackParam_, bluecheese::dsp::kDefaultFeedback, 0.0f, 1.0f));
}

void UberModAudioProcessor::parameterChanged (const juce::String& /*parameterID*/, float /*newValue*/)
{
    // Bypass is deliberately not registered as a listener (the host owns
    // it), so every notification reaching here is a user tweak.
    if (loadingPreset_)
        return;

    presetModified_.store (true);
}

// ============================================================================
//  Presets
// ============================================================================

void UberModAudioProcessor::applyPreset (int presetIndex)
{
    if (presetIndex < 0 || presetIndex >= static_cast<int> (bluecheese::param::kPresets.size()))
        return;

    const auto& preset = bluecheese::param::kPresets[static_cast<std::size_t> (presetIndex)];

    {
        // The guard suppresses the "modified" marking while the preset's own
        // parameter writes propagate through the APVTS listeners.
        const ScopedFlag presetLoadGuard { loadingPreset_ };

        const auto setFloat = [this] (const char* id, float value)
        {
            if (auto* parameter = apvts.getParameter (id))
                parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        };
        const auto setChoice = [this] (const char* id, int index)
        {
            if (auto* parameter = apvts.getParameter (id))
                parameter->setValueNotifyingHost (parameter->convertTo0to1 (static_cast<float> (index)));
        };

        using namespace bluecheese::param;
        setChoice (kMode, preset.modeIndex);
        setChoice (kWaveform, preset.waveformIndex);
        setFloat (kRate, preset.rateHz);
        setFloat (kDepth, preset.depth);
        setFloat (kMix, preset.mix);
        setFloat (kDelay, preset.delayMs);
        setFloat (kFeedback, preset.feedback);
        setFloat (kWidth, preset.width);
        setFloat (kStereo, preset.stereo ? 1.0f : 0.0f);
    }

    presetName_ = preset.name;
    currentUserPresetFile_ = juce::File{};
    presetIndex_.store (presetIndex);
    presetModified_.store (false);
    // Smoothers intentionally glide to the preset values (10–50 ms) instead
    // of snapping — see release specification §13.3.
}

// ============================================================================
//  State (two-tree layout: <PARAMETERS> + <GLOBAL>, root version="1")
// ============================================================================

void UberModAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = createStateTree (true).createXml())
        juce::AudioProcessor::copyXmlToBinary (*xml, destData);
}

juce::ValueTree UberModAudioProcessor::createStateTree (bool includeSessionSettings) const
{
    juce::ValueTree root (includeSessionSettings ? kSessionRootId : kUserPresetRootId);
    root.setProperty (kVersionPropertyId, kStateFormatVersion, nullptr);
    root.addChild (apvts.copyState(), -1, nullptr);

    juce::ValueTree global (kGlobalId);
    if (includeSessionSettings)
        global.setProperty (kOversamplingPropertyId, oversamplingFactor_.load(), nullptr);
    global.setProperty (kPresetNamePropertyId, presetName_, nullptr);
    if (includeSessionSettings)
    {
        global.setProperty (kPresetModifiedPropertyId, presetModified_.load(), nullptr);
        if (currentUserPresetFile_ != juce::File{})
            global.setProperty (kUserPresetPropertyId, currentUserPresetFile_.getFileName(), nullptr);
    }
    root.addChild (global, -1, nullptr);
    return root;
}

void UberModAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto xml = juce::XmlDocument::parse (juce::String (static_cast<const char*> (data), sizeInBytes));
    if (xml == nullptr)
        return;

    const auto tree = parseStateTree (*xml, kSessionRootId);
    if (! tree.isValid())
        return;

    {
        const ScopedFlag loadingGuard { loadingPreset_ };

        if (const auto parameters = tree.getChildWithName (kParametersId); parameters.isValid())
            apvts.replaceState (parameters);
    }

    int factor = bluecheese::dsp::kDefaultOversamplingFactor;
    bool hasStoredFactor = false;
    if (const auto global = tree.getChildWithName (kGlobalId); global.isValid())
    {
        factor = static_cast<int> (global.getProperty (kOversamplingPropertyId, factor));
        hasStoredFactor = global.hasProperty (kOversamplingPropertyId);
        presetName_ = global.getProperty (kPresetNamePropertyId,
                                          juce::String (bluecheese::param::kPresets.front().name)).toString();
        presetModified_.store (static_cast<bool> (global.getProperty (kPresetModifiedPropertyId, false)));

        // Re-link to the user-preset file this session was saved with, when
        // it still exists; the sound itself comes from PARAMETERS above.
        juce::File linkedUserPreset;
        const auto userPresetName = global.getProperty (kUserPresetPropertyId).toString();
        if (userPresetName.isNotEmpty())
        {
            const auto candidate = getUserPresetsDirectory().getChildFile (userPresetName);
            if (candidate.existsAsFile())
                linkedUserPreset = candidate;
        }
        currentUserPresetFile_ = linkedUserPreset;
    }

    snapRequested_.store (true);

    // Only a state that actually stored a factor may change it: a partial
    // or foreign state without GLOBAL must not reset the user's choice.
    if (hasStoredFactor && isValidOversamplingFactor (factor))
    {
        pendingOversamplingFactor_.store (factor);
        triggerAsyncUpdate(); // applied on the message thread in handleAsyncUpdate()
    }
}

void UberModAudioProcessor::handleAsyncUpdate()
{
    const int factor = pendingOversamplingFactor_.exchange (-1);
    if (! isValidOversamplingFactor (factor))
        return;

    if (getSampleRate() > 0.0)
        setOversamplingFactor (factor);
    else
        oversamplingFactor_.store (factor); // picked up by the next prepareToPlay
}

// ============================================================================
//  User presets (message thread only; file IO lives here, never in audio)
// ============================================================================

juce::File UberModAudioProcessor::getUserPresetsDirectory() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Bluecheese").getChildFile ("UberMod").getChildFile ("Presets");
}

juce::File UberModAudioProcessor::ensureUserPresetsDirectory() const
{
    const auto directory = getUserPresetsDirectory();
    directory.createDirectory(); // creates parents as needed; harmless if it exists
    return directory;
}

std::vector<juce::File> UberModAudioProcessor::getUserPresetFiles() const
{
    std::vector<juce::File> result;
    for (auto& file : getUserPresetsDirectory().findChildFiles (juce::File::findFiles, false, "*.xml"))
        result.push_back (file);

    std::sort (result.begin(), result.end(),
               [] (const juce::File& a, const juce::File& b)
               {
                   return a.getFileName().compareIgnoreCase (b.getFileName()) < 0;
               });

    return result;
}

bool UberModAudioProcessor::saveCurrentStateAsUserPreset (const juce::File& file)
{
    if (file == juce::File{})
        return false;

    const auto target = file.withFileExtension ("xml");
    if (! target.getParentDirectory().createDirectory().wasOk())
        return false;

    // Preset flavour of the state tree: PARAMETERS + presetName only.  The
    // oversampling factor is a machine/host preference (spec section 13.3)
    // and is deliberately not written into preset files.
    const auto xml = createStateTree (false).createXml();
    if (xml == nullptr || ! target.replaceWithText (xml->toString()))
        return false;

    presetName_ = target.getFileNameWithoutExtension();
    currentUserPresetFile_ = target;
    presetIndex_.store (-1);
    presetModified_.store (false);
    return true;
}

bool UberModAudioProcessor::loadUserPreset (const juce::File& file)
{
    if (file == juce::File{} || ! file.existsAsFile())
        return false;

    const auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr)
        return false;

    const auto tree = parseStateTree (*xml, kUserPresetRootId);
    if (! tree.isValid())
        return false;

    const auto parameters = tree.getChildWithName (kParametersId);
    if (! parameters.isValid())
        return false;

    {
        const ScopedFlag loadingGuard { loadingPreset_ };
        apvts.replaceState (parameters);
    }

    presetName_ = file.getFileNameWithoutExtension();
    currentUserPresetFile_ = file;
    presetIndex_.store (-1);
    presetModified_.store (false);
    return true;
}

bool UberModAudioProcessor::deleteUserPreset (const juce::File& file)
{
    if (file == juce::File{} || ! file.existsAsFile() || ! file.deleteFile())
        return false;

    if (file == currentUserPresetFile_)
    {
        // The sound is still loaded; only its file is gone.
        currentUserPresetFile_ = juce::File{};
        presetModified_.store (true);
    }

    return true;
}

// ============================================================================
//  Editor factory
// ============================================================================

juce::AudioProcessorEditor* UberModAudioProcessor::createEditor()
{
    return new UberModAudioProcessorEditor (*this);
}

// ============================================================================
//  Audio processing graph pieces
// ============================================================================

void UberModAudioProcessor::computeDryReference (const juce::AudioBuffer<float>& input, int numChannels,
                                                 int numSamples, const bluecheese::dsp::EngineTargets& targets) noexcept
{
    const int channelsToProcess = std::min ({ numChannels, 2, dryReference_.getNumChannels() });
    const double hostRate = hostSampleRate_.load();

    float* dry0 = channelsToProcess > 0 ? dryReference_.getWritePointer (0) : nullptr;
    float* dry1 = channelsToProcess > 1 ? dryReference_.getWritePointer (1) : nullptr;
    const float* in0 = numChannels > 0 ? input.getReadPointer (0) : nullptr;
    const float* in1 = numChannels > 1 ? input.getReadPointer (1) : nullptr;

    const bool flanger = targets.mode == bluecheese::dsp::EffectMode::flanger;
    const float latency = static_cast<float> (latencySamples_);

    for (int i = 0; i < numSamples; ++i)
    {
        // Advance the delay smoother every sample so its state tracks the
        // parameter; entering Flanger never glides from a stale frozen value.
        const float smoothedDelayMs = delaySmoother_.next (targets.delayMs);
        float centreSamples = 0.0f;
        if (flanger)
        {
            const float centreMs = std::clamp (smoothedDelayMs, bluecheese::dsp::kFlangerCentreMinMs,
                                                  bluecheese::dsp::kFlangerCentreMaxMs);
            centreSamples = static_cast<float> (centreMs * 0.001 * hostRate);
        }

        // Slew-limit the dry-reference offset to the same bound as the
        // mod-delay engine (kModDelayMaxSlew): the read position can never
        // run backwards.  Read semantics after push: effectiveDelay =
        // readDelay - 1, and totalLatency >= kWetLookaheadSamples guarantees
        // every sinc tap (max +12 ahead) hits already-written samples.
        const float smoothedCentre = dryExtraSmoother_.next (centreSamples);
        const float step = std::clamp (smoothedCentre - dryExtraStateSamples_,
                                       -bluecheese::dsp::kModDelayMaxSlew, bluecheese::dsp::kModDelayMaxSlew);
        dryExtraStateSamples_ += step;

        const float readDelay = latency + dryExtraStateSamples_ + 1.0f;

        if (dry0 != nullptr)
        {
            dryLines_[0].pushSample (bluecheese::dsp::sanitizeSample (in0[i]));
            dry0[i] = dryLines_[0].read (readDelay);
        }
        if (dry1 != nullptr)
        {
            dryLines_[1].pushSample (bluecheese::dsp::sanitizeSample (in1[i]));
            dry1[i] = dryLines_[1].read (readDelay);
        }
    }
}

void UberModAudioProcessor::computeBypassDelayed (const juce::AudioBuffer<float>& input, int numChannels,
                                                  int numSamples) noexcept
{
    const int channelsToProcess = std::min ({ numChannels, 2, bypassDelayed_.getNumChannels() });

    for (int channel = 0; channel < channelsToProcess; ++channel)
    {
        const float* in = input.getReadPointer (channel);
        float* out = bypassDelayed_.getWritePointer (channel);
        auto& line = bypassLines_[static_cast<std::size_t> (channel)];

        for (int i = 0; i < numSamples; ++i)
        {
            line.push (bluecheese::dsp::sanitizeSample (in[i]));
            out[i] = line.readDelayed (latencySamples_);
        }
    }
}

void UberModAudioProcessor::stageWetSamples (const float* src0, const float* src1, int numChannels, int numSamples) noexcept
{
    // Delays the wet signal by kWetLookaheadSamples into the host-rate
    // staging buffer so it aligns sample-exactly with the fractional
    // dry-reference (whose sinc taps need that look-ahead).
    float* wet0 = wetBuffer_.getWritePointer (0);
    float* wet1 = numChannels > 1 ? wetBuffer_.getWritePointer (1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        wetDelayLines_[0].push (src0[i]);
        wet0[i] = wetDelayLines_[0].readDelayed (kWetLookaheadSamples);

        if (wet1 != nullptr && src1 != nullptr)
        {
            wetDelayLines_[1].push (src1[i]);
            wet1[i] = wetDelayLines_[1].readDelayed (kWetLookaheadSamples);
        }
    }
}

std::array<float*, 2> UberModAudioProcessor::processWetEngine (juce::AudioBuffer<float>& buffer, int numChannels,
                                                               int numSamples,
                                                               const bluecheese::dsp::EngineTargets& targets) noexcept
{
    using namespace bluecheese::dsp;
    const bool stereo = numChannels > 1 && targets.stereo;

    if (oversampler_ != nullptr)
    {
        for (int channel = 0; channel < numChannels; ++channel)
            wetBuffer_.copyFrom (channel, 0, buffer, channel, 0, numSamples);

        auto block = juce::dsp::AudioBlock<float> (wetBuffer_.getArrayOfWritePointers(),
                                                   static_cast<std::size_t> (numChannels),
                                                   static_cast<std::size_t> (numSamples));
        auto upBlock = oversampler_->processSamplesUp (block);

        float* up0 = upBlock.getChannelPointer (0);
        float* up1 = numChannels > 1 ? upBlock.getChannelPointer (1) : nullptr; // always written: engine mirrors outR when !stereo
        const std::size_t upCount = upBlock.getNumSamples();

        for (std::size_t i = 0; i < upCount; ++i)
        {
            float outL = 0.0f, outR = 0.0f;
            engine_.processSample (up0[i], up1 != nullptr ? up1[i] : 0.0f, stereo, outL, outR);
            up0[i] = outL;
            if (up1 != nullptr)
                up1[i] = outR;
        }

        oversampler_->processSamplesDown (upBlock);

        // After downsampling, the wet signal lives in the first numSamples
        // entries of each channel of upBlock (JUCE Oversampling contract).
        stageWetSamples (upBlock.getChannelPointer (0),
                         numChannels > 1 ? upBlock.getChannelPointer (1) : nullptr,
                         numChannels, numSamples);
        return { wetBuffer_.getWritePointer (0),
                 numChannels > 1 ? wetBuffer_.getWritePointer (1) : nullptr };
    }

    float* ch0 = buffer.getWritePointer (0);
    float* ch1 = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        float outL = 0.0f, outR = 0.0f;
        engine_.processSample (ch0[i], ch1 != nullptr ? ch1[i] : 0.0f, stereo, outL, outR);
        ch0[i] = outL;
        if (ch1 != nullptr)
            ch1[i] = outR;
    }

    // Same look-ahead alignment for the non-oversampled path.
    stageWetSamples (ch0, ch1, numChannels, numSamples);
    return { wetBuffer_.getWritePointer (0),
             numChannels > 1 ? wetBuffer_.getWritePointer (1) : nullptr };
}

void UberModAudioProcessor::applyMix (juce::AudioBuffer<float>& buffer, int numChannels, int numSamples,
                                      const std::array<float*, 2>& wetPointers) noexcept
{
    using namespace bluecheese::dsp;

    // The trim mode comes from the engine (the mode actually audible after
    // any in-flight mode-switch fade), not from the raw parameters.
    const EffectMode activeMode = engine_.getActiveMode();

    const float mixTarget = readClamped (mixParam_, kDefaultMix, 0.0f, 1.0f);
    const float feedbackTarget = readClamped (feedbackParam_, kDefaultFeedback, 0.0f, 1.0f);

    float* out0 = buffer.getWritePointer (0);
    float* out1 = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;
    const float* dry0 = dryReference_.getNumChannels() > 0 ? dryReference_.getReadPointer (0) : nullptr;
    const float* dry1 = dryReference_.getNumChannels() > 1 ? dryReference_.getReadPointer (1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        const float mix = mixSmoother_.next (mixTarget);
        const float fb = feedbackSmoother_.next (feedbackTarget);

        // Wet trim compensates the feedback path's energy build-up
        // (spec section 10): trim = 1 / (1 + curve * feedbackGain).
        float trim = 1.0f;
        if (activeMode == EffectMode::chorus)
            trim = 1.0f / (1.0f + kChorusTrimCurve * ModEngine::feedbackGainChorus (fb));
        else if (activeMode == EffectMode::flanger)
            trim = 1.0f / (1.0f + kFlangerTrimCurve * ModEngine::feedbackGainFlanger (fb));

        const float wetGain = mix * trim;
        const float dryGain = 1.0f - mix;

        if (out0 != nullptr && wetPointers[0] != nullptr && dry0 != nullptr)
            out0[i] = softSafetyMaster (sanitizeSample (dry0[i] * dryGain + wetPointers[0][i] * wetGain));

        if (out1 != nullptr && wetPointers[1] != nullptr && dry1 != nullptr)
            out1[i] = softSafetyMaster (sanitizeSample (dry1[i] * dryGain + wetPointers[1][i] * wetGain));
    }
}

void UberModAudioProcessor::advanceTransition (juce::AudioBuffer<float>& buffer, int numChannels,
                                               int numSamples) noexcept
{
    if (! transitionActive_)
        return;

    float* out0 = buffer.getWritePointer (0);
    float* out1 = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;
    const float* bypass0 = bypassDelayed_.getNumChannels() > 0 ? bypassDelayed_.getReadPointer (0) : nullptr;
    const float* bypass1 = bypassDelayed_.getNumChannels() > 1 ? bypassDelayed_.getReadPointer (1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        const double t = std::clamp (static_cast<double> (transitionPosition_ + i)
                                         / static_cast<double> (transitionDurationSamples_),
                                     0.0, 1.0);
        const float alpha = raisedCosine (t);
        const float bypassWeight = transitionToBypass_ ? alpha : 1.0f - alpha;
        const float activeWeight = 1.0f - bypassWeight;

        if (out0 != nullptr && bypass0 != nullptr)
            out0[i] = out0[i] * activeWeight + bypass0[i] * bypassWeight;
        if (out1 != nullptr && bypass1 != nullptr)
            out1[i] = out1[i] * activeWeight + bypass1[i] * bypassWeight;
    }

    transitionPosition_ += numSamples;
    if (transitionPosition_ >= transitionDurationSamples_)
    {
        transitionActive_ = false;
        bypassCommitted_ = transitionToBypass_;
    }
}

void UberModAudioProcessor::applyPostPrepareFade (juce::AudioBuffer<float>& buffer, int numChannels,
                                                  int numSamples) noexcept
{
    for (int i = 0; i < numSamples && postPrepareFadePosition_ < postPrepareFadeDurationSamples_; ++i)
    {
        const double t = std::clamp (static_cast<double> (postPrepareFadePosition_)
                                         / static_cast<double> (std::max (1, postPrepareFadeDurationSamples_)),
                                     0.0, 1.0);
        const float gain = raisedCosine (t);
        ++postPrepareFadePosition_;

        for (int channel = 0; channel < numChannels; ++channel)
            buffer.getWritePointer (channel)[i] *= gain;
    }
}

void UberModAudioProcessor::publishEngineState() noexcept
{
    publishedPhaseL_.store (static_cast<float> (engine_.phaseFractionL()), std::memory_order_relaxed);
    publishedPhaseR_.store (static_cast<float> (engine_.phaseFractionR()), std::memory_order_relaxed);
    publishedCycleL_.store (engine_.phaseCycleL(), std::memory_order_relaxed);
    publishedCycleR_.store (engine_.phaseCycleR(), std::memory_order_relaxed);
    publishedWidthOffset_.store (engine_.getWidthOffsetCycles(), std::memory_order_relaxed);
    publishedRateHz_.store (engine_.getCurrentRateHz(), std::memory_order_relaxed);
}

// ============================================================================
//  processBlock
// ============================================================================

void UberModAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused (midiMessages);

    const int numChannels = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();
    if (numChannels == 0 || numSamples == 0)
        return;

    // Defensive: never dereference prepare-sized buffers outside the
    // prepareToPlay/releaseResources window (strict hosts may probe this).
    if (! prepared_)
        return;

    const auto targets = readTargets();
    const bool wantBypass = bypassParam_ != nullptr && bypassParam_->load (std::memory_order_relaxed) > 0.5f;
    const double hostRate = hostSampleRate_.load();

    // Bypass crossfade detection (5 ms raised-cosine between the active
    // graph and the latency-exact bypass line).
    if (! transitionActive_ && wantBypass != bypassCommitted_)
    {
        transitionActive_ = true;
        transitionToBypass_ = wantBypass;
        transitionPosition_ = 0;
        transitionDurationSamples_ = std::max (1, static_cast<int> (kBypassCrossfadeSeconds * hostRate));

        if (! wantBypass)
            engine_.requestWakeFadeIn (kWakeFadeInSeconds); // leaving bypass: wet fades in
    }

    // The dry-reference line is fed every block (even in bypass) so that
    // re-entry never plays stale audio.
    computeDryReference (buffer, numChannels, numSamples, targets);

    const bool useBypassOnly = bypassCommitted_ && ! transitionActive_;

    if (transitionActive_ || useBypassOnly)
        computeBypassDelayed (buffer, numChannels, numSamples);

    if (useBypassOnly)
    {
        for (int channel = 0; channel < numChannels; ++channel)
            buffer.copyFrom (channel, 0, bypassDelayed_, channel, 0, numSamples);
        applyPostPrepareFade (buffer, numChannels, numSamples);
        return;
    }

    // Idle-silence gate: after 2 s of digital silence the voices are cleared
    // once and the (silent) stream bypasses the engine entirely.
    bool anyNonZero = false;
    for (int channel = 0; channel < numChannels && ! anyNonZero; ++channel)
    {
        const float* channelData = buffer.getReadPointer (channel);
        for (int i = 0; i < numSamples; ++i)
        {
            if (channelData[i] != 0.0f)
            {
                anyNonZero = true;
                break;
            }
        }
    }

    if (! anyNonZero)
    {
        samplesSinceNonSilentInput_ += numSamples;

        if (samplesSinceNonSilentInput_ > static_cast<std::int64_t> (kSilenceGateSeconds * hostRate) && ! engineClearedAfterSilence_)
        {
            engine_.clearVoices();
            engineClearedAfterSilence_ = true;
        }
    }
    else
    {
        if (engineClearedAfterSilence_)
        {
            engineClearedAfterSilence_ = false;
            if (oversampler_ != nullptr)
                oversampler_->reset(); // drop frozen FIR history after idle so wake-up does not smear stale samples
            engine_.requestWakeFadeIn (kWakeFadeInSeconds);
        }
        samplesSinceNonSilentInput_ = 0;
    }

    if (engineClearedAfterSilence_ && ! anyNonZero)
    {
        for (int channel = 0; channel < numChannels; ++channel)
            buffer.copyFrom (channel, 0, dryReference_, channel, 0, numSamples);

        if (transitionActive_)
            advanceTransition (buffer, numChannels, numSamples);

        publishEngineState();
        return;
    }

    if (snapRequested_.exchange (false))
    {
        engine_.snapToTargets (targets);
        snapHostSmoothers (targets);
    }

    engine_.beginBlock (targets);

    const auto wetPointers = processWetEngine (buffer, numChannels, numSamples, targets);
    applyMix (buffer, numChannels, numSamples, wetPointers);

    if (transitionActive_)
        advanceTransition (buffer, numChannels, numSamples);

    applyPostPrepareFade (buffer, numChannels, numSamples);
    publishEngineState();
}

void UberModAudioProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    // Defensive path: with getBypassParameter() implemented, JUCE hosts are
    // not expected to call this, but if one does, the behaviour is identical
    // to the in-processBlock bypass (latency-exact delayed copy).
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused (midiMessages);

    const int numChannels = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();
    if (numChannels == 0 || numSamples == 0)
        return;

    if (! prepared_)
        return; // see processBlock()

    const auto targets = readTargets();
    computeDryReference (buffer, numChannels, numSamples, targets);
    computeBypassDelayed (buffer, numChannels, numSamples);

    for (int channel = 0; channel < numChannels; ++channel)
        buffer.copyFrom (channel, 0, bypassDelayed_, channel, 0, numSamples);

    applyPostPrepareFade (buffer, numChannels, numSamples);
    bypassCommitted_ = true;
    transitionActive_ = false;
}

// ============================================================================
//  JUCE plugin-client entry point. The VST3/AU/AAX client code calls
//  this factory to create the processor instance; ownership of the
//  returned pointer transfers to the host wrapper (JUCE deletes it).
// ============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new UberModAudioProcessor();
}
