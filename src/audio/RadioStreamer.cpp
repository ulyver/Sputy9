#include "RadioStreamer.h"
#include "AudioEngine.h"
#include "../services/SecretStore.h"
#include <thread>

// ==============================================================================
// Custom OutputStream that writes encoded Ogg Vorbis bytes directly to Icecast2
// ==============================================================================
class RadioStreamer::IcecastSocketOutputStream : public juce::OutputStream
{
public:
    IcecastSocketOutputStream(juce::StreamingSocket* sock, std::atomic<int64_t>& byteCounter)
        : socket(sock), bytesSentCounter(byteCounter)
    {
    }

    void flush() override {}

    bool setPosition(juce::int64) override { return false; }

    juce::int64 getPosition() override { return totalWritten; }

    bool write(const void* dataToWrite, size_t numberOfBytes) override
    {
        if (socket == nullptr || !socket->isConnected() || failed)
            return false;

        if (numberOfBytes == 0)
            return true;

        const auto* ptr = static_cast<const uint8_t*>(dataToWrite);
        size_t remaining = numberOfBytes;

        while (remaining > 0)
        {
            if (socket->waitUntilReady(false, 2000) <= 0)
            {
                failed = true;
                return false;
            }

            int written = socket->write(ptr, (int)juce::jmin<size_t>(remaining, 16384));
            if (written <= 0)
            {
                failed = true;
                return false;
            }

            ptr += written;
            remaining -= (size_t)written;
            totalWritten += written;
            bytesSentCounter.fetch_add(written, std::memory_order_relaxed);
        }

        return true;
    }

    bool hasFailed() const { return failed; }

private:
    juce::StreamingSocket* socket { nullptr };
    std::atomic<int64_t>& bytesSentCounter;
    juce::int64 totalWritten { 0 };
    bool failed { false };
};

// ==============================================================================
// RadioStreamer Implementation
// ==============================================================================
RadioStreamer::RadioStreamer()
    : juce::Thread("DiscPro Icecast Radio Streamer")
{
    fifoBuffer.setSize(2, fifoSize);
}

RadioStreamer::~RadioStreamer()
{
    stopStreaming();
}

RadioConfig RadioStreamer::loadConfig()
{
    RadioConfig cfg;
    auto file = AudioEngine::getSettingsFile();
    if (file.existsAsFile())
    {
        auto json = juce::JSON::parse(file);
        if (json.isObject())
        {
            if (json.hasProperty("radioHost"))          cfg.host = json["radioHost"].toString().trim();
            if (json.hasProperty("radioPort"))          cfg.port = (int)json["radioPort"];
            if (json.hasProperty("radioMount"))         cfg.mount = json["radioMount"].toString().trim();
            if (json.hasProperty("radioUsername"))      cfg.username = json["radioUsername"].toString().trim();
            if (json.hasProperty("radioStationName"))   cfg.stationName = json["radioStationName"].toString().trim();
            if (json.hasProperty("radioDescription"))   cfg.stationDescription = json["radioDescription"].toString().trim();
            if (json.hasProperty("radioGenre"))         cfg.genre = json["radioGenre"].toString().trim();
            if (json.hasProperty("radioPublicUrl"))     cfg.publicUrl = json["radioPublicUrl"].toString().trim();
            if (json.hasProperty("radioQualityIndex"))  cfg.qualityIndex = juce::jlimit(0, 10, (int)json["radioQualityIndex"]);
            if (json.hasProperty("radioAutoReconnect")) cfg.autoReconnect = (bool)json["radioAutoReconnect"];
        }
    }

    if (cfg.host.isEmpty()) cfg.host = "127.0.0.1";
    if (cfg.port <= 0 || cfg.port > 65535) cfg.port = 8000;
    if (cfg.mount.isEmpty()) cfg.mount = "/radio.ogg";
    if (!cfg.mount.startsWithChar('/')) cfg.mount = "/" + cfg.mount;
    if (cfg.username.isEmpty()) cfg.username = "source";

    const auto securePwd = SecretStore::read("radio/icecast_source_password").trim();
    if (securePwd.isNotEmpty())
        cfg.password = securePwd;

    return cfg;
}

void RadioStreamer::saveConfig(const RadioConfig& cfg)
{
    auto file = AudioEngine::getSettingsFile();
    juce::var json;
    if (file.existsAsFile())
        json = juce::JSON::parse(file);
    if (!json.isObject())
        json = juce::var(new juce::DynamicObject());

    if (auto* obj = json.getDynamicObject())
    {
        obj->setProperty("radioHost", cfg.host.trim());
        obj->setProperty("radioPort", cfg.port);
        obj->setProperty("radioMount", cfg.mount.trim());
        obj->setProperty("radioUsername", cfg.username.trim());
        obj->setProperty("radioStationName", cfg.stationName.trim());
        obj->setProperty("radioDescription", cfg.stationDescription.trim());
        obj->setProperty("radioGenre", cfg.genre.trim());
        obj->setProperty("radioPublicUrl", cfg.publicUrl.trim());
        obj->setProperty("radioQualityIndex", juce::jlimit(0, 10, cfg.qualityIndex));
        obj->setProperty("radioAutoReconnect", cfg.autoReconnect);
    }

    file.replaceWithText(juce::JSON::toString(json));

    if (cfg.password.isNotEmpty())
        SecretStore::write("radio/icecast_source_password", cfg.password);
}

bool RadioStreamer::startStreaming(const RadioConfig& config, double sampleRate, int numChannels)
{
    stopStreaming();

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        activeConfig = config;
        if (!activeConfig.mount.startsWithChar('/'))
            activeConfig.mount = "/" + activeConfig.mount;
        lastError.clear();
        statusText = "CONNECTING";
    }

    currentSampleRate = (sampleRate > 8000.0) ? sampleRate : 44100.0;
    channels = juce::jlimit(1, 2, numChannels);
    bytesSent.store(0, std::memory_order_relaxed);
    totalStreamedSamples.store(0, std::memory_order_relaxed);
    durationSeconds.store(0.0, std::memory_order_relaxed);
    connected.store(false, std::memory_order_relaxed);

    fifo.reset();
    fifoBuffer.clear();
    streaming.store(true, std::memory_order_release);

    startThread(juce::Thread::Priority::normal);
    return true;
}

void RadioStreamer::stopStreaming()
{
    if (streaming.exchange(false, std::memory_order_acq_rel))
    {
        signalThreadShouldExit();
        wakeEvent.signal();
        stopThread(4000);
    }
    connected.store(false, std::memory_order_relaxed);
    setStatusText("OFFLINE");
}

void RadioStreamer::pushAudioBlock(const juce::AudioBuffer<float>& buffer, int numSamples)
{
    if (!streaming.load(std::memory_order_relaxed) || numSamples <= 0)
        return;

    int start1, size1, start2, size2;
    fifo.prepareToWrite(numSamples, start1, size1, start2, size2);

    const int numChannelsToCopy = juce::jmin(channels, buffer.getNumChannels());

    if (size1 > 0)
    {
        for (int ch = 0; ch < numChannelsToCopy; ++ch)
            fifoBuffer.copyFrom(ch, start1, buffer, ch, 0, size1);
    }

    if (size2 > 0)
    {
        for (int ch = 0; ch < numChannelsToCopy; ++ch)
            fifoBuffer.copyFrom(ch, start2, buffer, ch, size1, size2);
    }

    fifo.finishedWrite(size1 + size2);
    wakeEvent.signal();
}

bool RadioStreamer::connectAndHandshake(std::unique_ptr<juce::StreamingSocket>& outSocket, juce::String& outError)
{
    auto cfg = getActiveConfig();
    auto sock = std::make_unique<juce::StreamingSocket>();

    if (!sock->connect(cfg.host, cfg.port, 5000))
    {
        outError = "No se pudo conectar a Icecast2 en " + cfg.host + ":" + juce::String(cfg.port);
        return false;
    }

    const juce::String authRaw = cfg.username + ":" + cfg.password;
    const juce::String authB64 = juce::Base64::toBase64(authRaw.toRawUTF8(), authRaw.getNumBytesAsUTF8());

    // Icecast 2.4+ standard HTTP/1.1 PUT source handshake with 100-continue
    juce::String req;
    req << "PUT " << cfg.mount << " HTTP/1.1\r\n"
        << "Host: " << cfg.host << ":" << cfg.port << "\r\n"
        << "Authorization: Basic " << authB64 << "\r\n"
        << "Content-Type: application/ogg\r\n"
        << "User-Agent: DiscNativePro-Radio/" << DISCNATIVEPRO_VERSION << "\r\n"
        << "Ice-Name: " << cfg.stationName << "\r\n"
        << "Ice-Description: " << cfg.stationDescription << "\r\n"
        << "Ice-Genre: " << cfg.genre << "\r\n"
        << "Ice-Public: 0\r\n"
        << "Ice-Audio-Info: samplerate=" << (int)currentSampleRate << ";channels=" << channels << "\r\n"
        << "Expect: 100-continue\r\n"
        << "\r\n";

    const auto utf8 = req.toRawUTF8();
    const int reqLen = (int)req.getNumBytesAsUTF8();
    if (sock->write(utf8, reqLen) != reqLen)
    {
        outError = "Error enviando cabecera HTTP PUT a Icecast2.";
        return false;
    }

    // Read server response header
    if (sock->waitUntilReady(true, 4000) <= 0)
    {
        outError = "Timeout esperando respuesta de Icecast2.";
        return false;
    }

    char respBuf[1024] = { 0 };
    int bytesRead = sock->read(respBuf, sizeof(respBuf) - 1, false);
    if (bytesRead <= 0)
    {
        outError = "Icecast2 cerró la conexión durante el handshake.";
        return false;
    }

    juce::String respStr = juce::String::fromUTF8(respBuf, bytesRead);
    auto firstLine = respStr.upToFirstOccurrenceOf("\r\n", false, false).trim();

    if (firstLine.contains("100") || firstLine.contains("200"))
    {
        outSocket = std::move(sock);
        return true;
    }

    outError = "Icecast2 rechazó la conexión: " + firstLine;
    return false;
}

void RadioStreamer::run()
{
    juce::AudioBuffer<float> tempBuffer(channels, 1024);

    while (!threadShouldExit() && streaming.load(std::memory_order_acquire))
    {
        setStatusText("CONNECTING");
        std::unique_ptr<juce::StreamingSocket> socket;
        juce::String err;

        if (!connectAndHandshake(socket, err))
        {
            connected.store(false, std::memory_order_relaxed);
            setLastError(err);
            setStatusText("ERROR");
            DBG("[RadioStreamer] " << err);

            if (!getActiveConfig().autoReconnect)
                break;

            // Backoff 3 seconds before reconnect attempt
            for (int i = 0; i < 30 && !threadShouldExit() && streaming.load(); ++i)
                juce::Thread::sleep(100);
            continue;
        }

        // Handshake succeeded — initialize JUCE native Ogg Vorbis encoder writing to socket
        auto* rawStream = new IcecastSocketOutputStream(socket.get(), bytesSent);
        juce::StringPairArray meta;
        auto cfg = getActiveConfig();
        meta.set(juce::OggVorbisAudioFormat::encoderName, "DiscNativePro AI DJ");
        meta.set(juce::OggVorbisAudioFormat::id3title, cfg.stationName);
        meta.set(juce::OggVorbisAudioFormat::id3genre, cfg.genre);

        juce::OggVorbisAudioFormat oggFormat;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            oggFormat.createWriterFor(rawStream,
                                      currentSampleRate,
                                      (unsigned int)channels,
                                      16,
                                      meta,
                                      cfg.qualityIndex));

        if (writer == nullptr)
        {
            delete rawStream;
            setLastError("No se pudo inicializar el codificador Ogg Vorbis.");
            setStatusText("ERROR");
            break;
        }

        connected.store(true, std::memory_order_relaxed);
        setLastError({});
        setStatusText("ON AIR");
        DBG("[RadioStreamer] Connected & streaming OGG Vorbis to " << cfg.host << ":" << cfg.port << cfg.mount);

        // Drain FIFO & stream encoded Ogg pages in real time
        while (!threadShouldExit() && streaming.load(std::memory_order_acquire))
        {
            wakeEvent.wait(25);

            int numReady = fifo.getNumReady();
            while (numReady > 0 && !threadShouldExit() && streaming.load(std::memory_order_acquire))
            {
                const int blockToRead = juce::jmin(numReady, tempBuffer.getNumSamples());
                int start1, size1, start2, size2;
                fifo.prepareToRead(blockToRead, start1, size1, start2, size2);

                if (size1 > 0)
                {
                    for (int ch = 0; ch < channels; ++ch)
                        tempBuffer.copyFrom(ch, 0, fifoBuffer, ch, start1, size1);
                }
                if (size2 > 0)
                {
                    for (int ch = 0; ch < channels; ++ch)
                        tempBuffer.copyFrom(ch, size1, fifoBuffer, ch, start2, size2);
                }

                fifo.finishedRead(size1 + size2);
                const int totalRead = size1 + size2;

                if (totalRead > 0)
                {
                    if (!writer->writeFromAudioSampleBuffer(tempBuffer, 0, totalRead) || rawStream->hasFailed())
                    {
                        setLastError("Se perdió la conexión con Icecast2.");
                        connected.store(false, std::memory_order_relaxed);
                        setStatusText("RECONNECTING");
                        break;
                    }

                    const int64_t total = totalStreamedSamples.fetch_add(totalRead, std::memory_order_relaxed) + totalRead;
                    durationSeconds.store((double)total / currentSampleRate, std::memory_order_relaxed);
                }

                numReady = fifo.getNumReady();
            }

            if (!connected.load(std::memory_order_relaxed))
                break;
        }

        // Clean shutdown of writer before closing socket
        writer.reset();
        if (socket != nullptr)
            socket->close();
        connected.store(false, std::memory_order_relaxed);

        if (!streaming.load(std::memory_order_acquire) || !getActiveConfig().autoReconnect)
            break;

        for (int i = 0; i < 20 && !threadShouldExit() && streaming.load(); ++i)
            juce::Thread::sleep(100);
    }

    streaming.store(false, std::memory_order_release);
    connected.store(false, std::memory_order_relaxed);
    if (getStatusText() != "ERROR")
        setStatusText("OFFLINE");
}

void RadioStreamer::updateNowPlaying(const juce::String& artist,
                                     const juce::String& title,
                                     const juce::String& blockName,
                                     const juce::String& nextSong)
{
    if (!connected.load(std::memory_order_relaxed))
        return;

    juce::String cleanArtist = artist.trim();
    if (cleanArtist.equalsIgnoreCase("Artista Local")
        || cleanArtist.equalsIgnoreCase("Local Artist")
        || cleanArtist.equalsIgnoreCase("Unknown Artist")
        || cleanArtist.equalsIgnoreCase("Desconocido")
        || cleanArtist == "--")
    {
        cleanArtist = {};
    }

    juce::String cleanTitle = title.trim();
    if (cleanTitle.isEmpty())
        return;

    // Avoid duplicating "Artist - Artist - Title" if title already embeds artist
    juce::String song;
    if (cleanArtist.isNotEmpty() && !cleanTitle.toLowerCase().startsWith(cleanArtist.toLowerCase() + " -"))
        song = cleanArtist + " - " + cleanTitle;
    else
        song = cleanTitle;

    const juce::String dedupKey = song + "|" + blockName.trim() + "|" + nextSong.trim();
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (dedupKey == lastMetadataSong)
            return;
        lastMetadataSong = dedupKey;
    }

    // 1. Write atomic now_playing.json directly into Icecast's web/ folder so OGG Vorbis web players
    // ALWAYS display full Artist + Title + Block + Next Track (Icecast 2.4 ignores /admin/metadata on OGG!).
    {
        auto* obj = new juce::DynamicObject();
        obj->setProperty("artist", cleanArtist);
        obj->setProperty("title", cleanTitle);
        obj->setProperty("display", song);
        obj->setProperty("block", blockName.trim());
        obj->setProperty("next", nextSong.trim());
        obj->setProperty("updatedAt", juce::Time::currentTimeMillis());
        const juce::String jsonText = juce::JSON::toString(juce::var(obj), false);

        auto writeJsonTo = [&](const juce::File& webDir) {
            if (webDir.isDirectory())
            {
                auto target = webDir.getChildFile("now_playing.json");
                juce::TemporaryFile tmp(target);
                if (tmp.getFile().replaceWithText(jsonText))
                    tmp.overwriteTargetFileWithTemporary();
            }
        };

        auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        writeJsonTo(exeDir.getParentDirectory().getChildFile("tools/icecast/web"));
        writeJsonTo(juce::File("C:/Users/DZL/.gemini/antigravity/scratch/tools/icecast/web"));
    }

    // 2. Also notify Icecast /admin/metadata with UTF-8 charset for external player compatibility
    const auto cfg = getActiveConfig();
    std::thread([cfg, song]() {
        const juce::String encodedSong = juce::URL::addEscapeChars(song, true);
        const juce::String urlStr = "http://" + cfg.host + ":" + juce::String(cfg.port)
            + "/admin/metadata?mount=" + juce::URL::addEscapeChars(cfg.mount, true)
            + "&mode=updinfo&charset=UTF-8&song=" + encodedSong;

        const juce::String authRaw = cfg.username + ":" + cfg.password;
        const juce::String authB64 = juce::Base64::toBase64(authRaw.toRawUTF8(), authRaw.getNumBytesAsUTF8());

        auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                           .withHttpRequestCmd("GET")
                           .withExtraHeaders("Authorization: Basic " + authB64 + "\r\nUser-Agent: DiscNativePro-Radio")
                           .withConnectionTimeoutMs(3000);

        auto stream = juce::URL(urlStr).createInputStream(options);
        juce::ignoreUnused(stream);
    }).detach();
}

juce::String RadioStreamer::getLastError() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return lastError;
}

juce::String RadioStreamer::getStatusText() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return statusText;
}

RadioConfig RadioStreamer::getActiveConfig() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return activeConfig;
}

void RadioStreamer::setLastError(const juce::String& err)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    lastError = err;
}

void RadioStreamer::setStatusText(const juce::String& status)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    statusText = status;
}
