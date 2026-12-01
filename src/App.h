// Application shell: window, main loop, shared services and screen navigation.
#pragma once
#include "pch.h"
#include "Audio.h"
#include "Graphics.h"
#include "Input.h"
#include "Model.h"
#include "SceneRenderer.h"
#include "Settings.h"
#include "Simulation.h"
#include "SpaceMouse.h"
#include "Ui.h"

class App;

class IScreen
{
public:
    explicit IScreen(App& app) : m_app(app) {}
    virtual ~IScreen() = default;
    virtual void OnEnter() {}
    virtual void OnLeave() {}
    // Input handling and simulation, before rendering.
    virtual void Update(float dt) = 0;
    // 3D rendering into the back buffer.
    virtual void Render3D() {}
    // Called after Render3D and before the UI is drawn (used to capture video frames).
    virtual void AfterRender3D() {}
    // 2D UI (Direct2D) – also handles widget interaction.
    virtual void DrawUi() = 0;

protected:
    App& m_app;
};

enum class ScreenId
{
    Title,
    LoadScenario,
    Settings,
    Credits,
    Editor,
};

class App
{
public:
    App();
    ~App();
    bool Initialize(HINSTANCE instance, int showCommand);
    int Run();
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    // Navigation
    void GoTo(ScreenId id);
    void OpenEditorNew();
    bool OpenEditorWith(const fs::path& scenarioPath);
    void Quit() { m_quit = true; }

    // Applies resolution / window mode / volume / language from settings.
    void ApplySettings(bool displayChanged);
    // Asset roots: application assets first, then the user folder (which can override/augment).
    std::vector<fs::path> AssetRoots() const;
    // Rescans models and audio (e.g. after the user adds files).
    void RescanAssets();
    ID2D1Bitmap* Icon(const fs::path& path);

    Graphics& Gfx() { return m_gfx; }
    Input& In() { return m_input; }
    SpaceMouse& Ndof() { return m_spaceMouse; }
    Ui& UI() { return m_ui; }
    AudioEngine& Audio() { return m_audio; }
    ModelLibrary& Models() { return m_models; }
    SceneRenderer& Renderer() { return m_renderer; }
    Simulation& Sim() { return m_sim; }
    Settings& Config() { return m_settings; }
    HWND Hwnd() const { return m_hwnd; }
    float Time() const { return m_time; }

private:
    void CreateMainWindow(int showCommand);
    void ApplyWindowMode();
    void Frame(float dt);

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    bool m_quit = false;
    bool m_initialized = false;
    float m_time = 0;
    float m_mouseScaleX = 1, m_mouseScaleY = 1;
    bool m_minimized = false;

    Graphics m_gfx;
    Input m_input;
    SpaceMouse m_spaceMouse;
    Ui m_ui;
    AudioEngine m_audio;
    ModelLibrary m_models;
    SceneRenderer m_renderer;
    Simulation m_sim;
    Settings m_settings;

    std::map<std::wstring, ComPtr<ID2D1Bitmap>> m_icons;
    std::map<ScreenId, std::unique_ptr<IScreen>> m_screens;
    IScreen* m_current = nullptr;
    ScreenId m_currentId = ScreenId::Title;
    std::optional<ScreenId> m_pending;
};

// Screen factories (implemented in their own files).
std::unique_ptr<IScreen> CreateTitleScreen(App& app);
std::unique_ptr<IScreen> CreateLoadScreen(App& app);
std::unique_ptr<IScreen> CreateSettingsScreen(App& app);
std::unique_ptr<IScreen> CreateCreditsScreen(App& app);
std::unique_ptr<IScreen> CreateEditorScreen(App& app);

// Editor entry points used by the menus.
void EditorNewScenario(IScreen* editor);
bool EditorLoadScenario(IScreen* editor, const fs::path& path);
