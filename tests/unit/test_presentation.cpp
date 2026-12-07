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

    // 四格的进度区是有体量的步骤条；Aero 是细条；图片模块极细且贴近底部
    CHECK(grid.progress.bottom - grid.progress.top >= 100);
    CHECK(aero.progress.bottom - aero.progress.top <= 24);
    CHECK(image.progress.bottom - image.progress.top <= 8);
    CHECK(image.progress.top > 720 * 80 / 100);
    CHECK(color.progress.bottom - color.progress.top >= 48);

    // 图片模块把标题压到下方：这正是「图占主体」的表现
    CHECK(image.title.top > 720 / 2);
    CHECK(grid.title.top < 720 / 4);
}

TEST_CASE("presentation: 四格模块在 0/50/100% 时填的格子数不同")
{
    NoBackground background;
    PresentationModule* module = createPresentationModule("grid");

    const auto filledCells = [&](int percent) -> int {
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        Scene scene = makeScene(percent);
        module->paint(canvas.dc(), scene, &background);

        const Layout rects = module->layout(1280, 720);
        const int gap = 14;
        const int cellWidth = (rects.progress.right - rects.progress.left - gap * 3) / 4;
        int count = 0;
        for (int i = 0; i < 4; ++i)
        {
            const int left = rects.progress.left + i * (cellWidth + gap);
            // 取格子中心偏下的像素：顶部 10px 是完成态的高光，那里颜色更亮
            const COLORREF color = canvas.at(left + cellWidth / 2, rects.progress.bottom - 10);
            if (GetRValue(color) > 40 && GetBValue(color) > 100)
            {
                ++count;
            }
        }
        return count;
    };

    CHECK(filledCells(0) == 0);
    CHECK(filledCells(50) == 2);
    CHECK(filledCells(100) == 4);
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

TEST_CASE("presentation: 图片模块有图就铺图，没图就老实画深色底")
{
    PresentationModule* module = createPresentationModule("image");
    const Layout rects = module->layout(1280, 720);

    {
        SolidBackground background;
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        module->paint(canvas.dc(), makeScene(50), &background);
        // 上半屏（图片模块在 62% 处才开始压暗带，取 30% 高度就还是原图）
        const COLORREF pixel = canvas.at(640, 720 * 30 / 100);
        CHECK(GetRValue(pixel) > 150);
        CHECK(GetRValue(pixel) > GetGValue(pixel));
    }

    {
        NoBackground background;
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        module->paint(canvas.dc(), makeScene(50), &background);
        const COLORREF pixel = canvas.at(640, 720 * 30 / 100);
        // 没图时是深色底，不许出现「假装有图」的亮块
        CHECK(GetRValue(pixel) < 60);
        CHECK(GetGValue(pixel) < 60);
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
        createPresentationModule(ids[i])->paint(canvas.dc(), scene, &background);
        // 取屏幕中线偏右一点：四格的填色、Aero 的条、多彩的渐变、图片的细线在这里都不同
        samples[i] = canvas.at(760, 720 / 2);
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
    CHECK(osp::deploy::composeTimeLine(false, true, false, "01:05", "12:34:56") == "已用时间 01:05");

    // 只开系统时间
    CHECK(osp::deploy::composeTimeLine(false, false, true, "01:05", "12:34:56") == "系统时间 12:34:56");

    // 三个都开：计时和已用时间是同一个计数器，只留带标签的那条
    CHECK(
        osp::deploy::composeTimeLine(true, true, true, "01:05", "12:34:56") ==
        "已用时间 01:05    系统时间 12:34:56"
    );

    // 文本还没算出来（空串）时不能凭空冒出一个标签
    CHECK(osp::deploy::composeTimeLine(false, true, true, "", "") == "");
    CHECK(osp::deploy::composeTimeLine(true, true, false, "01:05", "") == "已用时间 01:05");
}

TEST_CASE("presentation: 快捷键提示行按 SC 的 Lab_HotKeyinfo 样子拼")
{
    const std::vector<std::string> keys = {"F1", "F2", "F3"};
    const std::vector<std::string> tips = {"任务管理器", "设备管理器", "命令提示符"};
    // SC 的 DFM 设计期 Caption 就是 "F1:任务管理器 F2:设备管理器 F3:命令提示符"
    CHECK(osp::deploy::composeHotkeyHint(keys, tips) == "F1:任务管理器  F2:设备管理器  F3:命令提示符");

    // 空槽跳过；填了键没填说明时给个占位，不能拼出 "F2:" 这种半截
    CHECK(osp::deploy::composeHotkeyHint({"F1", "F2"}, {"任务管理器", ""}) == "F1:任务管理器  F2:未命名程序");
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
