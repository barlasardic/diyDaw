#include "Commands.h"

#include <map>

namespace daw::commands
{

namespace
{
    constexpr auto ctrl = juce::ModifierKeys::commandModifier;
    constexpr auto shift = juce::ModifierKeys::shiftModifier;
    constexpr auto alt = juce::ModifierKeys::altModifier;

    struct Entry
    {
        const char* name;
        const char* category;
        const char* description;
        std::vector<juce::KeyPress> keys;
        bool editor = false;
    };

    juce::KeyPress key (int code, int mods = 0) { return juce::KeyPress (code, juce::ModifierKeys (mods), 0); }

    const std::map<juce::CommandID, Entry>& entries()
    {
        using K = juce::KeyPress;
        static const std::map<juce::CommandID, Entry> table {
            { playStop,          { "Play / Stop", "Transport", "Start or stop playback", { key (K::spaceKey) } } },
            { goToStart,         { "Go to Start", "Transport", "Move the playhead to the start (of the pattern in Pattern mode)", { key (K::homeKey) } } },
            { goToEnd,           { "Go to End", "Transport", "Move the playhead to the end of the song", { key (K::endKey) } } },
            { playheadBack,      { "Playhead Back One Bar", "Transport", "Move the playhead one bar back", { key (K::leftKey, ctrl) } } },
            { playheadForward,   { "Playhead Forward One Bar", "Transport", "Move the playhead one bar forward", { key (K::rightKey, ctrl) } } },
            { togglePatternMode, { "Pattern / Song Mode", "Transport", "Switch between Pattern and Song mode", { key ('L', ctrl) } } },

            { newProject,        { "New Project", "File", "Start a new project", { key ('N', ctrl) } } },
            { openProject,       { "Open...", "File", "Open a project", { key ('O', ctrl) } } },
            { saveProject,       { "Save", "File", "Save the project", { key ('S', ctrl) } } },
            { saveProjectAs,     { "Save As...", "File", "Save the project under a new name", { key ('S', ctrl | shift) } } },
            { exportAudio,       { "Export Audio...", "File", "Render the song to an audio file", { key ('R', ctrl) } } },
            { showPreferences,   { "Preferences...", "File", "Audio settings and keyboard shortcuts", { key (K::F10Key) } } },
            { showShortcuts,     { "Keyboard Shortcuts...", "File", "Change keyboard shortcuts", {} } },

            { undo,              { "Undo", "Edit", "Undo the last edit", { key ('Z', ctrl), key ('Z', ctrl | alt) } } },
            { redo,              { "Redo", "Edit", "Redo the last undone edit", { key ('Z', ctrl | shift), key ('Y', ctrl) } } },
            { cut,               { "Cut", "Edit", "Cut the selected clips or notes", { key ('X', ctrl) }, true } },
            { copy,              { "Copy", "Edit", "Copy the selected clips or notes", { key ('C', ctrl) }, true } },
            { paste,             { "Paste", "Edit", "Paste at the playhead", { key ('V', ctrl) }, true } },
            { duplicate,         { "Duplicate", "Edit", "Duplicate the selection right after itself", { key ('B', ctrl) }, true } },
            { selectAll,         { "Select All", "Edit", "Select all clips or notes", { key ('A', ctrl) }, true } },
            { deselectAll,       { "Deselect All", "Edit", "Clear the selection", { key ('D', ctrl) }, true } },
            { deleteSelection,   { "Delete", "Edit", "Delete the selected clips, notes or automation point", { key (K::deleteKey), key (K::backspaceKey) }, true } },
            { splitAtPlayhead,   { "Split at Playhead", "Edit", "Split the selected clips at the playhead", { key ('E', ctrl) }, true } },
            { toggleClipLoop,    { "Toggle Clip Loop", "Edit", "Turn looping of the selected clips on or off", { key ('L', ctrl | shift) }, true } },
            { nudgeLeft,         { "Move Left", "Edit", "Move the selection one grid step earlier", { key (K::leftKey) }, true } },
            { nudgeRight,        { "Move Right", "Edit", "Move the selection one grid step later", { key (K::rightKey) }, true } },
            { nudgeUp,           { "Move Up", "Edit", "Transpose notes up a semitone / move clips to the track above", { key (K::upKey) }, true } },
            { nudgeDown,         { "Move Down", "Edit", "Transpose notes down a semitone / move clips to the track below", { key (K::downKey) }, true } },
            { nudgeOctaveUp,     { "Transpose Octave Up", "Edit", "Transpose the selected notes up an octave", { key (K::upKey, shift) }, true } },
            { nudgeOctaveDown,   { "Transpose Octave Down", "Edit", "Transpose the selected notes down an octave", { key (K::downKey, shift) }, true } },

            { showArrangement,   { "Show Arrangement", "View", "Show the arrangement (playlist)", { key (K::F5Key) } } },
            { showMixer,         { "Show Mixer", "View", "Show the mixer", { key (K::F9Key) } } },
            { toggleMixer,       { "Arrangement / Mixer", "View", "Switch between the arrangement and the mixer", { key (K::tabKey) } } },
            { showDevices,       { "Show Devices", "View", "Show the selected track's devices in the bottom panel", { key (K::F6Key) } } },
            { showPianoRoll,     { "Show Piano Roll", "View", "Show the selected MIDI clip in the bottom panel", { key (K::F7Key) } } },
            { toggleDetailTab,   { "Clip / Device Tab", "View", "Switch the bottom panel between Clip and Device", { key (K::tabKey, shift) } } },
            { toggleDetailPanel, { "Show / Hide Bottom Panel", "View", "Open or close the bottom panel", { key (K::F12Key) } } },
            { toggleFullScreen,  { "Full Screen", "View", "Toggle full-screen mode", { key (K::F11Key) } } },
            { zoomIn,            { "Zoom In", "View", "Zoom in (arrangement or piano roll)", { key (K::pageUpKey), key ('=', ctrl), key (K::numberPadAdd) }, true } },
            { zoomOut,           { "Zoom Out", "View", "Zoom out (arrangement or piano roll)", { key (K::pageDownKey), key ('-', ctrl), key (K::numberPadSubtract) }, true } },
            { zoomToFit,         { "Zoom to Fit", "View", "Show the whole song (or the whole clip in the piano roll)", { key ('0', ctrl) }, true } },
            { toggleFollow,      { "Follow Playhead", "View", "Scroll the arrangement with the playhead while playing", { key ('F', ctrl | shift) } } },

            { addAudioTrack,     { "New Audio Track", "Track", "Add an audio track", { key ('T', ctrl) } } },
            { addMidiTrack,      { "New MIDI Track", "Track", "Add a MIDI track with a synth", { key ('T', ctrl | shift) } } },
            { addDrumTrack,      { "New Drum Track", "Track", "Add a drum track with a drum rack", { key ('T', ctrl | alt) } } },
            { selectPreviousTrack, { "Select Previous Track", "Track", "Select the track above", { key (K::upKey, alt) } } },
            { selectNextTrack,   { "Select Next Track", "Track", "Select the track below", { key (K::downKey, alt) } } },
            { moveTrackUp,       { "Move Track Up", "Track", "Move the selected track up", { key (K::upKey, ctrl | alt) } } },
            { moveTrackDown,     { "Move Track Down", "Track", "Move the selected track down", { key (K::downKey, ctrl | alt) } } },
            { duplicateTrack,    { "Duplicate Track", "Track", "Duplicate the selected track with its clips and devices", { key ('B', ctrl | shift) } } },
            { deleteTrack,       { "Delete Track", "Track", "Delete the selected track", { key (K::deleteKey, ctrl) } } },
            { renameTrack,       { "Rename Track", "Track", "Rename the selected track", { key (K::F2Key) } } },
            { muteTrack,         { "Mute Track", "Track", "Mute or unmute the selected track", { key ('M', ctrl) } } },
            { soloTrack,         { "Solo Track", "Track", "Solo or unsolo the selected track", { key ('S', alt) } } },
        };
        return table;
    }
}

const juce::Array<juce::CommandID>& getAll()
{
    static const juce::Array<juce::CommandID> ids = []
    {
        juce::Array<juce::CommandID> result;
        for (juce::CommandID id = playStop; id < end; ++id)
            result.add (id);
        return result;
    }();
    return ids;
}

bool isEditorCommand (juce::CommandID id)
{
    const auto it = entries().find (id);
    return it != entries().end() && it->second.editor;
}

void getInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    const auto it = entries().find (id);
    if (it == entries().end())
        return;

    const auto& entry = it->second;
    info.setInfo (entry.name, entry.description, entry.category, 0);
    info.defaultKeypresses.clear();
    for (const auto& k : entry.keys)
        info.defaultKeypresses.add (k);
}

juce::String getKeyText (const juce::KeyPress& k)
{
    // JUCE describes keys as "ctrl + shift + cursor left"; show "Ctrl+Shift+Left".
    auto rest = k.getTextDescription();
    juce::StringArray parts;
    for (auto i = rest.indexOf (" + "); i > 0; i = rest.indexOf (" + "))
    {
        parts.add (rest.substring (0, i));
        rest = rest.substring (i + 3);
    }
    parts.add (rest);

    for (auto& part : parts)
    {
        if (part == "spacebar")
            part = "Space";
        else if (part.startsWith ("cursor "))
            part = part.fromFirstOccurrenceOf ("cursor ", false, false);
        else if (part.startsWith ("numpad "))
            part = "Num" + part.fromFirstOccurrenceOf ("numpad ", false, false);

        auto words = juce::StringArray::fromTokens (part, " ", {});
        for (auto& w : words)
            w = w.substring (0, 1).toUpperCase() + w.substring (1);
        part = words.joinIntoString (" ");
    }
    return parts.joinIntoString ("+");
}

juce::String getTooltip (juce::CommandID id, const juce::KeyPressMappingSet& mappings,
                         const juce::String& description)
{
    juce::ApplicationCommandInfo info (id);
    getInfo (id, info);

    juce::StringArray keys;
    for (const auto& k : mappings.getKeyPressesAssignedToCommand (id))
        keys.add (getKeyText (k));

    juce::String tip (info.shortName);
    if (! keys.isEmpty())
        tip << "\t" << keys.joinIntoString ("  /  ");
    const auto& text = description.isNotEmpty() ? description : info.description;
    if (text.isNotEmpty())
        tip << "\n" << text;
    return tip;
}

juce::StringArray findDefaultKeyConflicts()
{
    juce::StringArray conflicts;
    std::map<juce::String, juce::String> owners;
    for (const auto& [id, entry] : entries())
        for (const auto& k : entry.keys)
        {
            const auto text = k.getTextDescription();
            if (const auto [it, inserted] = owners.emplace (text, entry.name); ! inserted)
                conflicts.add (text + ": " + it->second + " / " + entry.name);
        }
    for (juce::CommandID id = playStop; id < end; ++id)
        if (entries().count (id) == 0)
            conflicts.add ("command " + juce::String (id) + " has no entry");
    return conflicts;
}

} // namespace daw::commands
