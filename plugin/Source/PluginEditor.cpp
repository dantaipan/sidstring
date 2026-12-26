#include "PluginEditor.h"
#include "LocalNetwork.h"

using namespace ui::colours;

namespace {
const juce::String kDot (juce::CharPointer_UTF8 (" \xc2\xb7 "));

void styleLabel (juce::Label& l, juce::Colour c, juce::Justification j = juce::Justification::topLeft)
{
    l.setFont (ui::font (ui::type::small));
    l.setColour (juce::Label::textColourId, c);
    l.setJustificationType (j);
    l.setBorderSize ({ 2, 2, 2, 2 });
}

void place (juce::Rectangle<int>& c, juce::Label& l, juce::Component& comp, int h = 34)
{
    l.setBounds (c.removeFromTop (16));
    c.removeFromTop (4);
    comp.setBounds (c.removeFromTop (h));
    c.removeFromTop (10);
}
} // namespace

// ---------------------------------------------------------------- meter

void LevelMeter::set (const SidStringProcessor::Meter& m)
{
    // the bar falls back smoothly; the peak line holds for a second
    rmsDb = juce::jmax (m.rmsDb, rmsDb - 1.5f);
    peakDb = juce::jmax (m.peakDb, peakDb - 1.5f);
    if (m.peakDb >= holdDb || --holdTicks <= 0)
    {
        holdDb = m.peakDb;
        holdTicks = 30;
    }
    if (m.clipped)
        clipTicks = 60;
    else if (clipTicks > 0)
        --clipTicks;
    repaint();
}

void LevelMeter::paint (juce::Graphics& g)
{
    constexpr float lo = -60.0f;
    auto r = getLocalBounds().toFloat();
    auto scale = r.removeFromBottom (16);
    auto clipBox = r.removeFromRight (40);
    r.removeFromRight (6);
    auto x = [&] (float db) { return r.getX() + r.getWidth() * juce::jlimit (0.0f, 1.0f, (db - lo) / -lo); };

    g.setColour (field);
    g.fillRoundedRectangle (r, 6.0f);
    // where a DI guitar should peak: -18 to -6 dB
    g.setColour (on.withAlpha (0.12f));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x (-18.0f), r.getY(), x (-6.0f), r.getBottom()));
    auto bar = r.reduced (3.0f);
    g.setColour (rmsDb > -6.0f ? warn : on);
    g.fillRoundedRectangle (bar.withRight (juce::jmax (bar.getX(), x (rmsDb))), 4.0f);
    g.setColour (bright.withAlpha (0.55f));
    g.fillRect (juce::Rectangle<float> (x (peakDb) - 1.0f, bar.getY(), 2.0f, bar.getHeight()));
    g.setColour (holdDb > -3.0f ? err : bright);
    g.fillRect (juce::Rectangle<float> (x (holdDb) - 1.5f, r.getY(), 3.0f, r.getHeight()));
    g.setColour (border);
    g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);

    g.setColour (clipTicks > 0 ? err : field);
    g.fillRoundedRectangle (clipBox, 6.0f);
    g.setColour (clipTicks > 0 ? juce::Colours::white : dim);
    g.setFont (ui::font (ui::type::tag, true));
    g.drawText ("CLIP", clipBox, juce::Justification::centred);

    g.setColour (dim);
    g.setFont (ui::font (ui::type::tag));
    for (float db : { -60.0f, -48.0f, -36.0f, -24.0f, -18.0f, -12.0f, -6.0f, 0.0f })
    {
        auto box = juce::Rectangle<float> (x (db) - 16.0f, scale.getY() + 2.0f, 32.0f, 12.0f);
        box = box.withX (juce::jlimit (0.0f, (float) getWidth() - 32.0f, box.getX()));   // the ends stay inside
        g.drawText (juce::String ((int) db), box,
                    db <= lo ? juce::Justification::centredLeft : juce::Justification::centred);
    }
}

// ---------------------------------------------------------------- Setup

SetupPage::SetupPage (SidStringProcessor& p) : proc (p)
{
    addAndMakeVisible (c64);
    addAndMakeVisible (guitar);
    for (auto* l : { &addressLabel, &passwordLabel, &viaLabel, &videoLabel, &voicesLabel })
    {
        l->setFont (ui::font (ui::type::small));
        l->setColour (juce::Label::textColourId, dim);
        l->setBorderSize ({});
        addAndMakeVisible (*l);
    }
    for (auto* l : { &findText, &c64Info, &guitarInfo })
    {
        styleLabel (*l, soft);
        addAndMakeVisible (*l);
    }

    host.setTextToShowWhenEmpty ("192.168.x.x", label);
    password.setPasswordCharacter ((juce::juce_wchar) 0x2022);
    password.setTextToShowWhenEmpty ("none", label);
    for (auto* t : { &host, &password })
    {
        t->setFont (ui::font (ui::type::body));
        t->setColour (juce::TextEditor::textColourId, bright);
        t->setIndents (10, 8);
        t->onReturnKey = [this] { pushSettings(); };
        t->onFocusLost = [this] { pushSettings(); };
        addAndMakeVisible (*t);
    }
    find.setTooltip ("Search your network for C64 Ultimates (about 3 seconds)");
    find.getProperties().set ("border", (int) selBorder.getARGB());
    find.setColour (juce::TextButton::buttonColourId, selBg);
    find.setColour (juce::TextButton::textColourOffId, selText);
    find.onClick = [this] { startFind(); };
    addAndMakeVisible (find);

    matchSids.setTooltip ("Plays each sound on both of the C64U's SID chips (about 50 seconds, out loud) and "
                          "measures them from its audio stream, then sets each chip's volume per sound so that "
                          "every sound is as loud as the others, on either chip. Kept for this C64U; match again "
                          "after changing a chip.");
    matchSids.getProperties().set ("border", (int) selBorder.getARGB());
    matchSids.setColour (juce::TextButton::buttonColourId, selBg);
    matchSids.setColour (juce::TextButton::textColourOffId, selText);
    matchSids.onClick = [this] {
        if (proc.link().matchState().running)
            proc.link().stopMatch();
        else
            proc.link().startMatch();
    };
    addAndMakeVisible (matchSids);
    styleLabel (matchInfo, soft);
    matchInfo.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (matchInfo);

    more.setColour (juce::TextButton::textColourOffId, link);
    more.getProperties().set ("border", 0);
    more.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    more.onClick = [this] { showMore = ! showMore; resized(); };
    addAndMakeVisible (more);

    via.setTooltip ("DMA needs \"Ultimate DMA Service\" on in the C64U's Network Settings; without it SIDstring uses HTTP by itself");
    voices.setTooltip ("As mapped: the SIDs the C64U's own settings map, 3 voices each.\n"
                       "24 / 30 voices: SIDstring splits the C64U's UltiSIDs into 8 SIDs while it is connected "
                       "(30: plus the chips in the sockets), and puts the settings back afterwards. For Spectral SID.");
    for (auto* s : { &via, &video, &voices })
    {
        s->onChange = [this] (int) { pushSettings(); };
        addAndMakeVisible (*s);
    }

    openLanSettings.onClick = [] { localnet::openSettings(); };
    addChildComponent (openLanSettings);

    if (auto* dm = standalone::deviceManager())
    {
        devices = std::make_unique<juce::AudioDeviceSelectorComponent> (*dm, 1, 2, 2, 2, false, false, false, false);
        devices->setItemHeight (26);
        addAndMakeVisible (*devices);
        guitarInfo.setText ("Pick your audio interface and the input your guitar is plugged into (the instrument / Hi-Z one). "
                            "A short buffer (64-128 samples) keeps the C64 tight.", juce::dontSendNotification);
    }
    else
        guitarInfo.setText ("In a DAW, put SIDstring on the track your guitar is recorded on (input monitoring on). "
                            "The DAW chooses the input and the buffer size: 64-128 samples keeps the C64 tight.",
                            juce::dontSendNotification);
    loadSettings();
    showFound (proc.link().findState());
}

void SetupPage::loadSettings()
{
    auto s = proc.link().getSettings();
    host.setText (s.host, false);
    password.setText (s.password, false);
    via.setSelected (s.transport == "http" ? 1 : 0);
    video.setSelected (s.video == "NTSC" ? 1 : 0);
    voices.setSelected (s.voices == "24" ? 1 : s.voices == "30" ? 2 : 0);
}

void SetupPage::pushSettings()
{
    auto s = proc.link().getSettings();
    s.host = host.getText().trim();
    s.password = password.getText();
    s.transport = via.selected() == 1 ? "http" : "dma";
    s.video = video.selected() == 1 ? "NTSC" : "PAL";
    s.voices = voices.selected() == 1 ? "24" : voices.selected() == 2 ? "30" : "mapped";
    s.enabled = true;
    proc.link().setSettings (s);
}

void SetupPage::autoFindIfNeeded()
{
    auto s = proc.link().getSettings();
    if (! s.setupDone && s.host.trim().isEmpty() && ! proc.link().findState().running)
    {
        autoUse = true;
        startFind();
    }
}

void SetupPage::startFind()
{
    proc.link().startFind();
    findWasRunning = true;
    showFound (proc.link().findState());
}

void SetupPage::showFound (const C64Link::FindState& f)
{
    if (f.found != found)
    {
        found = f.found;
        foundButtons.clear();
        for (auto& d : found)
        {
            auto b = std::make_unique<juce::TextButton>();
            b->setButtonText (juce::String (d.hostname.empty() ? d.ip : d.hostname) + "   " + juce::String (d.ip)
                              + (d.locked ? juce::String ("  (password protected)") : kDot + "firmware " + juce::String (d.firmware)));
            b->onClick = [this, d] {
                host.setText (d.ip, false);
                pushSettings();
                if (d.locked) { showMore = true; resized(); password.grabKeyboardFocus(); }
            };
            addAndMakeVisible (*b);
            foundButtons.push_back (std::move (b));
        }
        resized();
    }
    if (f.running)
        findText.setText ("Searching your network... " + juce::String (f.progress) + "%", juce::dontSendNotification);
    else if (f.finished && found.empty() && f.lanBlocked && ! lanAllowedNow)
        findText.setText ("Nothing found: " + localnet::hint(), juce::dontSendNotification);
    else if (f.finished && found.empty())
        findText.setText ("No C64 Ultimate found. Is it on this network, with Web Remote Control on "
                          "(C64U menu > Network Settings)? You can also type its address.", juce::dontSendNotification);
    else if (f.finished)
        findText.setText ("Found on your network:", juce::dontSendNotification);
    else
        findText.setText ("Press Find to search your network, or type the address shown in the C64U's network menu.",
                          juce::dontSendNotification);
    find.setEnabled (! f.running);
}

void SetupPage::refresh (const LinkStatus& st)
{
    lanAllowedNow = st.state == LinkStatus::State::connected;
    auto f = proc.link().findState();
    showFound (f);
    if (findWasRunning && f.finished)
    {
        findWasRunning = false;
        if (autoUse && f.found.size() == 1 && ! f.found[0].locked && host.getText().trim().isEmpty())
        {
            host.setText (f.found[0].ip, false);   // first run, exactly one: just use it
            pushSettings();
        }
        autoUse = false;
    }
    auto s = proc.link().getSettings();
    if (! host.hasKeyboardFocus (true) && host.getText().trim() != s.host)
        host.setText (s.host, false);
    more.setButtonText (showMore ? "Fewer settings" : "More settings");
    more.getProperties().set ("disclosure", showMore ? -1 : 1);

    juce::String info = st.message;
    if (st.state == LinkStatus::State::connected)
    {
        info << "\n" << st.sids;
        info << "\nWrites / s " << (int) st.writesPerSec << kDot << "errors " << st.errors;
    }
    if (st.audio.isNotEmpty())
        info << "\n" << st.audio;
    c64Info.setText (info, juce::dontSendNotification);
    auto m = proc.link().matchState();
    matchSids.setButtonText (m.running ? "Stop" : "Match the SIDs");
    matchSids.setEnabled (m.possible || m.running);
    matchInfo.setText (m.text, juce::dontSendNotification);
    matchInfo.setTooltip (m.tip);
    matchInfo.setColour (juce::Label::textColourId, m.problem && ! m.running ? warn : soft);
    c64Info.setColour (juce::Label::textColourId, st.sidsProblem || st.state == LinkStatus::State::lockedOut ? warn : soft);
    bool blocked = st.state != LinkStatus::State::connected && st.lanBlocked;
    if (blocked != lanBlocked)
    {
        lanBlocked = blocked;
        openLanSettings.setVisible (blocked);
        resized();
    }
}

void SetupPage::paint (juce::Graphics&) {}

void SetupPage::resized()
{
    auto r = getLocalBounds().reduced (20, 16);
    int w = (r.getWidth() - 12) * 9 / 20;
    c64.setBounds (r.removeFromLeft (w));
    r.removeFromLeft (12);
    guitar.setBounds (r);

    auto c = c64.content();
    addressLabel.setBounds (c.removeFromTop (16));
    c.removeFromTop (4);
    auto row = c.removeFromTop (36);
    find.setBounds (row.removeFromRight (76));
    row.removeFromRight (6);
    host.setBounds (row);
    c.removeFromTop (8);
    std::initializer_list<juce::Component*> extra { &passwordLabel, &password, &viaLabel, &via, &videoLabel, &video, &voicesLabel, &voices };
    {   // Match the SIDs, at the bottom of the card
        auto m = c.removeFromBottom (62);
        matchSids.setBounds (m.removeFromLeft (140).removeFromTop (34));
        m.removeFromLeft (10);
        matchInfo.setBounds (m);
        c.removeFromBottom (8);
    }
    if (lanBlocked)
    {
        openLanSettings.setBounds (c.removeFromBottom (32));
        c.removeFromBottom (8);
    }
    if (! showMore)
    {
        for (auto* comp : extra)
            comp->setVisible (false);
        findText.setVisible (true);
        findText.setBounds (c.removeFromTop (foundButtons.empty() ? 52 : 20));
        for (auto& b : foundButtons)
        {
            b->setVisible (c.getHeight() >= 40);
            b->setBounds (c.removeFromTop (40));
            c.removeFromTop (4);
        }
        c.removeFromTop (4);
        more.setBounds (c.removeFromTop (24));
        c.removeFromTop (8);
        c64Info.setBounds (c);
    }
    else
    {
        findText.setVisible (false);
        for (auto& b : foundButtons)
            b->setVisible (false);
        for (auto* comp : extra)
            comp->setVisible (true);
        more.setBounds (c.removeFromTop (24));
        c.removeFromTop (6);
        place (c, passwordLabel, password);
        place (c, voicesLabel, voices, 30);
        auto halves = c.removeFromTop (50);
        auto left = halves.removeFromLeft (halves.getWidth() / 2 - 4);
        halves.removeFromLeft (8);
        place (left, viaLabel, via, 30);
        place (halves, videoLabel, video, 30);
        c64Info.setBounds (c);
    }

    c = guitar.content();
    guitarInfo.setBounds (c.removeFromTop (54));
    c.removeFromTop (6);
    if (devices != nullptr)
        devices->setBounds (c);
}

// ---------------------------------------------------------------- Play

// ---------------------------------------------------------------- note readout

namespace {
juce::String midiName (int note)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[((note % 12) + 12) % 12]) + juce::String (note / 12 - 1);
}
} // namespace

void NoteReadout::set (const SidStringProcessor::Heard& h, bool isOn)
{
    // the last pitch stays up a moment after the note ends, so it can be read
    if (h.hz > 0.0f)
    {
        const double m = 69.0 + 12.0 * std::log2 (h.hz / 440.0);
        hz = h.hz;
        cents = (float) ((m - std::round (m)) * 100.0);
        holdTicks = 20;
    }
    else if (holdTicks > 0 && --holdTicks == 0)
        hz = 0.0f;
    sidNote = h.sidNote;
    synthOn = isOn;
    repaint();
}

void NoteReadout::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (field);
    g.fillRoundedRectangle (r, 8.0f);
    r.reduce (14.0f, 8.0f);

    auto left = r.removeFromLeft (r.getWidth() * 0.55f);
    auto noteArea = left.removeFromLeft (84.0f);
    g.setColour (hz > 0.0f ? bright : dim);
    g.setFont (ui::font (30.0f, true));
    juce::String name = "-";
    if (hz > 0.0f)
        name = midiName ((int) std::lround (69.0 + 12.0 * std::log2 (hz / 440.0)));
    g.drawText (name, noteArea, juce::Justification::centredLeft);

    // a tuner needle: -50 .. +50 cents
    auto bar = left.withSizeKeepingCentre (left.getWidth(), 22.0f);
    auto line = bar.withSizeKeepingCentre (bar.getWidth(), 2.0f);
    g.setColour (border);
    g.fillRect (line);
    g.fillRect (juce::Rectangle<float> (bar.getCentreX() - 1.0f, bar.getY() + 3.0f, 2.0f, bar.getHeight() - 6.0f));
    if (hz > 0.0f)
    {
        const float x = bar.getX() + bar.getWidth() * (0.5f + juce::jlimit (-50.0f, 50.0f, cents) / 100.0f);
        g.setColour (std::abs (cents) < 10.0f ? on : accent);
        g.fillRoundedRectangle (x - 3.0f, bar.getY(), 6.0f, bar.getHeight(), 3.0f);
    }
    g.setColour (dim);
    g.setFont (ui::font (ui::type::small));
    g.drawText (hz > 0.0f ? (cents >= 0 ? "+" : "") + juce::String (juce::roundToInt (cents)) + " cents" : juce::String ("Pick a string"),
                left.removeFromBottom (16.0f).translated (0.0f, 6.0f), juce::Justification::centred);

    r.removeFromLeft (14.0f);
    g.setColour (dim);
    g.drawText ("The SID plays", r.removeFromTop (r.getHeight() * 0.4f), juce::Justification::bottomLeft);
    g.setColour (sidNote >= 0 ? accent : dim);
    g.setFont (ui::font (22.0f, true));
    g.drawText (! synthOn ? juce::String ("Off") : sidNote >= 0 ? midiName (sidNote) : juce::String ("-"), r, juce::Justification::centredLeft);
}

// ---------------------------------------------------------------- play page

PlayPage::PlayPage (SidStringProcessor& p)
    : proc (p), dryAttachment (p.apvts, "dry", dry)
{
    for (auto* c : { &input, &c64, &synth })
        addAndMakeVisible (*c);
    addAndMakeVisible (meter);
    addAndMakeVisible (outMeter);
    for (auto* l : { &inLabel, &outLabel })
    {
        l->setFont (ui::font (ui::type::small, true));
        l->setColour (juce::Label::textColourId, dim);
        l->setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (*l);
    }
    inLabel.setTooltip ("Your guitar, as SIDstring hears it");
    outLabel.setTooltip ("What SIDstring sends to your audio interface: the dry guitar plus the C64U's stream");
    for (auto* l : { &meterInfo, &c64Info, &synthInfo })
    {
        styleLabel (*l, soft);
        addAndMakeVisible (*l);
    }
    dryLabel.setFont (ui::font (ui::type::small));
    dryLabel.setColour (juce::Label::textColourId, dim);
    dryLabel.setBorderSize ({});
    addAndMakeVisible (dryLabel);
    dry.setTextValueSuffix (" %");
    dry.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 24);
    dry.setTooltip ("How much of your guitar itself SIDstring plays out (0 % = only the C64, when Stream C64U audio is on)");
    addAndMakeVisible (dry);

    testNote.setTooltip ("Plays a short A on the first SID voice: checks the way to the C64U without a guitar");
    testNote.getProperties().set ("border", (int) selBorder.getARGB());
    testNote.setColour (juce::TextButton::buttonColourId, selBg);
    testNote.setColour (juce::TextButton::textColourOffId, selText);
    testNote.onClick = [this] { proc.link().testNote(); };
    addAndMakeVisible (testNote);
    goToSetup.onClick = [this] { if (onGoToSetup) onGoToSetup(); };
    addAndMakeVisible (goToSetup);

    inputLabel.setFont (ui::font (ui::type::small));
    inputLabel.setColour (juce::Label::textColourId, dim);
    inputLabel.setBorderSize ({});
    addAndMakeVisible (inputLabel);
    inputChoice.setTooltip ("Which input your guitar is on. Auto takes the one that is clearly louder while the SID is "
                            "quiet, and shows which; choose the input yourself when the other carries something else, "
                            "such as the C64U's own audio out");
    inputAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("input"),
                                                                   [this] (float v) { inputChoice.setSelected (juce::roundToInt (v)); });
    inputChoice.onChange = [this] (int i) { inputAttachment->setValueAsCompleteGesture ((float) i); };
    inputAttachment->sendInitialUpdate();
    addAndMakeVisible (inputChoice);

    c64AudioLabel.setFont (ui::font (ui::type::small));
    c64AudioLabel.setColour (juce::Label::textColourId, dim);
    c64AudioLabel.setBorderSize ({});
    addAndMakeVisible (c64AudioLabel);
    c64Audio.setTooltip ("Mono: the C64's sound in the middle, in Stream C64U audio and on the C64U's own audio out "
                         "(SIDstring sets the SIDs' pans in the C64U's Audio Mixer to Center while connected, and puts "
                         "them back after). Each note plays on the next SID, so in Stereo single notes jump from side "
                         "to side");
    c64AudioAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("c64audio"),
                                                                      [this] (float v) { c64Audio.setSelected (juce::roundToInt (v)); });
    c64Audio.onChange = [this] (int i) { c64AudioAttachment->setValueAsCompleteGesture ((float) i); };
    c64AudioAttachment->sendInitialUpdate();
    addAndMakeVisible (c64Audio);

    humLabel.setFont (ui::font (ui::type::small));
    humLabel.setColour (juce::Label::textColourId, dim);
    humLabel.setBorderSize ({});
    addAndMakeVisible (humLabel);
    hum.setTooltip ("A pickup facing computer monitors or near lights hums at the mains frequency (60 Hz in the "
                    "Americas, 50 Hz in most other places), and the buzz can hide your picks. This makes the pick "
                    "detection ignore it. Your dry guitar is not filtered");
    humAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("hum"),
                                                                 [this] (float v) { hum.setSelected (juce::roundToInt (v)); });
    hum.onChange = [this] (int i) { humAttachment->setValueAsCompleteGesture ((float) i); };
    humAttachment->sendInitialUpdate();
    addAndMakeVisible (hum);

    // the guitar synth
    synthOn.setTooltip ("Your picking plays the C64's SIDs: each note, its bends and vibrato");
    synthAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, "synth", synthOn);
    addAndMakeVisible (synthOn);
    readout.setTooltip ("The note SIDstring hears from your guitar, how in tune it is, and the note the SID plays");
    addAndMakeVisible (readout);
    for (auto* l : { &soundLabel, &voicesLabel, &playOnLabel, &octaveLabel, &dynamicsLabel, &sensitivityLabel, &fadeLabel })
    {
        l->setFont (ui::font (ui::type::small));
        l->setColour (juce::Label::textColourId, dim);
        l->setBorderSize ({});
        addAndMakeVisible (*l);
    }
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (p.apvts.getParameter ("sound")))
        sound.addItemList (choice->choices, 1);
    soundAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, "sound", sound);
    sound.setTooltip ("The SID sound your guitar plays");
    addAndMakeVisible (sound);

    voices.setTooltip ("Mono: one SID voice. Octaves / Fifths: a second voice an octave or a fifth up. "
                       "Unison: all three voices of a SID, slightly detuned");
    voicesAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("voices"),
                                                                    [this] (float v) { voices.setSelected (juce::roundToInt (v)); });
    voices.onChange = [this] (int i) { voicesAttachment->setValueAsCompleteGesture ((float) i); };
    voicesAttachment->sendInitialUpdate();
    addAndMakeVisible (voices);

    playOn.setTooltip ("Which of the C64U's SID chips plays your notes. On one chip every note sounds the same: no two "
                       "6581s sound alike, most of all through the filter. Both: each pick goes to the next chip. "
                       "Mono always plays on one chip (SID 1 with Both). Only for the real chips in the C64U's "
                       "sockets: UltiSIDs (24 or 30 voices) all sound alike");
    playOnAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("playon"),
                                                                    [this] (float v) { playOn.setSelected (juce::roundToInt (v)); });
    playOn.onChange = [this] (int i) { playOnAttachment->setValueAsCompleteGesture ((float) i); };
    playOnAttachment->sendInitialUpdate();
    addAndMakeVisible (playOn);

    octave.setTooltip ("Play the SID this many octaves away from the guitar (from the next note)");
    octaveAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("octave"),
                                                                    [this] (float v) { octave.setSelected (juce::roundToInt (v) + 2); });
    octave.onChange = [this] (int i) { octaveAttachment->setValueAsCompleteGesture ((float) (i - 2)); };
    octaveAttachment->sendInitialUpdate();
    addAndMakeVisible (octave);

    sensitivity.setTooltip ("How readily a pick starts a note. Normal suits most pickups at any input level. High catches "
                            "a dark pickup (neck, tone rolled off) and soft picking, and may re-trigger a ringing note "
                            "now and then. Low ignores light touches and string noise");
    sensitivityAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("sensitivity"),
                                                                         [this] (float v) { sensitivity.setSelected (juce::roundToInt (v)); });
    sensitivity.onChange = [this] (int i) { sensitivityAttachment->setValueAsCompleteGesture ((float) i); };
    sensitivityAttachment->sendInitialUpdate();
    addAndMakeVisible (sensitivity);

    dynamics.setTextValueSuffix (" %");
    dynamics.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 24);
    dynamics.setTooltip ("0 %: every note at full level. 100 %: soft picks play quietly (the SID's sustain level follows the pick)");
    dynamicsAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "dynamics", dynamics);
    addAndMakeVisible (dynamics);

    fade.setTooltip ("Sound: a held note keeps the sound's level until the string stops. With the string: the SID "
                     "also fades as your string does (it never gets louder again until the next pick)");
    fadeAttachment = std::make_unique<juce::ParameterAttachment> (*p.apvts.getParameter ("fade"),
                                                                  [this] (float v) { fade.setSelected (juce::roundToInt (v)); });
    fade.onChange = [this] (int i) { fadeAttachment->setValueAsCompleteGesture ((float) i); };
    fadeAttachment->sendInitialUpdate();
    addAndMakeVisible (fade);
    if (proc.testInputName().isNotEmpty())
        meterInfo.setText ("Test input: " + juce::File (proc.testInputName()).getFileName() + " (looped)", juce::dontSendNotification);
}

void PlayPage::tickMeter()
{
    meter.set (proc.takeMeter());
    outMeter.set (proc.takeOutputMeter());
    readout.set (proc.heard(), synthOn.getToggleState());
    inputLabel.setText (inputHint(), juce::dontSendNotification);
    if (proc.testInputName().isEmpty())
    {
        auto h = meter.heldPeakDb();
        meterInfo.setText (h <= -59.0f ? juce::String ("No signal. Is the guitar's volume up, and the right input chosen in Setup?")
                           : h > -3.0f ? juce::String ("Too hot: turn the interface's input gain down (peaks around -12 dB are best)")
                           : h < -30.0f ? juce::String ("Quiet: turn the interface's input gain up (peaks around -12 dB are best)")
                                        : "Peaks " + juce::String (h, 1) + " dB: a good level",
                           juce::dontSendNotification);
    }
}

/// "Guitar on", plus what it can't show by itself: an input switched off in the standalone's
/// audio settings (it arrives as silence, so the choice seems to do nothing), or which input Auto
/// is hearing.
juce::String PlayPage::inputHint() const
{
    juce::String t ("Guitar on");
    int active = proc.getTotalNumInputChannels();
    juce::BigInteger enabled;
    enabled.setRange (0, active, true);
    if (auto* dm = standalone::deviceManager())
        if (auto* dev = dm->getCurrentAudioDevice())
        {
            enabled = dev->getActiveInputChannels();
            active = enabled.countNumberOfSetBits();
        }
    if (active < 2 && proc.getTotalNumInputChannels() > 1)
    {
        const int off = enabled[0] ? 2 : 1;
        return t + " (Input " + juce::String (off) + " is off: turn it on in Setup's audio settings to use it)";
    }
    if (inputChoice.selected() == 0 && active > 1)
        return t + " (Auto is hearing Input " + juce::String (proc.hearingInput() + 1) + ")";
    return t;
}

void PlayPage::refresh (const LinkStatus& st)
{
    connected = st.state == LinkStatus::State::connected;
    juce::String info = connected ? st.message + "\n" + st.sids : (st.message.isNotEmpty() ? st.message : juce::String ("Not connected"));
    if (st.audio.isNotEmpty())
        info << "\n" << st.audio;
    else if (connected)
        info << "\nTurn on Stream C64U audio (top right) to hear the C64 here, or listen to its audio out.";
    c64Info.setText (info, juce::dontSendNotification);
    testNote.setEnabled (connected);
    goToSetup.setVisible (! connected);
    // Play on picks between real chips; UltiSIDs (24 / 30 voices, or mapped by the C64U) all sound alike
    const bool chips = ! connected || st.realChips;
    playOn.setEnabled (chips);
    playOn.setAlpha (chips ? 1.0f : 0.45f);
    playOnLabel.setText (chips ? "Play on" : "Play on: real SIDs only", juce::dontSendNotification);
    streaming = st.audio.isNotEmpty();
    updateSynthInfo();
}

void PlayPage::updateSynthInfo()
{
    juce::String t;
    if (! connected)
        t << "Connect to your C64 Ultimate (Setup) to hear the SID play.\n";
    const int block = proc.getBlockSize();
    const double rate = proc.getSampleRate();
    if (block > 128 && rate > 0)
        t << "Audio buffer: " << block << " samples (" << juce::String (1000.0 * block / rate, 1) << " ms each way). "
          << (proc.isStandalone() ? "128 or 64 in Setup makes the SID answer sooner.\n" : "A smaller buffer in your DAW makes the SID answer sooner.\n");
    if (streaming)
        t << "Stream C64U audio adds about 70 ms. For playing, listen to the C64U's own audio out: into your "
             "interface's other input with direct monitoring on (and Guitar on set to your guitar's input).";
    else if (t.isEmpty())
        t << "Low strings take about 25 ms to recognise, high strings under 10 ms.";
    synthInfo.setText (t.trim(), juce::dontSendNotification);
}

void PlayPage::paint (juce::Graphics&) {}

void PlayPage::resized()
{
    auto r = getLocalBounds().reduced (20, 16);
    auto left = r.removeFromLeft ((r.getWidth() - 12) / 2);
    r.removeFromLeft (12);
    synth.setBounds (r);
    input.setBounds (left.removeFromTop (352));
    left.removeFromTop (12);
    c64.setBounds (left);

    auto c = input.content();
    auto row = c.removeFromTop (52);
    inLabel.setBounds (row.removeFromLeft (36).withTrimmedBottom (16));
    meter.setBounds (row);
    c.removeFromTop (4);
    row = c.removeFromTop (44);
    outLabel.setBounds (row.removeFromLeft (36).withTrimmedBottom (16));
    outMeter.setBounds (row);
    c.removeFromTop (4);
    meterInfo.setBounds (c.removeFromTop (20));
    c.removeFromTop (12);
    place (c, dryLabel, dry, 28);
    place (c, inputLabel, inputChoice, 30);
    place (c, humLabel, hum, 30);

    c = c64.content();
    auto buttons = c.removeFromBottom (34);
    testNote.setBounds (buttons.removeFromLeft (130));
    buttons.removeFromLeft (8);
    goToSetup.setBounds (buttons.removeFromLeft (130));
    c.removeFromBottom (12);
    auto mono = c.removeFromBottom (30);
    c64AudioLabel.setBounds (mono.removeFromLeft (84));
    c64Audio.setBounds (mono.removeFromLeft (240));
    c.removeFromBottom (10);
    c64Info.setBounds (c);

    c = synth.content();
    synthOn.setBounds (c.removeFromTop (26).removeFromLeft (200));
    c.removeFromTop (8);
    readout.setBounds (c.removeFromTop (64));
    c.removeFromTop (12);
    place (c, soundLabel, sound, 30);
    place (c, voicesLabel, voices, 30);
    {   // Play on and Octave side by side
        auto pair = c.removeFromTop (16 + 4 + 30 + 10);
        auto half = pair.removeFromLeft ((pair.getWidth() - 16) / 2);
        pair.removeFromLeft (16);
        place (half, playOnLabel, playOn, 30);
        place (pair, octaveLabel, octave, 30);
    }
    place (c, sensitivityLabel, sensitivity, 30);
    place (c, dynamicsLabel, dynamics, 28);
    place (c, fadeLabel, fade, 30);
    synthInfo.setBounds (c);
}

// ---------------------------------------------------------------- frame

SidStringEditor::SidStringEditor (SidStringProcessor& p)
    : AudioProcessorEditor (p), proc (p), play (p), setup (p)
{
    ui::loadSavedTheme();
    laf.applyPalette();
    setLookAndFeel (&laf);

    for (auto* t : { &playTab, &setupTab })
    {
        t->getProperties().set ("border", 0);
        t->setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        t->setColour (juce::TextButton::buttonOnColourId, selBg);
        t->getProperties().set ("borderOn", (int) selBorder.getARGB());
        t->setColour (juce::TextButton::textColourOffId, dim);
        addAndMakeVisible (*t);
    }
    playTab.onClick = [this] { showTab (Tab::play); };
    setupTab.onClick = [this] { showTab (Tab::setup); };

    statusPill.setTooltip ("Connection. Click for Setup.");
    statusPill.onClick = [this] { showTab (Tab::setup); };
    statusPill.setColour (juce::TextButton::buttonColourId, panel);
    statusPill.getProperties().set ("border", (int) panel.getARGB());
    statusPill.getProperties().set ("padLeft", 18);
    addAndMakeVisible (statusPill);

    stream.setColour (juce::ToggleButton::textColourId, headerDim);
    // the switch's usual tracks vanish into a header of (nearly) the same colour, as in SIDwire
    auto nearHeader = [] (juce::Colour c) {
        auto d = [] (juce::uint8 a, juce::uint8 b) { return std::abs ((int) a - (int) b); };
        return d (c.getRed(), headerBg.getRed()) + d (c.getGreen(), headerBg.getGreen()) + d (c.getBlue(), headerBg.getBlue()) < 60;
    };
    if (nearHeader (border))
        stream.setColour (juce::ToggleButton::tickDisabledColourId, field);
    if (nearHeader (switchOn))
        stream.setColour (juce::ToggleButton::tickColourId, on);
    stream.setTooltip ("Play the C64U's own audio out of SIDstring, streamed over the network (adds about 40 ms). "
                       "The C64U streams to one app at a time, so this takes the stream over from any other.");
    stream.onClick = [this] {
        auto s = proc.link().getSettings();
        s.hearC64 = stream.getToggleState();
        proc.link().setSettings (s);
    };
    addAndMakeVisible (stream);

    silence.setTooltip ("Stop every note on the C64 now");
    silence.setColour (juce::TextButton::buttonColourId, juce::Colours::white);
    silence.setColour (juce::TextButton::textColourOffId, headerBg);
    silence.getProperties().set ("border", (int) juce::Colours::white.getARGB());
    silence.onClick = [this] { proc.link().silence(); };
    addAndMakeVisible (silence);

    play.onGoToSetup = [this] { showTab (Tab::setup); };
    addChildComponent (play);
    addChildComponent (setup);
    setSize (kWidth, kHeight);
    showTab (proc.link().getSettings().setupDone ? Tab::play : Tab::setup);
    timerCallback();
    startTimerHz (30);
}

SidStringEditor::~SidStringEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void SidStringEditor::showTab (Tab t)
{
    tab = t;
    play.setVisible (t == Tab::play);
    setup.setVisible (t == Tab::setup);
    playTab.setToggleState (t == Tab::play, juce::dontSendNotification);
    setupTab.setToggleState (t == Tab::setup, juce::dontSendNotification);
    if (t == Tab::setup)
        setup.autoFindIfNeeded();
}

void SidStringEditor::timerCallback()
{
    if (tab == Tab::play)
        play.tickMeter();
    if (++ticks % 2 != 0)
        return;   // the rest at 15 Hz
    shown = proc.link().status();
    auto s = proc.link().getSettings();
    juce::String pill;
    switch (shown.state)
    {
        case LinkStatus::State::connected:
            pill = "Connected" + kDot + s.host.trim() + kDot + (shown.via.startsWith ("DMA") ? "DMA" : "HTTP");
            break;
        case LinkStatus::State::retrying:  pill = "Can't reach " + s.host.trim(); break;
        case LinkStatus::State::lockedOut: pill = "In use by another app"; break;
        case LinkStatus::State::idle:      pill = "Not connected"; break;
    }
    statusPill.setButtonText (pill);
    stream.setToggleState (s.hearC64, juce::dontSendNotification);
    if (tab == Tab::play)
        play.refresh (shown);
    else
        setup.refresh (shown);
    repaint (statusPill.getBounds().expanded (2));
}

void SidStringEditor::paint (juce::Graphics& g)
{
    g.fillAll (bg);
    g.setColour (headerBg);
    g.fillRect (0, 0, getWidth(), 56);
    g.setColour (headerText);
    g.setFont (ui::font (ui::type::title, true));
    g.drawText ("SIDstring", 20, 0, 120, 56, juce::Justification::centredLeft);
    auto tabs = playTab.getBounds().getUnion (setupTab.getBounds()).expanded (3).toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (tabs, 8.0f);
    g.setColour (divider);
    g.fillRect (0, 56, getWidth(), 1);
}

void SidStringEditor::paintOverChildren (juce::Graphics& g)
{
    auto b = statusPill.getBounds();
    juce::Colour dot = shown.state == LinkStatus::State::connected ? on
                     : shown.state == LinkStatus::State::retrying ? err
                     : shown.state == LinkStatus::State::lockedOut ? warn : label;
    g.setColour (dot);
    g.fillEllipse ((float) b.getX() + 12.0f, (float) b.getCentreY() - 4.0f, 8.0f, 8.0f);
}

void SidStringEditor::resized()
{
    auto head = getLocalBounds().removeFromTop (56).reduced (20, 0);
    head.removeFromLeft (130);
    auto tabs = head.removeFromLeft (150).withSizeKeepingCentre (150, 30);
    playTab.setBounds (tabs.removeFromLeft (75));
    setupTab.setBounds (tabs);
    silence.setBounds (head.removeFromRight (90).withSizeKeepingCentre (90, 32));
    head.removeFromRight (16);
    stream.setBounds (head.removeFromRight (172).withSizeKeepingCentre (172, 32));
    head.removeFromRight (12);
    int pillW = juce::jmin (260, head.getWidth());
    statusPill.setBounds (head.removeFromRight (pillW).withSizeKeepingCentre (pillW, 32));
    auto body = getLocalBounds().withTrimmedTop (57);
    play.setBounds (body);
    setup.setBounds (body);
}
