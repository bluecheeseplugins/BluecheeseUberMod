#include "LfoPreview.h"

#include "../PluginProcessor.h"
#include "../Dsp/Lfo.h"

#include <algorithm>
#include <cmath>

namespace
{
using namespace bluecheese::dsp;

constexpr int kPreviewRefreshHz = 30;

const juce::Colour kPreviewBackground { 0xff0b0b0d }; // prototype .lfo-canvas background
const juce::Colour kCentreLineColour { 0xff23232a };
const juce::Colour kVoiceRightColour { 0xff8a93a5 };
const juce::Colour kVoiceLeftColour { 0xff6f86ff };
const juce::Colour kMarkerLeftColour { 0xffdfe6f2 };

void drawVoiceCurve (juce::Graphics& g, const juce::Rectangle<float>& area,
                     LfoWaveform waveform, std::int64_t cycle, float dt, std::uint64_t seed,
                     juce::Colour colour, bool dashed)
{
    if (area.getWidth() <= 2.0f || area.getHeight() <= 2.0f)
        return;

    juce::Path path;
    const int steps = static_cast<int> (area.getWidth());
    const float centreY = area.getCentreY();
    const float amplitude = area.getHeight() * 0.38f;

    for (int i = 0; i <= steps; ++i)
    {
        const float phase = static_cast<float> (i) / static_cast<float> (steps);
        const float value = shapeValueRaw (waveform, phase, cycle, dt, seed);
        const float px = area.getX() + phase * area.getWidth();
        const float py = centreY - value * amplitude;

        if (i == 0)
            path.startNewSubPath (px, py);
        else
            path.lineTo (px, py);
    }

    g.setColour (colour);
    if (dashed)
    {
        const float dashLengths[] = { 5.0f, 4.0f };
        juce::Path dashedPath;
        juce::PathStrokeType (1.6f).createDashedStroke (dashedPath, path, dashLengths, 2);
        g.fillPath (dashedPath);
    }
    else
    {
        g.strokePath (path, juce::PathStrokeType (1.8f));
    }
}
} // namespace

LfoPreview::LfoPreview (UberModAudioProcessor& processorToUse)
    : processor_ (processorToUse)
{
    startTimerHz (kPreviewRefreshHz);
}

LfoPreview::~LfoPreview()
{
    stopTimer();
}

void LfoPreview::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour (kPreviewBackground);
    g.fillRoundedRectangle (bounds, 16.0f);

    const auto plotArea = bounds.reduced (12.0f, 8.0f);

    // Centre line.
    g.setColour (kCentreLineColour);
    g.drawHorizontalLine (static_cast<int> (plotArea.getCentreY()),
                          plotArea.getX(), plotArea.getRight());

    const auto waveform = processor_.getWaveform();

    const double internalRate = processor_.getInternalSampleRate();
    const float dt = internalRate > 0.0
                         ? static_cast<float> (processor_.getPublishedRateHz() / internalRate)
                         : 0.0f;

    drawVoiceCurve (g, plotArea, waveform, processor_.getPublishedCycleR(), dt,
                    bluecheese::dsp::kLfoSeedRight, kVoiceRightColour, true);
    drawVoiceCurve (g, plotArea, waveform, processor_.getPublishedCycleL(), dt,
                    bluecheese::dsp::kLfoSeedLeft, kVoiceLeftColour, false);

    // Current-phase markers.
    const auto marker = [&] (float fraction, juce::Colour colour)
    {
        const float px = plotArea.getX() + std::clamp (fraction, 0.0f, 1.0f) * plotArea.getWidth();
        g.setColour (colour);
        g.drawVerticalLine (static_cast<int> (px), plotArea.getY(), plotArea.getBottom());
        g.fillEllipse (px - 3.0f, plotArea.getCentreY() - 3.0f, 6.0f, 6.0f);
    };
    marker (processor_.getPublishedPhaseFractionR(), kVoiceRightColour);
    marker (processor_.getPublishedPhaseFractionL(), kMarkerLeftColour);
}
