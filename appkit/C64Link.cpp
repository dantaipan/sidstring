#include "C64Link.h"
#include "LocalNetwork.h"
#include "SidRestore.h"
#include "MixerPan.h"
#include "Sounds.h"

#include "msid/DmaSocketTransport.h"
#include "msid/RestGet.h"

using namespace msid;

// ---------------------------------------------------------------- settings

juce::ValueTree LinkSettings::toValueTree() const
{
    juce::ValueTree t ("Link");
    t.setProperty ("host", host, nullptr);
    t.setProperty ("password", password, nullptr);
    t.setProperty ("voices", voices, nullptr);
    t.setProperty ("video", video, nullptr);
    t.setProperty ("transport", transport, nullptr);
    t.setProperty ("enabled", enabled, nullptr);
    t.setProperty ("hearC64", hearC64, nullptr);
    t.setProperty ("setupDone", setupDone, nullptr);
    return t;
}

LinkSettings LinkSettings::fromValueTree (const juce::ValueTree& t)
{
    LinkSettings s;
    if (! t.isValid())
        return s;
    s.host = t.getProperty ("host", s.host);
    s.password = t.getProperty ("password", s.password);
    s.voices = t.getProperty ("voices", s.voices);
    s.video = t.getProperty ("video", s.video);
    s.transport = t.getProperty ("transport", s.transport);
    s.enabled = t.getProperty ("enabled", s.enabled);
    s.hearC64 = t.getProperty ("hearC64", s.hearC64);
    s.setupDone = t.getProperty ("setupDone", s.setupDone);
    return s;
}

bool LinkSettings::operator== (const LinkSettings& o) const
{
    return host == o.host && password == o.password && voices == o.voices && video == o.video
        && transport == o.transport && enabled == o.enabled && hearC64 == o.hearC64;
}

// ---------------------------------------------------------------- lifecycle

C64Link::C64Link (std::vector<Preset> presets) : juce::Thread ("SIDstring link"), presetList (std::move (presets))
{
    startThread (juce::Thread::Priority::high);
}

C64Link::~C64Link()
{
    findCancel = true;
    if (findThread.joinable())
        findThread.join();
    stopThread (3000);
}

void C64Link::setSettings (const LinkSettings& s)
{
    {
        std::lock_guard g (settingsMutex);
        bool same = s == settings;
        settings.setupDone = settings.setupDone || s.setupDone;
        if (same)
            return;
        auto done = settings.setupDone;
        settings = s;
        settings.setupDone = done;
    }
    reconnectRequested = true;
    notify();
}

LinkSettings C64Link::getSettings() const
{
    std::lock_guard g (settingsMutex);
    return settings;
}

bool C64Link::pushEvent (const MidiEvent& e) noexcept
{
    auto w = fifo.write (1);
    if (w.blockSize1 + w.blockSize2 == 0)
        return false;
    fifoData[(size_t) (w.blockSize1 > 0 ? w.startIndex1 : w.startIndex2)] = e;
    return true;
}

void C64Link::command (std::function<void (Engine&)> f)
{
    std::lock_guard g (cmdMutex);
    commands.push_back (std::move (f));
}

void C64Link::silence()
{
    command ([this] (Engine& e) { e.panic(); testNoteOff = -1; resetDecay(); });
}

void C64Link::setSynth (int sound, int voiceMode, int dynamics) noexcept
{
    wantSound.store (sound, std::memory_order_relaxed);
    wantMode.store (voiceMode, std::memory_order_relaxed);
    wantDynamics.store (dynamics, std::memory_order_relaxed);
}

void C64Link::applySynth()
{
    const int sound = wantSound.load (std::memory_order_relaxed);
    const int mode = wantMode.load (std::memory_order_relaxed);
    const int dyn = juce::jlimit (0, 100, wantDynamics.load (std::memory_order_relaxed));
    if (sound != appliedSound && sound >= 0 && sound < (int) engine->presets().size())
    {
        for (auto* part : engine->patchParts())
            engine->selectPreset (*part, sound);   // sustain back to 15 (Sounds.cpp)
        appliedSound = sound;
        softDecay.reset();
    }
    const auto& modes = sounds::voiceModes();
    if (mode != appliedMode && mode >= 0 && mode < (int) modes.size())
    {
        engine->setVoiceMode (modes[(size_t) mode]);
        appliedMode = mode;
    }
    if (appliedSound != matchedSound || appliedMode != matchedMode)
        matchSockets();
    if (dyn != appliedDynamics)
    {
        engine->setVelocity (dyn > 0 ? "sustain" : "off", dyn / 100.0);
        appliedDynamics = dyn;
    }
}

void C64Link::matchSockets()
{
    // the two 6581s sound different, and so do the sounds: each socket at its volume from Match the
    // SIDs (sidmatch::volumeFor), Mono too (it plays on the first SID)
    if (appliedSound < 0 || appliedMode < 0)
        return;
    for (auto* part : engine->patchParts())
    {
        if (part->sids.size() != 1)
            continue;
        const auto i = (size_t) part->sids[0];
        const int socket = i < sidSockets.size() ? sidSockets[i] : 0;
        msid::PatchUpdate u;
        u.volume = sidmatch::volumeFor (matchResult, sidChips, engine->presets(), appliedSound, socket, appliedMode);
        if (part->patch.volume != *u.volume)
            engine->applyPatch (*part, u);
    }
    matchedSound = appliedSound;
    matchedMode = appliedMode;
}

C64Link::MatchState C64Link::matchState() const
{
    std::lock_guard g (matchMutex);
    return matching;
}

void C64Link::setMatch (bool running, bool problem, const juce::String& text)
{
    // link thread; text "" = what the stored match does for this C64U now
    MatchState m;
    m.possible = engine != nullptr
              && std::count (sidSockets.begin(), sidSockets.end(), 1) == 1
              && std::count (sidSockets.begin(), sidSockets.end(), 2) == 1;
    m.running = running;
    m.problem = problem;
    if (text.isNotEmpty())
        m.text = text;
    else if (! m.possible)
        m.text = engine != nullptr ? "Match the SIDs needs a chip in each of the C64U's two SID sockets." : "";
    else
    {
        m.text = sidmatch::summary (matchResult, sidChips, engine->presets());
        m.problem = matchResult.empty() || matchResult.chips != sidChips;
    }
    m.tip = matchResult.empty() ? juce::String() : sidmatch::details (matchResult);
    std::lock_guard g (matchMutex);
    matching = m;
}

bool C64Link::matchPause (double seconds)
{
    const double end = juce::Time::getMillisecondCounterHiRes() / 1000.0 + seconds * matchTimeScale;
    double lastService = 0, lastPublish = 0;
    for (;;)
    {
        const double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        if (now >= end)
            return true;
        if (threadShouldExit() || matchCancel || reconnectRequested)
            return false;
        auto r = fifo.read (fifo.getNumReady());   // the guitar's notes don't play while matching
        juce::ignoreUnused (r);
        if (now - lastService > 0.002)
        {
            engine->service();
            lastService = now;
        }
        if (now - lastPublish > 0.05)
        {
            publishStatus();
            lastPublish = now;
        }
        wait (1);
    }
}

void C64Link::runMatch()
{
    setMatch (false, false, {});
    if (! matchState().possible)
        return;
    Part* part[2] {};
    for (auto* p : engine->patchParts())
        if (p->sids.size() == 1 && (size_t) p->sids[0] < sidSockets.size() && sidSockets[(size_t) p->sids[0]] > 0)
            part[sidSockets[(size_t) p->sids[0]] - 1] = p;
    if (part[0] == nullptr || part[1] == nullptr || part[0]->channel < 1 || part[1]->channel < 1)
    {
        setMatch (false, true, "Couldn't find a part for each SID socket: not matched.");
        return;
    }
    const auto& presets = engine->presets();
    const int total = (int) presets.size();
    setMatch (true, false, "Matching the SIDs: starting the C64U's audio stream...");

    // the C64U's audio stream: SIDstring's own if it is on, otherwise just for the match
    const bool hadAudio = audio.isActive();
    if (! hadAudio)
        startAudio (getSettings());
    juce::String problem;
    auto finish = [&] (bool saved) {
        // the guitar's sound, voice mode and dynamics again, with the volumes of the new match
        resetDecay();
        appliedSound = appliedMode = appliedDynamics = matchedSound = matchedMode = -1;
        applySynth();
        if (! hadAudio && ! getSettings().hearC64)
            audio.stop (true);
        if (saved)
            setMatch (false, false, {});
        else
            setMatch (false, true, problem.isNotEmpty() ? problem : juce::String ("Stopped: the SIDs keep the match they had."));
    };
    bool receiving = false;
    for (int i = 0; i < 40 && ! receiving; ++i)
    {
        if (! audio.isActive() || ! matchPause (0.05 / matchTimeScale))
            break;
        receiving = audio.stats().receiving;
    }
    if (! receiving)
    {
        problem = "Couldn't hear the C64U: its audio stream " + (audioError.isNotEmpty() ? "(" + audioError + ")" : juce::String ("sends nothing"))
                + ". Not matched.";
        finish (false);
        return;
    }

    // every voice quiet, one voice per note, every note at full level
    for (auto* p : engine->patchParts())
        for (auto& slot : p->slots)
            if (slot.gated && slot.note)
                engine->handle (MidiEvent::noteOff (p->channel - 1, *slot.note));
    resetDecay();
    engine->setVoiceMode ("poly");
    engine->setVelocity ("off", 0.0);
    if (! matchPause (0.3))
    {
        finish (false);
        return;
    }
    const auto quiet0 = audio.energy();
    if (! matchPause (0.3))
    {
        finish (false);
        return;
    }
    const double floorDb = sidmatch::loudnessDb (quiet0, audio.energy());

    // a sound's loudness on one socket: A2 and A3 held at the chip's sustain, 0.2 s of each
    // measured after 0.15 s (the stream's delay and the attack), as power
    int selected = -1;
    auto measure = [&] (int sound, int socket, int volume) -> double {
        if (sound != selected)
        {
            for (auto* p : engine->patchParts())
                engine->selectPreset (*p, sound);
            selected = sound;
            if (! matchPause (0.1))
                return std::nan ("");
        }
        Part& p = *part[socket - 1];
        if (p.patch.volume != volume)
        {
            msid::PatchUpdate u;
            u.volume = volume;
            engine->applyPatch (p, u);
            if (! matchPause (0.15))
                return std::nan ("");
        }
        double power = 0;
        int n = 0;
        for (int note : { 45, 57 })
        {
            engine->handle (MidiEvent::noteOn (p.channel - 1, note, 127));
            bool ok = matchPause (0.15);
            const auto e0 = audio.energy();
            ok = ok && matchPause (0.2);
            const auto e1 = audio.energy();
            engine->handle (MidiEvent::noteOff (p.channel - 1, note));
            if (! ok || ! matchPause (0.12))
                return std::nan ("");
            const double expect = 0.2 * matchTimeScale * AudioStreamReceiver::kNominalRate;
            if ((double) (e1.frames - e0.frames) < 0.5 * expect)
            {
                problem = "The C64U's audio stream stopped during the match. Not matched.";
                return std::nan ("");
            }
            const double l = sidmatch::loudnessDb (e0, e1);
            if (l < floorDb + 15.0)
            {
                problem = "SID " + juce::String (socket) + " was too quiet to measure (" + juce::String (l - floorDb, 1)
                        + " dB over the stream's noise). Not matched.";
                return std::nan ("");
            }
            power += std::pow (10.0, l / 10.0);
            ++n;
        }
        return 10.0 * std::log10 (power / n);
    };

    std::vector<sidmatch::SoundInfo> info;
    for (int k = 0; k < total; ++k)
        info.push_back ({ sounds::pickDb (k), sounds::holds (k) });
    auto progress = [&] (int k, bool levelling) {
        setMatch (true, false, juce::String ("Matching the SIDs: ") + (levelling ? "evening out " : "measuring ")
                                   + juce::String (presets[(size_t) k].name.value_or ("")) + " (" + juce::String (k + 1)
                                   + " of " + juce::String (total) + ")...");
    };
    auto levelled = sidmatch::levelSounds (presets, info, measure, progress);
    if (! levelled)
    {
        finish (false);
        return;
    }
    sidmatch::Result result;
    result.chips = sidChips;
    result.levelled = true;
    result.sounds = *levelled;
    result.when = juce::Time::getCurrentTime();
    matchResult = result;
    sidmatch::save (getSettings().host.trim(), result);
    finish (true);
}

void C64Link::applyMono()
{
    const bool mono = wantMono.load (std::memory_order_relaxed);
    if ((int) mono == appliedMono)
        return;
    appliedMono = (int) mono;
    if (! mono)
    {
        restorePans();
        panInfo = {};
        return;
    }
    if (changedPans)
        return;   // centred already
    auto s = getSettings();
    int port = 80;
    auto hostOnly = s.host.trim();
    if (hostOnly.containsChar (':'))
    {
        port = hostOnly.fromLastOccurrenceOf (":", false, false).getIntValue();
        hostOnly = hostOnly.upToLastOccurrenceOf (":", false, false);
    }
    const auto key = mixerpan::restoreKey (s.host.trim().toStdString());
    changedPans = ChangedSids { key, hostOnly, s.password, port, sidrestore::load (key) };
    std::string body, error;
    if (! mixerpan::get (hostOnly.toStdString(), port, s.password.toStdString(), body, error))
    {
        panInfo = "Analog out: couldn't read the C64U's mixer (" + juce::String (error) + "), left as it is";
        changedPans.reset();
        return;
    }
    if (changedPans->from.empty())   // (not left over from a run that was killed)
    {
        for (auto& [item, value] : msid::configValues (body, mixerpan::centred()))
            if (! value.empty())
                changedPans->from.push_back ({ item, value });
        if (! changedPans->from.empty())
            sidrestore::save (key, changedPans->from);   // before changing anything
    }
    msid::ConfigItems change;
    for (auto& [item, value] : mixerpan::centred())
        if (auto now = msid::jsonString (body, item); ! now.empty() && now != value)
            change.push_back ({ item, value });
    if (! mixerpan::put (hostOnly.toStdString(), port, s.password.toStdString(), change, error))
    {
        panInfo = "Analog out: couldn't centre the SIDs (" + juce::String (error) + ")";
        restorePans();
        return;
    }
    panInfo = "Analog out: SIDs centred (Mono)";
}

void C64Link::restorePans()
{
    if (! changedPans)
    {
        // centred by an earlier run that was killed, or lost the C64U: put them back now
        auto s = getSettings();
        const auto key = mixerpan::restoreKey (s.host.trim().toStdString());
        auto from = sidrestore::load (key);
        if (from.empty())
            return;
        int port = 80;
        auto hostOnly = s.host.trim();
        if (hostOnly.containsChar (':'))
        {
            port = hostOnly.fromLastOccurrenceOf (":", false, false).getIntValue();
            hostOnly = hostOnly.upToLastOccurrenceOf (":", false, false);
        }
        changedPans = ChangedSids { key, hostOnly, s.password, port, from };
    }
    auto c = std::move (*changedPans);
    changedPans.reset();
    if (c.from.empty())
    {
        sidrestore::clear (c.key);
        return;
    }
    std::string error;
    if (mixerpan::put (c.host.toStdString(), c.port, c.password.toStdString(), c.from, error))
        sidrestore::clear (c.key);
}

void C64Link::testNote()
{
    command ([this] (Engine& e) {
        juce::ignoreUnused (e);
        play (MidiEvent::noteOn (0, 69, 110));
        testNoteOff = juce::Time::getMillisecondCounterHiRes() / 1000.0 + 0.6;
    });
}

LinkStatus C64Link::status() const
{
    std::lock_guard g (statusMutex);
    return st;
}

void C64Link::setStatus (LinkStatus::State s, const juce::String& msg)
{
    std::lock_guard g (statusMutex);
    st.state = s;
    st.message = msg;
    if (s != LinkStatus::State::retrying)
        st.lanBlocked = false;
}

// ---------------------------------------------------------------- finding the C64U

void C64Link::startFind()
{
    findCancel = true;
    if (findThread.joinable())
        findThread.join();
    findCancel = false;
    {
        std::lock_guard g (findMutex);
        finding = {};
        finding.running = true;
    }
    FindOptions o;
    auto s = getSettings();
    o.alsoNear = s.host.trim().upToFirstOccurrenceOf (":", false, false).toStdString();
    o.password = s.password.toStdString();
    findThread = std::thread ([this, o] {
        auto progress = [this] (int p) { std::lock_guard g (findMutex); finding.progress = p; };
        auto found = findUltimates (o, progress, &findCancel);
        bool blocked = found.empty() && ! findCancel
                    && localnet::denied (o.alsoNear.empty() ? localnet::someLanAddress() : juce::String (o.alsoNear));
        std::lock_guard g (findMutex);
        finding.found = found;
        finding.lanBlocked = blocked;
        finding.progress = 100;
        finding.running = false;
        finding.finished = true;
    });
}

C64Link::FindState C64Link::findState() const
{
    std::lock_guard g (findMutex);
    return finding;
}

// ---------------------------------------------------------------- lock (shared with SIDwire and bridge.py)

juce::File C64Link::lockFileFor (const juce::String& host)
{
    // The same name SIDwire uses, so SIDwire and SIDstring never drive one C64U at once.
   #if JUCE_WINDOWS
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory);
   #else
    auto dir = juce::File ("/tmp");
   #endif
    return dir.getChildFile ("midi-sid-bridge-" + host.replaceCharacters (":/", "__") + ".lock");
}

// ---------------------------------------------------------------- connect / disconnect

bool C64Link::connect()
{
    auto s = getSettings();
    if (! s.enabled)
    {
        setStatus (LinkStatus::State::idle, "Disconnected");
        return false;
    }
    if (s.host.trim().isEmpty())
    {
        setStatus (LinkStatus::State::idle, "Enter the C64U's IP address, or press Find");
        return false;
    }
    std::string holder;
    if (! lock.acquire (lockFileFor (s.host.trim()).getFullPathName().toStdString(), holder))
    {
        setStatus (LinkStatus::State::lockedOut,
                   "The C64U is in use by another app (pid " + juce::String (holder) + ", SIDwire?) - quit it first");
        return false;
    }

    HttpTransport::Options o;
    o.password = s.password.toStdString();
    auto hostOnly = s.host.trim();
    if (hostOnly.containsChar (':'))   // host:port (tests, port forwarding)
    {
        o.port = hostOnly.fromLastOccurrenceOf (":", false, false).getIntValue();
        hostOnly = hostOnly.upToLastOccurrenceOf (":", false, false);
    }

    std::vector<SidState> states;
    int clock = s.video.equalsIgnoreCase ("NTSC") ? kNtscClock : kPalClock;
    for (auto base : sidBases (s, hostOnly, o.port))
        states.emplace_back (base, clock);
    bool dma = s.transport == "dma";
    via = {};
    if (dma)
    {
        int dmaPort = s.host.trim().containsChar (':') ? o.port : 64;
        // a quick failure is tried twice more: macOS can refuse a just-launched app's first
        // local-network connections for a moment (a slow one means the C64U is away)
        for (int attempt = 0; attempt < 3 && ! transport; ++attempt)
        {
            auto t0 = juce::Time::getMillisecondCounterHiRes();
            try
            {
                {   // probe on its own connection: the service serves one connection at a time
                    DmaSocketTransport probe (hostOnly.toStdString(), dmaPort, o.password, 2.5);
                    probe.identify();
                }
                transport = std::make_unique<DmaSocketTransport> (hostOnly.toStdString(), dmaPort, o.password);
                via = "DMA";
            }
            catch (const std::exception&)
            {
                if (juce::Time::getMillisecondCounterHiRes() - t0 > 300 || attempt == 2 || threadShouldExit())
                    break;
                juce::Thread::sleep (400);
            }
        }
        if (! transport)
        {
            dma = false;
            via = "HTTP (DMA service not reachable)";
        }
    }
    if (! transport)
    {
        transport = std::make_unique<HttpTransport> (hostOnly.toStdString(), o);
        if (via.isEmpty())
            via = "HTTP";
    }
    flusher = std::make_unique<Flusher> (*transport, std::move (states));
    if (dma && flusher->states.size() > 2)
        flusher->setMergeSpan (true);   // 24 / 30 voices: one DMA write covers every SID a flush changed
    flusher->setSoftModeVol (true);     // no thumps from the volume / filter mode register

    EngineConfig cfg;
    cfg.profile = genericProfile();
    cfg.profile.bendRange = 12.0;       // the guitar's pitch rides on bends (Phase 2)
    cfg.mode = "poly";
    cfg.layout = "split";               // a part (MIDI channel) per SID: each pick goes to a resting
                                        // SID (GuitarVoicer; the 6581's ADSR delay), bends per note
    engine = std::make_unique<Engine> (*flusher, cfg, presetList);
    int playing = 0;
    for (auto& part : engine->parts)
        playing += part.role == Part::Role::layer && part.channel > 0 ? 1 : 0;
    numChannels = engine->layout == "split" ? juce::jmax (1, playing) : 1;

    audioError = {};
    lanDenied = false;
    lastLanCheck = -100;
    audioRetryS = 0.5;
    if (s.hearC64)
        startAudio (s);

    auto r = fifo.read (fifo.getNumReady());   // notes from before connecting mustn't play now
    juce::ignoreUnused (r);
    engine->initChip();
    appliedSound = appliedMode = appliedDynamics = matchedSound = matchedMode = -1;
    matchResult = sidmatch::load (s.host.trim());
    setMatch (false, false, {});
    softDecay.reset();
    softDecay.setClock (clock);
    applySynth();   // the guitar synth's sound on the new engine
    appliedMono = -1;
    panInfo = {};
    applyMono();    // C64 audio Mono: the SIDs' pans (Stereo: put back what a killed run left)
    try
    {
        flusher->flush();
        setStatus (LinkStatus::State::connected, "Connected to " + s.host.trim() + " via " + via);
    }
    catch (const std::exception& e)
    {
        setStatus (LinkStatus::State::retrying, "Cannot reach " + s.host.trim() + ": " + e.what());
    }
    flusher->start();
    return true;
}

std::vector<uint16_t> C64Link::sidBases (const LinkSettings& s, const juce::String& hostOnly, int port)
{
    juce::String voicesProblem;
    bool many = applyVoices (s, hostOnly, port, voicesProblem);
    std::vector<FoundSid> found;
    std::string error;
    bool detected = false;
    for (int attempt = 0; attempt < 3 && ! threadShouldExit(); ++attempt)
    {
        auto t0 = juce::Time::getMillisecondCounterHiRes();
        detected = detectSids (hostOnly.toStdString(), port, s.password.toStdString(), found, error, many);
        if (detected || juce::Time::getMillisecondCounterHiRes() - t0 > 300 || attempt == 2)
            break;
        juce::Thread::sleep (400);
    }
    if (many)
    {
        auto parts = std::count_if (found.begin(), found.end(), [] (const FoundSid& f) {
            return std::any_of (f.sources.begin(), f.sources.end(), [] (const std::string& src) { return src.rfind ("UltiSID", 0) == 0; });
        });
        if (! detected || parts < 8)
        {
            voicesProblem = detected ? "the C64U shows " + juce::String ((int) parts) + " UltiSIDs, not 8" : juce::String (error);
            restoreVoices();
            many = false;
            detected = detectSids (hostOnly.toStdString(), port, s.password.toStdString(), found, error);
        }
    }
    std::vector<uint16_t> bases;
    sidsProblem = false;
    sidSockets.clear();
    sidChips = sidmatch::chipsOf (found);
    for (auto& f : found)
    {
        bases.push_back (f.base);
        int socket = 0;   // a SID that is the socket's chip alone ("socket 1 (6581)")
        if (f.sources.size() == 1 && f.sources[0].rfind ("socket ", 0) == 0)
            socket = std::atoi (f.sources[0].c_str() + 7);
        sidSockets.push_back (socket == 1 || socket == 2 ? socket : 0);
    }
    if (! bases.empty())
        sidsInfo = (many ? juce::String ((int) bases.size() * 3) + " voices: " : juce::String ("Found: "))
                 + juce::String (describeSids (found));
    else
    {
        bases = { 0xD400, 0xD420 };
        sidSockets.assign (bases.size(), 0);   // not known: no match
        sidChips = {};
        sidsProblem = true;
        sidsInfo = detected ? juce::String ("The C64U has no SID mapped: using $D400, $D420")
                            : "Couldn't read the C64U's SID mapping (" + juce::String (error) + "): using $D400, $D420";
    }
    if (voicesProblem.isNotEmpty())
    {
        sidsInfo = "Couldn't set up " + s.voices + " voices (" + voicesProblem + "): playing the C64U's own mapping. " + sidsInfo;
        sidsProblem = true;
    }
    return bases;
}

bool C64Link::applyVoices (const LinkSettings& s, const juce::String& hostOnly, int port, juce::String& problem)
{
    auto mode = s.voices == "24" ? MultiSid::ultiSids : s.voices == "30" ? MultiSid::withSockets : MultiSid::off;
    auto key = s.host.trim();
    changedSids = ChangedSids { key, hostOnly, s.password, port, sidrestore::load (key) };
    if (mode == MultiSid::off)
    {
        restoreVoices();   // left changed by an earlier run (killed, or the C64U was away)
        return false;
    }
    std::string body, error;
    if (! getSidAddressing (hostOnly.toStdString(), port, s.password.toStdString(), body, error))
    {
        problem = error;
        changedSids.reset();
        return false;
    }
    auto want = multiSidSettings (mode);
    if (changedSids->from.empty())
    {
        changedSids->from = configValues (body, want);
        sidrestore::save (key, changedSids->from);   // before changing anything
    }
    ConfigItems change;
    for (auto& [item, value] : want)
        if (jsonString (body, item) != value)
            change.push_back ({ item, value });
    if (! putSidAddressing (hostOnly.toStdString(), port, s.password.toStdString(), change, error))
    {
        problem = error;
        restoreVoices();
        return false;
    }
    return true;
}

void C64Link::restoreVoices()
{
    if (! changedSids)
        return;
    auto c = std::move (*changedSids);
    changedSids.reset();
    if (c.from.empty())
        return;
    std::string error;
    if (putSidAddressing (c.host.toStdString(), c.port, c.password.toStdString(), c.from, error))
        sidrestore::clear (c.key);
}

void C64Link::startAudio (const LinkSettings& s)
{
    lastAudioTry = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    int port = 80;
    auto hostOnly = s.host.trim();
    if (hostOnly.containsChar (':'))
    {
        port = hostOnly.fromLastOccurrenceOf (":", false, false).getIntValue();
        hostOnly = hostOnly.upToLastOccurrenceOf (":", false, false);
    }
    juce::String error;
    if (audio.start (hostOnly.toStdString(), port, s.password.toStdString(), error))
    {
        audioError = {};
        audioRetryS = 1.0;
    }
    else
    {
        audioError = "C64 audio not started: " + error;
        audioRetryS = juce::jmin (8.0, audioRetryS * 2);
    }
}

void C64Link::disconnect()
{
    numChannels = 1;
    audio.stop (true);
    if (engine)
        engine->panic();
    if (flusher)
        flusher->stop (true);
    engine.reset();
    flusher.reset();
    if (transport)
        transport->close();
    transport.reset();
    restoreVoices();   // after the last SID write, before another app may take the C64U
    restorePans();
    appliedMono = -1;
    lock.release();
    {
        std::lock_guard g (matchMutex);
        matching = {};
    }
    testNoteOff = -1;
}

// ---------------------------------------------------------------- link thread

void C64Link::play (const MidiEvent& e)
{
    using T = MidiEvent::Type;
    const bool on = e.type == T::NoteOn && e.data2 > 0;
    const bool off = e.type == T::NoteOff || (e.type == T::NoteOn && e.data2 == 0);
    if (e.type == T::ControlChange && e.data1 == kStringLevelCc)
    {
        // fade with the string: the guitar's level caps the sounding note's sustain (not the engine's)
        if (Part* p = engine->partFor (e.channel))
            softDecay.follow (p->index, e.data2 / 127.0);
        return;
    }
    Part* part = on || off ? engine->partFor (e.channel) : nullptr;
    if (part != nullptr && on)
    {
        // The engine gives a note the voice still releasing that same note (Engine::alloc), which
        // re-gates a voice that was just playing: a weak attack from its sustain level, not from
        // silence. The voicer sends a repeated pick's NoteOff and NoteOn together, and in Mono on
        // one SID (sounds::monoOnOneSid) every pick lands on the same part, so retire that voice's
        // note: it is free (released longest ago goes first) and still gets muted after its release
        // (Engine::service). Note 0 never comes from the guitar.
        for (auto& slot : part->slots)
            if (! slot.gated && slot.note == e.data1 && part->slots.size() > 1)
                slot.note = 0;
        // the chip's sustain back to the peak before the gate-on (an earlier note lowered it)
        double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        if (softDecay.noteOn (part->index, sounds::envelope (appliedSound), now))
            engine->setParam (*part, Param::Sustain, 1.0);
    }
    engine->handle (e);
    if (part != nullptr && off)
        softDecay.noteOff (part->index);
}

void C64Link::stepDecay (double now)
{
    softDecay.tick (now, [this] (int part, int level) {
        if (part < (int) engine->parts.size())
            engine->setParam (engine->parts[(size_t) part], Param::Sustain, level / 15.0);
    });
}

void C64Link::resetDecay()
{
    softDecay.reset();
    if (engine)
        for (auto* part : engine->patchParts())
            engine->setParam (*part, Param::Sustain, 1.0);
}

void C64Link::drainEvents()
{
    auto r = fifo.read (fifo.getNumReady());
    for (int i = 0; i < r.blockSize1; ++i) play (fifoData[(size_t) (r.startIndex1 + i)]);
    for (int i = 0; i < r.blockSize2; ++i) play (fifoData[(size_t) (r.startIndex2 + i)]);

    std::vector<std::function<void (Engine&)>> cmds;
    {
        std::lock_guard g (cmdMutex);
        cmds.swap (commands);
    }
    for (auto& c : cmds)
        c (*engine);
}

void C64Link::publishStatus()
{
    double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    if (now - rateT0 >= 1.0)
    {
        rate = (flusher->writesSent - rateW0) / (now - rateT0);
        rateT0 = now;
        rateW0 = flusher->writesSent;
    }
    if (flusher->connected)
        lanDenied = false;
    else if (now - lastLanCheck > (lanDenied ? 2.0 : 5.0))
    {
        lastLanCheck = now;
        bool was = lanDenied;
        lanDenied = localnet::denied (getSettings().host.trim().upToFirstOccurrenceOf (":", false, false));
        if (was && ! lanDenied)
            reconnectRequested = true;   // just allowed: connect afresh (DMA too, not the HTTP it fell back to)
    }
    auto host = getSettings().host.trim();
    if (flusher->connected)
    {
        std::lock_guard g (settingsMutex);
        settings.setupDone = true;
    }
    std::lock_guard g (statusMutex);
    st.lanBlocked = ! flusher->connected && lanDenied;
    if (flusher->connected)
    {
        st.state = LinkStatus::State::connected;
        st.message = "Connected to " + host + " via " + via;
    }
    else
    {
        st.state = LinkStatus::State::retrying;
        st.message = lanDenied ? localnet::hint() : "Retrying " + host + ": " + juce::String (flusher->lastError());
    }
    st.writesPerSec = rate;
    if (audio.isActive())
    {
        auto a = audio.stats();
        st.audio = a.receiving ? "C64 audio " + juce::String (juce::roundToInt (a.bufferMs)) + " ms buffer, "
                                     + juce::String ((juce::int64) a.lost) + " lost"
                               : juce::String ("C64 audio: no packets yet (firewall?)");
    }
    else
        st.audio = audioError;
    st.via = via;
    st.errors = flusher->errors;
    st.sids = panInfo.isEmpty() ? sidsInfo : sidsInfo + "\n" + panInfo;
    st.sidsProblem = sidsProblem;
    st.realChips = std::any_of (sidSockets.begin(), sidSockets.begin() + (std::ptrdiff_t) std::min<size_t> (2, sidSockets.size()),
                                [] (int socket) { return socket > 0; });
    st.numSids = (int) flusher->states.size();
}

void C64Link::run()
{
    double lastPublish = 0, lastService = 0;
    while (! threadShouldExit())
    {
        double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        if (reconnectRequested.exchange (false))
        {
            disconnect();
            connect();
            lastRetry = now;
        }
        else if (! engine && now - lastRetry > 2.0)
        {
            lastRetry = now;   // locked out / no host yet: try again (e.g. after SIDwire quits)
            connect();
        }
        if (engine)
        {
            if (! audio.isActive() && now - lastAudioTry > audioRetryS && getSettings().hearC64)
                startAudio (getSettings());
            drainEvents();
            applySynth();
            applyMono();
            if (matchRequested.exchange (false))
                runMatch();
            stepDecay (now);
            if (testNoteOff > 0 && now >= testNoteOff)
            {
                play (MidiEvent::noteOff (0, 69));
                testNoteOff = -1;
            }
            if (now - lastService > 0.002)
            {
                engine->service();   // arpeggiator steps, mute released voices (6581 leak hum)
                lastService = now;
            }
            if (now - lastPublish > 0.05)
            {
                publishStatus();
                lastPublish = now;
            }
        }
        else
        {
            auto r = fifo.read (fifo.getNumReady());   // nothing to play into
            juce::ignoreUnused (r);
            matchRequested = false;
            std::lock_guard g (cmdMutex);
            commands.clear();
        }
        wait (1);
    }
    disconnect();
}
