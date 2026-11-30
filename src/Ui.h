// Immediate-mode user interface drawn with Direct2D and DirectWrite.
// Floating panels can be dragged by their title bars; widgets are laid out top-to-bottom inside a panel.
#pragma once
#include "pch.h"

class Graphics;
class Input;

struct UiRect
{
    float x = 0, y = 0, w = 0, h = 0;
    bool Contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
    D2D1_RECT_F D2D() const { return D2D1::RectF(x, y, x + w, y + h); }
};

enum class TextAlign
{
    Left,
    Center,
    Right,
};

namespace UiColors
{
    constexpr D2D1_COLOR_F Text{ 0.95f, 0.96f, 0.98f, 1.0f };
    constexpr D2D1_COLOR_F TextDim{ 0.68f, 0.71f, 0.77f, 1.0f };
    constexpr D2D1_COLOR_F Panel{ 0.11f, 0.12f, 0.15f, 0.93f };
    constexpr D2D1_COLOR_F Title{ 0.17f, 0.19f, 0.25f, 1.0f };
    constexpr D2D1_COLOR_F Button{ 0.24f, 0.27f, 0.34f, 1.0f };
    constexpr D2D1_COLOR_F ButtonHover{ 0.32f, 0.36f, 0.46f, 1.0f };
    constexpr D2D1_COLOR_F Accent{ 0.18f, 0.48f, 0.90f, 1.0f };
    constexpr D2D1_COLOR_F AccentHover{ 0.27f, 0.57f, 0.98f, 1.0f };
    constexpr D2D1_COLOR_F Field{ 0.07f, 0.08f, 0.10f, 1.0f };
    constexpr D2D1_COLOR_F Border{ 0.35f, 0.38f, 0.46f, 1.0f };
    constexpr D2D1_COLOR_F Danger{ 0.85f, 0.2f, 0.2f, 1.0f };
}

class Ui
{
public:
    void Initialize(Graphics& gfx);
    void SetLanguage(const std::string& localeName);

    void BeginFrame(Input& input, float dt);
    void EndFrame();

    // True when the mouse is over UI (as of the previous frame) or a widget is being dragged.
    bool MouseOverUi() const { return m_mouseOverUi; }
    bool KeyboardFocused() const { return !m_focusId.empty(); }
    bool ModalOpen() const { return !m_modalLastFrame.empty(); }
    float Width() const;
    float Height() const;

    // ----- Drawing primitives -----
    void FillRect(const UiRect& r, D2D1_COLOR_F c, float radius = 0);
    void StrokeRect(const UiRect& r, D2D1_COLOR_F c, float thickness = 1, float radius = 0);
    void Line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float thickness = 1);
    void Circle(float x, float y, float r, D2D1_COLOR_F c);
    void Text(const std::wstring& text, const UiRect& r, float size, D2D1_COLOR_F c, TextAlign align = TextAlign::Left,
        bool bold = false, bool wrap = false);
    D2D1_SIZE_F Measure(const std::wstring& text, float size, bool bold = false, float maxWidth = 10000);
    void Bitmap(ID2D1Bitmap* bmp, const UiRect& r, float opacity = 1.0f);
    void FillGradient(const UiRect& r, D2D1_COLOR_F top, D2D1_COLOR_F bottom);

    // ----- Screen-level widgets (no panel) -----
    // Region that counts as UI for MouseOverUi (e.g. a toolbar).
    void ReserveArea(const UiRect& r);
    bool ButtonAt(const std::string& id, const std::wstring& label, const UiRect& r, bool active = false,
        float fontSize = 15, bool enabled = true);

    // ----- Panels -----
    // Returns false when the panel is collapsed (EndPanel must still be called).
    bool BeginPanel(const std::string& id, const std::wstring& title, float defaultX, float defaultY, float width,
        bool modal = false);
    void EndPanel();
    // Moves a panel (e.g. to centre a dialog).
    void SetPanelPosition(const std::string& id, float x, float y);

    // ----- Widgets inside panels -----
    void SameLine(float spacing = 6);
    void Spacing(float px = 6);
    void Separator();
    void Label(const std::wstring& text, D2D1_COLOR_F color = UiColors::Text, float size = 14, bool wrap = true);
    bool Button(const std::wstring& label, bool active = false, float width = 0, bool enabled = true);
    bool Toggle(const std::wstring& label, bool& value);
    bool Slider(const std::wstring& label, float& value, float minV, float maxV, const wchar_t* fmt = L"%.1f");
    bool NumberField(const std::wstring& label, float& value, float minV, float maxV, float step,
        const wchar_t* fmt = L"%.1f");
    bool Combo(const std::wstring& label, int& index, const std::vector<std::wstring>& items, float width = 0);
    bool TextField(const std::string& id, std::wstring& text, float width = 0, bool autoFocus = false);
    bool IconTile(const std::string& id, ID2D1Bitmap* bmp, const std::wstring& label, bool selected, float size);
    bool ListItem(const std::string& id, const std::wstring& text, const std::wstring& subText, bool selected);
    void BeginScroll(const std::string& id, float height);
    void EndScroll();
    float ContentWidth() const { return m_contentW; }

private:
    struct PanelState
    {
        float x = 0, y = 0, w = 0, h = 0;
        bool dragging = false;
        float dragDX = 0, dragDY = 0;
        bool initialized = false;
        bool collapsed = false;
    };
    struct ScrollState
    {
        float offset = 0;
        float contentHeight = 0;
    };
    struct ScrollFrame
    {
        std::string id;
        UiRect view;
        float startY;
        float savedCursorX;
    };
    struct ComboPopup
    {
        std::string id;
        UiRect anchor;
        std::vector<std::wstring> items;
        int current = 0;
    };

    IDWriteTextFormat* Format(float size, bool bold, TextAlign align, bool wrap);
    std::string MakeId(const std::wstring& label) const;
    std::string MakeId(const std::string& label) const;
    UiRect NextItem(float height, float width = 0);
    bool ItemInteractive(const UiRect& r) const;
    // Returns true when clicked. Updates hovered/held.
    bool Behavior(const std::string& id, const UiRect& r, bool& hovered, bool& held);

    Graphics* m_gfx = nullptr;
    Input* m_input = nullptr;
    ComPtr<ID2D1SolidColorBrush> m_brush;
    std::map<uint64_t, ComPtr<IDWriteTextFormat>> m_formats;
    std::wstring m_locale = L"en-US";

    std::map<std::string, PanelState> m_panels;
    std::map<std::string, ScrollState> m_scrolls;
    std::vector<ScrollFrame> m_scrollStack;
    std::vector<std::pair<std::string, UiRect>> m_panelRects, m_panelRectsLast; // z-ordered (draw order)
    std::vector<UiRect> m_reserved, m_reservedLast;
    std::string m_currentPanel;
    std::string m_hoveredPanel;
    std::string m_modalThisFrame, m_modalLastFrame;
    float m_cursorX = 0, m_cursorY = 0, m_contentX = 0, m_contentW = 0;
    UiRect m_lastItem;
    bool m_sameLine = false;
    float m_sameLineSpacing = 6;
    float m_rowBottom = 0;

    std::string m_activeId;   // widget currently held with the mouse
    std::string m_focusId;    // widget with keyboard focus
    std::wstring m_editBuffer;
    bool m_focusSeen = false;
    std::string m_editingNumberId;
    bool m_mouseOverUi = false;
    float m_time = 0;

    std::optional<ComboPopup> m_popup;
    UiRect m_popupRectLast;
    std::map<std::string, int> m_comboResults;
};
