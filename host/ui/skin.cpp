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
    /*groupBorder*/ RGB(0xD5, 0xDF, 0xE5),
    /*groupTitle*/ RGB(0x1A, 0x1A, 0x1A),
    /*text*/ RGB(0x1F, 0x1F, 0x1F),
    /*textDim*/ RGB(0x6E, 0x7A, 0x89),
    /*textOnAccent*/ RGB(0xFF, 0xFF, 0xFF),
    /*accent*/ RGB(0x00, 0x78, 0xD4),
    /*accentDown*/ RGB(0x00, 0x5A, 0x9E),
    /*controlBg*/ RGB(0xFF, 0xFF, 0xFF),
    /*controlBorder*/ RGB(0x70, 0x70, 0x70),
    /*controlLine*/ RGB(0xE4, 0xE8, 0xEE),
    /*separator*/ RGB(0xE2, 0xE6, 0xEC),
    /*captionTop*/ RGB(0x98, 0xB4, 0xD0),
    /*captionBottom*/ RGB(0xB9, 0xD1, 0xEA),
    /*captionGlow*/ RGB(0xC9, 0xD8, 0xF4),
    /*captionText*/ RGB(0x00, 0x00, 0x00),
    /*captionGlyph*/ RGB(0x53, 0x56, 0x6A),
    /*captionClose*/ RGB(0xBA, 0x4A, 0x33),
    /*navHover*/ RGB(0xF3, 0xF7, 0xFC),
    /*navActiveBg*/ RGB(0xE8, 0xEF, 0xF8),
    /*navGlyph*/ RGB(0x3C, 0x6E, 0x9F),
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
    // 参考图是标准 fieldset：1px 浅灰边线，标题压在**上边线上**，
    // 标题背后那一段线被擦掉。所以边框从 top + 9 起画（标题字高的一半），
    // 标题文字垂直居中于 top..top+18 —— 两者自然对在同一条线上。
    //
    // 早先的写法把标题画在 box.top - 8（控件上边界之外），负坐标被裁掉，
    // 表现是「标题只剩半截」；这里整块都在客户区内，不会再裁。
    const int lineAt = box.top + 9;
    const int titleHeight = 18;
    const int pad = 10;
    const int titleLeft = box.left + pad;

    int titleWidth = 0;
    if (!caption.empty())
    {
        HGDIOBJ oldFont = ::SelectObject(dc, uiFont());
        SIZE size = {};
        ::GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &size);
        ::SelectObject(dc, oldFont);
        titleWidth = size.cx;
    }

    // 1) 边框（圆角 3px，填充页面底色）
    const RECT frame = {box.left, lineAt, box.right, box.bottom};
    fillRoundRect(dc, frame, 3, gPalette.pageBg, gPalette.groupBorder);

    // 2) 擦掉标题背后那一段上边线，做出「边框被标题断开」
    if (titleWidth > 0)
    {
        RECT gap = {titleLeft - 3, lineAt - 1, titleLeft + titleWidth + 4, lineAt + 1};
        HBRUSH background = ::CreateSolidBrush(gPalette.pageBg);
        ::FillRect(dc, &gap, background);
        ::DeleteObject(background);
    }

    // 3) 标题：参考图是常规字重、近黑，不是彩色粗体
    RECT titleBox = {titleLeft, box.top, box.right - pad, box.top + titleHeight};
    drawText(dc, titleBox, caption, uiFont(), gPalette.groupTitle, 0);
}

void paintButton(HDC dc, const RECT& box, const std::wstring& text, bool pressed, bool focused, bool primary)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    // 参考图里的普通按钮：近白到浅灰的竖向渐变 + 1px 深灰边线 + 近黑文字，
    // 这是 Win7 经典按钮的观感，与内容区的白色面板对比清楚。
    const int radius = 3;
    COLORREF top = RGB(0xFC, 0xFC, 0xFC);
    COLORREF bottom = RGB(0xE6, 0xE8, 0xEC);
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
        top = RGB(0xE4, 0xE6, 0xEA);
        bottom = RGB(0xD8, 0xDC, 0xE2);
        border = RGB(0x60, 0x60, 0x60);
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

void paintNavItem(HDC dc, const RECT& box, const std::wstring& text, int glyph, bool active, bool hot)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    // 参考图左侧功能列的行样式：白底、图标在左、文字在右、无边框。
    // 选中项是一块浅色底（参考图里也是浅底，不是蓝底反白），
    // 悬停项比选中项更淡一格，鼠标移上去才有反馈。
    const COLORREF fill = active ? gPalette.navActiveBg : (hot ? gPalette.navHover : gPalette.pageBg);
    if (fill != gPalette.pageBg)
    {
        fillRoundRect(dc, box, 2, fill, CLR_INVALID);
    }

    // 图标：16x16 的线描图形，按编号挑一种最简单几何，不使用 SC 的位图
    const int size = 16;
    const int iconLeft = box.left + 12;
    const int iconTop = (box.top + box.bottom) / 2 - size / 2;
    const int cx = iconLeft + size / 2;
    const COLORREF glyphColor = active ? gPalette.accentDown : gPalette.navGlyph;

    HPEN pen = ::CreatePen(PS_SOLID, 1, glyphColor);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));

    switch (glyph % 5)
    {
    case 0: // 显示器
        ::Rectangle(dc, iconLeft, iconTop + 1, iconLeft + size - 1, iconTop + size * 2 / 3);
        ::MoveToEx(dc, cx - 3, iconTop + size - 2, nullptr);
        ::LineTo(dc, cx + 3, iconTop + size - 2);
        ::MoveToEx(dc, cx, iconTop + size * 2 / 3, nullptr);
        ::LineTo(dc, cx, iconTop + size - 2);
        break;
    case 1: // 两枚叠放的盘片
        ::Rectangle(dc, iconLeft, iconTop, iconLeft + size * 3 / 4, iconTop + size * 3 / 4);
        ::Rectangle(dc, iconLeft + size / 4, iconTop + size / 4, iconLeft + size, iconTop + size);
        break;
    case 2: // 清单
        for (int i = 0; i < 3; ++i)
        {
            const int y = iconTop + 2 + i * 5;
            ::MoveToEx(dc, iconLeft, y, nullptr);
            ::LineTo(dc, iconLeft + size, y);
        }
        break;
    case 3: // 向下箭头（部署）
        ::MoveToEx(dc, cx, iconTop, nullptr);
        ::LineTo(dc, cx, iconTop + size - 3);
        ::MoveToEx(dc, cx - 5, iconTop + size - 8, nullptr);
        ::LineTo(dc, cx, iconTop + size - 3);
        ::LineTo(dc, cx + 5, iconTop + size - 8);
        break;
    default: // 圆环（封装）
        ::Ellipse(dc, iconLeft + 1, iconTop + 1, iconLeft + size - 1, iconTop + size - 1);
        break;
    }
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);

    RECT textBox = {iconLeft + size + 8, box.top, box.right - 6, box.bottom};
    drawText(dc, textBox, text, uiFont(), active ? gPalette.accentDown : gPalette.text, 0);
}

RECT captionButtonRect(const RECT& box, int index)
{
    // 参考图：三枚按钮各 30px 宽、贴右缘，从左到右是 最小化 / 最大化 / 关闭，
    // 也就是说关闭固定在最右侧。索引 0/1/2 对应 最小化/最大化/关闭，
    // 所以偏移要从右往左数：(2 - index)。
    const int width = 30;
    const int right = box.right - (2 - index) * width;
    RECT out = {right - width, box.top, right, box.bottom};
    return out;
}

int captionButtonIndex(const RECT& box, POINT pt)
{
    if (pt.y < box.top || pt.y >= box.bottom)
    {
        return -1;
    }
    for (int i = 0; i < 3; ++i)
    {
        const RECT button = captionButtonRect(box, i);
        if (pt.x >= button.left && pt.x < button.right)
        {
            return i;
        }
    }
    return -1;
}

void paintCaption(HDC dc, const RECT& box, const std::wstring& title)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    const int glow = 4;
    const int bodyBottom = box.bottom - glow;

    // 1) 主体渐变（逐行画，不引 msimg32）
    for (int y = box.top; y < bodyBottom; ++y)
    {
        const double t = bodyBottom - box.top <= 1
            ? 0.0
            : static_cast<double>(y - box.top) / static_cast<double>(bodyBottom - box.top - 1);
        const auto mix = [t](int a, int b) {
            return static_cast<int>(std::lround(a + (b - a) * t));
        };
        const COLORREF color =
            RGB(mix(GetRValue(gPalette.captionTop), GetRValue(gPalette.captionBottom)),
                mix(GetGValue(gPalette.captionTop), GetGValue(gPalette.captionBottom)),
                mix(GetBValue(gPalette.captionTop), GetBValue(gPalette.captionBottom)));
        RECT row = {box.left, y, box.right, y + 1};
        HBRUSH brush = ::CreateSolidBrush(color);
        ::FillRect(dc, &row, brush);
        ::DeleteObject(brush);
    }
    // 2) 底部亮边（参考图顶栏下沿有一段更亮的窄条）
    {
        RECT row = {box.left, bodyBottom, box.right, box.bottom};
        HBRUSH brush = ::CreateSolidBrush(gPalette.captionGlow);
        ::FillRect(dc, &row, brush);
        ::DeleteObject(brush);
    }

    // 3) 左上角应用图标：16x16，白底圆角 + 显示器线描
    const int height = box.bottom - box.top;
    const int iconSize = 16;
    const RECT iconBox = {
        box.left + 8,
        box.top + (height - iconSize) / 2,
        box.left + 8 + iconSize,
        box.top + (height - iconSize) / 2 + iconSize
    };
    fillRoundRect(dc, iconBox, 3, RGB(0xF2, 0xF7, 0xFD), RGB(0x6E, 0x86, 0xA0));
    {
        HPEN pen = ::CreatePen(PS_SOLID, 1, RGB(0x1E, 0x3A, 0x57));
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
        ::Rectangle(dc, iconBox.left + 3, iconBox.top + 4, iconBox.right - 3, iconBox.bottom - 5);
        ::MoveToEx(dc, iconBox.left + 6, iconBox.bottom - 2, nullptr);
        ::LineTo(dc, iconBox.right - 6, iconBox.bottom - 2);
        ::SelectObject(dc, oldBrush);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    }

    // 4) 标题（黑色，参考图就是黑字压在渐变上）
    RECT titleBox = {iconBox.right + 6, box.top, box.right - 96, box.bottom};
    drawText(dc, titleBox, title, boldFont(), gPalette.captionText, 0);

    // 5) 右侧三枚按钮。关闭钮红底白叉，其余透明底深灰字形。
    const RECT closeBox = captionButtonRect(box, 2);
    {
        RECT fill = closeBox;
        HBRUSH brush = ::CreateSolidBrush(gPalette.captionClose);
        ::FillRect(dc, &fill, brush);
        ::DeleteObject(brush);

        HPEN pen = ::CreatePen(PS_SOLID, 2, RGB(0xFF, 0xFF, 0xFF));
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        const int cxx = (closeBox.left + closeBox.right) / 2;
        const int cyy = (closeBox.top + closeBox.bottom) / 2;
        ::MoveToEx(dc, cxx - 4, cyy - 4, nullptr);
        ::LineTo(dc, cxx + 4, cyy + 4);
        ::MoveToEx(dc, cxx + 4, cyy - 4, nullptr);
        ::LineTo(dc, cxx - 4, cyy + 4);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    }

    const auto drawGlyphButtons = [&](int index, int kind) {
        const RECT button = captionButtonRect(box, index);
        HPEN pen = ::CreatePen(PS_SOLID, 1, gPalette.captionGlyph);
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
        const int cxx = (button.left + button.right) / 2;
        const int cyy = (button.top + button.bottom) / 2;
        if (kind == 0)
        {
            ::MoveToEx(dc, cxx - 5, cyy + 1, nullptr);
            ::LineTo(dc, cxx + 5, cyy + 1);
        }
        else if (kind == 1)
        {
            ::Rectangle(dc, cxx - 5, cyy - 4, cxx + 5, cyy + 4);
            ::MoveToEx(dc, cxx - 5, cyy - 4, nullptr);
            ::LineTo(dc, cxx - 5, cyy + 4);
        }
        ::SelectObject(dc, oldBrush);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    };
    drawGlyphButtons(0, 0); // 最小化：一条横线
    drawGlyphButtons(1, 1); // 最大化/还原：方框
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

    // 控件底色：侧栏与内容区都是白底（参考图就是这样），统一铺白。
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
        paintNavItem(dc, box, text, state.param, state.navActive, hot);
        break;
    case PaintRole::Status:
        // 底栏状态用次要色：与旁边四个按钮同色同字体时，它会被读成第五个按钮
        // （截图评审时就是这么被指出来的）。
        paintLabel(dc, box, text, 0, gPalette.textDim);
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
