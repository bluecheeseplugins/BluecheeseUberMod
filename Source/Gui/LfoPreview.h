#pragma once

// ============================================================================
//  LfoPreview.h
//  Live drawing of the LFO waveform (voice L solid, voice R dashed),
//  driven by the phase atomics published from the audio thread.
// ============================================================================

#include <JuceHeader.h>

class UberModAudioProcessor;

class LfoPreview final : public juce::Component,
                         private juce::Timer
{
public:
    explicit LfoPreview (UberModAudioProcessor& processorToUse);
    ~LfoPreview() override;

    void paint (juce::Graphics& g) override;

private:
    void timerCallback() override { repaint(); }

    UberModAudioProcessor& processor_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LfoPreview)
};
