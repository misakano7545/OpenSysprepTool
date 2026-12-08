// Aero 风格部署模块 —— 对标 SC 的 TrueTrans（Items_Line22：
// 「一款让部署中所有窗体拥有 Aero 风格的控件」）
//
// 真机证据（docs/SC行为对照.md §11.38）：
//   · 它不是一个「画满全屏的部署页」，而是**给窗体套 Win7 Aero 边框**。
//     资源里的 Funz 解出来是 TrueTransparency.exe + TrueTransparencyHook.dll +
//     skin\Win7_Aero\*.png + config.ini + skin.ini；config.ini 里
//     `Skin=Win7_Aero / Systray=Yes / AeroShake=Yes / AeroSnap=Yes / BlurUpdateInterval=100`。
//   · 真跑一次 SC 并只开这一格，ScDeploy 的日志写的是
//       [Deploy.Modular] C:\Windows\ScData\TrueTrans.exe
//     也就是说这一格跑起来是个**窗口**，而不是铺满屏幕的页面。
//   · 皮肤尺寸（skin.ini 与 png 头里的数字，只是度量，不是图）：
//     按钮三态图 61×210 / 46×216 / 48×216（每态高约 70），
//     MIN/MAX/CLOSE 的 PosX 分别是 85 / 60 / 18、PosY 都是 4，
//     CAPTION 字号 9、底部对齐、白字带发光（GlowColor 255,255,255,250）。
//
// 我们这一格的做法：**一个有边框的 Aero 玻璃小窗**（居中 640×420），
// 自己画 Win7 Aero 的标题栏与三个按钮，客户区里放进度条与状态文字。
// 不抄皮肤位图（§5），全部按上面的度量画矢量。

#include <algorithm>
#include <array>
#include <cstdio>

#include "core/presentation.hpp"
#include "core/presentation_internal.hpp"

namespace osp::deploy {
namespace {

// 窗体尺寸（= 页面画布尺寸）
constexpr int kWindowWidth = 640;
constexpr int kWindowHeight = 420;

// 标题栏与按钮：取自 skin.ini / png 头的真实度量
constexpr int kCaptionHeight = 26;
constexpr int kButtonWidth = 26;
constexpr int kButtonHeight = 18;
constexpr int kButtonTop = 4;
constexpr int kButtonRightMargin = 8; // 关闭按钮右边缘离窗右边
constexpr int kButtonSpacing = 28;    // 三个按钮的间距（自右向左）

// Win7 Aero 的配色：标题栏半透明偏白蓝、边框钢青、正文浅玻璃白
constexpr COLORREF kBorder = RGB(110, 140, 168);
constexpr COLORREF kCaptionTop = RGB(214, 226, 240);
constexpr COLORREF kCaptionBottom = RGB(168, 190, 214);
constexpr COLORREF kBody = RGB(246, 249, 252);
constexpr COLORREF kBodyLine = RGB(198, 210, 224);
constexpr COLORREF kTextDark = RGB(32, 42, 54);
constexpr COLORREF kTextMuted = RGB(96, 110, 128);
constexpr COLORREF kBarTrack = RGB(206, 216, 228);
constexpr COLORREF kBarFill = RGB(58, 148, 232);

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

    DWORD windowExStyle() const override
    {
        return WS_EX_TOPMOST;
    }

    bool usesGlassFrame() const override
    {
        return true;
    }

    bool wantsFramedWindow() const override
    {
        return true;
    }

    RECT windowRect(int screenWidth, int screenHeight) const override
    {
        const int width = std::min(kWindowWidth, screenWidth);
        const int height = std::min(kWindowHeight, screenHeight);
        const int left = (screenWidth - width) / 2;
        const int top = (screenHeight - height) / 2;
        return RECT{left, top, left + width, top + height};
    }

    Layout layout(int width, int height) const override
    {
        Layout out;
        const int left = 24;
        const int right = width - 24;
        out.title = {12, 0, width - 120, kCaptionHeight}; // 标题栏文字（按钮自己画）
        const int barTop = kCaptionHeight + (height - kCaptionHeight) * 58 / 100;
        out.progress = {left, barTop, right - 64, barTop + 18};
        out.caption = {left, barTop + 30, right, barTop + 58};
        out.detail = {left, barTop + 62, right, barTop + 90};
        out.stats = {left, height - 28, right, height - 8};
        return out;
    }

    void paint(HDC dc, const Scene& scene, BackgroundSource* background) const override
    {
        // 这一格不铺背景图：窗体本身就是外观
        (void)background;
        paintFrame(dc, scene);
        paintContent(dc, scene);
    }

private:
    static void paintFrame(HDC dc, const Scene& scene)
    {
        // 1) 客户区底色：浅玻璃白
        const RECT full = {0, 0, scene.width, scene.height};
        fillRectColor(dc, full, kBody);

        // 2) 标题栏：竖向渐变（上浅下深），模拟 Aero 玻璃高光
        const int caption = std::min(kCaptionHeight, scene.height);
        const int steps = std::max(1, caption);
        for (int i = 0; i < steps; ++i)
        {
            const RECT band = {0, i, scene.width, i + 1};
            fillRectColor(dc, band, blendColor(kCaptionTop, kCaptionBottom, i * 100 / steps));
        }
        const RECT captionLine = {0, caption - 1, scene.width, caption};
        fillRectColor(dc, captionLine, kBodyLine);

        // 3) 外框 1px
        const RECT edgeTop = {0, 0, scene.width, 1};
        const RECT edgeBottom = {0, scene.height - 1, scene.width, scene.height};
        const RECT edgeLeft = {0, 0, 1, scene.height};
        const RECT edgeRight = {scene.width - 1, 0, scene.width, scene.height};
        fillRectColor(dc, edgeTop, kBorder);
        fillRectColor(dc, edgeBottom, kBorder);
        fillRectColor(dc, edgeLeft, kBorder);
        fillRectColor(dc, edgeRight, kBorder);

        // 4) 标题文字：先画一层深色偏移当发光边，再压白字（Aero 的 glow）
        const std::wstring title = toWideText(scene.title.empty() ? std::string("系统部署") : scene.title);
        HFONT font = makeFont(dc, 9, FW_NORMAL, L"Segoe UI");
        RECT shadow = {13, caption - 21, scene.width - 120, caption - 5};
        drawTextAligned(dc, shadow, title, RGB(90, 110, 130), font, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        RECT text = {12, caption - 22, scene.width - 120, caption - 6};
        drawTextAligned(dc, text, title, RGB(255, 255, 255), font, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        ::DeleteObject(font);

        // 5) 三个按钮：自右向左 关闭 / 最大化 / 最小化
        struct Button
        {
            const wchar_t* glyph;
            int rightOffset;
        };
        const std::array<Button, 3> buttons = {
            Button{L"×", kButtonRightMargin},
            Button{L"□", kButtonRightMargin + kButtonSpacing},
            Button{L"—", kButtonRightMargin + kButtonSpacing * 2},
        };
        for (const Button& button : buttons)
        {
            const int right = scene.width - button.rightOffset;
            const int left = right - kButtonWidth;
            const RECT face = {left, kButtonTop, right, kButtonTop + kButtonHeight};
            fillRectColor(dc, face, blendColor(kCaptionBottom, kBorder, 35));
            const RECT faceEdge = {left, kButtonTop, left + 1, kButtonTop + kButtonHeight};
            fillRectColor(dc, faceEdge, blendColor(kCaptionTop, RGB(255, 255, 255), 40));
            HFONT glyphFont = makeFont(dc, 8, FW_NORMAL, L"Segoe UI");
            drawTextAligned(
                dc, face, button.glyph, RGB(255, 255, 255), glyphFont, DT_CENTER | DT_SINGLELINE | DT_VCENTER
            );
            ::DeleteObject(glyphFont);
        }
    }

    static void paintContent(HDC dc, const Scene& scene)
    {
        const Layout rects = TrueTransModule().layout(scene.width, scene.height);
        const ModuleColor colors = resolveColors(scene, trueTransColors());

        // 进度条：Aero 风格 = 细、圆角、填充段上半截更亮
        const int barHeight = rects.progress.bottom - rects.progress.top;
        fillRoundedRect(dc, rects.progress, barHeight / 2, blendColor(kBarTrack, colors.track, 40));
        const int filled =
            (rects.progress.right - rects.progress.left) * std::max(0, std::min(100, scene.percent)) / 100;
        if (filled > 0)
        {
            RECT fillArea = rects.progress;
            fillArea.right = rects.progress.left + filled;
            const COLORREF fill = scene.hasBarHotColor ? scene.barHotColor : kBarFill;
            fillRoundedRect(dc, fillArea, barHeight / 2, fill);
            RECT highlight = fillArea;
            highlight.top += 1;
            highlight.bottom = fillArea.top + barHeight / 2;
            fillRoundedRect(dc, highlight, barHeight / 4, blendColor(fill, RGB(255, 255, 255), 55));
        }

        char percent[16] = {};
        std::snprintf(percent, sizeof(percent), "%d%%", scene.percent);
        RECT percentArea = {
            rects.progress.right + 8,
            rects.progress.top - 4,
            rects.progress.right + 60,
            rects.progress.bottom + 4
        };
        HFONT small = makeFont(dc, 9, FW_NORMAL, L"Segoe UI");
        drawTextAligned(
            dc, percentArea, toWideText(percent), kTextDark, small, DT_LEFT | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(small);

        // 阶段标题 + 明细：Win7 Aero 的正文是深色字压在浅玻璃上
        HFONT body = makeFont(dc, 10, FW_NORMAL, L"Microsoft YaHei");
        if (!scene.stageTitle.empty())
        {
            drawTextAligned(
                dc,
                rects.caption,
                toWideText(scene.stageTitle),
                kTextDark,
                body,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER
            );
        }
        if (!scene.stageText.empty())
        {
            drawTextAligned(
                dc,
                rects.detail,
                toWideText(scene.stageText),
                kTextMuted,
                body,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER
            );
        }
        ::DeleteObject(body);

        // 底部一行：完成计数 + 时间栏 + 快捷键（与另外三格同一套文案来源）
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
        HFONT mono = makeFont(dc, 9, FW_NORMAL, L"Microsoft YaHei");
        drawTextAligned(
            dc, rects.stats, toWideText(stats), kTextMuted, mono, DT_LEFT | DT_SINGLELINE | DT_VCENTER
        );
        ::DeleteObject(mono);
    }
};

} // namespace

ModuleColor trueTransColors()
{
    return ModuleColor{RGB(86, 178, 255), RGB(222, 230, 240)};
}

PresentationModule* createTrueTransModule()
{
    static TrueTransModule module;
    return &module;
}

} // namespace osp::deploy
