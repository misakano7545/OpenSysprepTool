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
