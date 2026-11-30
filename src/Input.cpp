#include "pch.h"
#include "Input.h"

void Input::BeginFrame()
{
    memset(m_pressed, 0, sizeof(m_pressed));
    memset(m_mousePressed, 0, sizeof(m_mousePressed));
    memset(m_mouseReleased, 0, sizeof(m_mouseReleased));
    m_doubleClick = false;
    m_wheel = 0;
    m_chars.clear();
    m_prevX = m_mx;
    m_prevY = m_my;
    m_mouseConsumed = false;
    m_keyboardConsumed = false;
}

static float ApplyDeadZone(SHORT v, SHORT dead)
{
    if (v > dead)
        return static_cast<float>(v - dead) / (32767 - dead);
    if (v < -dead)
        return static_cast<float>(v + dead) / (32768 - dead);
    return 0.0f;
}

void Input::PollGamepad()
{
    m_prevPadButtons = m_padButtons;
    // XInputGetState on a disconnected slot is slow; only re-probe once a second when disconnected.
    DWORD now = GetTickCount();
    if (!m_padConnected && now - m_lastPadCheck < 1000)
        return;
    m_lastPadCheck = now;
    XINPUT_STATE state{};
    m_padConnected = false;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
    {
        if (XInputGetState(i, &state) == ERROR_SUCCESS)
        {
            m_padConnected = true;
            break;
        }
    }
    if (!m_padConnected)
    {
        m_lt = m_rt = m_lx = m_ly = 0;
        m_padButtons = 0;
        return;
    }
    const auto& g = state.Gamepad;
    m_lt = g.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? g.bLeftTrigger / 255.0f : 0.0f;
    m_rt = g.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? g.bRightTrigger / 255.0f : 0.0f;
    m_lx = ApplyDeadZone(g.sThumbLX, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
    m_ly = ApplyDeadZone(g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
    m_padButtons = g.wButtons;
}

void Input::HandleMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wp < 256)
        {
            if (!m_keys[wp])
                m_pressed[wp] = true;
            m_keys[wp] = true;
        }
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wp < 256)
            m_keys[wp] = false;
        break;
    case WM_CHAR:
        if (wp >= 32 || wp == 8 || wp == 13 || wp == 27 || wp == 9)
            m_chars.push_back(static_cast<wchar_t>(wp));
        break;
    case WM_MOUSEMOVE:
        m_mx = static_cast<float>(GET_X_LPARAM(lp));
        m_my = static_cast<float>(GET_Y_LPARAM(lp));
        break;
    case WM_LBUTTONDBLCLK:
        m_doubleClick = true;
        [[fallthrough]];
    case WM_LBUTTONDOWN:
        m_mouse[0] = true;
        m_mousePressed[0] = true;
        break;
    case WM_LBUTTONUP:
        m_mouse[0] = false;
        m_mouseReleased[0] = true;
        break;
    case WM_RBUTTONDOWN:
        m_mouse[1] = true;
        m_mousePressed[1] = true;
        break;
    case WM_RBUTTONUP:
        m_mouse[1] = false;
        m_mouseReleased[1] = true;
        break;
    case WM_MBUTTONDOWN:
        m_mouse[2] = true;
        m_mousePressed[2] = true;
        break;
    case WM_MBUTTONUP:
        m_mouse[2] = false;
        m_mouseReleased[2] = true;
        break;
    case WM_MOUSEWHEEL:
        m_wheel += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA;
        break;
    case WM_KILLFOCUS:
        memset(m_keys, 0, sizeof(m_keys));
        for (int i = 0; i < 3; ++i)
        {
            if (m_mouse[i])
                m_mouseReleased[i] = true;
            m_mouse[i] = false;
        }
        break;
    }
}
