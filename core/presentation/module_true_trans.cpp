// Aero 风格部署模块 —— 对标 SC 的 TrueTrans（Items_Line22：
// 「一款让部署中所有窗体拥有 Aero 风格的控件」）
//
// 这一格与其他三格的区别不在进度条，而在**窗体本身**：它要求窗口有 Aero 玻璃
// （DWM 合成、客户区扩到边框），内容浮在玻璃上。所以它的 windowExStyle 与
// usesGlassFrame 是真的不一样，布局也更「轻」：进度条只有 20px 高，文字更靠下，
// 整体靠顶部渐变压出玻璃质感。

#include <cstdio>

#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

class TrueTransModule final : public PresentationModule
{
public:
    const char* id() const override
    {
        return "trueTrans";
    }

    const char* label() const override
    {
        return "Aero 风格部署模块";
    }

    // Aero 要求窗口参与 DWM 合成；WS_EX_LAYERED 会和 DWM 玻璃打架，不用它
    DWORD windowExStyle() const override
    {
        return WS_EX_TOPMOST;
    }

    bool usesGlassFrame() const override
    {
        return true;
    }

    Layout layout(int width, int height) const override
    {
        Layout out;
        // 玻璃窗体：标题略低、进度条细、文字集中在中下部
        out.title = {80, height * 12 / 100, width - 80, height * 12 / 100 + 56};
        out.progress = {100, height * 52 / 100, width - 200, height * 52 / 100 + 20};
        out.caption = {100, height * 52 / 100 + 44, width - 200, height * 52 / 100 + 140};
        out.detail = {100, height * 52 / 100 + 148, width - 200, height * 52 / 100 + 260};
        out.stats = {80, height - 52, width - 80, height - 18};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        (void)background;
        paintGlass(dc, scene);
        paintBar(dc, scene);
        paintTexts(dc, scene);
    }

private:
    static void paintGlass(HDC dc, const Scene& scene)
    {
        if (scene.hasBackground)
        {
            // 有背景图时玻璃感来自图本身，只在文字区渐变压暗
            paintScrim(dc, scene.width, scene.height, 45, RGB(16, 20, 28));
            return;
        }
        // DWM 玻璃已经透出桌面，这里只压一层很淡的蓝黑，保证文字可读；
        // 从上到下逐渐加深，模拟玻璃折射的纵向渐变。
        const int steps = 64;
        for (int i = 0; i < steps; ++i)
        {
            const int y0 = scene.height * i / steps;
            const int y1 = scene.height * (i + 1) / steps;
            const RECT band = {0, y0, scene.width, y1};
            fillRectColor(dc, band, blendColor(RGB(28, 38, 54), RGB(10, 14, 20), i * 100 / steps));
        }
        // 顶部一道高光：玻璃特有的反光带
        const RECT sheen = {0, 0, scene.width, scene.height * 8 / 100};
        fillRectColor(dc, sheen, RGB(38, 52, 72));
    }

    static void paintBar(HDC dc, const Scene& scene)
    {
        const Layout rects = TrueTransModule().layout(scene.width, scene.height);
        const ModuleColor colors = resolveColors(scene, trueTransColors());
        fillRectColor(dc, rects.progress, colors.track);

        RECT fillArea = rects.progress;
        fillArea.right =
            rects.progress.left + (rects.progress.right - rects.progress.left) * scene.percent / 100;
        if (fillArea.right > fillArea.left)
        {
            fillRectColor(dc, fillArea, colors.fill);
            // 上半段高光：这是「Aero 玻璃进度条」最标志性的一笔
            RECT highlight = fillArea;
            highlight.bottom = fillArea.top + (fillArea.bottom - fillArea.top) / 2;
            fillRectColor(dc, highlight, blendColor(colors.fill, RGB(255, 255, 255), 55));
        }

        char percent[16] = {};
        std::snprintf(percent, sizeof(percent), "%d%%", scene.percent);
        HFONT font = makeFont(dc, 15, FW_NORMAL, L"Microsoft YaHei");
        RECT percentArea = {
            rects.progress.right + 16,
            rects.progress.top - 4,
            rects.progress.right + 106,
            rects.progress.bottom + 4
        };
        drawTextAligned(
            dc,
            percentArea,
            toWideText(percent),
            RGB(232, 240, 250),
            font,
            DT_LEFT | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(font);
    }

    static void paintTexts(HDC dc, const Scene& scene)
    {
        const Layout rects = TrueTransModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(240, 246, 255);
        HFONT titleFont = makeFont(dc, 28, FW_SEMIBOLD, L"Microsoft YaHei");
        HFONT body = makeFont(dc, 15, FW_NORMAL, L"Microsoft YaHei");
        HFONT mono = makeFont(dc, 13, FW_NORMAL, L"Consolas");

        const std::string title = scene.title.empty() ? "正在部署系统，请稍候…" : scene.title;
        drawTextAligned(
            dc, rects.title, toWideText(title), color, titleFont, DT_CENTER | DT_SINGLELINE | DT_VCENTER
        );

        int y = rects.caption.top;
        if (!scene.stageTitle.empty())
        {
            drawTextAligned(
                dc, rects.caption, toWideText(scene.stageTitle), color, body, DT_LEFT | DT_SINGLELINE | DT_TOP
            );
            y += 30;
        }
        if (!scene.stageText.empty())
        {
            RECT line = {rects.caption.left, y, rects.caption.right, y + 28};
            drawTextAligned(
                dc,
                line,
                toWideText(scene.stageText),
                RGB(190, 204, 222),
                body,
                DT_LEFT | DT_SINGLELINE | DT_TOP
            );
        }
        if (!scene.taskText.empty())
        {
            RECT line = {rects.detail.left, rects.detail.top, rects.detail.right, rects.detail.top + 24};
            drawTextAligned(
                dc,
                line,
                toWideText(scene.taskText),
                RGB(200, 212, 230),
                body,
                DT_LEFT | DT_SINGLELINE | DT_TOP
            );
        }

        std::string stats =
            "完成 " + std::to_string(scene.doneTasks) + " / " + std::to_string(scene.totalTasks);
        if (!scene.timeLine.empty())
        {
            stats += "    " + scene.timeLine;
        }
        if (!scene.hotkeyHint.empty())
        {
            stats += "    " + scene.hotkeyHint;
        }
        drawTextLeft(dc, rects.stats.left, rects.stats.top, toWideText(stats), RGB(170, 184, 202), mono);

        ::DeleteObject(titleFont);
        ::DeleteObject(body);
        ::DeleteObject(mono);
    }
};

} // namespace

ModuleColor trueTransColors()
{
    return ModuleColor{RGB(86, 178, 255), RGB(46, 56, 72)};
}

PresentationModule* createTrueTransModule()
{
    static TrueTransModule module;
    return &module;
}

} // namespace osp::deploy
