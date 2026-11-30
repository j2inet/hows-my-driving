// Title, Load Scenario, Settings and Credits screens.
#include "pch.h"
#include "App.h"
#include "Localization.h"
#include "Paths.h"
#include "Scene.h"

using namespace DirectX;

namespace
{
    const wchar_t* kAboutUrl = L"https://j2i.net/apps/hows-my-driving";

    // Text that may be a plain string or an object of { "en-US": "...", "ja-JP": "..." }.
    std::wstring LocalizedText(const json& j)
    {
        if (j.is_string())
            return Paths::ToWide(j.get<std::string>());
        if (j.is_object())
        {
            const std::string& lang = Loc().Language();
            if (j.contains(lang) && j[lang].is_string())
                return Paths::ToWide(j[lang].get<std::string>());
            if (j.contains("en-US") && j["en-US"].is_string())
                return Paths::ToWide(j["en-US"].get<std::string>());
            for (auto& [k, v] : j.items())
                if (v.is_string())
                    return Paths::ToWide(v.get<std::string>());
        }
        return {};
    }

    void DrawBackdrop(Ui& ui)
    {
        ui.FillGradient(UiRect{ 0, 0, ui.Width(), ui.Height() }, D2D1::ColorF(0.05f, 0.07f, 0.12f, 0.55f),
            D2D1::ColorF(0.02f, 0.02f, 0.04f, 0.85f));
    }

    // Keyboard / gamepad navigation for vertical menus.
    int MenuNavigation(Input& in, int focus, int count, bool& activate)
    {
        activate = false;
        if (count <= 0)
            return 0;
        if (in.KeyPressed(VK_DOWN) || in.PadPressed(XINPUT_GAMEPAD_DPAD_DOWN))
            focus = (focus + 1) % count;
        if (in.KeyPressed(VK_UP) || in.PadPressed(XINPUT_GAMEPAD_DPAD_UP))
            focus = (focus + count - 1) % count;
        if (in.KeyPressed(VK_RETURN) || in.PadPressed(XINPUT_GAMEPAD_A))
            activate = true;
        return focus;
    }
}

// =================================================================================================
// Title screen
// =================================================================================================
class TitleScreen : public IScreen
{
public:
    using IScreen::IScreen;

    void OnEnter() override
    {
        m_app.Audio().PlayMusic("title_theme");
        m_focus = 0;
    }

    void Update(float dt) override { m_spin += dt * 0.35f; }

    void Render3D() override
    {
        ModelDef* def = m_app.Models().Find("vehicle.car.sedan");
        if (!def && !m_app.Models().All().empty())
            def = m_app.Models().All().front().get();
        if (!def)
            return;
        Camera cam;
        float aspect = static_cast<float>(m_app.Gfx().Width()) / m_app.Gfx().Height();
        cam.position = { 7.5f * std::cos(m_spin), 7.5f * std::sin(m_spin), 2.4f };
        V3 target{ 0, 0, 0.6f };
        V3 dir = Normalize(target - cam.position);
        cam.yaw = AngleOf(dir.xy());
        cam.pitch = std::asin(dir.z);
        cam.nearZ = 0.1f;
        cam.farZ = 100;
        // Shift the car to the right third of the screen.
        V3 right = Normalize(Cross(cam.Forward(), V3(0, 0, 1)));
        cam.position = cam.position - right * (2.3f * std::min(aspect, 2.0f) / 1.78f);
        Lighting light;
        light.lightPosition = { 30, -40, 60 };
        light.ambientIntensity = 0.45f;
        int anim = -1;
        if (GltfModel* vis = m_app.Models().GetVisual(m_app.Gfx(), *def))
            anim = vis->FindAnimation(def->movingAnimation);
        m_app.Renderer().RenderModelOnly(m_app.Gfx(), m_app.Models(), *def, cam, XMMatrixIdentity(), light, anim,
            m_app.Time());
    }

    void DrawUi() override
    {
        Ui& ui = m_app.UI();
        const float W = ui.Width(), H = ui.Height();
        ui.FillGradient(UiRect{ 0, 0, W * 0.55f, H }, D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.85f),
            D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.55f));
        const float left = W * 0.07f;
        ui.Text(T("title.heading"), UiRect{ left, H * 0.08f, W * 0.8f, 80 }, 60, UiColors::Text, TextAlign::Left, true);
        ui.Text(T("title.byline"), UiRect{ left + 4, H * 0.08f + 78, W * 0.8f, 36 }, 24, UiColors::TextDim);

        struct Item
        {
            std::string key;
            std::function<void()> action;
        };
        std::vector<Item> items;
        fs::path last = m_app.Config().lastScenario;
        std::error_code ec;
        if (!last.empty() && fs::exists(last, ec))
            items.push_back({ "menu.continue", [this, last] { m_app.OpenEditorWith(last); } });
        items.push_back({ "menu.load", [this] { m_app.GoTo(ScreenId::LoadScenario); } });
        items.push_back({ "menu.create", [this] { m_app.OpenEditorNew(); } });
        items.push_back({ "menu.settings", [this] { m_app.GoTo(ScreenId::Settings); } });
        items.push_back({ "menu.credits", [this] { m_app.GoTo(ScreenId::Credits); } });
        items.push_back({ "menu.about", [this] {
                             ShellExecuteW(m_app.Hwnd(), L"open", kAboutUrl, nullptr, nullptr, SW_SHOWNORMAL);
                         } });
        items.push_back({ "menu.exit", [this] { m_app.Quit(); } });

        bool activate = false;
        m_focus = MenuNavigation(m_app.In(), std::min<int>(m_focus, static_cast<int>(items.size()) - 1),
            static_cast<int>(items.size()), activate);
        float y = H * 0.34f;
        for (size_t i = 0; i < items.size(); ++i)
        {
            UiRect r{ left, y, 340, 50 };
            bool focused = static_cast<int>(i) == m_focus;
            if (ui.ButtonAt(items[i].key, T(items[i].key), r, focused, 20) || (activate && focused))
            {
                items[i].action();
                break;
            }
            if (r.Contains(m_app.In().MouseX(), m_app.In().MouseY()))
                m_focus = static_cast<int>(i);
            y += 60;
        }
        ui.Text(T("title.footer"), UiRect{ left, H - 40, W - left * 2, 24 }, 13, UiColors::TextDim);
    }

private:
    float m_spin = 0;
    int m_focus = 0;
};

// =================================================================================================
// Load Scenario screen
// =================================================================================================
class LoadScreen : public IScreen
{
public:
    using IScreen::IScreen;

    void OnEnter() override
    {
        m_entries.clear();
        m_selected = -1;
        std::error_code ec;
        bool user = false;
        for (const auto& root : m_app.AssetRoots())
        {
            fs::path folder = root / L"scenarios";
            if (fs::exists(folder, ec))
            {
                for (auto& e : fs::directory_iterator(folder, ec))
                {
                    if (!e.is_regular_file() || _wcsicmp(e.path().extension().c_str(), L".scenario") != 0)
                        continue;
                    Entry entry;
                    entry.path = e.path();
                    entry.user = user;
                    std::string id;
                    if (!Scenario::ReadSummary(e.path(), entry.title, id))
                        continue;
                    auto t = fs::last_write_time(e.path(), ec);
                    entry.time = t;
                    m_entries.push_back(entry);
                }
            }
            user = true;
        }
        std::sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b) {
            if (a.user != b.user)
                return a.user; // user scenarios first
            return a.time > b.time;
        });
        if (!m_entries.empty())
            m_selected = 0;
    }

    void Update(float) override
    {
        if (m_app.In().KeyPressed(VK_ESCAPE) || m_app.In().PadPressed(XINPUT_GAMEPAD_B))
            m_app.GoTo(ScreenId::Title);
    }

    void DrawUi() override
    {
        Ui& ui = m_app.UI();
        DrawBackdrop(ui);
        const float W = ui.Width(), H = ui.Height();
        const float pw = std::min(700.0f, W - 40);
        ui.SetPanelPosition("load", (W - pw) / 2, 40);
        ui.BeginPanel("load", T("load.title"), 0, 0, pw);
        if (m_entries.empty())
            ui.Label(T("load.none"), UiColors::TextDim);
        else
        {
            ui.BeginScroll("list", std::max(200.0f, H - 220));
            for (size_t i = 0; i < m_entries.size(); ++i)
            {
                const auto& e = m_entries[i];
                std::wstring sub = e.user ? T("load.sourceUser") : T("load.sourceBuiltIn");
                sub += L"  •  " + e.path.filename().wstring();
                if (ui.ListItem("item" + std::to_string(i), e.title, sub, static_cast<int>(i) == m_selected))
                {
                    if (static_cast<int>(i) == m_selected && m_app.In().DoubleClicked())
                    {
                        Load();
                        break;
                    }
                    m_selected = static_cast<int>(i);
                }
            }
            ui.EndScroll();
        }
        float bw = (ui.ContentWidth() - 6) / 2;
        if (ui.Button(T("common.back"), false, bw))
            m_app.GoTo(ScreenId::Title);
        ui.SameLine();
        if (ui.Button(T("load.load"), true, bw, m_selected >= 0) || (m_app.In().KeyPressed(VK_RETURN) && m_selected >= 0))
            Load();
        ui.EndPanel();
    }

private:
    void Load()
    {
        if (m_selected >= 0 && m_selected < static_cast<int>(m_entries.size()))
            m_app.OpenEditorWith(m_entries[m_selected].path);
    }

    struct Entry
    {
        fs::path path;
        std::wstring title;
        bool user = false;
        fs::file_time_type time;
    };
    std::vector<Entry> m_entries;
    int m_selected = -1;
};

// =================================================================================================
// Settings screen
// =================================================================================================
class SettingsScreen : public IScreen
{
public:
    using IScreen::IScreen;

    void OnEnter() override
    {
        m_resolutions = m_app.Gfx().EnumerateResolutions();
        const auto& s = m_app.Config();
        if (std::find(m_resolutions.begin(), m_resolutions.end(), std::make_pair<UINT, UINT>(s.width, s.height)) ==
            m_resolutions.end())
            m_resolutions.emplace_back(s.width, s.height);
        std::sort(m_resolutions.begin(), m_resolutions.end());
        m_resIndex = 0;
        for (size_t i = 0; i < m_resolutions.size(); ++i)
            if (m_resolutions[i].first == static_cast<UINT>(s.width) && m_resolutions[i].second == static_cast<UINT>(s.height))
                m_resIndex = static_cast<int>(i);
        m_modeIndex = s.windowless ? 1 : 0;
        m_sound = s.soundVolume * 100;
        m_music = s.musicVolume * 100;
        m_langIndex = 0;
        const auto& langs = Loc().Languages();
        for (size_t i = 0; i < langs.size(); ++i)
            if (langs[i].code == Loc().Language())
                m_langIndex = static_cast<int>(i);
    }

    void Update(float) override
    {
        if (m_app.In().KeyPressed(VK_ESCAPE) || m_app.In().PadPressed(XINPUT_GAMEPAD_B))
            m_app.GoTo(ScreenId::Title);
    }

    void DrawUi() override
    {
        Ui& ui = m_app.UI();
        DrawBackdrop(ui);
        const float W = ui.Width();
        const float pw = std::min(520.0f, W - 40);
        ui.SetPanelPosition("settings", (W - pw) / 2, 60);
        ui.BeginPanel("settings", T("settings.title"), 0, 0, pw);
        auto& s = m_app.Config();

        std::vector<std::wstring> resNames;
        for (auto& r : m_resolutions)
            resNames.push_back(std::to_wstring(r.first) + L" × " + std::to_wstring(r.second));
        ui.Combo(T("settings.resolution"), m_resIndex, resNames);
        ui.Combo(T("settings.displayMode"), m_modeIndex, { T("settings.windowed"), T("settings.windowless") });
        ui.Spacing(4);
        if (ui.Slider(T("settings.soundVolume"), m_sound, 0, 100, L"%.0f%%"))
        {
            s.soundVolume = m_sound / 100.0f;
            m_app.Audio().SetEffectsVolume(s.soundVolume);
        }
        if (ui.Slider(T("settings.musicVolume"), m_music, 0, 100, L"%.0f%%"))
        {
            s.musicVolume = m_music / 100.0f;
            m_app.Audio().SetMusicVolume(s.musicVolume);
        }
        if (ui.Button(T("settings.testSound"), false))
            m_app.Audio().PlayEffect("horn");

        std::vector<std::wstring> langNames;
        for (auto& l : Loc().Languages())
            langNames.push_back(l.name);
        if (ui.Combo(T("settings.language"), m_langIndex, langNames) && m_langIndex < static_cast<int>(Loc().Languages().size()))
        {
            s.language = Loc().Languages()[m_langIndex].code;
            m_app.ApplySettings(false);
        }
        ui.Spacing(8);
        float bw = (ui.ContentWidth() - 6) / 2;
        if (ui.Button(T("common.back"), false, bw))
        {
            m_app.Config().Save();
            m_app.GoTo(ScreenId::Title);
        }
        ui.SameLine();
        if (ui.Button(T("settings.apply"), true, bw))
        {
            if (m_resIndex >= 0 && m_resIndex < static_cast<int>(m_resolutions.size()))
            {
                s.width = static_cast<int>(m_resolutions[m_resIndex].first);
                s.height = static_cast<int>(m_resolutions[m_resIndex].second);
            }
            s.windowless = m_modeIndex == 1;
            m_app.ApplySettings(true);
        }
        ui.EndPanel();
    }

private:
    std::vector<std::pair<UINT, UINT>> m_resolutions;
    int m_resIndex = 0, m_modeIndex = 0, m_langIndex = 0;
    float m_sound = 80, m_music = 60;
};

// =================================================================================================
// Credits screen – a horizontally scrolling strip of credit columns sourced from assets\credits.json.
// =================================================================================================
class CreditsScreen : public IScreen
{
public:
    using IScreen::IScreen;

    void OnEnter() override
    {
        m_offset = 0;
        m_columns.clear();
        json j;
        if (!Paths::ReadJsonFile(Paths::AppAssets() / L"credits.json", j))
            return;
        if (j.contains("sections"))
        {
            for (const auto& s : j["sections"])
            {
                Column c;
                c.heading = LocalizedText(s.value("heading", json()));
                for (const auto& r : s.value("roles", json::array()))
                {
                    Role role;
                    role.title = LocalizedText(r.value("role", json()));
                    for (const auto& n : r.value("names", json::array()))
                        role.names.push_back(LocalizedText(n));
                    c.roles.push_back(role);
                }
                m_columns.push_back(c);
            }
        }
        if (j.contains("acknowledgements"))
        {
            Column c;
            c.heading = T("credits.acknowledgements");
            c.isAcknowledgements = true;
            for (const auto& a : j["acknowledgements"])
                c.acks.push_back({ LocalizedText(a.value("text", json())), LocalizedText(a.value("by", json())) });
            if (!c.acks.empty())
                m_columns.push_back(c);
        }
    }

    void Update(float dt) override
    {
        Input& in = m_app.In();
        if (in.KeyPressed(VK_ESCAPE) || in.PadPressed(XINPUT_GAMEPAD_B))
            m_app.GoTo(ScreenId::Title);
        float speed = 70.0f;
        if (in.KeyDown(VK_RIGHT) || in.PadDown(XINPUT_GAMEPAD_DPAD_RIGHT))
            speed = 400;
        if (in.KeyDown(VK_LEFT) || in.PadDown(XINPUT_GAMEPAD_DPAD_LEFT))
            speed = -400;
        m_offset += speed * dt;
    }

    void DrawUi() override
    {
        Ui& ui = m_app.UI();
        const float W = ui.Width(), H = ui.Height();
        ui.FillGradient(UiRect{ 0, 0, W, H }, D2D1::ColorF(0.03f, 0.04f, 0.09f, 1), D2D1::ColorF(0.0f, 0.0f, 0.0f, 1));
        ui.Text(T("credits.title"), UiRect{ 0, 30, W, 50 }, 36, UiColors::Text, TextAlign::Center, true);

        const float colW = 380, gap = 80;
        float total = 0;
        std::vector<float> widths;
        for (const auto& c : m_columns)
        {
            float w = c.isAcknowledgements ? std::max(colW, 460.0f) : colW;
            widths.push_back(w);
            total += w + gap;
        }
        if (total <= 0)
        {
            ui.Text(T("credits.none"), UiRect{ 0, H / 2 - 20, W, 40 }, 20, UiColors::TextDim, TextAlign::Center);
        }
        else
        {
            // Loop: the strip enters from the right edge and leaves on the left.
            float cycle = total + W;
            float off = std::fmod(m_offset, cycle);
            if (off < 0)
                off += cycle;
            float x = W - off;
            const float top = 120;
            for (size_t i = 0; i < m_columns.size(); ++i)
            {
                const auto& c = m_columns[i];
                float w = widths[i];
                if (x + w > 0 && x < W)
                {
                    float y = top;
                    ui.Text(c.heading, UiRect{ x, y, w, 44 }, 30, D2D1::ColorF(0.98f, 0.8f, 0.2f, 1), TextAlign::Left, true);
                    y += 56;
                    if (!c.isAcknowledgements)
                    {
                        for (const auto& r : c.roles)
                        {
                            ui.Text(r.title, UiRect{ x, y, w, 30 }, 20, UiColors::AccentHover, TextAlign::Left, true);
                            y += 32;
                            for (const auto& n : r.names)
                            {
                                ui.Text(n, UiRect{ x + 12, y, w - 12, 26 }, 18, UiColors::Text);
                                y += 26;
                            }
                            y += 18;
                        }
                    }
                    else
                    {
                        for (const auto& a : c.acks)
                        {
                            std::wstring quote = L"“" + a.first + L"”";
                            float h = ui.Measure(quote, 18, false, w).height;
                            ui.Text(quote, UiRect{ x, y, w, h + 4 }, 18, UiColors::Text, TextAlign::Left, false, true);
                            y += h + 6;
                            ui.Text(L"— " + a.second, UiRect{ x + 20, y, w - 20, 24 }, 16, UiColors::TextDim);
                            y += 40;
                        }
                    }
                }
                x += w + gap;
            }
        }
        if (ui.ButtonAt("back", T("common.back"), UiRect{ W / 2 - 100, H - 70, 200, 44 }, false, 16))
            m_app.GoTo(ScreenId::Title);
    }

private:
    struct Role
    {
        std::wstring title;
        std::vector<std::wstring> names;
    };
    struct Column
    {
        std::wstring heading;
        std::vector<Role> roles;
        std::vector<std::pair<std::wstring, std::wstring>> acks;
        bool isAcknowledgements = false;
    };
    std::vector<Column> m_columns;
    float m_offset = 0;
};

std::unique_ptr<IScreen> CreateTitleScreen(App& app) { return std::make_unique<TitleScreen>(app); }
std::unique_ptr<IScreen> CreateLoadScreen(App& app) { return std::make_unique<LoadScreen>(app); }
std::unique_ptr<IScreen> CreateSettingsScreen(App& app) { return std::make_unique<SettingsScreen>(app); }
std::unique_ptr<IScreen> CreateCreditsScreen(App& app) { return std::make_unique<CreditsScreen>(app); }
