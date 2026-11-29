#include "CommandToolbar.h"
#include "DawLookAndFeel.h"

#include <algorithm>
#include <cmath>

namespace daw
{

namespace
{
    using namespace commands;

    const std::vector<juce::CommandID> rightAligned { showPreferences };

    constexpr int buttonWidth = 26, separatorWidth = 13;

    /** Builds an icon from stroked lines and filled shapes, all in a 16 x 16 box. */
    struct IconBuilder
    {
        juce::Path stroked, filled;

        IconBuilder& line (std::initializer_list<juce::Point<float>> points, bool close = false)
        {
            auto it = points.begin();
            stroked.startNewSubPath (*it);
            for (++it; it != points.end(); ++it)
                stroked.lineTo (*it);
            if (close)
                stroked.closeSubPath();
            return *this;
        }

        IconBuilder& rect (float x, float y, float w, float h)
        {
            stroked.addRoundedRectangle (x, y, w, h, 1.0f);
            return *this;
        }

        IconBuilder& circle (float cx, float cy, float r)
        {
            stroked.addEllipse (cx - r, cy - r, 2.0f * r, 2.0f * r);
            return *this;
        }

        IconBuilder& fillRect (float x, float y, float w, float h)
        {
            filled.addRectangle (x, y, w, h);
            return *this;
        }

        IconBuilder& triangle (float x1, float y1, float x2, float y2, float x3, float y3)
        {
            filled.addTriangle (x1, y1, x2, y2, x3, y3);
            return *this;
        }

        juce::Path build (float thickness = 1.4f) const
        {
            juce::Path p;
            juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
                .createStrokedPath (p, stroked);
            p.addPath (filled);
            return p;
        }
    };

    juce::Path mirrored (juce::Path p)
    {
        p.applyTransform (juce::AffineTransform::scale (-1.0f, 1.0f).translated (16.0f, 0.0f));
        return p;
    }

    juce::Path gear()
    {
        juce::Path p;
        constexpr int teeth = 8;
        constexpr float rOut = 7.2f, rIn = 5.3f;
        const auto at = [] (float r, float a) { return juce::Point<float> (8.0f + r * std::sin (a), 8.0f - r * std::cos (a)); };
        for (int i = 0; i < teeth; ++i)
        {
            const auto a = (float) i * juce::MathConstants<float>::twoPi / (float) teeth;
            const auto first = at (rIn, a - 0.36f);
            if (i == 0)
                p.startNewSubPath (first);
            else
                p.lineTo (first);
            p.lineTo (at (rOut, a - 0.2f));
            p.lineTo (at (rOut, a + 0.2f));
            p.lineTo (at (rIn, a + 0.36f));
        }
        p.closeSubPath();
        p.addEllipse (5.5f, 5.5f, 5.0f, 5.0f);
        p.setUsingNonZeroWinding (false);   // the circle is a hole
        return p;
    }
}

//==============================================================================
class CommandToolbar::CommandButton : public juce::Button
{
public:
    CommandButton (CommandToolbar& o, juce::CommandID c)
        : juce::Button ({}), owner (o), id (c), icon (getIcon (c))
    {
        juce::ApplicationCommandInfo info (id);
        commands::getInfo (id, info);
        setName (info.shortName);
        setTitle (info.shortName);
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);
    }

    juce::String getTooltip() override
    {
        // Built on demand, so it always shows the user's current key mapping.
        return commands::getTooltip (id, owner.mappings);
    }

    void update()
    {
        juce::ApplicationCommandInfo info (id);
        owner.target.getCommandInfo (id, info);
        setEnabled ((info.flags & juce::ApplicationCommandInfo::isDisabled) == 0);
        setToggleState ((info.flags & juce::ApplicationCommandInfo::isTicked) != 0, juce::dontSendNotification);
    }

    using juce::Button::clicked;

    void clicked() override
    {
        juce::ApplicationCommandTarget::InvocationInfo info (id);
        info.invocationMethod = juce::ApplicationCommandTarget::InvocationInfo::fromButton;
        info.originatingComponent = this;
        owner.target.invoke (info, true);
    }

    void paintButton (juce::Graphics& g, bool isOver, bool isDown) override
    {
        const auto area = getLocalBounds().toFloat().reduced (1.0f, 2.0f);
        const auto ticked = getToggleState();
        const auto active = isEnabled();

        if (ticked)
        {
            g.setColour (colours::accent.withAlpha (0.16f));
            g.fillRoundedRectangle (area, 3.0f);
        }
        if (active && (isOver || isDown))
        {
            g.setColour (isDown ? colours::background : colours::panelRaised.brighter (0.08f));
            g.fillRoundedRectangle (area, 3.0f);
        }

        auto colour = ticked ? colours::accent : (isOver && active ? colours::text : colours::textDim);
        if (! active)
            colour = colour.withAlpha (0.35f);

        const auto box = area.withSizeKeepingCentre (16.0f, 16.0f);
        g.setColour (colour);
        g.fillPath (icon, juce::AffineTransform::translation (std::round (box.getX()), std::round (box.getY())));
    }

private:
    CommandToolbar& owner;
    const juce::CommandID id;
    const juce::Path icon;
};

//==============================================================================
const std::vector<juce::CommandID>& CommandToolbar::getLayout()
{
    static const std::vector<juce::CommandID> layout {
        newProject, openProject, saveProject, exportAudio, 0,
        undo, redo, 0,
        cut, copy, paste, duplicate, deleteSelection, splitAtPlayhead, toggleClipLoop, 0,
        goToStart, playheadBack, playheadForward, goToEnd, 0,
        zoomIn, zoomOut, zoomToFit, toggleFollow, 0,
        showDevices, showPianoRoll, toggleDetailPanel, toggleFullScreen,
    };
    return layout;
}

juce::Path CommandToolbar::getIcon (juce::CommandID id)
{
    using P = juce::Point<float>;
    IconBuilder b;

    switch (id)
    {
        case newProject:
            b.line ({ P (3.5f, 1.5f), P (9.5f, 1.5f), P (12.5f, 4.5f), P (12.5f, 14.5f), P (3.5f, 14.5f) }, true)
             .line ({ P (9.5f, 1.5f), P (9.5f, 4.5f), P (12.5f, 4.5f) });
            break;

        case openProject:
            b.line ({ P (1.5f, 3.5f), P (6.0f, 3.5f), P (7.5f, 5.0f), P (14.5f, 5.0f), P (14.5f, 13.5f), P (1.5f, 13.5f) }, true)
             .line ({ P (1.5f, 7.5f), P (14.5f, 7.5f) });
            break;

        case saveProject:
            b.line ({ P (2.0f, 2.0f), P (12.0f, 2.0f), P (14.0f, 4.0f), P (14.0f, 14.0f), P (2.0f, 14.0f) }, true)
             .line ({ P (5.0f, 2.0f), P (5.0f, 5.5f), P (10.5f, 5.5f), P (10.5f, 2.0f) })
             .rect (4.5f, 9.0f, 7.0f, 5.0f);
            break;

        case exportAudio:
            b.line ({ P (2.0f, 10.0f), P (2.0f, 14.0f), P (14.0f, 14.0f), P (14.0f, 10.0f) })
             .line ({ P (8.0f, 11.0f), P (8.0f, 2.0f) })
             .line ({ P (4.5f, 5.5f), P (8.0f, 2.0f), P (11.5f, 5.5f) });
            break;

        case undo:
        case redo:
        {
            b.line ({ P (6.0f, 3.0f), P (3.0f, 6.0f), P (6.0f, 9.0f) });
            b.stroked.startNewSubPath (3.0f, 6.0f);
            b.stroked.lineTo (9.5f, 6.0f);
            b.stroked.addCentredArc (9.5f, 9.5f, 3.5f, 3.5f, 0.0f, 0.0f, juce::MathConstants<float>::pi);
            b.stroked.lineTo (5.5f, 13.0f);
            const auto icon = b.build();
            return id == undo ? icon : mirrored (icon);
        }

        case cut:
            b.circle (4.5f, 12.0f, 2.3f).circle (11.5f, 12.0f, 2.3f)
             .line ({ P (5.8f, 10.0f), P (11.5f, 1.5f) })
             .line ({ P (10.2f, 10.0f), P (4.5f, 1.5f) });
            break;

        case copy:
            b.line ({ P (2.5f, 11.0f), P (2.5f, 2.5f), P (10.0f, 2.5f) })
             .rect (5.5f, 5.5f, 8.0f, 9.0f);
            break;

        case paste:
            b.rect (3.0f, 3.0f, 10.0f, 11.5f);
            b.filled.addRoundedRectangle (5.5f, 1.5f, 5.0f, 3.0f, 1.0f);
            b.line ({ P (5.5f, 8.0f), P (10.5f, 8.0f) }).line ({ P (5.5f, 11.0f), P (9.0f, 11.0f) });
            break;

        case duplicate:
            b.rect (1.5f, 4.5f, 6.0f, 7.0f).rect (8.5f, 4.5f, 6.0f, 7.0f)
             .line ({ P (11.5f, 6.5f), P (11.5f, 9.5f) })
             .line ({ P (10.0f, 8.0f), P (13.0f, 8.0f) });
            break;

        case deleteSelection:
            b.line ({ P (2.0f, 4.0f), P (14.0f, 4.0f) })
             .line ({ P (6.0f, 4.0f), P (6.0f, 2.0f), P (10.0f, 2.0f), P (10.0f, 4.0f) })
             .line ({ P (3.5f, 4.0f), P (4.5f, 14.5f), P (11.5f, 14.5f), P (12.5f, 4.0f) })
             .line ({ P (6.5f, 7.0f), P (6.5f, 12.0f) })
             .line ({ P (9.5f, 7.0f), P (9.5f, 12.0f) });
            break;

        case splitAtPlayhead:
            b.rect (1.5f, 5.0f, 5.0f, 6.0f).rect (9.5f, 5.0f, 5.0f, 6.0f)
             .line ({ P (8.0f, 1.5f), P (8.0f, 14.5f) });
            break;

        case toggleClipLoop:
            b.line ({ P (2.5f, 9.0f), P (2.5f, 5.0f), P (13.0f, 5.0f) })
             .line ({ P (11.0f, 3.0f), P (13.0f, 5.0f), P (11.0f, 7.0f) })
             .line ({ P (13.5f, 7.0f), P (13.5f, 11.0f), P (3.0f, 11.0f) })
             .line ({ P (5.0f, 9.0f), P (3.0f, 11.0f), P (5.0f, 13.0f) });
            break;

        case goToStart:
        case goToEnd:
        {
            b.fillRect (2.0f, 3.0f, 2.0f, 10.0f).triangle (13.0f, 3.0f, 13.0f, 13.0f, 5.0f, 8.0f);
            const auto icon = b.build();
            return id == goToStart ? icon : mirrored (icon);
        }

        case playheadBack:
        case playheadForward:
        {
            b.triangle (8.0f, 3.0f, 8.0f, 13.0f, 1.5f, 8.0f).triangle (14.5f, 3.0f, 14.5f, 13.0f, 8.0f, 8.0f);
            const auto icon = b.build();
            return id == playheadBack ? icon : mirrored (icon);
        }

        case zoomIn:
        case zoomOut:
            b.circle (6.5f, 6.5f, 4.5f)
             .line ({ P (4.5f, 6.5f), P (8.5f, 6.5f) });
            if (id == zoomIn)
                b.line ({ P (6.5f, 4.5f), P (6.5f, 8.5f) });
            {
                auto icon = b.build();
                juce::Path handle;
                handle.startNewSubPath (10.0f, 10.0f);
                handle.lineTo (14.0f, 14.0f);
                juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
                    .createStrokedPath (handle, handle);
                icon.addPath (handle);
                return icon;
            }

        case zoomToFit:
            b.line ({ P (1.5f, 3.0f), P (1.5f, 13.0f) }).line ({ P (14.5f, 3.0f), P (14.5f, 13.0f) })
             .line ({ P (4.0f, 8.0f), P (12.0f, 8.0f) })
             .line ({ P (6.5f, 5.5f), P (4.0f, 8.0f), P (6.5f, 10.5f) })
             .line ({ P (9.5f, 5.5f), P (12.0f, 8.0f), P (9.5f, 10.5f) });
            break;

        case toggleFollow:
            b.line ({ P (4.5f, 3.5f), P (4.5f, 14.5f) })
             .triangle (2.0f, 1.0f, 7.0f, 1.0f, 4.5f, 4.0f)
             .line ({ P (7.5f, 9.0f), P (14.0f, 9.0f) })
             .line ({ P (11.5f, 6.5f), P (14.0f, 9.0f), P (11.5f, 11.5f) });
            break;

        case showDevices:
            b.circle (8.0f, 8.5f, 5.5f)
             .line ({ P (8.0f, 8.5f), P (11.0f, 5.0f) })
             .line ({ P (2.0f, 15.0f), P (3.5f, 13.5f) })
             .line ({ P (14.0f, 15.0f), P (12.5f, 13.5f) });
            break;

        case showPianoRoll:
            b.rect (1.5f, 2.5f, 13.0f, 11.0f)
             .line ({ P (5.83f, 8.5f), P (5.83f, 13.5f) })
             .line ({ P (10.17f, 8.5f), P (10.17f, 13.5f) })
             .fillRect (4.6f, 2.5f, 2.5f, 6.5f)
             .fillRect (8.9f, 2.5f, 2.5f, 6.5f);
            break;

        case toggleDetailPanel:
            b.rect (1.5f, 2.5f, 13.0f, 11.0f).fillRect (1.5f, 9.0f, 13.0f, 4.5f);
            break;

        case toggleFullScreen:
            b.line ({ P (1.5f, 5.5f), P (1.5f, 1.5f), P (5.5f, 1.5f) })
             .line ({ P (10.5f, 1.5f), P (14.5f, 1.5f), P (14.5f, 5.5f) })
             .line ({ P (14.5f, 10.5f), P (14.5f, 14.5f), P (10.5f, 14.5f) })
             .line ({ P (5.5f, 14.5f), P (1.5f, 14.5f), P (1.5f, 10.5f) });
            break;

        case showPreferences:
            return gear();

        default:
            return {};
    }

    return b.build();
}

//==============================================================================
CommandToolbar::CommandToolbar (juce::ApplicationCommandTarget& t, const juce::KeyPressMappingSet& m)
    : target (t), mappings (m)
{
    const auto add = [this] (juce::CommandID id)
    {
        if (id == 0)
        {
            buttons.push_back (nullptr);
            return;
        }
        auto button = std::make_unique<CommandButton> (*this, id);
        addAndMakeVisible (*button);
        buttons.push_back (std::move (button));
    };

    for (auto id : getLayout())
        add (id);
    buttons.push_back (nullptr);   // marks the start of the right-aligned group
    for (auto id : rightAligned)
        add (id);
    // No refresh() here: the target may still be under construction (MainComponent owns us).
}

CommandToolbar::~CommandToolbar() = default;

void CommandToolbar::refresh()
{
    for (auto& b : buttons)
        if (b != nullptr)
            b->update();
}

void CommandToolbar::paint (juce::Graphics& g)
{
    g.fillAll (colours::panel);
    g.setColour (colours::outline);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

    g.setColour (colours::outline.brighter (0.25f));
    for (auto x : separatorX)
        g.drawVerticalLine (x, 7.0f, (float) getHeight() - 7.0f);
}

void CommandToolbar::resized()
{
    separatorX.clear();
    auto area = getLocalBounds().reduced (8, 0).withTrimmedBottom (1);

    // The right-aligned group follows the last separator.
    const auto rightStart = (size_t) std::distance (buttons.begin(),
        std::find (buttons.rbegin(), buttons.rend(), nullptr).base());

    for (size_t i = buttons.size(); i-- > rightStart;)
        buttons[i]->setBounds (area.removeFromRight (buttonWidth));

    for (size_t i = 0; i + 1 < rightStart; ++i)
    {
        if (buttons[i] == nullptr)
        {
            separatorX.push_back (area.getX() + separatorWidth / 2);
            area.removeFromLeft (separatorWidth);
        }
        else
        {
            buttons[i]->setBounds (area.removeFromLeft (buttonWidth));
        }
    }
}

} // namespace daw
