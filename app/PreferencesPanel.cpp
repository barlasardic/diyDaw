#include "PreferencesPanel.h"

#include "DawLookAndFeel.h"

namespace daw
{

/** The JUCE key-mapping editor with a hint line about the computer MIDI keyboard. */
class PreferencesPanel::ShortcutEditor : public juce::Component
{
public:
    explicit ShortcutEditor (juce::KeyPressMappingSet& mappings) : editor (mappings, true)
    {
        editor.setColours (colours::panel, colours::text);
        addAndMakeVisible (editor);

        hint.setText ("Click a key to change or remove it, \"+\" to add another. Letters without "
                      "Ctrl / Alt play notes on the selected MIDI track unless you assign them here.",
                      juce::dontSendNotification);
        hint.setFont (juce::FontOptions (12.0f));
        hint.setColour (juce::Label::textColourId, colours::textDim);
        hint.setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (hint);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (8);
        hint.setBounds (area.removeFromTop (34));
        editor.setBounds (area);
    }

private:
    juce::KeyMappingEditorComponent editor;
    juce::Label hint;
};

PreferencesPanel::PreferencesPanel (juce::AudioDeviceManager& deviceManager, juce::KeyPressMappingSet& mappings,
                                    Page initialPage)
{
    auto audio = std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, 0, 2, 2,
                                                                       false, false, true, false);
    tabs.setTabBarDepth (28);
    tabs.setOutline (0);
    tabs.addTab ("Audio", colours::panel, audio.release(), true);
    tabs.addTab ("Shortcuts", colours::panel, new ShortcutEditor (mappings), true);
    addAndMakeVisible (tabs);
    showPage (initialPage);
    setSize (640, 560);
}

void PreferencesPanel::showPage (Page page)
{
    tabs.setCurrentTabIndex (page == Page::audio ? 0 : 1);
}

void PreferencesPanel::paint (juce::Graphics& g)
{
    g.fillAll (colours::panel);
}

void PreferencesPanel::resized()
{
    tabs.setBounds (getLocalBounds());
}

} // namespace daw
