#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Sounds.h"

juce::AudioProcessorValueTreeState::ParameterLayout SidStringProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "dry", 1 }, "Dry Guitar", 0, 100, 100,
                                                           juce::AudioParameterIntAttributes().withLabel ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "input", 1 }, "Guitar Input",
                                                              juce::StringArray { "Auto", "Input 1", "Input 2" }, 0));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "synth", 1 }, "Play the C64", true));
    juce::StringArray soundNames, modeLabels;
    for (auto& n : sounds::names()) soundNames.add (n);
    for (auto& n : sounds::voiceModeLabels()) modeLabels.add (n);
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "sound", 1 }, "Sound", soundNames, 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "voices", 1 }, "Voices", modeLabels, 0));
    // which SID chip plays the notes: one (two 6581s sound different, most in their filters, so
    // alternating picks went light, dark, light: NOTES.md "Play on"), or each pick on the next.
    // Mono always plays on one (SID 1 with Both).
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "playon", 1 }, "Play On",
                                                              juce::StringArray { "SID 1", "SID 2", "Both" }, 0));
    layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "octave", 1 }, "Octave", -2, 2, 0));
    layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "dynamics", 1 }, "Dynamics", 0, 100, 60,
                                                           juce::AudioParameterIntAttributes().withLabel ("%")));
    // how a held note fades: the sound's own decay, or with the string as well (the guitar's
    // level caps the SID's sustain: GuitarVoicer::setFollowLevel, SoftDecay::follow)
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "fade", 1 }, "Fade",
                                                              juce::StringArray { "Sound", "With the string" }, 0));
    // sstr::Sensitivity order
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "sensitivity", 1 }, "Pick Sensitivity",
                                                              juce::StringArray { "Low", "Normal", "High" }, 1));
    // mains buzz the pick detection ignores (sstr::Mains: Off, 50, 60)
    // the C64U's stream in the output: Mono by default. Each pick goes to the next SID (the
    // voicer's rotation) and the C64U pans its sockets left and right, so in stereo single
    // notes bounce from side to side.
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "c64audio", 1 }, "C64 Audio",
                                                              juce::StringArray { "Mono", "Stereo" }, 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "hum", 1 }, "Hum Filter",
                                                              juce::StringArray { "Off", "50 Hz", "60 Hz" }, 0));
    return layout;
}

SidStringProcessor::SidStringProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Guitar", juce::AudioChannelSet::mono(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    dryParam = apvts.getRawParameterValue ("dry");
    inputParam = apvts.getRawParameterValue ("input");
    synthParam = apvts.getRawParameterValue ("synth");
    soundParam = apvts.getRawParameterValue ("sound");
    voicesParam = apvts.getRawParameterValue ("voices");
    playOnParam = apvts.getRawParameterValue ("playon");
    octaveParam = apvts.getRawParameterValue ("octave");
    dynamicsParam = apvts.getRawParameterValue ("dynamics");
    sensitivityParam = apvts.getRawParameterValue ("sensitivity");
    humParam = apvts.getRawParameterValue ("hum");
    c64AudioParam = apvts.getRawParameterValue ("c64audio");
    fadeParam = apvts.getRawParameterValue ("fade");
    testInputFile = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_INPUT_WAV", {});
    controller = std::make_unique<C64Link> (sounds::presets());
    controller->setSettings (withEnvOverrides ({}));
}

SidStringProcessor::~SidStringProcessor()
{
    controller.reset();   // silences and releases the C64U
}

/// Development / test hooks: SIDSTRING_HOST, SIDSTRING_TRANSPORT, SIDSTRING_HEAR_C64 override the
/// saved settings, and SIDSTRING_INPUT_WAV plays a WAV (looped) instead of the input.
LinkSettings SidStringProcessor::withEnvOverrides (LinkSettings s)
{
    auto env = [] (const char* name) { return juce::SystemStats::getEnvironmentVariable (name, {}); };
    if (auto v = env ("SIDSTRING_HOST"); v.isNotEmpty()) s.host = v;
    if (auto v = env ("SIDSTRING_TRANSPORT"); v.isNotEmpty()) s.transport = v;
    if (auto v = env ("SIDSTRING_HEAR_C64"); v.isNotEmpty()) s.hearC64 = v == "1";
    return s;
}

bool SidStringProcessor::envOverridesActive()
{
    for (auto* n : { "SIDSTRING_HOST", "SIDSTRING_TRANSPORT", "SIDSTRING_HEAR_C64" })
        if (juce::SystemStats::getEnvironmentVariable (n, {}).isNotEmpty())
            return true;
    return false;
}

bool SidStringProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo())
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void SidStringProcessor::loadTestInput (double sampleRate)
{
    testInput.setSize (0, 0);
    if (testInputFile.isEmpty())
        return;
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (testInputFile)));
    if (r == nullptr || r->lengthInSamples <= 0)
        return;
    juce::AudioBuffer<float> raw ((int) r->numChannels, (int) r->lengthInSamples);
    r->read (&raw, 0, (int) r->lengthInSamples, 0, true, true);
    // first channel, resampled to the host rate
    double ratio = r->sampleRate / sampleRate;
    int n = (int) ((double) raw.getNumSamples() / ratio);
    testInput.setSize (1, n);
    juce::LagrangeInterpolator interp;
    interp.process (ratio, raw.getReadPointer (0), testInput.getWritePointer (0), n);
    testPos = 0;
}

void SidStringProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    controller->audioStream().prepare (sampleRate, samplesPerBlock);
    streamBuffer.setSize (2, juce::jmax (1, samplesPerBlock), false, true, false);
    loadTestInput (sampleRate);
    sstr::NoteEvent ev[1];
    if (voicer.release (ev) > 0)   // a note from before (the rate or device changed)
        send (ev[0]);
    if (tracker == nullptr || ! juce::approximatelyEqual (tracker->sampleRate(), sampleRate))
        tracker = std::make_unique<sstr::PitchTracker> (sampleRate);
    else
        tracker->reset();
    appliedSensitivity = appliedHum = -1;
    trackerActive = false;
    quietSamples = 1e12;   // the SID is silent at the start: Auto may choose at once
    autoPower = {};
    heardHz = 0.0f;
    sidNote = -1;
}

void SidStringProcessor::send (const sstr::NoteEvent& e)
{
    using T = sstr::NoteEvent::Type;
    const int ch = e.channel + firstChannel;   // Play on SID 2: the second SID's part
    switch (e.type)
    {
        case T::NoteOn:
            controller->pushEvent (msid::MidiEvent::noteOn (ch, e.note, e.value));
            notesStarted.fetch_add (1, std::memory_order_relaxed);
            break;
        case T::NoteOff: controller->pushEvent (msid::MidiEvent::noteOff (ch, e.note)); break;
        case T::Bend:    controller->pushEvent (msid::MidiEvent::bend (ch, e.value)); break;
        case T::Level:   controller->pushEvent (msid::MidiEvent::cc (ch, C64Link::kStringLevelCc, e.value)); break;
    }
}

/// Auto: the input that is clearly the louder (6 dB) while the SID is quiet. Not block by block:
/// with the C64U's audio out on the other input (direct monitoring), the SID's own note is often
/// louder than a neck pickup's, and the tracker would hear the SID instead of the guitar. The
/// inputs are compared only once the SID has been silent for a quarter second, and a choice holds
/// until the other input is clearly louder (a pick on an input Auto didn't take plays no note, so
/// the next quiet spell moves it there).
int SidStringProcessor::autoInput (const juce::AudioBuffer<float>& buffer, int n)
{
    const double sr = getSampleRate() > 0 ? getSampleRate() : 48000.0;
    if (voicer.sounding() >= 0 || trackerActive)
        quietSamples = 0.0;
    else
        quietSamples += n;
    if (quietSamples < 0.25 * sr)
        return autoChoice;
    const double a = 1.0 - std::exp (-n / (0.5 * sr));   // 0.5 s
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = buffer.getReadPointer (ch);
        double e = 0.0;
        for (int i = 0; i < n; ++i)
            e += (double) x[i] * x[i];
        autoPower[(size_t) ch] += a * (e / juce::jmax (1, n) - autoPower[(size_t) ch]);
    }
    const int other = 1 - autoChoice;
    if (autoPower[(size_t) other] > 4.0 * autoPower[(size_t) autoChoice])
        autoChoice = other;
    return autoChoice;
}

/// The C64U's stream on top of the output: as it is (Stereo) or both channels' average on every
/// output (Mono).
void SidStringProcessor::renderStream (juce::AudioBuffer<float>& buffer, int n)
{
    const bool mono = c64AudioParam->load() < 0.5f;
    if (! mono || n > streamBuffer.getNumSamples() || buffer.getNumChannels() < 2)
    {
        controller->audioStream().render (buffer, 0, n);   // a mono output bus already gets L+R / 2
        return;
    }
    streamBuffer.clear (0, n);
    controller->audioStream().render (streamBuffer, 0, n);
    streamBuffer.addFrom (0, 0, streamBuffer, 1, 0, n);
    streamBuffer.applyGain (0, 0, n, 0.5f);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        buffer.addFrom (ch, 0, streamBuffer, 0, 0, n);
}

/// The guitar synth: the tracker hears the input hop by hop, the voicer makes notes and bends.
void SidStringProcessor::runSynth (const float* in, int n)
{
    const bool on = synthParam->load() > 0.5f;
    controller->setSynth ((int) soundParam->load(), (int) voicesParam->load(), (int) dynamicsParam->load());
    controller->setMonoOut (c64AudioParam->load() < 0.5f);
    voicer.setTranspose (12 * (int) std::lround (octaveParam->load()));
    voicer.setFollowLevel (fadeParam->load() > 0.5f);
    sstr::NoteEvent ev[sstr::GuitarVoicer::kMaxEvents];
    // Play on: one SID (the voicer's one channel, on SID 1's part or SID 2's) or each pick on the
    // next. Mono plays on one SID even with Both.
    const int sids = controller->channels();
    const int playOn = (int) playOnParam->load();
    const bool both = playOn == 2 && ! sounds::monoOnOneSid ((int) voicesParam->load()) && sids > 1;
    const int first = playOn == 1 && sids > 1 ? 1 : 0;
    if (first != firstChannel)
    {
        // the sounding note ends on the SID it started on
        for (int i = 0, k = voicer.release (ev); i < k; ++i)
            send (ev[i]);
        firstChannel = first;
    }
    voicer.setChannels (both ? sids : 1);
    if (! on && synthWasOn)
        for (int i = 0, k = voicer.release (ev); i < k; ++i)
            send (ev[i]);
    synthWasOn = on;
    if (tracker == nullptr)
        return;
    if (const int sens = (int) sensitivityParam->load(); sens != appliedSensitivity)
    {
        tracker->setSensitivity ((sstr::Sensitivity) juce::jlimit (0, 2, sens));
        appliedSensitivity = sens;
    }
    if (const int hum = (int) humParam->load(); hum != appliedHum)
    {
        tracker->setMains (hum == 1 ? sstr::Mains::Hz50 : hum == 2 ? sstr::Mains::Hz60 : sstr::Mains::Off);
        appliedHum = hum;
    }
    tracker->process (in, n, [&] (const sstr::TrackFrame& f) {
        trackerActive = f.active;
        if (f.hz > 0.0f)
            heardHz.store (f.hz, std::memory_order_relaxed);
        else if (f.ended || ! f.active)
            heardHz.store (0.0f, std::memory_order_relaxed);
        if (on)
            for (int i = 0, k = voicer.process (f, ev); i < k; ++i)
                send (ev[i]);
    });
    sidNote.store (voicer.sounding(), std::memory_order_relaxed);
}

void SidStringProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    midi.clear();
    const int n = buffer.getNumSamples();
    const int inCh = getTotalNumInputChannels(), outCh = getTotalNumOutputChannels();

    // the guitar: the chosen input channel, or Auto's (autoInput())
    const int choice = (int) inputParam->load();
    int from = 0;
    if (inCh > 1)
        from = choice == 1 ? 0 : choice == 2 ? 1 : autoInput (buffer, n);
    hearing.store (from, std::memory_order_relaxed);
    const float* in = buffer.getReadPointer (from);
    if (testInput.getNumSamples() > 0)   // test hook: a WAV instead of the input
    {
        auto* w = buffer.getWritePointer (0);
        for (int i = 0; i < n; ++i)
        {
            w[i] = testInput.getSample (0, testPos);
            testPos = (testPos + 1) % testInput.getNumSamples();
        }
        in = w;
    }

    float pk = 0.0f, sum = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        float a = std::abs (in[i]);
        pk = juce::jmax (pk, a);
        sum += in[i] * in[i];
    }
    if (pk > peak.load (std::memory_order_relaxed))
        peak.store (pk, std::memory_order_relaxed);
    rmsSum.store (rmsSum.load (std::memory_order_relaxed) + sum, std::memory_order_relaxed);
    rmsCount.store (rmsCount.load (std::memory_order_relaxed) + n, std::memory_order_relaxed);
    if (pk >= 0.999f)
        clip.store (true, std::memory_order_relaxed);

    runSynth (in, n);

    // out: the dry guitar on every output channel, then the C64U's stream on top
    const float dry = dryParam->load() / 100.0f;
    if (in != buffer.getReadPointer (0))
        buffer.copyFrom (0, 0, in, n);
    buffer.applyGain (0, 0, n, dry);
    for (int ch = 1; ch < juce::jmax (inCh, outCh); ++ch)
        buffer.copyFrom (ch, 0, buffer, 0, 0, n);
    renderStream (buffer, n);

    float opk = 0.0f, osum = 0.0f;
    for (int ch = 0; ch < juce::jmin (outCh, buffer.getNumChannels()); ++ch)
    {
        const float* o = buffer.getReadPointer (ch);
        for (int i = 0; i < n; ++i)
        {
            opk = juce::jmax (opk, std::abs (o[i]));
            osum += o[i] * o[i];
        }
    }
    if (opk > outPeak.load (std::memory_order_relaxed))
        outPeak.store (opk, std::memory_order_relaxed);
    outSum.store (outSum.load (std::memory_order_relaxed) + osum, std::memory_order_relaxed);
    outCount.store (outCount.load (std::memory_order_relaxed) + n * juce::jmax (1, outCh), std::memory_order_relaxed);
    if (opk >= 0.999f)
        outClip.store (true, std::memory_order_relaxed);
}

SidStringProcessor::Meter SidStringProcessor::takeOutputMeter()
{
    auto db = [] (float v) { return v > 1e-5f ? juce::Decibels::gainToDecibels (v) : -100.0f; };
    Meter m;
    m.peakDb = db (outPeak.exchange (0.0f));
    float sum = outSum.exchange (0.0f);
    int count = outCount.exchange (0);
    m.rmsDb = count > 0 ? db (std::sqrt (sum / (float) count)) : -100.0f;
    m.clipped = outClip.exchange (false);
    return m;
}

SidStringProcessor::Meter SidStringProcessor::takeMeter()
{
    auto db = [] (float v) { return v > 1e-5f ? juce::Decibels::gainToDecibels (v) : -100.0f; };
    Meter m;
    m.peakDb = db (peak.exchange (0.0f));
    float sum = rmsSum.exchange (0.0f);
    int count = rmsCount.exchange (0);
    m.rmsDb = count > 0 ? db (std::sqrt (sum / (float) count)) : -100.0f;
    m.clipped = clip.exchange (false);
    return m;
}

void SidStringProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.removeChild (state.getChildWithName ("Link"), nullptr);
    auto settings = envOverridesActive() ? stateSettings : controller->getSettings();
    state.appendChild (settings.toValueTree(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void SidStringProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;
    auto state = juce::ValueTree::fromXml (*xml);
    auto linkTree = state.getChildWithName ("Link");
    apvts.replaceState (state);
    stateSettings = LinkSettings::fromValueTree (linkTree);
    controller->setSettings (withEnvOverrides (stateSettings));
}

juce::AudioProcessorEditor* SidStringProcessor::createEditor()
{
    return new SidStringEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SidStringProcessor();
}
