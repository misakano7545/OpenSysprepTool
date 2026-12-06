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

// ---------------------------------------------------------------- 模块接口默认实现

DWORD PresentationModule::windowExStyle() const
{
    return WS_EX_TOPMOST;
}

bool PresentationModule::usesGlassFrame() const
{
    return false;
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

} // namespace osp::deploy
