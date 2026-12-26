#include "KnobLookAndFeel.h"

#include "../Parameters.h"

#include <cmath>

namespace
{

// Theme palette (values taken from the UI prototype).
const juce::Colour kAccentBlue { 0xff0009e4 };        // prototype accent
const juce::Colour kArcBackground { 0xff3d3d47 };     // prototype --panel-3
const juce::Colour kKnobFace { 0xff35353f };          // prototype .knob-face
const juce::Colour kKnobFaceOutline { 0xff4a4a55 };
const juce::Colour kValueText { 0xffededf2 };         // prototype --value
const juce::Colour kPanel2 { 0xff2a2a30 };            // prototype --panel-2
const juce::Colour kComboBoxBackground { 0xff20252f };
const juce::Colour kComboBoxText { 0xffe8ecf3 };
const juce::Colour kComboBoxOutline { 0xff454e61 };
const juce::Colour kLabelText { 0xffc9d1de };
const juce::Colour kDisabledPointer { 0xff8a93a5 };
const juce::Colour kToggleOff { 0xff34343c };
const juce::Colour kHighlightBorder { 0x66ffffff };
const juce::Colour kDisabledIcon { 0xff77777f };
const juce::Colour kSeparatorColour { 0xff454552 };
const juce::Colour kPopupInactiveText { 0xff8a8a95 };
const juce::Colour kPopupTickedText { 0xff141416 };

// Rotary-knob geometry, as fractions of the knob radius (prototype SVG:
// viewBox 100, arc r=46, stroke 7, face inset 14, pointer bar radii 25..43).
constexpr float kArcRadiusRatio = 0.92f;
constexpr float kArcStrokeRatio = 0.14f;
constexpr float kFaceRadiusRatio = 0.72f;
constexpr float kFaceDragScale = 1.03f;
constexpr float kPointerInnerRatio = 0.50f;
constexpr float kPointerOuterRatio = 0.86f;
constexpr float kPointerWidthRatio = 0.10f;
constexpr double kArcStartDegrees = -135.0;
constexpr double kArcTravelDegrees = 270.0;
constexpr float kValueArcEpsilon = 0.001f;

// Linear-slider geometry (prototype .slider-head / .slider-track / .slider-thumb).
constexpr float kPillWidthPx = 52.0f;
constexpr float kPillHeightPx = 26.0f;
constexpr float kTrackHeightPx = 12.0f;
constexpr float kTrackCentreFromBottomPx = 14.0f;
constexpr float kThumbRadiusPx = 14.0f;
constexpr float kThumbRadiusActivePx = 15.7f; // thumb * 1.12 while dragging

// Toggle-switch geometry (prototype pill switch).
constexpr float kToggleTrackWidthPx = 46.0f;
constexpr float kToggleTrackHeightPx = 26.0f;
constexpr float kToggleKnobDiameterPx = 20.0f;
constexpr float kToggleKnobInsetPx = 3.0f;
constexpr float kToggleTextGapPx = 10.0f;

constexpr float kButtonCornerRadiusPx = 10.0f;
constexpr int kPopupItemHeightPx = 38; // prototype li: 10 px padding around ~18 px text
constexpr int kPopupTextPaddingPx = 28;
constexpr int kSeparatorIdealWidthPx = 100;

[[nodiscard]] juce::Font boldFont (float sizePx)
{
    return juce::Font (juce::FontOptions (sizePx).withStyle ("Bold"));
}

} // namespace

KnobLookAndFeel::KnobLookAndFeel()
{
    setColour (juce::Slider::backgroundColourId, kArcBackground);
    setColour (juce::Slider::thumbColourId, kAccentBlue);
    setColour (juce::Slider::textBoxTextColourId, kValueText);
    setColour (juce::ComboBox::backgroundColourId, kComboBoxBackground);
    setColour (juce::ComboBox::textColourId, kComboBoxText);
    setColour (juce::ComboBox::outlineColourId, kComboBoxOutline);
    setColour (juce::PopupMenu::backgroundColourId, kPanel2);
    setColour (juce::PopupMenu::textColourId, juce::Colours::white);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, kAccentBlue);
    setColour (juce::Label::textColourId, kLabelText);
}

namespace bluecheese::gui
{

juce::String formatSliderValue (const juce::Slider& slider)
{
    const double value = slider.getValue();
    const juce::String& name = slider.getName();

    if (name == bluecheese::param::kRate)
        return juce::String (value, 2) + " Hz";
    if (name == bluecheese::param::kDelay)
        return juce::String (value, 1) + " ms";

    return juce::String (static_cast<int> (std::round (value * 100.0))) + "%";
}

} // namespace bluecheese::gui

void KnobLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float /*minSliderPos*/, float /*maxSliderPos*/,
                                        juce::Slider& slider)
{
    // Geometry follows the prototype SVG (viewBox 100, arc r=46, stroke 7,
    // face inset 14, pointer bar radii 25..43) scaled to this knob.
    const auto bounds = juce::Rectangle<float> (static_cast<float> (x), static_cast<float> (y),
                                                static_cast<float> (width), static_cast<float> (height));
    const float diameter = std::min (bounds.getWidth(), bounds.getHeight());
    const auto knobBounds = bounds.withSizeKeepingCentre (diameter, diameter);
    const auto centre = knobBounds.getCentre();
    const float radius = diameter * 0.5f;
    const float arcRadius = radius * kArcRadiusRatio;
    const auto arcBounds = juce::Rectangle<float> (centre.x - arcRadius, centre.y - arcRadius,
                                                  arcRadius * 2.0f, arcRadius * 2.0f);
    const juce::PathStrokeType stroke (radius * kArcStrokeRatio, juce::PathStrokeType::curved,
                                       juce::PathStrokeType::rounded);

    const float startAngle = static_cast<float> (juce::degreesToRadians (kArcStartDegrees));
    const float endAngle = static_cast<float> (juce::degreesToRadians (kArcStartDegrees + kArcTravelDegrees));
    const float valueAngle = static_cast<float> (juce::degreesToRadians (kArcStartDegrees + kArcTravelDegrees * static_cast<double> (sliderPos)));

    // Background arc (270 degrees of travel, gap at the bottom).
    {
        juce::Path arc;
        arc.addArc (arcBounds.getX(), arcBounds.getY(), arcBounds.getWidth(), arcBounds.getHeight(),
                    startAngle, endAngle, true);
        g.setColour (kArcBackground);
        g.strokePath (arc, stroke);
    }

    // Value arc.
    if (sliderPos > kValueArcEpsilon)
    {
        juce::Path arc;
        arc.addArc (arcBounds.getX(), arcBounds.getY(), arcBounds.getWidth(), arcBounds.getHeight(),
                    startAngle, valueAngle, true);
        g.setColour (kAccentBlue);
        g.strokePath (arc, stroke);
    }

    // Knob face (inset from the knob edge; scales 1.03 while dragging,
    // matching the prototype .knob.dragging rule).
    {
        float faceRadius = radius * kFaceRadiusRatio;
        if (slider.isMouseButtonDown())
            faceRadius *= kFaceDragScale;

        const auto faceBounds = juce::Rectangle<float> (centre.x - faceRadius, centre.y - faceRadius,
                                                        faceRadius * 2.0f, faceRadius * 2.0f);
        g.setColour (kKnobFace);
        g.fillEllipse (faceBounds);
        g.setColour (kKnobFaceOutline);
        g.drawEllipse (faceBounds, 1.0f);
    }

    // Pointer bar (prototype .knob-pointer: from mid-face to the arc ring).
    {
        const float inner = radius * kPointerInnerRatio;
        const float outer = radius * kPointerOuterRatio;
        const float cosA = static_cast<float> (std::cos (valueAngle));
        const float sinA = static_cast<float> (std::sin (valueAngle));
        g.setColour (slider.isEnabled() ? juce::Colours::white : kDisabledPointer);
        g.drawLine (centre.x + cosA * inner, centre.y + sinA * inner,
                    centre.x + cosA * outer, centre.y + sinA * outer, radius * kPointerWidthRatio);
    }
}

void KnobLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float /*minSliderPos*/, float /*maxSliderPos*/,
                                        const juce::Slider::SliderStyle /*style*/, juce::Slider& slider)
{
    // Prototype layout: value pill in the head row (top-right, .slider-head),
    // track and thumb in the lower part of the component.
    const float trackWidth = static_cast<float> (width) - kPillWidthPx;
    const float trackHeight = kTrackHeightPx;
    const float trackX = static_cast<float> (x);
    const float centreY = static_cast<float> (y) + static_cast<float> (height) - kTrackCentreFromBottomPx;
    const float filledWidth = trackWidth * sliderPos;

    // Value pill (.slider-value on --panel-2).
    const auto pill = juce::Rectangle<float> (trackX + trackWidth, static_cast<float> (y), kPillWidthPx, kPillHeightPx);
    g.setColour (kPanel2);
    g.fillRoundedRectangle (pill, kPillHeightPx * 0.5f);
    g.setColour (kValueText);
    g.setFont (boldFont (13.0f));
    g.drawText (bluecheese::gui::formatSliderValue (slider), pill, juce::Justification::centred, true);

    // Track + fill.
    g.setColour (kArcBackground);
    g.fillRoundedRectangle (trackX, centreY - trackHeight * 0.5f, trackWidth, trackHeight, trackHeight * 0.5f);
    g.setColour (kAccentBlue);
    if (filledWidth > 0.0f)
        g.fillRoundedRectangle (trackX, centreY - trackHeight * 0.5f, filledWidth, trackHeight, trackHeight * 0.5f);

    // Thumb: white 28 px; blue and scaled 1.12 while dragging (.slider-thumb:active).
    const bool isDown = slider.isMouseButtonDown();
    const float thumbRadius = isDown ? kThumbRadiusActivePx : kThumbRadiusPx;
    const float thumbX = trackX + filledWidth;
    g.setColour (isDown ? kAccentBlue : juce::Colours::white);
    g.fillEllipse (thumbX - thumbRadius, centreY - thumbRadius, thumbRadius * 2.0f, thumbRadius * 2.0f);
}

void KnobLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                                        bool /*shouldDrawButtonAsHighlighted*/, bool /*shouldDrawButtonAsDown*/)
{
    const auto bounds = button.getLocalBounds().toFloat();
    const float trackWidth = kToggleTrackWidthPx;
    const float trackHeight = kToggleTrackHeightPx;
    const float trackY = (bounds.getHeight() - trackHeight) * 0.5f;
    const bool isOn = button.getToggleState();

    g.setColour (isOn ? kAccentBlue : kToggleOff);
    g.fillRoundedRectangle (0.0f, trackY, trackWidth, trackHeight, trackHeight * 0.5f);

    const float knobDiameter = kToggleKnobDiameterPx;
    const float knobX = isOn ? trackWidth - knobDiameter - kToggleKnobInsetPx : kToggleKnobInsetPx;
    const float knobY = trackY + (trackHeight - knobDiameter) * 0.5f;
    g.setColour (juce::Colours::white);
    g.fillEllipse (knobX, knobY, knobDiameter, knobDiameter);

    g.setColour (juce::Colours::white);
    g.setFont (boldFont (13.0f));
    g.drawText (button.getButtonText(),
                juce::Rectangle<float> (trackWidth + kToggleTextGapPx, 0.0f, bounds.getWidth() - trackWidth - kToggleTextGapPx, bounds.getHeight()),
                juce::Justification::centredLeft, true);
}

void KnobLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                                            bool shouldDrawButtonAsHighlighted, bool /*shouldDrawButtonAsDown*/)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (backgroundColour);
    g.fillRoundedRectangle (bounds, kButtonCornerRadiusPx);

    if (shouldDrawButtonAsHighlighted)
    {
        g.setColour (kHighlightBorder);
        g.drawRoundedRectangle (bounds, kButtonCornerRadiusPx, 1.0f);
    }
}

void KnobLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button,
                                      bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const juce::String& name = button.getName();
    const auto area = button.getLocalBounds().toFloat();
    const auto centre = area.getCentre();

    // Power glyph as a path (arc with a gap at the top + stem), so it does
    // not depend on any font containing U+23FB.
    if (name == bluecheese::gui::kPowerButtonName)
    {
        const float radius = std::min (area.getWidth(), area.getHeight()) * 0.30f;

        g.setColour (juce::Colours::white);
        juce::Path arc;
        arc.addArc (centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f,
                    static_cast<float> (juce::degreesToRadians (-55.0)), static_cast<float> (juce::degreesToRadians (235.0)), true);
        g.strokePath (arc, juce::PathStrokeType (2.2f));
        g.drawLine (centre.x, centre.y - radius * 1.25f, centre.x, centre.y - radius * 0.1f, 2.2f);
        return;
    }

    // Preset-action icons (floppy / trash / folder), drawn as strokes.
    if (name == bluecheese::gui::kSavePresetButtonName
        || name == bluecheese::gui::kDeletePresetButtonName
        || name == bluecheese::gui::kOpenFolderButtonName)
    {
        const float size = std::min (area.getWidth(), area.getHeight()) * 0.58f;
        const float cx = centre.x, cy = centre.y;
        g.setColour (button.isEnabled() ? juce::Colours::white : kDisabledIcon);

        if (name == bluecheese::gui::kSavePresetButtonName)
        {
            juce::Path body;
            body.addRoundedRectangle (cx - size * 0.5f, cy - size * 0.5f, size, size, 2.5f);
            g.strokePath (body, juce::PathStrokeType (1.8f));
            g.drawRect (juce::Rectangle<float> (cx - size * 0.27f, cy - size * 0.5f, size * 0.54f, size * 0.40f), 1.8f);
            g.drawLine (cx - size * 0.30f, cy + size * 0.24f, cx + size * 0.30f, cy + size * 0.24f, 1.8f);
        }
        else if (name == bluecheese::gui::kDeletePresetButtonName)
        {
            const float lidY = cy - size * 0.30f;
            g.drawLine (cx - size * 0.46f, lidY, cx + size * 0.46f, lidY, 1.8f);
            g.drawRect (juce::Rectangle<float> (cx - size * 0.16f, lidY - size * 0.20f, size * 0.32f, size * 0.16f), 1.8f);

            juce::Path body;
            body.addRoundedRectangle (cx - size * 0.36f, lidY + size * 0.10f, size * 0.72f, size * 0.66f, 2.5f);
            g.strokePath (body, juce::PathStrokeType (1.8f));
            g.drawLine (cx - size * 0.13f, lidY + size * 0.24f, cx - size * 0.13f, lidY + size * 0.62f, 1.8f);
            g.drawLine (cx + size * 0.13f, lidY + size * 0.24f, cx + size * 0.13f, lidY + size * 0.62f, 1.8f);
        }
        else // openFolder
        {
            juce::Path folder;
            folder.startNewSubPath (cx - size * 0.5f, cy + size * 0.38f);
            folder.lineTo (cx - size * 0.5f, cy - size * 0.12f);
            folder.lineTo (cx - size * 0.16f, cy - size * 0.12f);
            folder.lineTo (cx - size * 0.02f, cy - size * 0.36f);
            folder.lineTo (cx + size * 0.5f, cy - size * 0.36f);
            folder.lineTo (cx + size * 0.5f, cy + size * 0.38f);
            folder.closeSubPath();
            g.strokePath (folder, juce::PathStrokeType (1.8f));
        }

        return;
    }

    LookAndFeel_V4::drawButtonText (g, button, shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);
}

void KnobLookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area,
                                         bool isSeparator, bool isActive, bool isHighlighted, bool isTicked,
                                         bool /*hasSubMenu*/, const juce::String& text,
                                         const juce::String& /*shortcutKeyText*/,
                                         const juce::Drawable* /*icon*/, const juce::Colour* /*textColour*/)
{
    if (isSeparator)
    {
        g.setColour (kSeparatorColour);
        g.fillRect (area.withHeight (1).withY (area.getCentreY() - 1));
        return;
    }

    // Prototype list: blue hover, white background for the current item.
    juce::Colour background = juce::Colours::transparentBlack;
    juce::Colour foreground = isActive ? juce::Colours::white : kPopupInactiveText;

    if (isHighlighted)
    {
        background = kAccentBlue;
        foreground = juce::Colours::white;
    }
    else if (isTicked)
    {
        background = juce::Colours::white;
        foreground = kPopupTickedText;
    }

    if (background.getAlpha() > 0)
    {
        g.setColour (background);
        g.fillRoundedRectangle (area.reduced (4, 2).toFloat(), 8.0f);
    }

    g.setColour (foreground);
    g.setFont (getPopupMenuFont());
    g.drawText (text, area.reduced (12, 0), juce::Justification::centredLeft, true);
}

void KnobLookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator,
                                                  int standardMenuItemHeight,
                                                  int& idealWidth, int& idealHeight)
{
    if (isSeparator)
    {
        idealWidth = kSeparatorIdealWidthPx;
        idealHeight = standardMenuItemHeight;
        return;
    }

    idealWidth = static_cast<int> (juce::GlyphArrangement::getStringWidth (getPopupMenuFont(), text)) + kPopupTextPaddingPx;
    idealHeight = kPopupItemHeightPx;
}

juce::Font KnobLookAndFeel::getPopupMenuFont()
{
    return boldFont (14.0f);
}
