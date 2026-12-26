#include "PluginEditor.h"

#include <BluecheeseAssets.h>

#include "Dsp/Lfo.h"
#include "Parameters.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if JUCE_LINUX
 #include <dlfcn.h>
#endif

namespace
{
constexpr int kEditorWidth = 1060;
constexpr int kEditorHeight = 616;
constexpr int kUiTimerHz = 30;
constexpr int kFirstUserPresetId = 100;
constexpr int kCurvePoints = 64;

constexpr const char* kCommandEventId = "bluecheeseCommand";
constexpr const char* kStateEventId = "bluecheeseState";
constexpr const char* kInitialStateKey = "state";

constexpr std::array<int, 4> kOversamplingFactors { 1, 2, 4, 8 };

// Every APVTS parameter the editor mirrors into the frontend, in layout
// order. The bypass parameter is included so the power button also reflects
// host-driven bypass changes.
constexpr std::array<const char*, 10> kMirroredParameterIds
{
    bluecheese::param::kMode,
    bluecheese::param::kWaveform,
    bluecheese::param::kRate,
    bluecheese::param::kDepth,
    bluecheese::param::kMix,
    bluecheese::param::kDelay,
    bluecheese::param::kFeedback,
    bluecheese::param::kWidth,
    bluecheese::param::kStereo,
    bluecheese::param::kBypass
};

[[nodiscard]] juce::var makeVarObject()
{
    return juce::var (new juce::DynamicObject());
}

[[nodiscard]] juce::var varFromStringArray (const juce::StringArray& strings)
{
    juce::Array<juce::var> values;
    for (const auto& text : strings)
        values.add (text);

    return juce::var (values);
}

[[nodiscard]] juce::var parameterStateVar (juce::AudioProcessorParameter* parameter)
{
    auto object = makeVarObject();
    auto* properties = object.getDynamicObject();
    properties->setProperty ("n", static_cast<double> (parameter->getValue()));
    properties->setProperty ("text", parameter->getCurrentValueAsText());
    return object;
}

#if JUCE_LINUX
// JUCE dlopens the WebKitGTK library at runtime; probe for it here so a
// missing runtime yields the fallback message instead of a blank window.
[[nodiscard]] bool webKitAvailableOnLinux()
{
    for (const char* libraryName : { "libwebkit2gtk-4.1.so.0", "libwebkit2gtk-4.0.so.0" })
    {
        if (void* handle = dlopen (libraryName, RTLD_LAZY | RTLD_LOCAL))
        {
            dlclose (handle);
            return true;
        }
    }

    return false;
}
#endif

} // namespace

UberModAudioProcessorEditor::UberModAudioProcessorEditor (UberModAudioProcessor& processorToEdit)
    : juce::AudioProcessorEditor (processorToEdit),
      processor_ (processorToEdit)
{
    setSize (kEditorWidth, kEditorHeight);
    refreshUserPresetFiles();

    auto options = juce::WebBrowserComponent::Options {}
                       .withNativeIntegrationEnabled()
                       .withInitialisationData (kInitialStateKey, buildFullState())
                       .withResourceProvider ([this] (const juce::String& url)
                                              {
                                                  return loadResource (url);
                                              })
                       .withEventListener (juce::Identifier { kCommandEventId },
                                           [this] (const juce::var& payload)
                                           {
                                               handleCommand (payload);
                                           });

#if JUCE_WINDOWS
    // The WebView2 backend must be requested explicitly (the default
    // backend on Windows is the legacy IE control), and the user data
    // folder must be writable — a plug-in may be denied the default
    // location inside some hosts.
    const auto userDataFolder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("BluecheeseUberMod-WebView2");
    options = options.withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
                     .withWinWebView2Options (juce::WebBrowserComponent::Options::WinWebView2 {}
                                                  .withUserDataFolder (userDataFolder));
#endif

    bool supported = juce::WebBrowserComponent::areOptionsSupported (options);

#if JUCE_LINUX
    supported = supported && webKitAvailableOnLinux();
#endif

    if (supported)
    {
        webView_ = std::make_unique<juce::WebBrowserComponent> (options);
        addAndMakeVisible (*webView_);
        webView_->goToURL (juce::WebBrowserComponent::getResourceProviderRoot());
    }

    auto& apvts = processor_.getValueTreeState();
    for (const char* parameterId : kMirroredParameterIds)
        apvts.addParameterListener (parameterId, this);

    startTimerHz (kUiTimerHz);
}

UberModAudioProcessorEditor::~UberModAudioProcessorEditor()
{
    stopTimer();

    auto& apvts = processor_.getValueTreeState();
    for (const char* parameterId : kMirroredParameterIds)
        apvts.removeParameterListener (parameterId, this);

    // webView_ (and its captured callbacks into this editor) is destroyed
    // with the members below, after this body has run.
}

void UberModAudioProcessorEditor::paint (juce::Graphics& g)
{
    if (webView_ != nullptr)
        return; // the browser component covers the whole editor

    // Fallback shown only when the platform WebView runtime is missing:
    // an explanation instead of a blank plugin window.
    g.fillAll (juce::Colour { 0xff141416 });
    g.setColour (juce::Colours::white);
    g.setFont (juce::Font (juce::FontOptions (20.0f).withStyle ("Bold")));
    g.drawText ("WebView2 runtime not found",
                0, 180, kEditorWidth, 40,
                juce::Justification::centred, true);
    g.setFont (juce::Font (juce::FontOptions (15.0f)));
    g.setColour (juce::Colour { 0xffc6c6cf });
    g.drawText ("This plugin's interface is drawn with the Microsoft Edge WebView2 runtime.\n"
                "Install it from https://developer.microsoft.com/en-us/microsoft-edge/webview2/\n"
                "(Windows 11 and most Windows 10 PCs already include it), then reopen the plugin.",
                getLocalBounds().reduced (120, 0).withHeight (kEditorHeight).translated (0, 60),
                juce::Justification::centredTop, true);
}

void UberModAudioProcessorEditor::resized()
{
    if (webView_ != nullptr)
        webView_->setBounds (getLocalBounds());
}

// ============================================================================
//  Frontend <-> backend protocol
// ============================================================================

void UberModAudioProcessorEditor::emitToJS (const juce::var& payload)
{
    if (webView_ != nullptr)
        webView_->emitEventIfBrowserIsVisible (juce::Identifier { kStateEventId }, payload);
}

void UberModAudioProcessorEditor::parameterChanged (const juce::String& parameterID, float /*newValue*/)
{
    auto* parameter = processor_.getValueTreeState().getParameter (parameterID);
    if (parameter == nullptr)
        return;

    auto object = makeVarObject();
    auto* properties = object.getDynamicObject();
    properties->setProperty ("type", "param");
    properties->setProperty ("id", parameterID);
    properties->setProperty ("n", static_cast<double> (parameter->getValue()));
    properties->setProperty ("text", parameter->getCurrentValueAsText());
    emitToJS (object);
}

void UberModAudioProcessorEditor::handleCommand (const juce::var& payload)
{
    if (! payload.isObject())
        return;

    using namespace bluecheese::param;
    auto& apvts = processor_.getValueTreeState();
    const juce::String action = payload["action"].toString();

    if (action == "ready")
    {
        sendFullState();
    }
    else if (action == "setParam")
    {
        auto* parameter = apvts.getParameter (payload["id"].toString());
        if (parameter == nullptr)
            return;

        const juce::String phase = payload["phase"].toString();
        if (phase == "begin")
            parameter->beginChangeGesture();
        else if (phase == "set")
        {
            const auto normalised = static_cast<float> (std::clamp (static_cast<double> (payload["normalized"]), 0.0, 1.0));
            parameter->setValueNotifyingHost (normalised);
        }
        else if (phase == "end")
            parameter->endChangeGesture();
    }
    else if (action == "setBypass")
    {
        if (auto* bypass = processor_.getBypassParameter())
        {
            bypass->beginChangeGesture();
            bypass->setValueNotifyingHost (payload["value"] == juce::var (true) ? 1.0f : 0.0f);
            bypass->endChangeGesture();
        }
    }
    else if (action == "loadPreset")
    {
        const int comboId = static_cast<int> (payload["id"]);
        if (comboId >= 1 && comboId <= static_cast<int> (kPresets.size()))
            processor_.applyPreset (comboId - 1);
        else if (comboId >= kFirstUserPresetId)
        {
            const int userIndex = comboId - kFirstUserPresetId;
            if (userIndex >= 0 && userIndex < static_cast<int> (userPresetFiles_.size()))
                processor_.loadUserPreset (userPresetFiles_[static_cast<std::size_t> (userIndex)]);
        }

        sendPresetState (true); // also re-syncs the dropdown if loading failed
    }
    else if (action == "savePreset")
    {
        juce::String sanitised;
        for (const auto character : payload["name"].toString())
        {
            const bool invalid = character < 32
                                      || character == '<' || character == '>' || character == ':'
                                      || character == '"' || character == '/' || character == '\\'
                                      || character == '|' || character == '?' || character == '*';
            if (! invalid)
                sanitised += character;
        }

        if (sanitised.isEmpty())
            sanitised = "New Preset";

        const auto file = processor_.ensureUserPresetsDirectory()
                              .getChildFile (sanitised)
                              .withFileExtension ("xml");
        if (processor_.saveCurrentStateAsUserPreset (file))
        {
            refreshUserPresetFiles();
            sendPresetList();
            sendPresetState (true);
        }
    }
    else if (action == "deletePreset")
    {
        const auto file = processor_.getCurrentUserPresetFile();
        if (file != juce::File {} && processor_.deleteUserPreset (file))
        {
            refreshUserPresetFiles();
            sendPresetList();
            sendPresetState (true);
        }
    }
    else if (action == "openFolder")
    {
        processor_.ensureUserPresetsDirectory().revealToUser();
    }
    else if (action == "setOversampling")
    {
        processor_.setOversamplingFactor (static_cast<int> (payload["factor"]));
        sendOversamplingState (true);
    }
}

// ============================================================================
//  State construction
// ============================================================================

juce::var UberModAudioProcessorEditor::buildFullState()
{
    using namespace bluecheese::param;
    auto& apvts = processor_.getValueTreeState();

    auto params = makeVarObject();
    auto defaults = makeVarObject();
    for (const char* parameterId : kMirroredParameterIds)
    {
        if (auto* parameter = apvts.getParameter (parameterId))
        {
            params.getDynamicObject()->setProperty (parameterId, parameterStateVar (parameter));
            defaults.getDynamicObject()->setProperty (
                parameterId,
                static_cast<double> (parameter->convertTo0to1 (parameter->getDefaultValue())));
        }
    }

    auto choices = makeVarObject();
    if (auto* modeParameter = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (kMode)))
        choices.getDynamicObject()->setProperty ("mode", varFromStringArray (modeParameter->choices));
    if (auto* waveformParameter = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (kWaveform)))
        choices.getDynamicObject()->setProperty ("waveform", varFromStringArray (waveformParameter->choices));

    auto oversampling = makeVarObject();
    oversampling.getDynamicObject()->setProperty ("factor", processor_.getOversamplingFactor());
    oversampling.getDynamicObject()->setProperty ("label", sampleRateText());

    auto state = makeVarObject();
    auto* properties = state.getDynamicObject();
    properties->setProperty ("params", params);
    properties->setProperty ("defaults", defaults);
    properties->setProperty ("choices", choices);
    properties->setProperty ("presets", buildPresetListVar());
    properties->setProperty ("preset", buildPresetStateVar());
    properties->setProperty ("oversampling", oversampling);
    properties->setProperty ("bypassed", processor_.getIsBypassed());

    // The snapshot now in the page is current: arm the change-detection
    // caches so the timer does not immediately repeat the same events.
    lastPresetComboId_ = presetComboId();
    lastPresetDisplayName_ = processor_.getCurrentPresetName()
                               + (processor_.isPresetModified() ? " *" : juce::String());
    lastPresetModified_ = processor_.isPresetModified();
    lastCanDeletePreset_ = processor_.isUserPresetActive();
    presetStateSent_ = true;
    lastOversamplingFactor_ = processor_.getOversamplingFactor();
    lastSampleRateText_ = sampleRateText();
    oversamplingSent_ = true;

    return state;
}

juce::var UberModAudioProcessorEditor::buildPresetListVar() const
{
    using namespace bluecheese::param;

    juce::Array<juce::var> presets;
    for (std::size_t i = 0; i < kPresets.size(); ++i)
    {
        auto entry = makeVarObject();
        entry.getDynamicObject()->setProperty ("id", static_cast<int> (i) + 1);
        entry.getDynamicObject()->setProperty ("name", juce::String (kPresets[i].name));
        presets.add (entry);
    }

    for (std::size_t i = 0; i < userPresetFiles_.size(); ++i)
    {
        auto entry = makeVarObject();
        entry.getDynamicObject()->setProperty ("id", kFirstUserPresetId + static_cast<int> (i));
        entry.getDynamicObject()->setProperty ("name", userPresetFiles_[i].getFileNameWithoutExtension());
        presets.add (entry);
    }

    return juce::var (presets);
}

juce::var UberModAudioProcessorEditor::buildPresetStateVar() const
{
    auto object = makeVarObject();
    auto* properties = object.getDynamicObject();
    properties->setProperty ("type", "preset");
    properties->setProperty ("comboId", presetComboId());
    properties->setProperty ("displayName", processor_.getCurrentPresetName()
                                                + (processor_.isPresetModified() ? " *" : juce::String()));
    properties->setProperty ("modified", processor_.isPresetModified());
    properties->setProperty ("canDelete", processor_.isUserPresetActive());
    return object;
}

int UberModAudioProcessorEditor::presetComboId() const
{
    const int index = processor_.getCurrentPresetIndex();
    if (index >= 0)
        return index + 1;

    const auto currentFile = processor_.getCurrentUserPresetFile();
    if (currentFile != juce::File {})
    {
        for (std::size_t i = 0; i < userPresetFiles_.size(); ++i)
        {
            if (userPresetFiles_[i] == currentFile)
                return kFirstUserPresetId + static_cast<int> (i);
        }
    }

    return -1;
}

juce::String UberModAudioProcessorEditor::sampleRateText() const
{
    const double hostRate = processor_.getHostSampleRate();
    if (hostRate <= 0.0)
        return {};

    const auto formatKhz = [] (double khz)
    {
        const double rounded = std::round (khz);
        return std::abs (khz - rounded) < 0.05 ? juce::String (static_cast<int> (rounded))
                                               : juce::String (khz, 1);
    };

    return formatKhz (hostRate / 1000.0)
           + " \u2192 "
           + formatKhz (hostRate * static_cast<double> (processor_.getOversamplingFactor()) / 1000.0)
           + " kHz";
}

void UberModAudioProcessorEditor::refreshUserPresetFiles()
{
    userPresetFiles_ = processor_.getUserPresetFiles();
}

void UberModAudioProcessorEditor::sendFullState()
{
    emitToJS (buildFullState());
}

void UberModAudioProcessorEditor::sendPresetList()
{
    auto object = makeVarObject();
    object.getDynamicObject()->setProperty ("type", "presetList");
    object.getDynamicObject()->setProperty ("presets", buildPresetListVar());
    emitToJS (object);
}

void UberModAudioProcessorEditor::sendPresetState (bool force)
{
    const int comboId = presetComboId();
    const juce::String displayName = processor_.getCurrentPresetName()
                                       + (processor_.isPresetModified() ? " *" : juce::String());
    const bool modified = processor_.isPresetModified();
    const bool canDelete = processor_.isUserPresetActive();

    if (! force && presetStateSent_
        && comboId == lastPresetComboId_.value_or (-2)
        && displayName == lastPresetDisplayName_
        && modified == lastPresetModified_
        && canDelete == lastCanDeletePreset_)
        return;

    lastPresetComboId_ = comboId;
    lastPresetDisplayName_ = displayName;
    lastPresetModified_ = modified;
    lastCanDeletePreset_ = canDelete;
    presetStateSent_ = true;

    emitToJS (buildPresetStateVar());
}

void UberModAudioProcessorEditor::sendOversamplingState (bool force)
{
    const int factor = processor_.getOversamplingFactor();
    const juce::String label = sampleRateText();

    if (! force && oversamplingSent_
        && factor == lastOversamplingFactor_
        && label == lastSampleRateText_)
        return;

    lastOversamplingFactor_ = factor;
    lastSampleRateText_ = label;
    oversamplingSent_ = true;

    auto object = makeVarObject();
    auto* properties = object.getDynamicObject();
    properties->setProperty ("type", "oversampling");
    properties->setProperty ("factor", factor);
    properties->setProperty ("label", label);
    emitToJS (object);
}

// ============================================================================
//  BinaryData resource provider
// ============================================================================

std::optional<juce::WebBrowserComponent::Resource>
    UberModAudioProcessorEditor::loadResource (const juce::String& url) const
{
    juce::String path = url;
    if (path.isNotEmpty() && path[0] == '/')
        path = path.substring (1);

    const auto makeResource = [] (const unsigned char* data, int size, const char* mimeType)
    {
        juce::WebBrowserComponent::Resource resource;
        resource.mimeType = mimeType;
        resource.data.resize (static_cast<std::size_t> (size));
        if (size > 0)
            std::memcpy (resource.data.data(), data, static_cast<std::size_t> (size));
        return resource;
    };

    if (path.isEmpty() || path == "index.html")
        return makeResource (BluecheeseAssets::index_html,
                             BluecheeseAssets::index_htmlSize,
                             "text/html");
    if (path == "logo.png")
        return makeResource (BluecheeseAssets::logo_png,
                             BluecheeseAssets::logo_pngSize,
                             "image/png");

    return std::nullopt;
}

// ============================================================================
//  Timer: preset/oversampling change detection + LFO preview feed
// ============================================================================

void UberModAudioProcessorEditor::timerCallback()
{
    sendPresetState (false);
    sendOversamplingState (false);

    if (webView_ == nullptr)
        return;

    const auto waveform = processor_.getWaveform();
    const float rateHz = processor_.getPublishedRateHz();
    const std::int64_t cycleL = processor_.getPublishedCycleL();
    const std::int64_t cycleR = processor_.getPublishedCycleR();

    auto object = makeVarObject();
    auto* properties = object.getDynamicObject();
    properties->setProperty ("type", "lfo");
    properties->setProperty ("phaseL", static_cast<double> (processor_.getPublishedPhaseFractionL()));
    properties->setProperty ("phaseR", static_cast<double> (processor_.getPublishedPhaseFractionR()));

    const bool curveChanged = ! curveCacheValid_
                              || cycleL != lastCurveCycleL_
                              || cycleR != lastCurveCycleR_
                              || static_cast<int> (waveform) != lastCurveWaveform_
                              || rateHz != lastCurveRateHz_;
    if (curveChanged)
    {
        const double internalRate = processor_.getInternalSampleRate();
        const float dt = internalRate > 0.0 ? static_cast<float> (rateHz / internalRate) : 0.0f;

        juce::Array<juce::var> pointsL;
        juce::Array<juce::var> pointsR;
        for (int i = 0; i < kCurvePoints; ++i)
        {
            const double phase = static_cast<double> (i) / static_cast<double> (kCurvePoints - 1);
            pointsL.add (static_cast<double> (bluecheese::dsp::shapeValueRaw (waveform, phase, cycleL, dt,
                                                                              bluecheese::dsp::kLfoSeedLeft)));
            pointsR.add (static_cast<double> (bluecheese::dsp::shapeValueRaw (waveform, phase, cycleR, dt,
                                                                              bluecheese::dsp::kLfoSeedRight)));
        }

        properties->setProperty ("pointsL", juce::var (pointsL));
        properties->setProperty ("pointsR", juce::var (pointsR));

        curveCacheValid_ = true;
        lastCurveCycleL_ = cycleL;
        lastCurveCycleR_ = cycleR;
        lastCurveWaveform_ = static_cast<int> (waveform);
        lastCurveRateHz_ = rateHz;
    }

    emitToJS (object);
}
