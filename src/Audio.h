// XAudio2 playback of music and sound effects. Files are decoded to PCM with the Media Foundation source reader,
// so any format Media Foundation understands (wav, mp3, wma, m4a/aac, flac...) can be used.
#pragma once
#include "pch.h"

class AudioEngine
{
public:
    bool Initialize();
    void Shutdown();
    // Releases finished one-shot voices. Call once per frame.
    void Update();

    // Scans <assets>\audio\effects and <assets>\audio\music of every asset root (later roots override earlier ones).
    void ScanFolders(const std::vector<fs::path>& assetRoots);

    // Plays a one-shot effect by name (file name without extension, e.g. "horn").
    void PlayEffect(const std::string& name, float volume = 1.0f, float pitch = 1.0f);
    // Starts a looping effect; returns a handle (0 on failure).
    int StartLoop(const std::string& name, float volume = 1.0f);
    void StopLoop(int handle);
    void StopAllLoops();

    // Plays a music track by name (or the first music file if the name is not found).
    void PlayMusic(const std::string& name);
    void StopMusic();

    void SetMusicVolume(float v);
    void SetEffectsVolume(float v);

private:
    struct Sound
    {
        WAVEFORMATEX format{};
        std::vector<uint8_t> data;
    };
    struct Voice
    {
        IXAudio2SourceVoice* voice = nullptr;
        std::shared_ptr<Sound> sound;
        int handle = 0;
        bool looping = false;
    };

    std::shared_ptr<Sound> GetSound(const std::string& name, bool music);
    static std::shared_ptr<Sound> Decode(const fs::path& path);
    IXAudio2SourceVoice* CreateVoice(const std::shared_ptr<Sound>& s, IXAudio2SubmixVoice* target, bool loop);

    ComPtr<IXAudio2> m_xaudio;
    IXAudio2MasteringVoice* m_master = nullptr;
    IXAudio2SubmixVoice* m_musicBus = nullptr;
    IXAudio2SubmixVoice* m_effectsBus = nullptr;

    std::map<std::string, fs::path> m_effectFiles;
    std::map<std::string, fs::path> m_musicFiles;
    std::map<std::string, std::shared_ptr<Sound>> m_cache;

    std::vector<Voice> m_voices;
    Voice m_music;
    std::string m_musicName;
    int m_nextHandle = 1;
};
