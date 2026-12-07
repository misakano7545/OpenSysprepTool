// 多彩进度条部署模块 —— 对标 SC 的 ScColourPb.exe（Items_Line31/32：
// 「多彩进度条部署模块 / 一款彩色酷炫进度条显示的安装界面」）
//
// 这一格的本质是「一条会换色的粗进度条」：色相随进度推进而循环（红→橙→绿→青→蓝→紫），
// 条本身 56px 高，右侧带「总进度」标签。与四格的区别是它没有分格、没有步骤名；
// 与 Aero 的区别是它有完整的色相循环而不是单色高光。

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

// 色相环上取色：0..100 映射到红橙绿青蓝紫
COLORREF hueAt(int percent)
{
    static const COLORREF kRamp[] = {
        RGB(255, 88, 72),   // 红
        RGB(255, 152, 48),  // 橙
        RGB(255, 214, 64),  // 黄
        RGB(96, 210, 96),   // 绿
        RGB(64, 200, 200),  // 青
        RGB(84, 140, 255),  // 蓝
        RGB(168, 112, 255), // 紫
    };
    const int count = static_cast<int>(std::size(kRamp));
    const int scaled = std::max(0, std::min(100, percent)) * (count - 1);
    const int index = scaled / 100;
    const int next = std::min(index + 1, count - 1);
    return blendColor(kRamp[index], kRamp[next], scaled % 100);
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
        // 粗条居中：标题在 8%，条在 44%、高 56，周边留白多，突出「一条」的存在感
        out.title = {80, height * 8 / 100, width - 80, height * 8 / 100 + 64};
        out.progress = {80, height * 44 / 100, width - 80, height * 44 / 100 + 56};
        out.caption = {80, height * 60 / 100, width - 160, height * 60 / 100 + 120};
        out.detail = {80, height * 60 / 100 + 128, width - 160, height * 60 / 100 + 240};
        out.stats = {80, height - 56, width - 80, height - 20};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        (void)background;
        paintBase(dc, scene);
        paintBar(dc, scene);
        paintTexts(dc, scene);
    }

private:
    static void paintBase(HDC dc, const Scene& scene)
    {
        if (scene.hasBackground)
        {
            // 背景图已经铺好，从 30% 起渐变压暗，彩色条与文字都读得清
            paintScrim(dc, scene.width, scene.height, 30, RGB(16, 20, 28));
            return;
        }
        const RECT full = {0, 0, scene.width, scene.height};
        fillRectColor(dc, full, RGB(18, 22, 30));
        // 条所在高度铺一条与进度无关的暗晕，让彩色条跳出来
        const RECT halo = {0, scene.height * 38 / 100, scene.width, scene.height * 52 / 100};
        fillRectColor(dc, halo, RGB(24, 30, 42));
    }

    static void paintBar(HDC dc, const Scene& scene)
    {
        const Layout rects = ColorBarModule().layout(scene.width, scene.height);
        const ModuleColor colors = resolveColors(scene, colorBarColors());

        const int width = rects.progress.right - rects.progress.left;
        const int height = rects.progress.bottom - rects.progress.top;
        const int filled = width * std::max(0, std::min(100, scene.percent)) / 100;

        // 进度条样式（SC 的 Pbtype_*）在这里分三路：
        //   0 直角彩色   —— 实心矩形（默认，和原来一样）
        //   1 圆角彩色   —— 同一条，但两端做成胶囊圆角
        //   2 自定义样式 —— 用用户给的两张图：底图铺满整条，进度图按百分比裁切
        // 自定义样式缺图时退回直角彩色，绝不画一个空条出来。
        const int style = scene.barStyle;
        const bool custom = style == 2 && scene.barBackground != nullptr;
        if (custom)
        {
            scene.barBackground->paint(dc, rects.progress);
        }
        else if (style == 1)
        {
            fillRoundedRect(dc, rects.progress, height / 2, colors.track);
        }
        else
        {
            fillRectColor(dc, rects.progress, colors.track);
        }
        if (custom && scene.barFill != nullptr)
        {
            // 进度图按「整条」拉伸，再用裁剪区只露前面 filled 像素 —— 这样进度图不会
            // 随着进度被横向压扁，视觉上才是「图在往前长」而不是「图越来越瘦」。
            const RECT clip = {
                rects.progress.left, rects.progress.top, rects.progress.left + filled, rects.progress.bottom
            };
            const int saved = ::SaveDC(dc);
            ::IntersectClipRect(dc, clip.left, clip.top, clip.right, clip.bottom);
            scene.barFill->paint(dc, rects.progress);
            ::RestoreDC(dc, saved);
        }
        else
        {
            for (int x = 0; x < filled; ++x)
            {
                // 每一列按「整条的进度位置」取色：越往后越往下走色相，
                // 所以半条时是红橙，满条时是整道彩虹
                const RECT line = {
                    rects.progress.left + x,
                    rects.progress.top,
                    rects.progress.left + x + 1,
                    rects.progress.bottom
                };
                // 用户配了「进度条高亮色」就按 底槽色→高亮色 走渐变（SC 的
                // Lab_DM1_ProBarColor / ProBarHotColor 就是这个意思）；
                // 没配才用彩虹色相 —— 彩虹是这个模块的默认外观，不是唯一外观。
                const int position = width <= 0 ? 0 : x * 100 / width;
                fillRectColor(
                    dc,
                    line,
                    scene.hasBarHotColor ? blendColor(colors.track, colors.fill, position) : hueAt(position)
                );
            }
        }
        // 顶部高光 + 底边阴影，做出「有厚度」的条
        if (filled > 0)
        {
            const RECT shine = {
                rects.progress.left, rects.progress.top, rects.progress.left + filled, rects.progress.top + 8
            };
            fillRectColor(dc, shine, RGB(255, 255, 255));
            const RECT shade = {
                rects.progress.left,
                rects.progress.bottom - 6,
                rects.progress.left + filled,
                rects.progress.bottom
            };
            fillRectColor(dc, shade, RGB(40, 44, 54));
        }

        // 标签放在条的上方右对齐：条本身已经铺到 width-80，
        // 放在右侧外面会被屏幕右缘裁掉（第一版就是这么错的）
        char percent[32] = {};
        std::snprintf(percent, sizeof(percent), "总进度 %d%%", scene.percent);
        HFONT font = makeFont(dc, 18, FW_SEMIBOLD, L"Microsoft YaHei");
        RECT label = {
            rects.progress.right - 260, rects.progress.top - 44, rects.progress.right, rects.progress.top - 10
        };
        drawTextAligned(
            dc, label, toWideText(percent), RGB(236, 242, 250), font, DT_RIGHT | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(font);
    }

    static void paintTexts(HDC dc, const Scene& scene)
    {
        const Layout rects = ColorBarModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(230, 236, 245);
        HFONT titleFont = makeFont(dc, 32, FW_SEMIBOLD, L"Microsoft YaHei");
        HFONT body = makeFont(dc, 16, FW_NORMAL, L"Microsoft YaHei");
        HFONT mono = makeFont(dc, 14, FW_NORMAL, L"Consolas");

        const std::string title = scene.title.empty() ? "正在部署系统，请稍候…" : scene.title;
        drawTextAligned(
            dc, rects.title, toWideText(title), color, titleFont, DT_CENTER | DT_SINGLELINE | DT_VCENTER
        );

        int y = rects.caption.top;
        if (!scene.stageTitle.empty())
        {
            drawTextLeft(dc, rects.caption.left, y, toWideText(scene.stageTitle), color, body);
            y += 30;
        }
        if (!scene.stageText.empty())
        {
            drawTextLeft(dc, rects.caption.left, y, toWideText(scene.stageText), RGB(186, 196, 212), body);
        }
        if (!scene.phaseLabel.empty())
        {
            drawTextLeft(
                dc,
                rects.detail.left,
                rects.detail.top,
                toWideText(
                    "阶段 " + std::to_string(scene.phaseOrdinal) + "/" + std::to_string(scene.phaseTotal) +
                    "  " + scene.phaseLabel
                ),
                RGB(200, 210, 226),
                body
            );
        }

        std::string stats = "完成 " + std::to_string(scene.doneTasks) + " / " +
            std::to_string(scene.totalTasks) + "    失败 " + std::to_string(scene.failedTasks);
        if (!scene.timeLine.empty())
        {
            stats += "    " + scene.timeLine;
        }
        if (!scene.hotkeyHint.empty())
        {
            stats += "    " + scene.hotkeyHint;
        }
        drawTextLeft(dc, rects.stats.left, rects.stats.top, toWideText(stats), RGB(176, 186, 204), mono);

        ::DeleteObject(titleFont);
        ::DeleteObject(body);
        ::DeleteObject(mono);
    }
};

} // namespace

ModuleColor colorBarColors()
{
    return ModuleColor{RGB(255, 176, 32), RGB(40, 48, 62)};
}

PresentationModule* createColorBarModule()
{
    static ColorBarModule module;
    return &module;
}

} // namespace osp::deploy
