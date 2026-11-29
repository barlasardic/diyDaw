#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>

namespace daw
{

/** Preferences window content (F10): an "Audio" tab (device selector) and a "Shortcuts" tab
    (every command with its key presses; click a key to change or remove it, "+" to add one,
    "reset to defaults" restores the FL Studio-style defaults). Changes to the key mappings are
    broadcast by the KeyPressMappingSet; the owner saves them.

    Message thread only. The device manager and mapping set must outlive this component. */
class PreferencesPanel : public juce::Component
{
public:
    enum class Page { audio, shortcuts };

    PreferencesPanel (juce::AudioDeviceManager&, juce::KeyPressMappingSet&, Page initialPage);

    void showPage (Page);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class ShortcutEditor;

    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreferencesPanel)
};

} // namespace daw
