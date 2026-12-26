// SIDstring's own standalone app (JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP), adapted from SIDwire's:
// JUCE's audio engine for standalone plugins (StandalonePluginHolder) in a plain window, with
// Setup choosing the audio device. Unlike SIDwire it needs its audio input, so the holder's
// feedback-protection input mute is switched off (a guitar can't feed back).
//
// Settings: ~/Library/Application Support/SIDstring.settings.
#include "PluginEditor.h"      // ours first: the plugin-client headers below change the namespace context
#include "Migration.h"
#include "StandaloneHooks.h"
#include "Ui.h"

#include <juce_core/system/juce_TargetPlatform.h>
#include <juce_audio_plugin_client/detail/juce_CheckSettingMacros.h>
#include <juce_audio_plugin_client/detail/juce_IncludeSystemHeaders.h>
#include <juce_audio_plugin_client/detail/juce_IncludeModuleHeaders.h>
#include <juce_audio_plugin_client/detail/juce_PluginUtilities.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

namespace {

class MainWindow final : public juce::DocumentWindow
{
public:
    MainWindow (const juce::String& name, juce::StandalonePluginHolder& h)
        : DocumentWindow (name, ui::colours::bg, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          holder (h)
    {
        setUsingNativeTitleBar (true);
        if (auto* editor = holder.processor->createEditorAndMakeActive())
            setContentNonOwned (editor, true);
        setResizable (false, false);
        centreWithSize (getWidth(), getHeight());
    }

    ~MainWindow() override
    {
        if (auto* editor = holder.processor->getActiveEditor())
        {
            clearContentComponent();
            holder.processor->editorBeingDeleted (editor);
            delete editor;
        }
    }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

private:
    juce::StandalonePluginHolder& holder;
};

class SidStringApp final : public juce::JUCEApplication
{
public:
    SidStringApp()
    {
        juce::PropertiesFile::Options options;
        options.applicationName = juce::CharPointer_UTF8 (JucePlugin_Name);
        options.filenameSuffix = ".settings";
        options.osxLibrarySubFolder = "Application Support";
        options.folderName = migration::filesFolderName();
        properties.setStorageParameters (options);
    }

    const juce::String getApplicationName() override { return juce::CharPointer_UTF8 (JucePlugin_Name); }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void anotherInstanceStarted (const juce::String&) override {}

    void initialise (const juce::String&) override
    {
        // the holder (re)loads "shouldMuteInput" (default: on) when it opens the device, which can be
        // after the microphone permission arrives: save it as off first, so the guitar is never muted
        properties.getUserSettings()->setValue ("shouldMuteInput", false);
        // two inputs: an interface's guitar input may be either one (a Scarlett 2i2's input 2, say);
        // the processor plays the louder of the two
        // (built with add(): "Array<PluginInOuts> { { 2, 2 } }" picks the initializer-list constructor
        // for the inner braces and makes two { 2 ins, 0 outs } entries: no output at all)
        juce::Array<juce::StandalonePluginHolder::PluginInOuts> channels;
        channels.add ({ 2, 2 });
        holder = std::make_unique<juce::StandalonePluginHolder> (properties.getUserSettings(), false, juce::String(), nullptr, channels);
        jassert (holder->getNumOutputChannels() == 2);
        holder->getMuteInputValue().setValue (false);   // the guitar is the point
        for (auto& d : juce::MidiInput::getAvailableDevices())
            holder->deviceManager.setMidiInputDeviceEnabled (d.identifier, false);
        standalone::deviceManager() = &holder->deviceManager;
        auto earlyLog = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_AUDIO_LOG", {});
        if (earlyLog.isNotEmpty())
        {
            juce::File (earlyLog).appendText ("before window: ");
            logOnce (earlyLog);
        }
        if (! juce::Desktop::getInstance().getDisplays().displays.isEmpty())
        {
            window = std::make_unique<MainWindow> (getApplicationName(), *holder);
            if (earlyLog.isNotEmpty())
            {
                juce::File (earlyLog).appendText ("after window: ");
                logOnce (earlyLog);
            }
            window->setVisible (true);
        }
        // SIDSTRING_AUDIO_LOG=<file>: what the audio device is doing, once a second (diagnostics)
        auto logPath = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_AUDIO_LOG", {});
        if (logPath.isNotEmpty())
            juce::Timer::callAfterDelay (1500, [this, logPath] { logAudio (logPath); });
    }

    void logAudio (const juce::String& path)
    {
        if (holder == nullptr)
            return;
        logOnce (path);
        juce::Timer::callAfterDelay (1000, [this, path] { logAudio (path); });
    }

    void logOnce (const juce::String& path)
    {
        juce::String l;
        auto& dm = holder->deviceManager;
        if (auto* d = dm.getCurrentAudioDevice())
            l << d->getTypeName() << " '" << d->getName() << "' in " << d->getActiveInputChannels().toString (2)
              << " out " << d->getActiveOutputChannels().toString (2) << " " << d->getCurrentSampleRate() << " Hz/"
              << d->getCurrentBufferSizeSamples() << " playing " << (int) d->isPlaying();
        else
            l << "no device";
        if (auto* d = dm.getCurrentAudioDevice())
            l << " outNames " << d->getOutputChannelNames().size() << " inNames " << d->getInputChannelNames().size();
        auto su = dm.getAudioDeviceSetup();
        l << " | setup out '" << su.outputDeviceName << "' defaultOut " << (int) su.useDefaultOutputChannels
          << " outChans " << su.outputChannels.toString (2) << " in '" << su.inputDeviceName << "' inChans " << su.inputChannels.toString (2);
        l << " | holder ins " << holder->getNumInputChannels() << " outs " << holder->getNumOutputChannels();
        auto* p = holder->processor.get();
        l << " | processor in " << p->getTotalNumInputChannels() << " out " << p->getTotalNumOutputChannels()
          << " suspended " << (int) p->isSuspended() << " cpu " << dm.getCpuUsage()
          << " | mute " << (int) (bool) holder->getMuteInputValue().getValue() << "\n";
        juce::File (path).appendText (l);
    }

    void shutdown() override
    {
        window = nullptr;
        standalone::deviceManager() = nullptr;
        holder = nullptr;
        properties.saveIfNeeded();
    }

    void systemRequestedQuit() override
    {
        if (holder != nullptr)
            holder->savePluginState();
        if (juce::ModalComponentManager::getInstance()->cancelAllModalComponents())
            juce::Timer::callAfterDelay (100, [] {
                if (auto* app = juce::JUCEApplicationBase::getInstance())
                    app->systemRequestedQuit();
            });
        else
            quit();
    }

private:
    juce::ApplicationProperties properties;
    std::unique_ptr<juce::StandalonePluginHolder> holder;
    std::unique_ptr<MainWindow> window;
};

} // namespace

juce::JUCEApplicationBase* juce_CreateApplication();
juce::JUCEApplicationBase* juce_CreateApplication() { return new SidStringApp(); }
