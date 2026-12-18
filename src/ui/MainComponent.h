#pragma once

#include "../audio/AudioEngine.h"
#include "../midi/MidiManager.h"
#include "TopBarComponent.h"
#include "DeckComponent.h"
#include "MixerComponent.h"
#include "LibraryComponent.h"
#include "FxPanelComponent.h"
#include "SamplerPanelComponent.h"
#include "ChatComponent.h"
#include "../services/UpdateService.h"
#include "../services/RadioAutomationController.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

class MainComponent : public juce::Component,
                      public juce::DragAndDropContainer,
                      public juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;

    // Keyboard DJ shortcuts
    bool keyPressed(const juce::KeyPress& key) override;

    void toggleChat();
    void setChatVisible(bool visible);
    void setRadioBroadcasting(bool active);
    RadioAutomationController& getRadioAutomation() { return radioAutomation; }

private:
    AudioEngine audioEngine;
    MidiManager midiManager;

    // UI Structure matching DiscPro
    TopBarComponent topBar;
    FxPanelComponent fxPanel;
    SamplerPanelComponent samplerPanel;
    DeckComponent deck1;
    DeckComponent deck2;
    MixerComponent mixer;
    LibraryComponent library;
    ChatComponent chatPanel;

    bool isFxPanelVisible { true };
    bool isSamplerPanelVisible { false };
    bool isChatVisible { false };

    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;
    std::unique_ptr<juce::TooltipWindow> tooltipWindow;

    // Automix orchestration state
    std::vector<TrackItem> automixPlaylist;
    int automixCurrentIndex { -1 };
    bool automixActive { false };
    int automixActiveDeck { 0 };
    bool automixTransitioning { false };
    bool smartAutomixBusy { false };
    float automixCrossfaderTarget { 0.0f };
    float automixCrossfaderStep { 0.0f };

    void startAutomix(const std::vector<TrackItem>& tracks);
    void stopAutomix();
    void automixAdvance();
    void startSmartAutomix();
    void openSettings(int targetTab = 0);

    // Update notification (GitHub Releases, once per launch)
    UpdateInfo pendingUpdate;
    void scheduleUpdateCheck();

    // Radio AI Automation & Crossfade / Voiceover state
    RadioAutomationController radioAutomation;
    bool aiCrossfadeActive { false };
    float aiCrossfadeTarget { 0.0f };
    float aiCrossfadeStep { 0.0f };
    bool voiceoverDuckingActive { false };
    float preDuckMasterVolume { 1.0f };
    int voiceoverDuckTicksRemaining { 0 };
    void setupRadioAutomationCallbacks();
    void triggerTimedCrossfade(int targetDeck, double durationSeconds);
    void triggerVoiceoverCommand(const RadioCommand& cmd);

    // Multi-block AI Program Scheduler & 24/7 Varied Fallback
    struct ScheduledBlock
    {
        juce::String name;
        int durationMin { 60 };
        std::vector<TrackItem> tracks;
    };
    std::vector<ScheduledBlock> scheduledBlocks;
    int currentBlockIndex { -1 };
    int pendingAiDownloads { 0 };
    void postChatNotification(const juce::String& text);
    void handleChatAction(const juce::String& actionName, const juce::var& params);
    void loadTrackItemIntoDeck(int deckIndex, const TrackItem& item, bool autoPlayNow);
    void playQueueTrackNow(int queueIndex);
    void startVariedAutoDjMix(int count = 20);
    std::vector<CandidateTrackInfo> buildLibraryCandidatesForPrompt(const juce::String& userPrompt, juce::String& outInventorySummary);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
