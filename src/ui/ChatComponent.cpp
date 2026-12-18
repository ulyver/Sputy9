#include "ChatComponent.h"
#include "DjLookAndFeel.h"
#include <juce_graphics/juce_graphics.h>

class ChatComponent::MessageListContainer : public juce::Component
{
public:
    MessageListContainer() = default;
    ~MessageListContainer() override = default;

    void setMessages(const std::vector<ChatMessage>& msgs, bool waiting, float animPhase)
    {
        messages = msgs;
        isWaiting = waiting;
        phase = animPhase;
        recalculateHeight();
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds();
        if (bounds.isEmpty())
            return;

        if (messages.empty() && !isWaiting)
        {
            // Empty state placeholder
            auto area = bounds.reduced(16, 24);
            g.setColour(juce::Colour::fromRGB(148, 163, 184));
            g.setFont(juce::FontOptions("Segoe UI", 14.0f, juce::Font::bold));
            g.drawText(juce::String::fromUTF8("🎧 ¡Bienvenido a tu DJ Inteligente!"),
                       area.removeFromTop(24), juce::Justification::centred, false);

            area.removeFromTop(8);
            g.setColour(juce::Colour::fromRGB(100, 116, 139));
            g.setFont(juce::FontOptions("Segoe UI", 12.0f, juce::Font::plain));
            juce::String desc = juce::String::fromUTF8(
                "Conversa con Gemini en tiempo real mientras utilizas el mezclador.\n\n"
                "Puedes pedirle:\n"
                "• «Prepara una sesión de una hora de música electrónica»\n"
                "• «Sube progresivamente la energía del set»\n"
                "• «Busca temas compatibles con el tono Camelot actual»\n"
                "• «Haz una presentación de radio para esta canción»\n\n"
                "Usa los botones rápidos de arriba o escribe tu propia instrucción.");
            g.drawFittedText(desc, area, juce::Justification::centredTop, 10);
            return;
        }

        int y = 8;
        int listWidth = getWidth();
        int maxBubbleWidth = juce::jlimit(200, 380, listWidth - 32);

        for (const auto& msg : messages)
        {
            bool isUser = (msg.role == "user");

            // Format timestamp (e.g. 17:42)
            juce::Time t(msg.timestampMs);
            juce::String timeStr = t.formatted("%H:%M");

            juce::Font font(juce::FontOptions("Segoe UI", 12.5f, juce::Font::plain));
            int textPadding = 12;
            int textWidthAvailable = maxBubbleWidth - (textPadding * 2);

            juce::AttributedString as;
            as.append(msg.text, font, juce::Colours::white.withAlpha(0.95f));
            as.setWordWrap(juce::AttributedString::WordWrap::byWord);

            juce::TextLayout layout;
            layout.createLayout(as, (float)textWidthAvailable);
            int textHeight = (int)layout.getHeight() + 4;

            int bubbleHeight = textHeight + 36; // 36px header + paddings
            if (msg.actionName.isNotEmpty())
                bubbleHeight += 26; // extra badge for proposed action

            int bubbleX = isUser ? (listWidth - maxBubbleWidth - 12) : 12;
            juce::Rectangle<float> bubbleRect((float)bubbleX, (float)y, (float)maxBubbleWidth, (float)bubbleHeight);

            // Draw bubble background
            if (msg.isError)
            {
                g.setColour(juce::Colour::fromRGB(69, 10, 10)); // red alert
                g.fillRoundedRectangle(bubbleRect, 8.0f);
                g.setColour(juce::Colour::fromRGB(239, 68, 68));
                g.drawRoundedRectangle(bubbleRect, 8.0f, 1.2f);
            }
            else if (isUser)
            {
                g.setColour(juce::Colour::fromRGB(12, 34, 51)); // deep blue/cyan
                g.fillRoundedRectangle(bubbleRect, 8.0f);
                g.setColour(juce::Colour::fromRGB(14, 165, 233).withAlpha(0.7f));
                g.drawRoundedRectangle(bubbleRect, 8.0f, 1.2f);
            }
            else
            {
                g.setColour(juce::Colour::fromRGB(22, 25, 35)); // metallic dark
                g.fillRoundedRectangle(bubbleRect, 8.0f);
                g.setColour(juce::Colour::fromRGB(45, 52, 70));
                g.drawRoundedRectangle(bubbleRect, 8.0f, 1.0f);
            }

            // Header bar inside bubble
            auto headerRect = bubbleRect.reduced((float)textPadding, 6.0f).removeFromTop(18.0f);

            // Name
            g.setFont(juce::FontOptions("Segoe UI", 11.0f, juce::Font::bold));
            if (isUser)
            {
                g.setColour(juce::Colour::fromRGB(56, 189, 248)); // cyan
                g.drawText(juce::String::fromUTF8("TÚ"), headerRect.removeFromLeft(36.0f), juce::Justification::centredLeft, false);
            }
            else
            {
                LucideIcons::draw(g, LucideIcons::IconType::Sparkles,
                                  juce::Rectangle<float>(headerRect.getX(), headerRect.getY() + 1.0f, 13.0f, 13.0f),
                                  juce::Colour::fromRGB(192, 132, 252), 1.5f);
                headerRect.removeFromLeft(16.0f);
                g.setColour(juce::Colour::fromRGB(192, 132, 252)); // purple/neon
                g.drawText("GEMINI DJ", headerRect.removeFromLeft(80.0f), juce::Justification::centredLeft, false);
            }

            // Timestamp (right aligned in header)
            g.setFont(juce::FontOptions("Segoe UI", 10.0f, juce::Font::plain));
            g.setColour(juce::Colour::fromRGB(148, 163, 184).withAlpha(0.7f));
            g.drawText(timeStr, headerRect, juce::Justification::centredRight, false);

            // Text layout drawing
            layout.draw(g, juce::Rectangle<float>((float)(bubbleX + textPadding), (float)(y + 26), (float)textWidthAvailable, (float)textHeight));

            // Optional Phase 3 Action Proposal Badge
            if (msg.actionName.isNotEmpty())
            {
                auto actionRect = bubbleRect.removeFromBottom(24.0f).reduced((float)textPadding, 2.0f);
                g.setColour(juce::Colour::fromRGB(30, 27, 75)); // dark indigo
                g.fillRoundedRectangle(actionRect, 4.0f);
                g.setColour(juce::Colour::fromRGB(129, 140, 248));
                g.drawRoundedRectangle(actionRect, 4.0f, 1.0f);

                g.setFont(juce::FontOptions("Segoe UI", 10.5f, juce::Font::bold));
                g.setColour(juce::Colour::fromRGB(224, 231, 255));
                g.drawText(juce::String::fromUTF8("⚡ Acción propuesta: ") + msg.actionName,
                           actionRect.reduced(6.0f, 0.0f), juce::Justification::centredLeft, false);
            }


            y += bubbleHeight + 10;
        }

        // Draw animated typing/thinking indicator
        if (isWaiting)
        {
            int indWidth = 190;
            int indHeight = 32;
            juce::Rectangle<float> indRect(12.0f, (float)y, (float)indWidth, (float)indHeight);

            g.setColour(juce::Colour::fromRGB(22, 25, 35));
            g.fillRoundedRectangle(indRect, 8.0f);
            g.setColour(juce::Colour::fromRGB(168, 85, 247).withAlpha(0.6f));
            g.drawRoundedRectangle(indRect, 8.0f, 1.0f);

            // Pulsing dots
            float dotX = indRect.getX() + 14.0f;
            float dotY = indRect.getCentreY();
            for (int i = 0; i < 3; ++i)
            {
                float offset = (float)i * 0.8f;
                float alpha = 0.3f + 0.7f * std::abs(std::sin(phase + offset));
                g.setColour(juce::Colour::fromRGB(192, 132, 252).withAlpha(alpha));
                g.fillEllipse(dotX + (float)i * 12.0f, dotY - 3.5f, 7.0f, 7.0f);
            }

            g.setFont(juce::FontOptions("Segoe UI", 11.5f, juce::Font::italic));
            g.setColour(juce::Colour::fromRGB(216, 180, 254));
            g.drawText(juce::String::fromUTF8("Gemini pensando..."),
                       juce::Rectangle<float>(dotX + 42.0f, indRect.getY(), indRect.getWidth() - 56.0f, indRect.getHeight()),
                       juce::Justification::centredLeft, false);
        }
    }

    void recalculateHeight()
    {
        if (messages.empty() && !isWaiting)
        {
            setSize(getWidth(), 300);
            return;
        }

        int totalY = 16;
        int listWidth = getWidth();
        int maxBubbleWidth = juce::jlimit(200, 380, listWidth - 32);

        for (const auto& msg : messages)
        {
            juce::Font font(juce::FontOptions("Segoe UI", 12.5f, juce::Font::plain));
            int textWidthAvailable = maxBubbleWidth - 24;

            juce::AttributedString as;
            as.append(msg.text, font, juce::Colours::white);
            as.setWordWrap(juce::AttributedString::WordWrap::byWord);

            juce::TextLayout layout;
            layout.createLayout(as, (float)textWidthAvailable);
            int textHeight = (int)layout.getHeight() + 4;

            int bubbleHeight = textHeight + 36;
            if (msg.actionName.isNotEmpty())
                bubbleHeight += 26;

            totalY += bubbleHeight + 10;
        }

        if (isWaiting)
            totalY += 44;

        setSize(getWidth(), juce::jmax(300, totalY + 16));
    }

private:
    std::vector<ChatMessage> messages;
    bool isWaiting { false };
    float phase { 0.0f };
};

// ==============================================================================
// ChatComponent Implementation
// ==============================================================================

ChatComponent::ChatComponent()
{
    // --- Header ---
    titleLabel.setText(juce::String::fromUTF8("AI DJ ASSISTANT"), juce::dontSendNotification);
    titleLabel.setFont(juce::FontOptions("Segoe UI", 13.0f, juce::Font::bold));
    titleLabel.setColour(juce::Label::textColourId, juce::Colour::fromRGB(224, 231, 255));
    addAndMakeVisible(titleLabel);

    modelCombo.setTooltip(LanguageManager::trUtf8("Seleccionar modelo de IA", "Select AI model"));
    modelCombo.onChange = [this]() {
        auto provider = AIService::getProvider();
        auto chosenModel = modelCombo.getText();
        if (chosenModel.isNotEmpty())
            AIService::setModel(provider, chosenModel);
    };
    addAndMakeVisible(modelCombo);

    settingsBtn.setText(juce::String::fromUTF8("Ajustes"));
    settingsBtn.setTooltip(LanguageManager::trUtf8("Configurar API Key y Proveedor", "Configure API Key and Provider"));
    settingsBtn.onClick = [this]() {
        if (onOpenSettings)
            onOpenSettings(6); // Tab 6: IA
    };
    addAndMakeVisible(settingsBtn);

    clearBtn.setText(juce::String::fromUTF8("Limpiar"));
    clearBtn.setTooltip(LanguageManager::trUtf8("Borrar historial de conversación", "Clear chat history"));
    clearBtn.onClick = [this]() { clearHistory(); };
    addAndMakeVisible(clearBtn);

    closeBtn.setText("X");
    closeBtn.setTooltip(LanguageManager::trUtf8("Ocultar panel de chat", "Hide chat panel"));
    closeBtn.onClick = [this]() {
        if (onClose)
            onClose();
    };
    addAndMakeVisible(closeBtn);

    // --- Quick Prompts Chips ---
    chipEnergyBtn.setText(juce::String::fromUTF8("⚡ Subir energía"));
    chipEnergyBtn.setCustomColours(juce::Colour::fromRGB(24, 28, 40), juce::Colour::fromRGB(200, 210, 230),
                                  juce::Colour::fromRGB(56, 189, 248), juce::Colour::fromRGB(45, 52, 70));
    chipEnergyBtn.onClick = [this]() {
        sendMessage(juce::String::fromUTF8("Sube progresivamente la energía de la sesión con una selección potente."));
    };
    addAndMakeVisible(chipEnergyBtn);

    chipSessionBtn.setText(juce::String::fromUTF8("🎧 Set 60m"));
    chipSessionBtn.setCustomColours(juce::Colour::fromRGB(24, 28, 40), juce::Colour::fromRGB(200, 210, 230),
                                   juce::Colour::fromRGB(56, 189, 248), juce::Colour::fromRGB(45, 52, 70));
    chipSessionBtn.onClick = [this]() {
        sendMessage(juce::String::fromUTF8("Prepara una sesión de una hora de música electrónica y house con transiciones armónicas."));
    };
    addAndMakeVisible(chipSessionBtn);

    chipHarmonicBtn.setText(juce::String::fromUTF8("🔥 Mezcla armónica"));
    chipHarmonicBtn.setCustomColours(juce::Colour::fromRGB(24, 28, 40), juce::Colour::fromRGB(200, 210, 230),
                                    juce::Colour::fromRGB(56, 189, 248), juce::Colour::fromRGB(45, 52, 70));
    chipHarmonicBtn.onClick = [this]() {
        sendMessage(juce::String::fromUTF8("Analiza la pista en reproducción y sugiere temas para mezcla armónica en rueda Camelot."));
    };
    addAndMakeVisible(chipHarmonicBtn);

    chipRadioBtn.setText(juce::String::fromUTF8("📻 Locución"));
    chipRadioBtn.setCustomColours(juce::Colour::fromRGB(24, 28, 40), juce::Colour::fromRGB(200, 210, 230),
                                 juce::Colour::fromRGB(56, 189, 248), juce::Colour::fromRGB(45, 52, 70));
    chipRadioBtn.onClick = [this]() {
        sendMessage(juce::String::fromUTF8("Genera una presentación breve y enérgica de radio para el set actual."));
    };
    addAndMakeVisible(chipRadioBtn);

    // --- Message Viewport ---
    listContainer = std::make_unique<MessageListContainer>();
    viewport.setViewedComponent(listContainer.get(), false);
    viewport.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport);

    // --- Input Editor & Send Button ---
    inputEditor.setMultiLine(true);
    inputEditor.setReturnKeyStartsNewLine(false);
    inputEditor.setTextToShowWhenEmpty(juce::String::fromUTF8("Habla con Gemini: «Prepara un set de 60 min», «Pon temas similares»..."),
                                       juce::Colour::fromRGB(100, 116, 139));
    inputEditor.setColour(juce::TextEditor::backgroundColourId, juce::Colour::fromRGB(18, 21, 30));
    inputEditor.setColour(juce::TextEditor::textColourId, juce::Colours::white);
    inputEditor.setColour(juce::TextEditor::outlineColourId, juce::Colour::fromRGB(45, 52, 70));
    inputEditor.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour::fromRGB(14, 165, 233));
    inputEditor.onReturnKey = [this]() { sendMessage(); };
    addAndMakeVisible(inputEditor);

    sendBtn.setText(juce::String::fromUTF8("Enviar"));
    sendBtn.setCustomColours(juce::Colour::fromRGB(14, 165, 233), juce::Colours::white,
                             juce::Colours::white, juce::Colour::fromRGB(2, 132, 199));
    sendBtn.onClick = [this]() { sendMessage(); };
    addAndMakeVisible(sendBtn);

    // Missing key alert banner
    missingKeyLabel.setText(juce::String::fromUTF8("⚠️ API Key de Gemini no configurada."), juce::dontSendNotification);
    missingKeyLabel.setColour(juce::Label::textColourId, juce::Colour::fromRGB(251, 191, 36));
    missingKeyLabel.setFont(juce::FontOptions("Segoe UI", 11.5f, juce::Font::plain));
    addChildComponent(missingKeyLabel);

    configureKeyBtn.setText(juce::String::fromUTF8("Configurar"));
    configureKeyBtn.setCustomColours(juce::Colour::fromRGB(245, 158, 11), juce::Colours::black,
                                    juce::Colours::black, juce::Colour::fromRGB(217, 119, 6));
    configureKeyBtn.onClick = [this]() {
        if (onOpenSettings)
            onOpenSettings(6);
    };
    addChildComponent(configureKeyBtn);

    refreshModelCombo();
    reloadHistory();

    LanguageManager::getInstance().addListener(this);
    startTimerHz(30); // 30 FPS timer for smooth thinking animation
}

ChatComponent::~ChatComponent()
{
    stopTimer();
    LanguageManager::getInstance().removeListener(this);
}

void ChatComponent::languageChanged()
{
    refreshLanguage();
}

void ChatComponent::refreshLanguage()
{
    settingsBtn.setTooltip(LanguageManager::trUtf8("Configurar API Key y Proveedor", "Configure API Key and Provider"));
    clearBtn.setTooltip(LanguageManager::trUtf8("Borrar historial de conversación", "Clear chat history"));
    closeBtn.setTooltip(LanguageManager::trUtf8("Ocultar panel de chat", "Hide chat panel"));
    repaint();
}

void ChatComponent::updateActiveTrackContext(const CurrentTrackContext& ctx)
{
    activeContext = ctx;
}

void ChatComponent::refreshModelCombo()
{
    modelCombo.clear(juce::dontSendNotification);
    auto provider = AIService::getProvider();
    auto models = AIService::getAvailableModels(provider);
    auto currentModel = AIService::getModel(provider);

    int selectedId = 1;
    for (int i = 0; i < models.size(); ++i)
    {
        modelCombo.addItem(models[i], i + 1);
        if (models[i] == currentModel)
            selectedId = i + 1;
    }
    modelCombo.setSelectedId(selectedId, juce::dontSendNotification);
}

void ChatComponent::timerCallback()
{
    if (isWaitingForResponse)
    {
        animationPhase += 0.15f;
        if (animationPhase > 6.28318f)
            animationPhase -= 6.28318f;

        if (listContainer)
            listContainer->setMessages(AIService::getChatHistory(), true, animationPhase);
    }

    bool configured = AIService::isConfigured();
    if (configured != !isKeyMissing)
    {
        isKeyMissing = !configured;
        missingKeyLabel.setVisible(isKeyMissing);
        configureKeyBtn.setVisible(isKeyMissing);
        resized();
    }
}

void ChatComponent::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();

    // Dark sleek container background #0c0d12
    g.fillAll(juce::Colour::fromRGB(12, 13, 18));

    // Left border separator (separating chat from decks/mixer)
    g.setColour(juce::Colour::fromRGB(32, 36, 48));
    g.drawVerticalLine(0, 0.0f, bounds.getHeight());

    // Header bar separator
    g.drawHorizontalLine(44, 0.0f, bounds.getWidth());

    // Input bar top separator
    int inputSectionHeight = isKeyMissing ? 116 : 82;
    g.drawHorizontalLine(getHeight() - inputSectionHeight, 0.0f, bounds.getWidth());
}

void ChatComponent::resized()
{
    auto area = getLocalBounds();

    // 1. Header (44px)
    auto headerArea = area.removeFromTop(44).reduced(8, 6);
    closeBtn.setBounds(headerArea.removeFromRight(28));
    headerArea.removeFromRight(4);
    clearBtn.setBounds(headerArea.removeFromRight(58));
    headerArea.removeFromRight(4);
    settingsBtn.setBounds(headerArea.removeFromRight(60));
    headerArea.removeFromRight(6);

    int comboWidth = juce::jlimit(110, 150, headerArea.getWidth() - 110);
    modelCombo.setBounds(headerArea.removeFromRight(comboWidth));
    headerArea.removeFromRight(6);

    titleLabel.setBounds(headerArea);

    // 2. Quick Prompts Strip (28px)
    auto chipsArea = area.removeFromTop(28).reduced(6, 2);
    int chipW = (chipsArea.getWidth() - 12) / 4;
    chipEnergyBtn.setBounds(chipsArea.removeFromLeft(chipW));
    chipsArea.removeFromLeft(4);
    chipSessionBtn.setBounds(chipsArea.removeFromLeft(chipW));
    chipsArea.removeFromLeft(4);
    chipHarmonicBtn.setBounds(chipsArea.removeFromLeft(chipW));
    chipsArea.removeFromLeft(4);
    chipRadioBtn.setBounds(chipsArea);

    // 3. Footer area
    int inputH = 82;
    if (isKeyMissing)
        inputH += 32;

    auto footerArea = area.removeFromBottom(inputH).reduced(8, 6);

    if (isKeyMissing)
    {
        auto bannerArea = footerArea.removeFromTop(28);
        configureKeyBtn.setBounds(bannerArea.removeFromRight(76));
        bannerArea.removeFromRight(4);
        missingKeyLabel.setBounds(bannerArea);
        footerArea.removeFromTop(4);
    }

    sendBtn.setBounds(footerArea.removeFromRight(64));
    footerArea.removeFromRight(6);
    inputEditor.setBounds(footerArea);

    // 4. Viewport in center
    viewport.setBounds(area.reduced(2));
    if (listContainer)
    {
        listContainer->setSize(viewport.getWidth() - (viewport.getScrollBarThickness() + 2), listContainer->getHeight());
        listContainer->recalculateHeight();
    }
}

void ChatComponent::scrollToBottom()
{
    if (listContainer)
    {
        viewport.setViewPosition(0, listContainer->getHeight());
    }
}

void ChatComponent::reloadHistory()
{
    auto history = AIService::getChatHistory();
    if (listContainer)
    {
        listContainer->setMessages(history, isWaitingForResponse, animationPhase);
        scrollToBottom();
    }
}

void ChatComponent::clearHistory()
{
    AIService::clearChatHistory();
    reloadHistory();
}

void ChatComponent::sendMessage(const juce::String& textToSend)
{
    juce::String prompt = textToSend.isNotEmpty() ? textToSend : inputEditor.getText().trim();
    if (prompt.isEmpty() || isWaitingForResponse)
        return;

    inputEditor.clear();
    isWaitingForResponse = true;
    sendBtn.setEnabled(false);

    // Temporarily trigger visual update with user's message
    reloadHistory();
    scrollToBottom();

    CurrentTrackContext requestCtx = activeContext;
    if (onRequestLibraryCatalog)
        requestCtx.libraryCandidates = onRequestLibraryCatalog(prompt, requestCtx.libraryInventorySummary);

    AIService::sendChatMessageAsync(prompt, &requestCtx, [this](const ChatMessage& reply, const juce::String& errorMsg) {
        juce::ignoreUnused(errorMsg);
        isWaitingForResponse = false;
        sendBtn.setEnabled(true);

        if (reply.actionName.isNotEmpty() && onActionProposed)
        {
            onActionProposed(reply.actionName, reply.actionParams);
        }

        reloadHistory();
        scrollToBottom();
    });
}
