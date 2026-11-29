#include "MainComponent.h"

#include <algorithm>

namespace daw
{

MainComponent::MainComponent (PluginHost::FormatSetup formats) : pluginHost (std::move (formats))
{
    setLookAndFeel (&lookAndFeel);
    juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    // Restore the catalogue. Scanning is always explicitly requested by the user.
    pluginHost.setDeadMansPedalFile (getSettingsFolder().getChildFile ("plugin-scan-in-progress.txt"));
    if (const auto xml = juce::parseXML (getSettingsFolder().getChildFile ("plugins.xml")))
        pluginHost.restoreKnownList (*xml);
    pluginHost.onScanFinished = [this] { savePluginList(); };
    project.setPluginHost (&pluginHost);

    // Clips whose sample was still decoding were skipped in the engine snapshot.
    samplePool.onSampleAdded = [this] (const juce::String&)
    {
        project.syncAllTracks();
        arrangement.repaint();
    };
    samplePool.onLoadFailed = [this] (const juce::String&) { arrangement.repaint(); };

    transportBar.onFileMenu = [this] { showFileMenu(); };
    transportBar.onPlay = [this] { play(); };
    transportBar.onStop = [this] { stop(); };
    transportBar.onModeChanged = [this] (bool pattern) { setPatternMode (pattern); };
    addAndMakeVisible (positionBar);
    transportBar.onAddTrack = [this] { addTrack(); };
    transportBar.onAddMidiTrack = [this] { addMidiTrack(); };
    transportBar.onAddDrumTrack = [this] { addDrumTrack(); };
    transportBar.onAudioSettings = [this] { showPreferences (PreferencesPanel::Page::audio); };
    transportBar.onToggleView = [this] { setShowingMixer (! showingMixer); };
    addAndMakeVisible (transportBar);
    addAndMakeVisible (commandToolbar);

    arrangement.onAddTrackRequested = [this] { addTrack(); };
    arrangement.onTrackSelected = [this] (juce::ValueTree track) { selectTrack (track); };
    arrangement.onClipSelected = [this] (juce::ValueTree clip)
    {
        if (Project::isMidiClip (clip))
            lastSelectedMidiClip = clip;

        if (Project::isMidiClip (clip) && detail.getTab() == DetailView::Tab::clip)
            detail.showClip (clip);
    };
    arrangement.onClipDoubleClicked = [this] (juce::ValueTree clip)
    {
        if (Project::isMidiClip (clip))
            lastSelectedMidiClip = clip;

        selectTrack (clip.getParent());
        detail.showClip (clip);
    };
    addAndMakeVisible (arrangement);

    detail.onPreviewNote = [this] (int pitch, float velocity, bool on) { playLiveNote (pitch, velocity, on); };
    detail.onOpenPluginEditor = [this] (juce::ValueTree d) { pluginWindows.open (d); };
    detail.onManagePlugins = [this] { showPluginManager(); };
    addAndMakeVisible (detail);

    // Resizable bottom panel (Ableton's detail view): drag the divider, double-click to collapse.
    juce::PropertiesFile::Options options;
    options.applicationName = "diyDaw";
    options.folderName = "diyDaw";
    options.filenameSuffix = ".settings";
    options.osxLibrarySubFolder = "Application Support";
    appSettings.setStorageParameters (options);

    if (auto* s = appSettings.getUserSettings())
    {
        pluginHost.setExtraSearchPaths (juce::FileSearchPath (s->getValue ("pluginFolders")));
        detailHeight = s->getIntValue ("detailHeight", DetailView::preferredHeight);
        detailCollapsed = s->getBoolValue ("detailCollapsed", false);
        arrangement.setHeaderWidth (s->getIntValue ("headerWidth", TrackHeader::preferredWidth));
        detail.getPianoRoll().setRowHeight ((float) s->getDoubleValue ("pianoRollRowHeight", PianoRoll::defaultRowHeight));
        detail.getPianoRoll().setKeyboardWidth (s->getIntValue ("pianoRollKeyboardWidth", PianoRoll::defaultKeyboardWidth));
    }

    detail.getPianoRoll().onLayoutChanged = [this] { saveLayout(); };

    // ---- keyboard shortcuts -------------------------------------------------------------
    jassert (commands::findDefaultKeyConflicts().isEmpty());
    commandManager.registerAllCommandsForTarget (this);
    if (auto* s = appSettings.getUserSettings())
        if (const auto xml = s->getXmlValue ("keyMappings"))
            commandManager.getKeyMappings()->restoreFromXml (*xml);
    commandManager.getKeyMappings()->addChangeListener (this);
    transportBar.updateShortcutTooltips (*commandManager.getKeyMappings());
    // The editors check the mappings right after their own keyPressed, before a parent
    // viewport can take arrow / page keys for scrolling.
    arrangement.getLanesComponent().addKeyListener (commandManager.getKeyMappings());
    detail.getPianoRoll().addKeyListener (commandManager.getKeyMappings());
    lastEditor = &arrangement.getCommandTarget();
    juce::Desktop::getInstance().addFocusChangeListener (this);

    arrangement.onHeaderWidthChanged = [this] (int) { saveLayout(); };

    detailDivider.onDragStart = [this]
    {
        if (detailCollapsed)
        {
            detailCollapsed = false;
            detailHeight = DetailView::headerHeight + 40;
        }
        detailHeightAtDragStart = detail.getHeight();
    };
    detailDivider.onDrag = [this] (int deltaY)
    {
        detailHeight = detailHeightAtDragStart - deltaY;
        resized();
    };
    detailDivider.onDragEnd = [this] { saveLayout(); };
    detailDivider.onDoubleClick = [this]
    {
        detailCollapsed = ! detailCollapsed;
        resized();
        saveLayout();
    };
    addAndMakeVisible (detailDivider);

    masterStrip.onSelected = [this] { detail.showMaster(); };
    masterStrip.setTooltip ("Click to show the master effects");

    stripViewport.setViewedComponent (&stripHolder, false);
    stripViewport.setScrollBarsShown (false, true);
    mixer.addAndMakeVisible (stripViewport);
    mixer.addAndMakeVisible (masterStrip);
    addChildComponent (mixer);

    projectState.addListener (this);
    project.newDocument (2, 2);
    syncStrips();

    // Ask for stereo out, no inputs. A failure (e.g. no device) leaves the UI usable
    // and the user can pick a device from the Audio... dialog.
    const auto error = deviceManager.initialiseWithDefaultDevices (0, 2);
    if (error.isNotEmpty())
    {
        DBG ("Audio device error: " << error);
    }
    else if ([[maybe_unused]] auto* device = deviceManager.getCurrentAudioDevice())
    {
        DBG ("Audio device: " << device->getTypeName() << " / " << device->getName() << " @ "
             << device->getCurrentSampleRate() << " Hz, " << device->getCurrentBufferSizeSamples() << " samples");
    }

    deviceManager.addAudioCallback (this);
    enableMidiInputs();

    setShowingMixer (false);
    setWantsKeyboardFocus (true);
    setSize (1280, 760);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    juce::Desktop::getInstance().removeFocusChangeListener (this);
    commandManager.getKeyMappings()->removeChangeListener (this);
    arrangement.getLanesComponent().removeKeyListener (commandManager.getKeyMappings());
    detail.getPianoRoll().removeKeyListener (commandManager.getKeyMappings());
    if (preferencesWindow != nullptr)
        delete preferencesWindow.getComponent();
    pluginWindows.closeAll();
    if (pluginManagerWindow != nullptr)
        delete pluginManagerWindow.getComponent();
    pluginHost.stopScan();
    deviceManager.removeMidiInputDeviceCallback ({}, this);
    exportJob.reset(); // stops the export thread before the project goes away
    if (exportWindow != nullptr)
        delete exportWindow.getComponent();
    projectState.removeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();

    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

// ---- audio thread ---------------------------------------------------------

void MainComponent::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    engine.prepare (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
}

void MainComponent::audioDeviceStopped() {}

void MainComponent::audioDeviceIOCallbackWithContext (const float* const*, int,
                                                      float* const* outputChannelData, int numOutputChannels,
                                                      int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    // Wraps the device's channel pointers; no allocation for <= 32 channels.
    juce::AudioBuffer<float> out (outputChannelData, numOutputChannels, numSamples);
    engine.render (out, numSamples);
}

// ---- message thread -------------------------------------------------------

void MainComponent::timerCallback()
{
    pluginWindows.prune();
    engine.collectGarbage();
    updatePlaybackRange();
    transportBar.refresh();
    commandToolbar.refresh();
    positionBar.refresh();
    detail.refresh();
    updateTitle();

    if (selectedTrack.isValid() && project.indexOfTrack (selectedTrack) < 0)
        selectTrack ({});

    if (showingMixer)
    {
        for (auto& s : strips)
            s->refresh();

        masterStrip.refresh();
    }
    else
    {
        arrangement.refresh();
    }
}

void MainComponent::addTrack()
{
    selectTrack (project.addTrack()); // syncStrips() runs from the ValueTree listener
}

void MainComponent::addDrumTrack()
{
    const auto track = project.addTrack ({}, Project::TrackKind::drums);
    selectTrack (track);
    detail.setTab (DetailView::Tab::device);
}

void MainComponent::addMidiTrack()
{
    const auto track = project.addTrack ({}, Project::TrackKind::midi);
    selectTrack (track);
    detail.setTab (DetailView::Tab::device);
}

// ---- pattern / song -----------------------------------------------------------------

juce::ValueTree MainComponent::getPatternClip() const
{
    const auto isLive = [this] (const juce::ValueTree& clip)
    {
        return Project::isMidiClip (clip) && project.indexOfTrack (clip.getParent()) >= 0;
    };

    if (const auto open = detail.getTab() == DetailView::Tab::clip ? detail.getPianoRoll().getClip()
                                                                    : juce::ValueTree();
        isLive (open))
        return open;

    return isLive (lastSelectedMidiClip) ? lastSelectedMidiClip : juce::ValueTree();
}

void MainComponent::setPatternMode (bool shouldBeOn)
{
    if (shouldBeOn && ! getPatternClip().isValid())
    {
        transportBar.setPatternMode (false);
        showError ("Pattern mode", "Open a MIDI clip first (double-click it, or double-click an empty "
                                   "spot on a MIDI track to create one). Pattern mode then loops only that clip.");
        return;
    }

    patternMode = shouldBeOn;
    transportBar.setPatternMode (patternMode);
    updatePlaybackRange();

    auto& transport = engine.getTransport();
    if (const auto clip = getPatternClip(); patternMode && clip.isValid())
        transport.setPositionBeats (Project::getClipStart (clip));
}

void MainComponent::updatePlaybackRange()
{
    auto& transport = engine.getTransport();
    const auto clip = patternMode ? getPatternClip() : juce::ValueTree();

    if (patternMode && ! clip.isValid())
    {
        patternMode = false; // the clip was deleted or the project replaced
        transportBar.setPatternMode (false);
    }

    if (patternMode)
    {
        const auto start = Project::getClipStart (clip);
        const auto end = Project::getClipEnd (clip);
        transport.setLoop (start, end);
        transport.setLoopEnabled (true);
        engine.setIsolatedTrack ((int) clip.getParent()[ids::engineIndex]);
        positionBar.setRange (start, end, true);

        // Edits can move the clip away from the playhead: bring it back inside.
        const auto pos = transport.getPositionBeats();
        if (transport.isPlaying() && (pos < start - 1.0e-9 || pos >= end))
            transport.setPositionBeats (start);
    }
    else
    {
        transport.setLoopEnabled (false);
        engine.setIsolatedTrack (-1);

        const auto beatsPerBar = (double) juce::jmax (1, transport.getBeatsPerBar());
        const auto songEnd = std::ceil (ProjectRenderer::getProjectEndBeat (project) / beatsPerBar) * beatsPerBar;
        positionBar.setRange (0.0, std::max ({ songEnd + beatsPerBar, 4.0 * beatsPerBar,
                                                 std::ceil (transport.getPositionBeats() / beatsPerBar + 1.0) * beatsPerBar }),
                              false);
    }
}

void MainComponent::play()
{
    auto& transport = engine.getTransport();

    if (const auto clip = getPatternClip(); patternMode && clip.isValid())
    {
        const auto pos = transport.getPositionBeats();
        if (pos < Project::getClipStart (clip) || pos >= Project::getClipEnd (clip))
            transport.setPositionBeats (Project::getClipStart (clip));
    }

    transport.play();
}

void MainComponent::stop()
{
    // Ableton/FL: first press stops, second press returns to the start (of the pattern).
    auto& transport = engine.getTransport();

    if (transport.isPlaying())
        transport.stop();
    else if (const auto clip = getPatternClip(); patternMode && clip.isValid())
        transport.setPositionBeats (Project::getClipStart (clip));
    else
        transport.setPositionBeats (0.0);
}

// ---- live notes -------------------------------------------------------------------

void MainComponent::selectTrack (juce::ValueTree track)
{
    if (track == selectedTrack && track.isValid())
        return;

    // Release whatever the old track was playing live.
    for (const auto& [key, pitch] : heldKeys)
        playLiveNote (pitch, 0.0f, false);
    heldKeys.clear();

    selectedTrack = track;
    arrangement.setSelectedTrack (track);
    for (auto& strip : strips)
        strip->setSelected (strip->getTrack() == track);
    liveTrackIndex.store (Project::isMidiTrack (track) ? (int) track[ids::engineIndex] : -1);
    detail.showTrack (track);
}

void MainComponent::playLiveNote (int pitch, float velocity, bool isNoteOn)
{
    if (const auto index = liveTrackIndex.load(); index >= 0)
        engine.getTrack (index).pushLiveNote (pitch, velocity, isNoteOn);
}

void MainComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    if (message.isNoteOn())
        playLiveNote (message.getNoteNumber(), message.getFloatVelocity(), true);
    else if (message.isNoteOff())
        playLiveNote (message.getNoteNumber(), 0.0f, false);
    else if (message.isAllNotesOff() || message.isAllSoundOff())
        for (int p = 0; p < 128; ++p)
            playLiveNote (p, 0.0f, false);
}

void MainComponent::enableMidiInputs()
{
    // Every connected MIDI input plays the selected MIDI track (like Ableton's auto-arm).
    for (const auto& input : juce::MidiInput::getAvailableDevices())
        deviceManager.setMidiInputDeviceEnabled (input.identifier, true);

    deviceManager.addMidiInputDeviceCallback ({}, this);
}

namespace
{
    /** Ableton computer-keyboard layout: semitone offsets from the current octave's C. */
    int keyToSemitone (int keyCode)
    {
        static const juce::String keys ("awsedftgyhujkolp;");
        const auto index = keys.indexOfChar ((juce::juce_wchar) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) keyCode));
        return index;
    }
}

bool MainComponent::handleComputerKeyboard (const juce::KeyPress& key)
{
    if (key.getModifiers().isAnyModifierKeyDown() || liveTrackIndex.load() < 0)
        return false;

    const auto code = key.getKeyCode();
    const auto lower = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) code);

    if (lower == 'z' || lower == 'x')
    {
        keyboardOctave = juce::jlimit (-2, 8, keyboardOctave + (lower == 'x' ? 1 : -1));
        return true;
    }

    if (lower == 'c' || lower == 'v')
    {
        keyboardVelocity = juce::jlimit (0.05f, 1.0f, keyboardVelocity + (lower == 'v' ? 0.1f : -0.1f));
        return true;
    }

    const auto semitone = keyToSemitone (code);
    if (semitone < 0)
        return false;

    if (heldKeys.count (code) == 0) // ignore auto-repeat
    {
        const auto pitch = (keyboardOctave + 2) * 12 + semitone;
        if (pitch >= 0 && pitch <= 127)
        {
            heldKeys[code] = pitch;
            playLiveNote (pitch, keyboardVelocity, true);
        }
    }

    return true;
}

bool MainComponent::keyStateChanged (bool)
{
    // Note-offs for computer-keyboard notes whose key was released.
    auto handled = false;

    for (auto it = heldKeys.begin(); it != heldKeys.end();)
    {
        if (! juce::KeyPress::isKeyCurrentlyDown (it->first))
        {
            playLiveNote (it->second, 0.0f, false);
            it = heldKeys.erase (it);
            handled = true;
        }
        else
            ++it;
    }

    return handled;
}

void MainComponent::syncStrips()
{
    // Keep strips whose track still exists, in model order; make strips for new tracks.
    std::vector<std::unique_ptr<TrackStrip>> updated;

    for (int i = 0; i < project.getNumTracks(); ++i)
    {
        const auto track = project.getTrack (i);
        auto existing = std::find_if (strips.begin(), strips.end(),
                                      [&track] (const auto& s) { return s != nullptr && s->getTrack() == track; });

        if (existing != strips.end())
            updated.push_back (std::move (*existing));
        else
        {
            auto strip = std::make_unique<TrackStrip> (project, track);
            strip->onClicked = [this, track] { selectTrack (track); };
            strip->setSelected (track == selectedTrack);
            stripHolder.addAndMakeVisible (*strip);
            updated.push_back (std::move (strip));
        }
    }

    strips = std::move (updated);
    layoutStrips();
}

void MainComponent::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&)
{
    if (parent == projectState)
        syncStrips();
}

void MainComponent::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int)
{
    pluginWindows.prune();
    if (parent == projectState)
        syncStrips();
}

void MainComponent::valueTreeChildOrderChanged (juce::ValueTree& parent, int, int)
{
    if (parent == projectState)
        syncStrips();
}

// ---- files --------------------------------------------------------------------

namespace
{
    const juce::String fileWildcard = juce::String ("*") + Project::fileExtension;

    juce::File defaultProjectFolder()
    {
        return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("diyDaw");
    }
}

juce::String MainComponent::getDocumentTitle() const
{
    const auto file = project.getFile();
    const auto name = file == juce::File() ? juce::String ("Untitled") : file.getFileNameWithoutExtension();
    return name + (project.hasUnsavedChanges() ? "*" : "") + " - diyDaw";
}

void MainComponent::updateTitle()
{
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
        if (const auto title = getDocumentTitle(); window->getName() != title)
            window->setName (title);
}

void MainComponent::showError (const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle (title)
                                      .withMessage (message)
                                      .withButton ("OK", 0)
                                      .withAssociatedComponent (this),
                                  nullptr);
}

void MainComponent::confirmDiscardingChanges (std::function<void()> action)
{
    if (! project.hasUnsavedChanges())
    {
        action();
        return;
    }

    const auto name = project.getFile() == juce::File() ? juce::String ("Untitled")
                                                        : project.getFile().getFileNameWithoutExtension();

    juce::Component::SafePointer<MainComponent> safeThis (this);

    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                      .withTitle ("Unsaved changes")
                                      .withMessage ("Save changes to \"" + name + "\" before closing it?")
                                      .withButton ("Save", 1)
                                      .withButton ("Don't Save", 2)
                                      .withButton ("Cancel", 0)
                                      .withAssociatedComponent (this),
                                  [safeThis, action = std::move (action)] (int result)
                                  {
                                      if (safeThis == nullptr || result == 0)
                                          return;

                                      if (result == 2)
                                          action();
                                      else
                                          safeThis->saveProject ([action] (bool saved) { if (saved) action(); });
                                  });
}

void MainComponent::newProject()
{
    confirmDiscardingChanges ([this]
    {
        engine.getTransport().stop();
        engine.getTransport().setPositionBeats (0.0);
        pluginWindows.closeAll();
        project.newDocument (2, 2);
    });
}

void MainComponent::openProject()
{
    confirmDiscardingChanges ([this]
    {
        const auto start = project.getFile() != juce::File() ? project.getFile().getParentDirectory()
                                                             : defaultProjectFolder();

        fileChooser = std::make_unique<juce::FileChooser> ("Open Project", start, fileWildcard);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& chooser)
                                  {
                                      if (const auto file = chooser.getResult(); file != juce::File())
                                          openProject (file);
                                  });
    });
}

void MainComponent::openProject (const juce::File& file)
{
    engine.getTransport().stop();
    engine.getTransport().setPositionBeats (0.0);

    pluginWindows.closeAll();
    if (const auto result = project.loadFrom (file); result.failed())
        showError ("Couldn't open project", result.getErrorMessage());
}

void MainComponent::saveProject (std::function<void (bool)> then)
{
    if (project.getFile() == juce::File())
    {
        saveProjectAs (std::move (then));
        return;
    }

    const auto result = project.saveTo (project.getFile());
    if (result.failed())
        showError ("Couldn't save project", result.getErrorMessage());

    if (then)
        then (result.wasOk());
}

void MainComponent::saveProjectAs (std::function<void (bool)> then)
{
    auto start = project.getFile();
    if (start == juce::File())
    {
        defaultProjectFolder().createDirectory();
        start = defaultProjectFolder().getChildFile (juce::String ("Untitled") + Project::fileExtension);
    }

    fileChooser = std::make_unique<juce::FileChooser> ("Save Project", start, fileWildcard);
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this, then = std::move (then)] (const juce::FileChooser& chooser)
                              {
                                  auto file = chooser.getResult();
                                  if (file == juce::File())
                                  {
                                      if (then)
                                          then (false);
                                      return;
                                  }

                                  file = file.withFileExtension (Project::fileExtension);
                                  const auto result = project.saveTo (file);
                                  if (result.failed())
                                      showError ("Couldn't save project", result.getErrorMessage());

                                  if (then)
                                      then (result.wasOk());
                              });
}

void MainComponent::requestQuit (std::function<void()> quit)
{
    confirmDiscardingChanges ([this, quit = std::move (quit)]
    {
        pluginWindows.closeAll();
        quit();
    });
}

void MainComponent::showFileMenu()
{
    auto* cm = &commandManager;
    const auto addItems = [cm] (juce::PopupMenu& menu, std::initializer_list<int> ids)
    {
        for (const auto id : ids)
            if (id == 0)
                menu.addSeparator();
            else
                menu.addCommandItem (cm, id);
    };

    juce::PopupMenu menu;
    addItems (menu, { commands::newProject, commands::openProject, 0, commands::saveProject, commands::saveProjectAs, 0, commands::exportAudio, 0 });
    menu.addItem ("Plugins...", [this] { showPluginManager(); });
    if (pluginHost.getKnownPlugins().getNumTypes() == 0)
        menu.addItem ("No plugins yet - open Plugins... and press Scan", false, false, [] {});
    addItems (menu, { commands::showPreferences, commands::showShortcuts, 0 });

    juce::PopupMenu edit, view, tracks, transport;
    addItems (edit, { commands::undo, commands::redo, 0, commands::cut, commands::copy, commands::paste, commands::duplicate, commands::deleteSelection, 0, commands::selectAll, commands::deselectAll, 0,
                      commands::splitAtPlayhead, commands::toggleClipLoop });
    addItems (view, { commands::showArrangement, commands::showMixer, commands::showDevices, commands::showPianoRoll, commands::toggleDetailPanel, commands::toggleFullScreen, 0,
                      commands::zoomIn, commands::zoomOut, commands::zoomToFit, commands::toggleFollow });
    addItems (tracks, { commands::addAudioTrack, commands::addMidiTrack, commands::addDrumTrack, 0, commands::selectPreviousTrack, commands::selectNextTrack,
                        commands::moveTrackUp, commands::moveTrackDown, 0, commands::duplicateTrack, commands::renameTrack, commands::muteTrack, commands::soloTrack, 0, commands::deleteTrack });
    addItems (transport, { commands::playStop, commands::goToStart, commands::goToEnd, commands::playheadBack, commands::playheadForward, 0, commands::togglePatternMode });
    menu.addSubMenu ("Edit", edit);
    menu.addSubMenu ("View", view);
    menu.addSubMenu ("Track", tracks);
    menu.addSubMenu ("Transport", transport);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (transportBar.getFileButton()));
}

std::unique_ptr<PluginManager> MainComponent::createPluginManager()
{
    auto* settings = appSettings.getUserSettings();
    auto manager = std::make_unique<PluginManager> (pluginHost,
                        juce::FileSearchPath (settings != nullptr ? settings->getValue ("pluginFolders") : juce::String()));
    juce::Component::SafePointer<MainComponent> safeThis (this);
    manager->onFoldersChanged = [safeThis] (const juce::FileSearchPath& paths)
    {
        if (safeThis != nullptr)
            if (auto* s = safeThis->appSettings.getUserSettings())
            {
                s->setValue ("pluginFolders", paths.toString());
                s->saveIfNeeded();
            }
    };
    return manager;
}

void MainComponent::showPluginManager()
{
    if (pluginManagerWindow != nullptr)
    {
        pluginManagerWindow->toFront (true);
        return;
    }
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (createPluginManager().release());
    options.dialogTitle = "Plugins";
    options.dialogBackgroundColour = colours::panel;
    options.componentToCentreAround = this;
    options.useNativeTitleBar = true;
    options.resizable = true;
    pluginManagerWindow = options.launchAsync();
    if (pluginManagerWindow != nullptr)
        pluginManagerWindow->setResizeLimits (740, 540, 1600, 1200);
}

void MainComponent::showExportDialog()
{
    if (exportJob != nullptr)
        return; // one export at a time

    if (exportWindow != nullptr)
    {
        exportWindow->toFront (true);
        return;
    }

    auto* device = deviceManager.getCurrentAudioDevice();
    auto dialog = std::make_unique<ExportDialog> (project, device != nullptr ? device->getCurrentSampleRate() : 44100.0);

    dialog->onCancel = [this] { if (exportWindow != nullptr) exportWindow->exitModalState (0); };
    dialog->onExport = [this] (const ExportSettings& settings, const juce::File& file)
    {
        if (exportWindow != nullptr)
            exportWindow->exitModalState (0);

        // The renderer copies the project now, so editing or playing during the export is safe.
        exportJob = std::make_unique<ExportJob> (project, settings, file);
        exportJob->onFinished = [this, file] (juce::Result result)
        {
            // Delete the job after its window callback has returned.
            juce::MessageManager::callAsync ([safeThis = juce::Component::SafePointer<MainComponent> (this)]
            {
                if (safeThis != nullptr)
                    safeThis->exportJob.reset();
            });

            if (result.failed())
                showError ("Export failed", result.getErrorMessage());
            else
                juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                                  .withIconType (juce::MessageBoxIconType::InfoIcon)
                                                  .withTitle ("Export finished")
                                                  .withMessage ("Saved " + file.getFullPathName())
                                                  .withButton ("OK", 0)
                                                  .withAssociatedComponent (this),
                                              nullptr);
        };
        exportJob->launchThread();
    };

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (dialog.release());
    options.dialogTitle = "Export Audio";
    options.dialogBackgroundColour = colours::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.componentToCentreAround = this;
    exportWindow = options.launchAsync();
}

juce::Result MainComponent::openProjectSynchronously (const juce::File& file)
{
    pluginWindows.closeAll();
    const auto result = project.loadFrom (file);
    if (result.failed())
        return result;

    for (const auto& track : project.getState())
        for (const auto& clip : track)
            if (const auto f = Project::getClipFile (clip); Project::isClip (clip) && ! Project::isMidiClip (clip)
                                                             && samplePool.get (f) == nullptr)
                if (auto sample = loadSample (f, samplePool.getFormats()))
                    samplePool.insert (SamplePool::keyFor (f), std::move (sample));

    transportBar.refresh();
    return result;
}

void MainComponent::loadFilesSynchronously (const juce::Array<juce::File>& files, double beatSpacing)
{
    for (int i = 0; i < files.size(); ++i)
    {
        while (project.getNumTracks() <= i)
            addTrack();

        if (auto sample = loadSample (files[i], samplePool.getFormats()))
        {
            samplePool.insert (SamplePool::keyFor (files[i]), std::move (sample));
            project.addClip (project.getTrack (i), files[i], i * beatSpacing);
        }
    }
}

void MainComponent::setShowingMixer (bool shouldShowMixer)
{
    showingMixer = shouldShowMixer;
    mixer.setVisible (showingMixer);
    arrangement.setVisible (! showingMixer);
    transportBar.setViewButtonText (showingMixer ? "Arrangement" : "Mixer");
}

std::unique_ptr<PreferencesPanel> MainComponent::createPreferencesPanel (PreferencesPanel::Page page)
{
    return std::make_unique<PreferencesPanel> (deviceManager, *commandManager.getKeyMappings(), page);
}

void MainComponent::showPreferences (PreferencesPanel::Page page)
{
    if (preferencesWindow != nullptr)
    {
        if (auto* panel = dynamic_cast<PreferencesPanel*> (preferencesWindow->getContentComponent()))
            panel->showPage (page);
        preferencesWindow->toFront (true);
        return;
    }

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (createPreferencesPanel (page).release());
    options.dialogTitle = "Preferences";
    options.dialogBackgroundColour = colours::panel;
    options.componentToCentreAround = this;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = true;
    preferencesWindow = options.launchAsync();
    if (preferencesWindow != nullptr)
        preferencesWindow->setResizeLimits (520, 420, 1600, 1400);
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    // Mapped shortcuts first (a user may map a plain letter), then the computer MIDI keyboard.
    if (commandManager.getKeyMappings()->keyPressed (key, this))
        return true;
    return handleComputerKeyboard (key);
}

// ---- commands -------------------------------------------------------------------------

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    transportBar.updateShortcutTooltips (*commandManager.getKeyMappings());
    if (auto* s = appSettings.getUserSettings())
    {
        // Only the differences from the defaults, so new default keys reach existing users.
        if (const auto xml = commandManager.getKeyMappings()->createXml (true))
            s->setValue ("keyMappings", xml.get());
        s->saveIfNeeded();
    }
}

void MainComponent::globalFocusChanged (juce::Component* focused)
{
    if (focused == nullptr)
        return;
    auto& lanes = arrangement.getLanesComponent();
    auto& pianoRoll = detail.getPianoRoll();
    if (focused == &lanes || lanes.isParentOf (focused))
        lastEditor = &arrangement.getCommandTarget();
    else if (focused == &pianoRoll || pianoRoll.isParentOf (focused))
        lastEditor = &pianoRoll;
}

juce::ApplicationCommandTarget* MainComponent::editorFor (juce::CommandID id)
{
    for (auto* target : { lastEditor, static_cast<juce::ApplicationCommandTarget*> (&arrangement.getCommandTarget()) })
    {
        auto* component = dynamic_cast<juce::Component*> (target);
        if (component == nullptr || ! component->isShowing())
            continue;
        juce::Array<juce::CommandID> ids;
        target->getAllCommands (ids);
        if (ids.contains (id))
            return target;
    }
    return nullptr;
}

void MainComponent::getAllCommands (juce::Array<juce::CommandID>& ids)
{
    ids.addArray (commands::getAll());
}

void MainComponent::getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    if (commands::isEditorCommand (id))
    {
        if (auto* editor = editorFor (id))
            editor->getCommandInfo (id, info);
        else
        {
            commands::getInfo (id, info);
            info.setActive (false);
        }
        return;
    }

    commands::getInfo (id, info);
    const auto trackIndex = project.indexOfTrack (selectedTrack);
    const auto hasTrack = trackIndex >= 0;
    switch (id)
    {
        case commands::undo:              info.setActive (project.getUndoManager().canUndo()); break;
        case commands::redo:              info.setActive (project.getUndoManager().canRedo()); break;
        case commands::exportAudio:       info.setActive (exportJob == nullptr); break;
        case commands::togglePatternMode: info.setTicked (patternMode); break;
        case commands::showArrangement:   info.setTicked (! showingMixer); break;
        case commands::showMixer:         info.setTicked (showingMixer); break;
        case commands::toggleDetailPanel: info.setTicked (! detailCollapsed); break;
        case commands::toggleFollow:      info.setTicked (arrangement.isFollowingPlayhead()); break;
        case commands::toggleFullScreen:  info.setTicked (juce::Desktop::getInstance().getKioskModeComponent() != nullptr); break;
        case commands::selectPreviousTrack: info.setActive (project.getNumTracks() > 0 && trackIndex != 0); break;
        case commands::selectNextTrack:   info.setActive (project.getNumTracks() > 0 && trackIndex < project.getNumTracks() - 1); break;
        case commands::moveTrackUp:       info.setActive (trackIndex > 0); break;
        case commands::moveTrackDown:     info.setActive (hasTrack && trackIndex < project.getNumTracks() - 1); break;
        case commands::duplicateTrack:
        case commands::deleteTrack:
        case commands::renameTrack:       info.setActive (hasTrack); break;
        case commands::muteTrack:         info.setActive (hasTrack); info.setTicked (hasTrack && Project::isTrackMuted (selectedTrack)); break;
        case commands::soloTrack:         info.setActive (hasTrack); info.setTicked (hasTrack && Project::isTrackSoloed (selectedTrack)); break;
        default: break;
    }
}

bool MainComponent::perform (const InvocationInfo& invocation)
{
    const auto id = invocation.commandID;
    if (commands::isEditorCommand (id))
    {
        auto* editor = editorFor (id);
        return editor != nullptr && editor->perform (invocation);
    }

    auto& transport = engine.getTransport();
    switch (id)
    {
        case commands::playStop:          transport.isPlaying() ? transport.stop() : play(); break;
        case commands::goToStart:
            if (const auto clip = getPatternClip(); patternMode && clip.isValid())
                transport.setPositionBeats (Project::getClipStart (clip));
            else
                transport.setPositionBeats (0.0);
            break;
        case commands::goToEnd:           transport.setPositionBeats (ProjectRenderer::getProjectEndBeat (project)); break;
        case commands::playheadBack:      movePlayheadByBars (-1); break;
        case commands::playheadForward:   movePlayheadByBars (1); break;
        case commands::togglePatternMode: setPatternMode (! patternMode); break;

        case commands::newProject:        this->newProject(); break;
        case commands::openProject:       this->openProject(); break;
        case commands::saveProject:       this->saveProject(); break;
        case commands::saveProjectAs:     this->saveProjectAs(); break;
        case commands::exportAudio:       showExportDialog(); break;
        case commands::showPreferences:   this->showPreferences (PreferencesPanel::Page::audio); break;
        case commands::showShortcuts:     this->showPreferences (PreferencesPanel::Page::shortcuts); break;

        case commands::undo:              project.undo(); break;
        case commands::redo:              project.redo(); break;

        case commands::showArrangement:   setShowingMixer (false); break;
        case commands::showMixer:         setShowingMixer (true); break;
        case commands::toggleMixer:       setShowingMixer (! showingMixer); break;
        case commands::showDevices:
            showDetailPanel();
            detail.setTab (DetailView::Tab::device);
            break;
        case commands::showPianoRoll:
            showDetailPanel();
            if (Project::isMidiClip (lastSelectedMidiClip) && project.indexOfTrack (lastSelectedMidiClip.getParent()) >= 0)
                detail.showClip (lastSelectedMidiClip);
            else
                detail.setTab (DetailView::Tab::clip);
            break;
        case commands::toggleDetailTab:
            detail.setTab (detail.getTab() == DetailView::Tab::clip ? DetailView::Tab::device : DetailView::Tab::clip);
            break;
        case commands::toggleDetailPanel:
            detailCollapsed = ! detailCollapsed;
            resized();
            saveLayout();
            break;
        case commands::toggleFullScreen:  this->toggleFullScreen(); break;
        case commands::toggleFollow:
            arrangement.setFollowPlayhead (! arrangement.isFollowingPlayhead());
            detail.getPianoRoll().setFollowPlayhead (arrangement.isFollowingPlayhead());
            break;

        case commands::addAudioTrack:     addTrack(); break;
        case commands::addMidiTrack:      this->addMidiTrack(); break;
        case commands::addDrumTrack:      this->addDrumTrack(); break;
        case commands::selectPreviousTrack: selectTrackAtOffset (-1); break;
        case commands::selectNextTrack:   selectTrackAtOffset (1); break;
        case commands::moveTrackUp:       moveSelectedTrack (-1); break;
        case commands::moveTrackDown:     moveSelectedTrack (1); break;
        case commands::duplicateTrack:    duplicateSelectedTrack(); break;
        case commands::deleteTrack:       deleteSelectedTrack(); break;
        case commands::renameTrack:
            setShowingMixer (false);
            arrangement.startRenamingTrack (selectedTrack);
            break;
        case commands::muteTrack:
            project.beginTransaction ("Toggle Track Activator");
            project.setTrackMute (selectedTrack, ! Project::isTrackMuted (selectedTrack));
            break;
        case commands::soloTrack:
            project.beginTransaction ("Toggle Solo");
            project.setTrackSolo (selectedTrack, ! Project::isTrackSoloed (selectedTrack));
            break;
        default: return false;
    }
    return true;
}

void MainComponent::movePlayheadByBars (int bars)
{
    auto& transport = engine.getTransport();
    const auto barLength = (double) juce::jmax (1, transport.getBeatsPerBar());
    const auto bar = transport.getPositionBeats() / barLength;
    // From inside a bar, "back" goes to its start; from a bar line, to the previous one.
    const auto target = bars < 0 ? std::ceil (bar - 1.0e-6) + bars : std::floor (bar + 1.0e-6) + bars;
    transport.setPositionBeats (juce::jmax (0.0, target * barLength));
}

void MainComponent::showDetailPanel()
{
    if (detailCollapsed)
    {
        detailCollapsed = false;
        resized();
        saveLayout();
    }
}

void MainComponent::selectTrackAtOffset (int offset)
{
    const auto count = project.getNumTracks();
    if (count == 0)
        return;
    const auto index = project.indexOfTrack (selectedTrack);
    const auto target = index < 0 ? (offset > 0 ? 0 : count - 1) : juce::jlimit (0, count - 1, index + offset);
    selectTrack (project.getTrack (target));
}

void MainComponent::moveSelectedTrack (int offset)
{
    const auto index = project.indexOfTrack (selectedTrack);
    if (index < 0)
        return;
    project.beginTransaction ("Move track");
    project.moveTrack (selectedTrack, index + offset);
    arrangement.setSelectedTrack (selectedTrack); // keep it in view
}

void MainComponent::duplicateSelectedTrack()
{
    if (project.indexOfTrack (selectedTrack) < 0)
        return;
    project.beginTransaction ("Duplicate track");
    if (const auto copy = project.duplicateTrack (selectedTrack); copy.isValid())
        selectTrack (copy);
    else
        showError ("Duplicate track", "All " + juce::String (Engine::maxTracks) + " tracks are in use.");
}

void MainComponent::deleteSelectedTrack()
{
    const auto index = project.indexOfTrack (selectedTrack);
    if (index < 0)
        return;
    project.beginTransaction ("Delete track");
    project.deleteTrack (selectedTrack);
    const auto count = project.getNumTracks();
    selectTrack (count > 0 ? project.getTrack (juce::jmin (index, count - 1)) : juce::ValueTree());
}

void MainComponent::toggleFullScreen()
{
    auto& desktop = juce::Desktop::getInstance();
    if (desktop.getKioskModeComponent() != nullptr)
        desktop.setKioskModeComponent (nullptr, false);
    else if (auto* window = getTopLevelComponent(); window != nullptr && window != this)
        desktop.setKioskModeComponent (window, false);
}

juce::File MainComponent::getSettingsFolder()
{
    auto folder = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("diyDaw");
    folder.createDirectory();
    return folder;
}

void MainComponent::savePluginList()
{
    if (const auto xml = pluginHost.createKnownListXml())
        xml->writeTo (getSettingsFolder().getChildFile ("plugins.xml"));
}

void MainComponent::saveLayout()
{
    if (auto* s = appSettings.getUserSettings())
    {
        s->setValue ("detailHeight", detailHeight);
        s->setValue ("detailCollapsed", detailCollapsed);
        s->setValue ("headerWidth", arrangement.getHeaderWidth());
        s->setValue ("pianoRollRowHeight", (double) detail.getPianoRoll().getRowHeight());
        s->setValue ("pianoRollKeyboardWidth", detail.getPianoRoll().getKeyboardWidth());
        s->saveIfNeeded();
    }
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
}

void MainComponent::layoutStrips()
{
    const auto h = stripViewport.getMaximumVisibleHeight();
    stripHolder.setSize ((int) strips.size() * (TrackStrip::preferredWidth + 2), juce::jmax (1, h));

    int x = 0;
    for (auto& s : strips)
    {
        s->setBounds (x, 0, TrackStrip::preferredWidth, stripHolder.getHeight());
        x += TrackStrip::preferredWidth + 2;
    }
}

void MainComponent::resized()
{
    auto area = getLocalBounds();
    transportBar.setBounds (area.removeFromTop (48));
    commandToolbar.setBounds (area.removeFromTop (CommandToolbar::preferredHeight));
    positionBar.setBounds (area.removeFromTop (SongPositionBar::preferredHeight));
    // The detail panel keeps its height; the arrangement / mixer gets the rest (at least 120 px).
    constexpr int minDetail = 120, minMain = 120;
    const auto maxDetail = juce::jmax (minDetail, area.getHeight() - minMain - PanelDivider::thickness);
    detailHeight = juce::jlimit (minDetail, maxDetail, detailHeight);
    const auto shownHeight = detailCollapsed ? DetailView::headerHeight : detailHeight;

    detail.setBounds (area.removeFromBottom (shownHeight));
    detailDivider.setBounds (area.removeFromBottom (PanelDivider::thickness));

    arrangement.setBounds (area);
    mixer.setBounds (area);

    auto mixerArea = mixer.getLocalBounds().reduced (6, 6);
    masterStrip.setBounds (mixerArea.removeFromRight (MasterStrip::preferredWidth));
    mixerArea.removeFromRight (8);
    stripViewport.setBounds (mixerArea);
    layoutStrips();
}

} // namespace daw
