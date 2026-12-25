#pragma once

// ===========================================================================
//  KnobLookAndFeel.h
//  Prototype-faithful rendering: rotary knobs (270-degree arcs, inset
//  face, pointer bar), the linear width slider (value pill in the head
//  row, blue+scaled thumb while dragging), pill switch, rounded segment
//  buttons, dropdown popups with a white "current" item, and hand-drawn
//  button glyphs (no font dependency).
// ===========================================================================

#include <JuceHeader.h>

namespace bluecheese::gui
{

// Component names recognised by KnobLookAndFeel::drawButtonText.  The editor
// assigns these names when it creates the buttons; keeping them in one place
// means a typo fails to compile instead of silently losing its icon.
inline constexpr const char* kPowerButtonName = "power";
inline constexpr const char* kSavePresetButtonName = "savePreset";
inline constexpr const char* kDeletePresetButtonName = "deletePreset";
inline constexpr const char* kOpenFolderButtonName = "openFolder";

// Value text for the rotary knobs and the linear width pill.  Shared by the
// look-and-feel and the editor's knob value labels so both always agree.
// (Sliders are named after their parameter ID, see configureKnob().)
[[nodiscard]] juce::String formatSliderValue (const juce::Slider& slider);

} // namespace bluecheese::gui

class KnobLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    KnobLookAndFeel();

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider& slider) override;

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           const juce::Slider::SliderStyle style, juce::Slider& slider) override;

    // Prototype switch: pill track + sliding knob (Stereo toggle).
    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                           bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

    // Rounded segment/power buttons.
    void drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                               bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

    // Power/save/delete/folder glyphs drawn as paths for the buttons named
    // in bluecheese::gui above; everything else falls back to the standard
    // text rendering.
    void drawButtonText (juce::Graphics& g, juce::TextButton& button,
                         bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

    // Prototype dropdown list: blue highlight, white current item.
    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area,
                            bool isSeparator, bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                            const juce::String& text, const juce::String& shortcutKeyText,
                            const juce::Drawable* icon, const juce::Colour* textColour) override;

    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                    int& idealWidth, int& idealHeight) override;

    [[nodiscard]] juce::Font getPopupMenuFont() override;
};
