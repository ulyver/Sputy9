#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "DjButton.h"
#include "LucideIcons.h"
#include "FolderTreeComponent.h"
#include "AIMatchView.h"
#include "../services/LanguageManager.h"
#include <vector>
#include <functional>

struct TrackItem
{
    juce::String id;
    juce::String title;
    juce::String artist;
    juce::String album { "Club Sessions Vol. 1" };
    juce::String key { "8A" };
    double bpm { 124.0 };
    double duration { 0.0 };
    juce::File file;
    juce::String folder { "Todas las Pistas" };
    juce::String rootFolderPath;
    bool isDemo { false };
    bool played { false };
    bool isYouTube { false };
    juce::String youtubeQuery;
    juce::String youtubeVideoId;
    juce::String blockName;
};

class LibraryComponent : public juce::Component,
                         public juce::TableListBoxModel,
                         public juce::DragAndDropTarget,
                         public juce::Timer,
                         public LanguageManager::Listener
{
public:
    LibraryComponent(juce::AudioFormatManager& formatManager);
    ~LibraryComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void timerCallback() override;
    void languageChanged() override;
    void refreshLanguage();

    // TableListBoxModel overrides
    int getNumRows() override;
    void paintRowBackground(juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    juce::Component* refreshComponentForCell(int rowNumber, int columnId, bool isRowSelected, juce::Component* existingComponentToUpdate) override;
    void cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription(const juce::SparseSet<int>& currentlySelectedRows) override;
    void sortOrderChanged(int newSortColumnId, bool isForwards) override;

    // DragAndDropTarget overrides (Automix panel drop zone)
    bool isInterestedInDragSource(const SourceDetails& dragSourceDetails) override;
    void itemDragEnter(const SourceDetails& dragSourceDetails) override;
    void itemDragMove(const SourceDetails& dragSourceDetails) override;
    void itemDragExit(const SourceDetails& dragSourceDetails) override;
    void itemDropped(const SourceDetails& dragSourceDetails) override;

    // Keyboard handling (Cmd+A select all)
    bool keyPressed(const juce::KeyPress& key) override;

    // Methods
    void importFiles();
    void importFolder();
    void scanFolderRecursive(const juce::File& folder);
    void scanDownloadsFolder();
    void addTrack(const juce::File& file, const juce::String& folderTag = "Todas las Pistas", const juce::String& rootFolder = {}, bool isDemo = false);
    void filterTracks(const juce::String& query);
    void unsyncFolder(const juce::String& folderPath);

    // Automix queue management
    void addToAutomixQueue(const std::vector<TrackItem>& tracks);
    int insertNextInAutomixQueue(const TrackItem& track);
    void clearAutomixQueue();
    void setAutomixQueue(const std::vector<TrackItem>& tracks);
    void setAutomixRunning(bool running);
    void setAutomixPlayingIndex(int index);
    bool markAutomixTrackPlayed(int index); // returns true if removed (auto-remove ON)
    bool isAutoRemovePlayedEnabled() const { return autoRemovePlayed; }
    void setAutoRemovePlayedEnabled(bool enabled);
    void updateQueueHeaderLabel();
    void saveAutomixQueueToDisk();
    void loadAutomixQueueFromDisk();
    int moveTrackToNextInAutomixQueue(int fromIndex);
    void deleteTrackFromAutomixQueue(int index);
    void reorderAutomixQueue(int fromIndex, int toIndex);
    void handleAutomixDropTracks(const juce::String& description);
    const std::vector<TrackItem>& getAutomixQueue() const { return automixQueue; }
    void setQueueMessage(const juce::String& message);
    void setSmartBusy(bool busy);
    bool isSmartBusy() const { return smartBusy; }
    std::vector<TrackItem> allLocalTrackItems() const;
    void updateTrackBpm(const juce::File& file, double bpm);
    void updateTrackKey(const juce::File& file, const juce::String& key);
    void updateTrackBpmAndKey(const juce::File& file, double bpm, const juce::String& key);

    // MIDI / Hardware Browser Navigation
    void navigateBrowser(int delta);
    void handleBrowseClick();
    void loadSelectedTrack(int deckIndex);
    juce::File getSelectedTrackFile() const;
    bool isFocusOnFolders() const { return isBrowsingFolders; }

    enum class LibraryMode { Local, USB, YouTube, AIMatch, SoundCloud };
    void setLibraryMode(LibraryMode mode);
    LibraryMode getLibraryMode() const { return currentMode; }
    void updateActiveTrackContext(const CurrentTrackContext& ctx);

    std::function<void(int deckIndex, const juce::File& file)> onLoadTrack;
    std::function<void(int deckIndex, const struct YouTubeSearchResult& video)> onLoadYouTubeTrack;
    std::function<void(const std::vector<TrackItem>&)> onStartAutomix;
    std::function<void()> onStopAutomix;
    std::function<void()> onSmartAutomix;
    std::function<void(const std::vector<TrackItem>&)> onAutomixQueueChanged;
    std::function<void(int queueIndex)> onPlayQueueTrackNow;
    std::function<void(int targetTab)> onOpenSettings;
    std::function<void(const juce::String& message)> onStatusNotification;

    // Organiza la carpeta de descargas en 1 carpeta por artista principal, repara Track 1 desde ID3 y quita duplicados
    void organizeDownloadsLibraryAsync();

    // Reconoce canciones sin nombre ("Track 1", "Pista 01", etc.) usando ID3 + fpcalc/AcoustID + Gemini Audio (lote seguro)
    void identifyUnknownTracksAsync(int maxTracks = 15);

    // Revuelve aleatoriamente solo las canciones pendientes en la cola (sin tocar la actual ni las ya sonadas)
    void shuffleUpcomingAutomixQueue();

private:
    juce::AudioFormatManager& formatManager;

    LibraryMode currentMode { LibraryMode::Local };
    std::unique_ptr<class YouTubeLibraryView> youtubeView;
    std::unique_ptr<AIMatchView> aiMatchView;
    std::unique_ptr<class UsbLibraryView> usbView;
    std::unique_ptr<class SoundCloudLibraryView> soundcloudView;

    // 1. Far-Left Vertical Icon Rail
    DjButton railLocalBtn;    // Music (cyan)
    DjButton railUsbBtn;      // USB (emerald green / white)
    DjButton railAiBtn;       // AI Match ✨ (purple)
    DjButton railYtBtn;       // YouTube / TV (red/slate)
    DjButton railScBtn;       // SoundCloud (orange)

    // 2. "Mis Archivos" Hierarchical Folder Tree
    FolderTreeComponent folderTree;
    juce::String currentSelectedFolder { "Todas las Pistas" };

    // 3. Center Table Area
    juce::Label tableHeaderTitle;
    juce::TextEditor searchBox;
    DjButton organizeBtn;
    DjButton addBtn;
    juce::TableListBox table;
    std::atomic<bool> isOrganizing { false };

    // 4. Right Automix Panel
    DjButton automixHeader;
    DjButton startAutomixBtn;
    DjButton smartAutomixBtn;
    DjButton savePlaylistBtn;
    DjButton loadPlaylistBtn;
    DjButton shuffleQueueBtn;
    DjButton clearQueueBtn;
    DjButton autoRemovePlayedBtn;
    juce::Label queueTitle;
    bool autoRemovePlayed { false };

    static juce::File getSavedPlaylistsDirectory();
    void saveNamedPlaylistDialog();
    void showLoadPlaylistMenu();
    void loadPlaylistFromFile(const juce::File& file, bool appendToQueue);

    std::vector<TrackItem> allTracks;
    std::vector<TrackItem> filteredTracks;
    void applySorting();
    int currentSortColumnId { 0 };
    bool currentSortForwards { true };

    // Automix state
    std::vector<TrackItem> automixQueue;
    juce::Rectangle<float> automixDropArea;
    bool automixDropHover { false };
    bool automixRunning { false };
    bool smartBusy { false };
    int automixPlayingIndex { -1 };

    class AutomixQueueView;
    std::unique_ptr<AutomixQueueView> automixQueueView;

    class DownloadsEmptyOverlay;
    std::unique_ptr<DownloadsEmptyOverlay> downloadsEmptyOverlay;
    void updateDownloadsEmptyState();

    class BackgroundBpmScanner;
    std::unique_ptr<BackgroundBpmScanner> bpmScanner;

    std::unique_ptr<class AsyncFolderScanner> folderScanner;
    std::vector<std::pair<juce::File, juce::String>> pendingFoldersToScan;
    void queueAutoDiscoveryFolders();
    void startNextQueuedFolderScan();
    void saveCustomLibraryFolder(const juce::File& folder);
    std::unordered_set<juce::String> knownTrackPaths;
    bool isFolderSyncing { false };
    bool tableNeedsRepaint { false };
    void updateSyncStatus(int count, bool isScanning, const juce::String& currentFolder = {});

    // Hardware browsing state
    bool isBrowsingFolders { false };

    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LibraryComponent)
};
