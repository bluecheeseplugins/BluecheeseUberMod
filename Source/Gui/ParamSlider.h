#pragma once

// ============================================================================
//  ParamSlider.h
//  juce::Slider with fine drag on Shift.  JUCE's built-in fine behaviour
//  lives on Ctrl/Cmd velocity mode, so Shift-fine is implemented explicitly
//  by switching the mouse-drag sensitivity while the mouse is down.
// ============================================================================

#include <JuceHeader.h>

class ParamSlider final : public juce::Slider
{
public:
    void mouseDown (const juce::MouseEvent& event) override
    {
        setFineMode (event.mods.isShiftDown());
        juce::Slider::mouseDown (event);
    }

    void mouseDrag (const juce::MouseEvent& event) override
    {
        setFineMode (event.mods.isShiftDown());
        juce::Slider::mouseDrag (event);
    }

private:
    static constexpr int kCoarseSensitivityPx = 150; // pixels for the full range
    static constexpr int kFineSensitivityPx = 1200;   // 8x slower while Shift is held

    void setFineMode (bool shouldBeFine)
    {
        if (shouldBeFine == fineMode_)
            return;

        fineMode_ = shouldBeFine;
        setMouseDragSensitivity (fineMode_ ? kFineSensitivityPx : kCoarseSensitivityPx);
    }

    bool fineMode_ = false;
};
