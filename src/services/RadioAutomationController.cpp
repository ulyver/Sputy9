#include "RadioAutomationController.h"
#include "../audio/AudioEngine.h"
#include <thread>

juce::var RadioTrackMetadata::toJson() const
{
    auto* obj = new juce::DynamicObject();
    obj->setProperty("deckIndex", deckIndex);
    obj->setProperty("title", title);
    obj->setProperty("artist", artist);
    obj->setProperty("bpm", bpm);
    obj->setProperty("key", key);
    obj->setProperty("durationSeconds", durationSeconds);
    obj->setProperty("positionSeconds", positionSeconds);
    obj->setProperty("remainingSeconds", getRemainingSeconds());
    obj->setProperty("isPlaying", isPlaying);
    return juce::var(obj);
}

juce::var RadioLiveState::toJson() const
{
    auto* obj = new juce::DynamicObject();
    obj->setProperty("timestampMs", juce::Time::currentTimeMillis());
    obj->setProperty("deck1", deck1.toJson());
    obj->setProperty("deck2", deck2.toJson());
    obj->setProperty("activeDeck", activeDeck);
    obj->setProperty("crossfader", crossfader);
    obj->setProperty("radioStreaming", radioStreaming);
    obj->setProperty("radioConnected", radioConnected);
    obj->setProperty("radioStatus", radioStatus);
    obj->setProperty("radioUptimeSeconds", radioUptimeSeconds);
    obj->setProperty("automixActive", automixActive);
    obj->setProperty("autoRemovePlayed", autoRemovePlayed);
    obj->setProperty("queueTotalSeconds", queueTotalSeconds);
    if (!queueJson.isVoid())
        obj->setProperty("queue", queueJson);
    if (!blocksJson.isVoid())
        obj->setProperty("scheduledBlocks", blocksJson);
    return juce::var(obj);
}

juce::String RadioCommand::typeToString(RadioCommandType t)
{
    switch (t)
    {
        case RadioCommandType::NextTrack:        return "next_track";
        case RadioCommandType::Crossfade:        return "crossfade";
        case RadioCommandType::TriggerVoiceover: return "trigger_voiceover";
        case RadioCommandType::StartRadio:       return "start_radio";
        case RadioCommandType::StopRadio:        return "stop_radio";
        case RadioCommandType::UpdateMetadata:   return "update_metadata";
        case RadioCommandType::ChatPrompt:       return "chat_prompt";
        case RadioCommandType::QueueGreeting:    return "queue_greeting";
        case RadioCommandType::PlayVaried:       return "play_varied";
        case RadioCommandType::DeleteQueueItem:  return "delete_queue_item";
        case RadioCommandType::SetAutoRemove:    return "set_auto_remove";
        case RadioCommandType::MoveQueueNext:    return "move_queue_next";
        case RadioCommandType::ReorderBlock:     return "reorder_block";
        case RadioCommandType::PlayQueueTrack:   return "play_queue_track";
        case RadioCommandType::ReorderQueueItem: return "reorder_queue_item";
        case RadioCommandType::DeleteBlock:      return "delete_block";
        case RadioCommandType::EditBlockTrack:   return "edit_block_track";
        case RadioCommandType::LibraryTrackAction: return "library_track_action";
        case RadioCommandType::ShuffleQueue:     return "shuffle_queue";
        case RadioCommandType::CreateBlock:      return "create_block";
        case RadioCommandType::PlayBlock:        return "play_block";
        case RadioCommandType::AddLibraryTrackToBlock: return "add_library_track_to_block";
        case RadioCommandType::OrganizeDownloads: return "organize_downloads";
        case RadioCommandType::DownloadYoutubeTrack: return "download_youtube_track";
    }
    return "unknown";
}

std::optional<RadioCommand> RadioCommand::fromJson(const juce::var& json)
{
    if (!json.isObject())
        return std::nullopt;

    auto action = json["action"].toString().trim().toLowerCase();
    if (action.isEmpty())
        action = json["command"].toString().trim().toLowerCase();
    if (action.isEmpty())
        return std::nullopt;

    RadioCommand cmd;
    cmd.id = json.hasProperty("id") ? json["id"].toString() : juce::Uuid().toString();

    juce::var params = json.hasProperty("params") && json["params"].isObject()
                           ? json["params"]
                           : json;

    cmd.reason = params["reason"].toString();

    if (action == "next_track" || action == "next track" || action == "next")
    {
        cmd.type = RadioCommandType::NextTrack;
        if (params.hasProperty("targetDeck")) cmd.targetDeck = (int)params["targetDeck"];
        cmd.trackQuery = params["query"].toString();
        return cmd;
    }
    if (action == "crossfade" || action == "transition" || action == "mix")
    {
        cmd.type = RadioCommandType::Crossfade;
        if (params.hasProperty("targetDeck")) cmd.targetDeck = (int)params["targetDeck"];
        if (params.hasProperty("durationSec")) cmd.durationSeconds = juce::jlimit(0.5, 30.0, (double)params["durationSec"]);
        else if (params.hasProperty("duration")) cmd.durationSeconds = juce::jlimit(0.5, 30.0, (double)params["duration"]);
        return cmd;
    }
    if (action == "trigger_voiceover" || action == "trigger voiceover" || action == "voiceover" || action == "jingle")
    {
        cmd.type = RadioCommandType::TriggerVoiceover;
        if (params.hasProperty("slot")) cmd.voiceoverSlot = juce::jlimit(0, 7, (int)params["slot"]);
        cmd.voiceoverFile = params["file"].toString().trim();
        cmd.voiceoverText = params["text"].toString().trim();
        if (params.hasProperty("duckMusic")) cmd.duckMusic = (bool)params["duckMusic"];
        return cmd;
    }
    if (action == "start_radio" || action == "radio_on")
    {
        cmd.type = RadioCommandType::StartRadio;
        return cmd;
    }
    if (action == "stop_radio" || action == "radio_off")
    {
        cmd.type = RadioCommandType::StopRadio;
        return cmd;
    }
    if (action == "update_metadata" || action == "metadata")
    {
        cmd.type = RadioCommandType::UpdateMetadata;
        cmd.metadataArtist = params["artist"].toString().trim();
        cmd.metadataTitle = params["title"].toString().trim();
        return cmd;
    }
    if (action == "chat_prompt" || action == "chat")
    {
        cmd.type = RadioCommandType::ChatPrompt;
        cmd.chatText = params["text"].toString().trim();
        return cmd;
    }
    if (action == "queue_greeting" || action == "saludo")
    {
        cmd.type = RadioCommandType::QueueGreeting;
        cmd.greetingTitle = params["title"].toString().trim();
        cmd.voiceoverText = params["text"].toString().trim();
        return cmd;
    }
    if (action == "play_varied" || action == "auto_dj")
    {
        cmd.type = RadioCommandType::PlayVaried;
        cmd.queueIndex = params.hasProperty("count") ? (int)params["count"] : 25;
        return cmd;
    }
    if (action == "delete_queue_item")
    {
        cmd.type = RadioCommandType::DeleteQueueItem;
        cmd.queueIndex = (int)params["index"];
        return cmd;
    }
    if (action == "set_auto_remove")
    {
        cmd.type = RadioCommandType::SetAutoRemove;
        cmd.boolFlag = (bool)params["enabled"];
        return cmd;
    }
    if (action == "move_queue_next")
    {
        cmd.type = RadioCommandType::MoveQueueNext;
        cmd.queueIndex = (int)params["index"];
        return cmd;
    }
    if (action == "reorder_block")
    {
        cmd.type = RadioCommandType::ReorderBlock;
        cmd.fromIndex = (int)params["fromIndex"];
        cmd.toIndex = (int)params["toIndex"];
        return cmd;
    }
    if (action == "play_queue_track")
    {
        cmd.type = RadioCommandType::PlayQueueTrack;
        cmd.queueIndex = (int)params["index"];
        return cmd;
    }
    if (action == "reorder_queue_item")
    {
        cmd.type = RadioCommandType::ReorderQueueItem;
        cmd.fromIndex = (int)params["fromIndex"];
        cmd.toIndex = (int)params["toIndex"];
        return cmd;
    }
    if (action == "delete_block")
    {
        cmd.type = RadioCommandType::DeleteBlock;
        cmd.queueIndex = (int)params["index"];
        cmd.boolFlag = !params.hasProperty("removeTracks") || (bool)params["removeTracks"];
        return cmd;
    }
    if (action == "edit_block_track")
    {
        cmd.type = RadioCommandType::EditBlockTrack;
        cmd.fromIndex = (int)params["blockIndex"];
        cmd.toIndex = (int)params["trackIndex"];
        cmd.trackQuery = params["op"].toString().trim().toLowerCase(); // "remove" or "add_from_queue"
        return cmd;
    }
    if (action == "library_track_action")
    {
        cmd.type = RadioCommandType::LibraryTrackAction;
        cmd.voiceoverFile = params["path"].toString().trim();
        cmd.trackQuery = params["mode"].toString().trim().toLowerCase(); // "play_now", "insert_next", "append"
        return cmd;
    }
    if (action == "shuffle_queue" || action == "revolver")
    {
        cmd.type = RadioCommandType::ShuffleQueue;
        return cmd;
    }
    if (action == "create_block")
    {
        cmd.type = RadioCommandType::CreateBlock;
        cmd.trackQuery = params["name"].toString().trim();
        return cmd;
    }
    if (action == "play_block")
    {
        cmd.type = RadioCommandType::PlayBlock;
        cmd.queueIndex = (int)params["index"];
        return cmd;
    }
    if (action == "add_library_track_to_block")
    {
        cmd.type = RadioCommandType::AddLibraryTrackToBlock;
        cmd.voiceoverFile = params["path"].toString().trim();
        cmd.queueIndex = params.hasProperty("blockIndex") ? (int)params["blockIndex"] : -1;
        cmd.trackQuery = params["blockName"].toString().trim();
        return cmd;
    }
    if (action == "organize_downloads" || action == "dedup_downloads")
    {
        cmd.type = RadioCommandType::OrganizeDownloads;
        return cmd;
    }
    if (action == "download_youtube_track")
    {
        cmd.type = RadioCommandType::DownloadYoutubeTrack;
        cmd.metadataArtist = params["artist"].toString().trim();
        cmd.metadataTitle = params["title"].toString().trim();
        cmd.trackQuery = params["videoId"].toString().trim(); // exact YouTube video ID!
        cmd.boolFlag = (bool)params["addToQueue"];
        return cmd;
    }

    return std::nullopt;
}

RadioAutomationController::RadioAutomationController() = default;

juce::File RadioAutomationController::getStateBridgeFile()
{
    return AudioEngine::getSettingsFile().getParentDirectory().getChildFile("ai_radio_state.json");
}

juce::File RadioAutomationController::getCommandBridgeFile()
{
    return AudioEngine::getSettingsFile().getParentDirectory().getChildFile("ai_radio_commands.json");
}

void RadioAutomationController::enqueueCommand(const RadioCommand& cmd)
{
    std::lock_guard<std::mutex> lock(queueMutex);
    commandQueue.push(cmd);
}

bool RadioAutomationController::enqueueFromJsonString(const juce::String& jsonText)
{
    auto parsed = juce::JSON::parse(jsonText);
    if (parsed.isArray())
    {
        bool any = false;
        for (int i = 0; i < parsed.size(); ++i)
        {
            if (auto cmd = RadioCommand::fromJson(parsed[i]))
            {
                enqueueCommand(*cmd);
                any = true;
            }
        }
        return any;
    }

    if (auto cmd = RadioCommand::fromJson(parsed))
    {
        enqueueCommand(*cmd);
        return true;
    }
    return false;
}

void RadioAutomationController::processPendingCommands()
{
    std::vector<RadioCommand> batch;
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        while (!commandQueue.empty())
        {
            batch.push_back(std::move(commandQueue.front()));
            commandQueue.pop();
        }
    }

    for (const auto& cmd : batch)
    {
        DBG("[RadioAutomation] Executing command: " << RadioCommand::typeToString(cmd.type)
            << (cmd.reason.isNotEmpty() ? (" | Reason: " + cmd.reason) : ""));

        switch (cmd.type)
        {
            case RadioCommandType::NextTrack:
                if (callbacks.onNextTrack) callbacks.onNextTrack(cmd);
                break;
            case RadioCommandType::Crossfade:
                if (callbacks.onCrossfade) callbacks.onCrossfade(cmd);
                break;
            case RadioCommandType::TriggerVoiceover:
                if (callbacks.onTriggerVoiceover) callbacks.onTriggerVoiceover(cmd);
                break;
            case RadioCommandType::StartRadio:
                if (callbacks.onStartRadio) callbacks.onStartRadio(cmd);
                break;
            case RadioCommandType::StopRadio:
                if (callbacks.onStopRadio) callbacks.onStopRadio(cmd);
                break;
            case RadioCommandType::UpdateMetadata:
                if (callbacks.onUpdateMetadata) callbacks.onUpdateMetadata(cmd);
                break;
            case RadioCommandType::ChatPrompt:
                if (callbacks.onChatPrompt) callbacks.onChatPrompt(cmd);
                break;
            case RadioCommandType::QueueGreeting:
                if (callbacks.onQueueGreeting) callbacks.onQueueGreeting(cmd);
                break;
            case RadioCommandType::PlayVaried:
                if (callbacks.onPlayVaried) callbacks.onPlayVaried(cmd);
                break;
            case RadioCommandType::DeleteQueueItem:
                if (callbacks.onDeleteQueueItem) callbacks.onDeleteQueueItem(cmd);
                break;
            case RadioCommandType::SetAutoRemove:
                if (callbacks.onSetAutoRemove) callbacks.onSetAutoRemove(cmd);
                break;
            case RadioCommandType::MoveQueueNext:
                if (callbacks.onMoveQueueNext) callbacks.onMoveQueueNext(cmd);
                break;
            case RadioCommandType::ReorderBlock:
                if (callbacks.onReorderBlock) callbacks.onReorderBlock(cmd);
                break;
            case RadioCommandType::PlayQueueTrack:
                if (callbacks.onPlayQueueTrack) callbacks.onPlayQueueTrack(cmd);
                break;
            case RadioCommandType::ReorderQueueItem:
                if (callbacks.onReorderQueueItem) callbacks.onReorderQueueItem(cmd);
                break;
            case RadioCommandType::DeleteBlock:
                if (callbacks.onDeleteBlock) callbacks.onDeleteBlock(cmd);
                break;
            case RadioCommandType::EditBlockTrack:
                if (callbacks.onEditBlockTrack) callbacks.onEditBlockTrack(cmd);
                break;
            case RadioCommandType::LibraryTrackAction:
                if (callbacks.onLibraryTrackAction) callbacks.onLibraryTrackAction(cmd);
                break;
            case RadioCommandType::ShuffleQueue:
                if (callbacks.onShuffleQueue) callbacks.onShuffleQueue(cmd);
                break;
            case RadioCommandType::CreateBlock:
                if (callbacks.onCreateBlock) callbacks.onCreateBlock(cmd);
                break;
            case RadioCommandType::PlayBlock:
                if (callbacks.onPlayBlock) callbacks.onPlayBlock(cmd);
                break;
            case RadioCommandType::AddLibraryTrackToBlock:
                if (callbacks.onAddLibraryTrackToBlock) callbacks.onAddLibraryTrackToBlock(cmd);
                break;
            case RadioCommandType::OrganizeDownloads:
                if (callbacks.onOrganizeDownloads) callbacks.onOrganizeDownloads(cmd);
                break;
            case RadioCommandType::DownloadYoutubeTrack:
                if (callbacks.onDownloadYoutubeTrack) callbacks.onDownloadYoutubeTrack(cmd);
                break;
        }
    }
}

void RadioAutomationController::updateLiveStateAndPollBridge(const RadioLiveState& state)
{
    const auto now = juce::Time::currentTimeMillis();

    // Publish live metadata & telemetry every 1000 ms for external AI agents
    if (now - lastStatePublishMs >= 1000)
    {
        lastStatePublishMs = now;
        auto stateFile = getStateBridgeFile();
        juce::TemporaryFile tmp(stateFile);
        if (tmp.getFile().replaceWithText(juce::JSON::toString(state.toJson(), true)))
            tmp.overwriteTargetFileWithTemporary();
    }

    // Poll external AI command queue file every 300 ms
    if (now - lastBridgePollMs >= 300)
    {
        lastBridgePollMs = now;
        pollExternalCommandFile();
    }
}

void RadioAutomationController::pollExternalCommandFile()
{
    auto cmdFile = getCommandBridgeFile();
    if (!cmdFile.existsAsFile())
        return;

    auto content = cmdFile.loadFileAsString().trim();
    cmdFile.deleteFile();

    if (content.isNotEmpty())
        enqueueFromJsonString(content);
}

void RadioAutomationController::synthesizeVoiceoverAsync(
    const juce::String& text,
    std::function<void(const juce::File& wavFile, bool ok)> onReady)
{
    std::thread([text, onReady]() {
        auto outDir = juce::File::getSpecialLocation(juce::File::userMusicDirectory)
                          .getChildFile("RadioPatiperro")
                          .getChildFile("_Saludos");
        outDir.createDirectory();

        auto outWav = outDir.getChildFile("saludo_" + juce::String(juce::Time::currentTimeMillis()) + ".wav");
        bool success = false;

       #if JUCE_WINDOWS
        // 1. Primary: Free local Neural Latin Spanish TTS via Piper (portable relative to exe, with scratch fallback)
        auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        juce::File piperExe = exeDir.getParentDirectory().getChildFile("tools/piper/piper/piper.exe");
        juce::File piperModel = exeDir.getParentDirectory().getChildFile("tools/piper/models/es_MX-ald-medium.onnx");
        if (!piperExe.existsAsFile())
        {
            piperExe = exeDir.getChildFile("tools/piper/piper/piper.exe");
            piperModel = exeDir.getChildFile("tools/piper/models/es_MX-ald-medium.onnx");
        }
        if (!piperExe.existsAsFile())
        {
            piperExe = juce::File("C:/Users/DZL/.gemini/antigravity/scratch/tools/piper/piper/piper.exe");
            piperModel = juce::File("C:/Users/DZL/.gemini/antigravity/scratch/tools/piper/models/es_MX-ald-medium.onnx");
        }

        if (piperExe.existsAsFile() && piperModel.existsAsFile())
        {
            auto txtFile = outDir.getChildFile("tmp_" + juce::String(juce::Time::currentTimeMillis()) + ".txt");
            txtFile.replaceWithText(text.replace("\r", " ").replace("\n", " "));

            juce::String cmdLine = "cmd /c chcp 65001 >nul && type \"" + txtFile.getFullPathName() + "\" | \""
                                 + piperExe.getFullPathName() + "\" --model \""
                                 + piperModel.getFullPathName() + "\" --output_file \""
                                 + outWav.getFullPathName() + "\"";

            juce::ChildProcess proc;
            if (proc.start(cmdLine))
            {
                proc.waitForProcessToFinish(25000);
                success = outWav.existsAsFile() && outWav.getSize() > 500;
            }
            txtFile.deleteFile();
        }
       #endif

        juce::MessageManager::callAsync([onReady, outWav, success]() {
            if (onReady)
                onReady(outWav, success);
        });
    }).detach();
}
