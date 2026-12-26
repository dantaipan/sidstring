#pragma once

#include "C64Link.h"

#include "sstr/GuitarVoicer.h"
#include "sstr/PitchTracker.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <array>

/// SIDstring: a guitar on the input plays the SID chips in a C64 Ultimate (see C64Link).
/// The input is metered and passed through (the "dry" level), and the C64U's network audio
/// stream can be mixed in. The guitar synth: the pitch tracker (dsp/) hears each pick, the voicer
/// turns it into a note plus pitch bend, and C64Link's engine plays it on the SIDs.
class SidStringProcessor : public juce::AudioProcessor
{
public:
    SidStringProcessor();
    ~SidStringProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState apvts;
    C64Link& link() { return *controller; }
    bool isStandalone() const { return wrapperType == wrapperType_Standalone; }

    /// The guitar input's level, for the meter (dBFS; peak holds until read).
    struct Meter { float peakDb = -100.0f, rmsDb = -100.0f; bool clipped = false; };
    Meter takeMeter();
    /// What SIDstring sends out (dry guitar + the C64U's stream), for the output meter.
    Meter takeOutputMeter();
    /// What the tracker hears now (Hz, 0 = no pitch) and the note the SID plays (-1 = none).
    struct Heard { float hz = 0.0f; int sidNote = -1; };
    Heard heard() const { return { heardHz.load(), sidNote.load() }; }
    /// How many notes the guitar synth has started (tests).
    int notesPlayed() const { return notesStarted.load (std::memory_order_relaxed); }
    /// The input the guitar is taken from now (0 = Input 1, 1 = Input 2): the choice, or what Auto picked.
    int hearingInput() const { return hearing.load (std::memory_order_relaxed); }
    /// A test WAV plays instead of the input (SIDSTRING_INPUT_WAV): "" = the real input.
    const juce::String& testInputName() const { return testInputFile; }

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

private:
    static LinkSettings withEnvOverrides (LinkSettings);
    static bool envOverridesActive();
    void loadTestInput (double sampleRate);
    void runSynth (const float* in, int n);
    int autoInput (const juce::AudioBuffer<float>&, int n);
    void renderStream (juce::AudioBuffer<float>&, int n);
    void send (const sstr::NoteEvent&);

    LinkSettings stateSettings;
    std::unique_ptr<C64Link> controller;
    std::atomic<float>* dryParam = nullptr;
    std::atomic<float>* inputParam = nullptr;
    std::atomic<float>* synthParam = nullptr;
    std::atomic<float>* soundParam = nullptr;
    std::atomic<float>* voicesParam = nullptr;
    std::atomic<float>* playOnParam = nullptr;
    std::atomic<float>* octaveParam = nullptr;
    std::atomic<float>* dynamicsParam = nullptr;
    std::atomic<float>* sensitivityParam = nullptr;
    std::atomic<float>* humParam = nullptr;
    std::atomic<float>* c64AudioParam = nullptr;
    std::atomic<float>* fadeParam = nullptr;
    juce::AudioBuffer<float> streamBuffer;   // the C64U's stream before it is mixed in (Mono)

    std::unique_ptr<sstr::PitchTracker> tracker;   // made in prepareToPlay (the rate)
    sstr::GuitarVoicer voicer { 12.0 };            // C64Link's engine bends ±12 semitones
    bool synthWasOn = false, trackerActive = false;
    int appliedSensitivity = -1, appliedHum = -1;
    int firstChannel = 0;   // Play on SID 2: 1 (send() adds it to the voicer's channel)
    // Auto input (audio thread): each input's power, measured only while the SID is quiet
    std::array<double, 2> autoPower {};
    int autoChoice = 0;
    double quietSamples = 1e12;
    std::atomic<int> hearing { 0 }, notesStarted { 0 };
    std::atomic<float> heardHz { 0.0f };
    std::atomic<int> sidNote { -1 };

    std::atomic<float> peak { 0.0f }, rmsSum { 0.0f };
    std::atomic<int> rmsCount { 0 };
    std::atomic<bool> clip { false };
    std::atomic<float> outPeak { 0.0f }, outSum { 0.0f };
    std::atomic<int> outCount { 0 };
    std::atomic<bool> outClip { false };

    juce::String testInputFile;
    juce::AudioBuffer<float> testInput;   // mono, at the host rate
    int testPos = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SidStringProcessor)
};
