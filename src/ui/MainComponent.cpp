#include "MainComponent.h"
#include "MidiModalComponent.h"
#include "SettingsModalComponent.h"
#include "CoverArtGenerator.h"
#include "../services/LanguageManager.h"
#include "../services/AIService.h"
#include "../services/YouTubeService.h"
#include "../services/YouTubeAudioDownloader.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <cmath>

MainComponent::MainComponent()
    : midiManager(audioEngine),
      fxPanel(audioEngine.getMixer()),
      samplerPanel(audioEngine.getSampler(), audioEngine.getFormatManager(),
                   [this]() { return audioEngine.getSampleRate(); }),
      deck1(0, audioEngine.getDeck(0), audioEngine, juce::Colour::fromRGB(0, 180, 216)),
      deck2(1, audioEngine.getDeck(1), audioEngine, juce::Colour::fromRGB(148, 163, 184)),
      mixer(audioEngine),
      library(audioEngine.getFormatManager())
{
    tooltipWindow = std::make_unique<juce::TooltipWindow>(this, 700);
    // Inicialización pesada diferida a un tick del message loop: la ventana ya
    // está pintada cuando arranca el audio, así un dispositivo que tarde o se
    // cuelgue no deja la app sin ventana visible.
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::Timer::callAfterDelay(0, [safeThis]() {
        if (safeThis == nullptr)
            return;

        // Start CoreAudio low-latency engine
        safeThis->audioEngine.initialise();

        // Start USB MIDI Manager
        safeThis->midiManager.initialise();

        // Migrar credenciales legacy (settings.json en claro) al almacén seguro del sistema
        AIService::migrateLegacySecrets();
        YouTubeService::migrateLegacySecret();
    });

    // Recording action (WAV export in ~/Music/DiscPro_Recordings/)
    topBar.onRecClicked = [this]() {
        juce::String outPath;
        bool isRec = audioEngine.toggleRecording(outPath);
        if (isRec)
        {
            topBar.setRecordingState(true, 0.0);
        }
        else
        {
            topBar.setRecordingState(false, 0.0);
            if (outPath.isNotEmpty())
            {
                juce::AlertWindow::showMessageBoxAsync(
                    juce::AlertWindow::InfoIcon,
                    LanguageManager::trUtf8("Grabación Guardada", "Recording Saved"),
                    LanguageManager::trUtf8("Sesión de mezcla guardada con éxito en:\n\n", "Mix session successfully saved to:\n\n") + outPath
                    + LanguageManager::trUtf8("\n\nPuedes abrir la carpeta desde Preferencias > General.", "\n\nYou can open the folder from Preferences > General."));
            }
        }
    };

    // FX Panel toggle
    topBar.onFxClicked = [this]() {
        isFxPanelVisible = !isFxPanelVisible;
        topBar.setFxActive(isFxPanelVisible);
        fxPanel.setVisible(isFxPanelVisible);
        resized();
    };

    // Sampler Panel toggle (8 pads one-shot)
    topBar.onSmpClicked = [this]() {
        isSamplerPanelVisible = !isSamplerPanelVisible;
        topBar.setSmpActive(isSamplerPanelVisible);
        samplerPanel.setVisible(isSamplerPanelVisible);
        resized();
    };

    // Fullscreen toggle
    topBar.onFullscreenClicked = [this]() {
        if (auto* top = getTopLevelComponent())
        {
            if (auto* win = dynamic_cast<juce::DocumentWindow*>(top))
            {
                win->setFullScreen(!win->isFullScreen());
            }
        }
    };

    // Preferences modal
    topBar.onSettingsClicked = [this]() {
        openSettings(0);
    };

    // Update badge: abre directamente la pestaña de Versión en Preferencias / Ajustes
    topBar.onUpdateClicked = [this]() {
        openSettings(9);
    };

    // Chat DJ toggle
    topBar.onChatClicked = [this]() {
        toggleChat();
    };

    // Radio Icecast2 ON AIR toggle
    topBar.onRadioClicked = [this]() {
        setRadioBroadcasting(!audioEngine.isRadioStreaming());
    };

    setupRadioAutomationCallbacks();

    chatPanel.onClose = [this]() {
        if (isChatVisible)
            toggleChat();
    };

    chatPanel.onOpenSettings = [this](int targetTab) {
        openSettings(targetTab);
    };

    chatPanel.onRequestLibraryCatalog = [this](const juce::String& userPrompt, juce::String& outInventorySummary) {
        return buildLibraryCandidatesForPrompt(userPrompt, outInventorySummary);
    };

    chatPanel.onActionProposed = [this](const juce::String& actionName, const juce::var& params) {
        handleChatAction(actionName, params);
    };

    addChildComponent(fxPanel);
    fxPanel.setVisible(isFxPanelVisible);
    topBar.setFxActive(isFxPanelVisible);
    addChildComponent(samplerPanel);
    samplerPanel.setVisible(isSamplerPanelVisible);
    topBar.setSmpActive(isSamplerPanelVisible);
    addChildComponent(chatPanel);
    chatPanel.setVisible(isChatVisible);
    topBar.setChatActive(isChatVisible);
    addAndMakeVisible(topBar);
    addAndMakeVisible(deck1);
    addAndMakeVisible(mixer);
    addAndMakeVisible(deck2);

    // Connect Library load to Decks
    library.onLoadTrack = [this](int deckIndex, const juce::File& file) {
        if (deckIndex == 0)
            deck1.loadAudioFile(file);
        else
            deck2.loadAudioFile(file);
    };

    // Synchronize detected Deck BPM/Key back to Library and Automix queue
    deck1.onFileLoaded = [this](const juce::File& file, double detectedBpm) {
        library.updateTrackBpm(file, detectedBpm);
        library.updateTrackKey(file, deck1.getTrackKey());
    };
    deck2.onFileLoaded = [this](const juce::File& file, double detectedBpm) {
        library.updateTrackBpm(file, detectedBpm);
        library.updateTrackKey(file, deck2.getTrackKey());
    };

    library.onLoadYouTubeTrack = [this](int deckIndex, const YouTubeSearchResult& video) {
        if (deckIndex == 0)
            deck1.loadYouTubeVideo(video);
        else
            deck2.loadYouTubeVideo(video);
    };

    library.onStartAutomix = [this](const std::vector<TrackItem>& tracks) {
        startAutomix(tracks);
    };
    library.onStopAutomix = [this]() {
        stopAutomix();
    };
    library.onSmartAutomix = [this]() {
        startSmartAutomix();
    };
    library.onAutomixQueueChanged = [this](const std::vector<TrackItem>& newQueue) {
        if (!automixActive)
            return;
        automixPlaylist = newQueue;
        if (automixPlaylist.empty())
        {
            stopAutomix();
            return;
        }
        int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
        int nextIndex = automixCurrentIndex + 1;
        if (nextIndex >= 0 && nextIndex < (int)automixPlaylist.size())
        {
            if (freeDeck == 0)
                deck1.loadAudioFile(automixPlaylist[static_cast<size_t>(nextIndex)].file, DeckComponent::LoadOrigin::Automix);
            else
                deck2.loadAudioFile(automixPlaylist[static_cast<size_t>(nextIndex)].file, DeckComponent::LoadOrigin::Automix);
        }
    };
    library.onOpenSettings = [this](int targetTab) {
        openSettings(targetTab);
    };
    library.onPlayQueueTrackNow = [this](int idx) {
        playQueueTrackNow(idx);
    };
    library.onStatusNotification = [this](const juce::String& msg) {
        postChatNotification(msg);
    };

    // Connect MIDI hardware browser and deck loader
    midiManager.onBrowseRotate = [this](int delta) {
        library.navigateBrowser(delta);
    };
    midiManager.onBrowseClick = [this]() {
        library.handleBrowseClick();
    };
    midiManager.onLoadTrack = [this](int deckIndex) {
        library.loadSelectedTrack(deckIndex);
    };
    midiManager.onPlayPause = [this](int deckIndex) {
        if (deckIndex == 0)
        {
            deck1.togglePlayPause();
            midiManager.sendMidiMessage(juce::MidiMessage::noteOn(1, 11, (juce::uint8)(deck1.isPlaying() ? 127 : 0)));
        }
        else
        {
            deck2.togglePlayPause();
            midiManager.sendMidiMessage(juce::MidiMessage::noteOn(2, 11, (juce::uint8)(deck2.isPlaying() ? 127 : 0)));
        }
    };
    midiManager.onCue = [this](int deckIndex) {
        if (deckIndex == 0)
        {
            deck1.triggerCue();
            midiManager.sendMidiMessage(juce::MidiMessage::noteOn(1, 11, (juce::uint8)0));
        }
        else
        {
            deck2.triggerCue();
            midiManager.sendMidiMessage(juce::MidiMessage::noteOn(2, 11, (juce::uint8)0));
        }
    };

    addAndMakeVisible(library);

    setWantsKeyboardFocus(true);
    startTimerHz(30); // 30Hz for smooth crossfader and video mixing
    setSize(1360, 860);

    scheduleUpdateCheck();
}

MainComponent::~MainComponent()
{
    stopTimer();
    audioEngine.shutdown();
    CoverArtGenerator::clearCache();
}

void MainComponent::timerCallback()
{
    if (audioEngine.isRecording())
    {
        topBar.setRecordingState(true, audioEngine.getRecordingDuration());
    }

    // Update Radio Icecast2 ON AIR indicator
    topBar.setRadioState(audioEngine.isRadioStreaming(),
                         audioEngine.isRadioConnected(),
                         audioEngine.getRadioStreamer().getStatusText(),
                         audioEngine.getRadioStreamer().getStreamDurationSeconds());

    // Process AI Radio Automation command queue (NextTrack, Crossfade, TriggerVoiceover, Start/Stop Radio)
    radioAutomation.processPendingCommands();

    // Smooth AI-triggered timed crossfade (independent of Automix)
    if (aiCrossfadeActive)
    {
        float current = audioEngine.getMixer().getCrossfader();
        current += aiCrossfadeStep;
        bool reached = (aiCrossfadeStep >= 0.0f) ? (current >= aiCrossfadeTarget) : (current <= aiCrossfadeTarget);
        if (reached)
        {
            audioEngine.setCrossfader(aiCrossfadeTarget);
            aiCrossfadeActive = false;
        }
        else
        {
            audioEngine.setCrossfader(current);
        }
    }

    // Smooth voiceover music ducking recovery
    if (voiceoverDuckingActive)
    {
        if (--voiceoverDuckTicksRemaining <= 0)
        {
            audioEngine.getMixer().setMasterVolume(preDuckMasterVolume);
            voiceoverDuckingActive = false;
        }
    }

    // Video volume mixing: sync channel faders and crossfader to YouTube video players
    if (deck1.isVideoModeActive())
    {
        float ch1Fader = audioEngine.getMixer().getChannel(0).volumeFader.load();
        float xfader = audioEngine.getMixer().getCrossfader();
        float xfaderGain1 = (xfader <= 0.0f) ? 1.0f : (1.0f - xfader);
        float masterVol = audioEngine.getMixer().getMasterVolume();
        deck1.setVideoVolume(juce::jlimit(0.0f, 1.0f, ch1Fader * xfaderGain1 * masterVol));
    }
    if (deck2.isVideoModeActive())
    {
        float ch2Fader = audioEngine.getMixer().getChannel(1).volumeFader.load();
        float xfader = audioEngine.getMixer().getCrossfader();
        float xfaderGain2 = (xfader >= 0.0f) ? 1.0f : (1.0f + xfader);
        float masterVol = audioEngine.getMixer().getMasterVolume();
        deck2.setVideoVolume(juce::jlimit(0.0f, 1.0f, ch2Fader * xfaderGain2 * masterVol));
    }

    // Periodically update active track context for AI Match (~0.5s interval)
    static int aiContextTick = 0;
    if (++aiContextTick >= 15)
    {
        aiContextTick = 0;
        CurrentTrackContext ctx;
        float xfader = audioEngine.getMixer().getCrossfader();
        bool d1Playing = deck1.isPlaying() || deck1.isVideoPlayingActive();
        bool d2Playing = deck2.isPlaying() || deck2.isVideoPlayingActive();

        int activeDeckIdx = 0;
        if (d2Playing && !d1Playing)
            activeDeckIdx = 1;
        else if (d1Playing && !d2Playing)
            activeDeckIdx = 0;
        else
            activeDeckIdx = (xfader > 0.0f) ? 1 : 0;

        auto& activeDeckComp = (activeDeckIdx == 0) ? deck1 : deck2;
        if (activeDeckComp.isLoaded())
        {
            ctx.activeDeck = activeDeckIdx;
            ctx.title = activeDeckComp.getTrackTitle();
            ctx.artist = activeDeckComp.getTrackArtist();
            ctx.bpm = activeDeckComp.getBpm();
            ctx.key = activeDeckComp.getTrackKey();
            ctx.isVideo = activeDeckComp.isVideoModeActive();
            ctx.videoId = activeDeckComp.getVideoId();
            library.updateActiveTrackContext(ctx);
            chatPanel.updateActiveTrackContext(ctx);

            // Sync live Now Playing metadata to Icecast2 + static now_playing.json (full Artist - Title, Block & Next Song)
            if (audioEngine.isRadioConnected())
            {
                juce::String curBlockName;
                juce::String nextSongDisplay;
                const auto& curQ = library.getAutomixQueue();
                if (automixActive && automixCurrentIndex >= 0 && automixCurrentIndex < (int)curQ.size())
                {
                    curBlockName = curQ[static_cast<size_t>(automixCurrentIndex)].blockName;
                    if (automixCurrentIndex + 1 < (int)curQ.size())
                    {
                        const auto& nxt = curQ[static_cast<size_t>(automixCurrentIndex + 1)];
                        auto na = nxt.artist.trim();
                        if (na.isNotEmpty() && !na.equalsIgnoreCase("Artista Local") && !nxt.title.toLowerCase().startsWith(na.toLowerCase() + " -"))
                            nextSongDisplay = na + " - " + nxt.title;
                        else
                            nextSongDisplay = nxt.title;
                    }
                }
                audioEngine.getRadioStreamer().updateNowPlaying(ctx.artist, ctx.title, curBlockName, nextSongDisplay);
            }
        }

        // Publish live deck metadata & poll external AI agent command bridge
        RadioLiveState liveState;
        liveState.deck1.deckIndex = 0;
        liveState.deck1.title = deck1.getTrackTitle();
        liveState.deck1.artist = deck1.getTrackArtist();
        liveState.deck1.bpm = deck1.getBpm();
        liveState.deck1.key = deck1.getTrackKey();
        liveState.deck1.durationSeconds = audioEngine.getDeck(0).getLengthInSeconds();
        liveState.deck1.positionSeconds = audioEngine.getDeck(0).getPosition();
        liveState.deck1.isPlaying = deck1.isPlaying();

        liveState.deck2.deckIndex = 1;
        liveState.deck2.title = deck2.getTrackTitle();
        liveState.deck2.artist = deck2.getTrackArtist();
        liveState.deck2.bpm = deck2.getBpm();
        liveState.deck2.key = deck2.getTrackKey();
        liveState.deck2.durationSeconds = audioEngine.getDeck(1).getLengthInSeconds();
        liveState.deck2.positionSeconds = audioEngine.getDeck(1).getPosition();
        liveState.deck2.isPlaying = deck2.isPlaying();

        liveState.activeDeck = activeDeckIdx;
        liveState.crossfader = xfader;
        liveState.radioStreaming = audioEngine.isRadioStreaming();
        liveState.radioConnected = audioEngine.isRadioConnected();
        liveState.radioStatus = audioEngine.getRadioStreamer().getStatusText();
        liveState.radioUptimeSeconds = audioEngine.getRadioStreamer().getStreamDurationSeconds();
        liveState.automixActive = automixActive;
        liveState.autoRemovePlayed = library.isAutoRemovePlayedEnabled();

        // Helper: if artist is empty/generic ("Artista Local"), infer from containing folder name
        auto resolveDisplayArtist = [](const TrackItem& tr) -> juce::String {
            auto a = tr.artist.trim();
            if (a.isNotEmpty() && !a.equalsIgnoreCase("Artista Local")
                && !a.equalsIgnoreCase("Local Artist") && !a.equalsIgnoreCase("Unknown Artist"))
                return a;

            juce::StringArray parts;
            parts.addTokens(tr.folder, "/", "");
            for (int pi = parts.size() - 1; pi >= 0; --pi)
            {
                auto seg = parts[pi].trim();
                auto low = seg.toLowerCase();
                if (seg.isEmpty() || low == "music" || low == "musica" || low == "musica1"
                    || low == "descargas" || low == "radiopatiperro" || low == "mi_musica_organizada"
                    || low == "todas las pistas" || low == "downloads")
                    continue;
                if (seg.length() >= 7 && juce::CharacterFunctions::isDigit(seg[0]) && seg.substring(4, 7) == " - ")
                    seg = seg.substring(7).trim();
                if (seg.isNotEmpty())
                    return seg;
            }
            return a.isNotEmpty() ? a : "Artista Local";
        };

        // Export live playback queue & scheduled blocks for Android Remote Control App
        juce::Array<juce::var> qArr;
        double qRemainingSec = 0.0;
        const auto& q = library.getAutomixQueue();
        int remStart = (automixActive && automixCurrentIndex >= 0 && automixCurrentIndex < (int)q.size())
                           ? automixCurrentIndex
                           : 0;
        for (size_t qi = 0; qi < q.size(); ++qi)
        {
            const auto& item = q[qi];
            double d = (item.duration > 1.0) ? item.duration : 210.0;
            bool isNow = (automixActive && (int)qi == automixCurrentIndex);
            if ((int)qi >= remStart && (isNow || !item.played))
                qRemainingSec += d;
            if (qi < 120) // cap JSON payload size for fast mobile sync
            {
                auto* qo = new juce::DynamicObject();
                qo->setProperty("index", (int)qi);
                qo->setProperty("title", item.title);
                qo->setProperty("artist", resolveDisplayArtist(item));
                qo->setProperty("duration", d);
                qo->setProperty("blockName", item.blockName);
                qo->setProperty("played", item.played);
                qo->setProperty("isPlaying", isNow);
                qArr.add(juce::var(qo));
            }
        }
        liveState.queueTotalSeconds = qRemainingSec;
        liveState.queueJson = qArr;

        juce::Array<juce::var> bArr;
        for (size_t bi = 0; bi < scheduledBlocks.size(); ++bi)
        {
            double blkSec = 0.0;
            juce::Array<juce::var> blkTracksArr;
            for (size_t ti = 0; ti < scheduledBlocks[bi].tracks.size(); ++ti)
            {
                const auto& bt = scheduledBlocks[bi].tracks[ti];
                double d = (bt.duration > 1.0) ? bt.duration : 210.0;
                blkSec += d;

                // Sync played/isPlaying status against live queue
                bool isPlayed = bt.played;
                bool isNowPlaying = false;
                for (size_t qi = 0; qi < q.size(); ++qi)
                {
                    if (q[qi].file.existsAsFile() && q[qi].file == bt.file)
                    {
                        isPlayed = q[qi].played;
                        isNowPlaying = (automixActive && (int)qi == automixCurrentIndex);
                        break;
                    }
                }

                auto* bto = new juce::DynamicObject();
                bto->setProperty("index", (int)ti);
                bto->setProperty("title", bt.title);
                bto->setProperty("artist", bt.artist);
                bto->setProperty("duration", d);
                bto->setProperty("played", isPlayed);
                bto->setProperty("isPlaying", isNowPlaying);
                blkTracksArr.add(juce::var(bto));
            }

            auto* bo = new juce::DynamicObject();
            bo->setProperty("index", (int)bi);
            bo->setProperty("name", scheduledBlocks[bi].name);
            bo->setProperty("durationMin", (int)std::round(blkSec / 60.0));
            bo->setProperty("durationSeconds", blkSec);
            bo->setProperty("trackCount", (int)scheduledBlocks[bi].tracks.size());
            bo->setProperty("isCurrent", (int)bi == currentBlockIndex);
            bo->setProperty("tracks", blkTracksArr);
            bArr.add(juce::var(bo));
        }
        liveState.blocksJson = bArr;

        radioAutomation.updateLiveStateAndPollBridge(liveState);

        // Export full local library catalog JSON to AppData ONLY when track count changes (async, zero UI stutter)
        static size_t lastCatalogExportCount = 0;
        static int catalogCheckTicks = 0;
        if (++catalogCheckTicks >= 6) // check every ~3 seconds
        {
            catalogCheckTicks = 0;
            auto allLocalNow = library.allLocalTrackItems();
            if (!allLocalNow.empty() && allLocalNow.size() != lastCatalogExportCount)
            {
                lastCatalogExportCount = allLocalNow.size();
                struct CatEntry { juce::String t, a, f, p; int d; };
                std::vector<CatEntry> snapshot;
                snapshot.reserve(allLocalNow.size());
                for (const auto& tr : allLocalNow)
                {
                    if (!tr.file.existsAsFile()) continue;
                    snapshot.push_back({
                        tr.title,
                        resolveDisplayArtist(tr),
                        tr.folder,
                        tr.file.getFullPathName(),
                        (int)std::round(tr.duration > 1.0 ? tr.duration : 0.0)
                    });
                }
                auto catalogFile = AudioEngine::getSettingsFile().getParentDirectory().getChildFile("library_catalog.json");
                juce::Thread::launch([snapshot = std::move(snapshot), catalogFile]() {
                    juce::Array<juce::var> arr;
                    arr.ensureStorageAllocated((int)snapshot.size());
                    for (size_t i = 0; i < snapshot.size(); ++i)
                    {
                        auto* o = new juce::DynamicObject();
                        o->setProperty("i", (int)i);
                        o->setProperty("t", snapshot[i].t);
                        o->setProperty("a", snapshot[i].a);
                        o->setProperty("f", snapshot[i].f);
                        o->setProperty("d", snapshot[i].d);
                        o->setProperty("p", snapshot[i].p);
                        arr.add(juce::var(o));
                    }
                    juce::TemporaryFile tmp(catalogFile);
                    if (tmp.getFile().replaceWithText(juce::JSON::toString(juce::var(arr), false)))
                        tmp.overwriteTargetFileWithTemporary();
                });
            }
        }
    }


    if (!automixActive)
        return;

    if (automixTransitioning)
    {
        // Animate crossfader gradually — each call to setCrossfader triggers
        // applyTempoBlend (BPM sync) and alignBeatPhase (kick alignment) automatically
        float current = audioEngine.getMixer().getCrossfader();
        current += automixCrossfaderStep;

        bool reachedTarget = (automixCrossfaderStep > 0.0f)
                                 ? (current >= automixCrossfaderTarget)
                                 : (current <= automixCrossfaderTarget);

        if (reachedTarget)
        {
            current = automixCrossfaderTarget;
            automixTransitioning = false;

            // Transition complete — the previous deck is now silent
            // Preload next track into the now-free deck
            int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
            int nextIndex = automixCurrentIndex + 1;
            if (nextIndex >= 0 && nextIndex < (int)automixPlaylist.size())
            {
                loadTrackItemIntoDeck(freeDeck, automixPlaylist[static_cast<size_t>(nextIndex)], false);
            }
        }

        audioEngine.setCrossfader(current);
    }
    else
    {
        // Monitor active deck position — let songs finish naturally and fade smoothly in the final 3.0s
        static int automixStallTicks = 0;
        auto& activeDeckPlayer = audioEngine.getDeck(automixActiveDeck);
        if (activeDeckPlayer.isLoaded() && activeDeckPlayer.isPlaying())
        {
            automixStallTicks = 0;
            double dur = activeDeckPlayer.getLengthInSeconds();
            double remaining = dur - activeDeckPlayer.getPosition();
            // Short voice greetings (<25s) finish completely (0.4s); normal songs fade gently in final 3.0s
            double triggerWindow = (dur > 0.0 && dur < 25.0) ? 0.4 : 3.0;
            if (remaining <= triggerWindow && remaining > 0.0)
            {
                automixAdvance();
            }
        }
        else if (activeDeckPlayer.isLoaded() && !activeDeckPlayer.isPlaying()
                 && activeDeckPlayer.getPosition() >= activeDeckPlayer.getLengthInSeconds() - 0.1)
        {
            // Track ended naturally without triggering advance (very short tracks)
            automixStallTicks = 0;
            automixAdvance();
        }
        else
        {
            // Anti-stall watchdog: if active deck failed to load or stopped unexpectedly for 3s,
            // automatically skip to the next valid local track so Radio Patiperro never freezes!
            if (++automixStallTicks >= 90)
            {
                automixStallTicks = 0;
                automixAdvance();
            }
        }
    }
}

bool MainComponent::keyPressed(const juce::KeyPress& key)
{
    // Recording toggle shortcut: Cmd+R (macOS) / Ctrl+R (Windows/Linux)
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'r' || key.getKeyCode() == 'R'))
    {
        if (topBar.onRecClicked)
            topBar.onRecClicked();
        return true;
    }

    auto text = key.getTextDescription().toLowerCase();
    char c = (text.length() == 1) ? static_cast<char>(text[0]) : '\0';

    // Deck 1 Shortcuts
    if (c == 'q')
    {
        deck1.togglePlayPause();
        return true;
    }
    if (c == 'w')
    {
        deck1.triggerCue();
        return true;
    }

    // Deck 2 Shortcuts
    if (c == 'p')
    {
        deck2.togglePlayPause();
        return true;
    }
    if (c == 'o')
    {
        deck2.triggerCue();
        return true;
    }

    // Crossfader Shortcuts
    if (c == 'x') { audioEngine.setCrossfader(-1.0f); return true; }
    if (c == 'c') { audioEngine.setCrossfader(0.0f); return true; }
    if (c == 'v') { audioEngine.setCrossfader(1.0f); return true; }

    return false;
}

void MainComponent::paint(juce::Graphics& g)
{
    // DiscPro #0c0d10 dark theme
    g.fillAll(juce::Colour::fromRGB(12, 13, 16));
}

void MainComponent::resized()
{
    auto area = getLocalBounds();

    // 1. Top Bar header (40px)
    topBar.setBounds(area.removeFromTop(40));

    // 1b. Side Chat Panel (collapsible dock on right)
    if (isChatVisible)
    {
        int chatWidth = juce::jlimit(320, 440, static_cast<int>(area.getWidth() * 0.28f));
        chatPanel.setBounds(area.removeFromRight(chatWidth));
        area.removeFromRight(4);
    }

    float totalRemainingHeight = static_cast<float>(area.getHeight());
    // Give Library & Playback Queue ~50% height so decks are sleek & compact and playlists are easy to read
    int libHeight = juce::jlimit(260, 680, static_cast<int>(totalRemainingHeight * (isFxPanelVisible ? 0.50f : 0.55f)));
    library.setBounds(area.removeFromBottom(libHeight));

    // 3. Optional FX Strip (54px) directly below Decks/Mixer and above Library (djay Pro style)
    if (isFxPanelVisible)
    {
        fxPanel.setBounds(area.removeFromBottom(54).reduced(6, 2));
    }

    // 3b. Optional Sampler Strip (76px) above Library
    if (isSamplerPanelVisible)
    {
        samplerPanel.setBounds(area.removeFromBottom(76).reduced(6, 2));
    }

    // 4. Center workspace: Deck 1 (left), Center Mixer, Deck 2 (right)
    area.reduce(6, 4);
    int mixerWidth = 430; // 96px Ch1 + 238px Center + 96px Ch2
    int deckWidth = (area.getWidth() - mixerWidth - 12) / 2;

    deck1.setBounds(area.removeFromLeft(deckWidth));
    area.removeFromLeft(6);

    mixer.setBounds(area.removeFromLeft(mixerWidth));
    area.removeFromLeft(6);

    deck2.setBounds(area);
}

void MainComponent::toggleChat()
{
    setChatVisible(!isChatVisible);
}

void MainComponent::setChatVisible(bool visible)
{
    isChatVisible = visible;
    chatPanel.setVisible(isChatVisible);
    topBar.setChatActive(isChatVisible);
    if (isChatVisible)
        chatPanel.reloadHistory();
    resized();
}

void MainComponent::setRadioBroadcasting(bool active)
{
    if (active)
    {
        auto cfg = RadioStreamer::loadConfig();
        audioEngine.startRadioStream(cfg);
    }
    else
    {
        audioEngine.stopRadioStream();
    }

    topBar.setRadioState(audioEngine.isRadioStreaming(),
                         audioEngine.isRadioConnected(),
                         audioEngine.getRadioStreamer().getStatusText(),
                         audioEngine.getRadioStreamer().getStreamDurationSeconds());
}

void MainComponent::setupRadioAutomationCallbacks()
{
    RadioAutomationController::Callbacks cb;

    cb.onNextTrack = [this](const RadioCommand& /*cmd*/) {
        if (automixActive)
        {
            automixAdvance();
        }
        else
        {
            // If automix isn't running, start playback on the inactive deck and crossfade
            float xf = audioEngine.getMixer().getCrossfader();
            int nextDeck = (xf <= 0.0f) ? 1 : 0;
            auto& targetComp = (nextDeck == 0) ? deck1 : deck2;
            if (targetComp.isLoaded())
            {
                audioEngine.setTempoBlend(true);
                audioEngine.getDeck(nextDeck).play();
                triggerTimedCrossfade(nextDeck, 4.0);
            }
        }
    };

    cb.onCrossfade = [this](const RadioCommand& cmd) {
        int targetDeck = cmd.targetDeck;
        if (targetDeck < 0 || targetDeck > 1)
            targetDeck = (audioEngine.getMixer().getCrossfader() <= 0.0f) ? 1 : 0;

        audioEngine.setTempoBlend(true);
        if (!audioEngine.getDeck(targetDeck).isPlaying() && ((targetDeck == 0) ? deck1.isLoaded() : deck2.isLoaded()))
            audioEngine.getDeck(targetDeck).play();

        triggerTimedCrossfade(targetDeck, cmd.durationSeconds);
    };

    cb.onTriggerVoiceover = [this](const RadioCommand& cmd) {
        triggerVoiceoverCommand(cmd);
    };

    cb.onStartRadio = [this](const RadioCommand&) {
        setRadioBroadcasting(true);
    };

    cb.onStopRadio = [this](const RadioCommand&) {
        setRadioBroadcasting(false);
    };

    cb.onUpdateMetadata = [this](const RadioCommand& cmd) {
        audioEngine.getRadioStreamer().updateNowPlaying(cmd.metadataArtist, cmd.metadataTitle);
    };

    cb.onChatPrompt = [this](const RadioCommand& cmd) {
        if (cmd.chatText.isNotEmpty())
            chatPanel.sendMessage(cmd.chatText);
    };

    cb.onQueueGreeting = [this](const RadioCommand& cmd) {
        auto* p = new juce::DynamicObject();
        p->setProperty("title", cmd.greetingTitle);
        p->setProperty("text", cmd.voiceoverText);
        handleChatAction("queue_greeting", juce::var(p));
    };

    cb.onPlayVaried = [this](const RadioCommand& cmd) {
        int cnt = (cmd.queueIndex > 0) ? juce::jlimit(5, 60, cmd.queueIndex) : 25;
        startVariedAutoDjMix(cnt);
    };

    cb.onDeleteQueueItem = [this](const RadioCommand& cmd) {
        library.deleteTrackFromAutomixQueue(cmd.queueIndex);
    };

    cb.onSetAutoRemove = [this](const RadioCommand& cmd) {
        library.setAutoRemovePlayedEnabled(cmd.boolFlag);
    };

    cb.onMoveQueueNext = [this](const RadioCommand& cmd) {
        int newIdx = library.moveTrackToNextInAutomixQueue(cmd.queueIndex);
        if (newIdx >= 0 && automixActive)
        {
            automixPlaylist = library.getAutomixQueue();
            int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
            if (!automixTransitioning && newIdx < (int)automixPlaylist.size())
                loadTrackItemIntoDeck(freeDeck, automixPlaylist[static_cast<size_t>(newIdx)], false);
        }
    };

    cb.onReorderBlock = [this](const RadioCommand& cmd) {
        int from = cmd.fromIndex;
        int to = cmd.toIndex;
        if (from < 0 || from >= (int)scheduledBlocks.size() || to < 0 || to >= (int)scheduledBlocks.size() || from == to)
            return;

        auto moved = std::move(scheduledBlocks[static_cast<size_t>(from)]);
        scheduledBlocks.erase(scheduledBlocks.begin() + from);
        scheduledBlocks.insert(scheduledBlocks.begin() + to, std::move(moved));

        // Rebuild the upcoming tracks in the Playback Queue to immediately reflect the new block order
        // while keeping already-played tracks and the currently playing track intact!
        std::vector<TrackItem> rebuilt;
        const auto& curQ = library.getAutomixQueue();
        int keepUpTo = (automixActive && automixCurrentIndex >= 0 && automixCurrentIndex < (int)curQ.size())
                           ? automixCurrentIndex
                           : -1;
        for (int i = 0; i <= keepUpTo; ++i)
            rebuilt.push_back(curQ[static_cast<size_t>(i)]);

        for (size_t bi = 0; bi < scheduledBlocks.size(); ++bi)
        {
            for (auto t : scheduledBlocks[bi].tracks)
            {
                bool alreadyKept = false;
                for (const auto& k : rebuilt)
                    if (k.file.existsAsFile() && k.file == t.file) { alreadyKept = true; break; }
                if (!alreadyKept)
                {
                    t.played = false;
                    t.blockName = scheduledBlocks[bi].name;
                    rebuilt.push_back(std::move(t));
                }
            }
        }

        library.setAutomixQueue(rebuilt);
        if (keepUpTo >= 0)
            library.setAutomixPlayingIndex(keepUpTo);
        if (automixActive)
        {
            automixPlaylist = rebuilt;
            int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
            int nextIdx = automixCurrentIndex + 1;
            if (!automixTransitioning && nextIdx >= 0 && nextIdx < (int)automixPlaylist.size())
                loadTrackItemIntoDeck(freeDeck, automixPlaylist[static_cast<size_t>(nextIdx)], false);
        }
    };

    cb.onPlayQueueTrack = [this](const RadioCommand& cmd) {
        playQueueTrackNow(cmd.queueIndex);
    };

    cb.onReorderQueueItem = [this](const RadioCommand& cmd) {
        int from = cmd.fromIndex;
        int to = cmd.toIndex;
        library.reorderAutomixQueue(from, to);
        if (automixActive)
        {
            if (automixCurrentIndex == from)
                automixCurrentIndex = to;
            else if (from < automixCurrentIndex && to >= automixCurrentIndex)
                --automixCurrentIndex;
            else if (from > automixCurrentIndex && to <= automixCurrentIndex)
                ++automixCurrentIndex;

            automixPlaylist = library.getAutomixQueue();
            library.setAutomixPlayingIndex(automixCurrentIndex);

            int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
            int nextIdx = automixCurrentIndex + 1;
            if (!automixTransitioning && nextIdx >= 0 && nextIdx < (int)automixPlaylist.size())
                loadTrackItemIntoDeck(freeDeck, automixPlaylist[static_cast<size_t>(nextIdx)], false);
        }
    };

    cb.onDeleteBlock = [this](const RadioCommand& cmd) {
        int idx = cmd.queueIndex;
        if (idx < 0 || idx >= (int)scheduledBlocks.size())
            return;

        juce::String removedName = scheduledBlocks[static_cast<size_t>(idx)].name;
        scheduledBlocks.erase(scheduledBlocks.begin() + idx);
        if (currentBlockIndex == idx)
            currentBlockIndex = -1;
        else if (currentBlockIndex > idx)
            --currentBlockIndex;

        if (cmd.boolFlag)
        {
            // Remove upcoming unplayed tracks belonging to this block from the queue (keep currently playing track safe!)
            const auto& curQ = library.getAutomixQueue();
            std::vector<TrackItem> kept;
            int newPlayingIdx = -1;
            for (int i = 0; i < (int)curQ.size(); ++i)
            {
                bool isPlayingNow = (automixActive && i == automixCurrentIndex);
                if (!isPlayingNow && !curQ[static_cast<size_t>(i)].played && curQ[static_cast<size_t>(i)].blockName == removedName)
                    continue;
                if (isPlayingNow)
                    newPlayingIdx = (int)kept.size();
                kept.push_back(curQ[static_cast<size_t>(i)]);
            }
            library.setAutomixQueue(kept);
            if (automixActive)
            {
                automixPlaylist = kept;
                automixCurrentIndex = newPlayingIdx;
                library.setAutomixPlayingIndex(newPlayingIdx);
            }
        }
    };

    cb.onEditBlockTrack = [this](const RadioCommand& cmd) {
        int blkIdx = cmd.fromIndex;
        int trkIdx = cmd.toIndex;
        if (blkIdx < 0 || blkIdx >= (int)scheduledBlocks.size())
            return;

        auto& blk = scheduledBlocks[static_cast<size_t>(blkIdx)];
        if (cmd.trackQuery == "remove")
        {
            if (trkIdx < 0 || trkIdx >= (int)blk.tracks.size())
                return;
            juce::File targetFile = blk.tracks[static_cast<size_t>(trkIdx)].file;
            blk.tracks.erase(blk.tracks.begin() + trkIdx);

            // Also remove from unplayed queue if not currently playing
            const auto& curQ = library.getAutomixQueue();
            for (int i = 0; i < (int)curQ.size(); ++i)
            {
                if (curQ[static_cast<size_t>(i)].file == targetFile && !(automixActive && i == automixCurrentIndex))
                {
                    library.deleteTrackFromAutomixQueue(i);
                    if (automixActive)
                    {
                        if (i < automixCurrentIndex) --automixCurrentIndex;
                        automixPlaylist = library.getAutomixQueue();
                        library.setAutomixPlayingIndex(automixCurrentIndex);
                    }
                    break;
                }
            }
        }
        else if (cmd.trackQuery == "add_from_queue")
        {
            const auto& curQ = library.getAutomixQueue();
            if (trkIdx < 0 || trkIdx >= (int)curQ.size())
                return;
            TrackItem copy = curQ[static_cast<size_t>(trkIdx)];
            bool alreadyIn = false;
            for (const auto& existing : blk.tracks)
                if (existing.file == copy.file) { alreadyIn = true; break; }
            if (!alreadyIn)
            {
                copy.blockName = blk.name;
                blk.tracks.push_back(std::move(copy));
            }
        }
    };

    cb.onLibraryTrackAction = [this](const RadioCommand& cmd) {
        juce::File targetFile(cmd.voiceoverFile);
        if (!targetFile.existsAsFile())
            return;

        TrackItem chosen;
        bool found = false;
        for (const auto& tr : library.allLocalTrackItems())
        {
            if (tr.file == targetFile)
            {
                chosen = tr;
                found = true;
                break;
            }
        }
        if (!found)
            return;

        chosen.played = false;
        auto mode = cmd.trackQuery;

        if (mode == "play_now")
        {
            // Play immediately via smooth crossfade WITHOUT erasing the rest of the queue!
            const auto& curQ = library.getAutomixQueue();
            int existingIdx = -1;
            for (int i = 0; i < (int)curQ.size(); ++i)
            {
                if (curQ[static_cast<size_t>(i)].file == chosen.file)
                {
                    existingIdx = i;
                    break;
                }
            }
            int playIdx = (existingIdx >= 0) ? existingIdx : library.insertNextInAutomixQueue(chosen);
            playQueueTrackNow(playIdx);
        }
        else if (mode == "insert_next")
        {
            int insertIdx = library.insertNextInAutomixQueue(chosen);
            if (automixActive)
            {
                automixPlaylist = library.getAutomixQueue();
                int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
                if (!automixTransitioning && insertIdx >= 0 && insertIdx < (int)automixPlaylist.size())
                    loadTrackItemIntoDeck(freeDeck, automixPlaylist[static_cast<size_t>(insertIdx)], false);
            }
        }
        else // "append"
        {
            library.addToAutomixQueue({ chosen });
            if (automixActive)
                automixPlaylist = library.getAutomixQueue();
        }
    };

    cb.onShuffleQueue = [this](const RadioCommand&) {
        library.shuffleUpcomingAutomixQueue();
        if (automixActive)
        {
            automixPlaylist = library.getAutomixQueue();
            int freeDeck = (automixActiveDeck == 0) ? 1 : 0;
            int nextIdx = automixCurrentIndex + 1;
            if (!automixTransitioning && nextIdx >= 0 && nextIdx < (int)automixPlaylist.size())
                loadTrackItemIntoDeck(freeDeck, automixPlaylist[static_cast<size_t>(nextIdx)], false);
        }
    };

    cb.onCreateBlock = [this](const RadioCommand& cmd) {
        auto name = cmd.trackQuery.trim();
        if (name.isEmpty())
            name = "Mi Bloque " + juce::String((int)scheduledBlocks.size() + 1);
        ScheduledBlock blk;
        blk.name = name;
        blk.durationMin = 0;
        scheduledBlocks.push_back(std::move(blk));
    };

    cb.onPlayBlock = [this](const RadioCommand& cmd) {
        int idx = cmd.queueIndex;
        if (idx < 0 || idx >= (int)scheduledBlocks.size())
            return;
        auto& blk = scheduledBlocks[static_cast<size_t>(idx)];
        if (blk.tracks.empty())
            return;

        currentBlockIndex = idx;
        std::vector<TrackItem> toPlay;
        for (auto t : blk.tracks)
        {
            t.played = false;
            t.blockName = blk.name;
            toPlay.push_back(std::move(t));
        }

        if (!automixActive || library.getAutomixQueue().empty())
        {
            library.setAutomixQueue(toPlay);
            startAutomix(toPlay);
        }
        else
        {
            // Insert block tracks right after the currently playing track and crossfade straight to the first one!
            int insertBase = (automixCurrentIndex >= 0 && automixCurrentIndex < (int)library.getAutomixQueue().size())
                                 ? (automixCurrentIndex + 1)
                                 : 0;
            for (int k = (int)toPlay.size() - 1; k >= 0; --k)
                library.insertNextInAutomixQueue(toPlay[static_cast<size_t>(k)]);

            automixPlaylist = library.getAutomixQueue();
            if (insertBase >= 0 && insertBase < (int)automixPlaylist.size())
                playQueueTrackNow(insertBase);
        }
    };

    cb.onAddLibraryTrackToBlock = [this](const RadioCommand& cmd) {
        juce::File targetFile(cmd.voiceoverFile);
        if (!targetFile.existsAsFile())
            return;

        TrackItem chosen;
        bool found = false;
        for (const auto& tr : library.allLocalTrackItems())
        {
            if (tr.file == targetFile)
            {
                chosen = tr;
                found = true;
                break;
            }
        }
        if (!found)
            return;

        int blkIdx = cmd.queueIndex;
        if (blkIdx < 0 || blkIdx >= (int)scheduledBlocks.size())
        {
            auto newName = cmd.trackQuery.trim();
            if (newName.isEmpty())
                newName = "Mi Bloque " + juce::String((int)scheduledBlocks.size() + 1);
            // Reuse existing block with same name if present
            for (int i = 0; i < (int)scheduledBlocks.size(); ++i)
            {
                if (scheduledBlocks[static_cast<size_t>(i)].name.equalsIgnoreCase(newName))
                {
                    blkIdx = i;
                    break;
                }
            }
            if (blkIdx < 0)
            {
                ScheduledBlock blk;
                blk.name = newName;
                blk.durationMin = 0;
                scheduledBlocks.push_back(std::move(blk));
                blkIdx = (int)scheduledBlocks.size() - 1;
            }
        }

        auto& blk = scheduledBlocks[static_cast<size_t>(blkIdx)];
        for (const auto& existing : blk.tracks)
            if (existing.file == chosen.file)
                return;

        chosen.played = false;
        chosen.blockName = blk.name;
        blk.tracks.push_back(std::move(chosen));
    };

    cb.onOrganizeDownloads = [this](const RadioCommand&) {
        library.organizeDownloadsLibraryAsync();
    };

    cb.onDownloadYoutubeTrack = [this](const RadioCommand& cmd) {
        auto artistCopy = cmd.metadataArtist.isNotEmpty() ? cmd.metadataArtist : "Varios";
        auto titleCopy = cmd.metadataTitle.trim();
        auto exactVid = cmd.trackQuery.trim();
        bool addToQ = cmd.boolFlag;
        if (titleCopy.isEmpty())
            return;

        juce::Component::SafePointer<MainComponent> safeThis(this);
        postChatNotification(juce::String::fromUTF8("⬇️ Descargando desde Sputy9: ") + artistCopy + " - " + titleCopy + "...");

        YouTubeAudioDownloader::getInstance().downloadLyricsTrackAsync(
            artistCopy,
            titleCopy,
            "Descarga Móvil",
            [safeThis, artistCopy, titleCopy, addToQ](const juce::File& mp3File, bool ok, const juce::String& errMsg) {
                if (safeThis == nullptr)
                    return;
                if (!ok || !mp3File.existsAsFile())
                {
                    safeThis->postChatNotification(juce::String::fromUTF8("⚠️ No se pudo descargar \"")
                                                   + artistCopy + " - " + titleCopy + "\": " + errMsg);
                    return;
                }

                double realDur = 0.0;
                if (std::unique_ptr<juce::AudioFormatReader> rdr(safeThis->audioEngine.getFormatManager().createReaderFor(mp3File)); rdr != nullptr && rdr->sampleRate > 0.0)
                    realDur = (double)rdr->lengthInSamples / rdr->sampleRate;

                auto primaryFolder = mp3File.getParentDirectory().getFileName();
                safeThis->library.addTrack(mp3File, primaryFolder, mp3File.getParentDirectory().getFullPathName(), false);

                if (addToQ)
                {
                    TrackItem dlItem;
                    dlItem.id = "dlm_" + juce::String(juce::Time::currentTimeMillis());
                    dlItem.title = titleCopy;
                    dlItem.artist = primaryFolder.isNotEmpty() ? primaryFolder : artistCopy;
                    dlItem.duration = realDur;
                    dlItem.file = mp3File;
                    dlItem.folder = primaryFolder;
                    dlItem.rootFolderPath = mp3File.getParentDirectory().getFullPathName();
                    dlItem.blockName = juce::String::fromUTF8("Descarga Móvil");
                    dlItem.played = false;

                    safeThis->library.addToAutomixQueue({ dlItem });
                    if (safeThis->automixActive)
                        safeThis->automixPlaylist = safeThis->library.getAutomixQueue();
                }

                safeThis->postChatNotification(juce::String::fromUTF8("✅ Descarga lista en carpeta \"")
                                               + primaryFolder + "\": " + primaryFolder + " - " + titleCopy
                                               + (addToQ ? juce::String::fromUTF8(" (añadida a la cola).") : juce::String::fromUTF8(" (guardada en biblioteca).")));
            },
            exactVid);
    };

    radioAutomation.setCallbacks(std::move(cb));
}

void MainComponent::triggerTimedCrossfade(int targetDeck, double durationSeconds)
{
    float targetVal = (targetDeck == 0) ? -1.0f : 1.0f;
    float currentVal = audioEngine.getMixer().getCrossfader();
    float ticks = (float)juce::jmax(15.0, durationSeconds * 30.0); // 30 Hz timer
    aiCrossfadeTarget = targetVal;
    aiCrossfadeStep = (targetVal - currentVal) / ticks;
    aiCrossfadeActive = true;
}

void MainComponent::triggerVoiceoverCommand(const RadioCommand& cmd)
{
    const int slot = juce::jlimit(0, SamplerBank::numSlots - 1, cmd.voiceoverSlot);

    auto playLoadedSlot = [this, slot, duck = cmd.duckMusic]() {
        if (!audioEngine.getSampler().isLoaded(slot))
            return;

        if (duck && !voiceoverDuckingActive)
        {
            preDuckMasterVolume = audioEngine.getMixer().getMasterVolume();
            audioEngine.getMixer().setMasterVolume(preDuckMasterVolume * 0.55f);
            voiceoverDuckingActive = true;
        }
        double durSec = juce::jmax(1.5, audioEngine.getSampler().getDurationSeconds(slot));
        voiceoverDuckTicksRemaining = (int)(durSec * 30.0) + 10;
        audioEngine.getSampler().trigger(slot);
    };

    if (cmd.voiceoverFile.isNotEmpty())
    {
        juce::File f(cmd.voiceoverFile);
        if (f.existsAsFile())
        {
            if (audioEngine.getSampler().loadSlot(slot, f, audioEngine.getFormatManager(), audioEngine.getSampleRate()))
                playLoadedSlot();
        }
        return;
    }

    if (cmd.voiceoverText.isNotEmpty())
    {
        RadioAutomationController::synthesizeVoiceoverAsync(
            cmd.voiceoverText,
            [this, slot, playLoadedSlot](const juce::File& wavFile, bool ok) {
                if (ok && wavFile.existsAsFile())
                {
                    if (audioEngine.getSampler().loadSlot(slot, wavFile, audioEngine.getFormatManager(), audioEngine.getSampleRate()))
                        playLoadedSlot();
                }
            });
        return;
    }

    // Fallback: trigger existing loaded pad in SamplerBank
    playLoadedSlot();
}



void MainComponent::playQueueTrackNow(int queueIndex)
{
    const auto& q = library.getAutomixQueue();
    if (queueIndex < 0 || queueIndex >= (int)q.size())
        return;

    automixPlaylist = q;
    audioEngine.setTempoBlend(false);

    // If automix isn't active or nothing is playing, start directly on Deck 1
    bool d1Playing = deck1.isPlaying() || audioEngine.getDeck(0).isPlaying();
    bool d2Playing = deck2.isPlaying() || audioEngine.getDeck(1).isPlaying();
    if (!d1Playing && !d2Playing)
    {
        automixActive = true;
        automixActiveDeck = 0;
        automixCurrentIndex = queueIndex;
        automixTransitioning = false;
        loadTrackItemIntoDeck(0, automixPlaylist[static_cast<size_t>(queueIndex)], true);
        audioEngine.setCrossfader(-1.0f);
        library.setAutomixRunning(true);
        library.setAutomixPlayingIndex(queueIndex);
        if (queueIndex + 1 < (int)automixPlaylist.size())
            loadTrackItemIntoDeck(1, automixPlaylist[static_cast<size_t>(queueIndex + 1)], false);
        return;
    }

    // Mark the previous track as played
    if (automixActive && automixCurrentIndex >= 0 && automixCurrentIndex < (int)automixPlaylist.size()
        && automixCurrentIndex != queueIndex)
    {
        bool removed = library.markAutomixTrackPlayed(automixCurrentIndex);
        if (removed)
        {
            if (automixCurrentIndex < queueIndex)
                --queueIndex;
            automixPlaylist = library.getAutomixQueue();
            if (queueIndex < 0 || queueIndex >= (int)automixPlaylist.size())
                return;
        }
    }

    int curDeck = (audioEngine.getMixer().getCrossfader() > 0.0f) ? 1 : 0;
    int nextDeck = (curDeck == 0) ? 1 : 0;

    // Load chosen track into the free deck, start playing, and trigger smooth 3.0s crossfade!
    loadTrackItemIntoDeck(nextDeck, automixPlaylist[static_cast<size_t>(queueIndex)], true);

    automixActive = true;
    automixActiveDeck = nextDeck;
    automixCurrentIndex = queueIndex;
    library.setAutomixRunning(true);
    library.setAutomixPlayingIndex(queueIndex);

    float curXf = audioEngine.getMixer().getCrossfader();
    float targetXf = (nextDeck == 0) ? -1.0f : 1.0f;
    automixCrossfaderTarget = targetXf;
    automixCrossfaderStep = (targetXf - curXf) / 90.0f; // smooth 3.0s crossfade at 30 Hz
    automixTransitioning = true;
}

void MainComponent::startAutomix(const std::vector<TrackItem>& tracks)
{
    if (tracks.empty())
        return;

    automixPlaylist = tracks;
    automixTransitioning = false;
    automixActive = true;

    // Keep Tempo Blend OFF during Radio Automix so songs ALWAYS play at their exact natural speed
    // (prevents cumbias/boleros/reggaeton from being slowed down to match a different BPM!)
    audioEngine.setTempoBlend(false);

    bool d1Playing = deck1.isPlaying() || deck1.isVideoPlayingActive() || audioEngine.getDeck(0).isPlaying();
    bool d2Playing = deck2.isPlaying() || deck2.isVideoPlayingActive() || audioEngine.getDeck(1).isPlaying();

    if (d1Playing || d2Playing)
    {
        // A deck is already playing music: do not interrupt or wipe it!
        int playingDeck = 0;
        if (d2Playing && !d1Playing)
            playingDeck = 1;
        else if (d1Playing && !d2Playing)
            playingDeck = 0;
        else
            playingDeck = (audioEngine.getMixer().getCrossfader() > 0.0f) ? 1 : 0;

        int otherDeck = (playingDeck == 0) ? 1 : 0;

        // Ensure crossfader is fully open on the deck currently playing
        audioEngine.setCrossfader((playingDeck == 0) ? -1.0f : 1.0f);

        // Preload first automix track into the other (idle) deck in paused/cue state
        loadTrackItemIntoDeck(otherDeck, automixPlaylist[0], false);

        automixActiveDeck = playingDeck;
        automixCurrentIndex = -1; // Indicates current playing track is user's original song; next transition will play automixPlaylist[0]
        library.setAutomixPlayingIndex(-1);
    }
    else
    {
        // Cold start from silence: load track 0 in Deck 1 and start immediately
        automixActiveDeck = 0;
        automixCurrentIndex = 0;
        loadTrackItemIntoDeck(0, automixPlaylist[0], true);
        audioEngine.setCrossfader(-1.0f);

        if (automixPlaylist.size() >= 2)
        {
            loadTrackItemIntoDeck(1, automixPlaylist[1], false);
        }

        library.setAutomixPlayingIndex(0);
    }

    library.setAutomixRunning(true);
}

void MainComponent::stopAutomix()
{
    automixActive = false;
    automixTransitioning = false;
    automixCurrentIndex = -1;
    automixPlaylist.clear();

    library.setAutomixRunning(false);
    library.setAutomixPlayingIndex(-1);
    library.clearAutomixQueue();
}

namespace
{
// Camelot Wheel harmonic compatibility:
// Same key, relative major/minor (e.g. 8A <-> 8B), or +/- 1 modulo 12 (e.g. 8A <-> 9A, 12A <-> 1A)
bool areCamelotKeysCompatible(const juce::String& k1, const juce::String& k2)
{
    if (k1.isEmpty() || k2.isEmpty() || k1 == "--" || k2 == "--" || k1 == "YT" || k2 == "YT")
        return false;

    auto s1 = k1.trim().toUpperCase();
    auto s2 = k2.trim().toUpperCase();
    if (s1 == s2)
        return true;

    int num1 = s1.retainCharacters("0123456789").getIntValue();
    int num2 = s2.retainCharacters("0123456789").getIntValue();
    juce::String let1 = s1.retainCharacters("AB");
    juce::String let2 = s2.retainCharacters("AB");

    if (num1 < 1 || num1 > 12 || num2 < 1 || num2 > 12 || let1.isEmpty() || let2.isEmpty())
        return false;

    // Same number, relative major/minor (e.g. 8A <-> 8B)
    if (num1 == num2 && let1 != let2)
        return true;

    // Same letter, +/- 1 modulo 12 (e.g. 12 <-> 1, 8 <-> 9)
    if (let1 == let2)
    {
        int diff = std::abs(num1 - num2);
        if (diff == 1 || diff == 11)
            return true;
    }

    return false;
}

// Scorer for local candidate tracks: prioritizes artist affinity, same folder/genre, BPM proximity, and harmonic key
int scoreTrackCandidate(const TrackItem& candidate,
                       const juce::String& currentTitle,
                       const juce::String& currentArtist,
                       double currentBpm,
                       const juce::String& currentKey,
                       const juce::String& currentFolder)
{
    juce::ignoreUnused(currentTitle);
    int score = 0;
    auto candArtist = candidate.artist.trim().toLowerCase();
    auto curArtist = currentArtist.trim().toLowerCase();

    // 1. Artist affinity
    if (curArtist.isNotEmpty() && candArtist.isNotEmpty())
    {
        if (candArtist == curArtist)
            score += 60;
        else if (candArtist.contains(curArtist) || curArtist.contains(candArtist))
            score += 45;
    }

    // 2. Folder / Genre affinity
    if (currentFolder.isNotEmpty() && candidate.folder.isNotEmpty() && candidate.folder != "Todas las Pistas")
    {
        if (candidate.folder.equalsIgnoreCase(currentFolder))
            score += 35;
    }

    // 3. BPM proximity with Half-Time / Double-Time modular compatibility
    if (currentBpm > 20.0 && candidate.bpm > 20.0)
    {
        double candNorm = AudioEngine::normalizeBpmTo(candidate.bpm, currentBpm);
        double diffDirect = std::abs(candNorm - currentBpm) / currentBpm;

        if (diffDirect <= 0.04)
            score += 25;
        else if (diffDirect <= 0.08)
            score += 18;
        else if (diffDirect <= 0.15)
            score += 8;
    }

    // 4. Harmonic Key (Camelot)
    if (areCamelotKeysCompatible(currentKey, candidate.key))
    {
        if (candidate.key.equalsIgnoreCase(currentKey))
            score += 20;
        else
            score += 15;
    }

    return score;
}

// Flexible matching between AI recommendation and candidate track item
bool trackMatchesRecommendation(const TrackItem& track,
                                const juce::String& recTitle,
                                const juce::String& recArtist)
{
    auto rTitle = recTitle.toLowerCase().trim();
    auto rArtist = recArtist.toLowerCase().trim();
    if (rTitle.isEmpty())
        return false;

    auto tTitle = track.title.toLowerCase().trim();
    auto tArtist = track.artist.toLowerCase().trim();
    auto fileName = track.file.getFileNameWithoutExtension().toLowerCase();

    // 1. Direct title contains or filename contains
    if (tTitle.isNotEmpty() && (tTitle.contains(rTitle) || rTitle.contains(tTitle)))
        return true;
    if (fileName.contains(rTitle))
        return true;

    // 2. Artist match + partial title
    if (rArtist.isNotEmpty() && (tArtist.contains(rArtist) || rArtist.contains(tArtist) || fileName.contains(rArtist)))
    {
        auto prefix = rTitle.substring(0, std::min(5, rTitle.length()));
        if (prefix.isNotEmpty() && (tTitle.contains(prefix) || fileName.contains(prefix)))
            return true;
    }

    return false;
}
} // namespace

void MainComponent::startSmartAutomix()
{
    if (smartAutomixBusy)
        return;

    // Deck activo (misma lógica del timer): el que suena manda.
    float xfader = audioEngine.getMixer().getCrossfader();
    bool d1Playing = deck1.isPlaying() || deck1.isVideoPlayingActive();
    bool d2Playing = deck2.isPlaying() || deck2.isVideoPlayingActive();
    int activeDeckIdx = 0;
    if (d2Playing && !d1Playing)
        activeDeckIdx = 1;
    else if (d1Playing && !d2Playing)
        activeDeckIdx = 0;
    else
        activeDeckIdx = (xfader > 0.0f) ? 1 : 0;

    auto& activeDeckComp = (activeDeckIdx == 0) ? deck1 : deck2;
    if (!activeDeckComp.isLoaded())
    {
        library.setQueueMessage(LanguageManager::trUtf8("Pon un tema a sonar y pulsa AutoMix IA",
                                                        "Play a track, then press Smart AutoMix"));
        return;
    }

    auto items = library.allLocalTrackItems();
    if (items.empty())
    {
        library.setQueueMessage(LanguageManager::trUtf8("Tu biblioteca local está vacía (PC o USB)",
                                                        "Your local library is empty (PC or USB)"));
        return;
    }

    const juce::File playingFile = audioEngine.getDeck(activeDeckIdx).getCurrentFile();
    auto currentTitle = activeDeckComp.getTrackTitle();
    auto currentArtist = activeDeckComp.getTrackArtist();
    double currentBpm = activeDeckComp.getBpm();
    auto currentKey = activeDeckComp.getTrackKey();

    // Detect folder of playing track
    juce::String currentFolder;
    for (const auto& it : items)
    {
        if (!playingFile.getFullPathName().isEmpty() && it.file == playingFile)
        {
            currentFolder = it.folder;
            if (currentArtist.isEmpty() || currentArtist == "Artista Local")
                currentArtist = it.artist;
            if (currentTitle.isEmpty())
                currentTitle = it.title;
            break;
        }
    }
    if (currentFolder.isEmpty() && playingFile.exists())
    {
        currentFolder = playingFile.getParentDirectory().getFileName();
    }

    std::vector<TrackItem> validCandidates;
    validCandidates.reserve(items.size());
    for (const auto& item : items)
    {
        if (!playingFile.getFullPathName().isEmpty() && item.file == playingFile)
            continue;

        // Ignorar audios de menos de 1 minuto (60 segundos) para excluir samples, loops y jingles
        double dur = item.duration;
        if (dur <= 0.0 && item.file.existsAsFile())
        {
            if (auto r = std::unique_ptr<juce::AudioFormatReader>(audioEngine.getFormatManager().createReaderFor(item.file)))
                dur = (double)r->lengthInSamples / r->sampleRate;
        }
        if (dur > 0.0 && dur < 60.0)
            continue;

        validCandidates.push_back(item);
    }

    if (validCandidates.empty())
    {
        library.setQueueMessage(LanguageManager::trUtf8("No hay más pistas en tu biblioteca para continuar el AutoMix",
                                                        "No more tracks in your library to continue AutoMix"));
        return;
    }

    // Score and rank all candidate tracks
    struct ScoredTrack {
        int score;
        int originalIndex;
        TrackItem item;
    };
    std::vector<ScoredTrack> scored;
    scored.reserve(validCandidates.size());
    for (size_t i = 0; i < validCandidates.size(); ++i)
    {
        int s = scoreTrackCandidate(validCandidates[i], currentTitle, currentArtist, currentBpm, currentKey, currentFolder);
        scored.push_back({ s, (int)i, validCandidates[i] });
    }

    std::stable_sort(scored.begin(), scored.end(), [](const ScoredTrack& a, const ScoredTrack& b) {
        return a.score > b.score;
    });

    std::vector<TrackItem> fallbackCandidates;
    fallbackCandidates.reserve(10);
    for (size_t i = 0; i < std::min((size_t)10, scored.size()); ++i)
        fallbackCandidates.push_back(scored[i].item);

    // If AI is not configured or disabled, start local harmonic automix immediately
    if (!AIService::isEnabled() || !AIService::isConfigured())
    {
        library.setAutomixQueue(fallbackCandidates);
        library.setQueueMessage(
            LanguageManager::trUtf8("AutoMix Local (IA no configurada): armada por afinidad y armonía",
                                    "Local AutoMix (AI not configured): built by affinity & harmony"));
        startAutomix(fallbackCandidates);
        return;
    }

    CurrentTrackContext ctx;
    ctx.activeDeck = activeDeckIdx;
    ctx.title = currentTitle;
    ctx.artist = currentArtist;
    ctx.bpm = currentBpm;
    ctx.key = currentKey;
    ctx.isVideo = activeDeckComp.isVideoModeActive();
    ctx.videoId = activeDeckComp.getVideoId();

    // Populate top ~30 library candidates for AI
    size_t numToPass = std::min((size_t)30, scored.size());
    ctx.libraryCandidates.reserve(numToPass);
    for (size_t i = 0; i < numToPass; ++i)
    {
        CandidateTrackInfo info;
        info.index = (int)(i + 1);
        info.title = scored[i].item.title;
        info.artist = scored[i].item.artist;
        info.bpm = scored[i].item.bpm;
        info.key = scored[i].item.key;
        info.folder = scored[i].item.folder;
        ctx.libraryCandidates.push_back(std::move(info));
    }

    smartAutomixBusy = true;
    library.setSmartBusy(true);

    juce::Component::SafePointer<MainComponent> safeThis(this);
    AIService::requestRecommendationsAsync(ctx, [safeThis, fallback = std::move(fallbackCandidates), allCandidates = std::move(validCandidates)](
            const std::vector<AIRecommendation>& recs, const juce::String& errorMsg) {
        if (safeThis == nullptr)
            return;
        safeThis->smartAutomixBusy = false;
        safeThis->library.setSmartBusy(false);

        std::vector<TrackItem> matched;

        // If AI succeeded with recommendations, match them against candidates
        if (errorMsg.isEmpty() && !recs.empty())
        {
            for (const auto& r : recs)
            {
                if ((int)matched.size() >= 10)
                    break;

                for (const auto& cand : allCandidates)
                {
                    bool alreadyIn = false;
                    for (const auto& m : matched)
                    {
                        if (m.file == cand.file)
                        {
                            alreadyIn = true;
                            break;
                        }
                    }
                    if (alreadyIn)
                        continue;

                    if (trackMatchesRecommendation(cand, r.title, r.artist))
                    {
                        matched.push_back(cand);
                        break;
                    }
                }
            }
        }

        // Fallback: If AI returned 0 matches, errored or timed out, use top local candidates
        if (matched.empty())
        {
            matched = fallback;
            safeThis->library.setAutomixQueue(matched);
            safeThis->library.setQueueMessage(
                LanguageManager::trUtf8("AutoMix Local: Selección por afinidad, tempo y tonalidad (",
                                        "Local AutoMix: Selected by affinity, tempo & key (")
                + juce::String((int)matched.size())
                + LanguageManager::trUtf8(" pistas)", " tracks)"));
            safeThis->startAutomix(matched);
            return;
        }

        // If AI returned fewer than 10 tracks, complete with top local fallback candidates
        if ((int)matched.size() < 10 && !fallback.empty())
        {
            for (const auto& fb : fallback)
            {
                if ((int)matched.size() >= 10)
                    break;
                bool alreadyIn = false;
                for (const auto& m : matched)
                {
                    if (m.file == fb.file)
                    {
                        alreadyIn = true;
                        break;
                    }
                }
                if (!alreadyIn)
                    matched.push_back(fb);
            }
        }

        safeThis->library.setAutomixQueue(matched);
        safeThis->library.setQueueMessage(
            LanguageManager::trUtf8("AutoMix IA: ", "Smart AutoMix: ")
            + juce::String((int)matched.size())
            + LanguageManager::trUtf8(" pistas seleccionadas", " tracks selected"));
        safeThis->startAutomix(matched);
    });
}

void MainComponent::automixAdvance()
{
    if (!automixActive)
        return;

    // Mark the finished track as played (or auto-remove if enabled in UI)
    int nextTrackIndex = automixCurrentIndex + 1;
    if (automixCurrentIndex >= 0 && automixCurrentIndex < (int)automixPlaylist.size())
    {
        bool removed = library.markAutomixTrackPlayed(automixCurrentIndex);
        if (removed)
        {
            automixPlaylist.erase(automixPlaylist.begin() + automixCurrentIndex);
            nextTrackIndex = automixCurrentIndex; // next track shifted into this slot
        }
        else
        {
            automixPlaylist[static_cast<size_t>(automixCurrentIndex)].played = true;
        }
    }

    // Check if current block/playlist finished
    if (nextTrackIndex >= (int)automixPlaylist.size())
    {
        // 1. Advance to the next AI-scheduled block if available (e.g. Boleros -> Románticas)
        if (currentBlockIndex >= 0 && currentBlockIndex + 1 < (int)scheduledBlocks.size())
        {
            ++currentBlockIndex;
            const auto& nextBlock = scheduledBlocks[static_cast<size_t>(currentBlockIndex)];
            if (!nextBlock.tracks.empty())
            {
                library.setAutomixQueue(nextBlock.tracks);
                library.setQueueMessage(juce::String::fromUTF8("Bloque ") + juce::String(currentBlockIndex + 1)
                                        + "/" + juce::String((int)scheduledBlocks.size()) + ": " + nextBlock.name);
                postChatNotification(juce::String::fromUTF8("📻 Bloque finalizado. Iniciando siguiente bloque programado (")
                                     + juce::String(currentBlockIndex + 1) + "/" + juce::String((int)scheduledBlocks.size())
                                     + "): \"" + nextBlock.name + "\".");
                startAutomix(nextBlock.tracks);
                return;
            }
        }

        // 2. No more scheduled blocks -> 24/7 varied automatic mix from local library so radio never stops!
        if (!scheduledBlocks.empty())
            postChatNotification(juce::String::fromUTF8("📻 Todos los bloques programados finalizaron. Activando AutoDJ Variado 24/7 para mantener Radio Patiperro Power by DZL al aire."));
        currentBlockIndex = -1;
        scheduledBlocks.clear();
        startVariedAutoDjMix(20);
        return;
    }

    // Determine which deck to transition TO
    int nextDeck = (automixActiveDeck == 0) ? 1 : 0;

    // Ensure next track is playing (audio deck or YouTube video deck)
    const auto& nextItem = automixPlaylist[static_cast<size_t>(nextTrackIndex)];
    if (nextItem.isYouTube)
    {
        auto& targetComp = (nextDeck == 0) ? deck1 : deck2;
        if (!targetComp.isVideoModeActive())
            loadTrackItemIntoDeck(nextDeck, nextItem, true);
        else
            targetComp.togglePlayPause();
    }
    else
    {
        if (!audioEngine.getDeck(nextDeck).isLoaded())
            loadTrackItemIntoDeck(nextDeck, nextItem, true);
        else
            audioEngine.getDeck(nextDeck).play();
    }

    // Configure crossfader animation (~8 seconds)
    if (automixActiveDeck == 0)
    {
        automixCrossfaderTarget = 1.0f;
        automixCrossfaderStep = 0.025f;
    }
    else
    {
        automixCrossfaderTarget = -1.0f;
        automixCrossfaderStep = -0.025f;
    }

    automixTransitioning = true;
    automixActiveDeck = nextDeck;
    automixCurrentIndex = nextTrackIndex;
    library.setAutomixPlayingIndex(automixCurrentIndex);
}

void MainComponent::loadTrackItemIntoDeck(int deckIndex, const TrackItem& item, bool autoPlayNow)
{
    if (item.isYouTube)
    {
        auto query = item.youtubeQuery.isNotEmpty()
                         ? item.youtubeQuery
                         : (item.artist.isNotEmpty() ? (item.artist + " " + item.title) : item.title);
        juce::Component::SafePointer<MainComponent> safeThis(this);
        YouTubeService::searchAsync(query, [safeThis, deckIndex, item](const std::vector<YouTubeSearchResult>& results) {
            if (safeThis == nullptr || results.empty())
                return;
            const auto& vid = results.front();
            if (deckIndex == 0)
                safeThis->deck1.loadYouTubeVideo(vid, DeckComponent::LoadOrigin::Automix);
            else
                safeThis->deck2.loadYouTubeVideo(vid, DeckComponent::LoadOrigin::Automix);
        });
        return;
    }

    if (!item.file.existsAsFile())
        return;

    if (deckIndex == 0)
        deck1.loadAudioFile(item.file, DeckComponent::LoadOrigin::Automix);
    else
        deck2.loadAudioFile(item.file, DeckComponent::LoadOrigin::Automix);

    if (autoPlayNow)
        audioEngine.getDeck(deckIndex).play();
}

void MainComponent::startVariedAutoDjMix(int count)
{
    auto allLocal = library.allLocalTrackItems();
    if (allLocal.empty())
    {
        automixActive = false;
        library.setAutomixRunning(false);
        return;
    }

    std::vector<TrackItem> pool = allLocal;
    juce::Random rng;
    for (int i = (int)pool.size() - 1; i > 0; --i)
    {
        int j = rng.nextInt(i + 1);
        std::swap(pool[static_cast<size_t>(i)], pool[static_cast<size_t>(j)]);
    }

    if ((int)pool.size() > count)
        pool.resize(static_cast<size_t>(count));

    for (auto& t : pool)
    {
        t.played = false;
        t.blockName = juce::String::fromUTF8("AutoDJ Variado");
    }

    library.setAutomixQueue(pool);
    library.setQueueMessage(juce::String::fromUTF8("AutoDJ Variado 24/7 · ") + juce::String((int)pool.size()) + " pistas");
    startAutomix(pool);
}

namespace
{
    juce::String foldAccentsLower(const juce::String& input)
    {
        auto s = input.toLowerCase();
        s = s.replace(juce::String::fromUTF8("á"), "a").replace(juce::String::fromUTF8("à"), "a").replace(juce::String::fromUTF8("ä"), "a")
             .replace(juce::String::fromUTF8("é"), "e").replace(juce::String::fromUTF8("è"), "e").replace(juce::String::fromUTF8("ë"), "e")
             .replace(juce::String::fromUTF8("í"), "i").replace(juce::String::fromUTF8("ì"), "i").replace(juce::String::fromUTF8("ï"), "i")
             .replace(juce::String::fromUTF8("ó"), "o").replace(juce::String::fromUTF8("ò"), "o").replace(juce::String::fromUTF8("ö"), "o")
             .replace(juce::String::fromUTF8("ú"), "u").replace(juce::String::fromUTF8("ù"), "u").replace(juce::String::fromUTF8("ü"), "u")
             .replace(juce::String::fromUTF8("ñ"), "n");
        return s;
    }

    juce::String normalizeTrackTitleKey(const juce::String& title)
    {
        auto s = foldAccentsLower(title);
        int p = s.indexOfChar('(');
        if (p > 2) s = s.substring(0, p);
        int b = s.indexOfChar('[');
        if (b > 2) s = s.substring(0, b);
        juce::String out;
        for (int i = 0; i < s.length(); ++i)
            if (juce::CharacterFunctions::isLetterOrDigit(s[i]))
                out += s[i];
        return out;
    }
}

std::vector<CandidateTrackInfo> MainComponent::buildLibraryCandidatesForPrompt(const juce::String& userPrompt,
                                                                               juce::String& outInventorySummary)
{
    auto allLocal = library.allLocalTrackItems();
    std::vector<CandidateTrackInfo> result;
    if (allLocal.empty())
    {
        outInventorySummary = juce::String::fromUTF8("[INVENTARIO LOCAL]: 0 pistas en disco duro. Descarga mínimo 20 éxitos distintos con source:'download'.");
        return result;
    }

    auto lowPrompt = foldAccentsLower(userPrompt);

    // Extract keywords (>2 chars) + expand genre/folder synonyms so cumbias never match tangos/slow ballads!
    juce::StringArray tokens;
    tokens.addTokens(lowPrompt, " ,.;:!?¿¡()\"'\r\n\t", "");
    juce::StringArray keywords;
    for (const auto& t : tokens)
    {
        if (t.length() >= 3 && t != "una" && t != "uno" && t != "con" && t != "por" && t != "para"
            && t != "que" && t != "del" && t != "las" && t != "los" && t != "pon" && t != "haz"
            && t != "lista" && t != "bloque" && t != "hora" && t != "horas" && t != "musica"
            && t != "canciones" && t != "cancion" && t != "temas" && t != "solo"
            && t != "quiero" && t != "escuchar" && t != "poner" && t != "ponme" && t != "dame"
            && t != "despues" && t != "luego" && t != "ahora" && t != "radio" && t != "bloque")
            keywords.addIfNotAlreadyThere(t);
    }

    // Genre synonym expansion (high-precision folder & artist matching)
    juce::StringArray genreBoost;
    juce::StringArray genreExclude;
    if (lowPrompt.contains("cumbia") || lowPrompt.contains("tropical"))
    {
        genreBoost.addArray({ "cumbia", "cumbias", "tropical", "sonora", "amar azul", "nueva luna",
                              "viking", "tommy rey", "chico trujillo", "noche de brujas", "rafaga",
                              "damas gratis", "gilda", "angeles azules", "amerika", "americo",
                              "santa feria", "combo", "palacios", "giolito", "grupo red", "nestor en bloque",
                              "marilyn", "agrupacion", "pibes chorros", "yerba brava" });
        genreExclude.addArray({ "tango", "tangos", "bolero", "balada", "lenta", "clasica", "instrumental" });
    }
    if (lowPrompt.contains("reguet") || lowPrompt.contains("reggaet") || lowPrompt.contains("perreo") || lowPrompt.contains("urbano"))
    {
        genreBoost.addArray({ "reggaeton", "regueton", "perreo", "urbano", "daddy yankee", "bad bunny",
                              "wisin", "yandel", "don omar", "feid", "karol g", "ozuna", "nicky jam",
                              "farruko", "plan b", "tego", "hector", "zion", "lennox", "maluma", "rauw", "myke" });
        genreExclude.addArray({ "tango", "tangos", "bolero", "balada", "cumbia" });
    }
    if (lowPrompt.contains("bolero") || lowPrompt.contains("romant") || lowPrompt.contains("balada") || lowPrompt.contains("antigua"))
    {
        genreBoost.addArray({ "bolero", "boleros", "romantica", "romanticas", "balada", "baladas",
                              "panchos", "luis miguel", "jose jose", "camilo sesto", "juan gabriel",
                              "roberto carlos", "marco antonio", "chayanne", "sin bandera", "reik", "myriam" });
    }
    if (lowPrompt.contains("rock"))
    {
        genreBoost.addArray({ "rock", "soda stereo", "prisioneros", "enanitos", "charly", "fito",
                              "calamaro", "heroes del silencio", "mana", "queen", "acdc", "metallica" });
    }
    if (lowPrompt.contains("salsa") || lowPrompt.contains("bachata") || lowPrompt.contains("merengue"))
    {
        genreBoost.addArray({ "salsa", "bachata", "merengue", "marc anthony", "romeo santos", "aventura",
                              "juan luis guerra", "hector lavoe", "ruben blades", "grupo niche", "gilberto" });
    }

    struct ScoredIdx { int score; size_t idx; };
    std::vector<ScoredIdx> matched;
    std::vector<ScoredIdx> unmatched;
    matched.reserve(allLocal.size() / 4 + 32);

    for (size_t i = 0; i < allLocal.size(); ++i)
    {
        const auto& tr = allLocal[i];
        // Fast in-memory check (no filesystem calls inside the 14k loop!)
        juce::String folderLow = foldAccentsLower(tr.folder);
        juce::String hay = foldAccentsLower(tr.title + " " + tr.artist + " " + tr.album + " " + tr.folder);

        int sc = 0;
        for (const auto& kw : keywords)
        {
            if (folderLow.contains(kw)) sc += 30;
            else if (hay.contains(kw))  sc += 12;
        }
        for (const auto& gb : genreBoost)
        {
            if (folderLow.contains(gb)) sc += 35;
            else if (hay.contains(gb))  sc += 18;
        }
        for (const auto& ex : genreExclude)
        {
            if (folderLow.contains(ex) || hay.contains(ex)) sc -= 50;
        }

        if (sc > 0)
            matched.push_back({ sc, i });
        else if (sc == 0 && unmatched.size() < 40)
            unmatched.push_back({ 0, i });
    }

    // Shuffle candidates first so ties in score return a fresh, varied mix of artists every time
    juce::Random rng;
    auto shuffleVec = [&rng](std::vector<ScoredIdx>& vec) {
        for (int i = (int)vec.size() - 1; i > 0; --i)
        {
            int j = rng.nextInt(i + 1);
            std::swap(vec[static_cast<size_t>(i)], vec[static_cast<size_t>(j)]);
        }
    };
    shuffleVec(matched);
    shuffleVec(unmatched);

    std::stable_sort(matched.begin(), matched.end(), [](const ScoredIdx& a, const ScoredIdx& b) {
        return a.score > b.score;
    });

    // Exclude tracks already in queue AND deduplicate by normalized song title so the same song
    // living in two different folders is NEVER sent twice to Gemini!
    std::unordered_set<juce::String> seenTitleKeys;
    for (const auto& q : library.getAutomixQueue())
    {
        auto tk = normalizeTrackTitleKey(q.title);
        if (tk.length() >= 4)
            seenTitleKeys.insert(tk);
    }

    const bool hasSpecificRequest = !keywords.isEmpty() || !genreBoost.isEmpty();
    const auto& sourceList = (!matched.empty()) ? matched : (hasSpecificRequest ? matched : unmatched);
    const size_t maxCandidates = 180;
    result.reserve(juce::jmin<size_t>(sourceList.size(), maxCandidates));

    for (size_t k = 0; k < sourceList.size() && result.size() < maxCandidates; ++k)
    {
        const size_t idx = sourceList[k].idx;
        const auto& tr = allLocal[idx];
        auto tk = normalizeTrackTitleKey(tr.title);
        if (tk.length() >= 4 && !seenTitleKeys.insert(tk).second)
            continue;

        CandidateTrackInfo c;
        c.index = (int)idx;
        c.title = tr.title;
        c.artist = tr.artist;
        c.bpm = tr.bpm;
        c.key = tr.key;
        c.folder = tr.folder;
        result.push_back(std::move(c));
    }

    // Build compact inventory summary (~50 tokens) so Gemini knows IMMEDIATELY what exists vs what to download
    const int uniqueFound = (int)result.size();
    outInventorySummary = juce::String::fromUTF8("[INVENTARIO LOCAL]: Biblioteca total en disco duro = ")
                        + juce::String((int)allLocal.size()) + " pistas. ";
    if (hasSpecificRequest)
    {
        if (uniqueFound == 0)
        {
            outInventorySummary += juce::String::fromUTF8("Coincidencias locales nuevas para este pedido = 0. NO existe en el disco duro -> descarga AL MENOS 20 éxitos distintos y sin repetir usando \"source\":\"download\" (poniendo SOLO el artista principal en \"artist\").");
        }
        else if (uniqueFound < 20)
        {
            outInventorySummary += juce::String::fromUTF8("Coincidencias locales únicas encontradas = ") + juce::String(uniqueFound)
                                + juce::String::fromUTF8(" (listadas abajo). Usa TODAS esas ") + juce::String(uniqueFound)
                                + juce::String::fromUTF8(" pistas locales y completa ") + juce::String(20 - uniqueFound)
                                + juce::String::fromUTF8(" éxitos distintos más con \"source\":\"download\" para llegar al mínimo de 20 canciones en el bloque.");
        }
        else
        {
            outInventorySummary += juce::String::fromUTF8("Coincidencias locales únicas disponibles = ") + juce::String(uniqueFound)
                                + juce::String::fromUTF8(" (suficientes en disco duro para armar un bloque de 20+ canciones SIN descargar).");
        }
    }
    else
    {
        outInventorySummary += juce::String::fromUTF8("Muestra aleatoria variada lista abajo (") + juce::String(uniqueFound) + " pistas únicas).";
    }

    return result;
}

void MainComponent::postChatNotification(const juce::String& text)
{
    ChatMessage msg;
    msg.id = juce::Uuid().toString();
    msg.role = "model";
    msg.text = text;
    msg.timestampMs = juce::Time::currentTimeMillis();
    msg.isError = false;
    AIService::addChatMessage(msg);
    chatPanel.reloadHistory();
}

void MainComponent::handleChatAction(const juce::String& actionName, const juce::var& params)
{
    auto act = actionName.trim().toLowerCase();

    if (act == "schedule_program" || act == "prepare_session" || act == "play_session")
    {
        auto allLocal = library.allLocalTrackItems();
        auto modeStr = params["mode"].toString().trim().toLowerCase();
        const bool replaceMode = (modeStr == "replace" || modeStr == "clear");
        if (replaceMode)
        {
            scheduledBlocks.clear();
            currentBlockIndex = -1;
        }
        const size_t firstNewBlockIdx = scheduledBlocks.size();

        // Track normalized titles already in queue (when appending) or already added in this batch
        // so the exact same song is NEVER repeated across blocks or folders!
        std::unordered_set<juce::String> usedTitleKeys;
        if (!replaceMode)
        {
            for (const auto& q : library.getAutomixQueue())
            {
                auto tk = normalizeTrackTitleKey(q.title);
                if (tk.length() >= 4)
                    usedTitleKeys.insert(tk);
            }
        }

        auto blocksVar = params["blocks"];
        if (blocksVar.isArray())
        {
            for (int b = 0; b < blocksVar.size(); ++b)
            {
                auto bObj = blocksVar[b];
                if (!bObj.isObject())
                    continue;

                ScheduledBlock blk;
                blk.name = bObj["name"].toString().trim();
                if (blk.name.isEmpty())
                    blk.name = "Bloque " + juce::String(b + 1);
                blk.durationMin = bObj.hasProperty("durationMin") ? (int)bObj["durationMin"] : 60;
                bool hadDownloadRequests = false;

                auto tracksVar = bObj["tracks"];
                if (tracksVar.isArray())
                {
                    for (int t = 0; t < tracksVar.size(); ++t)
                    {
                        auto tObj = tracksVar[t];
                        if (!tObj.isObject())
                            continue;

                        auto src = tObj["source"].toString().trim().toLowerCase();
                        auto reqTitle = tObj["title"].toString().trim();
                        auto reqArtist = tObj["artist"].toString().trim();

                        auto reqTitleKey = normalizeTrackTitleKey(reqTitle);
                        if (reqTitleKey.length() >= 4 && usedTitleKeys.count(reqTitleKey) > 0)
                            continue; // Already queued or already in this block!

                        bool resolvedLocal = false;
                        // 1. Exact index match from catalog (when source is local)
                        if (src != "youtube" && src != "download" && tObj.hasProperty("index"))
                        {
                            int idx = (int)tObj["index"];
                            if (idx >= 0 && idx < (int)allLocal.size())
                            {
                                TrackItem item = allLocal[static_cast<size_t>(idx)];
                                auto itemKey = normalizeTrackTitleKey(item.title);
                                if (itemKey.length() < 4 || usedTitleKeys.insert(itemKey).second)
                                {
                                    item.played = false;
                                    item.blockName = blk.name;
                                    blk.tracks.push_back(std::move(item));
                                    resolvedLocal = true;
                                }
                                else
                                {
                                    resolvedLocal = true; // duplicate skipped
                                }
                            }
                        }

                        // 2. Always check local library by normalized title (even if Gemini marked "download"!)
                        // so we NEVER download a song that already exists in Musica1 / Music / RadioPatiperro
                        if (!resolvedLocal && reqTitleKey.length() >= 4)
                        {
                            auto normArtist = normalizeTrackTitleKey(reqArtist);
                            for (const auto& loc : allLocal)
                            {
                                auto locTitleKey = normalizeTrackTitleKey(loc.title);
                                auto locArtistKey = normalizeTrackTitleKey(loc.artist + " " + loc.folder);
                                bool titleHit = (locTitleKey == reqTitleKey)
                                    || (reqTitleKey.length() >= 7 && locTitleKey.contains(reqTitleKey));
                                bool artistHit = normArtist.isEmpty() || locArtistKey.contains(normArtist)
                                    || (normArtist.length() >= 4 && locArtistKey.contains(normArtist.substring(0, 4)));
                                if (titleHit && artistHit)
                                {
                                    if (usedTitleKeys.insert(locTitleKey).second)
                                    {
                                        TrackItem item = loc;
                                        item.played = false;
                                        item.blockName = blk.name;
                                        blk.tracks.push_back(std::move(item));
                                    }
                                    resolvedLocal = true;
                                    break;
                                }
                            }
                        }

                        // 3. Missing locally -> download lyrics/audio-only MP3 via YouTubeDownloaderPRO
                        if (!resolvedLocal && reqTitle.isNotEmpty() && (src == "download" || src == "youtube"))
                        {
                            if (reqTitleKey.length() >= 4)
                                usedTitleKeys.insert(reqTitleKey);

                            hadDownloadRequests = true;
                            juce::Component::SafePointer<MainComponent> safeThis(this);
                            auto blkNameCopy = blk.name;
                            auto artistCopy = reqArtist.isNotEmpty() ? reqArtist : "Varios";
                            auto titleCopy = reqTitle;
                            ++pendingAiDownloads;
                            library.setQueueMessage(juce::String::fromUTF8("Descargando lírica: ") + artistCopy + " - " + titleCopy + "...");

                            YouTubeAudioDownloader::getInstance().downloadLyricsTrackAsync(
                                artistCopy,
                                titleCopy,
                                blkNameCopy,
                                [safeThis, artistCopy, titleCopy, blkNameCopy](const juce::File& mp3File, bool ok, const juce::String& errMsg) {
                                    if (safeThis == nullptr)
                                        return;

                                    safeThis->pendingAiDownloads = juce::jmax(0, safeThis->pendingAiDownloads - 1);

                                    if (!ok || !mp3File.existsAsFile())
                                    {
                                        safeThis->postChatNotification(juce::String::fromUTF8("⚠️ No se pudo descargar \"")
                                                                       + artistCopy + " - " + titleCopy + "\": " + errMsg);
                                        return;
                                    }

                                    double realDuration = 0.0;
                                    if (std::unique_ptr<juce::AudioFormatReader> rdr(safeThis->audioEngine.getFormatManager().createReaderFor(mp3File)); rdr != nullptr && rdr->sampleRate > 0.0)
                                        realDuration = (double)rdr->lengthInSamples / rdr->sampleRate;

                                    auto primaryFolder = mp3File.getParentDirectory().getFileName();
                                    safeThis->library.addTrack(mp3File, primaryFolder, mp3File.getParentDirectory().getFullPathName(), false);

                                    TrackItem dlItem;
                                    dlItem.id = "dl_" + juce::String(juce::Time::currentTimeMillis());
                                    dlItem.title = titleCopy;
                                    dlItem.artist = primaryFolder.isNotEmpty() ? primaryFolder : artistCopy;
                                    dlItem.duration = realDuration;
                                    dlItem.file = mp3File;
                                    dlItem.folder = primaryFolder;
                                    dlItem.rootFolderPath = mp3File.getParentDirectory().getFullPathName();
                                    dlItem.blockName = blkNameCopy;
                                    dlItem.played = false;

                                    // Attach to the matching ScheduledBlock so the block displays real track count & duration!
                                    for (auto& sb : safeThis->scheduledBlocks)
                                    {
                                        if (sb.name == blkNameCopy)
                                        {
                                            bool dupInBlock = false;
                                            auto dlKey = normalizeTrackTitleKey(dlItem.title);
                                            for (const auto& existing : sb.tracks)
                                                if (existing.file == dlItem.file || (dlKey.length() >= 4 && normalizeTrackTitleKey(existing.title) == dlKey))
                                                { dupInBlock = true; break; }
                                            if (!dupInBlock)
                                                sb.tracks.push_back(dlItem);
                                            break;
                                        }
                                    }

                                    safeThis->library.addToAutomixQueue({ dlItem });
                                    safeThis->postChatNotification(juce::String::fromUTF8("✅ Descarga lista (lírica/audio): ")
                                                                   + dlItem.artist + " - " + titleCopy
                                                                   + juce::String::fromUTF8(" — guardada en ") + mp3File.getParentDirectory().getFullPathName()
                                                                   + juce::String::fromUTF8(" y añadida a la cola."));

                                    if (!safeThis->automixActive)
                                    {
                                        safeThis->startAutomix(safeThis->library.getAutomixQueue());
                                    }
                                    else
                                    {
                                        safeThis->automixPlaylist = safeThis->library.getAutomixQueue();
                                    }

                                    if (safeThis->pendingAiDownloads == 0)
                                    {
                                        safeThis->postChatNotification(juce::String::fromUTF8("🎉 ¡Listo! Todas las descargas solicitadas han terminado y están ordenadas en tu biblioteca y cola de Radio Patiperro Power by DZL."));
                                    }
                                });
                        }
                    }
                }

                if (!blk.tracks.empty() || hadDownloadRequests)
                    scheduledBlocks.push_back(std::move(blk));
            }
        }

        if (firstNewBlockIdx < scheduledBlocks.size())
        {
            const auto& firstNewBlk = scheduledBlocks[firstNewBlockIdx];
            bool autoplay = !params.hasProperty("autoplay") || (bool)params["autoplay"];

            if ((replaceMode || library.getAutomixQueue().empty()) && !firstNewBlk.tracks.empty())
            {
                currentBlockIndex = (int)firstNewBlockIdx;
                library.setAutomixQueue(firstNewBlk.tracks);
                if (autoplay)
                    startAutomix(firstNewBlk.tracks);
            }
            else
            {
                // APPEND mode: preserve existing queue & playing track, append all new unique local tracks!
                std::vector<TrackItem> toAppend;
                for (size_t bi = firstNewBlockIdx; bi < scheduledBlocks.size(); ++bi)
                {
                    for (const auto& t : scheduledBlocks[bi].tracks)
                        toAppend.push_back(t);
                }
                if (!toAppend.empty())
                {
                    library.addToAutomixQueue(toAppend);
                    if (automixActive)
                    {
                        automixPlaylist = library.getAutomixQueue();
                    }
                    else if (autoplay)
                    {
                        startAutomix(library.getAutomixQueue());
                    }
                }
            }
            return;
        }
    }
    else if (act == "queue_greeting" || act == "saludo" || act == "send_greeting")
    {
        auto greetingText = params["text"].toString().trim();
        auto greetingTitle = params["title"].toString().trim();
        if (greetingTitle.isEmpty())
            greetingTitle = juce::String::fromUTF8("🎤 Saludo Radio Patiperro");

        if (greetingText.isNotEmpty())
        {
            juce::Component::SafePointer<MainComponent> safeThis(this);
            postChatNotification(juce::String::fromUTF8("🎤 Generando audio de saludo gratis para Radio Patiperro..."));

            RadioAutomationController::synthesizeVoiceoverAsync(
                greetingText,
                [safeThis, greetingTitle](const juce::File& wavFile, bool ok) {
                    if (safeThis == nullptr)
                        return;
                    if (!ok || !wavFile.existsAsFile())
                    {
                        safeThis->postChatNotification(juce::String::fromUTF8("⚠️ No se pudo generar el audio del saludo."));
                        return;
                    }

                    double dur = 5.0;
                    if (std::unique_ptr<juce::AudioFormatReader> rdr(safeThis->audioEngine.getFormatManager().createReaderFor(wavFile)); rdr != nullptr && rdr->sampleRate > 0.0)
                        dur = (double)rdr->lengthInSamples / rdr->sampleRate;

                    TrackItem greetItem;
                    greetItem.id = "greet_" + juce::String(juce::Time::currentTimeMillis());
                    greetItem.title = greetingTitle;
                    greetItem.artist = "Locutor Radio Patiperro";
                    greetItem.duration = dur;
                    greetItem.file = wavFile;
                    greetItem.folder = "Saludos";
                    greetItem.blockName = juce::String::fromUTF8("🎤 SALUDO");
                    greetItem.bpm = 0.0;
                    greetItem.key = "VOZ";
                    greetItem.played = false;

                    int insertIdx = safeThis->library.insertNextInAutomixQueue(greetItem);
                    if (safeThis->automixActive)
                    {
                        if (insertIdx >= 0 && insertIdx <= (int)safeThis->automixPlaylist.size())
                            safeThis->automixPlaylist.insert(safeThis->automixPlaylist.begin() + insertIdx, greetItem);
                        else
                            safeThis->automixPlaylist.push_back(greetItem);

                        // Preload greeting right into the free deck so it plays next!
                        int freeDeck = (safeThis->automixActiveDeck == 0) ? 1 : 0;
                        if (!safeThis->automixTransitioning)
                            safeThis->loadTrackItemIntoDeck(freeDeck, greetItem, false);
                    }
                    else
                    {
                        safeThis->startAutomix(safeThis->library.getAutomixQueue());
                    }

                    safeThis->postChatNotification(juce::String::fromUTF8("✅ Saludo listo y en cola como siguiente pista: \"")
                                                   + greetingTitle + "\" (" + juce::String((int)std::round(dur)) + "s).");
                });
        }
        return;
    }
    else if (act == "organize_downloads" || act == "sort_library")
    {
        library.organizeDownloadsLibraryAsync();
        return;
    }
    else if (act == "identify_unknown_tracks" || act == "recognize_tracks")
    {
        int maxCount = params.hasProperty("maxCount") ? juce::jlimit(1, 50, (int)params["maxCount"]) : 15;
        library.identifyUnknownTracksAsync(maxCount);
        return;
    }
    else if (act == "suggest_tracks" || act == "list_tracks")
    {
        auto allLocal = library.allLocalTrackItems();
        auto heading = params["heading"].toString().trim();
        if (heading.isEmpty())
            heading = juce::String::fromUTF8("Canciones encontradas en tu disco duro (elige las que quieras):");

        juce::Array<juce::var> resolvedArr;
        std::unordered_set<juce::String> seenPaths;
        auto tracksVar = params["tracks"];
        if (tracksVar.isArray())
        {
            for (int t = 0; t < tracksVar.size(); ++t)
            {
                auto tObj = tracksVar[t];
                if (!tObj.isObject()) continue;

                TrackItem matched;
                bool ok = false;
                if (tObj.hasProperty("index"))
                {
                    int idx = (int)tObj["index"];
                    if (idx >= 0 && idx < (int)allLocal.size())
                    {
                        matched = allLocal[static_cast<size_t>(idx)];
                        ok = true;
                    }
                }
                if (!ok)
                {
                    auto reqTitleKey = normalizeTrackTitleKey(tObj["title"].toString());
                    if (reqTitleKey.length() >= 4)
                    {
                        for (const auto& loc : allLocal)
                        {
                            if (normalizeTrackTitleKey(loc.title) == reqTitleKey)
                            {
                                matched = loc;
                                ok = true;
                                break;
                            }
                        }
                    }
                }
                if (ok && matched.file.existsAsFile() && seenPaths.insert(matched.file.getFullPathName().toLowerCase()).second)
                {
                    auto* o = new juce::DynamicObject();
                    o->setProperty("t", matched.title);
                    o->setProperty("a", matched.artist);
                    o->setProperty("f", matched.folder);
                    o->setProperty("p", matched.file.getFullPathName());
                    resolvedArr.add(juce::var(o));
                }
            }
        }

        if (!resolvedArr.isEmpty())
        {
            ChatMessage pickMsg;
            pickMsg.id = juce::Uuid().toString();
            pickMsg.role = "model";
            pickMsg.text = juce::String::fromUTF8("🎵 ") + heading + " (" + juce::String(resolvedArr.size()) + juce::String::fromUTF8(" temas listos para elegir)");
            pickMsg.timestampMs = juce::Time::currentTimeMillis();
            pickMsg.suggestedTracks = resolvedArr;
            AIService::addChatMessage(pickMsg);
            chatPanel.reloadHistory();
        }
        return;
    }
    else if (act == "play_varied" || act == "auto_dj")
    {
        int count = params.hasProperty("count") ? juce::jlimit(5, 50, (int)params["count"]) : 20;
        scheduledBlocks.clear();
        currentBlockIndex = -1;
        startVariedAutoDjMix(count);
        return;
    }

    // Delegate transport/radio/voiceover commands to RadioAutomationController
    auto* wrapper = new juce::DynamicObject();
    wrapper->setProperty("action", actionName);
    wrapper->setProperty("params", params);
    if (auto cmd = RadioCommand::fromJson(juce::var(wrapper)))
        radioAutomation.enqueueCommand(*cmd);
}

void MainComponent::openSettings(int targetTab)
{
    if (settingsWindow != nullptr)
    {
        if (auto* content = dynamic_cast<SettingsModalComponent*>(settingsWindow->getContentComponent()))
            content->setActiveTab(targetTab);

        settingsWindow->toFront(true);
        return;
    }

    auto* modal = new SettingsModalComponent(audioEngine, midiManager, targetTab);
    juce::DialogWindow::LaunchOptions opt;
    opt.dialogTitle = LanguageManager::trUtf8("Preferencias de DiscNativePro", "DiscNativePro Preferences");
    opt.dialogBackgroundColour = juce::Colour::fromRGB(26, 29, 38);
    opt.content.setOwned(modal);
    opt.resizable = false;
    opt.useNativeTitleBar = true;
    opt.escapeKeyTriggersCloseButton = true;
    settingsWindow = opt.launchAsync();

    modal->onDownloadsFolderChanged = [this]() {
        library.scanDownloadsFolder();
    };

    modal->onUpdateAvailabilityChanged = [this](bool available) {
        topBar.setUpdateAvailable(available);
    };

    modal->onClose = [this]() {
        if (settingsWindow != nullptr)
        {
            settingsWindow->closeButtonPressed();
        }
    };
}

void MainComponent::scheduleUpdateCheck()
{
    // ponytail: diferido 3s para no competir con el arranque del motor de audio;
    // un solo chequeo por lanzamiento (la API anónima permite 60 req/h).
    // Solo enciende el badge: el diálogo nace del clic (orden de ventanas sano,
    // imposible que quede escondido detrás como fantasma).
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::Timer::callAfterDelay(3000, [safeThis]() {
        if (safeThis == nullptr)
            return;
        UpdateService::checkForUpdatesAsync([safeThis](const UpdateInfo& info) {
            if (safeThis == nullptr || !info.available)
                return;
            safeThis->pendingUpdate = info;
            safeThis->topBar.setUpdateAvailable(true);
        });
    });
}
