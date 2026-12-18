#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_formats/juce_audio_formats.h>

struct IdentifiedTrackInfo
{
    bool success { false };
    juce::String artist;
    juce::String title;
    juce::String source; // "id3", "acoustid", "gemini-audio"
    juce::String error;
};

class AudioFingerprintService
{
public:
    // Locate portable fpcalc.exe (tools/acoustid/fpcalc.exe)
    static juce::File getFpcalcExecutable();

    // Locate portable ffmpeg.exe (tools/downloader/ffmpeg.exe)
    static juce::File getFfmpegExecutable();

    // True if filename looks generic ("Track 1", "Pista 01", "Audio 03", "01", etc.)
    static bool isGenericTrackName(const juce::String& fileNameWithoutExt);

    // Full 3-layer identification (call from a background thread):
    // 1. Internal ID3 tags
    // 2. Chromaprint fpcalc.exe + AcoustID API (if acoustid_key.txt exists)
    // 3. 12-second 32kbps MP3 snippet via ffmpeg -> Gemini Flash Audio Recognition
    static IdentifiedTrackInfo identifyTrackBlocking(const juce::File& audioFile,
                                                     juce::AudioFormatManager& formatManager);

    // Losslessly writes Artist & Title ID3 metadata using ffmpeg (-c copy) and renames to "Artist - Title.<ext>"
    static juce::File applyMetadataAndRename(const juce::File& audioFile,
                                             const juce::String& primaryArtist,
                                             const juce::String& cleanTitle);

private:
    static IdentifiedTrackInfo tryAcoustIdLookup(const juce::File& audioFile);
    static IdentifiedTrackInfo tryGeminiAudioRecognition(const juce::File& audioFile);
    static juce::String extractPrimaryArtist(const juce::String& rawArtist);
};
