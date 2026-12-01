#include "pch.h"
#include "SpaceMouse.h"

bool SpaceMouse::Register(HWND hwnd)
{
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01; // generic desktop controls
    rid.usUsage = 0x08;     // multi-axis controller
    rid.dwFlags = 0;        // foreground only
    rid.hwndTarget = hwnd;
    return RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
}

void SpaceMouse::Configure(bool enabled, float speed, const std::array<bool, AxisCount>& invert)
{
    m_enabled = enabled;
    m_speed = std::clamp(speed, 0.05f, 10.0f);
    m_invert = invert;
}

void SpaceMouse::BeginFrame()
{
    m_pressed = 0;
    // The driver sends a zero report when the cap is released; guard against a lost one (e.g. focus change).
    if (GetTickCount() - m_lastReport > 400)
        m_raw.fill(0);
}

static int16_t ReadInt16(const BYTE* p) { return static_cast<int16_t>(p[0] | (p[1] << 8)); }

void SpaceMouse::HandleRawInput(LPARAM lp)
{
    UINT size = 0;
    HRAWINPUT handle = reinterpret_cast<HRAWINPUT>(lp);
    if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0)
        return;
    std::vector<BYTE> buffer(size);
    if (GetRawInputData(handle, RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size)
        return;
    const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(buffer.data());
    if (ri->header.dwType != RIM_TYPEHID)
        return;
    const RAWHID& hid = ri->data.hid;
    for (DWORD i = 0; i < hid.dwCount; ++i)
    {
        const BYTE* report = hid.bRawData + static_cast<size_t>(i) * hid.dwSizeHid;
        const DWORD len = hid.dwSizeHid;
        if (len < 2)
            continue;
        m_detected = true;
        switch (report[0])
        {
        case 1: // translation (newer devices also pack the rotation into this report)
            if (len >= 7)
            {
                m_raw[0] = ReadInt16(report + 1);
                m_raw[1] = ReadInt16(report + 3);
                m_raw[2] = ReadInt16(report + 5);
                m_lastReport = GetTickCount();
            }
            if (len >= 13)
            {
                m_raw[3] = ReadInt16(report + 7);
                m_raw[4] = ReadInt16(report + 9);
                m_raw[5] = ReadInt16(report + 11);
            }
            break;
        case 2: // rotation
            if (len >= 7)
            {
                m_raw[3] = ReadInt16(report + 1);
                m_raw[4] = ReadInt16(report + 3);
                m_raw[5] = ReadInt16(report + 5);
                m_lastReport = GetTickCount();
            }
            break;
        case 3: // buttons (bit mask)
        {
            uint32_t b = 0;
            for (DWORD k = 1; k < len && k <= 4; ++k)
                b |= static_cast<uint32_t>(report[k]) << (8 * (k - 1));
            m_pressed |= b & ~m_buttons;
            m_buttons = b;
            break;
        }
        default:
            break;
        }
    }
}

float SpaceMouse::Value(Axis a) const
{
    if (!m_enabled)
        return 0.0f;
    // Device frame: +X right, +Y toward the user, +Z down; rotations follow the same axes.
    // Map to the intuitive camera directions listed in the header.
    float raw = 0;
    switch (a)
    {
    case PanRight: raw = m_raw[0]; break;
    case PanForward: raw = -static_cast<float>(m_raw[1]); break;
    case Lift: raw = -static_cast<float>(m_raw[2]); break;
    case Tilt: raw = -static_cast<float>(m_raw[3]); break;
    case Roll: raw = m_raw[4]; break;
    case Spin: raw = -static_cast<float>(m_raw[5]); break;
    default: return 0.0f;
    }
    float v = raw / kFullScale;
    float mag = std::fabs(v);
    if (mag < kDeadZone)
        return 0.0f;
    // Response curve: gentle near the centre for fine positioning, full speed at full deflection.
    float t = std::min(1.5f, (mag - kDeadZone) / (1.0f - kDeadZone));
    float shaped = std::pow(t, 1.6f) * m_speed;
    if (v < 0)
        shaped = -shaped;
    return m_invert[a] ? -shaped : shaped;
}

bool SpaceMouse::Active() const
{
    for (int i = 0; i < AxisCount; ++i)
        if (Value(static_cast<Axis>(i)) != 0.0f)
            return true;
    return false;
}
