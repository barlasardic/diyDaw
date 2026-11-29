#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::commands
{

/** Every keyboard-mappable action of the app. The ids are stored in the user's key-mapping
    settings, so never renumber existing entries (append new ones before 'end'). */
enum Id : juce::CommandID
{
    // transport
    playStop = 0x2000,
    goToStart,
    goToEnd,
    playheadBack,
    playheadForward,
    togglePatternMode,

    // file
    newProject,
    openProject,
    saveProject,
    saveProjectAs,
    exportAudio,
    showPreferences,
    showShortcuts,

    // edit (undo / redo are global; the rest are handled by the focused editor: arrangement
    // clips or piano roll notes)
    undo,
    redo,
    cut,
    copy,
    paste,
    duplicate,
    selectAll,
    deselectAll,
    deleteSelection,
    splitAtPlayhead,
    toggleClipLoop,
    nudgeLeft,
    nudgeRight,
    nudgeUp,
    nudgeDown,
    nudgeOctaveUp,
    nudgeOctaveDown,

    // view
    showArrangement,
    showMixer,
    toggleMixer,
    showDevices,
    showPianoRoll,
    toggleDetailTab,
    toggleDetailPanel,
    toggleFullScreen,
    zoomIn,
    zoomOut,
    zoomToFit,
    toggleFollow,

    // tracks
    addAudioTrack,
    addMidiTrack,
    addDrumTrack,
    selectPreviousTrack,
    selectNextTrack,
    moveTrackUp,
    moveTrackDown,
    duplicateTrack,
    deleteTrack,
    renameTrack,
    muteTrack,
    soloTrack,

    end
};

/** All command ids, in menu / shortcut-editor order. */
const juce::Array<juce::CommandID>& getAll();

/** Commands that act on the focused editor's selection (arrangement or piano roll). Editors
    list these as their own; MainComponent forwards them to the last focused editor. */
bool isEditorCommand (juce::CommandID);

/** Name, category, description and FL Studio-style default keys of a command. The caller sets
    the flags (enabled / ticked) afterwards. Any thread may call this, but it's only used on the
    message thread. */
void getInfo (juce::CommandID, juce::ApplicationCommandInfo&);

/** Short display text of a key press, e.g. "Ctrl+Shift+S", "Space", "Left". */
juce::String getKeyText (const juce::KeyPress&);

/** Tooltip of a button that runs a command: "Name\tKeys\nDescription" (DawLookAndFeel draws
    the name bold and the keys highlighted). The keys come from the current mappings, so they
    follow the user's edits; a non-empty 'description' replaces the command's own. */
juce::String getTooltip (juce::CommandID, const juce::KeyPressMappingSet&,
                         const juce::String& description = {});

/** Default key presses that are assigned to more than one command (should be empty). */
juce::StringArray findDefaultKeyConflicts();

} // namespace daw::commands
