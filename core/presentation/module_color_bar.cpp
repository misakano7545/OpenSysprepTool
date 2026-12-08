// 多彩进度条部署模块 —— 对标 SC 的 ScColourPb.exe（语言文件里的
// Items_Line31/32：「多彩进度条部署模块 / 一款彩色酷炫进度条显示的安装界面」）
//
// 这一格的样子是在虚拟机里真跑一遍 SC 才拿到的（docs/SC行为对照.md §11.36）：
//   · 一条**满宽细条**贴在屏幕底部，13px 高（1718×918 下），上下各 1px 描边；
//   · 填充是横向彩虹：红紫 RGB(254,0,88) → 绿 RGB(10,246,138)，
//     而且**整条彩虹压在已填的那一段里**（43.9%/46.9%/70.9%/72.9% 四个进度帧的
//     色序完全一致，说明不是「只露出前面一截」）；
//   · 轨道是一整段灰 RGB(93,93,93)，描边 RGB(91,91,91)；
//   · 条内部有立体感：第 2 行是「降到 S≈0.77 的提亮行」，下半 5 行按 0.767→0.965 压暗；
//   · 中央一行「准备就绪」白字（与模块1 同一位置：顶 84.2%）；
//   · 条**下方**还有两行右对齐小字：快捷键提示（9455）与时间（9771）。
//
// 旧实现是照名字猜的：深色底 + 居中粗条 + 「总进度 x%」+ 标题 + 阶段行 + 统计行，
// 真机上这些全都没有。这里按实测重写，一个像素都不自己发明。

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <windows.h>

#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

// 全部几何按万分比存：换分辨率只变形不跑位（实测值只在 1718×918 下是像素）
constexpr int kBarTopPer10000 = 9227;      // 847/918
constexpr int kBarHeightPer10000 = 142;    // 13/918
constexpr int kCenterTopPer10000 = 8420;   // 773/918
constexpr int kCenterHeightPer10000 = 294; // 27/918
constexpr int kHotkeyTopPer10000 = 9455;   // 868/918
constexpr int kTimeTopPer10000 = 9771;     // 897/918
constexpr int kLineHeightPer10000 = 131;   // 12/918
constexpr int kRightMarginPer10000 = 23;   // 4/1718
// 字号：中央字 ink 27px → 33pt，行内小字 ink 12px → 14pt（与模块1 同一套换算）
constexpr int kCenterPtPer1000 = 33;
constexpr int kLinePtPer1000 = 14;

// 实测的两端色
constexpr BYTE kBorderGray = 91;
constexpr BYTE kTrackGray = 93;

struct RampStop
{
    int pos; // 千分比 0..1000
    BYTE r;
    BYTE g;
    BYTE b;
};

// 沿条采样的彩虹（dep_10 实测 17 个点，见 docs/sc_specs/colorBar.json）
constexpr RampStop kRamp[] = {
    {0, 254, 0, 88},
    {63, 254, 28, 72},
    {125, 254, 48, 61},
    {188, 254, 74, 45},
    {250, 254, 102, 30},
    {313, 254, 125, 18},
    {375, 254, 150, 7},
    {438, 254, 173, 0},
    {500, 254, 189, 0},
    {563, 237, 202, 6},
    {625, 210, 213, 19},
    {688, 183, 221, 34},
    {750, 148, 228, 54},
    {813, 112, 233, 77},
    {875, 82, 237, 95},
    {938, 49, 241, 115},
    {1000, 10, 246, 138},
};

COLORREF rampColor(int permille)
{
    const int t = std::max(0, std::min(1000, permille));
    const int count = static_cast<int>(std::size(kRamp));
    for (int i = 1; i < count; ++i)
    {
        if (t <= kRamp[i].pos)
        {
            const RampStop& from = kRamp[i - 1];
            const RampStop& to = kRamp[i];
            const int span = to.pos - from.pos;
            const int local = span <= 0 ? 0 : (t - from.pos) * 100 / span;
            const int r = from.r + (to.r - from.r) * local / 100;
            const int g = from.g + (to.g - from.g) * local / 100;
            const int b = from.b + (to.b - from.b) * local / 100;
            return RGB(r, g, b);
        }
    }
    return RGB(kRamp[count - 1].r, kRamp[count - 1].g, kRamp[count - 1].b);
}

// 竖向装饰：实测 13 行里第 2 行「饱和度降到 0.77」（等价于把每个通道向行内最大值靠拢），
// 下半 5 行按 0.767→0.965 压暗。h 变化时按比例摊到内层行上。
BYTE desaturate(BYTE value, BYTE peak, int amountPercent)
{
    return static_cast<BYTE>(value + (peak - value) * amountPercent / 100);
}

COLORREF decorateRow(COLORREF base, int row, int height)
{
    if (height <= 2)
    {
        return base;
    }
    if (row == 0 || row == height - 1)
    {
        return RGB(kBorderGray, kBorderGray, kBorderGray);
    }
    const int inner = height - 2;
    const int index = row - 1; // 0..inner-1
    const BYTE r = GetRValue(base);
    const BYTE g = GetGValue(base);
    const BYTE b = GetBValue(base);
    const BYTE peak = std::max({r, g, b});

    if (index == 0)
    {
        // 顶部提亮：S 从 1.0 降到 0.77
        return RGB(desaturate(r, peak, 23), desaturate(g, peak, 23), desaturate(b, peak, 23));
    }
    const int half = inner / 2;
    if (index <= half)
    {
        return base;
    }
    // 下半渐暗：0.767 → 0.965
    const int span = inner - half;
    const int local = span <= 1 ? 100 : (index - half - 1) * 100 / (span - 1);
    const int factor = 767 + (965 - 767) * local / 100;
    return RGB(
        static_cast<BYTE>(r * factor / 1000),
        static_cast<BYTE>(g * factor / 1000),
        static_cast<BYTE>(b * factor / 1000)
    );
}

class ColorBarModule final : public PresentationModule
{
public:
    const char* id() const override
    {
        return "colorBar";
    }

    const char* label() const override
    {
        return "多彩进度条部署模块";
    }

    Layout layout(int width, int height) const override
    {
        Layout out;
        const int barTop = height * kBarTopPer10000 / 10000;
        const int barHeight = std::max(3, height * kBarHeightPer10000 / 10000);
        out.progress = {0, barTop, width, barTop + barHeight};
        out.title = {
            0,
            height * kCenterTopPer10000 / 10000,
            width,
            height * kCenterTopPer10000 / 10000 + height * kCenterHeightPer10000 / 10000,
        };
        const int right = width - std::max(2, width * kRightMarginPer10000 / 10000);
        out.caption = {
            right / 2,
            height * kHotkeyTopPer10000 / 10000,
            right,
            height * kHotkeyTopPer10000 / 10000 + height * kLineHeightPer10000 / 10000,
        };
        out.detail = {
            right / 2,
            height * kTimeTopPer10000 / 10000,
            right,
            height * kTimeTopPer10000 / 10000 + height * kLineHeightPer10000 / 10000,
        };
        out.stats = {0, 0, 0, 0};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        // 这一格自己**不铺任何底色**：底层渐变是 ScDeployBG 画的，
        // 没配背景图时由页面给，模块只画条和字（与模块1 同一个结论）。
        (void)background;
        paintBar(dc, scene);
        paintCenterText(dc, scene);
        paintLines(dc, scene);
    }

private:
    static void paintBar(HDC dc, const Scene& scene)
    {
        const Layout rects = ColorBarModule().layout(scene.width, scene.height);
        const int width = rects.progress.right - rects.progress.left;
        const int height = rects.progress.bottom - rects.progress.top;
        if (width <= 0 || height <= 0)
        {
            return;
        }
        const int filled = width * std::max(0, std::min(100, scene.percent)) / 100;

        // 自定义样式（SC 的 Pbtype2）：用户给的两张图，底图铺满整条、
        // 进度图按百分比裁切 —— 图不随进度压扁，而是「往前长」。
        if (scene.barStyle == 2 && scene.barBackground != nullptr)
        {
            scene.barBackground->paint(dc, rects.progress);
            if (scene.barFill != nullptr && filled > 0)
            {
                const int saved = ::SaveDC(dc);
                ::IntersectClipRect(
                    dc,
                    rects.progress.left,
                    rects.progress.top,
                    rects.progress.left + filled,
                    rects.progress.bottom
                );
                scene.barFill->paint(dc, rects.progress);
                ::RestoreDC(dc, saved);
            }
            return;
        }
        // 圆角样式（SC 的 Pbtype1）：用圆角裁剪区，条以外的像素保持页面原样，
        // 不是拿底色去「补角」—— 补角会在背景图上留下四个方块。
        const bool rounded = scene.barStyle == 1;
        const int savedDc = rounded ? ::SaveDC(dc) : 0;
        if (rounded)
        {
            HRGN clip = ::CreateRoundRectRgn(
                rects.progress.left,
                rects.progress.top,
                rects.progress.right + 1,
                rects.progress.bottom + 1,
                height,
                height
            );
            ::SelectClipRgn(dc, clip);
            ::DeleteObject(clip);
        }

        // 用 DIB 逐像素填：横向是彩虹（压在已填段里），竖向是每行一份装饰。
        // 直接 fillRectColor 画 22k 个小矩形太慢，SetPixel 也一样。
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height; // 负数 = 自上而下，行号与屏幕一致
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP bitmap = ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap == nullptr || bits == nullptr)
        {
            // 极端情况下退回纯色填充：宁可有条，也不留黑洞
            fillRectColor(dc, rects.progress, resolveColors(scene, colorBarColors()).track);
            return;
        }
        HDC memory = ::CreateCompatibleDC(dc);
        HGDIOBJ previous = ::SelectObject(memory, bitmap);

        auto* pixels = static_cast<std::uint8_t*>(bits);
        for (int y = 0; y < height; ++y)
        {
            std::uint8_t* line = pixels + static_cast<std::size_t>(y) * width * 4;
            for (int x = 0; x < width; ++x)
            {
                COLORREF base;
                if (x < filled && filled > 0)
                {
                    // 整条彩虹铺满已填部分：t 由 x/filled 决定，与总进度无关
                    base = rampColor(filled <= 1 ? 1000 : x * 1000 / (filled - 1));
                }
                else
                {
                    base = RGB(kTrackGray, kTrackGray, kTrackGray);
                }
                // 描边是**整行**的（实测 1718 宽里填到 70% 时，右端轨道上方也是描边灰），
                // 所以上下两行先按整行描边画，再看填充段做提亮/压暗；
                // 轨道本身是一整段纯灰，不参与竖向装饰。
                COLORREF color;
                if (y == 0 || y == height - 1)
                {
                    color = RGB(kBorderGray, kBorderGray, kBorderGray);
                }
                else if (x < filled)
                {
                    color = decorateRow(base, y, height);
                }
                else
                {
                    color = base;
                }
                std::uint8_t* px = line + static_cast<std::size_t>(x) * 4;
                px[0] = GetBValue(color);
                px[1] = GetGValue(color);
                px[2] = GetRValue(color);
                px[3] = 255;
            }
        }
        ::BitBlt(dc, rects.progress.left, rects.progress.top, width, height, memory, 0, 0, SRCCOPY);
        if (rounded)
        {
            ::RestoreDC(dc, savedDc);
        }

        ::SelectObject(memory, previous);
        ::DeleteDC(memory);
        ::DeleteObject(bitmap);
    }

    static void paintCenterText(HDC dc, const Scene& scene)
    {
        if (scene.centerText.empty())
        {
            return;
        }
        const Layout rects = ColorBarModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        HFONT font =
            makeFont(dc, std::max(8, scene.height * kCenterPtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        drawTextAligned(
            dc, rects.title, toWideText(scene.centerText), color, font, DT_CENTER | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(font);
    }

    static void paintLines(HDC dc, const Scene& scene)
    {
        const Layout rects = ColorBarModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        HFONT font =
            makeFont(dc, std::max(7, scene.height * kLinePtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        if (!scene.hotkeyHint.empty())
        {
            drawTextAligned(
                dc,
                rects.caption,
                toWideText(scene.hotkeyHint),
                color,
                font,
                DT_RIGHT | DT_SINGLELINE | DT_VCENTER
            );
        }
        if (!scene.timeLine.empty())
        {
            drawTextAligned(
                dc,
                rects.detail,
                toWideText(scene.timeLine),
                color,
                font,
                DT_RIGHT | DT_SINGLELINE | DT_VCENTER
            );
        }
        ::DeleteObject(font);
    }
};

} // namespace

ModuleColor colorBarColors()
{
    // 默认就是实测那套：填充走彩虹（这个值只在自定义/退回时用得上），轨道灰
    return ModuleColor{RGB(254, 0, 88), RGB(kTrackGray, kTrackGray, kTrackGray)};
}

PresentationModule* createColorBarModule()
{
    static ColorBarModule module;
    return &module;
}

} // namespace osp::deploy
