#include "YouTubeAudioDownloader.h"
#include "YouTubeService.h"
#include "LanguageManager.h"

YouTubeAudioDownloader& YouTubeAudioDownloader::getInstance()
{
    static YouTubeAudioDownloader instance;
    return instance;
}

YouTubeAudioDownloader::YouTubeAudioDownloader()
{
    getCacheFolder().createDirectory();
}

juce::File YouTubeAudioDownloader::getCacheFolder() const
{
    auto userAppDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
    auto cacheDir = userAppDir.getChildFile("Caches/DiscNativePro/YouTubeAudio");
    return cacheDir;
}

juce::File YouTubeAudioDownloader::getCachedAudioFile(const juce::String& videoId) const
{
    if (videoId.isEmpty())
        return {};

    // 1. Verificar primero si reside en la carpeta permanente de Descargas
    auto dlFolder = YouTubeService::getDownloadsFolder();
    if (dlFolder.isDirectory())
    {
        juce::Array<juce::File> dlFiles;
        dlFolder.findChildFiles(dlFiles, juce::File::findFiles, false, "*" + videoId + "*.m4a");
        for (const auto& f : dlFiles)
        {
            if (f.existsAsFile() && f.getSize() > 10000 && f.getFileName().contains(videoId))
                return f;
        }
    }

    // 2. Verificar en la caché temporal
    auto file = getCacheFolder().getChildFile(videoId + ".m4a");
    if (file.existsAsFile() && file.getSize() > 10000)
        return file;

    return {};
}

bool YouTubeAudioDownloader::isDownloading(const juce::String& videoId) const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return activeDownloads.find(videoId.toStdString()) != activeDownloads.end();
}

juce::String YouTubeAudioDownloader::getBinaryPath() const
{
#if JUCE_WINDOWS
    auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();

    // 1. Portable packaged tools/downloader/yt-dlp.exe
    auto pkgBin = exeDir.getParentDirectory().getChildFile("tools/downloader/yt-dlp.exe");
    if (pkgBin.existsAsFile())
        return pkgBin.getFullPathName();

    // 2. Next to DiscNativePro.exe
    auto localBin = exeDir.getChildFile("yt-dlp.exe");
    if (localBin.existsAsFile())
        return localBin.getFullPathName();

    // 3. Development YouTubeDownloaderPRO folder
    juce::File proBin("C:/Users/DZL/.gemini/antigravity/scratch/YouTubeDownloaderPRO/yt-dlp.exe");
    if (proBin.existsAsFile())
        return proBin.getFullPathName();

    // 3. AppData bin
    auto userAppDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
    auto appDataBin = userAppDir.getChildFile("DiscNativePro/bin/yt-dlp.exe");
    if (appDataBin.existsAsFile())
        return appDataBin.getFullPathName();

    // 4. PATH via where
    juce::ChildProcess whereProc;
    if (whereProc.start(juce::StringArray { "where", "yt-dlp.exe" }))
    {
        auto out = whereProc.readAllProcessOutput().upToFirstOccurrenceOf("\n", false, false).trim();
        if (out.isNotEmpty() && juce::File(out).existsAsFile())
            return out;
    }
    return {};
#else
    // 1. User Application Support bin directory
    auto userAppDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
    auto appSupportBin = userAppDir.getChildFile("Application Support/DiscNativePro/bin/yt-dlp");
    if (appSupportBin.existsAsFile() && appSupportBin.hasWriteAccess())
        return appSupportBin.getFullPathName();

    // 2. DiscNativePro.app/Contents/Resources/yt-dlp (bundled)
    auto exeFile = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    auto bundleRes = exeFile.getParentDirectory().getParentDirectory().getChildFile("Resources/yt-dlp");
    if (bundleRes.existsAsFile())
        return bundleRes.getFullPathName();

    // 3. Homebrew Apple Silicon
    juce::File brewArm("/opt/homebrew/bin/yt-dlp");
    if (brewArm.existsAsFile())
        return brewArm.getFullPathName();

    // 4. Homebrew Intel
    juce::File brewIntel("/usr/local/bin/yt-dlp");
    if (brewIntel.existsAsFile())
        return brewIntel.getFullPathName();

    // 5. Check PATH using which
    juce::ChildProcess whichProc;
    if (whichProc.start("which yt-dlp"))
    {
        auto out = whichProc.readAllProcessOutput().trim();
        if (out.isNotEmpty() && juce::File(out).existsAsFile())
            return out;
    }

    return {};
#endif
}

juce::String YouTubeAudioDownloader::getFfmpegDirectory() const
{
#if JUCE_WINDOWS
    auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    auto pkgDir = exeDir.getParentDirectory().getChildFile("tools/downloader");
    if (pkgDir.getChildFile("ffmpeg.exe").existsAsFile())
        return pkgDir.getFullPathName();

    juce::File proDir("C:/Users/DZL/.gemini/antigravity/scratch/YouTubeDownloaderPRO");
    if (proDir.getChildFile("ffmpeg.exe").existsAsFile())
        return proDir.getFullPathName();
#endif
    return {};
}

juce::File YouTubeAudioDownloader::getOrganizedMusicRoot() const
{
#if JUCE_WINDOWS
    auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    juce::File cfgFile = exeDir.getParentDirectory().getChildFile("tools/downloader/config.json");
    if (!cfgFile.existsAsFile())
        cfgFile = juce::File("C:/Users/DZL/.gemini/antigravity/scratch/YouTubeDownloaderPRO/config.json");

    if (cfgFile.existsAsFile())
    {
        auto json = juce::JSON::parse(cfgFile);
        if (json.isObject() && json.hasProperty("carpeta_destino"))
        {
            auto destPath = json["carpeta_destino"].toString().trim();
            if (destPath.length() >= 3 && destPath[1] == ':')
            {
                juce::File driveRoot(destPath.substring(0, 3));
                if (driveRoot.isDirectory())
                {
                    juce::File destDir(destPath);
                    if (destDir.isDirectory() || destDir.createDirectory())
                        return destDir;
                }
            }
        }
    }
#endif
    auto musicRoot = juce::File::getSpecialLocation(juce::File::userMusicDirectory)
                         .getChildFile("RadioPatiperro");
    musicRoot.createDirectory();
    return musicRoot;
}

void YouTubeAudioDownloader::ensureBinaryInstalledAsync(std::function<void(bool success)> onDone)
{
    juce::Thread::launch([this, onDone]() {
        auto existing = getBinaryPath();
        if (existing.isNotEmpty())
        {
            if (onDone)
                juce::MessageManager::callAsync([onDone]() { onDone(true); });
            return;
        }

        auto userAppDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
        auto targetDir = userAppDir.getChildFile("Application Support/DiscNativePro/bin");
        targetDir.createDirectory();

        auto targetFile = targetDir.getChildFile("yt-dlp");
        juce::String downloadCmd = "curl -sL \"https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp_macos\" -o \""
                                 + targetFile.getFullPathName() + "\" && chmod +x \"" + targetFile.getFullPathName() + "\"";

        juce::ChildProcess proc;
        bool ok = proc.start(downloadCmd);
        if (ok)
        {
            proc.waitForProcessToFinish(60000);
            ok = (proc.getExitCode() == 0 && targetFile.existsAsFile() && targetFile.getSize() > 1000000);
        }

        if (onDone)
            juce::MessageManager::callAsync([onDone, ok]() { onDone(ok); });
    });
}

void YouTubeAudioDownloader::cancelDownload(const juce::String& videoId)
{
    const std::lock_guard<std::mutex> lock(mutex);
    auto it = cancelFlags.find(videoId.toStdString());
    if (it != cancelFlags.end() && it->second)
    {
        it->second->store(true);
    }
}

void YouTubeAudioDownloader::downloadAudioAsync(const juce::String& videoId,
                                                ProgressCallback onProgress,
                                                CompletionCallback onComplete)
{
    downloadAudioAsync(videoId, {}, {}, onProgress, onComplete);
}

void YouTubeAudioDownloader::downloadAudioAsync(const juce::String& videoId,
                                                const juce::String& title,
                                                const juce::String& artist,
                                                ProgressCallback onProgress,
                                                CompletionCallback onComplete)
{
    if (videoId.isEmpty())
    {
        if (onComplete)
            juce::MessageManager::callAsync([onComplete]() {
                onComplete({}, false, LanguageManager::trUtf8("ID de video no válido", "Invalid video ID"));
            });
        return;
    }

    // 1. Instant cache hit
    auto cached = getCachedAudioFile(videoId);
    if (cached.existsAsFile())
    {
        if (onProgress)
            juce::MessageManager::callAsync([onProgress]() {
                onProgress(1.0f, LanguageManager::trUtf8("Audio cargado de caché", "Audio loaded from cache"));
            });

        if (onComplete)
            juce::MessageManager::callAsync([onComplete, cached]() {
                onComplete(cached, true, {});
            });
        return;
    }

    // 2. Launch background download
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    {
        const std::lock_guard<std::mutex> lock(mutex);
        activeDownloads.insert(videoId.toStdString());
        cancelFlags[videoId.toStdString()] = cancelFlag;
    }

    juce::Thread::launch([this, videoId, title, artist, cancelFlag, onProgress, onComplete]() {
        // Ensure binary path is resolved
        auto binPath = getBinaryPath();
        if (binPath.isEmpty())
        {
            // Auto-install binary if missing
            auto userAppDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
            auto targetDir = userAppDir.getChildFile("Application Support/DiscNativePro/bin");
            targetDir.createDirectory();
            auto targetFile = targetDir.getChildFile("yt-dlp");

            if (onProgress)
            {
                juce::MessageManager::callAsync([onProgress]() {
                    onProgress(0.05f, LanguageManager::trUtf8("Preparando motor de descarga...", "Preparing download engine..."));
                });
            }

            juce::String installCmd = "curl -sL \"https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp_macos\" -o \""
                                    + targetFile.getFullPathName() + "\" && chmod +x \"" + targetFile.getFullPathName() + "\"";
            juce::ChildProcess setupProc;
            if (setupProc.start(installCmd))
            {
                setupProc.waitForProcessToFinish(60000);
            }
            binPath = getBinaryPath();
        }

        if (binPath.isEmpty())
        {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                activeDownloads.erase(videoId.toStdString());
                cancelFlags.erase(videoId.toStdString());
            }
            if (onComplete)
            {
                juce::MessageManager::callAsync([onComplete]() {
                    onComplete({}, false, LanguageManager::trUtf8("No se pudo iniciar el extractor yt-dlp", "Could not start yt-dlp extractor"));
                });
            }
            return;
        }

        auto targetFolder = getCacheFolder();
        targetFolder.createDirectory();
        auto outFile = targetFolder.getChildFile(videoId + ".m4a");
        auto partFile = targetFolder.getChildFile(videoId + ".m4a.part");
        partFile.deleteFile();

        // Download command requesting best native AAC audio stream (m4a container)
        juce::StringArray args;
        args.add(binPath);
        args.add("-f");
        args.add("ba[ext=m4a]/ba");
        args.add("--no-playlist");
        args.add("--newline");
        args.add("-o");
        args.add(outFile.getFullPathName());
        args.add("https://www.youtube.com/watch?v=" + videoId);

        juce::ChildProcess proc;
        if (!proc.start(args))
        {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                activeDownloads.erase(videoId.toStdString());
                cancelFlags.erase(videoId.toStdString());
            }
            if (onComplete)
            {
                juce::MessageManager::callAsync([onComplete]() {
                    onComplete({}, false, LanguageManager::trUtf8("Fallo al iniciar descarga", "Failed to start download process"));
                });
            }
            return;
        }

        // Stream output reader to report progress
        char buffer[1024];
        juce::String currentLine;
        float lastReportedProgress = 0.0f;

        while (proc.isRunning())
        {
            if (cancelFlag->load())
            {
                proc.kill();
                partFile.deleteFile();
                outFile.deleteFile();
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    activeDownloads.erase(videoId.toStdString());
                    cancelFlags.erase(videoId.toStdString());
                }
                return;
            }

            int bytesRead = proc.readProcessOutput(buffer, sizeof(buffer) - 1);
            if (bytesRead > 0)
            {
                buffer[bytesRead] = '\0';
                currentLine += buffer;

                int newlineIdx;
                while ((newlineIdx = currentLine.indexOfAnyOf("\r\n")) >= 0)
                {
                    auto line = currentLine.substring(0, newlineIdx).trim();
                    currentLine = currentLine.substring(newlineIdx + 1);

                    // Parse yt-dlp download progress: "[download]  45.2% of ..."
                    if (line.contains("[download]") && line.contains("%"))
                    {
                        int pctIdx = line.indexOf("%");
                        if (pctIdx > 0)
                        {
                            int startIdx = pctIdx - 1;
                            while (startIdx >= 0 && (juce::CharacterFunctions::isDigit(line[startIdx]) || line[startIdx] == '.'))
                                --startIdx;

                            auto numStr = line.substring(startIdx + 1, pctIdx).trim();
                            float pct = (float)numStr.getDoubleValue() / 100.0f;
                            pct = juce::jlimit(0.0f, 1.0f, pct);

                            if (pct >= lastReportedProgress + 0.02f || pct >= 0.99f)
                            {
                                lastReportedProgress = pct;
                                if (onProgress)
                                {
                                    juce::MessageManager::callAsync([onProgress, pct]() {
                                        juce::String status = LanguageManager::trUtf8("Descargando audio de YouTube... ", "Downloading YouTube audio... ")
                                                            + juce::String((int)(pct * 100.0f)) + "%";
                                        onProgress(pct, status);
                                    });
                                }
                            }
                        }
                    }
                }
            }
            else
            {
                juce::Thread::sleep(25);
            }
        }

        proc.waitForProcessToFinish(5000);
        juce::uint32 exitCode = proc.getExitCode();

        bool success = (exitCode == 0 || outFile.existsAsFile()) && outFile.getSize() > 10000;

        juce::File finalResultFile = outFile;
        bool savedToDownloads = false;

        if (success && YouTubeService::isSaveDownloadsEnabled())
        {
            auto dlFolder = YouTubeService::getDownloadsFolder();
            if (!dlFolder.exists())
                dlFolder.createDirectory();

            juce::String safeTitle = YouTubeService::sanitizeFilename(title.isNotEmpty() ? title : ("YouTube_" + videoId));
            juce::String safeArtist = YouTubeService::sanitizeFilename(artist);

            juce::String finalFileName;
            if (safeArtist.isNotEmpty() && !safeArtist.equalsIgnoreCase("Artista Local") && !safeArtist.equalsIgnoreCase("Local Artist"))
                finalFileName = safeArtist + " - " + safeTitle + " [" + videoId + "].m4a";
            else
                finalFileName = safeTitle + " [" + videoId + "].m4a";

            auto persistentFile = dlFolder.getChildFile(finalFileName);
            if (!persistentFile.existsAsFile() || persistentFile.getSize() != outFile.getSize())
            {
                outFile.copyFileTo(persistentFile);
            }

            if (persistentFile.existsAsFile() && persistentFile.getSize() > 10000)
            {
                finalResultFile = persistentFile;
                savedToDownloads = true;
            }
        }

        {
            const std::lock_guard<std::mutex> lock(mutex);
            activeDownloads.erase(videoId.toStdString());
            cancelFlags.erase(videoId.toStdString());
        }

        if (onComplete)
        {
            juce::MessageManager::callAsync([this, onComplete, finalResultFile, success, savedToDownloads, videoId, title, artist]() {
                if (success)
                {
                    if (savedToDownloads && onTrackSavedToDownloads)
                    {
                        onTrackSavedToDownloads(finalResultFile, videoId, title, artist);
                    }
                    onComplete(finalResultFile, true, {});
                }
                else
                {
                    onComplete({}, false, LanguageManager::trUtf8("No se pudo obtener el audio de YouTube", "Could not retrieve YouTube audio"));
                }
            });
        }
    });
}

namespace
{
    juce::String stripAccentsAndPunct(const juce::String& input)
    {
        auto s = input.toLowerCase();
        s = s.replace(juce::String::fromUTF8("á"), "a").replace(juce::String::fromUTF8("à"), "a").replace(juce::String::fromUTF8("ä"), "a")
             .replace(juce::String::fromUTF8("é"), "e").replace(juce::String::fromUTF8("è"), "e").replace(juce::String::fromUTF8("ë"), "e")
             .replace(juce::String::fromUTF8("í"), "i").replace(juce::String::fromUTF8("ì"), "i").replace(juce::String::fromUTF8("ï"), "i")
             .replace(juce::String::fromUTF8("ó"), "o").replace(juce::String::fromUTF8("ò"), "o").replace(juce::String::fromUTF8("ö"), "o")
             .replace(juce::String::fromUTF8("ú"), "u").replace(juce::String::fromUTF8("ù"), "u").replace(juce::String::fromUTF8("ü"), "u")
             .replace(juce::String::fromUTF8("ñ"), "n");
        // Drop parenthetical tags like (letra), (official video), [audio]
        int pIdx = s.indexOfChar('(');
        if (pIdx > 2) s = s.substring(0, pIdx);
        int bIdx = s.indexOfChar('[');
        if (bIdx > 2) s = s.substring(0, bIdx);

        juce::String out;
        for (int i = 0; i < s.length(); ++i)
        {
            auto ch = s[i];
            if (juce::CharacterFunctions::isLetterOrDigit(ch))
                out += ch;
        }
        return out;
    }

    // Extract ONLY the primary artist so collaborations ("Maná ft. Alejandro Fernández", "Karol G, Shakira",
    // "Romeo Santos & Aventura", "Daddy Yankee x Bad Bunny") always go into ONE single artist folder.
    juce::String extractPrimaryArtist(const juce::String& rawArtist)
    {
        auto s = rawArtist.trim();
        if (s.isEmpty())
            return "Varios";

        const char* separators[] = {
            " feat.", " feat ", " ft.", " ft ", " featuring ",
            " con ", " with ", " & ", " x ", " vs ", " vs.",
            ",", "/", ";", "+", "("
        };

        auto low = s.toLowerCase();
        int cutPos = s.length();
        for (const char* sep : separators)
        {
            int idx = low.indexOf(sep);
            if (idx > 1 && idx < cutPos)
                cutPos = idx;
        }

        // Also handle " y " collaboration separator only if the part before it isn't "Los"/"Las"/"El"/"La"
        int yIdx = low.indexOf(" y ");
        if (yIdx > 3 && yIdx < cutPos && !low.startsWith("los ") && !low.startsWith("las "))
        {
            // Keep classic band names like "Wisin y Yandel" or "Alexis y Fido" intact if short,
            // otherwise split collaborations
            if (yIdx > 12)
                cutPos = yIdx;
        }

        auto primary = s.substring(0, cutPos).trim();
        return primary.isNotEmpty() ? primary : s;
    }
}

void YouTubeAudioDownloader::downloadLyricsTrackAsync(const juce::String& artist,
                                                      const juce::String& title,
                                                      const juce::String& folderHint,
                                                      CompletionCallback onComplete,
                                                      const juce::String& exactVideoId)
{
    auto primaryArtist = extractPrimaryArtist(artist);
    auto cleanArtist = YouTubeService::sanitizeFilename(primaryArtist);
    auto cleanTitle  = YouTubeService::sanitizeFilename(title.trim());
    if (cleanArtist.isEmpty()) cleanArtist = "Varios";
    if (cleanTitle.isEmpty())
    {
        if (onComplete)
            juce::MessageManager::callAsync([onComplete]() { onComplete({}, false, "Título vacío"); });
        return;
    }

    juce::Thread::launch([this, artist, title, primaryArtist, cleanArtist, cleanTitle, folderHint, exactVideoId, onComplete]() {
        auto rootDir = getOrganizedMusicRoot();
        juce::File artistDir = rootDir.getChildFile(cleanArtist);

        juce::String baseName = cleanArtist + " - " + cleanTitle;
        juce::File targetMp3 = artistDir.getChildFile(baseName + ".mp3");

        // 1. If already present in primary artist folder, reuse immediately without downloading!
        if (targetMp3.existsAsFile() && targetMp3.getSize() > 10000)
        {
            if (onComplete)
                juce::MessageManager::callAsync([onComplete, targetMp3]() { onComplete(targetMp3, true, {}); });
            return;
        }

        // 1b. Global duplicate check across ALL folders in RadioPatiperro (catches duets like
        // Daddy Yankee / Don Omar saved under different artists!) so the same song is NEVER downloaded twice!
        const auto normTitle = stripAccentsAndPunct(cleanTitle);
        if (normTitle.length() >= 5 && rootDir.isDirectory())
        {
            juce::Array<juce::File> existingFiles;
            rootDir.findChildFiles(existingFiles, juce::File::findFiles, true, "*.mp3;*.m4a");
            for (const auto& ef : existingFiles)
            {
                if (ef.getSize() <= 10000)
                    continue;
                auto base = ef.getFileNameWithoutExtension();
                int dash = base.indexOf(" - ");
                auto existingTitleOnly = (dash > 0) ? base.substring(dash + 3) : base;
                auto normExistingTitle = stripAccentsAndPunct(existingTitleOnly);
                if (normExistingTitle == normTitle
                    || (normTitle.length() >= 7 && normExistingTitle.contains(normTitle))
                    || (normExistingTitle.length() >= 7 && normTitle.contains(normExistingTitle)))
                {
                    if (onComplete)
                        juce::MessageManager::callAsync([onComplete, ef]() { onComplete(ef, true, {}); });
                    return;
                }
            }
        }

        artistDir.createDirectory();

        auto binPath = getBinaryPath();
        if (binPath.isEmpty())
        {
            if (onComplete)
                juce::MessageManager::callAsync([onComplete]() {
                    onComplete({}, false, "No se encontró yt-dlp.exe en YouTubeDownloaderPRO");
                });
            return;
        }

        // 2. Use exactVideoId directly if the user selected a specific YouTube result (NEVER downloads wrong song!)
        // Otherwise search YouTube for LYRICS / AUDIO-ONLY version.
        juce::String chosenId = exactVideoId.trim();
        if (chosenId.isEmpty())
        {
            juce::String query = artist.trim() + " " + title.trim() + " letra audio";
            auto results = YouTubeService::search(query);
            if (results.empty())
                results = YouTubeService::search(artist.trim() + " " + title.trim() + " lyrics audio");

            int bestScore = -100000;
            for (const auto& r : results)
            {
                if (r.id.isEmpty()) continue;
                auto lt = r.title.toLowerCase();
                auto lc = r.artist.toLowerCase();
                int score = 0;

                if (lt.contains("letra") || lt.contains("lyric") || lt.contains("audio")) score += 60;
                if (lc.contains("topic") || lt.contains("provided to youtube")) score += 45;

                // Strongly penalize official music videos (extra sound effects/intros), live concerts, covers, mixes
                if (lt.contains("official video") || lt.contains("video oficial") || lt.contains("videoclip") || lt.contains("music video")) score -= 120;
                if (lt.contains("en vivo") || lt.contains("live") || lt.contains("concierto") || lt.contains("concert")) score -= 100;
                if (lt.contains("cover") || lt.contains("karaoke") || lt.contains("instrumental")) score -= 110;
                if (lt.contains("mix") || lt.contains("enganchado") || lt.contains("1 hora") || lt.contains("album")) score -= 90;

                if (r.durationSeconds > 540 || (r.durationSeconds > 0 && r.durationSeconds < 60)) score -= 60;

                if (score > bestScore)
                {
                    bestScore = score;
                    chosenId = r.id;
                }
            }
        }

        if (chosenId.isEmpty())
        {
            if (onComplete)
                juce::MessageManager::callAsync([onComplete]() {
                    onComplete({}, false, "No se encontró versión lírica/audio en YouTube");
                });
            return;
        }

        // 3. Download & convert to 320 kbps MP3 using YouTubeDownloaderPRO's yt-dlp.exe + ffmpeg.exe
        // (Avoid --postprocessor-args with nested quotes on Windows CreateProcess; --add-metadata handles ID3 cleanly)
        juce::StringArray args;
        args.add(binPath);
        auto ffmpegDir = getFfmpegDirectory();
        if (ffmpegDir.isNotEmpty())
        {
            args.add("--ffmpeg-location");
            args.add(ffmpegDir);
        }
        args.add("-x");
        args.add("--audio-format");
        args.add("mp3");
        args.add("--audio-quality");
        args.add("320K");
        args.add("--add-metadata");
        args.add("--no-playlist");
        args.add("--no-part");
        args.add("-o");
        args.add(artistDir.getChildFile(baseName + ".%(ext)s").getFullPathName());
        args.add("https://www.youtube.com/watch?v=" + chosenId);

        // Serialize heavy yt-dlp + ffmpeg conversions so live radio audio stays 100% glitch-free
        static std::mutex downloadExecMutex;
        juce::String procOutput;
        bool ok = false;
        {
            std::lock_guard<std::mutex> dlLock(downloadExecMutex);
            juce::ChildProcess proc;
            if (proc.start(args))
            {
                procOutput = proc.readAllProcessOutput();
                proc.waitForProcessToFinish(120000);
                ok = targetMp3.existsAsFile() && targetMp3.getSize() > 10000;
            }
        }

        juce::MessageManager::callAsync([this, ok, targetMp3, chosenId, cleanTitle, cleanArtist, onComplete]() {
            if (ok)
            {
                if (onTrackSavedToDownloads)
                    onTrackSavedToDownloads(targetMp3, chosenId, cleanTitle, cleanArtist);
                if (onComplete)
                    onComplete(targetMp3, true, {});
            }
            else if (onComplete)
            {
                onComplete({}, false, juce::String::fromUTF8("Error al descargar MP3 lírico con YouTubeDownloaderPRO"));
            }
        });
    });
}
