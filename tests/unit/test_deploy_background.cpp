// ScDeployBG 的等价物：品牌判定 + 背景是页面级图层
//
// 依据两处硬证据：
//   1) FUNO.exe（= ScDeployBG）里那张 49 条的硬编码 OEM 串表，字段是
//      Unknown / HUAWEI / Timi / Apple / … / eMachines，用来把 BIOS 厂商名归到品牌；
//   2) Scchs.sc 的 Lab_oemDeploy「遇品牌电脑则改变相应品牌部署图片」。
//
// 所以这里验两件事：品牌判定与 SC 表一致；背景图属于页面（所有模块都该看得见），
// 而不是只有 image 模块才有。

#include <doctest/doctest.h>

#include <windows.h>

#include <string>

#include "core/oem.hpp"
#include "core/presentation.hpp"

using namespace osp;

namespace {

class Canvas
{
public:
    Canvas(int width, int height) : width_(width), height_(height)
    {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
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
        return RGB(pixels[offset + 2], pixels[offset + 1], pixels[offset]);
    }

private:
    int width_ = 0;
    int height_ = 0;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_ = nullptr;
    void* bits_ = nullptr;
};

class NoBackground final : public deploy::BackgroundSource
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

} // namespace

// ---- 品牌判定：与 ScDeployBG 的 OEM 串表一致 ----

TEST_CASE("oem: SC 的品牌串表被完整搬到规则里（48 条，一条不少）")
{
    // 条数来自 FUNO.exe 里那张表的逐条清点（Unknown … eMachines 共 48 条）。
    // 写死数量是为了「少抄一条」能被测出来 —— 多加一条也要同步改这里。
    const std::vector<oem::BrandRule>& rules = oem::brandRules();
    CHECK(rules.size() == 48);

    // 抽查每条都非空，且 brand 是小写
    for (const oem::BrandRule& rule : rules)
    {
        CHECK(rule.brand != nullptr);
        CHECK(rule.needle != nullptr);
        CHECK(rule.source != nullptr);
        CHECK(std::string(rule.brand).find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos);
    }
}

TEST_CASE("oem: 同一品牌的多个别名归到同一个键")
{
    CHECK(oem::classifyBrandText("LENOVO") == "lenovo");
    CHECK(oem::classifyBrandText("Lenovo") == "lenovo");
    CHECK(oem::classifyBrandText("LEGEND") == "lenovo");

    CHECK(oem::classifyBrandText("HASEE") == "hasee");
    CHECK(oem::classifyBrandText("Hasee Computer Co.,Ltd.") == "hasee");
    CHECK(oem::classifyBrandText("Hasee") == "hasee");

    CHECK(oem::classifyBrandText("VMware, Inc.") == "vmware");
    CHECK(oem::classifyBrandText("VmWare") == "vmware");
    CHECK(oem::classifyBrandText("VirtualBox") == "virtualbox");
    CHECK(oem::classifyBrandText("innotek GmbH") == "virtualbox");

    CHECK(oem::classifyBrandText("Dell Inc.") == "dell");
    CHECK(oem::classifyBrandText("Hewlett-Packard") == "hp");
    CHECK(oem::classifyBrandText("ASUSTeK COMPUTER INC.") == "asus");
    CHECK(oem::classifyBrandText("Micro-Star International Co., Ltd.") == "msi");
    CHECK(oem::classifyBrandText("SAMSUNG ELECTRONICS CO., LTD.") == "samsung");
    CHECK(oem::classifyBrandText("Terrans Force") == "terrans");
    CHECK(oem::classifyBrandText("eMachines") == "emachines");
}

TEST_CASE("oem: 认不出的厂商回 unknown，大小写不影响判定")
{
    CHECK(oem::classifyBrandText("") == "unknown");
    CHECK(oem::classifyBrandText("To Be Filled By O.E.M.") == "unknown");
    CHECK(oem::classifyBrandText("Some Random Vendor") == "unknown");
    CHECK(oem::classifyBrandText("lenovo") == "lenovo");
    CHECK(oem::classifyBrandText("DELL INC.") == "dell");
}

TEST_CASE("oem: 厂商认不出时退到型号与版本，不直接放弃")
{
    oem::BiosInfo bios;
    bios.manufacturer = "To Be Filled By O.E.M.";
    bios.productName = "LENOVO ThinkCentre M920";
    CHECK(oem::classifyBrand(bios) == "lenovo");

    oem::BiosInfo versionOnly;
    versionOnly.manufacturer = "";
    versionOnly.productName = "";
    versionOnly.version = "HASEE Computer";
    CHECK(oem::classifyBrand(versionOnly) == "hasee");

    oem::BiosInfo nothing;
    CHECK(oem::classifyBrand(nothing) == "unknown");
}

// ---- 背景是页面级图层：四个模块都该看得见 ----

TEST_CASE("presentation: 有背景时页级模块不许再铺满屏实底（否则背景永远被盖住）")
{
    // 注意 trueTrans 不在这一组里：它不是「页」而是「窗」——SC 的 TrueTrans 是
    // 给窗体套 Aero 边框的独立进程（真机日志 [Deploy.Modular] ...TrueTrans.exe），
    // 所以它画的是自己的窗框与客户区，盖住背景是应该的。它在下面单独验。
    deploy::Scene scene;
    scene.width = 1280;
    scene.height = 720;
    scene.percent = 50;
    scene.doneTasks = 1;
    scene.totalTasks = 2;
    scene.hasBackground = true;

    NoBackground nothing;
    const char* ids[3] = {"grid", "colorBar", "image"};
    for (int i = 0; i < 3; ++i)
    {
        Canvas canvas(1280, 720);
        REQUIRE(canvas.ok());
        const RECT full = {0, 0, 1280, 720};
        deploy::fillRectColor(canvas.dc(), full, RGB(200, 60, 60));

        deploy::createPresentationModule(ids[i])->paint(canvas.dc(), scene, &nothing);

        // 上半屏必须还是背景原图（红）—— 一块实心暗带会把图整片盖掉
        const COLORREF top = canvas.at(640, 8);
        CHECK(GetRValue(top) > 150);
        CHECK(GetRValue(top) > GetGValue(top));

        // 这三个模块连下半屏都不许动（只画条和字，渐变底是 ScDeployBG 画的）
        const COLORREF mid = canvas.at(640, 300);
        CHECK(GetRValue(mid) == 200);
        CHECK(GetGValue(mid) == 60);
        const COLORREF low = canvas.at(300, 700);
        CHECK(GetRValue(low) == 200);
    }
}

TEST_CASE("presentation: Aero 模块是个有边框的小窗（标题栏 + 三个按钮 + 玻璃正文）")
{
    deploy::Scene scene;
    scene.width = 640;
    scene.height = 420;
    scene.percent = 50;
    scene.hasBackground = true;
    scene.stageTitle = "正在部署中";

    Canvas canvas(640, 420);
    REQUIRE(canvas.ok());
    const RECT full = {0, 0, 640, 420};
    deploy::fillRectColor(canvas.dc(), full, RGB(200, 60, 60)); // 模拟桌面/背景

    deploy::PresentationModule* module = deploy::createPresentationModule("trueTrans");
    REQUIRE(module != nullptr);
    CHECK(module->wantsFramedWindow());

    // 窗口比屏幕小、居中：这是「窗体」而不是「页」
    const RECT frame = module->windowRect(1920, 1080);
    CHECK(frame.right - frame.left < 1920);
    CHECK(frame.bottom - frame.top < 1080);
    CHECK((frame.left + frame.right) / 2 == 1920 / 2);
    CHECK((frame.top + frame.bottom) / 2 == 1080 / 2);

    module->paint(canvas.dc(), scene, nullptr);

    // 标题栏是浅玻璃蓝白（不是背景的红），且比正文更深一档
    const COLORREF caption = canvas.at(320, 12);
    const COLORREF body = canvas.at(320, 200);
    CHECK(GetBValue(caption) > GetRValue(caption));
    CHECK(GetBValue(body) > GetRValue(body));

    // 三个按钮在右上：每个按钮面上都有不是标题栏渐变的像素
    int drawn = 0;
    for (int k = 0; k < 3; ++k)
    {
        const int right = 640 - (8 + 28 * k);
        const int x = right - 26 / 2;
        const COLORREF pixel = canvas.at(x, 4 + 18 / 2);
        if (pixel != canvas.at(x, 12))
        {
            ++drawn;
        }
    }
    CHECK(drawn >= 2);

    // 外框 1px
    const COLORREF border = canvas.at(0, 100);
    CHECK(GetBValue(border) > GetGValue(border));
}

TEST_CASE("presentation: 没有背景时四格模块保持透底（底色由页面决定）")
{
    deploy::Scene scene;
    scene.width = 1280;
    scene.height = 720;
    scene.percent = 50;
    scene.hasBackground = false;

    NoBackground nothing;
    Canvas canvas(1280, 720);
    REQUIRE(canvas.ok());
    deploy::createPresentationModule("grid")->paint(canvas.dc(), scene, &nothing);

    // SC 的模块1 自己没有底：一帧里只有进度条和那几行字
    const COLORREF top = canvas.at(640, 8);
    CHECK(top == 0);
    const COLORREF mid = canvas.at(640, 360);
    CHECK(mid == 0);
    // 但条必须画出来（不然就成了「什么都没画」）
    const deploy::Layout bar = deploy::createPresentationModule("grid")->layout(1280, 720);
    CHECK(canvas.at(300, (bar.progress.top + bar.progress.bottom) / 2) != 0);
}
