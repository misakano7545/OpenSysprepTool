// 图片控件部署模块 —— 对标 SC 的 Scpicm.exe（语言文件里的
// Items_Line41/42：「图片控件部署模块 / 一款以加载 PNG 图片的图形化安装界面」）
//
// 这一格的真机样子是第二次真跑 SC 才拿到的（docs/SC行为对照.md §11.37），
// 与旧实现完全不同。实测（1718×918，`[Scpicm.exe] Run` 已由 ScDeploy 日志确认）：
//
//   · 屏幕底部一条**满宽的圆角带**（y 829..856，28px 高，圆角取半个高度），
//     带里横向排四个阶段；带本身的「已完成」部分是亮蓝，未完成部分是灰蓝；
//     这两个色是半透明叠在 ScDeployBG 的渐变底上的合成结果，这里直接用合成后的实测值。
//   · 每个阶段 = 一个 28px 的圆 + 一行文字（中文 + 英文括号，单行，12px 字高）：
//       已完成  深蓝圆 + 白色对勾
//       当前    白色圆 + 蓝色双箭头，且整条带的高亮只画到这里
//       未开始  灰圆   + 白色双箭头
//   · 中央一行状态字（与模块1/3 同一位置：顶 84.2%）。
//   · 模块**自己不铺任何底色**，背景是 ScDeployBG 的活。
//
// 旧实现是照名字猜的：整屏铺背景图 + 下半压暗 + 标题/阶段/统计三行 + 6px 细条，
// 真机上一件都不存在。这里按实测重画。

#include <algorithm>
#include <array>
#include <string>

#include "core/presentation_internal.hpp"
#include "core/presentation.hpp"

namespace osp::deploy {
namespace {

// 几何全部按万分比存（实测值只在 1718×918 下是像素）
constexpr int kBandTopPer10000 = 9031;   // 829/918
constexpr int kBandHeightPer10000 = 305; // 28/918
constexpr int kCenterTopPer10000 = 8420; // 773/918
constexpr int kCenterHeightPer10000 = 294;
constexpr int kLabelTopPer10000 = 9129;   // 838/918
constexpr int kLabelHeightPer10000 = 131; // 12/918
constexpr int kCenterPtPer1000 = 33;
// 实测标签墨高 9px（1718×918 下）；微软雅黑的墨高约 0.72em，换成 1080 高
// 大约是 10.8pt —— 之前取 14 画出来墨高 17px，比真机粗一倍。
constexpr int kLabelPtPer1000 = 8;

// 四个阶段的锚点：圆心与文字左边界（实测，占屏宽万分比）。
// SC 这里是设计期坐标，不随文字长短浮动 —— 我们也按固定锚点排，
// 文案换了位置不跑。
constexpr std::array<int, 4> kCircleCenterPer10000 = {178, 2494, 4968, 7527};
constexpr std::array<int, 4> kLabelLeftPer10000 = {611, 2934, 5349, 7963};

// 圆环/文字的颜色
// 底栏与圆点在真机里是**半透明**的：同一块底色在不同 x 上量到的值不一样
// （(2,99,183) -> (2,105,195)），正是叠在蓝渐变上的表现。用两点联立解出
//   F = a*C + (1-a)*B，a = 62.5%
// 于是「源色」= 下面这几个，绘制时按 63% 叠到已经画好的背景上（doc 11.39）。
constexpr int kBandAlphaPercent = 63;
constexpr COLORREF kTrack = RGB(52, 61, 70);            // 未完成段（深石板）
constexpr COLORREF kFill = RGB(3, 119, 224);            // 已完成段（亮蓝）
constexpr COLORREF kDoneCircle = RGB(1, 91, 173);       // 已完成圆（叠在已完成段上）
constexpr COLORREF kPendingCircle = RGB(138, 158, 172); // 未开始圆（叠在未完成段上）
// 「当前」那个是纯白（255 叠不出来，只能是实心）
constexpr COLORREF kCurrentCircle = RGB(255, 255, 255);
constexpr COLORREF kCurrentGlyph = RGB(0, 120, 215);
// 填充右端落在「下一段圆点左侧」：实测 1227+29 = 1256 = 73.1%，即下一圆 1293-14-23
constexpr int kFillGapPer10000 = 134;

// SC 语言文件里这一格的四句阶段名（中英双语，实测帧逐字抄）
constexpr const wchar_t* kDefaultLabels[4] = {
    L"初始化 (Initialization settings)",
    L"安装 Windows (Install windows)",
    L"安装应用程序 (Install the application)",
    L"完成安装 (Complete the installation)",
};

void drawCheck(HDC dc, int cx, int cy, int radius)
{
    HPEN pen = ::CreatePen(PS_SOLID, std::max(2, radius / 3), RGB(255, 255, 255));
    HGDIOBJ old = ::SelectObject(dc, pen);
    ::MoveToEx(dc, cx - radius / 2, cy, nullptr);
    ::LineTo(dc, cx - radius / 8, cy + radius / 2);
    ::LineTo(dc, cx + radius / 2, cy - radius / 2);
    ::SelectObject(dc, old);
    ::DeleteObject(pen);
}

void drawChevron(HDC dc, int cx, int cy, int radius, COLORREF color)
{
    HPEN pen = ::CreatePen(PS_SOLID, std::max(2, radius / 4), color);
    HGDIOBJ old = ::SelectObject(dc, pen);
    const int step = radius / 3;
    for (int i = 0; i < 2; ++i)
    {
        const int x = cx - step + i * step;
        ::MoveToEx(dc, x, cy - radius / 2, nullptr);
        ::LineTo(dc, x + step, cy);
        ::LineTo(dc, x, cy + radius / 2);
    }
    ::SelectObject(dc, old);
    ::DeleteObject(pen);
}

void drawCircle(HDC dc, int cx, int cy, int radius, COLORREF fill)
{
    HBRUSH brush = ::CreateSolidBrush(fill);
    HPEN pen = ::CreatePen(PS_SOLID, 1, fill);
    HGDIOBJ oldBrush = ::SelectObject(dc, brush);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    ::Ellipse(dc, cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(brush);
    ::DeleteObject(pen);
}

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
        const int bandTop = height * kBandTopPer10000 / 10000;
        // 带至少 8px：再小圆和字都糊成一团，宁可让它超出比例一点
        const int bandHeight = std::max(8, height * kBandHeightPer10000 / 10000);
        out.progress = {0, bandTop, width, bandTop + bandHeight};
        out.title = {
            0,
            height * kCenterTopPer10000 / 10000,
            width,
            height * kCenterTopPer10000 / 10000 + height * kCenterHeightPer10000 / 10000,
        };
        // 四段文字：caption 给第一段，detail 给整条文字带（单测与验收按带取）
        out.caption = {
            width * kLabelLeftPer10000[0] / 10000,
            bandTop,
            width,
            bandTop + bandHeight,
        };
        out.detail = {0, bandTop, width, bandTop + bandHeight};
        out.stats = {0, 0, 0, 0};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        // 自己不铺底：背景是 ScDeployBG（页面）的活
        (void)background;
        paintBand(dc, scene);
        paintStages(dc, scene);
        paintCenterText(dc, scene);
    }

private:
    static void paintBand(HDC dc, const Scene& scene)
    {
        const Layout rects = ImageModule().layout(scene.width, scene.height);
        const int height = rects.progress.bottom - rects.progress.top;
        const int radius = std::max<int>(2, height / 2);
        if (height <= 0 || radius <= 0)
        {
            return;
        }

        // 圆角区裁剪：叠色只在带内发生，四个角保持背景原样。
        // blendRectColor 内部走 BitBlt，会尊重目标 DC 的裁剪区。
        const int saved = ::SaveDC(dc);
        HRGN region = ::CreateRoundRectRgn(
            0, rects.progress.top, scene.width + 1, rects.progress.bottom + 1, radius * 2, radius * 2
        );
        ::SelectClipRgn(dc, region);
        ::DeleteObject(region);

        // 已完成段的右端跟的是**阶段**，不是百分比。
        // 实测第 3 段时到 73.1%（= 下一圆点 1293 - 半径 - 23），第 4 段满宽。
        const int stage = std::max(0, std::min(3, scene.curStage));
        int filled = scene.width;
        if (stage + 1 < 4)
        {
            const int nextCircle = scene.width * kCircleCenterPer10000[stage + 1] / 10000;
            filled = std::max(0, nextCircle - radius - scene.width * kFillGapPer10000 / 10000);
        }

        // 1) 已填段与未填段是**两块互不重叠的区域**，各自只叠一次背景。
        //    先叠整条再用填充盖上去会二次合成 —— 那样填出来的颜色比真机暗一档
        //    （实测我们的 (14,100,177) 对真机 (2,105,195)）。
        if (filled > 0)
        {
            const RECT fillRect = {0, rects.progress.top, filled, rects.progress.bottom};
            blendRectColor(dc, fillRect, kFill, kBandAlphaPercent);
        }
        if (filled < scene.width)
        {
            const RECT trackRect = {filled, rects.progress.top, scene.width, rects.progress.bottom};
            blendRectColor(dc, trackRect, kTrack, kBandAlphaPercent);
        }
        ::RestoreDC(dc, saved);
    }

    static void paintStages(HDC dc, const Scene& scene)
    {
        const Layout rects = ImageModule().layout(scene.width, scene.height);
        const int radius = std::max<int>(4, (rects.progress.bottom - rects.progress.top) / 2);
        const int centerY = (rects.progress.top + rects.progress.bottom) / 2;
        const COLORREF textColor = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        const int fontPt = std::max(7, scene.height * kLabelPtPer1000 / 1000);

        for (int i = 0; i < 4; ++i)
        {
            const int cx = scene.width * kCircleCenterPer10000[i] / 10000;
            const bool done = i < scene.curStage;
            const bool current = i == scene.curStage;
            // 圆也是半透明的（除了「当前」那个纯白），叠在带上
            if (done)
            {
                blendCircleColor(dc, cx, centerY, radius, kDoneCircle, kBandAlphaPercent);
            }
            else if (current)
            {
                drawCircle(dc, cx, centerY, radius, kCurrentCircle);
            }
            else
            {
                blendCircleColor(dc, cx, centerY, radius, kPendingCircle, kBandAlphaPercent);
            }
            if (done)
            {
                drawCheck(dc, cx, centerY, radius);
            }
            else
            {
                drawChevron(dc, cx, centerY, radius, current ? kCurrentGlyph : RGB(255, 255, 255));
            }

            // 文案：模块页配了四段就用配的，没配用 SC 的这一格默认值
            std::wstring text = kDefaultLabels[i];
            if (!scene.stageTitles[i].empty())
            {
                text = toWideText(scene.stageTitles[i]);
            }
            const int left = scene.width * kLabelLeftPer10000[i] / 10000;
            // 右边界卡在下一个圆点的左边：用户把文案改得很长时，文字不会压到
            // 下一段的圆上（SC 用的是设计期固定文案，但它也会截断，不会重叠）。
            // 末段留到窗口右边为止。
            const int limit = (i + 1 < 4) ? scene.width * kCircleCenterPer10000[i + 1] / 10000 - radius - 6
                                          : scene.width - 8;
            RECT area = {
                left,
                rects.progress.top,
                std::max(left + 8, limit),
                rects.progress.bottom,
            };
            HFONT font = makeFont(dc, fontPt, FW_NORMAL, L"Microsoft YaHei");
            drawTextAligned(
                dc, area, text, textColor, font, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS
            );
            ::DeleteObject(font);
        }
    }

    static void paintCenterText(HDC dc, const Scene& scene)
    {
        if (scene.centerText.empty())
        {
            return;
        }
        const Layout rects = ImageModule().layout(scene.width, scene.height);
        const COLORREF color = scene.hasFontColor ? scene.fontColor : RGB(255, 255, 255);
        HFONT font =
            makeFont(dc, std::max(8, scene.height * kCenterPtPer1000 / 1000), FW_NORMAL, L"Microsoft YaHei");
        drawTextAligned(
            dc, rects.title, toWideText(scene.centerText), color, font, DT_CENTER | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(font);
    }
};

} // namespace

ModuleColor imageColors()
{
    // 这一格的「主色」就是带的亮蓝
    return ModuleColor{kFill, kTrack};
}

PresentationModule* createImageModule()
{
    static ImageModule module;
    return &module;
}

} // namespace osp::deploy
