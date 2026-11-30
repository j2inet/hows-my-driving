#include "pch.h"
#include "Localization.h"
#include "Paths.h"

Localization& Loc()
{
    static Localization instance;
    return instance;
}

bool Localization::Load(const fs::path& file)
{
    json j;
    if (!Paths::ReadJsonFile(file, j))
        return false;
    m_languages.clear();
    m_tables.clear();
    if (j.contains("languages"))
    {
        for (auto& l : j["languages"])
            m_languages.push_back({ l.value("code", ""), Paths::ToWide(l.value("name", "")) });
    }
    if (j.contains("strings"))
    {
        for (auto& [lang, table] : j["strings"].items())
        {
            auto& t = m_tables[lang];
            for (auto& [key, value] : table.items())
                if (value.is_string())
                    t[key] = Paths::ToWide(value.get<std::string>());
        }
    }
    return true;
}

void Localization::SetLanguage(const std::string& code)
{
    if (m_tables.count(code))
        m_language = code;
    else
        m_language = "en-US";
}

const std::wstring& Localization::Get(const std::string& key) const
{
    auto lang = m_tables.find(m_language);
    if (lang != m_tables.end())
    {
        auto it = lang->second.find(key);
        if (it != lang->second.end())
            return it->second;
    }
    auto en = m_tables.find("en-US");
    if (en != m_tables.end())
    {
        auto it = en->second.find(key);
        if (it != en->second.end())
            return it->second;
    }
    auto& missing = m_missing[key];
    if (missing.empty())
        missing = Paths::ToWide(key);
    return missing;
}

bool Localization::Has(const std::string& key) const
{
    auto en = m_tables.find("en-US");
    return en != m_tables.end() && en->second.count(key) != 0;
}

std::wstring Localization::Format(const std::string& key, std::initializer_list<std::wstring> args) const
{
    std::wstring s = Get(key);
    int index = 0;
    for (const auto& a : args)
    {
        std::wstring token = L"{" + std::to_wstring(index++) + L"}";
        size_t pos;
        while ((pos = s.find(token)) != std::wstring::npos)
            s.replace(pos, token.size(), a);
    }
    return s;
}
