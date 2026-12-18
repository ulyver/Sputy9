#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <vector>

enum class RadioCommandType
{
    NextTrack,
    Crossfade,
    TriggerVoiceover,
    StartRadio,
    StopRadio,
    UpdateMetadata,
    ChatPrompt,
    QueueGreeting,
    PlayVaried,
    DeleteQueueItem,
    SetAutoRemove,
    MoveQueueNext,
    ReorderBlock,
    PlayQueueTrack,
    ReorderQueueItem,
    DeleteBlock,
    EditBlockTrack,
    LibraryTrackAction,
    ShuffleQueue,
    CreateBlock,
    PlayBlock,
    AddLibraryTrackToBlock,
    OrganizeDownloads,
    DownloadYoutubeTrack
};

struct RadioTrackMetadata
{
    int deckIndex { 0 };
    juce::String title;
    juce::String artist;
    double bpm { 0.0 };
    juce::String key;
    double durationSeconds { 0.0 };
    double positionSeconds { 0.0 };
    bool isPlaying { false };

    double getRemainingSeconds() const
    {
        return juce::jmax(0.0, durationSeconds - positionSeconds);
    }

    juce::var toJson() const;
};

struct RadioLiveState
{
    RadioTrackMetadata deck1;
    RadioTrackMetadata deck2;
    int activeDeck { 0 };
    float crossfader { 0.0f };
    bool radioStreaming { false };
    bool radioConnected { false };
    juce::String radioStatus { "OFFLINE" };
    double radioUptimeSeconds { 0.0 };
    bool automixActive { false };
    bool autoRemovePlayed { false };
    double queueTotalSeconds { 0.0 };
    juce::var queueJson;
    juce::var blocksJson;

    juce::var toJson() const;
};

struct RadioCommand
{
    RadioCommandType type { RadioCommandType::NextTrack };
    juce::String id;
    juce::String reason;

    // Parameters
    int targetDeck { -1 };           // -1 = auto (inactive deck), 0 = Deck 1, 1 = Deck 2
    double durationSeconds { 4.0 };  // Crossfade duration
    int voiceoverSlot { 7 };         // SamplerBank slot (0..7)
    juce::String voiceoverFile;      // Optional path to WAV/MP3/OGG jingle/voiceover
    juce::String voiceoverText;      // Optional TTS text for AI radio announcer
    bool duckMusic { true };         // Smoothly duck music during voiceover
    juce::String trackQuery;         // Optional search/title hint for NextTrack
    juce::String metadataArtist;     // Optional manual metadata update
    juce::String metadataTitle;
    juce::String chatText;           // Remote Gemini chat prompt
    juce::String greetingTitle;      // Remote voice greeting title
    int queueIndex { -1 };           // Delete / Move queue item index
    int fromIndex { -1 };            // Reorder block source index
    int toIndex { -1 };              // Reorder block destination index
    bool boolFlag { false };         // Generic boolean flag (e.g. autoRemove)

    static std::optional<RadioCommand> fromJson(const juce::var& json);
    static juce::String typeToString(RadioCommandType t);
};

/**
 * AI Radio Automation Controller.
 *
 * Bridges AI agents (internal Gemini Chat or external automation scripts via JSON IPC)
 * with DiscNativePro's DJ engine. Validates and queues structured commands:
 *   - NextTrack ("next_track")
 *   - Crossfade ("crossfade")
 *   - TriggerVoiceover ("trigger_voiceover")
 *   - StartRadio / StopRadio ("start_radio" / "stop_radio")
 *   - UpdateMetadata ("update_metadata")
 *
 * Thread-safe: enqueueCommand() may be called from any thread.
 * processPendingCommands() is called on the JUCE Message Thread.
 */
class RadioAutomationController
{
public:
    struct Callbacks
    {
        std::function<void(const RadioCommand&)> onNextTrack;
        std::function<void(const RadioCommand&)> onCrossfade;
        std::function<void(const RadioCommand&)> onTriggerVoiceover;
        std::function<void(const RadioCommand&)> onStartRadio;
        std::function<void(const RadioCommand&)> onStopRadio;
        std::function<void(const RadioCommand&)> onUpdateMetadata;
        std::function<void(const RadioCommand&)> onChatPrompt;
        std::function<void(const RadioCommand&)> onQueueGreeting;
        std::function<void(const RadioCommand&)> onPlayVaried;
        std::function<void(const RadioCommand&)> onDeleteQueueItem;
        std::function<void(const RadioCommand&)> onSetAutoRemove;
        std::function<void(const RadioCommand&)> onMoveQueueNext;
        std::function<void(const RadioCommand&)> onReorderBlock;
        std::function<void(const RadioCommand&)> onPlayQueueTrack;
        std::function<void(const RadioCommand&)> onReorderQueueItem;
        std::function<void(const RadioCommand&)> onDeleteBlock;
        std::function<void(const RadioCommand&)> onEditBlockTrack;
        std::function<void(const RadioCommand&)> onLibraryTrackAction;
        std::function<void(const RadioCommand&)> onShuffleQueue;
        std::function<void(const RadioCommand&)> onCreateBlock;
        std::function<void(const RadioCommand&)> onPlayBlock;
        std::function<void(const RadioCommand&)> onAddLibraryTrackToBlock;
        std::function<void(const RadioCommand&)> onOrganizeDownloads;
        std::function<void(const RadioCommand&)> onDownloadYoutubeTrack;
    };

    RadioAutomationController();

    void setCallbacks(Callbacks cb) { callbacks = std::move(cb); }

    // Programmatic command injection (thread-safe)
    void enqueueCommand(const RadioCommand& cmd);
    bool enqueueFromJsonString(const juce::String& jsonText);

    // Called periodically on the JUCE Message Thread (e.g. 30 Hz timer)
    void processPendingCommands();

    // Publishes live deck metadata & radio status to %APPDATA%/DiscNativePro/ai_radio_state.json
    // and polls %APPDATA%/DiscNativePro/ai_radio_commands.json for external AI agent commands.
    void updateLiveStateAndPollBridge(const RadioLiveState& state);

    // Automatic metadata-based rule evaluation (e.g., auto-crossfade before track ends)
    void setAutoRadioEnabled(bool enabled) { autoRadioEnabled = enabled; }
    bool isAutoRadioEnabled() const { return autoRadioEnabled; }

    static juce::File getStateBridgeFile();
    static juce::File getCommandBridgeFile();

    // Synthesize Spanish TTS voiceover to WAV asynchronously (Windows SAPI) and callback on Message Thread
    static void synthesizeVoiceoverAsync(const juce::String& text,
                                         std::function<void(const juce::File& wavFile, bool ok)> onReady);

private:
    void pollExternalCommandFile();

    Callbacks callbacks;
    std::mutex queueMutex;
    std::queue<RadioCommand> commandQueue;

    bool autoRadioEnabled { false };
    juce::int64 lastStatePublishMs { 0 };
    juce::int64 lastBridgePollMs { 0 };
};
