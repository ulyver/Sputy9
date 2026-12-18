#include "AudioFingerprintService.h"
#include "AIService.h"
#include "YouTubeService.h"
#include "YouTubeAudioDownloader.h"

juce::File AudioFingerprintService::getFpcalcExecutable()
{
#if JUCE_WINDOWS
    auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();

    auto pkgBin = exeDir.getParentDirectory().getChildFile("tools/acoustid/fpcalc.exe");
    if (pkgBin.existsAsFile())
        return pkgBin;

    auto localBin = exeDir.getChildFile("fpcalc.exe");
    if (localBin.existsAsFile())
        return localBin;

    juce::File devBin("C:/Users/DZL/.gemini/antigravity/scratch/tools/acoustid/fpcalc.exe");
    if (devBin.existsAsFile())
        return devBin;
#endif
    return {};
}

juce::File AudioFingerprintService::getFfmpegExecutable()
{
#if JUCE_WINDOWS
    auto dir = YouTubeAudioDownloader::getInstance().getFfmpegDirectory();
    if (dir.isNotEmpty())
    {
        juce::File f(dir);
        auto bin = f.getChildFile("ffmpeg.exe");
        if (bin.existsAsFile())
            return bin;
    }
    auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    auto pkgBin = exeDir.getParentDirectory().getChildFile("tools/downloader/ffmpeg.exe");
    if (pkgBin.existsAsFile())
        return pkgBin;
#endif
    return {};
}

bool AudioFingerprintService::isGenericTrackName(const juce::String& fileNameWithoutExt)
{
    auto low = fileNameWithoutExt.trim().toLowerCase();
    if (low.isEmpty())
        return true;

    // Strip leading track numbers like "01 - " or "01."
    auto stripped = low.trimCharactersAtStart("0123456789.-_ ");
    if (stripped.isEmpty())
        return true;

    return stripped.startsWith("track ") || stripped.startsWith("track_") || stripped == "track"
        || stripped.startsWith("pista ") || stripped.startsWith("pista_") || stripped == "pista"
        || stripped.startsWith("audio ") || stripped.startsWith("audiotrack")
        || stripped.startsWith("untitled") || stripped.startsWith("sin titulo")
        || stripped.startsWith("unknown") || stripped.startsWith("desconocido")
        || stripped.startsWith("cd track");
}

juce::String AudioFingerprintService::extractPrimaryArtist(const juce::String& rawArtist)
{
    auto s = rawArtist.trim();
    if (s.isEmpty())
        return "Varios";

    const char* seps[] = {
        " feat.", " feat ", " ft.", " ft ", " featuring ",
        " con ", " with ", " & ", " x ", " vs ", " vs.",
        ",", "/", ";", "+", "("
    };
    auto low = s.toLowerCase();
    int cut = s.length();
    for (const char* sep : seps)
    {
        int idx = low.indexOf(sep);
        if (idx > 1 && idx < cut)
            cut = idx;
    }
    auto primary = s.substring(0, cut).trim();
    return primary.isNotEmpty() ? primary : s;
}

IdentifiedTrackInfo AudioFingerprintService::tryAcoustIdLookup(const juce::File& audioFile)
{
    IdentifiedTrackInfo info;
    auto fpcalc = getFpcalcExecutable();
    if (!fpcalc.existsAsFile())
        return info;

    // Optional AcoustID API key (free at acoustid.org/new-application -> saved in %APPDATA%\DiscNativePro\acoustid_key.txt)
    auto keyFile = AIService::getSettingsFile().getParentDirectory().getChildFile("acoustid_key.txt");
    if (!keyFile.existsAsFile())
        return info;
    auto apiKey = keyFile.loadFileAsString().trim();
    if (apiKey.isEmpty())
        return info;

    juce::StringArray args;
    args.add(fpcalc.getFullPathName());
    args.add("-json");
    args.add(audioFile.getFullPathName());

    juce::ChildProcess proc;
    if (!proc.start(args))
        return info;

    auto outText = proc.readAllProcessOutput();
    proc.waitForProcessToFinish(15000);

    auto fpJson = juce::JSON::parse(outText);
    if (!fpJson.isObject())
        return info;

    int duration = (int)std::round((double)fpJson["duration"]);
    auto fingerprint = fpJson["fingerprint"].toString().trim();
    if (duration <= 0 || fingerprint.isEmpty())
        return info;

    juce::String postBody = "client=" + juce::URL::addEscapeChars(apiKey, true)
                          + "&duration=" + juce::String(duration)
                          + "&meta=recordings+compress"
                          + "&fingerprint=" + juce::URL::addEscapeChars(fingerprint, true);

    juce::URL url("https://api.acoustid.org/v2/lookup");
    url = url.withPOSTData(postBody);
    auto opts = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inPostData)
                    .withHttpRequestCmd("POST")
                    .withExtraHeaders("Content-Type: application/x-www-form-urlencoded\r\nUser-Agent: RadioPatiperro/1.0")
                    .withConnectionTimeoutMs(8000);

    auto stream = url.createInputStream(opts);
    if (stream == nullptr)
        return info;

    auto resp = juce::JSON::parse(stream->readEntireStreamAsString());
    if (!resp.isObject() || resp["status"].toString() != "ok")
        return info;

    auto results = resp["results"];
    if (!results.isArray() || results.size() == 0)
        return info;

    for (int i = 0; i < results.size(); ++i)
    {
        auto r = results[i];
        if ((double)r["score"] < 0.65)
            continue;
        auto recs = r["recordings"];
        if (!recs.isArray())
            continue;
        for (int j = 0; j < recs.size(); ++j)
        {
            auto rec = recs[j];
            auto title = rec["title"].toString().trim();
            juce::String artist;
            if (rec["artists"].isArray() && rec["artists"].size() > 0)
                artist = rec["artists"][0]["name"].toString().trim();
            if (title.isNotEmpty() && artist.isNotEmpty())
            {
                info.success = true;
                info.artist = extractPrimaryArtist(artist);
                info.title = title;
                info.source = "acoustid";
                return info;
            }
        }
    }
    return info;
}

IdentifiedTrackInfo AudioFingerprintService::tryGeminiAudioRecognition(const juce::File& audioFile)
{
    IdentifiedTrackInfo info;

    if (AIService::getProvider() != AIProvider::Gemini || !AIService::isConfigured())
    {
        info.error = "Gemini API no configurada";
        return info;
    }

    auto apiKey = AIService::getApiKey(AIProvider::Gemini);
    if (apiKey.isEmpty())
    {
        info.error = "Falta API key de Gemini";
        return info;
    }

    auto ffmpeg = getFfmpegExecutable();
    if (!ffmpeg.existsAsFile())
    {
        info.error = "No se encontró ffmpeg.exe";
        return info;
    }

    // Extract a tiny 12-second mono 32kbps MP3 clip (~45 KB) starting at 00:35 (chorus/vocals)
    auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory);
    auto clipFile = tempDir.getChildFile("rp_ident_" + juce::Uuid().toString() + ".mp3");

    auto extractClip = [&](int startSec) -> bool {
        clipFile.deleteFile();
        juce::StringArray args;
        args.add(ffmpeg.getFullPathName());
        args.add("-y");
        args.add("-ss");
        args.add(juce::String(startSec));
        args.add("-t");
        args.add("12");
        args.add("-i");
        args.add(audioFile.getFullPathName());
        args.add("-ac");
        args.add("1");
        args.add("-b:a");
        args.add("32k");
        args.add("-vn");
        args.add(clipFile.getFullPathName());

        juce::ChildProcess proc;
        if (proc.start(args))
        {
            proc.readAllProcessOutput();
            proc.waitForProcessToFinish(15000);
        }
        return clipFile.existsAsFile() && clipFile.getSize() > 2000;
    };

    if (!extractClip(35))
        extractClip(5);

    if (!clipFile.existsAsFile() || clipFile.getSize() <= 2000)
    {
        clipFile.deleteFile();
        info.error = "No se pudo extraer fragmento de audio";
        return info;
    }

    juce::MemoryBlock clipBytes;
    clipFile.loadFileAsData(clipBytes);
    clipFile.deleteFile();

    if (clipBytes.getSize() == 0 || clipBytes.getSize() > 250000)
    {
        info.error = "Fragmento de audio inválido";
        return info;
    }

    const juce::String b64Audio = juce::Base64::toBase64(clipBytes.getData(), clipBytes.getSize());

    // Build Gemini multimodal request with inline audio/mp3
    auto* inlineObj = new juce::DynamicObject();
    inlineObj->setProperty("mime_type", "audio/mp3");
    inlineObj->setProperty("data", b64Audio);

    auto* audioPart = new juce::DynamicObject();
    audioPart->setProperty("inline_data", juce::var(inlineObj));

    auto* textPart = new juce::DynamicObject();
    textPart->setProperty("text", juce::String::fromUTF8(
        "Escucha este fragmento de canción e identifica el ARTISTA PRINCIPAL (sin feat., ft., & ni dúos) y el TÍTULO EXACTO. "
        "Responde ÚNICAMENTE con un objeto JSON válido sin markdown: "
        "{\"artist\":\"Nombre Artista\",\"title\":\"Nombre Canción\",\"confidence\":\"high|medium|low\"}. "
        "Si no puedes reconocerla con seguridad, responde {\"artist\":\"\",\"title\":\"\",\"confidence\":\"low\"}."));

    juce::Array<juce::var> parts;
    parts.add(juce::var(audioPart));
    parts.add(juce::var(textPart));

    auto* contentObj = new juce::DynamicObject();
    contentObj->setProperty("role", "user");
    contentObj->setProperty("parts", parts);

    juce::Array<juce::var> contents;
    contents.add(juce::var(contentObj));

    auto* genCfg = new juce::DynamicObject();
    genCfg->setProperty("temperature", 0.1);
    genCfg->setProperty("maxOutputTokens", 256);

    auto* payload = new juce::DynamicObject();
    payload->setProperty("contents", contents);
    payload->setProperty("generationConfig", juce::var(genCfg));

    auto model = AIService::getModel(AIProvider::Gemini);
    if (model.isEmpty())
        model = "gemini-2.5-flash";

    juce::String endpoint = "https://generativelanguage.googleapis.com/v1beta/models/" + model + ":generateContent";
    juce::URL url(endpoint);
    url = url.withPOSTData(juce::JSON::toString(juce::var(payload), false));

    auto opts = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inPostData)
                    .withHttpRequestCmd("POST")
                    .withExtraHeaders("Content-Type: application/json\r\nx-goog-api-key: " + apiKey)
                    .withConnectionTimeoutMs(25000);

    auto stream = url.createInputStream(opts);
    if (stream == nullptr)
    {
        info.error = "Sin respuesta de Gemini Audio";
        return info;
    }

    auto parsed = juce::JSON::parse(stream->readEntireStreamAsString());
    if (!parsed.isObject() || !parsed["candidates"].isArray() || parsed["candidates"].size() == 0)
        return info;

    auto respParts = parsed["candidates"][0]["content"]["parts"];
    if (!respParts.isArray() || respParts.size() == 0)
        return info;

    juce::String txt = respParts[0]["text"].toString().trim();
    int openBrace = txt.indexOfChar('{');
    int closeBrace = txt.lastIndexOfChar('}');
    if (openBrace < 0 || closeBrace <= openBrace)
        return info;

    auto inner = juce::JSON::parse(txt.substring(openBrace, closeBrace + 1));
    if (!inner.isObject())
        return info;

    auto conf = inner["confidence"].toString().trim().toLowerCase();
    auto artist = inner["artist"].toString().trim();
    auto title = inner["title"].toString().trim();

    if ((conf == "high" || conf == "medium") && artist.isNotEmpty() && title.isNotEmpty()
        && !isGenericTrackName(title))
    {
        info.success = true;
        info.artist = extractPrimaryArtist(artist);
        info.title = title;
        info.source = "gemini-audio";
    }
    return info;
}

IdentifiedTrackInfo AudioFingerprintService::identifyTrackBlocking(const juce::File& audioFile,
                                                                   juce::AudioFormatManager& formatManager)
{
    IdentifiedTrackInfo info;
    if (!audioFile.existsAsFile())
        return info;

    // Layer 1: Internal ID3 tags (instant, free)
    if (std::unique_ptr<juce::AudioFormatReader> rdr(formatManager.createReaderFor(audioFile)); rdr != nullptr)
    {
        auto id3Title = rdr->metadataValues.getValue("title", "").trim();
        auto id3Artist = rdr->metadataValues.getValue("artist", "").trim();
        if (id3Title.isNotEmpty() && !isGenericTrackName(id3Title) && id3Artist.isNotEmpty())
        {
            info.success = true;
            info.artist = extractPrimaryArtist(id3Artist);
            info.title = id3Title;
            info.source = "id3";
            return info;
        }
    }

    // Layer 2: Chromaprint fpcalc.exe + AcoustID (free acoustic fingerprint)
    auto acoust = tryAcoustIdLookup(audioFile);
    if (acoust.success)
        return acoust;

    // Layer 3: Gemini Audio Recognition (12s 32kbps snippet via ffmpeg)
    return tryGeminiAudioRecognition(audioFile);
}

juce::File AudioFingerprintService::applyMetadataAndRename(const juce::File& audioFile,
                                                           const juce::String& primaryArtist,
                                                           const juce::String& cleanTitle)
{
    if (!audioFile.existsAsFile())
        return audioFile;

    auto safeArtist = YouTubeService::sanitizeFilename(extractPrimaryArtist(primaryArtist));
    auto safeTitle = YouTubeService::sanitizeFilename(cleanTitle.trim());
    if (safeArtist.isEmpty() || safeTitle.isEmpty())
        return audioFile;

    auto ext = audioFile.getFileExtension();
    auto targetFile = audioFile.getParentDirectory().getChildFile(safeArtist + " - " + safeTitle + ext);

    // Losslessly embed ID3 tags if ffmpeg is available (no re-encoding!)
    auto ffmpeg = getFfmpegExecutable();
    if (ffmpeg.existsAsFile() && (ext.equalsIgnoreCase(".mp3") || ext.equalsIgnoreCase(".m4a")))
    {
        auto tmpOut = audioFile.getParentDirectory().getChildFile("._tagtmp_" + juce::Uuid().toString() + ext);
        juce::StringArray args;
        args.add(ffmpeg.getFullPathName());
        args.add("-y");
        args.add("-i");
        args.add(audioFile.getFullPathName());
        args.add("-c");
        args.add("copy");
        args.add("-metadata");
        args.add("artist=" + safeArtist);
        args.add("-metadata");
        args.add("title=" + safeTitle);
        args.add(tmpOut.getFullPathName());

        juce::ChildProcess proc;
        if (proc.start(args))
        {
            proc.readAllProcessOutput();
            proc.waitForProcessToFinish(15000);
        }

        if (tmpOut.existsAsFile() && tmpOut.getSize() > 10000)
        {
            if (targetFile == audioFile || !targetFile.existsAsFile())
            {
                audioFile.deleteFile();
                if (tmpOut.moveFileTo(targetFile))
                    return targetFile;
            }
            else
            {
                tmpOut.deleteFile();
                return targetFile;
            }
        }
        tmpOut.deleteFile();
    }

    // Fallback: direct rename if ffmpeg tagging wasn't needed/available
    if (targetFile != audioFile && !targetFile.existsAsFile())
    {
        if (audioFile.moveFileTo(targetFile))
            return targetFile;
    }
    return audioFile;
}
