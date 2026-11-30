// Loads every user-facing string from assets\strings.json.
#pragma once
#include "pch.h"

struct LanguageInfo
{
    std::string code;     // e.g. "en-US"
    std::wstring name;    // native display name
};

class Localization
{
public:
    bool Load(const fs::path& file);
    void SetLanguage(const std::string& code);
    const std::string& Language() const { return m_language; }
    const std::vector<LanguageInfo>& Languages() const { return m_languages; }

    // Returns the string for the key in the current language, falling back to en-US and finally the key.
    const std::wstring& Get(const std::string& key) const;
    // Like Get but replaces {0}, {1}... with the arguments.
    std::wstring Format(const std::string& key, std::initializer_list<std::wstring> args) const;
    // Returns true if the key exists in the string table.
    bool Has(const std::string& key) const;

private:
    std::string m_language = "en-US";
    std::vector<LanguageInfo> m_languages;
    std::unordered_map<std::string, std::unordered_map<std::string, std::wstring>> m_tables;
    mutable std::unordered_map<std::string, std::wstring> m_missing;
};

// Global accessor (the program has one active string table).
Localization& Loc();
inline const std::wstring& T(const std::string& key) { return Loc().Get(key); }
