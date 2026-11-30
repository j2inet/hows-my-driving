#include "pch.h"
#include "Ui.h"
#include "Graphics.h"
#include "Input.h"
#include "MathUtil.h"
#include "Paths.h"

namespace
{
    constexpr float kTitleHeight = 28.0f;
    constexpr float kPadding = 10.0f;
    constexpr float kRowGap = 6.0f;
    const std::string kPopupId = "__popup";
    const std::string kReservedId = "__reserved";
    const std::string kBlockedId = "__blocked";

    D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) { return { c.r, c.g, c.b, c.a * a }; }
}

void Ui::Initialize(Graphics& gfx)
{
    m_gfx = &gfx;
    gfx.D2D()->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &m_brush);
}

void Ui::SetLanguage(const std::string& localeName)
{
    m_locale = Paths::ToWide(localeName);
    m_formats.clear();
}

float Ui::Width() const { return static_cast<float>(m_gfx->Width()); }
float Ui::Height() const { return static_cast<float>(m_gfx->Height()); }

IDWriteTextFormat* Ui::Format(float size, bool bold, TextAlign align, bool wrap)
{
    uint64_t key = (static_cast<uint64_t>(size * 10) << 8) | (bold ? 1 : 0) | (static_cast<int>(align) << 1) |
                   (wrap ? 8 : 0);
    auto it = m_formats.find(key);
    if (it != m_formats.end())
        return it->second.Get();
    ComPtr<IDWriteTextFormat> f;
    m_gfx->DWrite()->CreateTextFormat(L"Segoe UI", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, m_locale.c_str(), &f);
    if (!f)
        return nullptr;
    f->SetTextAlignment(align == TextAlign::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                        : align == TextAlign::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                    : DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap)
    {
        ComPtr<IDWriteInlineObject> ellipsis;
        m_gfx->DWrite()->CreateEllipsisTrimmingSign(f.Get(), &ellipsis);
        DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        f->SetTrimming(&trimming, ellipsis.Get());
    }
    m_formats[key] = f;
    return f.Get();
}

void Ui::BeginFrame(Input& input, float dt)
{
    m_input = &input;
    m_time += dt;
    m_panelRectsLast = std::move(m_panelRects);
    m_panelRects.clear();
    m_reservedLast = std::move(m_reserved);
    m_reserved.clear();
    m_modalLastFrame = m_modalThisFrame;
    m_modalThisFrame.clear();

    const float mx = input.MouseX(), my = input.MouseY();
    m_hoveredPanel.clear();
    if (m_popup && m_popupRectLast.Contains(mx, my))
        m_hoveredPanel = kPopupId;
    else
    {
        for (auto it = m_panelRectsLast.rbegin(); it != m_panelRectsLast.rend(); ++it)
            if (it->second.Contains(mx, my))
            {
                m_hoveredPanel = it->first;
                break;
            }
        if (m_hoveredPanel.empty())
            for (const auto& r : m_reservedLast)
                if (r.Contains(mx, my))
                    m_hoveredPanel = kReservedId;
    }
    if (!m_modalLastFrame.empty() && m_hoveredPanel != m_modalLastFrame && m_hoveredPanel != kPopupId)
        m_hoveredPanel = kBlockedId;
    m_mouseOverUi = !m_hoveredPanel.empty() || !m_activeId.empty() || !m_modalLastFrame.empty();
}

void Ui::EndFrame()
{
    auto* d2d = m_gfx->D2D();
    m_popupRectLast = {};
    if (m_popup)
    {
        const auto& p = *m_popup;
        const float itemH = 26;
        float h = std::min(itemH * p.items.size() + 4, Height() - 20);
        UiRect r{ p.anchor.x, p.anchor.Bottom() + 2, p.anchor.w, h };
        if (r.Bottom() > Height() - 4)
            r.y = std::max(4.0f, p.anchor.y - 2 - h);
        m_popupRectLast = r;
        FillRect(r, UiColors::Field, 4);
        StrokeRect(r, UiColors::Border, 1, 4);
        const float mx = m_input->MouseX(), my = m_input->MouseY();
        int clicked = -1;
        int visible = static_cast<int>((h - 4) / itemH);
        int first = std::clamp(p.current - visible / 2, 0, std::max(0, static_cast<int>(p.items.size()) - visible));
        for (int i = first; i < static_cast<int>(p.items.size()) && i < first + visible; ++i)
        {
            UiRect ir{ r.x + 2, r.y + 2 + (i - first) * itemH, r.w - 4, itemH };
            bool hov = ir.Contains(mx, my);
            if (hov || i == p.current)
                FillRect(ir, hov ? UiColors::ButtonHover : UiColors::Button, 3);
            Text(p.items[i], UiRect{ ir.x + 8, ir.y, ir.w - 12, ir.h }, 14, UiColors::Text);
            if (hov && m_input->MousePressed(0))
                clicked = i;
        }
        if (clicked >= 0)
        {
            m_comboResults[p.id] = clicked;
            m_popup.reset();
            m_activeId = "__popupclick";
        }
        else if (m_input->MousePressed(0) && !r.Contains(mx, my) && !p.anchor.Contains(mx, my))
            m_popup.reset();
    }
    if (m_input->MouseReleased(0) || !m_input->MouseDown(0))
        m_activeId.clear();
    // Drop keyboard focus when the focused widget was not drawn this frame (e.g. its panel closed).
    if (!m_focusSeen)
        m_focusId.clear();
    m_focusSeen = false;
    (void)d2d;
}

// ---------------------------------------------------------------------------------------------
// Primitives
// ---------------------------------------------------------------------------------------------
void Ui::FillRect(const UiRect& r, D2D1_COLOR_F c, float radius)
{
    m_brush->SetColor(c);
    if (radius > 0)
        m_gfx->D2D()->FillRoundedRectangle(D2D1::RoundedRect(r.D2D(), radius, radius), m_brush.Get());
    else
        m_gfx->D2D()->FillRectangle(r.D2D(), m_brush.Get());
}

void Ui::StrokeRect(const UiRect& r, D2D1_COLOR_F c, float thickness, float radius)
{
    m_brush->SetColor(c);
    if (radius > 0)
        m_gfx->D2D()->DrawRoundedRectangle(D2D1::RoundedRect(r.D2D(), radius, radius), m_brush.Get(), thickness);
    else
        m_gfx->D2D()->DrawRectangle(r.D2D(), m_brush.Get(), thickness);
}

void Ui::Line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float thickness)
{
    m_brush->SetColor(c);
    m_gfx->D2D()->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), m_brush.Get(), thickness);
}

void Ui::Circle(float x, float y, float r, D2D1_COLOR_F c)
{
    m_brush->SetColor(c);
    m_gfx->D2D()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), m_brush.Get());
}

void Ui::Text(const std::wstring& text, const UiRect& r, float size, D2D1_COLOR_F c, TextAlign align, bool bold, bool wrap)
{
    if (text.empty())
        return;
    IDWriteTextFormat* f = Format(size, bold, align, wrap);
    if (!f)
        return;
    m_brush->SetColor(c);
    m_gfx->D2D()->DrawText(text.c_str(), static_cast<UINT32>(text.size()), f, r.D2D(), m_brush.Get(),
        D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

D2D1_SIZE_F Ui::Measure(const std::wstring& text, float size, bool bold, float maxWidth)
{
    IDWriteTextFormat* f = Format(size, bold, TextAlign::Left, true);
    ComPtr<IDWriteTextLayout> layout;
    if (!f || FAILED(m_gfx->DWrite()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), f, maxWidth,
                  10000.0f, &layout)))
        return { 0, size };
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return { m.widthIncludingTrailingWhitespace, m.height };
}

void Ui::Bitmap(ID2D1Bitmap* bmp, const UiRect& r, float opacity)
{
    if (!bmp)
        return;
    D2D1_SIZE_F s = bmp->GetSize();
    float scale = std::min(r.w / std::max(1.0f, s.width), r.h / std::max(1.0f, s.height));
    float w = s.width * scale, h = s.height * scale;
    D2D1_RECT_F dst = D2D1::RectF(r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, r.x + (r.w + w) / 2, r.y + (r.h + h) / 2);
    m_gfx->D2D()->DrawBitmap(bmp, dst, opacity, D2D1_INTERPOLATION_MODE_LINEAR);
}

void Ui::FillGradient(const UiRect& r, D2D1_COLOR_F top, D2D1_COLOR_F bottom)
{
    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, top }, { 1.0f, bottom } };
    ComPtr<ID2D1GradientStopCollection> coll;
    m_gfx->D2D()->CreateGradientStopCollection(stops, 2, &coll);
    ComPtr<ID2D1LinearGradientBrush> brush;
    m_gfx->D2D()->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.x, r.y), D2D1::Point2F(r.x, r.Bottom())), coll.Get(), &brush);
    if (brush)
        m_gfx->D2D()->FillRectangle(r.D2D(), brush.Get());
}

// ---------------------------------------------------------------------------------------------
// Interaction helpers
// ---------------------------------------------------------------------------------------------
std::string Ui::MakeId(const std::wstring& label) const { return m_currentPanel + "/" + Paths::ToUtf8(label); }
std::string Ui::MakeId(const std::string& label) const { return m_currentPanel + "/" + label; }

bool Ui::ItemInteractive(const UiRect& r) const
{
    const float mx = m_input->MouseX(), my = m_input->MouseY();
    if (!r.Contains(mx, my))
        return false;
    if (m_currentPanel.empty())
    {
        if (!(m_hoveredPanel.empty() || m_hoveredPanel == kReservedId))
            return false;
    }
    else if (m_hoveredPanel != m_currentPanel)
        return false;
    if (!m_scrollStack.empty() && !m_scrollStack.back().view.Contains(mx, my))
        return false;
    return true;
}

bool Ui::Behavior(const std::string& id, const UiRect& r, bool& hovered, bool& held)
{
    hovered = ItemInteractive(r);
    if (hovered && m_input->MousePressed(0))
    {
        m_activeId = id;
        if (m_focusId != id)
            m_focusId.clear();
    }
    held = m_activeId == id && m_input->MouseDown(0);
    return m_activeId == id && m_input->MouseReleased(0) && hovered;
}

void Ui::ReserveArea(const UiRect& r) { m_reserved.push_back(r); }

bool Ui::ButtonAt(const std::string& id, const std::wstring& label, const UiRect& r, bool active, float fontSize,
    bool enabled)
{
    bool hovered = false, held = false;
    bool clicked = Behavior(MakeId(id), r, hovered, held) && enabled;
    D2D1_COLOR_F bg = active ? (hovered ? UiColors::AccentHover : UiColors::Accent)
                             : (hovered ? UiColors::ButtonHover : UiColors::Button);
    if (!enabled)
        bg = WithAlpha(UiColors::Button, 0.5f);
    FillRect(r, held ? UiColors::Accent : bg, 5);
    Text(label, UiRect{ r.x + 4, r.y, r.w - 8, r.h }, fontSize, enabled ? UiColors::Text : UiColors::TextDim,
        TextAlign::Center);
    return clicked;
}

// ---------------------------------------------------------------------------------------------
// Panels
// ---------------------------------------------------------------------------------------------
void Ui::SetPanelPosition(const std::string& id, float x, float y)
{
    auto& st = m_panels[id];
    st.x = x;
    st.y = y;
    st.initialized = true;
}

bool Ui::BeginPanel(const std::string& id, const std::wstring& title, float defaultX, float defaultY, float width,
    bool modal)
{
    auto& st = m_panels[id];
    if (!st.initialized)
    {
        st.x = defaultX;
        st.y = defaultY;
        st.initialized = true;
    }
    st.w = width;
    m_currentPanel = id;
    if (modal)
    {
        m_modalThisFrame = id;
        FillRect(UiRect{ 0, 0, Width(), Height() }, D2D1::ColorF(0, 0, 0, 0.55f));
    }

    // Dragging by the title bar.
    const float mx = m_input->MouseX(), my = m_input->MouseY();
    UiRect titleRect{ st.x, st.y, st.w, kTitleHeight };
    if (m_hoveredPanel == id && titleRect.Contains(mx, my) && m_input->MousePressed(0))
    {
        st.dragging = true;
        st.dragDX = mx - st.x;
        st.dragDY = my - st.y;
        m_activeId = id + "#drag";
    }
    if (st.dragging)
    {
        if (m_input->MouseDown(0))
        {
            st.x = mx - st.dragDX;
            st.y = my - st.dragDY;
        }
        else
            st.dragging = false;
    }
    st.x = Clamp(st.x, 0.0f, std::max(0.0f, Width() - st.w));
    st.y = Clamp(st.y, 0.0f, std::max(0.0f, Height() - kTitleHeight));

    float h = std::max(st.h, kTitleHeight + 20);
    UiRect body{ st.x, st.y, st.w, h };
    FillRect(UiRect{ body.x + 3, body.y + 4, body.w, body.h }, D2D1::ColorF(0, 0, 0, 0.35f), 7); // shadow
    FillRect(body, UiColors::Panel, 7);
    FillRect(UiRect{ st.x, st.y, st.w, kTitleHeight }, UiColors::Title, 7);
    FillRect(UiRect{ st.x, st.y + kTitleHeight - 7, st.w, 7 }, UiColors::Title);
    Text(title, UiRect{ st.x + 10, st.y, st.w - 20, kTitleHeight }, 14, UiColors::Text, TextAlign::Left, true);
    // Grip dots hint that the panel can be moved.
    for (int i = 0; i < 3; ++i)
        Circle(st.x + st.w - 14 - i * 7, st.y + kTitleHeight / 2, 1.6f, UiColors::TextDim);

    m_contentX = st.x + kPadding;
    m_contentW = st.w - kPadding * 2;
    m_cursorX = m_contentX;
    m_cursorY = st.y + kTitleHeight + 8;
    m_sameLine = false;
    m_lastItem = {};
    return true;
}

void Ui::EndPanel()
{
    auto& st = m_panels[m_currentPanel];
    st.h = (m_cursorY + 4) - st.y;
    m_panelRects.push_back({ m_currentPanel, UiRect{ st.x, st.y, st.w, std::max(st.h, kTitleHeight + 20) } });
    m_currentPanel.clear();
}

// ---------------------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------------------
UiRect Ui::NextItem(float height, float width)
{
    UiRect r;
    if (m_sameLine && m_lastItem.w > 0)
    {
        r.x = m_lastItem.Right() + m_sameLineSpacing;
        r.y = m_lastItem.y;
        r.w = width > 0 ? width : std::max(10.0f, m_contentX + m_contentW - r.x);
    }
    else
    {
        r.x = m_contentX;
        r.y = m_cursorY;
        r.w = width > 0 ? width : m_contentW;
    }
    r.h = height;
    m_lastItem = r;
    m_cursorY = std::max(m_cursorY, r.y + height + kRowGap);
    m_sameLine = false;
    return r;
}

void Ui::SameLine(float spacing)
{
    m_sameLine = true;
    m_sameLineSpacing = spacing;
}

void Ui::Spacing(float px) { m_cursorY += px; }

void Ui::Separator()
{
    UiRect r = NextItem(6);
    Line(r.x, r.y + 3, r.Right(), r.y + 3, UiColors::Border);
}

void Ui::Label(const std::wstring& text, D2D1_COLOR_F color, float size, bool wrap)
{
    float h = wrap ? std::max(size + 4, Measure(text, size, false, m_contentW).height) : size + 6;
    UiRect r = NextItem(h);
    Text(text, r, size, color, TextAlign::Left, false, wrap);
}

bool Ui::Button(const std::wstring& label, bool active, float width, bool enabled)
{
    UiRect r = NextItem(30, width);
    return ButtonAt(Paths::ToUtf8(label) + "#" + std::to_string(static_cast<int>(r.x)) + "," + std::to_string(static_cast<int>(r.y)),
        label, r, active, 14, enabled);
}

bool Ui::Toggle(const std::wstring& label, bool& value)
{
    UiRect r = NextItem(28);
    bool hovered = false, held = false;
    bool clicked = Behavior(MakeId(L"toggle:" + label), r, hovered, held);
    if (clicked)
        value = !value;
    Text(label, UiRect{ r.x, r.y, r.w - 56, r.h }, 14, hovered ? UiColors::Text : UiColors::TextDim);
    UiRect sw{ r.Right() - 46, r.y + 4, 46, 20 };
    FillRect(sw, value ? UiColors::Accent : UiColors::Button, 10);
    float knobX = value ? sw.Right() - 10 : sw.x + 10;
    Circle(knobX, sw.y + 10, 7.5f, UiColors::Text);
    return clicked;
}

bool Ui::Slider(const std::wstring& label, float& value, float minV, float maxV, const wchar_t* fmt)
{
    UiRect r = NextItem(44);
    UiRect track{ r.x + 2, r.y + 26, r.w - 4, 12 };
    bool hovered = false, held = false;
    Behavior(MakeId(L"slider:" + label), UiRect{ r.x, r.y + 20, r.w, 24 }, hovered, held);
    bool changed = false;
    if (held)
    {
        float t = Clamp((m_input->MouseX() - track.x) / track.w, 0.0f, 1.0f);
        float nv = minV + (maxV - minV) * t;
        if (nv != value)
        {
            value = nv;
            changed = true;
        }
    }
    wchar_t buf[64];
    swprintf(buf, 64, fmt, value);
    Text(label, UiRect{ r.x, r.y, r.w * 0.7f, 20 }, 14, UiColors::TextDim);
    Text(buf, UiRect{ r.x + r.w * 0.5f, r.y, r.w * 0.5f, 20 }, 14, UiColors::Text, TextAlign::Right);
    FillRect(UiRect{ track.x, track.y + 3, track.w, 6 }, UiColors::Field, 3);
    float t = maxV > minV ? Clamp((value - minV) / (maxV - minV), 0.0f, 1.0f) : 0.0f;
    FillRect(UiRect{ track.x, track.y + 3, track.w * t, 6 }, UiColors::Accent, 3);
    Circle(track.x + track.w * t, track.y + 6, held || hovered ? 8.0f : 7.0f, UiColors::Text);
    return changed;
}

bool Ui::NumberField(const std::wstring& label, float& value, float minV, float maxV, float step, const wchar_t* fmt)
{
    if (!label.empty())
        Label(label, UiColors::TextDim, 14, false);
    UiRect r = NextItem(30);
    std::string id = MakeId(L"num:" + label);
    bool changed = false;
    UiRect minus{ r.x, r.y, 32, r.h }, plus{ r.Right() - 32, r.y, 32, r.h };
    UiRect field{ minus.Right() + 4, r.y, r.w - 72, r.h };
    if (ButtonAt(id + "-", L"−", minus))
    {
        value = Clamp(value - step, minV, maxV);
        changed = true;
    }
    if (ButtonAt(id + "+", L"+", plus))
    {
        value = Clamp(value + step, minV, maxV);
        changed = true;
    }
    bool hovered = false, held = false;
    bool clicked = Behavior(id, field, hovered, held);
    bool editing = m_focusId == id;
    if (editing)
        m_focusSeen = true;
    if (clicked && !editing)
    {
        m_focusId = id;
        m_focusSeen = true;
        wchar_t buf[64];
        swprintf(buf, 64, fmt, value);
        m_editBuffer = buf;
        editing = true;
    }
    if (editing)
    {
        bool commit = false;
        for (wchar_t ch : m_input->Chars())
        {
            if (ch == 8)
            {
                if (!m_editBuffer.empty())
                    m_editBuffer.pop_back();
            }
            else if (ch == 13 || ch == 9)
                commit = true;
            else if (ch == 27)
            {
                m_focusId.clear();
                editing = false;
                break;
            }
            else if ((ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L',' || ch == L'-')
                m_editBuffer.push_back(ch == L',' ? L'.' : ch);
        }
        if (editing && m_input->MousePressed(0) && !field.Contains(m_input->MouseX(), m_input->MouseY()))
            commit = true;
        if (commit)
        {
            float v = static_cast<float>(_wtof(m_editBuffer.c_str()));
            value = Clamp(v, minV, maxV);
            changed = true;
            m_focusId.clear();
            editing = false;
        }
        if (editing)
            m_input->ClearChars();
    }
    FillRect(field, UiColors::Field, 4);
    StrokeRect(field, editing ? UiColors::Accent : UiColors::Border, 1, 4);
    std::wstring shown;
    if (editing)
    {
        shown = m_editBuffer;
        if (std::fmod(m_time, 1.0f) < 0.55f)
            shown += L"|";
    }
    else
    {
        wchar_t buf[64];
        swprintf(buf, 64, fmt, value);
        shown = buf;
    }
    Text(shown, field, 14, UiColors::Text, TextAlign::Center);
    return changed;
}

bool Ui::Combo(const std::wstring& label, int& index, const std::vector<std::wstring>& items, float width)
{
    if (!label.empty())
        Label(label, UiColors::TextDim, 14, false);
    UiRect r = NextItem(30, width);
    std::string id = MakeId(L"combo:" + label + std::to_wstring(static_cast<int>(r.x)));
    bool changed = false;
    auto res = m_comboResults.find(id);
    if (res != m_comboResults.end())
    {
        if (res->second != index)
        {
            index = res->second;
            changed = true;
        }
        m_comboResults.erase(res);
    }
    bool hovered = false, held = false;
    if (Behavior(id, r, hovered, held))
    {
        if (m_popup && m_popup->id == id)
            m_popup.reset();
        else
            m_popup = ComboPopup{ id, r, items, index };
    }
    if (m_popup && m_popup->id == id)
        m_popup->anchor = r;
    FillRect(r, hovered ? UiColors::ButtonHover : UiColors::Button, 4);
    std::wstring current = (index >= 0 && index < static_cast<int>(items.size())) ? items[index] : L"";
    Text(current, UiRect{ r.x + 8, r.y, r.w - 30, r.h }, 14, UiColors::Text);
    Text(L"▾", UiRect{ r.Right() - 24, r.y, 18, r.h }, 14, UiColors::TextDim, TextAlign::Center);
    return changed;
}

bool Ui::TextField(const std::string& rawId, std::wstring& text, float width, bool autoFocus)
{
    UiRect r = NextItem(32, width);
    std::string id = MakeId(rawId);
    bool hovered = false, held = false;
    if (Behavior(id, r, hovered, held) || (autoFocus && m_focusId.empty()))
        m_focusId = id;
    bool focused = m_focusId == id;
    bool changed = false;
    if (focused)
    {
        m_focusSeen = true;
        for (wchar_t ch : m_input->Chars())
        {
            if (ch == 8)
            {
                if (!text.empty())
                {
                    text.pop_back();
                    changed = true;
                }
            }
            else if (ch == 13 || ch == 27 || ch == 9)
                continue; // handled by the owner (e.g. dialog default buttons)
            else if (text.size() < 120 && ch >= 32)
            {
                text.push_back(ch);
                changed = true;
            }
        }
        // Paste with Ctrl+V.
        if (m_input->Ctrl() && m_input->KeyPressed('V') && OpenClipboard(m_gfx->Hwnd()))
        {
            if (HANDLE hData = GetClipboardData(CF_UNICODETEXT))
            {
                if (auto* p = static_cast<const wchar_t*>(GlobalLock(hData)))
                {
                    for (const wchar_t* c = p; *c && text.size() < 120; ++c)
                        if (*c >= 32)
                            text.push_back(*c);
                    GlobalUnlock(hData);
                    changed = true;
                }
            }
            CloseClipboard();
        }
        if (m_input->MousePressed(0) && !r.Contains(m_input->MouseX(), m_input->MouseY()))
            m_focusId.clear();
    }
    FillRect(r, UiColors::Field, 4);
    StrokeRect(r, focused ? UiColors::Accent : UiColors::Border, 1, 4);
    std::wstring shown = text;
    if (focused && std::fmod(m_time, 1.0f) < 0.55f)
        shown += L"|";
    Text(shown, UiRect{ r.x + 8, r.y, r.w - 16, r.h }, 15, UiColors::Text);
    return changed;
}

bool Ui::IconTile(const std::string& rawId, ID2D1Bitmap* bmp, const std::wstring& label, bool selected, float size)
{
    UiRect r = NextItem(size + 20, size);
    bool hovered = false, held = false;
    bool clicked = Behavior(MakeId(rawId), r, hovered, held);
    FillRect(r, selected ? UiColors::Accent : (hovered ? UiColors::ButtonHover : UiColors::Button), 6);
    if (bmp)
        Bitmap(bmp, UiRect{ r.x + 4, r.y + 3, r.w - 8, size - 6 });
    Text(label, UiRect{ r.x + 2, r.y + size - 2, r.w - 4, 20 }, 11, UiColors::Text, TextAlign::Center);
    return clicked;
}

bool Ui::ListItem(const std::string& rawId, const std::wstring& text, const std::wstring& subText, bool selected)
{
    UiRect r = NextItem(48);
    bool hovered = false, held = false;
    bool clicked = Behavior(MakeId(rawId), r, hovered, held);
    FillRect(r, selected ? UiColors::Accent : (hovered ? UiColors::ButtonHover : UiColors::Button), 5);
    Text(text, UiRect{ r.x + 10, r.y + 3, r.w - 20, 24 }, 16, UiColors::Text, TextAlign::Left, true);
    Text(subText, UiRect{ r.x + 10, r.y + 25, r.w - 20, 20 }, 12, selected ? UiColors::Text : UiColors::TextDim);
    return clicked;
}

void Ui::BeginScroll(const std::string& rawId, float height)
{
    UiRect view = NextItem(height);
    std::string id = MakeId(rawId);
    auto& st = m_scrolls[id];
    m_scrollStack.push_back({ id, view, m_cursorY, m_contentX });
    FillRect(view, D2D1::ColorF(0, 0, 0, 0.18f), 4);
    m_gfx->D2D()->PushAxisAlignedClip(view.D2D(), D2D1_ANTIALIAS_MODE_ALIASED);
    m_cursorY = view.y + 4 - st.offset;
    m_contentW -= 12; // room for the scroll bar
    m_contentX += 4;
}

void Ui::EndScroll()
{
    ScrollFrame frame = m_scrollStack.back();
    m_scrollStack.pop_back();
    auto& st = m_scrolls[frame.id];
    m_contentW += 12;
    m_contentX = frame.savedCursorX;
    st.contentHeight = m_cursorY + st.offset - frame.view.y;
    m_gfx->D2D()->PopAxisAlignedClip();

    const float mx = m_input->MouseX(), my = m_input->MouseY();
    bool panelOk = m_currentPanel.empty() ? (m_hoveredPanel.empty() || m_hoveredPanel == kReservedId)
                                          : m_hoveredPanel == m_currentPanel;
    if (panelOk && frame.view.Contains(mx, my) && m_input->Wheel() != 0)
        st.offset -= m_input->Wheel() * 60.0f;
    float maxOffset = std::max(0.0f, st.contentHeight - frame.view.h);
    st.offset = Clamp(st.offset, 0.0f, maxOffset);

    if (maxOffset > 0)
    {
        UiRect bar{ frame.view.Right() - 8, frame.view.y + 2, 6, frame.view.h - 4 };
        FillRect(bar, D2D1::ColorF(1, 1, 1, 0.08f), 3);
        float frac = frame.view.h / st.contentHeight;
        float thumbH = std::max(24.0f, bar.h * frac);
        float thumbY = bar.y + (bar.h - thumbH) * (st.offset / maxOffset);
        UiRect thumb{ bar.x, thumbY, bar.w, thumbH };
        // Drag the thumb.
        bool hovered = false, held = false;
        Behavior(frame.id + "#thumb", UiRect{ bar.x - 4, bar.y, bar.w + 8, bar.h }, hovered, held);
        if (held)
        {
            float t = Clamp((my - bar.y - thumbH / 2) / std::max(1.0f, bar.h - thumbH), 0.0f, 1.0f);
            st.offset = t * maxOffset;
        }
        FillRect(thumb, held || hovered ? UiColors::AccentHover : UiColors::Border, 3);
    }
    m_cursorY = frame.view.Bottom() + kRowGap;
    m_lastItem = frame.view;
}
