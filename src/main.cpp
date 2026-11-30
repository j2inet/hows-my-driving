// How's My Driving - entry point.
#include "pch.h"
#include "App.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
        return 1;
    int result = 1;
    {
        App app;
        if (app.Initialize(instance, showCommand))
            result = app.Run();
    }
    CoUninitialize();
    return result;
}
