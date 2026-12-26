// The SIDstring window: a header (title, Play / Setup tabs, connection status, Stream C64U
// audio, Silence) over the Play or the Setup page. Opens on Setup until it has connected once.
// Built like SIDwire's editor, with the same look (appkit/Ui).
#pragma once

#include "PluginProcessor.h"
#include "StandaloneHooks.h"
#include "Ui.h"

#include <juce_audio_utils/juce_audio_utils.h>

/// The guitar input's level: a horizontal bar, RMS filled and the peak as a line with a hold.
class LevelMeter : public juce::Component
{
public:
    void set (const SidStringProcessor::Meter&);
    void paint (juce::Graphics&) override;
    float heldPeakDb() const { return holdDb; }
private:
    float rmsDb = -100.0f, peakDb = -100.0f, holdDb = -100.0f;
    int holdTicks = 0, clipTicks = 0;
};

/// What the tracker hears: the note, a tuner needle (cents), and the note the SID plays.
class NoteReadout : public juce::Component, public juce::SettableTooltipClient
{
public:
    void set (const SidStringProcessor::Heard&, bool synthOn);
    void paint (juce::Graphics&) override;
private:
    float hz = 0.0f, cents = 0.0f;
    int sidNote = -1, holdTicks = 0;
    bool synthOn = true;
};

class SetupPage : public juce::Component
{
public:
    explicit SetupPage (SidStringProcessor&);
    void refresh (const LinkStatus&);
    void autoFindIfNeeded();
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void loadSettings();
    void pushSettings();
    void startFind();
    void showFound (const C64Link::FindState&);

    SidStringProcessor& proc;
    ui::Card c64 { "Your C64 Ultimate" }, guitar { "Your guitar" };
    juce::Label addressLabel { {}, "Address" }, passwordLabel { {}, "Network password" }, viaLabel { {}, "Send via" },
                videoLabel { {}, "Video" }, voicesLabel { {}, "Voices" }, findText, c64Info, guitarInfo;
    juce::TextEditor host, password;
    juce::TextButton find { "Find" }, more, openLanSettings { "Open Settings" }, matchSids { "Match the SIDs" };
    juce::Label matchInfo;
    std::vector<std::unique_ptr<juce::TextButton>> foundButtons;
    std::vector<msid::FoundDevice> found;
    ui::Segmented via { { "DMA", "HTTP" } }, video { { "PAL", "NTSC" } }, voices { { "As mapped", "24 voices", "30 voices" } };
    std::unique_ptr<juce::AudioDeviceSelectorComponent> devices;   // standalone app only
    bool showMore = false, findWasRunning = false, autoUse = false, lanBlocked = false, lanAllowedNow = false;
};

class PlayPage : public juce::Component
{
public:
    explicit PlayPage (SidStringProcessor&);
    void refresh (const LinkStatus&);
    void tickMeter();
    void resized() override;
    void paint (juce::Graphics&) override;
    std::function<void()> onGoToSetup;

private:
    void updateSynthInfo();
    juce::String inputHint() const;

    SidStringProcessor& proc;
    ui::Card input { "Guitar in" }, c64 { "C64 Ultimate" }, synth { "Guitar synth" };
    LevelMeter meter, outMeter;
    juce::Label inLabel { {}, "In" }, outLabel { {}, "Out" }, meterInfo, dryLabel { {}, "Dry guitar in the output" }, c64Info;
    juce::Slider dry { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::AudioProcessorValueTreeState::SliderAttachment dryAttachment;
    juce::Label inputLabel { {}, "Guitar on" };
    ui::Segmented inputChoice { { "Auto", "Input 1", "Input 2" } };
    std::unique_ptr<juce::ParameterAttachment> inputAttachment;
    juce::Label humLabel { {}, "Hum filter: mains buzz from monitors or lights" };
    ui::Segmented hum { { "Off", "50 Hz", "60 Hz" } };
    std::unique_ptr<juce::ParameterAttachment> humAttachment;
    juce::TextButton testNote { "Test note" }, goToSetup { "Go to Setup" };
    juce::Label c64AudioLabel { {}, "C64 audio" };
    ui::Segmented c64Audio { { "Mono", "Stereo" } };
    std::unique_ptr<juce::ParameterAttachment> c64AudioAttachment;

    juce::ToggleButton synthOn { "Play the C64" };
    NoteReadout readout;
    juce::Label soundLabel { {}, "Sound" }, voicesLabel { {}, "Voices" }, playOnLabel { {}, "Play on" }, octaveLabel { {}, "Octave" },
                dynamicsLabel { {}, "Dynamics: how much your picking sets the level" }, synthInfo;
    juce::ComboBox sound;
    ui::Segmented voices { { "Mono", "Octaves", "Fifths", "Unison" } }, octave { { "-2", "-1", "0", "+1", "+2" } };
    ui::Segmented playOn { { "SID 1", "SID 2", "Both" } };
    std::unique_ptr<juce::ParameterAttachment> playOnAttachment;
    juce::Label sensitivityLabel { {}, "Pick sensitivity: High for soft picking" };
    ui::Segmented sensitivity { { "Low", "Normal", "High" } };
    juce::Slider dynamics { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::Label fadeLabel { {}, "Fade: the sound's own, or with the string" };
    ui::Segmented fade { { "Sound", "With the string" } };
    std::unique_ptr<juce::ParameterAttachment> fadeAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> synthAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> soundAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> dynamicsAttachment;
    std::unique_ptr<juce::ParameterAttachment> voicesAttachment, octaveAttachment, sensitivityAttachment;
    bool connected = false, streaming = false;
};

class SidStringEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SidStringEditor (SidStringProcessor&);
    ~SidStringEditor() override;

    enum class Tab { play, setup };
    static constexpr int kWidth = 900, kHeight = 668;
    void showTab (Tab);

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    SidStringProcessor& proc;
    ui::LookAndFeel laf;
    juce::TooltipWindow tooltips { this, 600 };
    juce::TextButton playTab { "Play" }, setupTab { "Setup" }, statusPill, silence { "Silence" };
    juce::ToggleButton stream { "Stream C64U audio" };
    PlayPage play;
    SetupPage setup;
    Tab tab = Tab::setup;
    LinkStatus shown;
    int ticks = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SidStringEditor)
};
