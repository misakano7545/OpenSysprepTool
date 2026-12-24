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
    /*groupTitle*/ RGB(0x59, 0x59, 0x59),
    /*groupRule*/ RGB(0x56, 0xA8, 0xD0),
    /*text*/ RGB(0x59, 0x59, 0x59), // SC 实测正文/标签/编辑框文字统一是 89,89,89
    /*textDim*/ RGB(0x6E, 0x7A, 0x89),
    /*textOnAccent*/ RGB(0xFF, 0xFF, 0xFF),
    /*accent*/ RGB(0x00, 0x78, 0xD4),
    /*accentDown*/ RGB(0x00, 0x5A, 0x9E),
    /*controlBg*/ RGB(0xFF, 0xFF, 0xFF),
    /*controlBorder*/ RGB(0xB0, 0xB0, 0xB0), // SC 实测复选框/单选圈边线 (176,176,176)
    /*controlLine*/ RGB(0xE4, 0xE8, 0xEE),
    /*separator*/ RGB(0xE2, 0xE6, 0xEC),
    /*captionTop*/ RGB(0x98, 0xB4, 0xD0),
    /*captionBottom*/ RGB(0xB9, 0xD1, 0xEA),
    /*captionGlow*/ RGB(0xC9, 0xD8, 0xF4),
    /*captionText*/ RGB(0x00, 0x00, 0x00),
    /*captionGlyph*/ RGB(0x53, 0x56, 0x6A),
    /*captionClose*/ RGB(0xBA, 0x4A, 0x33),
    /*navHover*/ RGB(0x39, 0x9C, 0xFF),
    /*navActiveBg*/ RGB(0x4A, 0xA6, 0xFF),
    /*navGlyph*/ RGB(0xFF, 0xFF, 0xFF),
    /*topBand*/ RGB(0x1A, 0x8E, 0xFF),
    /*success*/ RGB(0x2E, 0xA0, 0x43),
    /*danger*/ RGB(0xC0, 0x3A, 0x2B),
};

HFONT gUiFont = nullptr;
HFONT gBoldFont = nullptr;
HFONT gNavFont = nullptr;
HFONT gHeadingFont = nullptr;
HFONT gBrandFont = nullptr;
HFONT gTinyFont = nullptr;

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
// Delphi 的 Caption 把 '&' 当快捷键前缀（显示时去掉、下一字符加下划线）；
// 直接 DT_NOPREFIX 画原文会把 「(&A)」整串露出来，与 SC 实拍不符。
std::wstring stripAccel(const std::wstring& text)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == L'&' && i + 1 < text.size() && text[i + 1] != L'&')
        {
            continue;
        }
        if (text[i] == L'&')
        {
            ++i;
        }
        out.push_back(text[i]);
    }
    return out;
}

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

namespace {

// 过渡带逐行实测值（nav0_win.png，窗口 y=101..129）。29 行，一字不差照抄，
// 换成线性插值会在起点附近差 3~5 个色阶，肉眼看得出「那道过渡不对劲」。
constexpr unsigned char kFadeRows[29][3] = {
    {202, 228, 254}, {202, 228, 254}, {203, 229, 254}, {205, 230, 254}, {206, 231, 254}, {208, 231, 254},
    {210, 233, 254}, {212, 233, 254}, {214, 235, 254}, {216, 235, 255}, {218, 236, 254}, {220, 237, 254},
    {223, 239, 254}, {225, 240, 254}, {227, 242, 255}, {229, 243, 255}, {232, 244, 254}, {234, 245, 254},
    {237, 246, 255}, {239, 247, 255}, {241, 248, 255}, {243, 249, 253}, {246, 250, 255}, {247, 251, 255},
    {249, 252, 255}, {251, 253, 255}, {252, 253, 255}, {254, 254, 255}, {254, 255, 255},
};

} // namespace

COLORREF pageBackgroundAt(int windowY)
{
    if (windowY < kBandHeight)
    {
        return gPalette.topBand;
    }
    const int index = windowY - kBandHeight;
    if (index >= 0 && index < static_cast<int>(sizeof(kFadeRows) / sizeof(kFadeRows[0])))
    {
        return RGB(kFadeRows[index][0], kFadeRows[index][1], kFadeRows[index][2]);
    }
    return gPalette.pageBg;
}

int windowYOf(HWND control)
{
    if (control == nullptr)
    {
        return 0;
    }
    RECT rect = {};
    ::GetWindowRect(control, &rect);
    const HWND root = ::GetAncestor(control, GA_ROOT);
    POINT point = {rect.left, rect.top};
    if (root != nullptr)
    {
        ::ScreenToClient(root, &point);
    }
    return point.y;
}

void fillPageBackground(HDC dc, const RECT& box, int windowY)
{
    // box 用的是控件自己的客户区坐标（top 一般是 0），windowY 是这块客户区
    // 左上角在整窗里的位置。所以逐行取色时算的是 windowY + (y - box.top)，
    // 不是 windowY + y —— 后者对已经处在窗口坐标里的矩形（比如外壳自己那块）
    // 会把偏移加两遍，表现是过渡带整段被跳过、露出一条白。
    for (int y = box.top; y < box.bottom; ++y)
    {
        const HBRUSH brush = ::CreateSolidBrush(pageBackgroundAt(windowY + (y - box.top)));
        RECT row = {box.left, y, box.right, y + 1};
        ::FillRect(dc, &row, brush);
        ::DeleteObject(brush);
    }
}

const Palette& palette()
{
    return gPalette;
}

HFONT uiFont()
{
    if (gUiFont == nullptr)
    {
        // SC 是 Delphi 程序，皮肤字体是宋体 9pt。实测「系统名称:」墨迹宽 49px，
        // 微软雅黑 9pt 下同样的字是 57px+（超出 57px 的标签框，直接被省略号吃掉），
        // 换回宋体后宽度与 SC 一致。顺序里保留雅黑作后备，怕的是真机上没有宋体。
        static const wchar_t* const faces[] = {
            L"SimSun", L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI"
        };
        gUiFont = makeFont(9, FW_NORMAL, faces, 4);
    }
    return gUiFont;
}

HFONT boldFont()
{
    if (gBoldFont == nullptr)
    {
        // SC 是 Delphi 程序，皮肤字体是宋体 9pt。实测「系统名称:」墨迹宽 49px，
        // 微软雅黑 9pt 下同样的字是 57px+（超出 57px 的标签框，直接被省略号吃掉），
        // 换回宋体后宽度与 SC 一致。顺序里保留雅黑作后备，怕的是真机上没有宋体。
        static const wchar_t* const faces[] = {
            L"SimSun", L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI"
        };
        gBoldFont = makeFont(9, FW_SEMIBOLD, faces, 4);
    }
    return gBoldFont;
}

HFONT navFont()
{
    if (gNavFont == nullptr)
    {
        // SC 是 Delphi 程序，皮肤字体是宋体 9pt。实测「系统名称:」墨迹宽 49px，
        // 微软雅黑 9pt 下同样的字是 57px+（超出 57px 的标签框，直接被省略号吃掉），
        // 换回宋体后宽度与 SC 一致。顺序里保留雅黑作后备，怕的是真机上没有宋体。
        static const wchar_t* const faces[] = {
            L"SimSun", L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI"
        };
        gNavFont = makeFont(10, FW_NORMAL, faces, 4);
    }
    return gNavFont;
}

HFONT headingFont()
{
    if (gHeadingFont == nullptr)
    {
        // SC 是 Delphi 程序，皮肤字体是宋体 9pt。实测「系统名称:」墨迹宽 49px，
        // 微软雅黑 9pt 下同样的字是 57px+（超出 57px 的标签框，直接被省略号吃掉），
        // 换回宋体后宽度与 SC 一致。顺序里保留雅黑作后备，怕的是真机上没有宋体。
        static const wchar_t* const faces[] = {
            L"SimSun", L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI"
        };
        gHeadingFont = makeFont(20, FW_NORMAL, faces, 4);
    }
    return gHeadingFont;
}

void releaseFonts()
{
    const auto drop = [](HFONT& font) {
        if (font != nullptr)
        {
            ::DeleteObject(font);
            font = nullptr;
        }
    };
    drop(gHeadingFont);
    drop(gUiFont);
    drop(gBoldFont);
    drop(gNavFont);
    drop(gBrandFont);
    drop(gTinyFont);
    return;
}

// 顶栏品牌：12pt 粗体唯一用的一处；副标题 7pt（SC 实测字高 8px）
HFONT brandFont()
{
    if (gBrandFont == nullptr)
    {
        static const wchar_t* const faces[] = {
            L"SimSun", L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI"
        };
        gBrandFont = makeFont(10, FW_BOLD, faces, 4);
    }
    return gBrandFont;
}

HFONT tinyFont()
{
    if (gTinyFont == nullptr)
    {
        static const wchar_t* const faces[] = {
            L"SimSun", L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI"
        };
        gTinyFont = makeFont(7, FW_NORMAL, faces, 4);
    }
    return gTinyFont;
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

void drawText(
    HDC dc,
    const RECT& box,
    const std::wstring& text,
    HFONT font,
    COLORREF color,
    int align,
    bool vertCenter,
    bool ellipsis
)
{
    if (text.empty())
    {
        return;
    }
    const int oldMode = ::SetBkMode(dc, TRANSPARENT);
    const COLORREF oldColor = ::SetTextColor(dc, color);
    HGDIOBJ oldFont = ::SelectObject(dc, font);

    UINT flags = DT_SINGLELINE | DT_NOPREFIX | (vertCenter ? DT_VCENTER : DT_TOP);
    if (ellipsis)
    {
        flags |= DT_END_ELLIPSIS;
    }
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

void paintShellBackground(HDC dc, const RECT& client)
{
    const Palette& p = palette();

    // 底色分三段（nav0_win.png 逐像素实测）：0..100 平涂蓝，101..129 渐白，130 起纯白。
    // 页面容器与分组框按行取同一份颜色，过渡带才不会被切成生硬的白块。
    RECT white = {client.left, kFadeBottom, client.right, client.bottom};
    HBRUSH pageBrush = ::CreateSolidBrush(p.pageBg);
    ::FillRect(dc, &white, pageBrush);
    ::DeleteObject(pageBrush);

    RECT fade = {client.left, kBandHeight, client.right, kFadeBottom};
    fillPageBackground(dc, fade, kBandHeight);

    RECT band = {client.left, client.top, client.right, kBandHeight};
    HBRUSH bandBrush = ::CreateSolidBrush(p.topBand);
    ::FillRect(dc, &band, bandBrush);
    ::DeleteObject(bandBrush);

    // 页脚上沿那条 1px 分隔线：实测 y=506 通宽、色 (227,227,227)
    drawLine(dc, client.left, 506, client.right - 1, 506, RGB(0xE3, 0xE3, 0xE3));

    // 顶栏右侧品牌区：SC 实测占 x 622..786, y 51..88（图形标 + 主标题 + 副标题），
    // 位置照实测，品牌字样用本项目的名字（不搬 SC 的品牌）。
    const RECT brand = {622, 50, 792, 90};
    paintBrand(dc, brand, L"OpenSysprepTool", L"sysprep tool");

    // 页脚左侧蓝色圆徽（SC 实测 14x14 @ (16,517)）
    const RECT badge = {16, 517, 30, 531};
    paintFooterBadge(dc, badge);
}

void paintLabel(
    HDC dc, const RECT& box, const std::wstring& text, int align, COLORREF color, HFONT font, int topInset
)
{
    // SC 的标签是「从框顶往下数第 2 行起」的顶对齐，不是垂直居中：
    // 实测 21px 高的标签字形落在框顶 +2..+13，居中会落在 +5..+16，整页文字都低 3px。
    HFONT face = font != nullptr ? font : uiFont();
    RECT area = box;
    area.top += topInset;

    // 标签的 DFM Width 只是设计期快照 —— SC 的 TLabel 是 AutoSize，运行时按文字
    // 实际宽度重算，所以那串数字对它没有约束力。差得不多时（≤12px）就不截断、
    // 让它自然溢出那几像素，否则会出现「颜色质量:」显示成「颜色...」这种事，
    // 而 SC 上那一格是完整的。差得多的（值列里的长路径）仍然截断。
    int overflow = 0;
    {
        HGDIOBJ previous = ::SelectObject(dc, face);
        SIZE extent = {};
        if (::GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &extent) != 0)
        {
            overflow = extent.cx - (box.right - box.left);
        }
        ::SelectObject(dc, previous);
    }
    const bool allowOverflow = overflow > 0 && overflow <= 12;
    // font 为 nullptr 时必须自己兜底用 uiFont()：SelectObject(nullptr) 只是返回旧字体，
    // DC 上留着的还是 WM_SETFONT 设进去的那一支，字号/字体全不受这边控制。
    drawText(dc, area, text, face, color, align, false, !allowOverflow);
}

void paintGroupBox(HDC dc, const RECT& box, const std::wstring& caption, COLORREF background)
{
    if (box.right <= box.left || box.bottom <= box.top || caption.empty())
    {
        return;
    }
    // SC 实测（nav0_win.png 逐像素）：分组框**没有边框**，也不填底色。
    // 左上角一行灰标题 (89,89,89)，字高 12px、从框顶 +1 起；
    // 标题右边隔 3px 起一条 1px 细线，位于框顶 +6，起点色 (86,168,208)，
    // 沿 x 方向线性淡出，到框的右边缘时已经完全看不出。
    //
    // 早前那版按「标准 fieldset」画了闭合圆角边框 + 压线标题，与 SC 差得很远：
    // 多出一整圈灰边，标题位置也高出 9px。
    HGDIOBJ oldFont = ::SelectObject(dc, uiFont());
    SIZE size = {};
    ::GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &size);
    ::SelectObject(dc, oldFont);
    const int titleWidth = size.cx;

    const int lineY = box.top + 6;
    const int lineStart = box.left + titleWidth + 3;
    const int lineEnd = box.right;
    if (lineEnd > lineStart)
    {
        const int ruleR = GetRValue(gPalette.groupRule);
        const int ruleG = GetGValue(gPalette.groupRule);
        const int ruleB = GetBValue(gPalette.groupRule);
        const int bgR = GetRValue(background);
        const int bgG = GetGValue(background);
        const int bgB = GetBValue(background);
        const int span = lineEnd - lineStart;
        for (int x = lineStart; x < lineEnd; ++x)
        {
            // t: 0 = 纯细线色，256 = 纯背景色（淡出到看不见）
            const int t = (x - lineStart) * 256 / span;
            const COLORREF color =
                RGB(ruleR + (bgR - ruleR) * t / 256,
                    ruleG + (bgG - ruleG) * t / 256,
                    ruleB + (bgB - ruleB) * t / 256);
            // 必须画 1x1 的实心块：drawLine 底层是 MoveToEx + LineTo，
            // 起点终点相同的时候 GDI 一根线都不画，整条细线就此凭空消失
            // （第一版就是这么写废的，截图里只剩渐变底色）。
            RECT pixel = {x, lineY, x + 1, lineY + 1};
            const HBRUSH brush = ::CreateSolidBrush(color);
            ::FillRect(dc, &pixel, brush);
            ::DeleteObject(brush);
        }
    }

    // 标题墨迹实测占框顶 +2..+13（SC 的 GDI 行是 118..129，框顶 116）。
    // 文字框取 +0..+14，9pt 字在 14px 行高里垂直居中后正好落在 +2..+13。
    RECT titleBox = {box.left, box.top, box.left + titleWidth + 4, box.top + 14};
    drawText(dc, titleBox, caption, uiFont(), gPalette.groupTitle, 0);
}

void paintButton(
    HDC dc,
    const RECT& box,
    const std::wstring& text,
    bool pressed,
    bool focused,
    bool primary,
    int primaryRadius
)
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
    COLORREF border = RGB(0x70, 0x70, 0x70);
    COLORREF textColor = gPalette.text;

    if (primary)
    {
        // SC 主按钮实测（nav0_win.png 的「封装体检」「开始封装」「高级设置」）：
        // 纯色 (27,142,255)、没有描边、白字常规字重。默认是半径 = 半高的胶囊，
        // 「高级设置」是 4px 小圆角矩形（用 primaryRadius 传进来）。
        const int capsule = primaryRadius > 0 ? primaryRadius : (box.bottom - box.top) / 2;
        fillRoundRect(dc, box, capsule, pressed ? RGB(0x14, 0x78, 0xDC) : RGB(0x1B, 0x8E, 0xFF), CLR_INVALID);
        RECT caption = box;
        if (pressed)
        {
            ::OffsetRect(&caption, 0, 1);
        }
        drawText(dc, caption, stripAccel(text), uiFont(), gPalette.textOnAccent, 2);
        return;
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
    drawText(dc, textBox, stripAccel(text), uiFont(), textColor, 2);
}

void paintCheck(HDC dc, const RECT& box, const std::wstring& text, bool checked, bool enabled)
{
    // SC 实测（w7_sm1 截图逐像素）：16x16 方框、1px 边 (176,176,176)、圆角 2、白底；
    // 勾是深灰 (89,89,89) 的折线，不是蓝底白勾。
    const int size = 16;
    const int centerY = (box.top + box.bottom) / 2;
    RECT mark = {box.left + 1, centerY - size / 2, box.left + 1 + size, centerY - size / 2 + size};

    fillRoundRect(dc, mark, 2, gPalette.controlBg, gPalette.controlBorder);
    if (checked)
    {
        const COLORREF ink = RGB(0x59, 0x59, 0x59);
        // 对勾：两段折线，线宽 2
        HPEN pen = ::CreatePen(PS_SOLID, 2, ink);
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        ::MoveToEx(dc, mark.left + 3, mark.top + 8, nullptr);
        ::LineTo(dc, mark.left + 6, mark.top + 11);
        ::LineTo(dc, mark.right - 3, mark.top + 4);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    }

    RECT textBox = {mark.right + 5, box.top, box.right, box.bottom};
    drawText(dc, textBox, stripAccel(text), uiFont(), enabled ? gPalette.text : RGB(0xD1, 0xD1, 0xD1), 0);
}

void paintRadio(HDC dc, const RECT& box, const std::wstring& text, bool checked, bool enabled)
{
    // SC 实测：15px 圆环、1px 边 (176,176,176)、白底；选中是深灰实心点 (89,89,89)。
    const int size = 15;
    const int centerY = (box.top + box.bottom) / 2;
    const int left = box.left + 1;
    const int top = centerY - size / 2;

    HBRUSH filled = ::CreateSolidBrush(gPalette.controlBg);
    HPEN ring = ::CreatePen(PS_SOLID, 1, gPalette.controlBorder);
    HGDIOBJ oldBrush = ::SelectObject(dc, filled);
    HGDIOBJ oldPen = ::SelectObject(dc, ring);
    ::Ellipse(dc, left, top, left + size, top + size);
    ::SelectObject(dc, oldPen);
    ::SelectObject(dc, oldBrush);
    ::DeleteObject(ring);
    ::DeleteObject(filled);

    if (checked)
    {
        HBRUSH dot = ::CreateSolidBrush(RGB(0x59, 0x59, 0x59));
        HGDIOBJ brush = ::SelectObject(dc, dot);
        HGDIOBJ pen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        const int inner = 4;
        const int cx = left + size / 2 + 1;
        const int cy = top + size / 2 + 1;
        ::Ellipse(dc, cx - inner, cy - inner, cx + inner, cy + inner);
        ::SelectObject(dc, pen);
        ::SelectObject(dc, brush);
        ::DeleteObject(dot);
    }

    RECT textBox = {left + size + 5, box.top, box.right, box.bottom};
    drawText(dc, textBox, stripAccel(text), uiFont(), enabled ? gPalette.text : RGB(0xD1, 0xD1, 0xD1), 0);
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

// SC 选中态实测：不是平涂一块亮蓝，而是从块顶到块底逐渐加亮的竖向渐变。
// 数值来自 nav0_win.png 逐行采样（块 100x78 位于 y=23）：
//   y=23..49 与顶栏底色 (26,142,255) 完全相同 —— 上半截根本看不出边界；
//   y=50 起开始发亮，往后加速，y=100 到 (85,169,250)。
// 只按线性插值画会有 1~2 级误差，这里用实测关键点分段线性，误差压在 2 以内。
static COLORREF navActiveColorAt(int offset, int height)
{
    struct Stop
    {
        int y;
        int r;
        int g;
        int b;
    };
    static const Stop kStops[] = {
        {0, 26, 142, 255},
        {27, 26, 142, 255},
        {37, 32, 142, 249},
        {47, 45, 147, 247},
        {57, 60, 155, 248},
        {67, 74, 163, 249},
        {77, 85, 169, 250},
    };
    constexpr int kDesignHeight = 78;
    int y = height > 0 ? offset * kDesignHeight / height : offset;
    if (y <= kStops[0].y)
    {
        return RGB(kStops[0].r, kStops[0].g, kStops[0].b);
    }
    for (std::size_t i = 1; i < sizeof(kStops) / sizeof(kStops[0]); ++i)
    {
        if (y > kStops[i].y)
        {
            continue;
        }
        const Stop& a = kStops[i - 1];
        const Stop& b = kStops[i];
        const int span = b.y - a.y;
        const int t = span > 0 ? (y - a.y) * 256 / span : 256;
        const int r = a.r + (b.r - a.r) * t / 256;
        const int g = a.g + (b.g - a.g) * t / 256;
        const int bl = a.b + (b.b - a.b) * t / 256;
        return RGB(r, g, bl);
    }
    const Stop& last = kStops[sizeof(kStops) / sizeof(kStops[0]) - 1];
    return RGB(last.r, last.g, last.b);
}

void paintNavItem(HDC dc, const RECT& box, const std::wstring& text, int glyph, bool active, bool hot)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    // SC 的导航项是 100x78 的大块：图标在上、文字在下，白线描 + 白字压在蓝底上。
    // 选中态是「逐渐加亮的竖向渐变」，见 navActiveColorAt；悬停态没有实拍样本，
    // 沿用一块比底色略亮的平涂，并在 docs/SC行为对照.md 里标注为未实测。
    if (active)
    {
        const int height = box.bottom - box.top;
        for (int y = box.top; y < box.bottom; ++y)
        {
            const int offset = y - box.top;
            // 实测选中块左右各有一条 1px 暗边（到 (40,116,219)），暗边内侧再各有一条
            // 更亮的 1px 过渡（到 (110,183,255)）—— 平涂一块渐变会少掉这两道边。
            const double edgeT = std::clamp((offset - 8) / 44.0, 0.0, 1.0);
            const double innerT = std::clamp((offset - 8) / 60.0, 0.0, 1.0);
            const COLORREF base = navActiveColorAt(offset, height);
            const COLORREF edge =
                RGB(static_cast<int>(26 + (40 - 26) * edgeT),
                    static_cast<int>(142 + (116 - 142) * edgeT),
                    static_cast<int>(255 + (219 - 255) * edgeT));
            const COLORREF inner =
                RGB(static_cast<int>(26 + (110 - 26) * innerT),
                    static_cast<int>(142 + (183 - 142) * innerT),
                    static_cast<int>(255 + (255 - 255) * innerT));
            const int cols[] = {box.left, box.left + 1, box.left + 2, box.right - 2, box.right - 1};
            const COLORREF colors[] = {edge, inner, base, inner, edge};
            for (int c = 0; c < 5; ++c)
            {
                RECT pixel = {cols[c], y, cols[c] + 1, y + 1};
                HBRUSH brush = ::CreateSolidBrush(colors[c]);
                ::FillRect(dc, &pixel, brush);
                ::DeleteObject(brush);
            }
            if (box.right - 2 > box.left + 2)
            {
                RECT middle = {box.left + 2, y, box.right - 2, y + 1};
                HBRUSH brush = ::CreateSolidBrush(base);
                ::FillRect(dc, &middle, brush);
                ::DeleteObject(brush);
            }
        }
    }
    else if (hot)
    {
        fillRoundRect(dc, box, 0, gPalette.navHover, CLR_INVALID);
    }

    // 图标尺寸按按钮高度分档：导航 100x78 里画 24px、居中偏上；
    // 顶栏那四枚 32x26 里只能画 14px、垂直居中。
    const bool isWindowButton = glyph >= 5;
    // 导航图标实测 27px 高、从块顶 +16 起（nav0_win.png：白色像素 y=39..65，块顶 23）
    const int size = isWindowButton ? 14 : 27;
    const int cx = (box.left + box.right) / 2;
    const int iconTop = isWindowButton ? (box.top + box.bottom) / 2 - size / 2 : box.top + 16;
    const COLORREF glyphColor = gPalette.navGlyph;

    // 小图标的线宽必须跟着缩：14px 图形上用 2px 笔，三个笔画就糊成一团。
    HPEN pen = ::CreatePen(PS_SOLID, isWindowButton ? 1 : 2, glyphColor);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));

    // 字形编号：0..4 = 五个导航项；5..8 = 顶栏右侧 用户/菜单/最小化/关闭。
    // 早先对窗口按钮传 i+5 却在这里取 %5，四个按钮就共用导航那批图形，
    // 右上角于是出现四个「Windows 徽标」。这里改成完整 switch，不取模。
    switch (glyph)
    {
    case 0: { // 四窗格 Windows 徽标（SC 的「当前系统」）：四块带透视的斜四边形
        const int left = cx - size / 2;
        const int right = cx + size / 2;
        const int top = iconTop;
        const int bottom = iconTop + size;
        const int midY = iconTop + size / 2;
        POINT panes[4][4] = {
            {{left, top + 3}, {cx - 2, top + 1}, {cx - 2, midY - 1}, {left, midY + 1}},
            {{cx + 2, top + 1}, {right, top}, {right, midY - 2}, {cx + 2, midY - 1}},
            {{left, midY + 2}, {cx - 2, midY + 1}, {cx - 2, bottom}, {left, bottom}},
            {{cx + 2, midY + 1}, {right, midY}, {right, bottom - 1}, {cx + 2, bottom}},
        };
        for (int i = 0; i < 4; ++i)
        {
            ::Polygon(dc, panes[i], 4);
        }
        break;
    }
    case 1: { // 显示器（SC 的「目标系统」）：屏内有两条斜线
        const int left = cx - size / 2;
        const int right = cx + size / 2;
        ::Rectangle(dc, left, iconTop + 2, right, iconTop + size * 3 / 4);
        const int midY = iconTop + size / 2;
        ::MoveToEx(dc, cx - 8, midY + 3, nullptr);
        ::LineTo(dc, cx - 4, midY - 4);
        ::MoveToEx(dc, cx - 1, midY + 3, nullptr);
        ::LineTo(dc, cx + 3, midY - 4);
        ::MoveToEx(dc, cx, iconTop + size * 3 / 4, nullptr);
        ::LineTo(dc, cx, iconTop + size);
        ::MoveToEx(dc, cx - 6, iconTop + size, nullptr);
        ::LineTo(dc, cx + 6, iconTop + size);
        break;
    }
    case 2: // 时钟（SC 的「计划任务」）：指针一根向右水平、一根向上
        ::Ellipse(dc, cx - size / 2, iconTop, cx + size / 2, iconTop + size);
        ::MoveToEx(dc, cx, iconTop + size / 2, nullptr);
        ::LineTo(dc, cx + size / 2 - 4, iconTop + size / 2);
        ::MoveToEx(dc, cx, iconTop + size / 2, nullptr);
        ::LineTo(dc, cx, iconTop + 4);
        break;
    case 3: { // 四宫格（SC 的「部署过程」）：四枚圆角方块，比窗格徽标更大
        const int gap = 2;
        ::RoundRect(dc, cx - size / 2, iconTop, cx - gap, iconTop + size / 2 - gap, 4, 4);
        ::RoundRect(dc, cx + gap, iconTop, cx + size / 2, iconTop + size / 2 - gap, 4, 4);
        ::RoundRect(dc, cx - size / 2, iconTop + size / 2 + gap, cx - gap, iconTop + size, 4, 4);
        ::RoundRect(dc, cx + gap, iconTop + size / 2 + gap, cx + size / 2, iconTop + size, 4, 4);
        break;
    }
    case 4: // 归档箱（SC 的「系统封装」）：梯形盖 + 箱体 + 中线
        ::Rectangle(dc, cx - size / 2, iconTop + 6, cx + size / 2, iconTop + size);
        ::MoveToEx(dc, cx - size / 2, iconTop + 6, nullptr);
        ::LineTo(dc, cx - size / 4, iconTop + 1);
        ::LineTo(dc, cx + size / 4, iconTop + 1);
        ::LineTo(dc, cx + size / 2, iconTop + 6);
        ::MoveToEx(dc, cx - size / 2, iconTop + size / 2 + 3, nullptr);
        ::LineTo(dc, cx + size / 2, iconTop + size / 2 + 3);
        ::MoveToEx(dc, cx - 3, iconTop + size / 2 + 3, nullptr);
        ::LineTo(dc, cx - 3, iconTop + size / 2 + 6);
        ::MoveToEx(dc, cx + 3, iconTop + size / 2 + 3, nullptr);
        ::LineTo(dc, cx + 3, iconTop + size / 2 + 6);
        break;
    case 5: // 顶栏：用户（头 + 肩）
        ::Ellipse(dc, cx - 4, iconTop + 1, cx + 4, iconTop + 9);
        ::MoveToEx(dc, cx - 7, iconTop + size, nullptr);
        ::LineTo(dc, cx - 6, iconTop + 10);
        ::LineTo(dc, cx + 6, iconTop + 10);
        ::LineTo(dc, cx + 7, iconTop + size);
        break;
    case 6: // 顶栏：菜单（三横线）
        for (int i = 0; i < 3; ++i)
        {
            const int y = iconTop + 3 + i * 4;
            ::MoveToEx(dc, cx - 7, y, nullptr);
            ::LineTo(dc, cx + 7, y);
        }
        break;
    case 7: // 顶栏：最小化（一条横线）
        ::MoveToEx(dc, cx - 6, iconTop + size / 2, nullptr);
        ::LineTo(dc, cx + 6, iconTop + size / 2);
        break;
    case 8: // 顶栏：关闭（叉）
        ::MoveToEx(dc, cx - 5, iconTop + 2, nullptr);
        ::LineTo(dc, cx + 5, iconTop + size - 2);
        ::MoveToEx(dc, cx + 5, iconTop + 2, nullptr);
        ::LineTo(dc, cx - 5, iconTop + size - 2);
        break;
    default:
        break;
    }
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);

    // 文字：居中在图标下方。实测字形落在块顶 +55..+67（块 y=23..100，字 y=78..90），
    // 所以文字框取 +53 起、15px 高，垂直居中后字形正好压在那一段上。
    // 顶栏右侧四枚是纯图标按钮，caption 本来就是空的，不画字。
    if (!text.empty())
    {
        RECT textBox = {box.left + 2, box.top + 53, box.right - 2, box.top + 68};
        drawText(dc, textBox, stripAccel(text), navFont(), gPalette.navGlyph, 2);
    }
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

void paintBrand(HDC dc, const RECT& area, const std::wstring& title, const std::wstring& subtitle)
{
    if (area.right <= area.left || area.bottom <= area.top)
    {
        return;
    }
    // 图形标 = 白色描边六边形 + 内部尖角/横杠（自家标识，不搬 SC 的图形）。
    // 位置取 SC 实测：32x32 在品牌区最左（x≈622..654、y≈54..87）。
    const int markSize = 32;
    const int mx = area.left;
    const int my = area.top + 4;
    {
        POINT hex[6] = {
            {mx + markSize / 2, my + 2},
            {mx + markSize - 3, my + markSize / 4 + 1},
            {mx + markSize - 3, my + markSize * 3 / 4 - 1},
            {mx + markSize / 2, my + markSize - 2},
            {mx + 3, my + markSize * 3 / 4 - 1},
            {mx + 3, my + markSize / 4 + 1},
        };
        HPEN pen = ::CreatePen(PS_SOLID, 2, RGB(0xFF, 0xFF, 0xFF));
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
        ::Polygon(dc, hex, 6);
        ::MoveToEx(dc, mx + 10, my + markSize / 2 + 1, nullptr);
        ::LineTo(dc, mx + markSize / 2, my + markSize / 2 - 7);
        ::LineTo(dc, mx + markSize - 10, my + markSize / 2 + 1);
        ::MoveToEx(dc, mx + 12, my + markSize / 2 + 7, nullptr);
        ::LineTo(dc, mx + markSize - 12, my + markSize / 2 + 7);
        ::SelectObject(dc, oldBrush);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    }

    const int textLeft = mx + markSize + 8;
    RECT titleBox = {textLeft, area.top + 1, area.right, area.top + 21};
    drawText(dc, titleBox, title, brandFont(), RGB(0xFF, 0xFF, 0xFF), 0);
    RECT subBox = {textLeft, area.top + 26, area.right, area.bottom};
    drawText(dc, subBox, subtitle, tinyFont(), RGB(0xD6, 0xE9, 0xFF), 0);
}

void paintFooterBadge(HDC dc, const RECT& box)
{
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }
    // SC 实测：14x14 @ (16,517)，蓝圆 (55,145,234) 内一枚白勾
    HBRUSH brush = ::CreateSolidBrush(RGB(55, 145, 234));
    HPEN pen = ::CreatePen(PS_SOLID, 1, RGB(55, 145, 234));
    HGDIOBJ oldBrush = ::SelectObject(dc, brush);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    ::Ellipse(dc, box.left, box.top, box.right, box.bottom);
    ::SelectObject(dc, oldPen);
    ::SelectObject(dc, oldBrush);
    ::DeleteObject(pen);
    ::DeleteObject(brush);

    HPEN white = ::CreatePen(PS_SOLID, 2, RGB(0xFF, 0xFF, 0xFF));
    oldPen = ::SelectObject(dc, white);
    const int w = box.right - box.left;
    const int h = box.bottom - box.top;
    ::MoveToEx(dc, box.left + w * 3 / 10, box.top + h / 2 - 1, nullptr);
    ::LineTo(dc, box.left + w * 45 / 100, box.top + h * 7 / 10);
    ::LineTo(dc, box.left + w * 72 / 100, box.top + h * 35 / 100);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(white);
}

namespace {
constexpr UINT_PTR kEditFrameSubclassId = 0x4F535033;

// ED 控件自带 WS_BORDER 画的是系统深灰边；SC 实测是浅蓝灰 (171,189,198)。
// 接管 WM_NCPAINT 自己描 1px 边框。
LRESULT CALLBACK editFrameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR)
{
    if (message == WM_NCPAINT)
    {
        HDC dc = ::GetWindowDC(hwnd);
        if (dc != nullptr)
        {
            RECT window = {};
            ::GetWindowRect(hwnd, &window);
            const int w = window.right - window.left;
            const int h = window.bottom - window.top;
            HPEN pen = ::CreatePen(PS_SOLID, 1, kEditFrameColor);
            HGDIOBJ oldPen = ::SelectObject(dc, pen);
            HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
            ::Rectangle(dc, 0, 0, w, h);
            ::SelectObject(dc, oldBrush);
            ::SelectObject(dc, oldPen);
            ::DeleteObject(pen);
            ::ReleaseDC(hwnd, dc);
        }
        return 0;
    }
    if (message == WM_NCDESTROY)
    {
        ::RemoveWindowSubclass(hwnd, editFrameProc, kEditFrameSubclassId);
    }
    return ::DefSubclassProc(hwnd, message, wParam, lParam);
}
} // namespace

void attachEditLook(HWND edit)
{
    if (edit == nullptr)
    {
        return;
    }
    ::SetWindowSubclass(edit, editFrameProc, kEditFrameSubclassId, 0);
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
    // 这个控件要用别的字体/上边距（SC 的「立即体检…」是 20pt 大字、
    // 且文字自框顶 +5 起；普通 9pt 标签是 +2）。nullptr = 用 uiFont()。
    HFONT font = nullptr;
    int topInset = 2;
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

namespace {

// 控件左上角在**整窗客户区**里的 y。分组框要知道自己压在过渡带的哪一行，
// 才能把标题右侧那条细线淡出到正确的背景色上。
int windowYOfControl(HWND hwnd)
{
    RECT rect = {};
    ::GetWindowRect(hwnd, &rect);
    const HWND root = ::GetAncestor(hwnd, GA_ROOT);
    POINT point = {rect.left, rect.top};
    if (root != nullptr)
    {
        ::ScreenToClient(root, &point);
    }
    return point.y;
}

} // namespace

void paintByRole(HDC dc, HWND hwnd, const PaintState& state)
{
    RECT box = {};
    ::GetClientRect(hwnd, &box);
    if (box.right <= box.left || box.bottom <= box.top)
    {
        return;
    }

    // 控件底色：导航项坐在顶栏的蓝底上，其余控件坐在页面上。
    // 不铺的话自绘控件外面会露出父窗口没刷干净的一块（白块或蓝块）。
    // 注意页面最上面 23 行是那条淡蓝过渡带（见 pageBackgroundAt），
    // 直接刷白会在分组框标题那一条上戳出一排白块。
    if (state.role == PaintRole::NavButton)
    {
        HBRUSH background = ::CreateSolidBrush(gPalette.topBand);
        ::FillRect(dc, &box, background);
        ::DeleteObject(background);
    }
    else if (state.role != PaintRole::GroupBox)
    {
        // 分组框整块矩形盖住组里的所有控件（兄弟窗口之间互不裁剪），铺底色会把
        // 已经画好的子控件刷白：Win7 真屏上下拉框（ComboBox）首屏整只是空白的
        // 就是这个原因（RedrawWindow 下拉框才「冒出来」）。分组框只画标题和分隔线，
        // 底色由面板自己铺，本就不需要再填。
        fillPageBackground(dc, box, windowYOf(hwnd));
    }

    const std::wstring text = windowTextOf(hwnd);
    const bool hot = state.hot;
    const bool enabled = ::IsWindowEnabled(hwnd) != 0;

    switch (state.role)
    {
    case PaintRole::Label:
        paintLabel(
            dc,
            box,
            text,
            state.param,
            enabled ? gPalette.text : RGB(0xD1, 0xD1, 0xD1),
            state.font,
            state.topInset
        );
        break;
    case PaintRole::GroupBox:
        paintGroupBox(dc, box, text, pageBackgroundAt(windowYOf(hwnd) + 6));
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
        paintButton(dc, box, text, pressed, focused, state.role == PaintRole::PrimaryButton, state.param);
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
        paintCheck(dc, box, text, checked, enabled);
        break;
    }
    case PaintRole::Radio: {
        const bool checked = ::SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
        paintRadio(dc, box, text, checked, enabled);
        break;
    }
    case PaintRole::Separator:
        drawLine(dc, box.left, box.top, box.left, box.bottom - 1, gPalette.separator);
        break;
    case PaintRole::NavButton:
        paintNavItem(dc, box, text, state.param, state.navActive, hot);
        break;
    case PaintRole::Status:
        // SC 的页脚版本行/版权行与正文同色 (89,89,89)，不是更浅的次要色。
        paintLabel(dc, box, text, 0, gPalette.text, nullptr, 2);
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

void setLabelStyle(HWND control, HFONT font, int topInset)
{
    if (control == nullptr)
    {
        return;
    }
    DWORD_PTR data = 0;
    if (!::GetWindowSubclass(control, paintProc, kPaintSubclassId, &data) || data == 0)
    {
        return;
    }
    auto* state = reinterpret_cast<PaintState*>(data);
    state->font = font;
    state->topInset = topInset;
    ::InvalidateRect(control, nullptr, TRUE);
}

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
