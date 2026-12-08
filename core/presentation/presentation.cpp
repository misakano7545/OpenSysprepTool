#include "core/presentation.hpp"

#include "core/presentation_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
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

// ---- SC 部署页的默认渐变底（对标 ScDeployBG） ----
//
// 做法：不猜「径向渐变」的公式，直接**在真机帧上量一张 9×9 的格点表**，
// 中间用双线性插值。这样无论 SC 那层是径向、椭圆还是叠加了第二层光，
// 都能被数据本身覆盖 —— 我按径向模型拟合过一版，底部行偏暗 10~20，格点表不会。
//
// 数据来源：work/probe_cb5/dep_10.png（1718×918 的模块3 部署帧）。取样时把
// 「非背景」像素（红通道 ≥ 40 或蓝通道 < 40，即白字与进度条）剔掉，
// 命中污染点时向四周最多搜 24px 取第一个干净像素。
namespace {

// 行 = y 的 0,1/8..1；列 = x 的 0,1/8..1
constexpr COLORREF kDeployLattice[9][9] = {
    {RGB(1, 29, 53),
     RGB(2, 39, 68),
     RGB(1, 46, 77),
     RGB(1, 49, 85),
     RGB(2, 57, 96),
     RGB(1, 54, 88),
     RGB(1, 46, 77),
     RGB(1, 47, 73),
     RGB(2, 49, 75)},
    {RGB(1, 39, 76),
     RGB(2, 51, 91),
     RGB(3, 67, 113),
     RGB(1, 72, 126),
     RGB(1, 86, 141),
     RGB(2, 85, 135),
     RGB(2, 71, 113),
     RGB(2, 58, 95),
     RGB(1, 49, 85)},
    {RGB(2, 56, 100),
     RGB(1, 69, 118),
     RGB(5, 89, 151),
     RGB(4, 111, 181),
     RGB(6, 122, 195),
     RGB(3, 118, 183),
     RGB(2, 84, 142),
     RGB(1, 67, 115),
     RGB(1, 60, 104)},
    {RGB(1, 63, 110),
     RGB(2, 85, 137),
     RGB(1, 98, 166),
     RGB(13, 147, 220),
     RGB(14, 161, 238),
     RGB(11, 143, 217),
     RGB(12, 107, 175),
     RGB(3, 72, 127),
     RGB(2, 60, 106)},
    {RGB(1, 63, 110),
     RGB(1, 82, 135),
     RGB(3, 108, 176),
     RGB(4, 140, 226),
     RGB(11, 163, 249),
     RGB(17, 153, 231),
     RGB(14, 115, 183),
     RGB(3, 68, 124),
     RGB(1, 55, 102)},
    {RGB(1, 62, 107),
     RGB(1, 70, 125),
     RGB(1, 92, 162),
     RGB(1, 130, 214),
     RGB(12, 152, 239),
     RGB(8, 130, 213),
     RGB(2, 89, 158),
     RGB(2, 63, 118),
     RGB(2, 56, 103)},
    {RGB(1, 58, 103),
     RGB(2, 64, 115),
     RGB(0, 80, 143),
     RGB(1, 107, 181),
     RGB(8, 125, 202),
     RGB(1, 101, 177),
     RGB(2, 78, 140),
     RGB(2, 59, 112),
     RGB(1, 53, 101)},
    {RGB(0, 52, 99),
     RGB(2, 60, 108),
     RGB(1, 70, 125),
     RGB(1, 81, 144),
     RGB(2, 87, 154),
     RGB(1, 79, 143),
     RGB(2, 65, 119),
     RGB(2, 56, 103),
     RGB(0, 50, 97)},
    {RGB(2, 50, 96),
     RGB(2, 56, 103),
     RGB(0, 62, 111),
     RGB(1, 68, 123),
     RGB(0, 69, 126),
     RGB(2, 64, 121),
     RGB(1, 59, 109),
     RGB(1, 51, 100),
     RGB(2, 50, 96)},
};

// 缓存上一张渐变：页面每帧都要这一层，逐像素算 1.5M 次会拖慢绘制。
// shortcut: 只缓存最后一种尺寸，改分辨率会重建一次。
struct GradientCache
{
    int width = 0;
    int height = 0;
    HBITMAP bitmap = nullptr;
};

GradientCache& gradientCache()
{
    static GradientCache cache;
    return cache;
}

int lerpChannel(int a, int b, int percent)
{
    return a + (b - a) * percent / 100;
}

} // namespace

void paintDeployGradient(HDC dc, int width, int height)
{
    if (width <= 0 || height <= 0)
    {
        return;
    }
    GradientCache& cache = gradientCache();
    if (cache.bitmap == nullptr || cache.width != width || cache.height != height)
    {
        if (cache.bitmap != nullptr)
        {
            ::DeleteObject(cache.bitmap);
        }
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height; // 自上而下
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC screen = ::GetDC(nullptr);
        cache.bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        ::ReleaseDC(nullptr, screen);
        cache.width = width;
        cache.height = height;
        if (cache.bitmap == nullptr || bits == nullptr)
        {
            cache.bitmap = nullptr;
            return;
        }

        auto* pixels = static_cast<std::uint8_t*>(bits);
        for (int y = 0; y < height; ++y)
        {
            // 格点：9 行等分，行号向下取整，余量按百分之插
            const int gy = y * 8 * 100 / std::max(1, height - 1);
            const int row = std::min(7, gy / 100);
            const int fy = gy - row * 100;
            std::uint8_t* line = pixels + static_cast<std::size_t>(y) * width * 4;
            for (int x = 0; x < width; ++x)
            {
                const int gx = x * 8 * 100 / std::max(1, width - 1);
                const int col = std::min(7, gx / 100);
                const int fx = gx - col * 100;

                const COLORREF a = kDeployLattice[row][col];
                const COLORREF b = kDeployLattice[row][col + 1];
                const COLORREF c = kDeployLattice[row + 1][col];
                const COLORREF d = kDeployLattice[row + 1][col + 1];
                const int topR = lerpChannel(GetRValue(a), GetRValue(b), fx);
                const int topG = lerpChannel(GetGValue(a), GetGValue(b), fx);
                const int topB = lerpChannel(GetBValue(a), GetBValue(b), fx);
                const int bottomR = lerpChannel(GetRValue(c), GetRValue(d), fx);
                const int bottomG = lerpChannel(GetGValue(c), GetGValue(d), fx);
                const int bottomB = lerpChannel(GetBValue(c), GetBValue(d), fx);

                std::uint8_t* px = line + static_cast<std::size_t>(x) * 4;
                px[0] = static_cast<std::uint8_t>(lerpChannel(topB, bottomB, fy));
                px[1] = static_cast<std::uint8_t>(lerpChannel(topG, bottomG, fy));
                px[2] = static_cast<std::uint8_t>(lerpChannel(topR, bottomR, fy));
                px[3] = 255;
            }
        }
    }

    HDC memory = ::CreateCompatibleDC(dc);
    HGDIOBJ previous = ::SelectObject(memory, cache.bitmap);
    ::BitBlt(dc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
    ::SelectObject(memory, previous);
    ::DeleteDC(memory);
}

void blendRectColor(HDC dc, const RECT& rect, COLORREF color, int alphaPercent)
{
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0)
    {
        return;
    }
    const int alpha = std::max(0, std::min(100, alphaPercent));

    // 走 DIB 而不是 GetPixel/SetPixel：一条满宽底栏有 4 万像素，
    // 逐个 GetPixel 慢到肉眼可见。
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr || bits == nullptr)
    {
        fillRectColor(dc, rect, color);
        return;
    }
    HDC memory = ::CreateCompatibleDC(dc);
    HGDIOBJ previous = ::SelectObject(memory, bitmap);
    ::BitBlt(memory, 0, 0, width, height, dc, rect.left, rect.top, SRCCOPY);

    auto* pixels = static_cast<std::uint8_t*>(bits);
    const int cr = GetRValue(color);
    const int cg = GetGValue(color);
    const int cb = GetBValue(color);
    for (int y = 0; y < height; ++y)
    {
        std::uint8_t* line = pixels + static_cast<std::size_t>(y) * width * 4;
        for (int x = 0; x < width; ++x)
        {
            std::uint8_t* px = line + static_cast<std::size_t>(x) * 4;
            px[0] = static_cast<std::uint8_t>((px[0] * (100 - alpha) + cb * alpha) / 100);
            px[1] = static_cast<std::uint8_t>((px[1] * (100 - alpha) + cg * alpha) / 100);
            px[2] = static_cast<std::uint8_t>((px[2] * (100 - alpha) + cr * alpha) / 100);
            px[3] = 255;
        }
    }
    ::BitBlt(dc, rect.left, rect.top, width, height, memory, 0, 0, SRCCOPY);
    ::SelectObject(memory, previous);
    ::DeleteDC(memory);
    ::DeleteObject(bitmap);
}

void blendCircleColor(HDC dc, int centerX, int centerY, int radius, COLORREF color, int alphaPercent)
{
    if (radius <= 0)
    {
        return;
    }
    const int alpha = std::max(0, std::min(100, alphaPercent));
    const RECT box = {centerX - radius, centerY - radius, centerX + radius + 1, centerY + radius + 1};
    // 圆只有 28px 见方，逐点 GetPixel/SetPixel 的量级可以接受
    for (int y = box.top; y < box.bottom; ++y)
    {
        for (int x = box.left; x < box.right; ++x)
        {
            const int dx = x - centerX;
            const int dy = y - centerY;
            if (dx * dx + dy * dy > radius * radius)
            {
                continue;
            }
            const COLORREF pixel = ::GetPixel(dc, x, y);
            if (pixel == CLR_INVALID)
            {
                continue;
            }
            const int r = (GetRValue(pixel) * (100 - alpha) + GetRValue(color) * alpha) / 100;
            const int g = (GetGValue(pixel) * (100 - alpha) + GetGValue(color) * alpha) / 100;
            const int b = (GetBValue(pixel) * (100 - alpha) + GetBValue(color) * alpha) / 100;
            ::SetPixel(dc, x, y, RGB(r, g, b));
        }
    }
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
