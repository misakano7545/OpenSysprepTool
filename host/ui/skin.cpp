// 自绘皮肤层的实现。只用 GDI（RoundRect / Polyline / TextOut），不引入 GDI+/D2D，
// 也不用 msimg32 的 GradientFill —— 渐变用手画横线，避免给 Win7 兼容闸门新增导入项。

#include "skin.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <commctrl.h>

namespace osp::ui::skin {
namespace {

Palette gPalette = {
    /*pageBg*/ RGB(0xFF, 0xFF, 0xFF),
    /*chromeBg*/ RGB(0xF5, 0xF6, 0xF8),
    /*chromeLine*/ RGB(0xD8, 0xDD, 0xE4),
    /*groupBorder*/ RGB(0xD2, 0xD8, 0xE0),
    /*groupTitle*/ RGB(0x55, 0x5F, 0x6D),
    /*text*/ RGB(0x20, 0x26, 0x2E),
    /*textDim*/ RGB(0x6E, 0x7A, 0x89),
    /*textOnAccent*/ RGB(0xFF, 0xFF, 0xFF),
    /*accent*/ RGB(0x00, 0x78, 0xD4),
    /*accentDown*/ RGB(0x00, 0x5A, 0x9E),
    /*controlBg*/ RGB(0xFF, 0xFF, 0xFF),
    /*controlBorder*/ RGB(0xC8, 0xCE, 0xD6),
    /*controlLine*/ RGB(0xE4, 0xE8, 0xEE),
    /*separator*/ RGB(0xE2, 0xE6, 0xEC),
    /*navIdle*/ RGB(0xEB, 0xEE, 0xF3),
    /*navActive*/ RGB(0x00, 0x78, 0xD4),
    /*success*/ RGB(0x2E, 0xA0, 0x43),
    /*danger*/ RGB(0xC0, 0x3A, 0x2B),
};

HFONT gUiFont = nullptr;
HFONT gBoldFont = nullptr;
HFONT gNavFont = nullptr;

// 9pt 在 96dpi 下是 12px 高；按屏幕 DPI 折算，125%/150% 缩放才不会糊
int pointToPixels(int point, int dpi)
{
    return -MulDiv(point, dpi, 72);
}

HFONT makeFont(int point, int weight, const wchar_t* const* faces, std::size_t faceCount)
{
    HDC screen = ::GetDC(nullptr);
    const int dpi = screen == nullptr ? 96 : ::GetDeviceCaps(screen, LOGPIXELSY);
    if (screen != nullptr)
    {
        ::ReleaseDC(nullptr, screen);
    }
    const int height = pointToPixels(point, dpi);
    for (std::size_t i = 0; i < faceCount; ++i)
    {
        HFONT font = ::CreateFontW(
            height,
            0,
            0,
            0,
            weight,
            FALSE,
            FALSE,
            FALSE,
            DEFAULT_CHARSET,
            OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE,
            faces[i]
        );
        if (font != nullptr)
        {
            return font;
        }
    }
    return static_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT));
}

// 手画竖直渐变：逐行填充。78px 高的按钮也就 78 次，比引 msimg32 划算。
void verticalGradient(HDC dc, const RECT& box, COLORREF topColor, COLORREF bottomColor, int radius)
{
    const int height = box.bottom - box.top;
    if (height <= 0)
    {
        return;
    }
    for (int i = 0; i < height; ++i)
    {
        const double t = height <= 1 ? 0.0 : static_cast<double>(i) / (height - 1);
        const auto mix = [t](int a, int b) {
            return static_cast<int>(std::lround(a + (b - a) * t));
        };
        const COLORREF color =
            RGB(mix(GetRValue(topColor), GetRValue(bottomColor)),
                mix(GetGValue(topColor), GetGValue(bottomColor)),
                mix(GetBValue(topColor), GetBValue(bottomColor)));
        // 首尾几行收窄，做出圆角效果；中间整行填满
        int inset = 0;
        if (radius > 0)
        {
            const int fromEdge = (std::min)(i, height - 1 - i);
            if (fromEdge < radius)
            {
                const double k = static_cast<double>(radius - fromEdge) / radius;
                inset =
                    static_cast<int>(std::lround(radius - radius * std::sqrt((std::max)(0.0, 1.0 - k * k))));
                inset = (std::max)(0, (std::min)(inset, radius));
            }
        }
        HBRUSH brush = ::CreateSolidBrush(color);
        RECT row = {box.left + inset, box.top + i, box.right - inset, box.top + i + 1};
        ::FillRect(dc, &row, brush);
        ::DeleteObject(brush);
    }
}

void strokeRoundRect(HDC dc, const RECT& box, int radius, COLORREF color)
{
    HPEN pen = ::CreatePen(PS_SOLID, 1, color);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
    ::RoundRect(dc, box.left, box.top, box.right, box.bottom, radius * 2, radius * 2);
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);
}

// ---------------------------------------------------------------- 悬停跟踪

constexpr UINT_PTR kHoverSubclassId = 0x4F535031;

struct HoverState
{
    bool hot = false;
};

// 悬停只是绘制状态：只吃 WM_MOUSEMOVE / WM_MOUSELEAVE / WM_NCDESTROY，
// 其余消息全部原样退回 —— BS_OWNERDRAW 按钮该发的 WM_DRAWITEM 不能被我截掉。
LRESULT CALLBACK hoverProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR refData)
{
    auto* state = reinterpret_cast<HoverState*>(refData);
    switch (message)
    {
    case WM_MOUSEMOVE: {
        if (state != nullptr && !state->hot)
        {
            state->hot = true;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track = {};
        track.cbSize = sizeof(track);
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = hwnd;
        ::TrackMouseEvent(&track);
        break;
    }
    case WM_MOUSELEAVE:
        if (state != nullptr && state->hot)
        {
            state->hot = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_NCDESTROY:
        ::RemoveWindowSubclass(hwnd, hoverProc, kHoverSubclassId);
        delete state;
        break;
    default:
        break;
    }
    return ::DefSubclassProc(hwnd, message, wParam, lParam);
}

} // namespace

const Palette& palette()
{
    return gPalette;
}

HFONT uiFont()
{
    if (gUiFont == nullptr)
    {
        static const wchar_t* const faces[] = {
            L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"SimSun"
        };
        gUiFont = makeFont(9, FW_NORMAL, faces, 4);
    }
    return gUiFont;
}

HFONT boldFont()
{
    if (gBoldFont == nullptr)
    {
        static const wchar_t* const faces[] = {
            L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"SimSun"
        };
        gBoldFont = makeFont(9, FW_SEMIBOLD, faces, 4);
    }
    return gBoldFont;
}

HFONT navFont()
{
    if (gNavFont == nullptr)
    {
        static const wchar_t* const faces[] = {
            L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"SimSun"
        };
        gNavFont = makeFont(10, FW_NORMAL, faces, 4);
    }
    return gNavFont;
}

void releaseFonts()
{
    if (gUiFont != nullptr)
    {
        ::DeleteObject(gUiFont);
        gUiFont = nullptr;
    }
    if (gBoldFont != nullptr)
    {
        ::DeleteObject(gBoldFont);
        gBoldFont = nullptr;
    }
    if (gNavFont != nullptr)
    {
        ::DeleteObject(gNavFont);
        gNavFont = nullptr;
    }
}

void fillRoundRect(HDC dc, const RECT& box, int radius, COLORREF fill, COLORREF border)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    // CLR_INVALID 表示「这一项不画」。注意不能把 CLR_INVALID 直接丢给
    // CreateSolidBrush —— 它的高字节非零，GDI 会当成无效颜色**画成黑色**
    // （实测：分组框内部整块变黑）。必须换成 NULL_BRUSH / PS_NULL。
    HBRUSH brush =
        fill == CLR_INVALID ? static_cast<HBRUSH>(::GetStockObject(NULL_BRUSH)) : ::CreateSolidBrush(fill);
    HGDIOBJ oldBrush = ::SelectObject(dc, brush);
    HPEN pen = border == CLR_INVALID ? ::CreatePen(PS_NULL, 0, 0) : ::CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    ::RoundRect(dc, box.left, box.top, box.right, box.bottom, radius * 2, radius * 2);
    ::SelectObject(dc, oldPen);
    ::SelectObject(dc, oldBrush);
    ::DeleteObject(pen);
    if (fill != CLR_INVALID)
    {
        ::DeleteObject(brush);
    }
}

void fillRoundGradient(
    HDC dc, const RECT& box, int radius, COLORREF topColor, COLORREF bottomColor, COLORREF border
)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    verticalGradient(dc, box, topColor, bottomColor, radius);
    if (border != CLR_INVALID)
    {
        strokeRoundRect(dc, box, radius, border);
    }
}

void drawText(HDC dc, const RECT& box, const std::wstring& text, HFONT font, COLORREF color, int align)
{
    if (text.empty())
    {
        return;
    }
    const int oldMode = ::SetBkMode(dc, TRANSPARENT);
    const COLORREF oldColor = ::SetTextColor(dc, color);
    HGDIOBJ oldFont = ::SelectObject(dc, font);

    UINT flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;
    if (align == 1)
    {
        flags |= DT_RIGHT;
    }
    else if (align == 2)
    {
        flags |= DT_CENTER;
    }
    else
    {
        flags |= DT_LEFT;
    }
    RECT area = box;
    ::DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &area, flags);

    ::SelectObject(dc, oldFont);
    ::SetTextColor(dc, oldColor);
    ::SetBkMode(dc, oldMode);
}

void drawLine(HDC dc, int x1, int y1, int x2, int y2, COLORREF color)
{
    HPEN pen = ::CreatePen(PS_SOLID, 1, color);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    ::MoveToEx(dc, x1, y1, nullptr);
    ::LineTo(dc, x2, y2);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);
}

void paintLabel(HDC dc, const RECT& box, const std::wstring& text, int align, COLORREF color)
{
    drawText(dc, box, text, uiFont(), color, align);
}

void paintGroupBox(HDC dc, const RECT& box, const std::wstring& caption)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    // 标题字高：9pt 雅黑在 96dpi 下约 16px，留 18px 给标题带。
    //
    // 这里踩过一次：原来把标题画在 box.top - 8（分组框上边框之上），
    // 而控件客户区就是 box，负坐标直接被裁掉 —— 标题只剩下半截。
    // 现在改成「边框从 titleBand 之下开始，标题画在 titleBand 里」，
    // 与 Win32 BS_GROUPBOX 的语义一致，也不会画出控件边界。
    const int titleBand = 18;
    const int pad = 10;
    const int titleLeft = box.left + pad;

    int titleWidth = 0;
    if (!caption.empty())
    {
        HGDIOBJ oldFont = ::SelectObject(dc, boldFont());
        SIZE size = {};
        ::GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &size);
        ::SelectObject(dc, oldFont);
        titleWidth = size.cx;
    }

    // 1) 先画边框（圆角矩形，填充页面底色）
    const RECT frame = {box.left, box.top + titleBand, box.right, box.bottom};
    fillRoundRect(dc, frame, 4, gPalette.pageBg, gPalette.groupBorder);

    // 2) 再把标题位置那段上边框擦掉，做出「边框被标题断开」的效果。
    //    必须在画边框之后擦，否则会被边框重新盖住。
    if (titleWidth > 0)
    {
        RECT gap = {titleLeft - 3, frame.top - 1, titleLeft + titleWidth + 5, frame.top + 2};
        HBRUSH background = ::CreateSolidBrush(gPalette.pageBg);
        ::FillRect(dc, &gap, background);
        ::DeleteObject(background);

        // 3) 最后写标题文字，整块都落在客户区内
        RECT titleBox = {titleLeft, box.top, titleLeft + titleWidth + 2, box.top + titleBand};
        drawText(dc, titleBox, caption, boldFont(), gPalette.groupTitle, 0);
    }
}

void paintButton(HDC dc, const RECT& box, const std::wstring& text, bool pressed, bool focused, bool primary)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    const int radius = 3;
    COLORREF top = RGB(0xFA, 0xFB, 0xFC);
    COLORREF bottom = RGB(0xEF, 0xF1, 0xF5);
    COLORREF border = gPalette.controlBorder;
    COLORREF textColor = gPalette.text;

    if (primary)
    {
        top = pressed ? RGB(0x00, 0x62, 0xAD) : RGB(0x0A, 0x84, 0xE0);
        bottom = pressed ? RGB(0x00, 0x54, 0x96) : gPalette.accent;
        border = pressed ? gPalette.accentDown : RGB(0x00, 0x6A, 0xBE);
        textColor = gPalette.textOnAccent;
    }
    else if (pressed)
    {
        top = RGB(0xDF, 0xE3, 0xEA);
        bottom = RGB(0xD6, 0xDB, 0xE3);
        border = RGB(0xB8, 0xC0, 0xCB);
    }

    fillRoundGradient(dc, box, radius, top, bottom, border);

    if (focused)
    {
        RECT inner = {box.left + 2, box.top + 2, box.right - 2, box.bottom - 2};
        strokeRoundRect(dc, inner, radius, primary ? RGB(0x7A, 0xBD, 0xF5) : gPalette.accent);
    }

    RECT textBox = box;
    if (pressed)
    {
        ::OffsetRect(&textBox, 0, 1);
    }
    drawText(dc, textBox, text, uiFont(), textColor, 2);
}

void paintCheck(HDC dc, const RECT& box, const std::wstring& text, bool checked)
{
    const int size = 14;
    int centerY = (box.top + box.bottom) / 2;
    RECT mark = {box.left + 1, centerY - size / 2, box.left + 1 + size, centerY - size / 2 + size};

    if (checked)
    {
        fillRoundRect(dc, mark, 2, gPalette.accent, gPalette.accentDown);
        // 对勾：两段折线，线宽 2
        HPEN pen = ::CreatePen(PS_SOLID, 2, gPalette.textOnAccent);
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        ::MoveToEx(dc, mark.left + 3, mark.top + size / 2, nullptr);
        ::LineTo(dc, mark.left + 6, mark.top + size - 4);
        ::LineTo(dc, mark.right - 3, mark.top + 4);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    }
    else
    {
        fillRoundRect(dc, mark, 2, gPalette.controlBg, gPalette.controlBorder);
    }

    RECT textBox = {mark.right + 6, box.top, box.right, box.bottom};
    drawText(dc, textBox, text, uiFont(), gPalette.text, 0);
}

void paintRadio(HDC dc, const RECT& box, const std::wstring& text, bool checked)
{
    const int size = 14;
    const int centerY = (box.top + box.bottom) / 2;
    const int cx = box.left + 1 + size / 2;
    const int left = box.left + 1;

    HBRUSH filled = ::CreateSolidBrush(checked ? gPalette.accent : gPalette.controlBg);
    HPEN ring = ::CreatePen(PS_SOLID, 1, checked ? gPalette.accentDown : gPalette.controlBorder);
    HGDIOBJ oldBrush = ::SelectObject(dc, filled);
    HGDIOBJ oldPen = ::SelectObject(dc, ring);
    ::Ellipse(dc, left, centerY - size / 2, left + size, centerY - size / 2 + size);
    ::SelectObject(dc, oldPen);
    ::SelectObject(dc, oldBrush);
    ::DeleteObject(ring);
    ::DeleteObject(filled);

    if (checked)
    {
        HBRUSH dot = ::CreateSolidBrush(gPalette.textOnAccent);
        HGDIOBJ brush = ::SelectObject(dc, dot);
        HGDIOBJ pen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        const int inner = 4;
        ::Ellipse(dc, cx - inner, centerY - inner, cx + inner, centerY + inner);
        ::SelectObject(dc, pen);
        ::SelectObject(dc, brush);
        ::DeleteObject(dot);
    }

    RECT textBox = {left + size + 6, box.top, box.right, box.bottom};
    drawText(dc, textBox, text, uiFont(), gPalette.text, 0);
}

void paintProgress(HDC dc, const RECT& box, int percent)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    RECT frame = box;
    fillRoundRect(dc, frame, 3, RGB(0xEE, 0xF1, 0xF5), gPalette.controlBorder);

    const int clamped = (std::max)(0, (std::min)(100, percent));
    const int width = box.right - box.left - 2;
    const int filled = width * clamped / 100;
    if (filled > 0)
    {
        RECT bar = {box.left + 1, box.top + 1, box.left + 1 + filled, box.bottom - 1};
        fillRoundGradient(dc, bar, 2, RGB(0x3C, 0xA0, 0xE8), gPalette.accent, CLR_INVALID);
    }
}

void paintNavButton(HDC dc, const RECT& box, const std::wstring& text, int glyph, bool active)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    const COLORREF fill = active ? gPalette.navActive : gPalette.navIdle;
    const COLORREF iconColor = active ? gPalette.textOnAccent : RGB(0x4A, 0x55, 0x63);
    fillRoundRect(dc, box, 4, fill, active ? gPalette.accentDown : gPalette.chromeLine);

    // 占位图形：按编号挑一种最简单的几何，绝不使用 SC 的位图
    const int cx = (box.left + box.right) / 2;
    const int iconTop = box.top + 12;
    const int size = 26;
    HPEN pen = ::CreatePen(PS_SOLID, 2, iconColor);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));

    switch (glyph % 5)
    {
    case 0: // 显示器
        ::Rectangle(dc, cx - size / 2, iconTop, cx + size / 2, iconTop + size * 2 / 3);
        ::MoveToEx(dc, cx - size / 4, iconTop + size * 2 / 3 + 4, nullptr);
        ::LineTo(dc, cx + size / 4, iconTop + size * 2 / 3 + 4);
        break;
    case 1: // 两个叠放的方块（目标系统）
        ::Rectangle(dc, cx - size / 2, iconTop, cx + size / 4, iconTop + size * 3 / 4);
        ::Rectangle(dc, cx - size / 4, iconTop + size / 4, cx + size / 2, iconTop + size);
        break;
    case 2: // 清单三行
        for (int i = 0; i < 3; ++i)
        {
            ::MoveToEx(dc, cx - size / 2, iconTop + i * 8, nullptr);
            ::LineTo(dc, cx + size / 2, iconTop + i * 8);
        }
        break;
    case 3: // 向下箭头（部署）
        ::MoveToEx(dc, cx, iconTop, nullptr);
        ::LineTo(dc, cx, iconTop + size - 6);
        ::MoveToEx(dc, cx - 8, iconTop + size - 14, nullptr);
        ::LineTo(dc, cx, iconTop + size - 6);
        ::LineTo(dc, cx + 8, iconTop + size - 14);
        break;
    default: // 齿轮近似（封装）
        ::Ellipse(dc, cx - size / 2, iconTop, cx + size / 2, iconTop + size);
        ::MoveToEx(dc, cx, iconTop - 4, nullptr);
        ::LineTo(dc, cx, iconTop + 4);
        ::MoveToEx(dc, cx, iconTop + size - 4, nullptr);
        ::LineTo(dc, cx, iconTop + size + 4);
        break;
    }
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);

    RECT textBox = {box.left + 4, box.bottom - 26, box.right - 4, box.bottom - 8};
    drawText(dc, textBox, text, navFont(), active ? gPalette.textOnAccent : gPalette.text, 2);
}

void attachHover(HWND control)
{
    if (control == nullptr)
    {
        return;
    }
    auto* state = new HoverState();
    ::SetWindowSubclass(control, hoverProc, kHoverSubclassId, reinterpret_cast<DWORD_PTR>(state));
}

bool isHot(HWND control)
{
    if (control == nullptr)
    {
        return false;
    }
    HoverState* state = nullptr;
    if (!::GetWindowSubclass(control, hoverProc, kHoverSubclassId, reinterpret_cast<DWORD_PTR*>(&state)))
    {
        return false;
    }
    return state != nullptr && state->hot;
}

// ---------------------------------------------------------------- 整控件自绘

namespace {

constexpr UINT_PTR kPaintSubclassId = 0x4F535032;

struct PaintState
{
    PaintRole role = PaintRole::Label;
    int param = 0;
    bool hot = false;
    bool navActive = false;
};

std::wstring windowTextOf(HWND hwnd)
{
    const int length = ::GetWindowTextLengthW(hwnd);
    if (length <= 0)
    {
        return std::wstring();
    }
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    const int copied = ::GetWindowTextW(hwnd, text.data(), length + 1);
    text.resize(copied < 0 ? 0 : static_cast<std::size_t>(copied));
    return text;
}

void paintByRole(HDC dc, HWND hwnd, const PaintState& state)
{
    RECT box = {};
    ::GetClientRect(hwnd, &box);
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }

    // 控件底色一律铺页面底色：这些控件都坐在白色内容区上，
    // 不铺的话自绘圆角外面会露出父窗口没刷干净的一块。
    HBRUSH background = ::CreateSolidBrush(gPalette.pageBg);
    ::FillRect(dc, &box, background);
    ::DeleteObject(background);

    const std::wstring text = windowTextOf(hwnd);
    const bool hot = state.hot;

    switch (state.role)
    {
    case PaintRole::Label:
        paintLabel(dc, box, text, state.param, gPalette.text);
        break;
    case PaintRole::GroupBox:
        paintGroupBox(dc, box, text);
        break;
    case PaintRole::Button:
    case PaintRole::PrimaryButton: {
        const LRESULT buttonState = ::SendMessageW(hwnd, BM_GETSTATE, 0, 0);
        const bool pressed = (buttonState & BST_PUSHED) != 0;
        const bool focused = (buttonState & BST_FOCUS) != 0;
        // 悬停时把底色调亮一点：不加这条，鼠标移上去完全没有反馈
        if (hot && !pressed)
        {
            RECT glow = box;
            fillRoundRect(
                dc,
                glow,
                3,
                CLR_INVALID,
                state.role == PaintRole::PrimaryButton ? RGB(0x7A, 0xBD, 0xF5) : gPalette.accent
            );
        }
        paintButton(dc, box, text, pressed, focused, state.role == PaintRole::PrimaryButton);
        break;
    }
    case PaintRole::Check: {
        const bool checked = ::SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (hot)
        {
            RECT underline = {box.left, box.bottom - 1, box.right, box.bottom};
            HBRUSH brush = ::CreateSolidBrush(gPalette.controlLine);
            ::FillRect(dc, &underline, brush);
            ::DeleteObject(brush);
        }
        paintCheck(dc, box, text, checked);
        break;
    }
    case PaintRole::Radio: {
        const bool checked = ::SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
        paintRadio(dc, box, text, checked);
        break;
    }
    case PaintRole::Separator:
        drawLine(dc, box.left, box.top, box.left, box.bottom - 1, gPalette.separator);
        break;
    case PaintRole::NavButton:
        paintNavButton(dc, box, text, state.param, state.navActive);
        break;
    }
}

LRESULT CALLBACK paintProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR refData)
{
    auto* state = reinterpret_cast<PaintState*>(refData);
    switch (message)
    {
    case WM_PAINT: {
        PAINTSTRUCT paint = {};
        HDC dc = ::BeginPaint(hwnd, &paint);
        if (dc != nullptr && state != nullptr)
        {
            paintByRole(dc, hwnd, *state);
        }
        ::EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1; // 背景在 WM_PAINT 里一起刷，避免闪烁
    case WM_PRINT:
        // Button 这类系统类自己处理 WM_PRINT，不会往下发 WM_PRINTCLIENT，
        // 于是离屏截图里按钮画成系统默认样子（实测是一块白），自绘完全失效。
        // 这里直接接管 WM_PRINT；DC 的视口原点由调用方设好。
        if (state != nullptr && wParam != 0)
        {
            paintByRole(reinterpret_cast<HDC>(wParam), hwnd, *state);
        }
        return 0;
    case WM_PRINTCLIENT:
        // 离屏截图（--ui-shot）走这条：WM_PRINT 不会触发 WM_PAINT
        if (state != nullptr && wParam != 0)
        {
            paintByRole(reinterpret_cast<HDC>(wParam), hwnd, *state);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (state != nullptr && !state->hot)
        {
            state->hot = true;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        {
            TRACKMOUSEEVENT track = {};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            ::TrackMouseEvent(&track);
        }
        break;
    case WM_MOUSELEAVE:
        if (state != nullptr && state->hot)
        {
            state->hot = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_NCDESTROY:
        ::RemoveWindowSubclass(hwnd, paintProc, kPaintSubclassId);
        delete state;
        break;
    default:
        break;
    }
    return ::DefSubclassProc(hwnd, message, wParam, lParam);
}

} // namespace

void attachPaint(HWND control, PaintRole role, int param)
{
    if (control == nullptr)
    {
        return;
    }
    auto* state = new PaintState();
    state->role = role;
    state->param = param;
    ::SetWindowSubclass(control, paintProc, kPaintSubclassId, reinterpret_cast<DWORD_PTR>(state));
    ::InvalidateRect(control, nullptr, TRUE);
}

void setNavActive(HWND control, bool active)
{
    if (control == nullptr)
    {
        return;
    }
    PaintState* state = nullptr;
    if (!::GetWindowSubclass(control, paintProc, kPaintSubclassId, reinterpret_cast<DWORD_PTR*>(&state)))
    {
        return;
    }
    if (state != nullptr && state->navActive != active)
    {
        state->navActive = active;
        ::InvalidateRect(control, nullptr, FALSE);
    }
}

} // namespace osp::ui::skin
