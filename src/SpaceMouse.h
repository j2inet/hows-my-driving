// 3Dconnexion 3D mouse (SpaceMouse / SpaceNavigator / SpacePilot...) support.
//
// Uses the Win32 Raw Input interface to the device as an HID multi-axis controller (usage page 0x01, usage 0x08),
// which is the raw-input method documented by the 3Dconnexion 3DxWare SDK. It works with the 3DxWare driver
// installed and needs no additional DLLs. Input is only received while the window is in the foreground.
#pragma once
#include "pch.h"

class SpaceMouse
{
public:
    enum Axis
    {
        PanRight = 0, // push the cap right
        PanForward,   // push the cap away from you
        Lift,         // pull the cap up
        Tilt,         // tilt the cap back (look up)
        Roll,         // tilt the cap right
        Spin,         // twist the cap counter-clockwise (seen from above)
        AxisCount
    };

    // Registers the window for HID multi-axis controller input.
    bool Register(HWND hwnd);
    // WM_INPUT handler.
    void HandleRawInput(LPARAM lp);
    // Clears per-frame button edges and zeroes stale axes. Call before processing window messages.
    void BeginFrame();

    void Configure(bool enabled, float speed, const std::array<bool, AxisCount>& invert);

    // Shaped value in about -1.5..1.5 (deadzone, response curve, speed and inversion applied).
    float Value(Axis a) const;
    // True while any axis is deflected.
    bool Active() const;
    bool Detected() const { return m_detected; }
    bool ButtonDown(int index) const { return (m_buttons >> index) & 1u; }
    bool ButtonPressed(int index) const { return (m_pressed >> index) & 1u; }

private:
    static constexpr float kFullScale = 350.0f; // typical maximum raw deflection
    static constexpr float kDeadZone = 0.04f;

    bool m_enabled = true;
    float m_speed = 1.0f;
    std::array<bool, AxisCount> m_invert{};
    std::array<int16_t, 6> m_raw{}; // tx, ty, tz, rx, ry, rz as reported
    DWORD m_lastReport = 0;
    uint32_t m_buttons = 0;
    uint32_t m_pressed = 0;
    bool m_detected = false;
};
