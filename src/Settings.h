// Persistent user settings stored in the user folder as settings.json.
#pragma once
#include "pch.h"

struct Settings
{
    int width = 1600;
    int height = 900;
    bool windowless = false;     // borderless full screen ("Windowless Mode")
    float soundVolume = 0.8f;    // 0..1 effects volume
    float musicVolume = 0.6f;    // 0..1 music volume
    std::string language = "";   // empty = detect from the OS
    std::wstring lastScenario;   // full path of the most recent scenario
    bool spaceMouseEnabled = true;          // 3Dconnexion 3D mouse camera control
    float spaceMouseSpeed = 1.0f;           // 0.2..3 multiplier
    std::array<bool, 6> spaceMouseInvert{}; // pan right, pan forward, lift, tilt, roll, spin

    void Load();
    void Save() const;
    static fs::path FilePath();
};
