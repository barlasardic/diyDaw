#pragma once

#include "ArrangementView.h"
#include "CommandToolbar.h"
#include "Commands.h"
#include "DawLookAndFeel.h"
#include "DetailView.h"
#include "PanelDivider.h"
#include "ExportDialog.h"
#include "Engine.h"
#include "Project.h"
#include "PluginManager.h"
#include "PluginWindows.h"
#include "PreferencesPanel.h"
#include "SamplePool.h"
#include "SongPositionBar.h"
#include "TrackStrip.h"
#include "TransportBar.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <atomic>
#include <map>
#include <memory>
#include <vector>

namespace daw
{

/** Root component: owns the audio device, engine, project model and the two main views
    (arrangement and mixer, switched with Tab).

    Keyboard shortcuts: every action is a daw::commands id registered with the command
    manager; the user's key mappings are kept in the app settings ("keyMappings"). This is the
    command target for the global commands; editor commands (clipboard, selection, nudge, zoom)
    are handled by the focused editor (arrangement lanes or piano roll) and forwarded here to
    the last focused one. Letters without modifiers that no mapping uses play notes.
    Message thread only, except the audio / MIDI callbacks. */
class MainComponent : public juce::Component,
                      public juce::ApplicationCommandTarget,
                      private juce::ChangeListener,
                      private juce::FocusChangeListener,
                      private juce::AudioIODeviceCallback,
                      private juce::ValueTree::Listener,
                      private juce::MidiInputCallback,
                      private juce::Timer
{
public:
    explicit MainComponent (PluginHost::FormatSetup formats = [] (juce::AudioPluginFormatManager& m)
                            { juce::addDefaultFormatsToManager (m); });
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;

    /** Decodes files on this thread and places file i on track i at beat i * beatSpacing.
        For the --snapshot tooling; the UI path is the asynchronous drop in ArrangementView. */
    void loadFilesSynchronously (const juce::Array<juce::File>& files, double beatSpacing);

    /** Opens a project and decodes its samples on this thread (--snapshot tooling). */
    juce::Result openProjectSynchronously (const juce::File& file);

    Project& getProject() noexcept { return project; }

    // ---- file actions (asynchronous: they may ask about unsaved changes / show choosers)
    void newProject();
    void openProject();                     // shows a file chooser
    void openProject (const juce::File& file);
    void saveProject (std::function<void (bool saved)> then = {});
    void saveProjectAs (std::function<void (bool saved)> then = {});
    void showExportDialog();
    void showPluginManager();
    std::unique_ptr<PluginManager> createPluginManager();

    /** Asks to save unsaved changes, then calls quit if the user didn't cancel. */
    void requestQuit (std::function<void()> quit);

    /** "Name* - diyDaw", for the window title. */
    juce::String getDocumentTitle() const;

    juce::ApplicationCommandManager& getCommandManager() noexcept { return commandManager; }
    std::unique_ptr<PreferencesPanel> createPreferencesPanel (PreferencesPanel::Page);
    void showPreferences (PreferencesPanel::Page);

    // ApplicationCommandTarget
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands (juce::Array<juce::CommandID>&) override;
    void getCommandInfo (juce::CommandID, juce::ApplicationCommandInfo&) override;
    bool perform (const InvocationInfo&) override;

private:
    // AudioIODeviceCallback (audio thread)
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

    void timerCallback() override;

    void addTrack();
    void addMidiTrack();
    void addDrumTrack();

    // FL-style pattern mode: loop only the MIDI clip open in the piano roll (or last selected).
    void setPatternMode (bool shouldBeOn);
    juce::ValueTree getPatternClip() const;
    void updatePlaybackRange();   // loop/isolation and the position bar's range, every tick
    void play();
    void stop();

    /** The track that receives live notes (computer keyboard, MIDI input, piano roll preview):
        the selected track, if it is a MIDI track. */
    void selectTrack (juce::ValueTree track);
    void playLiveNote (int pitch, float velocity, bool isNoteOn);
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override; // MIDI thread
    void enableMidiInputs();
    bool handleComputerKeyboard (const juce::KeyPress&);
    void showFileMenu();

    // ---- commands ---------------------------------------------------------------------
    void changeListenerCallback (juce::ChangeBroadcaster*) override;   // key mappings edited
    void globalFocusChanged (juce::Component* focused) override;       // remembers the editor
    /** The editor that handles an editor command: the last focused one if it is showing and
        lists the command, else the arrangement (nullptr if neither lists it). */
    juce::ApplicationCommandTarget* editorFor (juce::CommandID);
    void movePlayheadByBars (int bars);
    void showDetailPanel();
    void selectTrackAtOffset (int offset);
    void moveSelectedTrack (int offset);
    void duplicateSelectedTrack();
    void deleteSelectedTrack();
    void toggleFullScreen();

public:
    PluginHost& getPluginHost() noexcept { return pluginHost; }

private:
    void setShowingMixer (bool shouldShowMixer);
    void syncStrips();
    void layoutStrips();
    void showError (const juce::String& title, const juce::String& message);

    /** Runs 'action' after the user saved or discarded unsaved changes (not if they cancel). */
    void confirmDiscardingChanges (std::function<void()> action);
    void updateTitle();

    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override;

    DawLookAndFeel lookAndFeel;
    juce::TooltipWindow tooltipWindow { this, 500 };

    // Declared before the views: they hold its key mappings as a key listener.
    juce::ApplicationCommandManager commandManager;
    juce::ApplicationCommandTarget* lastEditor = nullptr;
    juce::Component::SafePointer<juce::DialogWindow> preferencesWindow;

    // VST3 / LV2 hosting (formats with editors). The known-plugin list is kept in the app
    // settings folder; a plugin that crashes a scan is blacklisted via the dead-man's pedal.
    // Declared before the engine so plugin instances (held by the engine) die first.
    PluginHost pluginHost;

    Engine engine;
    SamplePool samplePool;
    static juce::File getSettingsFolder();
    void savePluginList();

    Project project { engine, samplePool };
    PluginWindows pluginWindows { project };
    juce::Component::SafePointer<juce::DialogWindow> pluginManagerWindow;
    juce::AudioDeviceManager deviceManager;

    juce::ValueTree projectState { project.getState() };
    std::unique_ptr<juce::FileChooser> fileChooser;
    juce::Component::SafePointer<juce::DialogWindow> exportWindow;
    std::unique_ptr<ExportJob> exportJob;

    TransportBar transportBar { project };
    CommandToolbar commandToolbar { *this, *commandManager.getKeyMappings() };
    ArrangementView arrangement { project };
    DetailView detail { project };
    PanelDivider detailDivider;

    // Layout remembered between sessions (app settings, not the project).
    juce::ApplicationProperties appSettings;
    int detailHeight = DetailView::preferredHeight;
    int detailHeightAtDragStart = 0;
    bool detailCollapsed = false;
    void saveLayout();
    SongPositionBar positionBar { project };
    bool patternMode = false;
    juce::ValueTree lastSelectedMidiClip;

    // Live input routing. liveTrackIndex is the engine slot of the selected MIDI track (-1 = none),
    // read by the MIDI input thread.
    juce::ValueTree selectedTrack;
    std::atomic<int> liveTrackIndex { -1 };

    // Computer MIDI keyboard (Ableton layout: A W S E D F T G Y H U J K = C..C, Z/X octave, C/V velocity).
    int keyboardOctave = 3;            // C3 = 60
    float keyboardVelocity = 0.8f;
    std::map<int, int> heldKeys;       // key code -> sounding pitch

    // Mixer view
    juce::Component mixer;
    juce::Component stripHolder;
    juce::Viewport stripViewport;
    std::vector<std::unique_ptr<TrackStrip>> strips;
    MasterStrip masterStrip { project };
    bool showingMixer = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

} // namespace daw
