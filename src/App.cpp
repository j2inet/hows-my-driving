#include "pch.h"
#include "App.h"
#include "Localization.h"
#include "Paths.h"

namespace
{
    const wchar_t* kWindowClass = L"HowsMyDrivingWindow";

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
        {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        if (app)
            return app->HandleMessage(hwnd, msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    std::string DetectLanguage()
    {
        wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
        GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH);
        std::wstring n = name;
        auto starts = [&](const wchar_t* p) { return n.rfind(p, 0) == 0; };
        if (starts(L"ja")) return "ja-JP";
        if (starts(L"es")) return "es-ES";
        if (starts(L"fr")) return "fr-FR";
        if (starts(L"de")) return "de-DE";
        if (starts(L"ru")) return "ru-RU";
        return "en-US";
    }
}

App::App() = default;

App::~App()
{
    for (auto& [id, s] : m_screens)
        s.reset();
    m_audio.Shutdown();
    m_icons.clear();
    m_gfx.Shutdown();
    if (m_initialized)
        MFShutdown();
}

std::vector<fs::path> App::AssetRoots() const { return { Paths::AppAssets(), Paths::UserAssets() }; }

bool App::Initialize(HINSTANCE instance, int showCommand)
{
    m_instance = instance;
    if (FAILED(MFStartup(MF_VERSION)))
    {
        MessageBoxW(nullptr, L"Media Foundation could not be started.", L"How's My Driving", MB_ICONERROR);
        return false;
    }
    m_initialized = true;
    Paths::EnsureUserFolders();
    m_settings.Load();

    if (!Loc().Load(Paths::AppAssets() / L"strings.json"))
        MessageBoxW(nullptr, L"assets\\strings.json could not be loaded.", L"How's My Driving", MB_ICONWARNING);
    if (m_settings.language.empty())
        m_settings.language = DetectLanguage();
    Loc().SetLanguage(m_settings.language);

    CreateMainWindow(showCommand);
    m_spaceMouse.Register(m_hwnd);
    m_spaceMouse.Configure(m_settings.spaceMouseEnabled, m_settings.spaceMouseSpeed, m_settings.spaceMouseInvert);
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    if (!m_gfx.Initialize(m_hwnd, m_settings.width, m_settings.height))
    {
        MessageBoxW(m_hwnd, T("error.graphics").c_str(), T("app.title").c_str(), MB_ICONERROR);
        return false;
    }
    ApplyWindowMode();
    if (!m_renderer.Initialize(m_gfx))
    {
        MessageBoxW(m_hwnd, T("error.shaders").c_str(), T("app.title").c_str(), MB_ICONERROR);
        return false;
    }
    m_ui.Initialize(m_gfx);
    m_ui.SetLanguage(Loc().Language());
    m_audio.Initialize(); // the program still runs (silently) without an audio device
    RescanAssets();
    m_audio.SetMusicVolume(m_settings.musicVolume);
    m_audio.SetEffectsVolume(m_settings.soundVolume);

    m_screens[ScreenId::Title] = CreateTitleScreen(*this);
    m_screens[ScreenId::LoadScenario] = CreateLoadScreen(*this);
    m_screens[ScreenId::Settings] = CreateSettingsScreen(*this);
    m_screens[ScreenId::Credits] = CreateCreditsScreen(*this);
    m_screens[ScreenId::Editor] = CreateEditorScreen(*this);
    m_currentId = ScreenId::Title;
    m_current = m_screens[m_currentId].get();
    m_current->OnEnter();
    return true;
}

void App::RescanAssets()
{
    auto roots = AssetRoots();
    m_models.Scan(roots);
    m_audio.ScanFolders(roots);
}

void App::CreateMainWindow(int showCommand)
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = m_instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(m_instance, MAKEINTRESOURCEW(1));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    RECT r{ 0, 0, m_settings.width, m_settings.height };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int w = r.right - r.left, h = r.bottom - r.top;
    int x = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - w) / 2);
    int y = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - h) / 2);
    m_hwnd = CreateWindowExW(0, kWindowClass, T("app.title").c_str(), WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr,
        nullptr, m_instance, this);
    ShowWindow(m_hwnd, showCommand);
    UpdateWindow(m_hwnd);
}

void App::ApplyWindowMode()
{
    if (m_settings.windowless)
    {
        // Borderless window covering the monitor; the back buffer keeps the selected resolution (stretched).
        HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(mon, &mi);
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(m_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    else
    {
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        RECT r{ 0, 0, m_settings.width, m_settings.height };
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        int w = r.right - r.left, h = r.bottom - r.top;
        int x = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - w) / 2);
        int y = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - h) / 2);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, x, y, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    m_gfx.Resize(m_settings.width, m_settings.height);
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float cw = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
    float ch = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
    m_mouseScaleX = m_gfx.Width() / cw;
    m_mouseScaleY = m_gfx.Height() / ch;
}

void App::ApplySettings(bool displayChanged)
{
    Loc().SetLanguage(m_settings.language);
    m_ui.SetLanguage(Loc().Language());
    SetWindowTextW(m_hwnd, T("app.title").c_str());
    m_audio.SetMusicVolume(m_settings.musicVolume);
    m_audio.SetEffectsVolume(m_settings.soundVolume);
    m_spaceMouse.Configure(m_settings.spaceMouseEnabled, m_settings.spaceMouseSpeed, m_settings.spaceMouseInvert);
    if (displayChanged)
        ApplyWindowMode();
    m_settings.Save();
}

ID2D1Bitmap* App::Icon(const fs::path& path)
{
    if (path.empty())
        return nullptr;
    auto it = m_icons.find(path.wstring());
    if (it != m_icons.end())
        return it->second.Get();
    auto bmp = m_gfx.LoadBitmap2D(path);
    m_icons[path.wstring()] = bmp;
    return bmp.Get();
}

void App::GoTo(ScreenId id) { m_pending = id; }

void App::OpenEditorNew()
{
    EditorNewScenario(m_screens[ScreenId::Editor].get());
    GoTo(ScreenId::Editor);
}

bool App::OpenEditorWith(const fs::path& scenarioPath)
{
    if (!EditorLoadScenario(m_screens[ScreenId::Editor].get(), scenarioPath))
    {
        MessageBoxW(m_hwnd, Loc().Format("error.loadScenario", { scenarioPath.wstring() }).c_str(),
            T("app.title").c_str(), MB_ICONWARNING);
        return false;
    }
    m_settings.lastScenario = scenarioPath.wstring();
    m_settings.Save();
    GoTo(ScreenId::Editor);
    return true;
}

LRESULT App::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    {
        // Mouse coordinates are converted to back-buffer pixels (they differ in windowless mode).
        int x = static_cast<int>(GET_X_LPARAM(lp) * m_mouseScaleX);
        int y = static_cast<int>(GET_Y_LPARAM(lp) * m_mouseScaleY);
        m_input.HandleMessage(msg, wp, MAKELPARAM(x, y));
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN)
            SetCapture(hwnd);
        else if (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP)
        {
            if (!(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)))
                ReleaseCapture();
        }
        return 0;
    }
    case WM_INPUT:
        m_spaceMouse.HandleRawInput(lp);
        break; // DefWindowProc must still see WM_INPUT
    case WM_MOUSEWHEEL:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_CHAR:
    case WM_KILLFOCUS:
        m_input.HandleMessage(msg, wp, lp);
        return 0;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN && (lp & (1 << 29)))
        {
            // Alt+Enter toggles windowless mode.
            m_settings.windowless = !m_settings.windowless;
            ApplySettings(true);
            return 0;
        }
        if (wp == VK_F4)
            break;
        m_input.HandleMessage(msg, wp, lp);
        return 0;
    case WM_SYSKEYUP:
        m_input.HandleMessage(msg, wp, lp);
        return 0;
    case WM_SIZE:
        m_minimized = wp == SIZE_MINIMIZED;
        if (!m_minimized && m_gfx.Device())
        {
            UINT w = LOWORD(lp), h = HIWORD(lp);
            if (!m_settings.windowless && w > 0 && h > 0)
                m_gfx.Resize(w, h); // windowed: the back buffer follows the window size
            m_mouseScaleX = m_gfx.Width() / static_cast<float>(std::max<UINT>(1, w));
            m_mouseScaleY = m_gfx.Height() / static_cast<float>(std::max<UINT>(1, h));
        }
        return 0;
    case WM_GETMINMAXINFO:
    {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize = { 800, 600 };
        return 0;
    }
    case WM_CLOSE:
        m_quit = true;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void App::Frame(float dt)
{
    if (m_pending)
    {
        if (m_current)
            m_current->OnLeave();
        m_currentId = *m_pending;
        m_current = m_screens[m_currentId].get();
        m_pending.reset();
        m_current->OnEnter();
    }
    m_input.PollGamepad();
    m_ui.BeginFrame(m_input, dt);
    m_current->Update(dt);

    const float clear[4] = { 0.45f, 0.62f, 0.85f, 1.0f };
    m_gfx.BeginScene(clear);
    m_current->Render3D();
    m_current->AfterRender3D();

    m_gfx.Begin2D();
    m_current->DrawUi();
    m_ui.EndFrame();
    m_gfx.End2D();
    m_gfx.Present(true);
    m_audio.Update();
}

int App::Run()
{
    using clock = std::chrono::steady_clock;
    auto last = clock::now();
    MSG msg{};
    while (!m_quit)
    {
        m_input.BeginFrame();
        m_spaceMouse.BeginFrame();
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                m_quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (m_quit)
            break;
        auto now = clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        dt = std::clamp(dt, 0.0f, 0.1f);
        m_time += dt;
        if (m_minimized)
        {
            Sleep(30);
            continue;
        }
        Frame(dt);
    }
    if (m_current)
        m_current->OnLeave();
    m_settings.Save();
    DestroyWindow(m_hwnd);
    return 0;
}
