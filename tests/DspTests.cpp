// ============================================================================
//  DspTests.cpp
//  Host-free unit tests for the pure DSP layer (no JUCE required).
//  Build with BLUECHEESE_BUILD_TESTS=ON, run the BluecheeseDspTests binary
//  or `ctest`.  Exit code is non-zero if any check fails.
// ============================================================================

#include <cmath>
#include <complex>
#include <iostream>
#include <numbers>
#include <vector>

#include "Dsp/Engine.h"
#include "Dsp/FractionalDelay.h"
#include "Dsp/Lfo.h"
#include "Dsp/OnePole.h"
#include "Dsp/PhaserVoice.h"
#include "Dsp/Safety.h"
#include "Dsp/Smoother.h"

namespace
{
int failures = 0;
int checks = 0;

void check (bool condition, const char* label)
{
    ++checks;
    if (! condition)
    {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

bool approx (double actual, double expected, double tolerance) noexcept
{
    return std::abs (actual - expected) <= tolerance;
}

using namespace bluecheese::dsp;

void testSmoothers()
{
    const double fs = 1000.0;
    OnePoleSmoother smoother;
    smoother.prepare (0.05, fs); // tau = 50 samples
    smoother.snap (0.0f);
    float value = 0.0f;
    for (int i = 0; i < 50; ++i)
        value = smoother.next (1.0f);
    check (approx (value, 1.0 - std::exp (-1.0), 0.01), "OnePoleSmoother settling ~63% after tau");

    LogSmoother logSmoother { LogSmoother::Domain::log };
    logSmoother.prepare (0.05, fs);
    logSmoother.snap (0.1f);
    float previous = logSmoother.current();
    bool monotonic = true;
    for (int i = 0; i < 1000; ++i)
    {
        const float current = logSmoother.next (10.0f);
        monotonic = monotonic && current >= previous;
        previous = current;
    }
    check (monotonic && approx (previous, 10.0, 0.05), "LogSmoother monotonic approach in log domain");

    LogSmoother log1pSmoother { LogSmoother::Domain::log1p };
    log1pSmoother.prepare (0.02, fs);
    log1pSmoother.snap (0.0f);
    check (approx (log1pSmoother.next (0.0f), 0.0, 1.0e-6), "Log1p smoother represents 0 exactly");
}

void testPolyBlepWaveforms()
{
    const float dt = 0.01f;

    check (approx (shapeValueRaw (LfoWaveform::square, 0.0, 0, dt, 0), 0.0, 1.0e-4), "square midpoint at rising edge");
    check (approx (shapeValueRaw (LfoWaveform::square, 0.25, 0, dt, 0), 1.0, 1.0e-6), "square high plateau");
    check (approx (shapeValueRaw (LfoWaveform::square, 0.5, 0, dt, 0), 0.0, 1.0e-4), "square midpoint at falling edge");
    check (approx (shapeValueRaw (LfoWaveform::square, 0.75, 0, dt, 0), -1.0, 1.0e-6), "square low plateau");
    check (approx (shapeValueRaw (LfoWaveform::sawtooth, 0.0, 0, dt, 0), 0.0, 1.0e-4), "saw midpoint at wrap");
    check (approx (shapeValueRaw (LfoWaveform::sawtooth, 0.5, 0, dt, 0), 0.0, 1.0e-6), "saw zero crossing");

    // Degenerate increment (e.g. GUI preview before the first prepare):
    // PolyBLEP must not divide by zero, and the naive shape is returned.
    check (polyBlep (0.0f, 0.0f) == 0.0f
               && shapeValueRaw (LfoWaveform::square, 0.25, 0, 0.0f, 0) == 1.0f
               && shapeValueRaw (LfoWaveform::sawtooth, 0.25, 0, 0.0f, 0) == -0.5f,
           "PolyBLEP with dt=0 falls back to the naive shape");

    bool bounded = true;
    for (int i = 0; i <= 2000; ++i)
    {
        const double p = static_cast<double> (i) / 2000.0;
        for (const auto waveform : { LfoWaveform::square, LfoWaveform::sawtooth, LfoWaveform::sine, LfoWaveform::triangle })
        {
            const float v = shapeValueRaw (waveform, p, 0, dt, 0);
            bounded = bounded && std::isfinite (v) && std::abs (v) <= 1.0001f;
        }
    }
    check (bounded, "all LFO shapes bounded by [-1, 1]");
}

void testRandomLfo()
{
    bool deterministic = true;
    bool inRange = true;
    for (std::int64_t cycle = -10; cycle < 1000; ++cycle)
    {
        const float a = randomSegmentValue (cycle, 42);
        const float b = randomSegmentValue (cycle, 42);
        deterministic = deterministic && (a == b);
        inRange = inRange && a >= -1.0f && a < 1.0f;
    }
    check (deterministic, "random segment values deterministic");
    check (inRange, "random segment values in [-1, 1)");
}

void testKaiserKernelAccuracy()
{
    KaiserSincTable table;
    constexpr double fs = 48000.0;
    constexpr int baseDelay = 40;

    double worst15kDb = -1.0e9;
    double worst18kDb = -1.0e9;

    for (const int phase : { 0, 256, 512, 1024, 1536, 2047 })
    {
        const double frac = static_cast<double> (phase) / KaiserSincTable::kPhaseSteps;

        for (int fi = 0; fi < 200; ++fi)
        {
            const double frequency = 20.0 * std::pow (10.0, 3.0 * static_cast<double> (fi) / 199.0); // 20 Hz..20 kHz
            const double w = 2.0 * std::numbers::pi * frequency / fs;

            std::complex<double> response { 0.0, 0.0 };
            for (int tap = 0; tap < KaiserSincTable::kTapCount; ++tap)
            {
                const double k = static_cast<double> (tap - (KaiserSincTable::kRadius - 1));
                const double angle = -w * (baseDelay + k);
                response += static_cast<double> (table.weight (phase, tap))
                          * std::complex<double> (std::cos (angle), std::sin (angle));
            }

            const double idealAngle = -w * (baseDelay + frac);
            const std::complex<double> ideal (std::cos (idealAngle), std::sin (idealAngle));
            const double errorDb = 20.0 * std::log10 (std::max (std::abs (response - ideal), 1.0e-15));

            if (frequency <= 15000.0)
                worst15kDb = std::max (worst15kDb, errorDb);
            if (frequency <= 18000.0)
                worst18kDb = std::max (worst18kDb, errorDb);
        }
    }

    std::cout << "Kaiser kernel worst FRE: <=15 kHz " << worst15kDb << " dB, <=18 kHz " << worst18kDb << " dB\n";
    check (worst15kDb < -80.0, "Kaiser FRE <= -80 dB up to 15 kHz @48k");
    check (worst18kDb < -75.0, "Kaiser FRE <= -75 dB up to 18 kHz @48k");
}

void testFractionalDelayLine()
{
    KaiserSincTable table;
    FractionalDelayLine line;
    line.prepare (4096, table.data());

    for (int i = 0; i <= 200; ++i)
        line.pushSample (i == 100 ? 1.0f : 0.0f);

    float bestValue = -1.0f;
    float bestDelay = 0.0f;
    for (float delay = 98.0f; delay <= 104.0f; delay += 0.05f)
    {
        const float value = line.read (delay);
        if (value > bestValue)
        {
            bestValue = value;
            bestDelay = delay;
        }
    }

    // Impulse written at absolute index 100; writePos is 201 after the loop,
    // so the peak must appear at delay 101.
    check (approx (bestDelay, 101.0, 0.15), "fractional delay impulse peak position");
    check (bestValue > 0.99f, "fractional delay impulse peak near unity");
}

void testOnePoleComplementarity()
{
    OnePoleLowPass lowPass;
    OnePoleHighPass highPass;
    lowPass.prepare (150.0, 48000.0);
    highPass.prepare (150.0, 48000.0);

    bool complementary = true;
    for (int i = 0; i < 1000; ++i)
    {
        const float input = std::sin (static_cast<float> (i) * 0.01f);
        const float sum = lowPass.process (input) + highPass.process (input);
        complementary = complementary && approx (sum, input, 1.0e-5);
    }
    check (complementary, "LP + HP from same coefficient reconstruct the input");
}

void testPhaserMagnitude()
{
    PhaserVoice phaser;
    phaser.prepare (48000.0);

    constexpr double fs = 48000.0;
    constexpr double frequency = 1000.0;

    double inputEnergy = 0.0;
    double outputEnergy = 0.0;
    constexpr int total = 48000;

    for (int i = 0; i < total; ++i)
    {
        const float input = 0.5f * std::sin (static_cast<float> (2.0 * std::numbers::pi * frequency * i / fs));
        const float output = phaser.process (input, static_cast<float> (frequency), 0.0f, 0.1f);

        if (i >= total - 4800)
        {
            inputEnergy += static_cast<double> (input) * input;
            outputEnergy += static_cast<double> (output) * output;
        }
    }

    const double ratio = std::sqrt (outputEnergy / inputEnergy);
    check (approx (ratio, 1.0, 0.01), "phaser allpass magnitude is unity");
}

void testSafety()
{
    check (approx (softSafetyLoop (0.5f), 0.5f, 0.0), "loop safety identity below threshold");
    check (approx (softSafetyLoop (-0.8f), -0.8f, 0.0), "loop safety identity negative below threshold");
    const float bounded = softSafetyLoop (100.0f);
    check (bounded > 0.99f && bounded <= 1.0f, "loop safety bounded at 1.0");
    check (approx (softSafetyMaster (1.9f), 1.9f, 0.0), "master safety identity below threshold");
    check (sanitizeSample (std::numeric_limits<float>::quiet_NaN()) == 0.0f, "NaN sanitised to zero");
}

void testModDelayVoiceState()
{
    KaiserSincTable table;
    ModDelayVoice voice;
    voice.prepare (48000.0, table);

    float peak = 0.0f;
    for (int i = 0; i < 4800; ++i)
        peak = std::max (peak, std::abs (voice.process (0.0f, 480.0f, 0.0f, 0.5f)));
    check (std::isfinite (peak), "mod delay output finite while slewing");
    check (approx (voice.currentDelaySamples(), 480.0, 1.0), "mod delay slews to its target");

    voice.clear();
    check (approx (voice.currentDelaySamples(), 480.0, 0.01),
           "clear() preserves the delay trajectory (no slew-climb glide)");

    voice.snapDelaySamples (2.0f);
    check (approx (voice.currentDelaySamples(), kMinDelaySamples, 0.01),
           "snapDelaySamples clamps to the structural minimum");
}

void testPhaserSmoothing()
{
    PhaserVoice phaser;
    phaser.prepare (48000.0);

    const double w = std::tan (std::numbers::pi * 1000.0 / 48000.0);
    const double g = (1.0 - w) / (1.0 + w);

    const float first = phaser.process (1.0f, 1000.0f, 0.0f, 0.1f);
    check (approx (first, std::pow (g, 4.0), 1.0e-4),
           "phaser first sample uses the target coefficient (ready snap)");

    float output = 0.0f;
    for (int i = 0; i < 4800; ++i)
        output = phaser.process (1.0f, 1000.0f, 0.0f, 0.1f);
    check (approx (output, 1.0, 0.01), "phaser DC gain settles to unity");

    float maxStep = 0.0f;
    float previous = output;
    for (int i = 0; i < 480; ++i)
    {
        output = phaser.process (1.0f, 6000.0f, 0.0f, 0.1f);
        maxStep = std::max (maxStep, std::abs (output - previous));
        previous = output;
    }
    check (maxStep < 0.1f, "phaser frequency step is click-smoothed");
}

void testEngineChorusFloor()
{
    KaiserSincTable table;
    ModEngine engine;
    engine.prepare (48000.0, table);

    EngineTargets targets;
    targets.mode = EffectMode::chorus;
    targets.waveform = LfoWaveform::sine;
    targets.rateHz = 1.0f;
    targets.depth = 1.0f;
    targets.delayMs = 0.0f; // worst case: centre below the sweep
    targets.feedback = 0.0f;
    targets.width = 0.5f;
    targets.stereo = true;

    engine.snapToTargets (targets);
    engine.beginBlock (targets);

    long atFloor = 0;
    long total = 0;
    float minDelay = 1.0e9f;
    float maxDelay = 0.0f;

    for (int i = 0; i < 96000; ++i)
    {
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (0.0f, 0.0f, true, outL, outR);

        if (i > 12000)
        {
            const float delay = engine.getDelaySamplesL();
            ++total;
            if (delay <= kMinDelaySamples + 0.05f)
                ++atFloor;
            minDelay = std::min (minDelay, delay);
            maxDelay = std::max (maxDelay, delay);
        }
    }

    check (minDelay >= kMinDelaySamples - 0.1f, "chorus delay never below the structural minimum");
    check (total > 0 && static_cast<double> (atFloor) / static_cast<double> (total) < 0.05,
           "chorus sweep does not pin at the delay floor");
    check (maxDelay > 400.0f, "chorus sweep reaches its full excursion");
}

void testEngineDelayHistoryOnModeSwitch()
{
    KaiserSincTable table;
    ModEngine engine;
    engine.prepare (48000.0, table);

    EngineTargets targets;
    targets.mode = EffectMode::chorus;
    targets.waveform = LfoWaveform::sine;
    targets.rateHz = 0.8f;
    targets.depth = 0.45f;
    targets.delayMs = 5.0f;
    targets.feedback = 0.0f;
    targets.width = 0.5f;
    targets.stereo = true;

    engine.snapToTargets (targets);
    engine.beginBlock (targets);

    // Fill the chorus delay lines with a click train.
    for (int i = 0; i < 4800; ++i)
    {
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (i % 480 == 0 ? 1.0f : 0.0f, 0.0f, true, outL, outR);
    }

    // Switch to phaser; the delay voices go idle with clicks still inside.
    targets.mode = EffectMode::phaser;
    engine.beginBlock (targets);
    for (int i = 0; i < 4800; ++i)
    {
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (0.0f, 0.0f, true, outL, outR);
    }
    check (engine.getActiveMode() == EffectMode::phaser, "mode switch to phaser completed");

    // Switch back to chorus with silent input.  The swap clears the idle
    // delay lines and snaps the read position, so no stale click may echo
    // after the fade-in completes (checked past the 6 ms fade).
    targets.mode = EffectMode::chorus;
    engine.beginBlock (targets);

    float peak = 0.0f;
    for (int i = 0; i < 9600; ++i)
    {
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (0.0f, 0.0f, true, outL, outR);
        if (i >= 4800)
            peak = std::max (peak, std::max (std::abs (outL), std::abs (outR)));
    }
    check (peak < 1.0e-6f, "no stale delay-line echo after phaser->chorus switch");
}

void testEngineSmoke()
{
    KaiserSincTable table;
    ModEngine engine;
    engine.prepare (48000.0, table);

    EngineTargets targets;
    targets.mode = EffectMode::chorus;
    targets.waveform = LfoWaveform::sine;
    targets.rateHz = 0.8f;
    targets.depth = 0.45f;
    targets.delayMs = 5.0f;
    targets.feedback = 0.25f;
    targets.width = 0.5f;
    targets.stereo = true;

    engine.snapToTargets (targets);
    engine.beginBlock (targets);

    bool finite = true;
    float peak = 0.0f;
    for (int i = 0; i < 4800; ++i)
    {
        const float input = 0.5f * std::sin (static_cast<float> (i) * 0.05f);
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (input, input, true, outL, outR);
        finite = finite && std::isfinite (outL) && std::isfinite (outR);
        peak = std::max ({ peak, std::abs (outL), std::abs (outR) });
    }
    check (finite, "engine chorus output finite");
    check (peak < 2.0f, "engine chorus output bounded");

    // Mode switch through the fade state machine must stay finite.
    targets.mode = EffectMode::phaser;
    targets.waveform = LfoWaveform::triangle;
    engine.beginBlock (targets);
    for (int i = 0; i < 4800; ++i)
    {
        const float input = 0.5f * std::sin (static_cast<float> (i) * 0.05f);
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (input, input, true, outL, outR);
        finite = finite && std::isfinite (outL) && std::isfinite (outR);
    }
    check (finite, "engine phaser switch output finite");
    check (engine.getActiveMode() == EffectMode::phaser, "engine active mode follows the fade swap");

    // Extreme feedback must remain bounded (loop safety + gain ceilings).
    targets.mode = EffectMode::flanger;
    targets.feedback = 1.0f;
    engine.beginBlock (targets);
    bool bounded = true;
    for (int i = 0; i < 48000; ++i)
    {
        const float input = i < 4800 ? 0.9f : 0.0f;
        float outL = 0.0f, outR = 0.0f;
        engine.processSample (input, input, true, outL, outR);
        bounded = bounded && std::isfinite (outL) && std::abs (outL) < 5.0f;
    }
    check (bounded, "flanger feedback 100% remains bounded");
}
} // namespace

int main()
{
    testSmoothers();
    testPolyBlepWaveforms();
    testRandomLfo();
    testKaiserKernelAccuracy();
    testFractionalDelayLine();
    testOnePoleComplementarity();
    testPhaserMagnitude();
    testPhaserSmoothing();
    testModDelayVoiceState();
    testSafety();
    testEngineChorusFloor();
    testEngineDelayHistoryOnModeSwitch();
    testEngineSmoke();

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
