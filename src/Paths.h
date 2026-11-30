// File system locations and string helpers.
#pragma once
#include "pch.h"

namespace Paths
{
    // Folder containing the executable.
    fs::path ExeDir();
    // <exe>\assets - the read-only application assets.
    fs::path AppAssets();
    // %USERPROFILE%\j2i.net\hows-my-driving - root of the "user folder".
    fs::path UserRoot();
    // %USERPROFILE%\j2i.net\hows-my-driving\assets
    fs::path UserAssets();
    // Videos\How's My Driving
    fs::path VideoFolder();
    // Creates the user folder hierarchy (audio\music, audio\effects, models, scenarios).
    void EnsureUserFolders();
    // True when the path is located inside the user folder.
    bool IsInUserFolder(const fs::path& p);

    std::string NewGuid();
    std::string ToUtf8(const std::wstring& w);
    std::wstring ToWide(const std::string& s);

    bool ReadFileBytes(const fs::path& p, std::vector<uint8_t>& out);
    bool ReadJsonFile(const fs::path& p, json& out);
    bool WriteTextFile(const fs::path& p, const std::string& text);

    // "YYYY-MM-DD-hh-mm-ss" for the current local time.
    std::string TimestampString();
}
