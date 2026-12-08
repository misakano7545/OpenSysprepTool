#include "core/presentation.hpp"

#include "core/presentation_internal.hpp"

#include <algorithm>
#include <cstdio>

namespace osp::deploy {
namespace {

const std::vector<ModuleInfo> kModules = {
    {"grid", "四格进度部署模块"},
    {"trueTrans", "Aero 风格部署模块"},
    {"colorBar", "多彩进度条部署模块"},
    {"image", "图片控件部署模块"},
};

} // namespace

// Pictype1_* / Pictype2_* 的配色 → 主色。
// SC 这两组是**位图**（四格图片 5 色、流星进度 5 色）；我们画的是矢量色块，
// 所以这里取的是那一组的代表色 —— 选「蓝」得到蓝色进度条，选「橙」得到橙色。
// 文案逐字取自 SC 语言文件（LANGS_SCCHS.bin）。
bool picTypeColor(const std::string& picType, COLORREF& color)
{
    static const struct
    {
        const char* id;
        COLORREF color;
    } kPalette[] = {
        {"Pictype1_Default", RGB(176, 182, 192)}, // 四格图片[灰]
        {"Pictype1_blue", RGB(58, 150, 240)},
        {"Pictype1_Red", RGB(228, 76, 72)},
        {"Pictype1_green", RGB(84, 196, 128)},
        {"Pictype1_Orange", RGB(250, 152, 56)},
        {"Pictype2_blue", RGB(70, 150, 255)}, // 流星进度[蓝]
        {"Pictype2_Orange", RGB(255, 150, 48)},
        {"Pictype2_green", RGB(96, 210, 120)},
        {"Pictype2_Red", RGB(255, 88, 72)},
        {"Pictype2_purple", RGB(168, 112, 255)},
    };
    for (const auto& entry : kPalette)
    {
        if (picType == entry.id)
        {
            color = entry.color;
            return true;
        }
    }
    return false;
}

ModuleColor resolveColors(const Scene& scene, ModuleColor defaults)
{
    ModuleColor out = defaults;
    if (scene.hasBarColor)
    {
        out.track = scene.barColor;
    }
    if (scene.hasBarHotColor)
    {
        out.fill = scene.barHotColor;
    }
    return out;
}

COLORREF resolveHotColor(const Scene& scene, COLORREF fallback)
{
    return scene.hasFontHotColor ? scene.fontHotColor : fallback;
}

// ---------------------------------------------------------------- 模块接口默认实现

DWORD PresentationModule::windowExStyle() const
{
    return WS_EX_TOPMOST;
}

bool PresentationModule::usesGlassFrame() const
{
    return false;
}

bool PresentationModule::wantsFramedWindow() const
{
    return false;
}

RECT PresentationModule::windowRect(int screenWidth, int screenHeight) const
{
    // 默认就是「铺满整屏」：模块1/3/4 都是全屏部署页（SC 实测如此）
    return RECT{0, 0, screenWidth, screenHeight};
}

void PresentationModule::onWindowCreated(HWND hwnd) const
{
    if (!usesGlassFrame() || hwnd == nullptr)
    {
        return;
    }

    // DWM 玻璃：把客户区扩展到整个窗口，让 Aero 合成在客户区里透出桌面模糊。
    // dwmapi 不是所有会话都可用（服务会话里没有合成器），取不到就静默退回不透明背景。
    HMODULE dwm = ::LoadLibraryW(L"dwmapi.dll");
    if (dwm == nullptr)
    {
        return;
    }
    // MARGINS 就是四个 int；不引 dwmapi.h 也就不用它的导入库
    struct FrameMargins
    {
        int left;
        int right;
        int top;
        int bottom;
    };
    using ExtendFrameFn = HRESULT(WINAPI*)(HWND, const FrameMargins*);
    const auto extend = reinterpret_cast<ExtendFrameFn>(
        reinterpret_cast<void*>(::GetProcAddress(dwm, "DwmExtendFrameIntoClientArea"))
    );
    if (extend != nullptr)
    {
        const FrameMargins margins = {-1, -1, -1, -1};
        (void)extend(hwnd, &margins);
    }

    // 有边框的小窗（TrueTrans）另外要「背后模糊」：客户区没画到的像素透出桌面。
    // DwmEnableBlurBehindWindow 在老 SDK 里要自己拼结构，这里同样走 GetProcAddress。
    if (wantsFramedWindow())
    {
        struct BlurBehind
        {
            unsigned long flags;
            int enable;
            void* region;
            int transitionOnMaximized;
        };
        using BlurFn = HRESULT(WINAPI*)(HWND, const BlurBehind*);
        const auto blur = reinterpret_cast<BlurFn>(
            reinterpret_cast<void*>(::GetProcAddress(dwm, "DwmEnableBlurBehindWindow"))
        );
        if (blur != nullptr)
        {
            BlurBehind data = {};
            data.flags = 0x00000001; // DWM_BB_ENABLE
            data.enable = 1;
            data.region = nullptr;
            (void)blur(hwnd, &data);
        }
    }
    ::FreeLibrary(dwm);
}

// ---------------------------------------------------------------- 工厂

PresentationModule* createPresentationModule(const std::string& id)
{
    if (id == "trueTrans")
    {
        return createTrueTransModule();
    }
    if (id == "colorBar")
    {
        return createColorBarModule();
    }
    if (id == "image")
    {
        return createImageModule();
    }
    // grid 是默认：SC 的「四格进度」也是它自己的默认模块
    return createGridModule();
}

const std::vector<ModuleInfo>& presentationModules()
{
    return kModules;
}

// ---------------------------------------------------------------- 绘制原语

void fillRectColor(HDC dc, const RECT& rect, COLORREF color)
{
    HBRUSH brush = ::CreateSolidBrush(color);
    if (brush == nullptr)
    {
        return;
    }
    ::FillRect(dc, &rect, brush);
    ::DeleteObject(brush);
}

void drawTextLeft(HDC dc, int x, int y, const std::wstring& text, COLORREF color, HFONT font)
{
    if (text.empty() || font == nullptr)
    {
        return;
    }
    HGDIOBJ previous = ::SelectObject(dc, font);
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, color);
    ::TextOutW(dc, x, y, text.c_str(), static_cast<int>(text.size()));
    ::SelectObject(dc, previous);
}

void drawTextAligned(
    HDC dc, const RECT& area, const std::wstring& text, COLORREF color, HFONT font, UINT flags
)
{
    if (font == nullptr)
    {
        return;
    }
    HGDIOBJ previous = ::SelectObject(dc, font);
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, color);
    RECT copy = area;
    ::DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &copy, flags);
    ::SelectObject(dc, previous);
}

// 真·渐变遮罩：GDI 的 FillRect 没有 alpha，只会把图整片盖成实色。
// 做法是造一张 1×span 的 32 位 DIB，逐行写 alpha，再用 AlphaBlend 铺上去。
// msimg32 从 Win2000 就在，Win7 上稳。
void paintScrim(HDC dc, int width, int height, int topPercent, COLORREF base)
{
    if (dc == nullptr || width <= 0 || height <= 0)
    {
        return;
    }
    const int top = height * std::max(0, std::min(100, topPercent)) / 100;
    const int span = height - top;
    if (span <= 0)
    {
        return;
    }

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = 1;
    info.bmiHeader.biHeight = -span; // 自上而下
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memory = ::CreateCompatibleDC(dc);
    if (memory == nullptr)
    {
        return;
    }
    HBITMAP strip = ::CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (strip == nullptr || bits == nullptr)
    {
        ::DeleteDC(memory);
        return;
    }

    auto* pixels = static_cast<std::uint8_t*>(bits);
    for (int y = 0; y < span; ++y)
    {
        // 顶端几乎全透明，底端接近不透明；先缓后陡，文字区够黑、上沿不突兀
        const int depth = y * 100 / span;
        const int alpha = depth * depth / 100 * 255 / 100;
        std::uint8_t* pixel = pixels + static_cast<std::size_t>(y) * 4;
        pixel[0] = static_cast<std::uint8_t>(GetBValue(base));
        pixel[1] = static_cast<std::uint8_t>(GetGValue(base));
        pixel[2] = static_cast<std::uint8_t>(GetRValue(base));
        pixel[3] = static_cast<std::uint8_t>(alpha > 235 ? 235 : alpha);
    }

    HGDIOBJ previous = ::SelectObject(memory, strip);
    BLENDFUNCTION blend = {};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    // 1px 的条横向拉伸到整幅宽：AlphaBlend 支持源位图拉伸
    ::AlphaBlend(dc, 0, top, width, span, memory, 0, 0, 1, span, blend);

    ::SelectObject(memory, previous);
    ::DeleteObject(strip);
    ::DeleteDC(memory);
}

void fillRoundedRect(HDC dc, const RECT& rect, int radius, COLORREF color)
{
    const int half = static_cast<int>((rect.bottom - rect.top) / 2);
    const int r = std::max(0, std::min(radius, half));
    if (r == 0)
    {
        fillRectColor(dc, rect, color);
        return;
    }
    // CreateRoundRectRgn 的宽高要 +1，否则右/下边界少一像素（GDI 的区间是左闭右开）
    HRGN region = ::CreateRoundRectRgn(rect.left, rect.top, rect.right + 1, rect.bottom + 1, r * 2, r * 2);
    if (region == nullptr)
    {
        fillRectColor(dc, rect, color);
        return;
    }
    HBRUSH brush = ::CreateSolidBrush(color);
    ::FillRgn(dc, region, brush);
    ::DeleteObject(brush);
    ::DeleteObject(region);
}

void drawStretchedBitmap(HDC dc, const RECT& rect, HBITMAP bitmap)
{
    if (bitmap == nullptr)
    {
        return;
    }
    BITMAP info = {};
    if (::GetObjectW(bitmap, sizeof(info), &info) == 0)
    {
        return;
    }
    const int saved = ::SaveDC(dc);
    ::SetStretchBltMode(dc, HALFTONE);
    ::SetBrushOrgEx(dc, 0, 0, nullptr);
    HDC memory = ::CreateCompatibleDC(dc);
    if (memory != nullptr)
    {
        HGDIOBJ previous = ::SelectObject(memory, bitmap);
        ::StretchBlt(
            dc,
            rect.left,
            rect.top,
            rect.right - rect.left,
            rect.bottom - rect.top,
            memory,
            0,
            0,
            info.bmWidth,
            info.bmHeight,
            SRCCOPY
        );
        ::SelectObject(memory, previous);
        ::DeleteDC(memory);
    }
    ::RestoreDC(dc, saved);
}

COLORREF blendColor(COLORREF from, COLORREF to, int percent)
{
    const int p = std::max(0, std::min(100, percent));
    const auto mix = [p](int a, int b) -> int {
        return a + (b - a) * p / 100;
    };
    return RGB(
        mix(GetRValue(from), GetRValue(to)),
        mix(GetGValue(from), GetGValue(to)),
        mix(GetBValue(from), GetBValue(to))
    );
}

HFONT makeFont(HDC dc, int pointSize, int weight, const wchar_t* face)
{
    return ::CreateFontW(
        -::MulDiv(pointSize, ::GetDeviceCaps(dc, LOGPIXELSY), 72),
        0,
        0,
        0,
        weight,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH,
        face
    );
}

std::wstring toWideText(const std::string& text)
{
    if (text.empty())
    {
        return std::wstring();
    }
    const int size =
        ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

bool parseHexColor(const std::string& text, COLORREF& color)
{
    if (text.size() != 7 || text.front() != '#')
    {
        return false;
    }
    const auto hex = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
        {
            return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f')
        {
            return ch - 'a' + 10;
        }
        if (ch >= 'A' && ch <= 'F')
        {
            return ch - 'A' + 10;
        }
        return -1;
    };
    int values[6] = {};
    for (int i = 0; i < 6; ++i)
    {
        values[i] = hex(text[static_cast<std::size_t>(i) + 1]);
        if (values[i] < 0)
        {
            return false;
        }
    }
    color = RGB(values[0] * 16 + values[1], values[2] * 16 + values[3], values[4] * 16 + values[5]);
    return true;
}

std::string composeTimeLine(
    bool installTimer,
    bool elapsed,
    bool systemTime,
    const std::string& elapsedText,
    const std::string& clockText
)
{
    // SC 真机部署帧（模块3）实测的那一行是：
    //   系统时间:2026/12/8 18:54:12  已用时间:00:51
    // 顺序是系统时间在前、已用时间在后，标签后面跟冒号，两段之间两个空格。
    std::vector<std::string> parts;
    // 计时与已用时间共用同一个计数器。两个都开时只留带标签的那条，
    // 否则屏幕上会出现 "00:42  已用时间:00:42" 这种同一件事印两遍。
    if (systemTime && !clockText.empty())
    {
        parts.push_back("系统时间:" + clockText);
    }
    if (elapsed && !elapsedText.empty())
    {
        parts.push_back("已用时间:" + elapsedText);
    }
    if (installTimer && !elapsed && !elapsedText.empty())
    {
        parts.push_back(elapsedText);
    }
    std::string out;
    for (const std::string& part : parts)
    {
        if (!out.empty())
        {
            out += "  ";
        }
        out += part;
    }
    return out;
}

std::string composeHotkeyHint(const std::vector<std::string>& keys, const std::vector<std::string>& tips)
{
    std::string out;
    const std::size_t count = keys.size() < tips.size() ? keys.size() : tips.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        if (keys[i].empty())
        {
            continue;
        }
        if (!out.empty())
        {
            out += " ";
        }
        // SC 的提示文字本身就是「F1:任务管理器」这种整条文案（模块自己只 join，
        // 不再拼按键名）—— 再补一次 key 会变成「F1:F1任务管理器」。
        // 只有文案为空时才用按键名兜底，免得那一槽在屏幕上消失。
        out += tips[i].empty() ? keys[i] : tips[i];
    }
    return out;
}

int vkFromKeyName(const std::string& key)
{
    // SC 的 Cb_Hotkey*key 只有 F1..F12（DFM 的 Items.Strings 就是这 12 项）
    if (key.size() < 2 || key.size() > 3)
    {
        return 0;
    }
    if (key[0] != 'F' && key[0] != 'f')
    {
        return 0;
    }
    int number = 0;
    for (std::size_t i = 1; i < key.size(); ++i)
    {
        if (key[i] < '0' || key[i] > '9')
        {
            return 0;
        }
        number = number * 10 + (key[i] - '0');
    }
    if (number < 1 || number > 12)
    {
        return 0;
    }
    return VK_F1 + (number - 1);
}

} // namespace osp::deploy
