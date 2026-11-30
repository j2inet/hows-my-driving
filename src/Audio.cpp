#include "pch.h"
#include "Audio.h"
#include "Paths.h"

bool AudioEngine::Initialize()
{
    if (FAILED(XAudio2Create(&m_xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR)))
        return false;
    if (FAILED(m_xaudio->CreateMasteringVoice(&m_master)))
    {
        m_xaudio.Reset();
        return false;
    }
    XAUDIO2_VOICE_DETAILS details{};
    m_master->GetVoiceDetails(&details);
    m_xaudio->CreateSubmixVoice(&m_musicBus, details.InputChannels, details.InputSampleRate);
    m_xaudio->CreateSubmixVoice(&m_effectsBus, details.InputChannels, details.InputSampleRate);
    return true;
}

void AudioEngine::Shutdown()
{
    StopMusic();
    for (auto& v : m_voices)
        if (v.voice)
            v.voice->DestroyVoice();
    m_voices.clear();
    if (m_musicBus)
        m_musicBus->DestroyVoice();
    if (m_effectsBus)
        m_effectsBus->DestroyVoice();
    if (m_master)
        m_master->DestroyVoice();
    m_musicBus = m_effectsBus = nullptr;
    m_master = nullptr;
    m_xaudio.Reset();
}

static bool IsAudioFile(const fs::path& p)
{
    std::wstring ext = p.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    return ext == L".wav" || ext == L".mp3" || ext == L".wma" || ext == L".m4a" || ext == L".aac" ||
           ext == L".flac";
}

void AudioEngine::ScanFolders(const std::vector<fs::path>& assetRoots)
{
    m_effectFiles.clear();
    m_musicFiles.clear();
    m_cache.clear();
    std::error_code ec;
    for (const auto& root : assetRoots)
    {
        for (auto [folder, map] : { std::pair{ root / L"audio" / L"effects", &m_effectFiles },
                                    std::pair{ root / L"audio" / L"music", &m_musicFiles } })
        {
            if (!fs::exists(folder, ec))
                continue;
            for (auto& entry : fs::directory_iterator(folder, ec))
                if (entry.is_regular_file() && IsAudioFile(entry.path()))
                    (*map)[Paths::ToUtf8(entry.path().stem().wstring())] = entry.path();
        }
    }
}

std::shared_ptr<AudioEngine::Sound> AudioEngine::Decode(const fs::path& path)
{
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)))
        return nullptr;
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);

    ComPtr<IMFMediaType> pcm;
    MFCreateMediaType(&pcm);
    pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, pcm.Get())))
        return nullptr;

    ComPtr<IMFMediaType> actual;
    reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &actual);
    WAVEFORMATEX* wfx = nullptr;
    UINT32 wfxSize = 0;
    if (FAILED(MFCreateWaveFormatExFromMFMediaType(actual.Get(), &wfx, &wfxSize)))
        return nullptr;
    auto sound = std::make_shared<Sound>();
    sound->format = *wfx;
    sound->format.wFormatTag = WAVE_FORMAT_PCM;
    sound->format.cbSize = 0;
    CoTaskMemFree(wfx);

    for (;;)
    {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags,
                nullptr, &sample)))
            break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
        if (!sample)
            continue;
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
            break;
        BYTE* p = nullptr;
        DWORD len = 0;
        if (SUCCEEDED(buffer->Lock(&p, nullptr, &len)))
        {
            sound->data.insert(sound->data.end(), p, p + len);
            buffer->Unlock();
        }
    }
    if (sound->data.empty())
        return nullptr;
    return sound;
}

std::shared_ptr<AudioEngine::Sound> AudioEngine::GetSound(const std::string& name, bool music)
{
    std::string key = (music ? "music:" : "fx:") + name;
    auto it = m_cache.find(key);
    if (it != m_cache.end())
        return it->second;
    auto& files = music ? m_musicFiles : m_effectFiles;
    auto f = files.find(name);
    if (f == files.end())
    {
        if (!music || files.empty())
            return nullptr;
        f = files.begin();
    }
    auto s = Decode(f->second);
    m_cache[key] = s;
    return s;
}

IXAudio2SourceVoice* AudioEngine::CreateVoice(const std::shared_ptr<Sound>& s, IXAudio2SubmixVoice* target, bool loop)
{
    if (!m_xaudio || !s)
        return nullptr;
    XAUDIO2_SEND_DESCRIPTOR send{ 0, target };
    XAUDIO2_VOICE_SENDS sends{ 1, &send };
    IXAudio2SourceVoice* voice = nullptr;
    if (FAILED(m_xaudio->CreateSourceVoice(&voice, &s->format, 0, 4.0f, nullptr, &sends)))
        return nullptr;
    XAUDIO2_BUFFER buf{};
    buf.AudioBytes = static_cast<UINT32>(s->data.size());
    buf.pAudioData = s->data.data();
    buf.Flags = XAUDIO2_END_OF_STREAM;
    buf.LoopCount = loop ? XAUDIO2_LOOP_INFINITE : 0;
    voice->SubmitSourceBuffer(&buf);
    return voice;
}

void AudioEngine::Update()
{
    for (auto it = m_voices.begin(); it != m_voices.end();)
    {
        XAUDIO2_VOICE_STATE st{};
        it->voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (!it->looping && st.BuffersQueued == 0)
        {
            it->voice->DestroyVoice();
            it = m_voices.erase(it);
        }
        else
            ++it;
    }
}

void AudioEngine::PlayEffect(const std::string& name, float volume, float pitch)
{
    if (m_voices.size() > 48)
        return; // keep the mixer from being flooded (e.g. many collisions at once)
    auto s = GetSound(name, false);
    auto* v = CreateVoice(s, m_effectsBus, false);
    if (!v)
        return;
    v->SetVolume(volume);
    v->SetFrequencyRatio(std::clamp(pitch, 0.25f, 4.0f));
    v->Start();
    m_voices.push_back({ v, s, 0, false });
}

int AudioEngine::StartLoop(const std::string& name, float volume)
{
    auto s = GetSound(name, false);
    auto* v = CreateVoice(s, m_effectsBus, true);
    if (!v)
        return 0;
    v->SetVolume(volume);
    v->Start();
    int h = m_nextHandle++;
    m_voices.push_back({ v, s, h, true });
    return h;
}

void AudioEngine::StopLoop(int handle)
{
    for (auto it = m_voices.begin(); it != m_voices.end(); ++it)
    {
        if (it->handle == handle && handle != 0)
        {
            it->voice->Stop();
            it->voice->DestroyVoice();
            m_voices.erase(it);
            return;
        }
    }
}

void AudioEngine::StopAllLoops()
{
    for (auto it = m_voices.begin(); it != m_voices.end();)
    {
        if (it->looping)
        {
            it->voice->Stop();
            it->voice->DestroyVoice();
            it = m_voices.erase(it);
        }
        else
            ++it;
    }
}

void AudioEngine::PlayMusic(const std::string& name)
{
    if (m_music.voice && m_musicName == name)
        return;
    StopMusic();
    auto s = GetSound(name, true);
    m_music.voice = CreateVoice(s, m_musicBus, true);
    if (m_music.voice)
    {
        m_music.sound = s;
        m_music.voice->Start();
        m_musicName = name;
    }
}

void AudioEngine::StopMusic()
{
    if (m_music.voice)
    {
        m_music.voice->Stop();
        m_music.voice->DestroyVoice();
    }
    m_music = {};
    m_musicName.clear();
}

void AudioEngine::SetMusicVolume(float v)
{
    if (m_musicBus)
        m_musicBus->SetVolume(std::clamp(v, 0.0f, 1.0f));
}

void AudioEngine::SetEffectsVolume(float v)
{
    if (m_effectsBus)
        m_effectsBus->SetVolume(std::clamp(v, 0.0f, 1.0f));
}
