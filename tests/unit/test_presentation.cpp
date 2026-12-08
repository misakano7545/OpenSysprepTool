// 四个部署呈现模块的离屏渲染测试
//
// 为什么必须逐模块断言像素与版面：这四格原本是同一个 paint() 里的 switch，
// 只有进度条那一笔不同、布局完全共用 —— 等于「有四个名字，只有一个模块」。
// 拆开之后要能证明它们真的不一样：版面矩形不同、同一份状态画出的像素不同、
// 窗口样式（Aero 玻璃）只有 TrueTrans 有。

#include <doctest/doctest.h>

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <array>
#include <cstdlib>
#include <string>

#include "core/presentation.hpp"
#include "core/presentation_internal.hpp"

using namespace osp::deploy;

namespace {

// 一张 32 位 DIB 画布：拿到位指针后可以逐像素读，比 GetPixel 快得多
class Canvas
{
public:
    Canvas(int width, int height) : width_(width), height_(height)
    {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        // 负高度 = 自上而下，行序与屏幕一致
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        dc_ = ::CreateCompatibleDC(nullptr);
        if (dc_ != nullptr)
        {
            bitmap_ = ::CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits_, nullptr, 0);
            if (bitmap_ != nullptr)
            {
                old_ = ::SelectObject(dc_, bitmap_);
            }
        }
    }

    ~Canvas()
    {
        if (dc_ != nullptr && old_ != nullptr)
        {
            ::SelectObject(dc_, old_);
        }
        if (bitmap_ != nullptr)
        {
            ::DeleteObject(bitmap_);
        }
        if (dc_ != nullptr)
        {
            ::DeleteDC(dc_);
        }
    }

    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    bool ok() const
    {
        return dc_ != nullptr && bitmap_ != nullptr && bits_ != nullptr;
    }

    HDC dc() const
    {
        return dc_;
    }

    // 返回 0x00BBGGRR
    COLORREF at(int x, int y) const
    {
        if (bits_ == nullptr || x < 0 || y < 0 || x >= width_ || y >= height_)
        {
            return 0;
        }
        const auto* pixels = static_cast<const std::uint8_t*>(bits_);
        const std::size_t offset =
            (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)) *
            4;
        const std::uint8_t b = pixels[offset];
        const std::uint8_t g = pixels[offset + 1];
        const std::uint8_t r = pixels[offset + 2];
        return RGB(r, g, b);
    }

private:
    int width_ = 0;
    int height_ = 0;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_ = nullptr;
    void* bits_ = nullptr;
};

// 没有背景图的页面
class NoBackground final : public BackgroundSource
{
public:
    bool hasImage() const override
    {
        return false;
    }

    bool paint(HDC dc, int width, int height) override
    {
        (void)dc;
        (void)width;
        (void)height;
        return false;
    }
};

// 一张纯色「图片」背景，用来验证图片模块确实把图铺上去了
class SolidBackground final : public BackgroundSource
{
public:
    bool hasImage() const override
    {
        return true;
    }

    bool paint(HDC dc, int width, int height) override
    {
        const RECT full = {0, 0, width, height};
        fillRectColor(dc, full, RGB(200, 40, 40));
        return true;
    }
};

Scene makeScene(int percent)
{
    Scene scene;
    scene.width = 1280;
    scene.height = 720;
    scene.percent = percent;
    scene.doneTasks = percent / 20;
    scene.totalTasks = 5;
    scene.failedTasks = 0;
    scene.title = "正在部署系统";
    scene.stageTitle = "正在部署中";
    scene.stageText = "安装驱动程序";
    scene.phaseLabel = "部署中";
    scene.phaseOrdinal = 2;
    scene.phaseTotal = 3;
    scene.taskText = "运行 setup.exe";
    scene.elapsed = "00:42";
    scene.showElapsed = true;
    return scene;
}

bool sameRect(const RECT& a, const RECT& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

} // namespace

TEST_CASE("presentation: 四个模块的 id 与 SC 语言文件的模块名一一对应")
{
    const std::vector<ModuleInfo>& modules = presentationModules();
    REQUIRE(modules.size() == 4);
    CHECK(modules[0].id == "grid");
    CHECK(modules[0].label == "四格进度部署模块");
    CHECK(modules[1].id == "trueTrans");
    CHECK(modules[1].label.find("Aero") != std::string::npos);
    CHECK(modules[2].id == "colorBar");
    CHECK(modules[2].label == "多彩进度条部署模块");
    CHECK(modules[3].id == "image");
    CHECK(modules[3].label == "图片控件部署模块");

    // 每个 id 都能创建出对应的模块，且模块自报的 id 与工厂入参一致
    for (const ModuleInfo& info : modules)
    {
        PresentationModule* module = createPresentationModule(info.id);
        REQUIRE(module != nullptr);
        CHECK(std::string(module->id()) == info.id);
    }

    // 未知 id 回落四格（与 runplan 的「非法值按默认处理」口径一致）
    PresentationModule* fallback = createPresentationModule("nonsense");
    REQUIRE(fallback != nullptr);
    CHECK(std::string(fallback->id()) == "grid");
}

TEST_CASE("presentation: 只有 Aero 模块声明玻璃窗体")
{
    CHECK_FALSE(createPresentationModule("grid")->usesGlassFrame());
    CHECK(createPresentationModule("trueTrans")->usesGlassFrame());
    CHECK_FALSE(createPresentationModule("colorBar")->usesGlassFrame());
    CHECK_FALSE(createPresentationModule("image")->usesGlassFrame());

    // 玻璃窗体也必须仍是置顶无边框，否则会盖不住桌面
    CHECK((createPresentationModule("trueTrans")->windowExStyle() & WS_EX_TOPMOST) != 0);
}

TEST_CASE("presentation: 四个模块的版面各不相同（不是一套布局换四个名字）")
{
    const Layout grid = createPresentationModule("grid")->layout(1280, 720);
    const Layout aero = createPresentationModule("trueTrans")->layout(1280, 720);
    const Layout color = createPresentationModule("colorBar")->layout(1280, 720);
    const Layout image = createPresentationModule("image")->layout(1280, 720);

    const Layout all[4] = {grid, aero, color, image};
    for (int i = 0; i < 4; ++i)
    {
        for (int j = i + 1; j < 4; ++j)
        {
            const bool identical = sameRect(all[i].progress, all[j].progress) &&
                sameRect(all[i].title, all[j].title) && sameRect(all[i].caption, all[j].caption);
            CHECK_FALSE(identical);
        }
    }

    // 四格（步骤条）：进度条是一条满宽细条，四段文字块在它下面 —— 这是 SC 实测的样子
    const int barHeight = grid.progress.bottom - grid.progress.top;
    CHECK(barHeight <= 720 / 40);   // 720 高时约 13px，不再是 110px 的格子条
    CHECK(grid.progress.left == 0); // 满宽，左右不留边
    CHECK(grid.progress.right == 1280);
    CHECK(grid.progress.top > 720 * 85 / 100);      // 贴底（92%）
    CHECK(grid.caption.top > grid.progress.bottom); // 四段文字在条下面
    CHECK(grid.title.top < grid.progress.top);      // 中央状态文字在条上面
    CHECK(aero.progress.bottom - aero.progress.top <= 24);
    // 图片模块（模块4）不是「细条」而是一条四阶段带：实测 28px/918 ≈ 3%，
    // 位置更低（90.3%），带里排四个圆点 + 一句中英双语文案
    const int imageBandHeight = image.progress.bottom - image.progress.top;
    CHECK(imageBandHeight >= 14);
    CHECK(imageBandHeight <= 720 * 5 / 100);
    CHECK(image.progress.top > 720 * 88 / 100);
    CHECK(image.progress.left == 0);
    CHECK(image.progress.right == 1280);
    // 多彩条（模块3）：也是满宽细条，但比模块1 更薄（实测 13px/918 = 1.42%），
    // 位置略低一点（92.27%），而且条下面还有两行右对齐小字。
    const int colorBarHeight = color.progress.bottom - color.progress.top;
    CHECK(colorBarHeight >= 6);
    CHECK(colorBarHeight <= 720 / 40);
    CHECK(color.progress.left == 0);
    CHECK(color.progress.right == 1280);
    CHECK(color.progress.top > 720 * 90 / 100);
    CHECK(color.caption.top > color.progress.bottom); // 快捷键提示在条下面
    CHECK(color.detail.top > color.caption.top);      // 时间行在提示行下面

    // 图片模块把标题压到下方：这正是「图占主体」的表现
    CHECK(image.title.top > 720 / 2);
}

TEST_CASE("presentation: 四格模块的条按百分比连续填充，当前段换色并带下划线")
{
    NoBackground background;
    PresentationModule* module = createPresentationModule("grid");
    const Layout rects = module->layout(1280, 720);
    const int barY = (rects.progress.top + rects.progress.bottom) / 2;
    const int barWidth = rects.progress.right - rects.progress.left;

    // 1) 填充宽度跟着百分比走（SC 实测：条是一条连续的，不是四格填色）
    const auto fillRatio = [&](int percent) -> int {
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        Scene scene = makeScene(percent);
        module->paint(canvas.dc(), scene, &background);
        int last = -1;
        for (int x = 0; x < barWidth; ++x)
        {
            const COLORREF color = canvas.at(x, barY);
            // 填充色是 Blue 分量高的那种，未填充是浅灰（三通道接近）
            if (GetBValue(color) > 200 && GetBValue(color) - GetRValue(color) > 150)
            {
                last = x;
            }
        }
        return (last + 1) * 100 / barWidth;
    };
    CHECK(fillRatio(0) == 0);
    CHECK(std::abs(fillRatio(50) - 50) <= 2);
    CHECK(std::abs(fillRatio(100) - 100) <= 1);

    // 2) 自身不铺底色：没背景图时整屏保持画布原值（透明，底色归页面）
    {
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        Scene scene = makeScene(40);
        module->paint(canvas.dc(), scene, &background);
        CHECK(canvas.at(10, 10) == 0);   // 左上角
        CHECK(canvas.at(640, 200) == 0); // 屏幕中部
    }

    // 3) 当前段标记会跟着 curStage 走：该段文字变高亮色，并在它下方压一条线
    const auto hotColumns = [&](int stage) -> int {
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        Scene scene = makeScene(60);
        scene.curStage = stage;
        module->paint(canvas.dc(), scene, &background);
        // 下划线所在行：贴着屏幕底边
        const int lineY = 720 - 2;
        int column = -1;
        for (int i = 0; i < 4; ++i)
        {
            const int left = 1280 * 809 / 10000 + i * (1280 / 4);
            const COLORREF color = canvas.at(left + 40, lineY);
            if (GetRValue(color) > 150 && GetGValue(color) < 180 && GetBValue(color) < 120)
            {
                column = i;
            }
        }
        return column;
    };
    for (int stage = 0; stage < 4; ++stage)
    {
        INFO(stage);
        CHECK(hotColumns(stage) == stage);
    }
}

TEST_CASE("presentation: 四格模块画出四段自己的标题与副标题")
{
    // SC 模块1 一屏有四个字块，四段的字来自 Text1~4_DM1_Tilte/Text。
    // 只画当前那段是不够的：另外三段也得有字，否则底部三条空缺。
    NoBackground background;
    Canvas canvas(1280, 720);
    REQUIRE(canvas.ok());
    Scene scene = makeScene(30);
    scene.stageTitles[0] = "开始信息";
    scene.stageTitles[1] = "安装系统";
    scene.stageTitles[2] = "注册组件";
    scene.stageTitles[3] = "完成安装";
    createPresentationModule("grid")->paint(canvas.dc(), scene, &background);

    const int titleBandTop = 720 * 9509 / 10000;
    const int titleBandBottom = 720 * 9760 / 10000;
    for (int i = 0; i < 4; ++i)
    {
        const int left = 1280 * 809 / 10000 + i * (1280 / 4) + 1280 * 165 / 10000;
        int ink = 0;
        for (int y = titleBandTop; y < titleBandBottom; ++y)
        {
            for (int x = left; x < left + 120 && x < 1280; ++x)
            {
                const COLORREF color = canvas.at(x, y);
                if (GetRValue(color) > 120 || GetGValue(color) > 120 || GetBValue(color) > 120)
                {
                    ++ink;
                }
            }
        }
        INFO(i);
        CHECK(ink > 20); // 这一段真画了字
    }
}

TEST_CASE("presentation: 多彩模块的条从暖色走到冷色")
{
    NoBackground background;
    PresentationModule* module = createPresentationModule("colorBar");
    Canvas canvas(1280, 720);
    REQUIRE(canvas.ok());

    module->paint(canvas.dc(), makeScene(100), &background);
    const Layout rects = module->layout(1280, 720);
    const int middle = (rects.progress.top + rects.progress.bottom) / 2;

    // 条左端是红橙（R 高 B 低），右端是蓝紫（B 高）
    const COLORREF left = canvas.at(rects.progress.left + 8, middle);
    const COLORREF right = canvas.at(rects.progress.right - 12, middle);
    CHECK(GetRValue(left) > GetBValue(left));
    CHECK(GetBValue(right) > GetRValue(right));
}

TEST_CASE("presentation: Aero 模块的填充段上半截比下半截亮")
{
    NoBackground background;
    PresentationModule* module = createPresentationModule("trueTrans");
    Canvas canvas(1280, 720);
    REQUIRE(canvas.ok());

    module->paint(canvas.dc(), makeScene(100), &background);
    const Layout rects = module->layout(1280, 720);
    const int x = rects.progress.left + 40;
    const COLORREF upper = canvas.at(x, rects.progress.top + 4);
    const int lowerY = rects.progress.bottom - 6;
    const COLORREF lower = canvas.at(x, lowerY);
    CHECK(GetBValue(upper) >= GetBValue(lower));
    CHECK(GetGValue(upper) > GetGValue(lower));
}

TEST_CASE("presentation: 图片模块的圆点跟着 curStage 变状态（完成/当前/未开始）")
{
    // SC 实测三种状态的颜色：已完成 (1,94,177) + 白勾、当前 白圆 + 蓝箭头、
    // 未开始 (99,121,139) + 白箭头。这里按 curStage = 2 逐点验。
    PresentationModule* module = createPresentationModule("image");
    Canvas canvas(1280, 720);
    REQUIRE(canvas.ok());
    NoBackground background;

    // 先铺页面那层渐变底：模块4 的带与圆点是**半透明**的，叠在什么底上
    // 出来的颜色就不同 —— 直接画在黑画布上会比真机暗一大截（实测踩过）
    paintDeployGradient(canvas.dc(), 1280, 720);
    Scene scene = makeScene(50);
    scene.curStage = 2;
    module->paint(canvas.dc(), scene, &background);

    const Layout rects = module->layout(1280, 720);
    const int mid = (rects.progress.top + rects.progress.bottom) / 2;
    const int radius = (rects.progress.bottom - rects.progress.top) / 2;
    const std::array<int, 4> centres = {178, 2494, 4968, 7527};
    const std::array<COLORREF, 4> expected = {
        RGB(1, 94, 177), RGB(1, 94, 177), RGB(255, 255, 255), RGB(99, 121, 139)
    };
    for (int i = 0; i < 4; ++i)
    {
        // 采样点要避开笔画：对勾从左边缘起笔、双箭头压在正中间，
        // 所以取「左上象限」（偏左 0.7R、偏上 0.5R）—— 那里一定是圆的底色。
        const int anchor = 1280 * centres[i] / 10000;
        const COLORREF pixel = canvas.at(anchor - radius * 7 / 10, mid - radius / 2);
        INFO("circle " << (i + 1) << " pixel=" << static_cast<int>(pixel));
        // 半透明叠色，±5 容差（渐变底在 1280×720 下与真机 1718×918 的采样点略有差异）
        const int diffR = std::abs(GetRValue(pixel) - GetRValue(expected[i]));
        const int diffG = std::abs(GetGValue(pixel) - GetGValue(expected[i]));
        const int diffB = std::abs(GetBValue(pixel) - GetBValue(expected[i]));
        CHECK(diffR <= 5);
        CHECK(diffG <= 5);
        CHECK(diffB <= 5);
    }
}

TEST_CASE("presentation: 图片模块自己不铺底，只在底部画那条四阶段带")
{
    PresentationModule* module = createPresentationModule("image");
    const Layout rects = module->layout(1280, 720);

    {
        // 给了背景图也不许盖：背景是 ScDeployBG（页面）的活，
        // 旧实现在这里铺图 + 下半压暗，真机上 SC 的 Scpicm 一件都不做
        SolidBackground background;
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        // 背景是页面先铺好的：这里手动铺一层红，再让模块画 —— 它不许盖掉
        const RECT full = {0, 0, 1280, 720};
        fillRectColor(canvas.dc(), full, RGB(200, 60, 60));
        module->paint(canvas.dc(), makeScene(50), &background);
        const COLORREF pixel = canvas.at(640, 720 * 30 / 100);
        CHECK(GetRValue(pixel) > 150);
        CHECK(GetRValue(pixel) > GetGValue(pixel));
    }

    {
        NoBackground background;
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        module->paint(canvas.dc(), makeScene(50), &background);
        // 没背景时页面给什么就是什么：模块自己在带以外一个像素都不许动
        const COLORREF pixel = canvas.at(640, 720 * 30 / 100);
        CHECK(GetRValue(pixel) < 60);
        CHECK(GetGValue(pixel) < 60);
    }

    {
        // 带本身必须画出来：在渐变底上，带中线处的颜色要落在实测的轨道色附近
        NoBackground background;
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        paintDeployGradient(canvas.dc(), 1280, 720);
        module->paint(canvas.dc(), makeScene(50), &background);
        const int bandY = (rects.progress.top + rects.progress.bottom) / 2;
        const COLORREF band = canvas.at(1280 - 40, bandY);
        // 实测未完成段（叠在渐变上）= RGB(33,59,83)，给 ±12 的余量
        const int bandR = GetRValue(band);
        const int bandG = GetGValue(band);
        const int bandB = GetBValue(band);
        CHECK(bandR >= 21);
        CHECK(bandR <= 45);
        CHECK(bandG >= 47);
        CHECK(bandG <= 71);
        CHECK(bandB >= 71);
        CHECK(bandB <= 95);
    }
}

TEST_CASE("presentation: 同一份状态在四个模块里画出的像素互不相同")
{
    NoBackground background;
    Scene scene = makeScene(60);
    const char* ids[4] = {"grid", "trueTrans", "colorBar", "image"};

    COLORREF samples[4] = {};
    for (int i = 0; i < 4; ++i)
    {
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        PresentationModule* module = createPresentationModule(ids[i]);
        module->paint(canvas.dc(), scene, &background);
        // 每个模块取自己那条进度条的中间：四格是满宽细条、Aero 是细条、
        // 多彩是厚条、图片是贴底细线 —— 这个点上四者颜色必然不同
        const Layout rects = module->layout(1280, 720);
        const int y = (rects.progress.top + rects.progress.bottom) / 2;
        samples[i] = canvas.at(760, y);
    }

    for (int i = 0; i < 4; ++i)
    {
        for (int j = i + 1; j < 4; ++j)
        {
            CHECK(samples[i] != samples[j]);
        }
    }
}

TEST_CASE("presentation: 每套模块自己的配色会盖掉模块默认色")
{
    // SC 的 Lab_DM1_ProBarColor / ProBarHotColor：用户填了就用填的，没填用模块默认。
    // 这条断言的目的是「配了真的生效」，而不是「字段存下来了」。
    const ModuleColor defaults = gridColors();
    Scene scene;
    scene.hasBarColor = false;
    scene.hasBarHotColor = false;
    const ModuleColor untouched = resolveColors(scene, defaults);
    CHECK(untouched.track == defaults.track);
    CHECK(untouched.fill == defaults.fill);

    scene.hasBarColor = true;
    scene.barColor = RGB(10, 20, 30);
    scene.hasBarHotColor = true;
    scene.barHotColor = RGB(40, 50, 60);
    const ModuleColor overridden = resolveColors(scene, defaults);
    CHECK(overridden.track == RGB(10, 20, 30));
    CHECK(overridden.fill == RGB(40, 50, 60));

    // 强调色同一条规则
    Scene hot;
    CHECK(resolveHotColor(hot, RGB(1, 2, 3)) == RGB(1, 2, 3));
    hot.hasFontHotColor = true;
    hot.fontHotColor = RGB(9, 8, 7);
    CHECK(resolveHotColor(hot, RGB(1, 2, 3)) == RGB(9, 8, 7));
}

TEST_CASE("presentation: Pictype 两组配色各五色，未知值不猜")
{
    // 文案逐字取自 SC 语言文件：Pictype1 = 四格图片[灰/蓝/红/绿/橙]，
    // Pictype2 = 流星进度[蓝/橙/绿/红/紫]
    const char* const kGrid[] = {
        "Pictype1_Default", "Pictype1_blue", "Pictype1_Red", "Pictype1_green", "Pictype1_Orange"
    };
    const char* const kMeteor[] = {
        "Pictype2_blue", "Pictype2_Orange", "Pictype2_green", "Pictype2_Red", "Pictype2_purple"
    };
    for (const char* id : kGrid)
    {
        COLORREF color = 0;
        INFO(id);
        CHECK(picTypeColor(id, color));
    }
    for (const char* id : kMeteor)
    {
        COLORREF color = 0;
        INFO(id);
        CHECK(picTypeColor(id, color));
    }
    // 两组不能撞色：撞了就等于「选哪组都一样」
    COLORREF blue1 = 0;
    COLORREF blue2 = 0;
    REQUIRE(picTypeColor("Pictype1_blue", blue1));
    REQUIRE(picTypeColor("Pictype2_blue", blue2));
    CHECK(blue1 != blue2);

    COLORREF unknown = 0;
    CHECK_FALSE(picTypeColor("Pictype9_pink", unknown));
    CHECK_FALSE(picTypeColor("", unknown));
}

TEST_CASE("presentation: 进度条三种样式画出的像素互不相同")
{
    // 直角 / 圆角 / 自定义：圆角会在四个角上留出底色，所以角像素必然不同。
    // 这里不验图，只验「三种样式不是同一笔」。
    Canvas flat(320, 120);
    Canvas round(320, 120);
    REQUIRE(flat.ok());
    REQUIRE(round.ok());

    Scene scene;
    scene.width = 320;
    scene.height = 120;
    scene.percent = 60;
    scene.barStyle = 0;
    createPresentationModule("colorBar")->paint(flat.dc(), scene, nullptr);
    scene.barStyle = 1;
    createPresentationModule("colorBar")->paint(round.dc(), scene, nullptr);

    // 逐像素比：圆角样式把四个角切掉了，所以两张画布一定有差异。
    // 不钉死某个坐标 —— 版面比例随宽高算，钉死坐标的断言改一次版面就假红。
    int differing = 0;
    for (int y = 0; y < 120; ++y)
    {
        for (int x = 0; x < 320; ++x)
        {
            if (flat.at(x, y) != round.at(x, y))
            {
                ++differing;
            }
        }
    }
    INFO("different pixels: " << differing);
    CHECK(differing > 0);
}

TEST_CASE("presentation: 时间栏三个开关各自独立，计时与已用时间不重复印同一个数字")
{
    // 都不开 = 一行都没有
    CHECK(osp::deploy::composeTimeLine(false, false, false, "01:05", "12:34:56").empty());

    // 只开安装计时（SC 的模块1页）：裸 mm:ss，没有前缀
    CHECK(osp::deploy::composeTimeLine(true, false, false, "01:05", "12:34:56") == "01:05");

    // 只开已用时间（SC 的模块2页）
    CHECK(osp::deploy::composeTimeLine(false, true, false, "01:05", "12:34:56") == "已用时间:01:05");

    // 只开系统时间
    CHECK(osp::deploy::composeTimeLine(false, false, true, "01:05", "12:34:56") == "系统时间:12:34:56");

    // 三个都开：计时和已用时间是同一个计数器，只留带标签的那条
    CHECK(
        osp::deploy::composeTimeLine(true, true, true, "01:05", "12:34:56") ==
        "系统时间:12:34:56  已用时间:01:05"
    );

    // 文本还没算出来（空串）时不能凭空冒出一个标签
    CHECK(osp::deploy::composeTimeLine(false, true, true, "", "") == "");
    CHECK(osp::deploy::composeTimeLine(true, true, false, "01:05", "") == "已用时间:01:05");
}

TEST_CASE("presentation: 快捷键提示行按 SC 的 Lab_HotKeyinfo 样子拼")
{
    const std::vector<std::string> keys = {"F1", "F2", "F3"};
    // scset.ini 里 [ScColourPb.exe] 的 Hotkey1tip 就是带前缀的整条文案
    // （实测 ini：Hotkey1tip=F1:任务管理器），模块只负责把它们 join 起来。
    const std::vector<std::string> tips = {"F1:任务管理器", "F2:设备管理器", "F3:命令提示符"};
    CHECK(osp::deploy::composeHotkeyHint(keys, tips) == "F1:任务管理器 F2:设备管理器 F3:命令提示符");

    // 文案里没写按键名时也不替用户补：SC 的提示栏就是照抄这段文字，
    // 补一次会变成「F1:F1任务管理器」（这个坑是实测帧上发现的）
    CHECK(
        osp::deploy::composeHotkeyHint(keys, {"任务管理器", "设备管理器", "命令提示符"}) ==
        "任务管理器 设备管理器 命令提示符"
    );

    // 空槽跳过；填了键没填文案时用按键名兜底，不能让那一槽凭空消失
    CHECK(osp::deploy::composeHotkeyHint({"F1", "F2"}, {"F1:任务管理器", ""}) == "F1:任务管理器 F2");
    CHECK(osp::deploy::composeHotkeyHint({}, {}).empty());
    CHECK(osp::deploy::composeHotkeyHint({"", ""}, {"甲", "乙"}).empty());
}

TEST_CASE("presentation: 快捷键名只认 F1..F12，认不出不注册")
{
    CHECK(osp::deploy::vkFromKeyName("F1") == VK_F1);
    CHECK(osp::deploy::vkFromKeyName("f1") == VK_F1);
    CHECK(osp::deploy::vkFromKeyName("F12") == VK_F12);
    // 越界与乱写一律 0：0 是「不注册」，不能当成 VK_LBUTTON 之类
    CHECK(osp::deploy::vkFromKeyName("F0") == 0);
    CHECK(osp::deploy::vkFromKeyName("F13") == 0);
    CHECK(osp::deploy::vkFromKeyName("") == 0);
    CHECK(osp::deploy::vkFromKeyName("Ctrl+F1") == 0);
    CHECK(osp::deploy::vkFromKeyName("A") == 0);
}
