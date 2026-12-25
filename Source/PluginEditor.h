#pragma once

// ============================================================================
//  PluginEditor.h
//  Editor window following the supplied UI prototype (1060x616):
//    header   — logo badge, brand, oversampling segment, preset, power
//    left     — MODULATION panel: Mode dropdown, knobs Rate/Depth,
//               Mix/Delay/Feedback
//    right    — WAVEFORM panel: Waveform dropdown, Stereo switch,
//               Width slider with scale, live LFO preview
//  All controls are standard JUCE widgets bound via APVTS attachments;
//  custom drawing lives in KnobLookAndFeel and LfoPreview.
// ============================================================================

#include <JuceHeader.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include "Gui/KnobLookAndFeel.h"
#include "Gui/LfoPreview.h"
#include "Gui/ParamSlider.h"
#include "PluginProcessor.h"

class UberModAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                          private juce::Timer
{
public:
    explicit UberModAudioProcessorEditor (UberModAudioProcessor& processorToEdit);
    ~UberModAudioProcessorEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshPresetDisplay();
    void refreshOversamplingDisplay();
    void refreshKnobValues();
    void refreshDimming();
    void rebuildPresetBox();
    void showSavePresetDialog();
    void showDeletePresetConfirmation();
    [[nodiscard]] std::array<ParamSlider*, 5> knobsInOrder();
    [[nodiscard]] std::array<juce::Label*, 5> knobLabelsInOrder();

    UberModAudioProcessor& processor_;
    KnobLookAndFeel lookAndFeel_;

    // Header row.
    juce::TextButton powerButton_;
    juce::ComboBox presetBox_;
    juce::TextButton savePresetButton_, deletePresetButton_, openFolderButton_;
    std::vector<juce::File> userPresetFiles_;
    // Non-null only between creation and launchAsync(); ownership then
    // transfers to the async callback, which deletes the chooser.
    std::unique_ptr<juce::FileChooser> fileChooser_;
    juce::Label oversamplingLabel_ { {}, "OVERSAMPLING" };
    juce::Label sampleRateLabel_;
    std::array<juce::TextButton, 4> oversamplingButtons_;

    // Modulation panel.
    juce::Label modeLabel_ { {}, "MODE" };
    juce::ComboBox modeBox_;
    ParamSlider rateKnob_, depthKnob_, mixKnob_, delayKnob_, feedbackKnob_;
    juce::Label rateLabel_ { {}, "RATE" }, depthLabel_ { {}, "DEPTH" }, mixLabel_ { {}, "MIX" };
    juce::Label delayLabel_ { {}, "DELAY" }, feedbackLabel_ { {}, "FEEDBACK" };
    // Numeric values under the labels (prototype .knob-value), kept in sync
    // with the knobs by refreshKnobValues().
    std::array<juce::Label, 5> knobValueLabels_;

    // Waveform panel.
    juce::Label waveformLabel_ { {}, "WAVEFORM" };
    juce::ComboBox waveformBox_;
    juce::ToggleButton stereoToggle_ { "Stereo" };
    juce::Label widthLabel_ { {}, "WIDTH" };
    ParamSlider widthSlider_;
    std::array<juce::Label, 3> widthScaleLabels_ { juce::Label { {}, "0" },
                                                  juce::Label { {}, "50" },
                                                  juce::Label { {}, "100" } };

    LfoPreview lfoPreview_;

    // Controls dimmed to 38% while bypassed (prototype .main-wrap behaviour).
    std::vector<juce::Component*> mainControls_;

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboBoxAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    std::unique_ptr<SliderAttachment> rateAttachment_;
    std::unique_ptr<SliderAttachment> depthAttachment_;
    std::unique_ptr<SliderAttachment> mixAttachment_;
    std::unique_ptr<SliderAttachment> delayAttachment_;
    std::unique_ptr<SliderAttachment> feedbackAttachment_;
    std::unique_ptr<SliderAttachment> widthAttachment_;
    std::unique_ptr<ButtonAttachment> stereoAttachment_;
    std::unique_ptr<ComboBoxAttachment> modeAttachment_;
    std::unique_ptr<ComboBoxAttachment> waveformAttachment_;

    juce::String lastPresetTextShown_;
    std::optional<int> lastPresetIndexShown_;

    // JUCE 8 weak-reference support for the async file-dialog callbacks.
    JUCE_DECLARE_WEAK_REFERENCEABLE (UberModAudioProcessorEditor)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UberModAudioProcessorEditor)
};
