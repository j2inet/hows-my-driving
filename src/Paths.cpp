#include "pch.h"
#include "Paths.h"

namespace Paths
{
    fs::path ExeDir()
    {
        wchar_t buffer[MAX_PATH * 4] = {};
        GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        return fs::path(buffer).parent_path();
    }

    fs::path AppAssets()
    {
        fs::path p = ExeDir() / L"assets";
        if (fs::exists(p))
            return p;
        // When run from the build output folder inside Visual Studio the assets may sit next to the project.
        fs::path dev = fs::current_path() / L"assets";
        if (fs::exists(dev))
            return dev;
        fs::path up = ExeDir() / L".." / L".." / L".." / L"assets";
        if (fs::exists(up))
            return fs::weakly_canonical(up);
        return p;
    }

    static fs::path HomeFolder()
    {
        PWSTR raw = nullptr;
        fs::path result;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &raw)))
            result = raw;
        if (raw)
            CoTaskMemFree(raw);
        if (result.empty())
        {
            wchar_t buffer[MAX_PATH] = {};
            if (GetEnvironmentVariableW(L"USERPROFILE", buffer, MAX_PATH))
                result = buffer;
        }
        return result;
    }

    fs::path UserRoot() { return HomeFolder() / L"j2i.net" / L"hows-my-driving"; }
    fs::path UserAssets() { return UserRoot() / L"assets"; }

    fs::path VideoFolder()
    {
        PWSTR raw = nullptr;
        fs::path result;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_CREATE, nullptr, &raw)))
            result = raw;
        if (raw)
            CoTaskMemFree(raw);
        if (result.empty())
            result = HomeFolder() / L"Videos";
        return result / L"How's My Driving";
    }

    void EnsureUserFolders()
    {
        std::error_code ec;
        fs::path a = UserAssets();
        fs::create_directories(a / L"audio" / L"music", ec);
        fs::create_directories(a / L"audio" / L"effects", ec);
        fs::create_directories(a / L"models", ec);
        fs::create_directories(a / L"scenarios", ec);
    }

    bool IsInUserFolder(const fs::path& p)
    {
        std::wstring root = fs::weakly_canonical(UserRoot()).wstring();
        std::wstring path = fs::weakly_canonical(p).wstring();
        if (path.size() < root.size())
            return false;
        return _wcsnicmp(root.c_str(), path.c_str(), root.size()) == 0;
    }

    std::string NewGuid()
    {
        GUID g{};
        CoCreateGuid(&g);
        char buffer[64];
        snprintf(buffer, sizeof(buffer), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            static_cast<unsigned long>(g.Data1), g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
            g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        return buffer;
    }

    std::string ToUtf8(const std::wstring& w)
    {
        if (w.empty())
            return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    }

    std::wstring ToWide(const std::string& s)
    {
        if (s.empty())
            return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }

    bool ReadFileBytes(const fs::path& p, std::vector<uint8_t>& out)
    {
        std::ifstream f(p, std::ios::binary);
        if (!f)
            return false;
        f.seekg(0, std::ios::end);
        auto size = f.tellg();
        f.seekg(0, std::ios::beg);
        out.resize(static_cast<size_t>(size));
        if (size > 0)
            f.read(reinterpret_cast<char*>(out.data()), size);
        return true;
    }

    bool ReadJsonFile(const fs::path& p, json& out)
    {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(p, bytes))
            return false;
        size_t start = 0;
        if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
            start = 3; // skip UTF-8 BOM
        try
        {
            out = json::parse(bytes.begin() + start, bytes.end(), nullptr, true, true);
            return true;
        }
        catch (const std::exception& e)
        {
            OutputDebugStringA(("JSON parse error in " + p.string() + ": " + e.what() + "\n").c_str());
            return false;
        }
    }

    bool WriteTextFile(const fs::path& p, const std::string& text)
    {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        fs::path temp = p;
        temp += L".tmp";
        {
            std::ofstream f(temp, std::ios::binary | std::ios::trunc);
            if (!f)
                return false;
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
            if (!f)
                return false;
        }
        return MoveFileExW(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }

    std::string TimestampString()
    {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char buffer[64];
        snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d-%02d-%02d-%02d", st.wYear, st.wMonth, st.wDay, st.wHour,
            st.wMinute, st.wSecond);
        return buffer;
    }
}
