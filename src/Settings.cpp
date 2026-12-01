#include "pch.h"
#include "Settings.h"
#include "Paths.h"

fs::path Settings::FilePath() { return Paths::UserRoot() / L"settings.json"; }

void Settings::Load()
{
    json j;
    if (!Paths::ReadJsonFile(FilePath(), j))
        return;
    width = std::max(640, j.value("width", width));
    height = std::max(480, j.value("height", height));
    windowless = j.value("windowless", windowless);
    soundVolume = std::clamp(j.value("soundVolume", soundVolume), 0.0f, 1.0f);
    musicVolume = std::clamp(j.value("musicVolume", musicVolume), 0.0f, 1.0f);
    language = j.value("language", language);
    lastScenario = Paths::ToWide(j.value("lastScenario", std::string()));
    spaceMouseEnabled = j.value("spaceMouseEnabled", spaceMouseEnabled);
    spaceMouseSpeed = std::clamp(j.value("spaceMouseSpeed", spaceMouseSpeed), 0.2f, 3.0f);
    if (j.contains("spaceMouseInvert") && j["spaceMouseInvert"].is_array())
        for (size_t i = 0; i < spaceMouseInvert.size() && i < j["spaceMouseInvert"].size(); ++i)
            spaceMouseInvert[i] = j["spaceMouseInvert"][i].is_boolean() && j["spaceMouseInvert"][i].get<bool>();
}

void Settings::Save() const
{
    json j;
    j["width"] = width;
    j["height"] = height;
    j["windowless"] = windowless;
    j["soundVolume"] = soundVolume;
    j["musicVolume"] = musicVolume;
    j["language"] = language;
    j["lastScenario"] = Paths::ToUtf8(lastScenario);
    j["spaceMouseEnabled"] = spaceMouseEnabled;
    j["spaceMouseSpeed"] = spaceMouseSpeed;
    j["spaceMouseInvert"] = spaceMouseInvert;
    Paths::WriteTextFile(FilePath(), j.dump(2));
}
