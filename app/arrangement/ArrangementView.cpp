#include "ArrangementView.h"
#include "AutomationLane.h"
#include "Commands.h"
#include "DawLookAndFeel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <vector>

namespace daw
{

namespace
{
    constexpr float trimHandleWidth = 6.0f;

    /** Message-thread hit surface. Screen deltas stay stable when its bounds move. */
    class ResizeHandle final : public juce::Component
    {
    public:
        explicit ResizeHandle (bool horizontal) : horizontalAxis (horizontal)
        {
            setMouseCursor (horizontal ? juce::MouseCursor::LeftRightResizeCursor
                                       : juce::MouseCursor::UpDownResizeCursor);
            setMouseClickGrabsKeyboardFocus (false);
        }

        std::function<int()> getValue;
        std::function<void (int)> onResize;
        std::function<void()> onFinish, onReset;
        std::function<void (const juce::MouseEvent&, const juce::MouseWheelDetails&)> onScroll;

        void mouseDown (const juce::MouseEvent& event) override
        {
            active = event.mods.isLeftButtonDown();
            if (active)
            {
                anchor = event.getScreenPosition();
                original = getValue();
            }
        }

        void mouseDrag (const juce::MouseEvent& event) override
        {
            if (active)
            {
                const auto delta = event.getScreenPosition() - anchor;
                onResize (original + (horizontalAxis ? delta.x : delta.y));
            }
        }

        void mouseUp (const juce::MouseEvent& event) override
        {
            if (! active)
                return;
            if (event.mouseWasDraggedSinceMouseDown())
                mouseDrag (event);
            active = false;
            if (getValue() != original && onFinish)
                onFinish();
        }

        void mouseDoubleClick (const juce::MouseEvent& event) override
        {
            if (event.mods.isLeftButtonDown() && onReset)
            {
                active = false;
                onReset();
            }
        }

        void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
        {
            if (onScroll)
                onScroll (event, wheel);
        }

    private:
        bool horizontalAxis, active = false;
        int original = 0;
        juce::Point<int> anchor;
    };

    bool commandDown (const juce::ModifierKeys& mods)
    {
        return mods.isCommandDown() || mods.isCtrlDown();
    }

    /** Clips copied from the arrangement: parentless copies, with the row they came from. */
    struct ClipboardEntry
    {
        juce::ValueTree clip, track;
        int row = 0;
        double start = 0.0;
    };
    std::vector<ClipboardEntry> clipClipboard;
}

/** Scrolling content, including headers. All drawing, gestures and previews are
    message-thread only; clip edits commit when a gesture completes, layout changes live.
    Also the command target for the clip editing commands while it has keyboard focus. */
class ArrangementView::Lanes : public juce::Component,
                               public juce::ApplicationCommandTarget
{
public:
    explicit Lanes (ArrangementView& view) : owner (view)
    {
        setWantsKeyboardFocus (true);
        setMouseClickGrabsKeyboardFocus (true);
        setOpaque (true);
        syncHeaders();
    }

    int timelineWidth() const { return juce::jmax (0, getWidth() - owner.getHeaderWidth()); }

    // All vertical geometry comes from this layout, including automation sub-lanes.
    struct RowLayout
    {
        int top = 0, automationTop = 0, bottom = 0;
        bool expanded = false;
    };

    int tracksHeight() const { return layout.empty() ? 0 : layout.back().bottom; }
    const std::vector<RowLayout>& getLayout() const noexcept { return layout; }

    int rowAtY (float y) const
    {
        for (size_t i = 0; i < layout.size(); ++i)
            if (y >= (float) layout[i].top && y < (float) layout[i].bottom)
                return (int) i;
        return -1;
    }

    bool isAutomationY (float y) const
    {
        const auto row = rowAtY (y);
        return row >= 0 && layout[(size_t) row].expanded && y >= (float) layout[(size_t) row].automationTop;
    }

    void syncHeaders()
    {
        std::vector<Row> updated;
        for (int i = 0; i < owner.project.getNumTracks(); ++i)
        {
            const auto track = owner.project.getTrack (i);
            auto existing = std::find_if (rows.begin(), rows.end(), [&track] (const auto& row)
            {
                return row.header != nullptr && row.header->getTrack() == track;
            });

            if (existing != rows.end())
                updated.push_back (std::move (*existing));
            else
            {
                Row row;
                row.header = std::make_unique<TrackHeader> (owner.project, track);
                row.automation = std::make_unique<AutomationLaneView> (owner.project, track, owner.geometry, owner.playheadBeat);
                row.resizeHandle = std::make_unique<ResizeHandle> (false);
                row.resizeHandle->getValue = [track] { return Project::getTrackHeight (track); };
                row.resizeHandle->onResize = [this, track] (int height)
                {
                    if (owner.project.indexOfTrack (track) >= 0)
                        owner.project.setTrackHeight (track, height);
                };
                row.resizeHandle->onReset = [this, track]
                {
                    owner.project.setTrackHeight (track, Project::defaultTrackHeight);
                };
                row.resizeHandle->onScroll = [this] (const auto& event, const auto& wheel)
                {
                    owner.scrollOrZoom (event, wheel, true);
                };
                row.header->onAutomationToggled = [this, track] (bool expanded)
                {
                    for (auto& item : rows)
                        if (item.header->getTrack() == track)
                        {
                            item.expanded = expanded;
                            if (! expanded)
                                item.automation->clearSelection();
                        }
                    resized();
                    owner.resized();
                };
                const auto* automation = row.automation.get();
                row.automation->onSelect = [this, track, automation]
                {
                    cancelDrag();
                    selection.clear();
                    for (auto& item : rows)
                        if (item.automation.get() != automation)
                            item.automation->clearSelection();
                    if (isShowing())
                        grabKeyboardFocus();
                    if (owner.onTrackSelected)
                        owner.onTrackSelected (track);
                    repaint();
                };
                row.header->onClicked = [this, track]
                {
                    if (owner.onTrackSelected)
                        owner.onTrackSelected (track);
                };
                row.automation->onScroll = [this] (const auto& event, const auto& wheel)
                {
                    owner.scrollOrZoom (event, wheel, true);
                };
                addAndMakeVisible (*row.header);
                addChildComponent (*row.automation);
                addAndMakeVisible (*row.resizeHandle);
                updated.push_back (std::move (row));
            }
        }

        rows = std::move (updated);
        updateHeaderSelection();
        resized();
    }

    void updateHeaderSelection()
    {
        for (auto& row : rows)
            row.header->setSelected (row.header->getTrack() == owner.selectedTrack);
    }

    TrackHeader* findHeader (const juce::ValueTree& track) const
    {
        for (auto& row : rows)
            if (row.header->getTrack() == track)
                return row.header.get();
        return nullptr;
    }

    void refreshHeaders()
    {
        for (auto& row : rows)
            row.header->refresh();
    }

    void refreshAutomation()
    {
        for (auto& row : rows)
            row.automation->refresh();
    }

    void showAutomationForTracksWithAutomation()
    {
        for (auto& row : rows)
            for (const auto& child : row.header->getTrack())
                if (Project::isAutomationLane (child))
                {
                    row.expanded = true;
                    break;
                }
        refreshAutomation();
        resized();
        owner.resized();
    }

    void validateSelection()
    {
        std::erase_if (selection, [this] (const auto& clip) { return ! belongsToProject (clip); });
        if (drag.clip.isValid() && (! belongsToProject (drag.clip)
                                    || std::any_of (drag.group.begin(), drag.group.end(),
                                                    [this] (const auto& c) { return ! belongsToProject (c); })))
            cancelDrag();
    }

    bool isSelected (const juce::ValueTree& clip) const
    {
        return std::find (selection.begin(), selection.end(), clip) != selection.end();
    }

    /** Selects only this clip (an invalid tree clears the selection). */
    void select (juce::ValueTree clip)
    {
        selection.clear();
        if (clip.isValid())
            selection.push_back (clip);
        for (auto& row : rows)
            row.automation->clearSelection();
        repaint();
    }

    void setSelection (std::vector<juce::ValueTree> clips)
    {
        selection = std::move (clips);
        validateSelection();
        for (auto& row : rows)
            row.automation->clearSelection();
        repaint();
    }

    void toggleSelected (const juce::ValueTree& clip)
    {
        if (isSelected (clip))
            std::erase (selection, clip);
        else
            selection.push_back (clip);
        for (auto& row : rows)
            row.automation->clearSelection();
        repaint();
    }

    void repaintPlayhead (double beat)
    {
        const auto x = owner.geometry.beatToX (beat);
        if (x >= -2.0f && x <= (float) timelineWidth() + 2.0f)
        {
            const auto visible = owner.viewport.getViewArea();
            repaint (owner.getHeaderWidth() + (int) std::floor (x) - 2,
                     visible.getY(), 5, visible.getHeight());
        }
    }

    void resized() override
    {
        layout.clear();
        int y = 0;
        for (auto& row : rows)
        {
            const auto laneHeight = Project::getTrackHeight (row.header->getTrack());
            const auto automationTop = y + laneHeight;
            const auto bottom = automationTop + (row.expanded ? AutomationLaneView::preferredHeight : 0);
            layout.push_back ({ y, automationTop, bottom, row.expanded });
            row.header->setBounds (0, y, owner.getHeaderWidth(), laneHeight);
            row.header->setAutomationShown (row.expanded);
            row.automation->setHeaderWidth (owner.getHeaderWidth());
            row.automation->setBounds (0, automationTop, getWidth(), AutomationLaneView::preferredHeight);
            row.automation->setVisible (row.expanded);
            row.resizeHandle->setBounds (0, automationTop - 4, getWidth(), 4);
            row.resizeHandle->toFront (false);
            y = bottom;
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::background);
        g.saveState();
        g.reduceClipRegion (owner.getHeaderWidth(), 0, timelineWidth(), getHeight());
        g.setOrigin (owner.getHeaderWidth(), 0);

        const auto trackCount = owner.project.getNumTracks();
        const auto contentHeight = tracksHeight();
        const auto width = (float) timelineWidth();
        const auto& geometry = owner.geometry;
        const auto clipArea = g.getClipBounds();

        g.setColour (colours::panel);
        g.fillRect (0, 0, timelineWidth(), contentHeight);

        // Restrict bar/grid traversal even when repainting a narrow playhead strip.
        const auto firstBeat = geometry.xToBeat ((float) clipArea.getX());
        const auto lastBeat = geometry.xToBeat ((float) clipArea.getRight());
        const auto bar = (double) geometry.beatsPerBar;
        for (auto beat = std::floor (firstBeat / bar) * bar; beat <= lastBeat; beat += bar)
        {
            if (std::abs (std::fmod (std::floor (beat / bar), 2.0)) < 0.5)
            {
                g.setColour (colours::panel.brighter (0.035f));
                g.fillRect (geometry.beatToX (beat), 0.0f,
                            (float) (bar * geometry.pixelsPerBeat), (float) contentHeight);
            }
        }

        const auto grid = geometry.gridBeats();
        for (auto beat = std::floor (firstBeat / grid) * grid; beat <= lastBeat; beat += grid)
        {
            const auto isBar = std::abs (beat / bar - std::round (beat / bar)) < 1.0e-7;
            g.setColour (isBar ? colours::textDim.withAlpha (0.32f) : colours::outline.withAlpha (0.55f));
            g.drawVerticalLine ((int) std::floor (geometry.beatToX (beat)), 0.0f, (float) contentHeight);
        }

        for (int row = 0; row < trackCount; ++row)
        {
            const auto& rowBounds = layout[(size_t) row];
            if (rowBounds.automationTop <= clipArea.getY() || rowBounds.top >= clipArea.getBottom())
                continue;
            const auto track = owner.project.getTrack (row);
            for (const auto& clip : track)
            {
                if (! clip.hasType (ids::CLIP))
                    continue;
                const auto bounds = clipBounds (row, Project::getClipStart (clip), Project::getClipLength (clip));
                if (! bounds.intersects (clipArea.toFloat()))
                    continue;

                const auto isSource = drag.hasMoved && std::find (drag.group.begin(), drag.group.end(), clip) != drag.group.end();
                if (isSource)
                    g.beginTransparencyLayer (0.25f);
                paintClip (g, bounds, drawInfo (clip, track, contentOffset (clip), Project::getClipLength (clip)));
                if (isSource)
                    g.endTransparencyLayer();
            }
            g.setColour (colours::outline);
            g.drawHorizontalLine (layout[(size_t) row].automationTop - 1, 0.0f, width);
        }

        const auto paintGhost = [&] (const juce::ValueTree& clip, int row, double start, double length, double offset)
        {
            if (row < 0 || row >= trackCount)
                return;
            const auto bounds = clipBounds (row, start, length);
            g.beginTransparencyLayer (0.72f);
            paintClip (g, bounds, drawInfo (clip, owner.project.getTrack (row), offset, length));
            g.endTransparencyLayer();
            g.setColour (colours::accent);
            g.drawRect (bounds, 1.0f);
        };

        if (drag.hasMoved && drag.mode == DragMode::move)
        {
            const auto beatDelta = drag.start - drag.originalStart;
            for (const auto& clip : drag.group)
                paintGhost (clip, owner.project.indexOfTrack (clip.getParent()) + drag.rowDelta,
                            Project::getClipStart (clip) + beatDelta, Project::getClipLength (clip), contentOffset (clip));
        }
        else if (drag.hasMoved && drag.track.isValid())
        {
            paintGhost (drag.clip, owner.project.indexOfTrack (drag.track), drag.start, drag.length, drag.offset);
        }

        if (marquee.active)
        {
            const auto area = marqueeArea();
            g.setColour (colours::accent.withAlpha (0.12f));
            g.fillRect (area);
            g.setColour (colours::accent.withAlpha (0.8f));
            g.drawRect (area, 1.0f);
        }

        g.setColour (colours::textDim);
        g.setFont (juce::FontOptions (12.0f));
        g.drawText ("Drop audio files here to create a track", 12, contentHeight + 16,
                    juce::jmax (0, timelineWidth() - 24), 24, juce::Justification::centredLeft, true);

        const auto playheadX = geometry.beatToX (owner.playheadBeat);
        if (playheadX >= 0.0f && playheadX <= width)
        {
            g.setColour (colours::text);
            g.fillRect (playheadX, 0.0f, 1.0f, (float) getHeight());
        }
        g.restoreState();
    }

    void mouseDown (const juce::MouseEvent& event) override
    {
        if (! event.mods.isLeftButtonDown() || event.x < owner.getHeaderWidth())
            return;

        if (isShowing())
            grabKeyboardFocus();
        cancelDrag();
        marquee = {};
        const auto point = timelinePoint (event);
        const auto clip = clipAt (point);
        const auto additive = event.mods.isShiftDown() || commandDown (event.mods);

        if (const auto row = rowAtY (point.y); row >= 0 && owner.onTrackSelected)
            owner.onTrackSelected (owner.project.getTrack (row));

        if (! clip.isValid())
        {
            if (! additive)
                select ({});
            auto beat = owner.geometry.xToBeat (point.x);
            if (! event.mods.isAltDown())
                beat = owner.geometry.snap (beat);
            owner.project.getEngine().getTransport().setPositionBeats (juce::jmax (0.0, beat));
            owner.refresh();

            // Dragging from empty space draws a selection rectangle.
            marquee.pending = true;
            marquee.anchor = marquee.current = point;
            if (additive)
                marquee.initial = selection;
            return;
        }

        auto collapseOnClick = false;
        if (additive)
        {
            toggleSelected (clip);
            if (! isSelected (clip))
                return;
        }
        else if (! isSelected (clip))
            select (clip);
        else
            collapseOnClick = selection.size() > 1; // a click without a drag selects only this clip

        if (owner.onClipSelected)
            owner.onClipSelected (clip);

        drag.clip = clip;
        drag.track = clip.getParent();
        drag.originalRow = owner.project.indexOfTrack (drag.track);
        drag.start = drag.originalStart = Project::getClipStart (clip);
        drag.length = drag.originalLength = Project::getClipLength (clip);
        drag.offset = contentOffset (clip);
        drag.anchorBeat = owner.geometry.xToBeat (point.x);
        drag.mode = modeAt (clip, point.x);
        drag.collapseOnClick = collapseOnClick;
        // Moving drags the whole selection; trimming only changes the clicked clip.
        drag.group = drag.mode == DragMode::move ? selection : std::vector<juce::ValueTree> { clip };
        updateCursor (point);
    }

    void mouseDrag (const juce::MouseEvent& event) override
    {
        if (marquee.pending)
        {
            if (! marquee.active && event.getDistanceFromDragStart() < 3)
                return;
            marquee.active = true;
            marquee.current = timelinePoint (event);
            updateMarqueeSelection();
            return;
        }

        if (! drag.clip.isValid() || (! drag.hasMoved && event.getDistanceFromDragStart() < 3))
            return;
        drag.hasMoved = true;
        updatePreview (event);
        repaint();
    }

    void mouseUp (const juce::MouseEvent& event) override
    {
        if (marquee.pending)
        {
            marquee = {};
            repaint();
            return;
        }

        if (! drag.clip.isValid())
            return;
        if (drag.hasMoved)
            updatePreview (event);

        const auto completed = drag;
        cancelDrag();

        if (! completed.hasMoved && completed.collapseOnClick && belongsToProject (completed.clip))
            select (completed.clip);

        if (completed.hasMoved && belongsToProject (completed.clip)
            && (! juce::exactlyEqual (completed.start, completed.originalStart)
                || ! juce::exactlyEqual (completed.length, completed.originalLength)
                || completed.track != completed.clip.getParent()))
        {
            // Tree notifications are synchronous, so commit from a copy of the preview.
            auto& project = owner.project;
            switch (completed.mode)
            {
                case DragMode::move:
                    if (completed.group.size() > 1)
                    {
                        project.beginTransaction ("Move clips");
                        project.moveClips (toArray (completed.group), completed.rowDelta,
                                           completed.start - completed.originalStart);
                    }
                    else
                    {
                        project.beginTransaction ("Move clip");
                        project.moveClip (completed.clip, completed.track, completed.start);
                    }
                    break;
                case DragMode::trimStart:
                    project.beginTransaction ("Trim clip start");
                    project.trimClipStart (completed.clip, completed.start);
                    break;
                case DragMode::trimEnd:
                    project.beginTransaction ("Trim clip end");
                    project.trimClipEnd (completed.clip, completed.start + completed.length);
                    break;
            }
            validateSelection();
            repaint();
        }
        updateCursor (timelinePoint (event));
    }

    void mouseDoubleClick (const juce::MouseEvent& event) override
    {
        if (! event.mods.isLeftButtonDown() || event.x < owner.getHeaderWidth())
            return;

        cancelDrag();
        const auto point = timelinePoint (event);
        const auto row = rowAtY (point.y);
        if (row < 0 || isAutomationY (point.y))
            return;

        auto clip = clipAt (point);

        // Ableton: double-clicking empty space on a MIDI track creates a one-bar clip.
        if (! clip.isValid())
        {
            const auto track = owner.project.getTrack (row);
            if (! Project::isMidiTrack (track))
                return;

            const auto barLength = (double) juce::jmax (1, owner.project.getEngine().getTransport().getBeatsPerBar());
            const auto start = std::floor (owner.geometry.xToBeat (point.x) / barLength) * barLength;
            owner.project.beginTransaction ("Insert MIDI clip");
            clip = owner.project.addMidiClip (track, juce::jmax (0.0, start), barLength);
        }

        if (clip.isValid())
        {
            select (clip);
            if (owner.onClipDoubleClicked)
                owner.onClipDoubleClicked (clip);
        }
    }

    void mouseMove (const juce::MouseEvent& event) override { updateCursor (timelinePoint (event)); }
    void mouseExit (const juce::MouseEvent&) override
    {
        if (! drag.clip.isValid())
            setMouseCursor (juce::MouseCursor::NormalCursor);
    }

    void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        owner.scrollOrZoom (event, wheel, true);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        // Editing keys arrive as commands; Escape cancels the current gesture.
        if (key.getKeyCode() != juce::KeyPress::escapeKey)
            return false;
        if (drag.clip.isValid())
        {
            cancelDrag();
            return true;
        }
        if (marquee.pending)
        {
            setSelection (marquee.initial);
            marquee = {};
            return true;
        }
        bool cancelled = false;
        for (auto& row : rows)
            cancelled = row.automation->cancelGesture() || cancelled;
        return cancelled;
    }

    // ---- commands ---------------------------------------------------------------------

    juce::ApplicationCommandTarget* getNextCommandTarget() override
    {
        return findFirstTargetParentComponent();
    }

    void getAllCommands (juce::Array<juce::CommandID>& ids) override
    {
        ids.addArray (std::initializer_list<juce::CommandID> { commands::cut, commands::copy, commands::paste, commands::duplicate, commands::selectAll, commands::deselectAll, commands::deleteSelection,
                        commands::splitAtPlayhead, commands::toggleClipLoop, commands::nudgeLeft, commands::nudgeRight, commands::nudgeUp, commands::nudgeDown,
                        commands::zoomIn, commands::zoomOut, commands::zoomToFit });
    }

    void getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info) override
    {
        commands::getInfo (id, info);
        validateSelection();
        auto enabled = ! selection.empty();
        switch (id)
        {
            case commands::paste:           enabled = ! clipClipboard.empty(); break;
            case commands::selectAll:       enabled = owner.project.getNumTracks() > 0; break;
            case commands::deleteSelection: enabled = true; break; // or the selected automation point
            case commands::zoomIn: case commands::zoomOut: case commands::zoomToFit: enabled = true; break;
            default: break;
        }
        info.setActive (enabled);
    }

    bool perform (const InvocationInfo& invocation) override
    {
        validateSelection();
        cancelDrag();
        auto& project = owner.project;
        const auto grid = owner.geometry.gridBeats();

        switch (invocation.commandID)
        {
            case commands::deleteSelection:
                if (selection.empty())
                {
                    for (auto& row : rows)
                        if (row.automation->deleteSelectedPoint())
                            break;
                    return true;
                }
                deleteSelected ("Delete clips");
                return true;
            case commands::copy:      copySelection(); return true;
            case commands::cut:       copySelection(); deleteSelected ("Cut clips"); return true;
            case commands::paste:     pasteClips(); return true;
            case commands::duplicate: duplicateSelection(); return true;
            case commands::selectAll:
            {
                std::vector<juce::ValueTree> all;
                for (int i = 0; i < project.getNumTracks(); ++i)
                    for (const auto& child : project.getTrack (i))
                        if (Project::isClip (child))
                            all.push_back (child);
                setSelection (std::move (all));
                return true;
            }
            case commands::deselectAll: select ({}); return true;
            case commands::splitAtPlayhead:
            {
                const auto beat = project.getEngine().getTransport().getPositionBeats();
                std::vector<juce::ValueTree> result;
                auto began = false;
                for (const auto& clip : std::vector<juce::ValueTree> (selection))
                {
                    if (beat > Project::getClipStart (clip) && beat < Project::getClipEnd (clip))
                    {
                        if (! std::exchange (began, true))
                            project.beginTransaction ("Split clips");
                        if (const auto right = project.splitClip (clip, beat); right.isValid())
                        {
                            result.push_back (right);
                            continue;
                        }
                    }
                    result.push_back (clip);
                }
                setSelection (std::move (result));
                return true;
            }
            case commands::toggleClipLoop:
            {
                const auto shouldLoop = ! Project::isClipLooping (selection.front());
                project.beginTransaction ("Toggle clip loop");
                for (const auto& clip : std::vector<juce::ValueTree> (selection))
                    project.setClipLooping (clip, shouldLoop);
                return true;
            }
            case commands::nudgeLeft:
            {
                auto earliest = std::numeric_limits<double>::max();
                for (const auto& clip : selection)
                    earliest = juce::jmin (earliest, Project::getClipStart (clip));
                moveSelection (0, -juce::jmin (grid, earliest));
                return true;
            }
            case commands::nudgeRight: moveSelection (0, grid); return true;
            case commands::nudgeUp:    moveSelection (-1, 0.0); return true;
            case commands::nudgeDown:  moveSelection (1, 0.0); return true;
            case commands::zoomIn:     owner.zoomBy (1.25); return true;
            case commands::zoomOut:    owner.zoomBy (0.8); return true;
            case commands::zoomToFit:  owner.zoomToFit(); return true;
            default:                   return false;
        }
    }

private:
    /** Audio: offset in seconds; MIDI: offset in content beats. */
    static double contentOffset (const juce::ValueTree& clip)
    {
        return Project::isMidiClip (clip) ? Project::getClipOffsetBeats (clip) : Project::getClipOffset (clip);
    }

    enum class DragMode { move, trimStart, trimEnd };
    struct Preview
    {
        juce::ValueTree clip, track;
        DragMode mode = DragMode::move;
        double start = 0.0, length = 0.0, offset = 0.0;
        double originalStart = 0.0, originalLength = 0.0, anchorBeat = 0.0;
        bool hasMoved = false, collapseOnClick = false;
        std::vector<juce::ValueTree> group; // clips moved together (the selection)
        int originalRow = 0, rowDelta = 0;
    };

    bool belongsToProject (const juce::ValueTree& clip) const
    {
        return clip.hasType (ids::CLIP) && owner.project.indexOfTrack (clip.getParent()) >= 0;
    }

    juce::Point<float> timelinePoint (const juce::MouseEvent& event) const
    {
        return event.position.translated (-(float) owner.getHeaderWidth(), 0.0f);
    }

    juce::ValueTree clipAt (juce::Point<float> point) const
    {
        if (point.x < 0.0f || point.x >= (float) timelineWidth() || point.y < 0.0f)
            return {};
        const auto row = rowAtY (point.y);
        if (row < 0 || isAutomationY (point.y))
            return {};
        const auto track = owner.project.getTrack (row);
        const auto beat = owner.geometry.xToBeat (point.x);
        for (const auto& clip : track)
            if (clip.hasType (ids::CLIP) && beat >= Project::getClipStart (clip) && beat < Project::getClipEnd (clip))
                return clip;
        return {};
    }

    DragMode modeAt (const juce::ValueTree& clip, float x) const
    {
        const auto left = std::abs (x - owner.geometry.beatToX (Project::getClipStart (clip)));
        const auto right = std::abs (x - owner.geometry.beatToX (Project::getClipEnd (clip)));
        if (left <= trimHandleWidth && left <= right)
            return DragMode::trimStart;
        if (right <= trimHandleWidth)
            return DragMode::trimEnd;
        return DragMode::move;
    }

    void updateCursor (juce::Point<float> point)
    {
        const auto clip = clipAt (point);
        auto cursorType = juce::MouseCursor::NormalCursor;
        if (clip.isValid())
            cursorType = modeAt (clip, point.x) == DragMode::move ? juce::MouseCursor::DraggingHandCursor
                                                               : juce::MouseCursor::LeftRightResizeCursor;
        setMouseCursor (cursorType);
    }

    juce::Rectangle<float> clipBounds (int row, double start, double length) const
    {
        return { owner.geometry.beatToX (start), (float) (layout[(size_t) row].top + 2),
                 (float) (length * owner.geometry.pixelsPerBeat), (float) (layout[(size_t) row].automationTop - layout[(size_t) row].top - 4) };
    }

    ClipDrawInfo drawInfo (const juce::ValueTree& clip, const juce::ValueTree& track,
                           double offset, double length) const
    {
        if (Project::isMidiClip (clip))
        {
            ClipDrawInfo info;
            info.name = Project::getClipName (clip);
            info.colour = Project::getTrackColour (track);
            info.looping = Project::isClipLooping (clip);
            info.selected = isSelected (clip);
            info.midiClip = clip;
            info.offsetBeats = offset;
            info.lengthBeats = length;
            info.loopLengthBeats = Project::getClipLoopLength (clip);
            return info;
        }

        auto sample = owner.project.getClipSample (clip);
        const auto missing = sample == nullptr && ! owner.project.getSamplePool().isLoading (Project::getClipFile (clip));

        return { Project::getClipName (clip), Project::getTrackColour (track), std::move (sample),
                 offset, owner.project.beatsToSeconds (length), Project::isClipLooping (clip), isSelected (clip), missing };
    }

    void cancelDrag()
    {
        if (drag.clip.isValid())
        {
            drag = {};
            setMouseCursor (juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void updatePreview (const juce::MouseEvent& event)
    {
        auto& project = owner.project;
        const auto delta = owner.geometry.xToBeat (timelinePoint (event).x) - drag.anchorBeat;
        const auto end = drag.originalStart + drag.originalLength;
        const auto snap = [this, &event] (double beat)
        {
            return event.mods.isAltDown() ? beat : owner.geometry.snap (beat);
        };
        switch (drag.mode)
        {
            case DragMode::move:
            {
                // The group keeps its layout: the earliest clip stops at beat 0.
                auto earliest = drag.originalStart;
                for (const auto& clip : drag.group)
                    earliest = juce::jmin (earliest, Project::getClipStart (clip));
                drag.start = juce::jmax (drag.originalStart - earliest, snap (drag.originalStart + delta));
                // An automation sub-lane maps to its parent track for clip moves.
                auto row = rowAtY (event.position.y);
                if (row < 0)
                    row = event.position.y < 0.0f ? 0 : project.getNumTracks() - 1;
                // Clips only move between tracks of the same kind (audio <-> audio, MIDI <-> MIDI).
                if (groupFits (drag.group, row - drag.originalRow))
                    drag.rowDelta = row - drag.originalRow;
                drag.track = project.getTrack (drag.originalRow + drag.rowDelta);
                break;
            }
            case DragMode::trimStart:
            {
                if (Project::isMidiClip (drag.clip))
                {
                    const auto originalOffset = Project::getClipOffsetBeats (drag.clip);
                    const auto loopLength = Project::getClipLoopLength (drag.clip);
                    const auto looping = Project::isClipLooping (drag.clip) && loopLength > 0.0;
                    const auto earliest = looping ? 0.0 : juce::jmax (0.0, drag.originalStart - originalOffset);
                    drag.start = juce::jlimit (earliest, end - Project::minClipLengthBeats, snap (drag.originalStart + delta));
                    drag.length = end - drag.start;
                    drag.offset = originalOffset + (drag.start - drag.originalStart);
                    if (looping)
                    {
                        drag.offset = std::fmod (drag.offset, loopLength);
                        if (drag.offset < 0.0)
                            drag.offset += loopLength;
                    }
                    break;
                }

                const auto originalOffset = Project::getClipOffset (drag.clip);
                const auto earliest = Project::isClipLooping (drag.clip) ? 0.0
                    : juce::jmax (0.0, drag.originalStart - project.secondsToBeats (originalOffset));
                drag.start = juce::jlimit (earliest, end - Project::minClipLengthBeats,
                                          snap (drag.originalStart + delta));
                drag.length = end - drag.start;
                drag.offset = originalOffset + project.beatsToSeconds (drag.start - drag.originalStart);
                if (const auto sample = project.getClipSample (drag.clip))
                {
                    const auto seconds = sample->getLengthSeconds();
                    if (Project::isClipLooping (drag.clip) && seconds > 0.0)
                    {
                        drag.offset = std::fmod (drag.offset, seconds);
                        if (drag.offset < 0.0)
                            drag.offset += seconds;
                    }
                    else
                        drag.offset = juce::jlimit (0.0, seconds, drag.offset);
                }
                else
                    drag.offset = juce::jmax (0.0, drag.offset);
                break;
            }
            case DragMode::trimEnd:
            {
                auto latest = std::numeric_limits<double>::max();
                if (! Project::isClipLooping (drag.clip) && ! Project::isMidiClip (drag.clip))
                    if (const auto sample = project.getClipSample (drag.clip))
                        latest = drag.originalStart + project.secondsToBeats (sample->getLengthSeconds() - drag.offset);
                const auto earliest = drag.originalStart + Project::minClipLengthBeats;
                const auto newEnd = juce::jlimit (earliest, juce::jmax (earliest, latest), snap (end + delta));
                drag.length = newEnd - drag.originalStart;
                break;
            }
        }
    }

    static juce::Array<juce::ValueTree> toArray (const std::vector<juce::ValueTree>& clips)
    {
        juce::Array<juce::ValueTree> result;
        for (const auto& clip : clips)
            result.add (clip);
        return result;
    }

    juce::Rectangle<float> marqueeArea() const
    {
        return juce::Rectangle<float> (marquee.anchor, marquee.current);
    }

    void updateMarqueeSelection()
    {
        const auto area = marqueeArea();
        auto clips = marquee.initial;
        for (int row = 0; row < owner.project.getNumTracks(); ++row)
            for (const auto& clip : owner.project.getTrack (row))
                if (Project::isClip (clip)
                    && clipBounds (row, Project::getClipStart (clip), Project::getClipLength (clip)).intersects (area)
                    && std::find (clips.begin(), clips.end(), clip) == clips.end())
                    clips.push_back (clip);
        selection = std::move (clips);
        repaint();
    }

    /** True if every clip can move by rowDelta tracks (onto a track of the same kind). */
    bool groupFits (const std::vector<juce::ValueTree>& clips, int rowDelta) const
    {
        const auto& project = owner.project;
        return std::all_of (clips.begin(), clips.end(), [&] (const juce::ValueTree& clip)
        {
            const auto row = project.indexOfTrack (clip.getParent()) + rowDelta;
            return row >= 0 && row < project.getNumTracks()
                && Project::isMidiTrack (project.getTrack (row)) == Project::isMidiClip (clip);
        });
    }

    void moveSelection (int rowDelta, double beatDelta)
    {
        if (selection.empty() || (rowDelta == 0 && juce::exactlyEqual (beatDelta, 0.0))
            || ! groupFits (selection, rowDelta))
            return;
        owner.project.beginTransaction ("Move clips");
        owner.project.moveClips (toArray (selection), rowDelta, beatDelta);
        validateSelection();
        repaint();
    }

    void deleteSelected (const juce::String& actionName)
    {
        if (selection.empty())
            return;
        const auto clips = selection;
        owner.project.beginTransaction (actionName);
        for (const auto& clip : clips)
            if (belongsToProject (clip))
                owner.project.deleteClip (clip);
        select ({});
    }

    void copySelection()
    {
        if (selection.empty())
            return;
        clipClipboard.clear();
        for (const auto& clip : selection)
            clipClipboard.push_back ({ clip.createCopy(), clip.getParent(),
                                       owner.project.indexOfTrack (clip.getParent()), Project::getClipStart (clip) });
    }

    /** Places copies of 'entries' with their first clip at 'beat': rows relative to 'topRow',
        or on their original tracks when that doesn't fit (e.g. MIDI clips onto an audio track). */
    std::vector<juce::ValueTree> placeCopies (const std::vector<ClipboardEntry>& entries, int topRow, double beat)
    {
        auto& project = owner.project;
        auto firstRow = std::numeric_limits<int>::max();
        auto firstStart = std::numeric_limits<double>::max();
        for (const auto& entry : entries)
        {
            firstRow = juce::jmin (firstRow, entry.row);
            firstStart = juce::jmin (firstStart, entry.start);
        }

        const auto targetFor = [&] (const ClipboardEntry& entry, bool relative) -> juce::ValueTree
        {
            const auto track = relative ? project.getTrack (topRow + entry.row - firstRow) : entry.track;
            if (project.indexOfTrack (track) < 0 || Project::isMidiTrack (track) != Project::isMidiClip (entry.clip))
                return {};
            return track;
        };
        const auto relative = std::all_of (entries.begin(), entries.end(),
                                           [&] (const auto& entry) { return targetFor (entry, true).isValid(); });

        std::vector<juce::ValueTree> placed;
        for (const auto& entry : entries)
            if (const auto track = targetFor (entry, relative); track.isValid())
                if (const auto copy = project.pasteClip (track, entry.clip, beat + entry.start - firstStart); copy.isValid())
                    placed.push_back (copy);
        return placed;
    }

    void pasteClips()
    {
        if (clipClipboard.empty())
            return;
        auto& project = owner.project;
        auto topRow = project.indexOfTrack (owner.selectedTrack);
        if (topRow < 0)
            for (const auto& entry : clipClipboard)
                topRow = juce::jmax (topRow, entry.row);
        const auto beat = juce::jmax (0.0, owner.geometry.snap (project.getEngine().getTransport().getPositionBeats()));
        project.beginTransaction ("Paste clips");
        setSelection (placeCopies (clipClipboard, topRow, beat));
    }

    /** FL Ctrl+B: copies of the selection right after it, on the same tracks. */
    void duplicateSelection()
    {
        if (selection.empty())
            return;
        std::vector<ClipboardEntry> entries;
        auto start = std::numeric_limits<double>::max(), end = 0.0;
        for (const auto& clip : selection)
        {
            entries.push_back ({ clip.createCopy(), clip.getParent(),
                                 owner.project.indexOfTrack (clip.getParent()), Project::getClipStart (clip) });
            start = juce::jmin (start, Project::getClipStart (clip));
            end = juce::jmax (end, Project::getClipEnd (clip));
        }
        owner.project.beginTransaction ("Duplicate clips");
        setSelection (placeCopies (entries, 0, end));
    }

    ArrangementView& owner;
    struct Row
    {
        std::unique_ptr<TrackHeader> header;
        std::unique_ptr<AutomationLaneView> automation;
        std::unique_ptr<ResizeHandle> resizeHandle;
        bool expanded = false;
    };
    std::vector<Row> rows;
    std::vector<RowLayout> layout;
    std::vector<juce::ValueTree> selection;
    Preview drag;

    struct Marquee
    {
        bool pending = false, active = false;
        juce::Point<float> anchor, current;     // timeline coordinates
        std::vector<juce::ValueTree> initial;   // selection kept by Shift / Ctrl
    } marquee;
};

/** Retains a drop's results until every decode finishes, preserving file order and
    one undo transaction when background jobs complete out of order. */
struct ArrangementView::ImportBatch
{
    juce::StringArray files;
    std::vector<SamplePool::Ptr> samples;
    juce::ValueTree track;
    double startBeat = 0.0;
    int remaining = 0;
};

/** The whole arrangement in miniature (one thin row per track, clips in the track colour,
    the playhead) with a frame around the visible part. Dragging the frame (or clicking outside
    it, which centres it there first) scrolls the view in time and across tracks; the wheel
    scrolls / zooms like over the lanes. Message thread only. */
class ArrangementView::Overview : public juce::Component
{
public:
    static constexpr int preferredHeight = 34;

    explicit Overview (ArrangementView& view) : owner (view)
    {
        setMouseClickGrabsKeyboardFocus (false);
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    }

    /** Called ~30 Hz and after view changes: repaints only when something it shows moved. */
    void update()
    {
        const auto state = std::make_tuple (owner.geometry.viewStartBeat, owner.geometry.pixelsPerBeat, owner.playheadBeat,
                                            owner.viewport.getViewPositionY(), owner.lanes->getHeight(), totalBeats());
        if (state != lastState)
        {
            lastState = state;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = timelineArea();
        g.fillAll (colours::panelRaised);
        g.setColour (colours::textDim);
        g.setFont (juce::FontOptions (11.0f));
        g.drawText ("OVERVIEW", 10, 0, owner.headerWidth - 20, getHeight(), juce::Justification::centredLeft);

        g.setColour (colours::background);
        g.fillRect (area);

        const auto total = totalBeats();
        const auto scaleX = area.getWidth() / (float) total;
        const auto scaleY = area.getHeight() / (float) juce::jmax (1, owner.lanes->getHeight());
        auto& project = owner.project;
        const auto& layout = owner.lanes->getLayout();

        // Bar lines every few bars so the miniature has a sense of time.
        const auto bar = (double) juce::jmax (1, owner.geometry.beatsPerBar);
        auto step = bar;
        while (step * scaleX < 24.0 && step < total)
            step *= 2.0;
        g.setColour (colours::outline.withAlpha (0.8f));
        for (auto beat = step; beat < total; beat += step)
            g.drawVerticalLine (juce::roundToInt (area.getX() + (float) beat * scaleX), area.getY(), area.getBottom());

        for (int row = 0; row < project.getNumTracks() && row < (int) layout.size(); ++row)
        {
            const auto track = project.getTrack (row);
            const auto top = area.getY() + (float) layout[(size_t) row].top * scaleY;
            const auto height = juce::jmax (1.0f, (float) (layout[(size_t) row].automationTop - layout[(size_t) row].top) * scaleY - 1.0f);
            g.setColour (Project::getTrackColour (track).withAlpha (0.85f));
            for (const auto& clip : track)
                if (Project::isClip (clip))
                    g.fillRect (area.getX() + (float) Project::getClipStart (clip) * scaleX, top,
                                juce::jmax (1.5f, (float) Project::getClipLength (clip) * scaleX), height);
        }

        g.setColour (colours::text);
        g.fillRect (area.getX() + (float) owner.playheadBeat * scaleX, area.getY(), 1.0f, area.getHeight());

        const auto frame = frameBounds();
        g.setColour (colours::accent.withAlpha (0.12f));
        g.fillRect (frame);
        g.setColour (colours::accent);
        g.drawRect (frame, 1.0f);
    }

    void mouseDown (const juce::MouseEvent& event) override
    {
        if (! event.mods.isLeftButtonDown())
            return;
        frozenTotal = totalBeats(); // keep the scale steady while dragging
        if (! frameBounds().contains (event.position))
            centreFrameAt (event.position);
        dragStartBeat = owner.geometry.viewStartBeat;
        dragStartY = owner.viewport.getViewPositionY();
        dragging = true;
    }

    void mouseDrag (const juce::MouseEvent& event) override
    {
        if (! dragging)
            return;
        const auto area = timelineArea();
        const auto offset = event.position - event.mouseDownPosition;
        setView (dragStartBeat + (double) offset.x * frozenTotal / (double) area.getWidth(),
                 dragStartY + juce::roundToInt (offset.y * (float) owner.lanes->getHeight() / area.getHeight()));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        dragging = false;
        frozenTotal = 0.0;
        update();
    }

    void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        owner.scrollOrZoom (event, wheel, false);
    }

private:
    juce::Rectangle<float> timelineArea() const
    {
        return getLocalBounds().withTrimmedLeft (owner.headerWidth).reduced (2, 3).toFloat();
    }

    double visibleBeats() const { return owner.geometry.widthToBeats ((float) owner.lanes->timelineWidth()); }

    /** Song length plus some room, and always the whole visible range. */
    double totalBeats() const
    {
        if (frozenTotal > 0.0)
            return frozenTotal;
        const auto bar = (double) juce::jmax (1, owner.geometry.beatsPerBar);
        auto end = 0.0;
        for (int i = 0; i < owner.project.getNumTracks(); ++i)
            for (const auto& clip : owner.project.getTrack (i))
                if (Project::isClip (clip))
                    end = juce::jmax (end, Project::getClipEnd (clip));
        end = std::max ({ end + 4.0 * bar, 16.0 * bar, owner.playheadBeat + bar,
                            owner.geometry.viewStartBeat + visibleBeats() });
        return std::ceil (end / bar) * bar;
    }

    juce::Rectangle<float> frameBounds() const
    {
        const auto area = timelineArea();
        const auto scaleX = area.getWidth() / (float) totalBeats();
        const auto lanesHeight = (float) juce::jmax (1, owner.lanes->getHeight());
        const auto y = area.getY() + area.getHeight() * (float) owner.viewport.getViewPositionY() / lanesHeight;
        const auto h = area.getHeight() * juce::jmin (1.0f, (float) owner.viewport.getMaximumVisibleHeight() / lanesHeight);
        return { area.getX() + (float) owner.geometry.viewStartBeat * scaleX, y,
                 juce::jmax (4.0f, (float) visibleBeats() * scaleX), juce::jmax (4.0f, h) };
    }

    void centreFrameAt (juce::Point<float> point)
    {
        const auto area = timelineArea();
        const auto frame = frameBounds();
        const auto beat = (double) (point.x - area.getX()) / (double) area.getWidth() * totalBeats();
        const auto y = (point.y - area.getY()) / area.getHeight() * (float) owner.lanes->getHeight();
        setView (beat - visibleBeats() * 0.5,
                 juce::roundToInt (y - frame.getHeight() / area.getHeight() * (float) owner.lanes->getHeight() * 0.5f));
    }

    void setView (double startBeat, int viewY)
    {
        owner.geometry.viewStartBeat = juce::jmax (0.0, startBeat);
        owner.viewport.setViewPosition (0, juce::jmax (0, viewY));
        owner.geometryChanged();
    }

    ArrangementView& owner;
    double frozenTotal = 0.0, dragStartBeat = 0.0;
    int dragStartY = 0;
    bool dragging = false;
    std::tuple<double, double, double, int, int, double> lastState;
};

ArrangementView::ArrangementView (Project& p)
    : project (p), state (project.getState()), ruler (geometry, project.getEngine().getTransport()),
      lanes (std::make_unique<Lanes> (*this))
{
    auto& transport = project.getEngine().getTransport();
    geometry.beatsPerBar = transport.getBeatsPerBar();
    playheadBeat = transport.getPositionBeats();
    lastBpm = transport.getBpm();

    overview = std::make_unique<Overview> (*this);
    addAndMakeVisible (*overview);
    addAndMakeVisible (ruler);
    ruler.onZoom = [this] (float anchorX, double factor)
    {
        geometry.zoomAround (anchorX, factor);
        geometryChanged();
    };
    viewport.setViewedComponent (lanes.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    viewport.setWantsKeyboardFocus (false);
    viewport.getVerticalScrollBar().setMouseClickGrabsKeyboardFocus (false);
    addAndMakeVisible (viewport);
    auto handle = std::make_unique<ResizeHandle> (true);
    handle->getValue = [this] { return getHeaderWidth(); };
    handle->onResize = [this] (int width) { setHeaderWidth (width); };
    handle->onFinish = [this]
    {
        if (onHeaderWidthChanged)
            onHeaderWidthChanged (headerWidth);
    };
    handle->onScroll = [this] (const auto& event, const auto& wheel)
    {
        scrollOrZoom (event, wheel, getLocalPoint (event.eventComponent, event.position).y
                                     >= (float) topHeight());
    };
    addAndMakeVisible (*handle);
    headerResizeHandle = std::move (handle);
    state.addListener (this);
}

ArrangementView::~ArrangementView()
{
    state.removeListener (this);
    viewport.setViewedComponent (nullptr, false);
}

void ArrangementView::setHeaderWidth (int width)
{
    width = juce::jlimit (TrackHeader::minWidth, TrackHeader::maxWidth, width);
    if (headerWidth == width)
        return;
    headerWidth = width;
    resized();
    repaint();
}

juce::Component& ArrangementView::getLanesComponent() noexcept { return *lanes; }
juce::ApplicationCommandTarget& ArrangementView::getCommandTarget() noexcept { return *lanes; }

void ArrangementView::setSelectedTrack (juce::ValueTree track)
{
    selectedTrack = track;
    lanes->updateHeaderSelection();

    if (auto* header = lanes->findHeader (track))
    {
        const auto area = viewport.getViewArea();
        const auto bounds = header->getBounds();
        if (bounds.getY() < area.getY())
            viewport.setViewPosition (0, bounds.getY());
        else if (bounds.getBottom() > area.getBottom())
            viewport.setViewPosition (0, bounds.getBottom() - area.getHeight());
    }
}

void ArrangementView::startRenamingTrack (juce::ValueTree track)
{
    setSelectedTrack (track);
    if (auto* header = lanes->findHeader (track))
        header->startRename();
}

void ArrangementView::zoomBy (double factor)
{
    const auto width = (float) lanes->timelineWidth();
    const auto playheadX = geometry.beatToX (playheadBeat);
    geometry.zoomAround (playheadX >= 0.0f && playheadX <= width ? playheadX : width * 0.5f, factor);
    geometryChanged();
}

void ArrangementView::zoomToFit()
{
    const auto width = (float) lanes->timelineWidth();
    if (width <= 0.0f)
        return;
    auto end = (double) geometry.beatsPerBar * 4.0;
    for (int i = 0; i < project.getNumTracks(); ++i)
        for (const auto& child : project.getTrack (i))
            if (Project::isClip (child))
                end = juce::jmax (end, Project::getClipEnd (child));
    geometry.viewStartBeat = 0.0;
    geometry.pixelsPerBeat = juce::jlimit (TimelineGeometry::minPixelsPerBeat, TimelineGeometry::maxPixelsPerBeat,
                                          (double) width / (end * 1.05));
    geometryChanged();
}

void ArrangementView::showAutomationForTracksWithAutomation()
{
    lanes->showAutomationForTracksWithAutomation();
}

void ArrangementView::refresh()
{
    lanes->refreshHeaders();
    overview->update(); // vertical scrolling, playhead
    auto& transport = project.getEngine().getTransport();
    const auto oldBeat = playheadBeat;
    playheadBeat = transport.getPositionBeats();
    bool changed = false;
    if (geometry.beatsPerBar != transport.getBeatsPerBar() || ! juce::exactlyEqual (lastBpm, transport.getBpm()))
    {
        geometry.beatsPerBar = transport.getBeatsPerBar();
        lastBpm = transport.getBpm();
        changed = true;
    }

    const auto visibleBeats = geometry.widthToBeats ((float) lanes->timelineWidth());
    // Follow while playing, and after a jump while stopped (stop / Home / Ctrl+arrows); just
    // scrolling the view never moves the playhead, so it doesn't snap back.
    const auto jumped = ! juce::exactlyEqual (oldBeat, playheadBeat);
    if (followPlayhead && (transport.isPlaying() || jumped) && visibleBeats > 0.0
        && (playheadBeat < geometry.viewStartBeat || playheadBeat >= geometry.viewStartBeat + visibleBeats))
    {
        geometry.viewStartBeat = juce::jmax (0.0, std::floor (playheadBeat / visibleBeats) * visibleBeats);
        changed = true;
    }
    if (changed)
        geometryChanged();
    else if (! juce::exactlyEqual (oldBeat, playheadBeat))
    {
        ruler.repaint();
        lanes->repaintPlayhead (oldBeat);
        lanes->repaintPlayhead (playheadBeat);
    }
}

void ArrangementView::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    g.setColour (colours::panelRaised);
    g.fillRect (0, Overview::preferredHeight, headerWidth, TimeRuler::preferredHeight);
    g.setColour (colours::textDim);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("TRACKS", 10, Overview::preferredHeight, headerWidth - 20, TimeRuler::preferredHeight,
                juce::Justification::centredLeft);
}

void ArrangementView::resized()
{
    overview->setBounds (getLocalBounds().withHeight (Overview::preferredHeight));
    viewport.setBounds (getLocalBounds().withTrimmedTop (topHeight()));
    lanes->resized();
    const auto height = juce::jmax (viewport.getMaximumVisibleHeight(),
                                   lanes->tracksHeight() + Project::defaultTrackHeight);
    // Showing/hiding the scrollbar changes the available width.
    lanes->setSize (viewport.getWidth(), height);
    lanes->setSize (viewport.getMaximumVisibleWidth(), height);
    ruler.setBounds (headerWidth, Overview::preferredHeight, lanes->timelineWidth(), TimeRuler::preferredHeight);
    headerResizeHandle->setBounds (headerWidth - 2, Overview::preferredHeight, 5, getHeight() - Overview::preferredHeight);
    headerResizeHandle->toFront (false);
    geometryChanged();
}

int ArrangementView::topHeight() const
{
    return Overview::preferredHeight + TimeRuler::preferredHeight;
}

void ArrangementView::geometryChanged()
{
    ruler.repaint();
    lanes->repaint();
    overview->update();
}

void ArrangementView::mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    scrollOrZoom (event, wheel, false);
}

void ArrangementView::scrollOrZoom (const juce::MouseEvent& event,
                                    const juce::MouseWheelDetails& wheel, bool overLanes)
{
    const auto point = ruler.getLocalPoint (event.eventComponent, event.position);
    if (commandDown (event.mods))
    {
        const auto delta = std::abs (wheel.deltaY) > 0.0f ? wheel.deltaY : wheel.deltaX;
        geometry.zoomAround (juce::jlimit (0.0f, (float) lanes->timelineWidth(), point.x),
                             std::exp ((double) delta * 2.0));
        geometryChanged();
        return;
    }
    const auto vertical = overLanes && ! event.mods.isShiftDown()
        && std::abs (wheel.deltaY) > std::abs (wheel.deltaX)
        && lanes->tracksHeight() > viewport.getMaximumVisibleHeight();
    if (vertical)
    {
        viewport.setViewPosition (0, viewport.getViewPositionY() - juce::roundToInt (wheel.deltaY * 180.0f));
        return;
    }
    const auto delta = std::abs (wheel.deltaX) > 0.0f ? wheel.deltaX : wheel.deltaY;
    geometry.scrollBy (-delta * 240.0f);
    geometryChanged();
}

bool ArrangementView::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
        if (project.getSamplePool().getFormats().findFormatForFileExtension (juce::File (path).getFileExtension()) != nullptr)
            return true;
    return false;
}

void ArrangementView::filesDropped (const juce::StringArray& files, int x, int y)
{
    if (! viewport.getBounds().contains (x, y))
        return;
    const auto point = lanes->getLocalPoint (this, juce::Point<int> (x, y));
    const auto timelineX = point.x - headerWidth;
    if (timelineX < 0 || timelineX >= lanes->timelineWidth() || point.y < 0)
        return;

    auto batch = std::make_shared<ImportBatch>();
    for (const auto& path : files)
        if (project.getSamplePool().getFormats().findFormatForFileExtension (juce::File (path).getFileExtension()) != nullptr)
            batch->files.add (path);
    if (batch->files.isEmpty())
        return;

    // File drops on an automation sub-lane use its parent track too.
    const auto row = lanes->rowAtY ((float) point.y);
    if (row < 0 || Project::isMidiTrack (project.getTrack (row)))
    {
        const auto oldCount = project.getNumTracks();
        if (onAddTrackRequested)
            onAddTrackRequested();
        if (project.getNumTracks() <= oldCount)
            return;
        batch->track = project.getTrack (project.getNumTracks() - 1);
    }
    else
        batch->track = project.getTrack (row);

    batch->startBeat = juce::jmax (0.0, geometry.snap (geometry.xToBeat ((float) timelineX)));
    batch->remaining = batch->files.size();
    batch->samples.resize ((size_t) batch->remaining);
    const juce::Component::SafePointer<ArrangementView> safeThis (this);
    for (int i = 0; i < batch->files.size(); ++i)
        project.getSamplePool().loadAsync (juce::File (batch->files[i]), [safeThis, batch, i] (SamplePool::Ptr sample)
        {
            if (safeThis == nullptr)
                return;
            batch->samples[(size_t) i] = std::move (sample);
            if (--batch->remaining == 0)
                safeThis->finishImport (*batch);
        });
}

void ArrangementView::finishImport (const ImportBatch& batch)
{
    if (project.indexOfTrack (batch.track) < 0)
        return;
    auto beat = batch.startBeat;
    bool beganTransaction = false;
    juce::ValueTree lastClip;
    for (int i = 0; i < batch.files.size(); ++i)
    {
        if (batch.samples[(size_t) i] == nullptr)
            continue;
        if (! beganTransaction)
        {
            project.beginTransaction ("Import audio files");
            beganTransaction = true;
        }
        const auto clip = project.addClip (batch.track, juce::File (batch.files[i]), beat);
        if (clip.isValid())
        {
            beat = Project::getClipEnd (clip);
            lastClip = clip;
        }
    }
    if (lastClip.isValid())
        lanes->select (lastClip);
}

void ArrangementView::modelChanged (bool tracksChanged)
{
    lanes->validateSelection();
    if (tracksChanged)
    {
        lanes->syncHeaders();
        resized();
    }
    lanes->refreshAutomation();
    lanes->repaint();
    overview->repaint(); // clips changed
}

void ArrangementView::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree.hasType (ids::TRACK) && property == ids::height)
    {
        // Layout-only state: avoid rebuilding automation target lists on every drag pixel.
        resized();
        return;
    }
    modelChanged (false);
}

void ArrangementView::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&)
{
    modelChanged (parent == state);
}

void ArrangementView::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int)
{
    modelChanged (parent == state);
}

void ArrangementView::valueTreeChildOrderChanged (juce::ValueTree& parent, int, int)
{
    modelChanged (parent == state);
}

} // namespace daw
