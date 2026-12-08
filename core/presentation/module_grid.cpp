// 四格进度部署模块 —— 对标 SC 的 ScProcessBar.exe（Items_Line11：
// 「四格进度部署模块 / 一款以四个步骤带进度条显示的安装界面」）
//
// 这一格的版面不是猜的：在虚拟机里真跑一遍 SC 封装、等它重启进入部署阶段后
// **逐像素量出来的**（1718×918 全屏，见 docs/SC行为对照.md §11.34）：
//
//   中央大字       「准备就绪」白色，字高 35px，水平居中，位于进度条上方约 35px 处
//   右上计时       「00:26」白色，右对齐到 W-8
//   进度条         满宽 0..W，y 845..860（16px 高），无圆角、无分格：
//                  已完成 RGB(18,149,241) = $00F19512，未完成 RGB(234,234,234) = $00EAEAEA
//   四段步骤条     4 等分列（pitch = W/4），每列「大数字 + 标题 + 副标题」，块左边界 = W*0.0809，
//                  标题/副标题左对齐到 块左 + W*0.0165
//   当前段标记     该段整体变 RGB(236,96,38) = $002660EC，并在该段下方画 2px 高的横线，
//                  线宽 W*0.089、贴屏幕底边
//
// 两点刻意不照抄：
//   1. 自身不铺任何底色。SC 的渐变底是 ScDeployBG（另一个 exe）画的，模块只管自己的条和字；
//      跟着做，于是没配背景图时这一页就是透明的（底色由页面决定）。
//   2. 不再写「完成 12/40 失败 0」那类统计行 —— 那行是我们自己加的，SC 模块1 里没有。

#include <algorithm>
#include <cstdio>

#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

// 实测几何，按屏高/屏宽的比例存，换分辨率不变形（分母 10000 = 万分比）
constexpr int kBarTopPer10000 = 9205;        // 845/918
constexpr int kBarHeightPer10000 = 174;      // 16/918
constexpr int kStageBlockLeftPer10000 = 809; // 139/1718
constexpr int kStageTextLeftPer10000 = 165;  // 28/1718（相对块左）
constexpr int kDigitTopPer10000 = 9421;      // 实测 875/918，减去字身框顶部留白后的落笔点
constexpr int kTitleTopPer10000 = 9482;      // 实测 873/918，同上
constexpr int kSubTopPer10000 = 9723;        // 实测 896/918，同上
constexpr int kUnderlineTopPer10000 = 9978;  // 916/918
constexpr int kUnderlineHeightPer10000 = 22; // 2/918
constexpr int kUnderlineWidthPer1000 = 89;   // 153/1718
constexpr int kCenterTopPer10000 = 8420;     // 773/918
constexpr int kCenterBottomPer10000 = 8834;  // 811/918
constexpr int kTimerTopPer10000 = 8856;      // 813/918
constexpr int kTimerBottomPer10000 = 9074;   // 833/918

// 字号（磅，96dpi 下 1pt = 4/3 px）由实测字高反推：
// 数字 33px → 34pt、标题 16px → 14pt、副标题 12px → 11pt、中央 35px → 30pt、计时 19px → 20pt
constexpr int kDigitPtPer1000 = 37;
constexpr int kTitlePtPer1000 = 14;
constexpr int kSubPtPer1000 = 12;
constexpr int kCenterPtPer1000 = 33;
constexpr int kTimerPtPer1000 = 22;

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
        const int barTop = height * kBarTopPer10000 / 10000;
        const int barHeight = std::max(4, height * kBarHeightPer10000 / 10000);
        out.progress = {0, barTop, width, barTop + barHeight};
        // 中央状态行
        out.title = {0, height * kCenterTopPer10000 / 10000, width, height * kCenterBottomPer10000 / 10000};
        // 四段的标题行 / 副标题行（整条带；每个字块在 paint 里按列算）
        out.caption = {0, height * kTitleTopPer10000 / 10000, width, height * kSubTopPer10000 / 10000};
        out.detail = {0, height * kSubTopPer10000 / 10000, width, height};
        // 右上计时
        out.stats = {0, height * kTimerTopPer10000 / 10000, width, height * kTimerBottomPer10000 / 10000};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        // 背景归页面（ScDeployBG 的位置）：模块一个像素底色都不铺。
        (void)background;
        paintBar(dc, scene);
        paintStages(dc, scene);
        paintCenterText(dc, scene);
        paintTimer(dc, scene);
    }

private:
    static void paintBar(HDC dc, const Scene& scene)
    {
        if (scene.width <= 0 || scene.height <= 0)
        {
            return;
        }
        const Layout rects = GridModule().layout(scene.width, scene.height);
        const ModuleColor colors = resolveColors(scene, gridColors());

        fillRectColor(dc, rects.progress, colors.track);
        const int percent = std::max(0, std::min(100, scene.percent));
        if (percent > 0)
        {
            RECT done = rects.progress;
            done.right = rects.progress.left + (rects.progress.right - rects.progress.left) * percent / 100;
            if (done.right > done.left)
            {
                fillRectColor(dc, done, colors.fill);
            }
        }
    }

    static void paintStages(HDC dc, const Scene& scene)
    {
        if (scene.width <= 0 || scene.height <= 0)
        {
            return;
        }
        const int width = scene.width;
        const COLORREF normal = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        const COLORREF hot = resolveHotColor(scene, RGB(236, 96, 38));
        const int current = std::max(0, std::min(3, scene.curStage));

        HFONT digitFont =
            makeFont(dc, std::max(8, scene.height * kDigitPtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        HFONT titleFont =
            makeFont(dc, std::max(6, scene.height * kTitlePtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        HFONT subFont =
            makeFont(dc, std::max(5, scene.height * kSubPtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");

        const int pitch = width / 4;
        const int blockBase = width * kStageBlockLeftPer10000 / 10000;
        const int textOffset = width * kStageTextLeftPer10000 / 10000;
        const int digitTop = scene.height * kDigitTopPer10000 / 10000;
        const int titleTop = scene.height * kTitleTopPer10000 / 10000;
        const int subTop = scene.height * kSubTopPer10000 / 10000;
        const int underlineTop = scene.height * kUnderlineTopPer10000 / 10000;
        const int underlineWidth = width * kUnderlineWidthPer1000 / 1000;

        for (int i = 0; i < 4; ++i)
        {
            const bool active = i == current;
            const COLORREF color = active ? hot : normal;
            const int blockLeft = blockBase + i * pitch;

            drawTextLeft(dc, blockLeft, digitTop, toWideText(std::to_string(i + 1)), color, digitFont);

            // 标题与副标题左对齐同一列（实测四列都是同一个 x）
            const int textLeft = blockLeft + textOffset;
            drawTextLeft(dc, textLeft, titleTop, toWideText(scene.stageTitles[i]), color, titleFont);
            drawTextLeft(dc, textLeft, subTop, toWideText(scene.stageTexts[i]), color, subFont);

            if (active)
            {
                const RECT line = {
                    blockLeft,
                    underlineTop,
                    blockLeft + underlineWidth,
                    underlineTop + scene.height * kUnderlineHeightPer10000 / 10000
                };
                fillRectColor(dc, line, hot);
            }
        }

        ::DeleteObject(digitFont);
        ::DeleteObject(titleFont);
        ::DeleteObject(subFont);
    }

    static void paintCenterText(HDC dc, const Scene& scene)
    {
        if (scene.centerText.empty())
        {
            return;
        }
        const Layout rects = GridModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        HFONT font =
            makeFont(dc, std::max(8, scene.height * kCenterPtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        drawTextAligned(
            dc, rects.title, toWideText(scene.centerText), color, font, DT_CENTER | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(font);
    }

    static void paintTimer(HDC dc, const Scene& scene)
    {
        // SC 的模块1 只有「安装计时」一个时间（scset.ini 的 [ScProcessBar.exe] InstallTimer），
        // 显示裸 mm:ss；已用时间/系统时间是模块2 的开关（[ScColourPb.exe] OpenUseTime/OpenSysTime）。
        const std::string text = scene.showInstallTimer ? scene.elapsed : std::string();
        if (text.empty())
        {
            return;
        }
        const Layout rects = GridModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        HFONT font =
            makeFont(dc, std::max(6, scene.height * kTimerPtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        RECT area = rects.stats;
        area.right = scene.width - 8;
        drawTextAligned(dc, area, toWideText(text), color, font, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        ::DeleteObject(font);
    }
};

} // namespace

// 模块1 的默认两色就是实测取到的两个值（scset.ini 的 ProBarBackgroundColor /
// ProBarPositionColor，逐字节一致）
ModuleColor gridColors()
{
    return ModuleColor{RGB(18, 149, 241), RGB(234, 234, 234)};
}

PresentationModule* createGridModule()
{
    static GridModule module;
    return &module;
}

} // namespace osp::deploy
