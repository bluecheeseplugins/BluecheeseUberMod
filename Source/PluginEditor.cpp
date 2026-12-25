#include "PluginEditor.h"

#include <BluecheeseAssets.h>

#include "Parameters.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int kEditorWidth = 1060;
constexpr int kEditorHeight = 616;
constexpr std::array<int, 4> kOversamplingFactors { 1, 2, 4, 8 };
constexpr std::array<const char*, 4> kOversamplingLabels { "Off", "2×", "4×", "8×" }; // multiplication sign, as in the prototype

const juce::Colour kPluginBackground { 0xff141416 };
const juce::Colour kHeaderBackground { 0xff0d0d0f };
const juce::Colour kPanelBackground { 0xff1e1e22 };
const juce::Colour kAccentBlue { 0xff0009e4 };
const juce::Colour kMutedText { 0xffc6c6cf };
const juce::Colour kFaintText { 0xffacacb6 };
const juce::Colour kButtonBackground { 0xff2a2a30 }; // prototype --panel-2
const juce::Colour kValueText { 0xffededf2 };        // prototype --value

constexpr int kHeaderHeightPx = 90;
constexpr float kPanelCornerRadiusPx = 22.0f;
constexpr float kDimmedAlpha = 0.38f;
constexpr float kInactiveControlAlpha = 0.35f;
constexpr int kFirstUserPresetId = 100;
constexpr int kOversamplingRadioGroupId = 100;
constexpr int kUiRefreshRateHz = 10;

// Knob-wrap stack geometry (prototype): 104 px wrap, knob 96 px tall,
// label and value stacked below it.
constexpr int kKnobWidthPx = 104;
constexpr int kKnobHeightPx = 96;
constexpr int kKnobLabelOffsetYPx = 104;
constexpr int kKnobValueOffsetYPx = 128;

void configureKnob (ParamSlider& slider, const char* parameterId, double defaultValue,
                    KnobLookAndFeel& lookAndFeel_)
{
    slider.setName (parameterId);
    slider.setLookAndFeel (&lookAndFeel_);
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 80, 20);
    slider.setDoubleClickReturnValue (true, defaultValue);
    slider.setPopupMenuEnabled (false);
}

void configureSmallLabel (juce::Label& label, juce::Justification justification = juce::Justification::centred)
{
    label.setFont (juce::Font (juce::FontOptions (11.0f).withStyle ("Bold")));
    label.setColour (juce::Label::textColourId, kMutedText);
    label.setJustificationType (justification);
}

void configureWhiteComboBox (juce::ComboBox& comboBox)
{
    comboBox.setColour (juce::ComboBox::backgroundColourId, juce::Colours::white);
    comboBox.setColour (juce::ComboBox::textColourId, kPluginBackground);
    comboBox.setColour (juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
    comboBox.setColour (juce::ComboBox::arrowColourId, kPluginBackground);
    comboBox.setColour (juce::ComboBox::buttonColourId, juce::Colours::white);
}
} // namespace

UberModAudioProcessorEditor::UberModAudioProcessorEditor (UberModAudioProcessor& processorToEdit)
    : juce::AudioProcessorEditor (processorToEdit),
      processor_ (processorToEdit),
      lfoPreview_ (processorToEdit)
{
    using namespace bluecheese::param;

    setLookAndFeel (&lookAndFeel_);
    setSize (kEditorWidth, kEditorHeight);

    auto& apvts = processor_.getValueTreeState();

    // ---- power (manual toggle: highlighted = plugin active, prototype) ----
    powerButton_.setName (bluecheese::gui::kPowerButtonName); // glyph drawn as a path by the LAF
    powerButton_.setButtonText ({});
    powerButton_.setClickingTogglesState (true);
    powerButton_.setColour (juce::TextButton::buttonColourId, kButtonBackground);
    powerButton_.setColour (juce::TextButton::buttonOnColourId, kAccentBlue);
    powerButton_.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    powerButton_.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    powerButton_.setTooltip ("Power (bypass)");
    powerButton_.onClick = [this, &apvts]
    {
        if (auto* bypass = apvts.getParameter (kBypass))
            bypass->setValueNotifyingHost (bypass->getValue() > 0.5f ? 0.0f : 1.0f);
    };
    addAndMakeVisible (powerButton_);

    // ---- preset dropdown + user-preset actions -----------------------------
    configureWhiteComboBox (presetBox_);
    presetBox_.onChange = [this]
    {
        const int id = presetBox_.getSelectedId();
        if (id >= 1 && id <= static_cast<int> (kPresets.size()))
            processor_.applyPreset (id - 1);
        else if (id >= kFirstUserPresetId)
        {
            const int userIndex = id - kFirstUserPresetId;
            if (userIndex >= 0 && userIndex < static_cast<int> (userPresetFiles_.size()))
                processor_.loadUserPreset (userPresetFiles_[static_cast<std::size_t> (userIndex)]);
        }
    };
    addAndMakeVisible (presetBox_);

    const auto configurePresetButton = [this] (juce::TextButton& button, const char* name, const char* tooltip)
    {
        button.setName (name);
        button.setTooltip (tooltip);
        button.setClickingTogglesState (false);
        button.setColour (juce::TextButton::buttonColourId, kButtonBackground);
        button.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        addAndMakeVisible (button);
    };
    configurePresetButton (savePresetButton_, bluecheese::gui::kSavePresetButtonName, "Save preset");
    configurePresetButton (deletePresetButton_, bluecheese::gui::kDeletePresetButtonName, "Delete preset");
    configurePresetButton (openFolderButton_, bluecheese::gui::kOpenFolderButtonName, "Open presets folder");

    savePresetButton_.onClick = [this] { showSavePresetDialog(); };
    deletePresetButton_.onClick = [this] { showDeletePresetConfirmation(); };
    openFolderButton_.onClick = [this] { processor_.ensureUserPresetsDirectory().revealToUser(); };

    rebuildPresetBox();

    // ---- oversampling segment ---------------------------------------------
    configureSmallLabel (oversamplingLabel_, juce::Justification::centredLeft);
    oversamplingLabel_.setFont (juce::Font (juce::FontOptions (9.0f).withStyle ("Bold")));
    addAndMakeVisible (oversamplingLabel_);

    sampleRateLabel_.setFont (juce::Font (juce::FontOptions (10.0f).withStyle ("Bold")));
    sampleRateLabel_.setColour (juce::Label::textColourId, kFaintText);
    sampleRateLabel_.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (sampleRateLabel_);

    for (std::size_t i = 0; i < kOversamplingFactors.size(); ++i)
    {
        auto& button = oversamplingButtons_[i];
        button.setButtonText (kOversamplingLabels[i]);
        button.setClickingTogglesState (true);
        button.setRadioGroupId (kOversamplingRadioGroupId);
        button.setColour (juce::TextButton::buttonColourId, kButtonBackground);
        button.setColour (juce::TextButton::buttonOnColourId, kAccentBlue);
        button.setColour (juce::TextButton::textColourOffId, kMutedText);
        button.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
        const int factor = kOversamplingFactors[i];
        button.onClick = [this, factor] { processor_.setOversamplingFactor (factor); };
        addAndMakeVisible (button);
    }

    // ---- modulation panel ---------------------------------------------------
    configureSmallLabel (modeLabel_, juce::Justification::centredLeft);
    addAndMakeVisible (modeLabel_);
    modeBox_.addItemList (kModeNames, 1);
    configureWhiteComboBox (modeBox_);
    addAndMakeVisible (modeBox_);

    const auto& init = kPresets[0];
    configureKnob (rateKnob_, kRate, init.rateHz, lookAndFeel_);
    configureKnob (depthKnob_, kDepth, init.depth, lookAndFeel_);
    configureKnob (mixKnob_, kMix, init.mix, lookAndFeel_);
    configureKnob (delayKnob_, kDelay, init.delayMs, lookAndFeel_);
    configureKnob (feedbackKnob_, kFeedback, init.feedback, lookAndFeel_);

    for (auto* label : { &rateLabel_, &depthLabel_, &mixLabel_, &delayLabel_, &feedbackLabel_ })
    {
        label->setFont (juce::Font (juce::FontOptions (12.0f).withStyle ("Bold")));
        label->setColour (juce::Label::textColourId, juce::Colours::white);
        label->setJustificationType (juce::Justification::centred);
        addAndMakeVisible (label);
    }
    addAndMakeVisible (rateKnob_);
    addAndMakeVisible (depthKnob_);
    addAndMakeVisible (mixKnob_);
    addAndMakeVisible (delayKnob_);
    addAndMakeVisible (feedbackKnob_);

    for (auto& valueLabel : knobValueLabels_)
    {
        valueLabel.setFont (juce::Font (juce::FontOptions (13.0f).withStyle ("Bold")));
        valueLabel.setColour (juce::Label::textColourId, kValueText);
        valueLabel.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (valueLabel);
    }

    rateKnob_.onValueChange = [this] { refreshKnobValues(); };
    depthKnob_.onValueChange = [this] { refreshKnobValues(); };
    mixKnob_.onValueChange = [this] { refreshKnobValues(); };
    delayKnob_.onValueChange = [this] { refreshKnobValues(); };
    feedbackKnob_.onValueChange = [this] { refreshKnobValues(); };

    // ---- waveform panel -----------------------------------------------------
    configureSmallLabel (waveformLabel_, juce::Justification::centredLeft);
    addAndMakeVisible (waveformLabel_);
    waveformBox_.addItemList (kWaveformNames, 1);
    configureWhiteComboBox (waveformBox_);
    addAndMakeVisible (waveformBox_);

    stereoToggle_.setClickingTogglesState (true);
    stereoToggle_.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (stereoToggle_);

    configureSmallLabel (widthLabel_, juce::Justification::centredLeft);
    addAndMakeVisible (widthLabel_);

    widthSlider_.setName (kWidth);
    widthSlider_.setLookAndFeel (&lookAndFeel_);
    widthSlider_.setSliderStyle (juce::Slider::LinearHorizontal);
    widthSlider_.setTextBoxStyle (juce::Slider::NoTextBox, true, 80, 20);
    widthSlider_.setDoubleClickReturnValue (true, init.width);
    widthSlider_.setPopupMenuEnabled (false);
    addAndMakeVisible (widthSlider_);

    for (auto& scaleLabel : widthScaleLabels_)
    {
        scaleLabel.setFont (juce::Font (juce::FontOptions (11.0f).withStyle ("Bold")));
        scaleLabel.setColour (juce::Label::textColourId, kFaintText);
        addAndMakeVisible (scaleLabel);
    }
    widthScaleLabels_[0].setJustificationType (juce::Justification::centredLeft);
    widthScaleLabels_[1].setJustificationType (juce::Justification::centred);
    widthScaleLabels_[2].setJustificationType (juce::Justification::centredRight);

    addAndMakeVisible (lfoPreview_);

    mainControls_ = { &modeBox_, &waveformBox_, &rateKnob_, &depthKnob_, &mixKnob_, &delayKnob_,
                      &feedbackKnob_, &widthSlider_, &stereoToggle_, &lfoPreview_,
                      &modeLabel_, &waveformLabel_, &widthLabel_,
                      &rateLabel_, &depthLabel_, &mixLabel_, &delayLabel_, &feedbackLabel_,
                      &knobValueLabels_[0], &knobValueLabels_[1], &knobValueLabels_[2],
                      &knobValueLabels_[3], &knobValueLabels_[4],
                      &widthScaleLabels_[0], &widthScaleLabels_[1], &widthScaleLabels_[2] };

    // ---- attachments ---------------------------------------------------------
    rateAttachment_ = std::make_unique<SliderAttachment> (apvts, kRate, rateKnob_);
    depthAttachment_ = std::make_unique<SliderAttachment> (apvts, kDepth, depthKnob_);
    mixAttachment_ = std::make_unique<SliderAttachment> (apvts, kMix, mixKnob_);
    delayAttachment_ = std::make_unique<SliderAttachment> (apvts, kDelay, delayKnob_);
    feedbackAttachment_ = std::make_unique<SliderAttachment> (apvts, kFeedback, feedbackKnob_);
    widthAttachment_ = std::make_unique<SliderAttachment> (apvts, kWidth, widthSlider_);
    stereoAttachment_ = std::make_unique<ButtonAttachment> (apvts, kStereo, stereoToggle_);
    modeAttachment_ = std::make_unique<ComboBoxAttachment> (apvts, kMode, modeBox_);
    waveformAttachment_ = std::make_unique<ComboBoxAttachment> (apvts, kWaveform, waveformBox_);

    refreshPresetDisplay();
    refreshOversamplingDisplay();
    refreshKnobValues();
    refreshDimming();

    startTimerHz (kUiRefreshRateHz);
}

UberModAudioProcessorEditor::~UberModAudioProcessorEditor()
{
    // fileChooser_ needs no cleanup here: ownership moved to the
    // launchAsync callback, which deletes the chooser after it fires
    // (see showSavePresetDialog()).
    stopTimer();
    setLookAndFeel (nullptr);
}

void UberModAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (kPluginBackground);

    // Header band.
    g.setColour (kHeaderBackground);
    g.fillRect (0, 0, kEditorWidth, kHeaderHeightPx);

    // Logo badge: transparent PNG (white cheese silhouette, tight-cropped),
    // drawn centred with its aspect ratio preserved inside the badge area.
    const auto badgeBounds = juce::Rectangle<float> (24.0f, 18.0f, 54.0f, 54.0f);
    const auto logo = juce::ImageCache::getFromMemory (BluecheeseAssets::logo_png,
                                                       static_cast<int> (BluecheeseAssets::logo_pngSize));
    if (logo.isValid())
    {
        // Aspect-preserving fit centred in the badge area.
        const float scale = std::min (badgeBounds.getWidth() / static_cast<float> (logo.getWidth()),
                                      badgeBounds.getHeight() / static_cast<float> (logo.getHeight()));
        const auto fitted = juce::Rectangle<float> (static_cast<float> (logo.getWidth()) * scale,
                                                    static_cast<float> (logo.getHeight()) * scale)
                                .withCentre (badgeBounds.getCentre());
        g.drawImage (logo, fitted);
    }
    else
    {
        g.setColour (kAccentBlue);
        g.fillRoundedRectangle (badgeBounds, 15.0f);
    }

    // Brand text.
    g.setColour (kAccentBlue);
    g.setFont (juce::Font (juce::FontOptions (10.0f).withStyle ("Bold")));
    g.drawText ("BLUECHEESE AUDIO", 92, 22, 220, 14, juce::Justification::topLeft, true);

    const auto nameFont = juce::Font (juce::FontOptions (27.0f).withStyle ("Black"));
    g.setFont (nameFont);
    g.setColour (juce::Colours::white);
    g.drawText ("UBERMOD", 92, 38, 220, 34, juce::Justification::topLeft, true);

    // Prototype .brand-name span: same size, regular weight, muted colour.
    g.setFont (juce::Font (juce::FontOptions (27.0f)));
    g.setColour (kMutedText);
    g.drawText ("VST3", 92 + static_cast<int> (juce::GlyphArrangement::getStringWidth (nameFont, "UBERMOD")) + 10, 38, 110, 34,
                juce::Justification::topLeft, true);

    // Panels.  While bypassed the whole main area (panels + titles included,
    // as in the prototype .main-wrap opacity) is dimmed towards the
    // background; the editor's components get the same alpha in refreshDimming().
    const bool bypassed = processor_.getIsBypassed();
    auto panelColour = kPanelBackground;
    auto titleColour = juce::Colours::white;
    if (bypassed)
    {
        panelColour = kPluginBackground.interpolatedWith (kPanelBackground, kDimmedAlpha);
        titleColour = kPluginBackground.interpolatedWith (juce::Colours::white, kDimmedAlpha);
    }

    g.setColour (panelColour);
    g.fillRoundedRectangle (20.0f, 110.0f, 603.0f, 486.0f, kPanelCornerRadiusPx);
    g.fillRoundedRectangle (643.0f, 110.0f, 397.0f, 362.0f, kPanelCornerRadiusPx);

    // Panel titles.
    g.setColour (titleColour);
    g.setFont (juce::Font (juce::FontOptions (12.0f).withStyle ("Bold")));
    g.drawText ("MODULATION", 42, 132, 220, 16, juce::Justification::topLeft, true);
    g.drawText ("WAVEFORM", 665, 132, 220, 16, juce::Justification::topLeft, true);

    // Oversampling segment container.
    g.setColour (kButtonBackground);
    g.fillRoundedRectangle (402.0f, 32.0f, 190.0f, 33.0f, 11.0f);
}

std::array<ParamSlider*, 5> UberModAudioProcessorEditor::knobsInOrder()
{
    // Single definition of the knob order (Rate, Depth, Mix, Delay,
    // Feedback), shared by the layout and the value-label refresh.
    return { &rateKnob_, &depthKnob_, &mixKnob_, &delayKnob_, &feedbackKnob_ };
}

std::array<juce::Label*, 5> UberModAudioProcessorEditor::knobLabelsInOrder()
{
    return { &rateLabel_, &depthLabel_, &mixLabel_, &delayLabel_, &feedbackLabel_ };
}

void UberModAudioProcessorEditor::resized()
{
    // Header: oversampling (402..592), preset (608..854), save/delete/folder
    // icon buttons (862..986), power (994..1036).
    oversamplingLabel_.setBounds (404, 12, 96, 14);
    sampleRateLabel_.setBounds (480, 12, 110, 14);

    int osX = 405;
    for (auto& button : oversamplingButtons_)
    {
        button.setBounds (osX, 35, 44, 27);
        osX += 46;
    }

    presetBox_.setBounds (608, 24, 246, 42);
    savePresetButton_.setBounds (862, 27, 36, 36);
    deletePresetButton_.setBounds (906, 27, 36, 36);
    openFolderButton_.setBounds (950, 27, 36, 36);
    powerButton_.setBounds (994, 24, 42, 42);

    // Modulation panel.  Prototype .knob-wrap stack: knob, label, value
    // (wrap width 104, pitch 114 = width + 10 gap).
    modeLabel_.setBounds (42, 166, 200, 14);
    modeBox_.setBounds (42, 188, 280, 42);

    const auto knobs = knobsInOrder();
    const auto labels = knobLabelsInOrder();
    const std::array<int, 5> knobX { 42, 156, 42, 156, 270 };
    const std::array<int, 5> knobY { 252, 252, 424, 424, 424 };

    for (std::size_t i = 0; i < knobs.size(); ++i)
    {
        knobs[i]->setBounds (knobX[i], knobY[i], kKnobWidthPx, kKnobHeightPx);
        labels[i]->setBounds (knobX[i], knobY[i] + kKnobLabelOffsetYPx, kKnobWidthPx, 16);
        knobValueLabels_[i].setBounds (knobX[i], knobY[i] + kKnobValueOffsetYPx, kKnobWidthPx, 18);
    }

    // Waveform panel.  The width slider's bounds include the head row
    // (label left, value pill right); the scale row is inset 14 px like
    // the prototype .slider-scale.
    waveformLabel_.setBounds (665, 166, 200, 14);
    waveformBox_.setBounds (665, 188, 300, 42);
    stereoToggle_.setBounds (665, 246, 200, 26);

    widthLabel_.setBounds (665, 290, 120, 26);
    widthSlider_.setBounds (665, 290, 353, 62);
    widthScaleLabels_[0].setBounds (679, 360, 30, 16);
    widthScaleLabels_[1].setBounds (816, 360, 50, 16);
    widthScaleLabels_[2].setBounds (974, 360, 30, 16);

    lfoPreview_.setBounds (665, 386, 353, 64);
}

void UberModAudioProcessorEditor::timerCallback()
{
    refreshPresetDisplay();
    refreshOversamplingDisplay();
    refreshKnobValues();
    refreshDimming();
}

void UberModAudioProcessorEditor::refreshPresetDisplay()
{
    const int index = processor_.getCurrentPresetIndex();
    const juce::String displayName = processor_.getCurrentPresetName()
        + (processor_.isPresetModified() ? " *" : juce::String());

    if (index != lastPresetIndexShown_ || displayName != lastPresetTextShown_)
    {
        // Factory presets select by ID; user presets (index -1) show their
        // name as custom ComboBox text.
        presetBox_.setSelectedId (index >= 0 ? index + 1 : 0, juce::dontSendNotification);
        presetBox_.setText (displayName, juce::dontSendNotification);
        lastPresetIndexShown_ = index;
        lastPresetTextShown_ = displayName;
    }

    deletePresetButton_.setEnabled (processor_.isUserPresetActive());
}

void UberModAudioProcessorEditor::rebuildPresetBox()
{
    using namespace bluecheese::param;

    userPresetFiles_ = processor_.getUserPresetFiles();

    presetBox_.clear (juce::dontSendNotification);
    for (std::size_t i = 0; i < kPresets.size(); ++i)
        presetBox_.addItem (kPresets[i].name, static_cast<int> (i) + 1);
    for (std::size_t i = 0; i < userPresetFiles_.size(); ++i)
        presetBox_.addItem (userPresetFiles_[i].getFileNameWithoutExtension(),
                            kFirstUserPresetId + static_cast<int> (i));

    lastPresetIndexShown_.reset();
    lastPresetTextShown_.clear();
    refreshPresetDisplay();
}

void UberModAudioProcessorEditor::showSavePresetDialog()
{
    // Ensure the folder exists so the dialog opens inside it even on the
    // very first save (a FileChooser given a nonexistent initial path may
    // otherwise start in an arbitrary directory).
    const auto directory = processor_.ensureUserPresetsDirectory();

    juce::String sanitisedName;
    for (const auto character : processor_.getCurrentPresetName())
    {
        if (character != '<' && character != '>' && character != ':' && character != '"'
            && character != '/' && character != '\\' && character != '|' && character != '?' && character != '*')
            sanitisedName += character;
    }
    if (sanitisedName.isEmpty())
        sanitisedName = "New Preset";

    const auto initialFile = directory.getChildFile (sanitisedName).withFileExtension ("xml");

    fileChooser_ = std::make_unique<juce::FileChooser> ("Save preset", initialFile, "*.xml");
    auto* chooser = fileChooser_.get();

    // The editor may be destroyed while the native dialog is open, so the
    // callback goes through a WeakReference.  Ownership of the chooser
    // transfers to the callback: release() below hands it over, and the
    // callback deletes it on the message thread after it has fired.
    // (JUCE requires the FileChooser to outlive the asynchronous operation;
    // deleting it here would leave the native dialog dangling.)
    juce::WeakReference<UberModAudioProcessorEditor> safeThis (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safeThis, chooserPtr = chooser] (const juce::FileChooser& callbackChooser)
                          {
                              const auto file = callbackChooser.getResult();

                              juce::MessageManager::callAsync ([chooserPtr] { delete chooserPtr; });

                              auto* self = safeThis.get();
                              if (self == nullptr || file == juce::File{})
                                  return;

                              if (self->processor_.saveCurrentStateAsUserPreset (file))
                                  self->rebuildPresetBox();
                              else
                                  juce::AlertWindow::showMessageBoxAsync (
                                      juce::AlertWindow::WarningIcon, "Save preset",
                                      "The preset could not be written to disk.", {}, self, nullptr);
                          });
    fileChooser_.release();
}

void UberModAudioProcessorEditor::showDeletePresetConfirmation()
{
    const auto file = processor_.getCurrentUserPresetFile();
    if (file == juce::File{})
        return;

    juce::WeakReference<UberModAudioProcessorEditor> safeThis (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::AlertWindow::QuestionIcon)
            .withTitle ("Delete preset")
            .withMessage ("Delete '" + file.getFileNameWithoutExtension() + "'? This cannot be undone.")
            .withButton ("Delete")
            .withButton ("Cancel")
            .withAssociatedComponent (this),
        [safeThis, file] (int result)
        {
            if (result != 1) // 1 = first button ("Delete"), 0 = cancel/dismissed
                return;

            if (auto* self = safeThis.get())
            {
                if (self->processor_.deleteUserPreset (file))
                    self->rebuildPresetBox();
            }
        });
}

void UberModAudioProcessorEditor::refreshOversamplingDisplay()
{
    const int factor = processor_.getOversamplingFactor();

    for (std::size_t i = 0; i < kOversamplingFactors.size(); ++i)
        oversamplingButtons_[i].setToggleState (kOversamplingFactors[i] == factor, juce::dontSendNotification);

    const double hostRate = processor_.getHostSampleRate();
    if (hostRate > 0.0)
    {
        const auto formatKhz = [] (double khz)
        {
            const double rounded = std::round (khz);
            return std::abs (khz - rounded) < 0.05 ? juce::String (static_cast<int> (rounded))
                                                   : juce::String (khz, 1);
        };

        sampleRateLabel_.setText (formatKhz (hostRate / 1000.0)
                                     + " → "
                                     + formatKhz (hostRate * factor / 1000.0) + " kHz",
                                 juce::dontSendNotification);
    }
}

void UberModAudioProcessorEditor::refreshKnobValues()
{
    const auto knobs = knobsInOrder();

    for (std::size_t i = 0; i < knobs.size(); ++i)
        knobValueLabels_[i].setText (bluecheese::gui::formatSliderValue (*knobs[i]), juce::dontSendNotification);
}

void UberModAudioProcessorEditor::refreshDimming()
{
    const bool bypassed = processor_.getIsBypassed();
    powerButton_.setToggleState (! bypassed, juce::dontSendNotification);

    const float mainAlpha = bypassed ? kDimmedAlpha : 1.0f;
    for (auto* control : mainControls_)
        control->setAlpha (mainAlpha);

    // The Delay and Feedback knobs only affect the delay-based modes.
    const auto mode = processor_.getMode();
    const bool delayActive = mode == bluecheese::dsp::EffectMode::chorus
                          || mode == bluecheese::dsp::EffectMode::flanger;
    const bool feedbackActive = delayActive || mode == bluecheese::dsp::EffectMode::phaser;

    const auto applyKnobState = [mainAlpha] (ParamSlider& knob, juce::Label& label,
                                             juce::Label& valueLabel, bool active)
    {
        knob.setEnabled (active);
        const float alpha = mainAlpha * (active ? 1.0f : kInactiveControlAlpha);
        knob.setAlpha (alpha);
        label.setAlpha (alpha);
        valueLabel.setAlpha (alpha);
    };

    const auto knobs = knobsInOrder(); // [3] = Delay, [4] = Feedback
    applyKnobState (*knobs[3], delayLabel_, knobValueLabels_[3], delayActive);
    applyKnobState (*knobs[4], feedbackLabel_, knobValueLabels_[4], feedbackActive);
}
