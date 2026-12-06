// 图片控件部署模块 —— 对标 SC 的 Scpicm.exe（Items_Line41/42：
// 「图片控件部署模块 / 一款以加载 PNG 图片的图形化安装界面」）
//
// 这一格的重点是**背景图**：整屏铺用户给的图，文字与进度压在图的下三分之一，
// 底部压一条暗色带保证可读。没有图时退回深色底 + 极简细线，不假装有图。
// 它的布局与另外三格差别最大：进度条很细（6px）、位置很低（86%），标题反而在下方。

#include <cstdio>

#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

class ImageModule final : public PresentationModule
{
public:
    const char* id() const override
    {
        return "image";
    }

    const char* label() const override
    {
        return "图片控件部署模块";
    }

    Layout layout(int width, int height) const override
    {
        Layout out;
        // 图占主体，文字压在下三分之一：标题 72%、进度 86%
        // 标题 68%、阶段文案 78%：两段之间留 10% 的空档。
        // 第一版写成 72%/76%，48px 高的标题框和文案框叠了一段，截图里出现重影。
        out.title = {80, height * 68 / 100, width - 80, height * 68 / 100 + 48};
        out.progress = {80, height * 86 / 100, width - 80, height * 86 / 100 + 6};
        out.caption = {80, height * 78 / 100, width - 200, height * 85 / 100};
        out.detail = {80, height * 88 / 100, width - 200, height * 96 / 100};
        out.stats = {80, height - 44, width - 80, height - 14};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        const bool hasImage = background != nullptr && background->hasImage() &&
            background->paint(dc, scene.width, scene.height);
        if (!hasImage)
        {
            // 没图就老实用深色底，不画假图形 —— 这一格的全部价值在图
            const RECT full = {0, 0, scene.width, scene.height};
            fillRectColor(dc, full, RGB(20, 26, 34));
        }
        else
        {
            // 图铺满后，下半部压一条渐隐暗带（GDI 无 alpha，用逐行加深模拟）
            const int top = scene.height * 62 / 100;
            for (int y = top; y < scene.height; ++y)
            {
                const int depth = (y - top) * 100 / (scene.height - top + 1);
                const RECT line = {0, y, scene.width, y + 1};
                fillRectColor(dc, line, blendColor(RGB(16, 20, 26), RGB(8, 10, 14), depth));
            }
        }

        paintBar(dc, scene);
        paintTexts(dc, scene);
    }

private:
    static void paintBar(HDC dc, const Scene& scene)
    {
        const Layout rects = ImageModule().layout(scene.width, scene.height);
        const ModuleColor colors = imageColors();
        fillRectColor(dc, rects.progress, colors.track);

        RECT fillArea = rects.progress;
        fillArea.right =
            rects.progress.left + (rects.progress.right - rects.progress.left) * scene.percent / 100;
        if (fillArea.right > fillArea.left)
        {
            fillRectColor(dc, fillArea, colors.fill);
        }

        char percent[16] = {};
        std::snprintf(percent, sizeof(percent), "%d%%", scene.percent);
        HFONT font = makeFont(dc, 13, FW_NORMAL, L"Microsoft YaHei");
        RECT area = {
            rects.progress.left, rects.progress.top - 26, rects.progress.left + 120, rects.progress.top
        };
        drawTextAligned(
            dc, area, toWideText(percent), RGB(230, 240, 235), font, DT_LEFT | DT_SINGLELINE | DT_BOTTOM
        );
        ::DeleteObject(font);
    }

    static void paintTexts(HDC dc, const Scene& scene)
    {
        const Layout rects = ImageModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(240, 246, 250);
        HFONT titleFont = makeFont(dc, 24, FW_SEMIBOLD, L"Microsoft YaHei");
        HFONT body = makeFont(dc, 14, FW_NORMAL, L"Microsoft YaHei");
        HFONT mono = makeFont(dc, 12, FW_NORMAL, L"Consolas");

        const std::string title = scene.title.empty() ? "正在部署系统，请稍候…" : scene.title;
        drawTextAligned(
            dc, rects.title, toWideText(title), color, titleFont, DT_LEFT | DT_SINGLELINE | DT_VCENTER
        );

        int y = rects.caption.top;
        if (!scene.stageTitle.empty())
        {
            drawTextLeft(dc, rects.caption.left, y, toWideText(scene.stageTitle), RGB(226, 232, 240), body);
            y += 24;
        }
        if (!scene.stageText.empty())
        {
            drawTextLeft(dc, rects.caption.left, y, toWideText(scene.stageText), RGB(190, 200, 214), body);
        }
        if (!scene.taskText.empty())
        {
            drawTextLeft(
                dc, rects.detail.left, rects.detail.top, toWideText(scene.taskText), RGB(196, 206, 220), body
            );
        }

        std::string stats = std::to_string(scene.doneTasks) + " / " + std::to_string(scene.totalTasks);
        if (scene.showElapsed && !scene.elapsed.empty())
        {
            stats += "    已用 " + scene.elapsed;
        }
        drawTextLeft(dc, rects.stats.left, rects.stats.top, toWideText(stats), RGB(176, 186, 200), mono);

        ::DeleteObject(titleFont);
        ::DeleteObject(body);
        ::DeleteObject(mono);
    }
};

} // namespace

ModuleColor imageColors()
{
    return ModuleColor{RGB(120, 220, 160), RGB(30, 38, 50)};
}

PresentationModule* createImageModule()
{
    static ImageModule module;
    return &module;
}

} // namespace osp::deploy
