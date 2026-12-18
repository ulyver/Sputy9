#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../services/AIService.h"
#include "../services/LanguageManager.h"
#include "DjButton.h"
#include "LucideIcons.h"
#include <vector>
#include <functional>

class ChatComponent : public juce::Component,
                      public juce::Timer,
                      public LanguageManager::Listener
{
public:
    ChatComponent();
    ~ChatComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void timerCallback() override;
    void languageChanged() override;
    void refreshLanguage();

    // Context from currently active deck or player
    void updateActiveTrackContext(const CurrentTrackContext& ctx);

    // Callbacks
    std::function<void()> onClose;
    std::function<void(int targetTab)> onOpenSettings;
    std::function<void(const juce::String& actionName, const juce::var& params)> onActionProposed;
    std::function<std::vector<CandidateTrackInfo>(const juce::String& userPrompt, juce::String& outInventorySummary)> onRequestLibraryCatalog;

    // Send a message directly or from the input editor
    void sendMessage(const juce::String& textToSend = {});
    void reloadHistory();
    void clearHistory();

private:
    CurrentTrackContext activeContext;
    bool isWaitingForResponse { false };
    float animationPhase { 0.0f };

    // --- Header ---
    juce::Label titleLabel;
    juce::ComboBox modelCombo;
    DjButton settingsBtn;
    DjButton clearBtn;
    DjButton closeBtn;

    // --- Quick suggestions ---
    DjButton chipEnergyBtn;
    DjButton chipSessionBtn;
    DjButton chipHarmonicBtn;
    DjButton chipRadioBtn;

    // --- Conversation Viewport ---
    class MessageListContainer;
    std::unique_ptr<MessageListContainer> listContainer;
    juce::Viewport viewport;

    // --- Footer Input ---
    juce::TextEditor inputEditor;
    DjButton sendBtn;

    // Unconfigured API Key Banner
    bool isKeyMissing { false };
    juce::Label missingKeyLabel;
    DjButton configureKeyBtn;

    void refreshModelCombo();
    void scrollToBottom();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChatComponent)
};
