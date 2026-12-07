// 四格进度部署模块 —— 对标 SC 的 ScProcessBar.exe（Items_Line11/12：
// 「四格进度部署模块 / 一款以四个步骤带进度条显示的安装界面」）
//
// 这一格的本质是「步骤条」而不是「进度条」：四格分别代表部署前 / 部署中 / 部署后 / 完成，
// 格子填满到哪一格，就是进行到哪一步。所以布局必须给格子足够的高度（110px），
// 并且每格下面要有自己的步骤名 —— 只画一条会变成和别的模块没区别。

#include <cstdio>

#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

class GridModule final : public PresentationModule
{
public:
    const char* id() const override
    {
        return "grid";
    }

    const char* label() const override
    {
        return "四格进度部署模块";
    }

    Layout layout(int width, int height) const override
    {
        Layout out;
        // 标题在上方 10%，四格在 40% 处、高 110（步骤条要有体量）
        out.title = {80, height * 10 / 100, width - 80, height * 10 / 100 + 60};
        out.progress = {80, height * 40 / 100, width - 160, height * 40 / 100 + 110};
        out.caption = {80, height * 40 / 100 + 130, width - 160, height * 40 / 100 + 200};
        out.detail = {80, height * 40 / 100 + 205, width - 160, height * 40 / 100 + 300};
        out.stats = {80, height - 56, width - 80, height - 20};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        (void)background; // 背景由页面统一铺（ScDeployBG 的位置），模块只压自己的暗带
        paintBase(dc, scene);
        paintCells(dc, scene);
        paintTexts(dc, scene);
    }

private:
    static void paintBase(HDC dc, const Scene& scene)
    {
        if (scene.hasBackground)
        {
            // 背景图已经铺好：从上 1/3 开始渐变压暗，上半屏仍看得见图
            paintScrim(dc, scene.width, scene.height, 32, RGB(18, 24, 32));
            return;
        }
        const RECT full = {0, 0, scene.width, scene.height};
        fillRectColor(dc, full, RGB(22, 28, 38));
        // 顶部到 30% 一段稍亮的渐变，撑出层次，但不做成图片
        for (int y = 0; y < scene.height * 30 / 100; ++y)
        {
            const RECT line = {0, y, scene.width, y + 1};
            fillRectColor(
                dc,
                line,
                blendColor(RGB(30, 40, 56), RGB(22, 28, 38), y * 100 / (scene.height * 30 / 100 + 1))
            );
        }
    }

    static void paintCells(HDC dc, const Scene& scene)
    {
        const Layout rects = GridModule().layout(scene.width, scene.height);
        const ModuleColor colors = resolveColors(scene, gridColors());
        const int gap = 14;
        const int cellWidth = (rects.progress.right - rects.progress.left - gap * 3) / 4;
        // 100% 时才填满四格；0% 时一格都不填
        const int filled = (scene.percent * 4 + 99) / 100;

        static const wchar_t* kSteps[4] = {L"① 部署前", L"② 部署中", L"③ 部署后", L"④ 完成"};
        HFONT stepFont = makeFont(dc, 15, FW_NORMAL, L"Microsoft YaHei");

        for (int i = 0; i < 4; ++i)
        {
            const int left = rects.progress.left + i * (cellWidth + gap);
            const RECT cell = {left, rects.progress.top, left + cellWidth, rects.progress.bottom};
            fillRectColor(dc, cell, i < filled ? colors.fill : colors.track);

            // 已完成的格子加一道顶部高光，和「多彩」模块的横向渐变刻意区分开
            if (i < filled)
            {
                const RECT shine = {cell.left, cell.top, cell.right, cell.top + 10};
                fillRectColor(dc, shine, blendColor(colors.fill, RGB(255, 255, 255), 35));
            }

            RECT stepArea = {cell.left, cell.bottom + 12, cell.right, cell.bottom + 40};
            drawTextAligned(
                dc,
                stepArea,
                kSteps[i],
                i < filled ? RGB(226, 232, 240) : RGB(120, 132, 148),
                stepFont,
                DT_CENTER | DT_SINGLELINE | DT_VCENTER
            );
        }
        ::DeleteObject(stepFont);

        char percent[16] = {};
        std::snprintf(percent, sizeof(percent), "%d%%", scene.percent);
        HFONT big = makeFont(dc, 26, FW_SEMIBOLD, L"Microsoft YaHei");
        RECT percentArea = {
            rects.progress.right + 20, rects.progress.top, rects.progress.right + 140, rects.progress.bottom
        };
        drawTextAligned(
            dc,
            percentArea,
            toWideText(percent),
            RGB(230, 236, 245),
            big,
            DT_LEFT | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(big);
    }

    static void paintTexts(HDC dc, const Scene& scene)
    {
        const Layout rects = GridModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(226, 232, 240);
        HFONT titleFont = makeFont(dc, 30, FW_SEMIBOLD, L"Microsoft YaHei");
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
            drawTextLeft(
                dc,
                rects.caption.left,
                y,
                toWideText(scene.stageText),
                blendColor(color, RGB(22, 28, 38), 40),
                body
            );
        }

        int detailY = rects.detail.top;
        if (!scene.phaseLabel.empty())
        {
            drawTextLeft(
                dc,
                rects.detail.left,
                detailY,
                toWideText(
                    "阶段 " + std::to_string(scene.phaseOrdinal) + "/" + std::to_string(scene.phaseTotal) +
                    "  " + scene.phaseLabel
                ),
                color,
                body
            );
            detailY += 28;
        }
        if (!scene.taskText.empty())
        {
            drawTextLeft(
                dc,
                rects.detail.left,
                detailY,
                toWideText(scene.taskText),
                blendColor(color, RGB(22, 28, 38), 30),
                body
            );
            detailY += 26;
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
        drawTextLeft(dc, rects.stats.left, rects.stats.top, toWideText(stats), RGB(180, 190, 205), mono);

        if (scene.hotkeyRegistered)
        {
            RECT hint = {scene.width - 420, rects.stats.top, scene.width - 80, rects.stats.bottom};
            drawTextAligned(
                dc,
                hint,
                L"显示异常按 Ctrl+F11 恢复",
                RGB(130, 142, 158),
                mono,
                DT_RIGHT | DT_SINGLELINE | DT_VCENTER
            );
        }

        ::DeleteObject(titleFont);
        ::DeleteObject(body);
        ::DeleteObject(mono);
    }
};

} // namespace

ModuleColor gridColors()
{
    return ModuleColor{RGB(58, 150, 240), RGB(52, 62, 78)};
}

PresentationModule* createGridModule()
{
    static GridModule module;
    return &module;
}

} // namespace osp::deploy
