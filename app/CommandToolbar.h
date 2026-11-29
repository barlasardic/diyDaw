#pragma once

#include "Commands.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

namespace daw
{

/** FL Studio-style strip of small icon buttons under the transport bar, one per command
    (file, edit, transport, view). A click runs the command on 'target' (MainComponent, which
    forwards editor commands to the last focused editor), so the buttons never take keyboard
    focus. Hovering shows the command's name, its current shortcut and what it does.
    Message thread only. */
class CommandToolbar : public juce::Component
{
public:
    static constexpr int preferredHeight = 30;

    CommandToolbar (juce::ApplicationCommandTarget& target, const juce::KeyPressMappingSet& mappings);
    ~CommandToolbar() override;

    /** Call from a UI timer: updates the buttons' enabled / ticked state from the target. */
    void refresh();

    /** The commands that have a button, in order (0 = group separator). */
    static const std::vector<juce::CommandID>& getLayout();

    /** The icon drawn for a command, in a 16 x 16 box (empty if it has none). */
    static juce::Path getIcon (juce::CommandID);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class CommandButton;

    juce::ApplicationCommandTarget& target;
    const juce::KeyPressMappingSet& mappings;
    std::vector<std::unique_ptr<CommandButton>> buttons;   // nullptr = separator
    std::vector<int> separatorX;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CommandToolbar)
};

} // namespace daw
