// Keyboard, mouse and XInput state gathered from window messages each frame.
#pragma once
#include "pch.h"

class Input
{
public:
    // Called once per frame before processing messages to reset edge-triggered state.
    void BeginFrame();
    // Polls the first connected XInput controller.
    void PollGamepad();
    // Window message hook. Returns true if the message was consumed.
    void HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    bool KeyDown(int vk) const { return vk >= 0 && vk < 256 && m_keys[vk]; }
    bool KeyPressed(int vk) const { return vk >= 0 && vk < 256 && m_pressed[vk]; }
    bool Ctrl() const { return KeyDown(VK_CONTROL); }
    bool Shift() const { return KeyDown(VK_SHIFT); }

    // 0 = left, 1 = right, 2 = middle
    bool MouseDown(int b) const { return m_mouse[b]; }
    bool MousePressed(int b) const { return m_mousePressed[b]; }
    bool MouseReleased(int b) const { return m_mouseReleased[b]; }
    bool DoubleClicked() const { return m_doubleClick; }
    float MouseX() const { return m_mx; }
    float MouseY() const { return m_my; }
    float MouseDX() const { return m_mx - m_prevX; }
    float MouseDY() const { return m_my - m_prevY; }
    float Wheel() const { return m_wheel; } // notches, positive = away from user
    const std::wstring& Chars() const { return m_chars; }

    // Allow UI widgets to consume input so the 3D view does not react to it.
    void ConsumeMouse() { m_mouseConsumed = true; }
    bool MouseConsumed() const { return m_mouseConsumed; }
    void ConsumeKeyboard() { m_keyboardConsumed = true; }
    bool KeyboardConsumed() const { return m_keyboardConsumed; }
    void ClearChars() { m_chars.clear(); }

    // Gamepad
    bool PadConnected() const { return m_padConnected; }
    float LeftTrigger() const { return m_lt; }
    float RightTrigger() const { return m_rt; }
    float LeftStickX() const { return m_lx; }
    float LeftStickY() const { return m_ly; }
    bool PadPressed(WORD button) const { return (m_padButtons & button) && !(m_prevPadButtons & button); }
    bool PadDown(WORD button) const { return (m_padButtons & button) != 0; }

private:
    bool m_keys[256] = {};
    bool m_pressed[256] = {};
    bool m_mouse[3] = {};
    bool m_mousePressed[3] = {};
    bool m_mouseReleased[3] = {};
    bool m_doubleClick = false;
    float m_mx = 0, m_my = 0, m_prevX = 0, m_prevY = 0;
    float m_wheel = 0;
    std::wstring m_chars;
    bool m_mouseConsumed = false;
    bool m_keyboardConsumed = false;

    bool m_padConnected = false;
    float m_lt = 0, m_rt = 0, m_lx = 0, m_ly = 0;
    WORD m_padButtons = 0, m_prevPadButtons = 0;
    DWORD m_lastPadCheck = 0;
};
