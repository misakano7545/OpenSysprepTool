// M10：INI 解析与 OEM 档案的单元测试
//
// 这里覆盖两件容易出错的事：
//   1. 编码 —— SC 的 .ini 是 GBK，本项目内部一律 UTF-8
//   2. 品牌匹配 —— BIOS 里的厂商名与 SC 目录名往往不完全一致

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <windows.h>

#include "core/ini.hpp"
#include "core/oem.hpp"

using namespace osp;

namespace {

// GBK 编码的「宏碁」二字（D6 D0 CE C4 是「中文」，这里用真实字节更省事：
// 直接用 GBK 的「宏碁」= BA EA E8 B7）。为避免手写字节出错，
// 测试只在需要时用 CP_ACP 无法构造的场景，一律用 ASCII + UTF-8 文本覆盖结构，
// 单独的编码用例见 decodeToUtf8。
const std::string kUtf8Text = "[Support]\r\n"
                              "Url=http://example.com\r\n"
                              "Tel=400-000-0000\r\n"
                              "Stime=7*24\r\n"
                              "[General_CHS]\r\n"
                              "Manufacturer=示例厂商（中国）\r\n"
                              "Model=示例系列电脑\r\n"
                              "[General_EN]\r\n"
                              "Manufacturer=Example\r\n"
                              "Model=Example Series\r\n";

} // namespace

TEST_CASE("INI：节、键值、注释与引号都按 TIniFile 的规矩来")
{
    const std::string text = "; 开头注释\r\n"
                             "# 另一种注释\r\n"
                             "\r\n"
                             "[Section]\r\n"
                             "Plain=value\r\n"
                             "Spaced =  去掉两侧空白  \r\n"
                             "Quoted=\"带引号的值\"\r\n"
                             "WithEquals=a=b=c\r\n"
                             "\r\n"
                             "[Second]\r\n"
                             "Only=1\r\n";

    const ini::Document doc = ini::parse(text);
    REQUIRE(doc.ok);
    CHECK(doc.get("Section", "Plain") == "value");
    CHECK(doc.get("Section", "Spaced") == "去掉两侧空白");
    CHECK(doc.get("Section", "Quoted") == "带引号的值");
    // 只按第一个 '=' 切分，值里的 '=' 保留
    CHECK(doc.get("Section", "WithEquals") == "a=b=c");
    CHECK(doc.get("Second", "Only") == "1");
    CHECK(doc.get("Second", "Missing", "fallback") == "fallback");

    const std::vector<std::string> sections = doc.sections();
    REQUIRE(sections.size() == 2);
    CHECK(sections[0] == "Section");
    CHECK(sections[1] == "Second");
}

TEST_CASE("INI：无键行不丢——SC 的 nt5.ini 里 [Version] 第一行就是光秃秃的产品名")
{
    const std::string text = "[Version]\r\n"
                             "Microsoft Windows XP Professional\r\n"
                             "WinVer=5.01\r\n"
                             "[General]\r\n"
                             "Manufacturer=ACER\r\n";

    const ini::Document doc = ini::parse(text);
    REQUIRE(doc.ok);
    const std::vector<ini::Entry> version = doc.inSection("Version");
    REQUIRE(version.size() == 2);
    CHECK(version[0].key.empty());
    CHECK(version[0].value == "Microsoft Windows XP Professional");
    CHECK(version[1].key == "WinVer");
    CHECK(doc.get("General", "Manufacturer") == "ACER");
}

TEST_CASE("INI：编码判定——UTF-8 BOM / 合法 UTF-8 / GBK 都转成 UTF-8")
{
    // 合法 UTF-8 原样返回
    CHECK(ini::decodeToUtf8("纯 UTF-8 文本") == "纯 UTF-8 文本");

    // UTF-8 BOM 去掉
    const std::string withBom = std::string("\xEF\xBB\xBF") + "带 BOM";
    CHECK(ini::decodeToUtf8(withBom) == "带 BOM");

    // GBK：D6 D0 CE C4 是「中文」。它不是合法 UTF-8，而 SC 的 .ini 全是 GBK，
    // 所以必须按 936 解 —— **与本机 ANSI 代码页无关**。曾经用 CP_ACP 兜底，
    // 结果在 ACP=1252 的 CI runner 上解成乱码（ACER£¨ºê³ž£©）。
    const std::string gbk("\xD6\xD0\xCE\xC4", 4);
    CHECK(ini::decodeToUtf8(gbk) == "中文");

    // UTF-16LE + BOM
    std::string utf16 = "\xFF\xFE";
    for (char ch : std::string("A中"))
    {
        (void)ch;
    }
    const wchar_t sample[] = L"AB";
    for (int i = 0; i < 2; ++i)
    {
        const wchar_t w = sample[i];
        utf16.push_back(static_cast<char>(w & 0xFF));
        utf16.push_back(static_cast<char>((w >> 8) & 0xFF));
    }
    CHECK(ini::decodeToUtf8(utf16) == "AB");
}

TEST_CASE("OEM：nt6.ini 按语言取 General_CHS / General_EN，nt5 回退 General")
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "ospt-oem-unit";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path nt6 = dir / "nt6.ini";
    {
        std::ofstream out(nt6, std::ios::binary | std::ios::trunc);
        out << kUtf8Text;
    }

    const oem::LoadResult chs = oem::loadIni(reinterpret_cast<const char*>(nt6.u8string().c_str()), "CHS");
    REQUIRE(chs.ok);
    CHECK(chs.profile.manufacturer == "示例厂商（中国）");
    CHECK(chs.profile.model == "示例系列电脑");
    CHECK(chs.profile.supportUrl == "http://example.com");
    CHECK(chs.profile.supportPhone == "400-000-0000");
    CHECK(chs.profile.supportHours == "7*24");
    CHECK(chs.profile.source.find("General_CHS") != std::string::npos);

    const oem::LoadResult en = oem::loadIni(reinterpret_cast<const char*>(nt6.u8string().c_str()), "EN");
    REQUIRE(en.ok);
    CHECK(en.profile.manufacturer == "Example");
    CHECK(en.profile.model == "Example Series");
    CHECK(en.profile.source.find("General_EN") != std::string::npos);

    // nt5 只有 [General]
    const std::filesystem::path nt5 = dir / "nt5.ini";
    {
        std::ofstream out(nt5, std::ios::binary | std::ios::trunc);
        out << "[Version]\r\nMicrosoft Windows XP Professional\r\nWinVer=5.01\r\n"
               "[General]\r\nManufacturer=ACER\r\nModel=ACER Series\r\n"
               "[Support Information]\r\nLine1=\"Tel:123\"\r\n";
    }
    const oem::LoadResult legacy = oem::loadIni(reinterpret_cast<const char*>(nt5.u8string().c_str()), "CHS");
    REQUIRE(legacy.ok);
    CHECK(legacy.profile.manufacturer == "ACER");
    CHECK(legacy.profile.model == "ACER Series");
    CHECK(legacy.profile.source.find("General") != std::string::npos);
}

TEST_CASE("OEM：一份没有任何字段的 ini 必须报错，而不是当作成功")
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "ospt-oem-unit";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path empty = dir / "empty.ini";
    {
        std::ofstream out(empty, std::ios::binary | std::ios::trunc);
        out << "[Other]\r\nNothing=1\r\n";
    }
    const oem::LoadResult result =
        oem::loadIni(reinterpret_cast<const char*>(empty.u8string().c_str()), "CHS");
    CHECK_FALSE(result.ok);
    CHECK(!result.error.empty());

    const oem::Profile profile;
    CHECK_FALSE(oem::hasContent(profile));
}

TEST_CASE("OEM：品牌目录匹配忽略大小写，且不因目录顺序而漂移")
{
    // 造一个品牌目录：目录名 seewo，BIOS 厂商 SEEWO —— 大小写不同也要命中
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "ospt-oem-skin";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "seewo", ec);
    std::filesystem::create_directories(root / "Other", ec);
    {
        std::ofstream out(root / "seewo" / "nt6.ini", std::ios::binary | std::ios::trunc);
        out << kUtf8Text;
    }
    {
        std::ofstream out(root / "Other" / "nt6.ini", std::ios::binary | std::ios::trunc);
        out << "[General_CHS]\r\nManufacturer=别的厂商\r\n";
    }

    oem::BiosInfo bios;
    bios.ok = true;
    bios.manufacturer = "SEEWO";
    bios.productName = "D1530";

    const std::string rootUtf8 = reinterpret_cast<const char*>(root.u8string().c_str());
    const oem::DetectResult hit = oem::detectFromSkinDir(rootUtf8, bios, "CHS");
    REQUIRE(hit.ok);
    CHECK(hit.brand == "seewo");
    CHECK(hit.profile.manufacturer == "示例厂商（中国）");

    // 匹配不上时给出原因，而不是静默返回空
    bios.manufacturer = "NoSuchBrand";
    const oem::DetectResult miss = oem::detectFromSkinDir(rootUtf8, bios, "CHS");
    CHECK_FALSE(miss.ok);
    CHECK(!miss.error.empty());
    CHECK(miss.tried.size() == 2);
}

TEST_CASE("OEM：没有 ini 时用 BIOS 字段兜底，且 supportProvider 跟随厂商")
{
    oem::BiosInfo bios;
    bios.ok = true;
    bios.manufacturer = "LENOVO";
    bios.productName = "20UD";
    const oem::Profile profile = oem::fromBios(bios);
    CHECK(profile.manufacturer == "LENOVO");
    CHECK(profile.model == "20UD");
    CHECK(profile.supportProvider == "LENOVO");
    CHECK(oem::hasContent(profile));

    // BIOS 读不到时什么都不填
    oem::BiosInfo failed;
    failed.ok = false;
    CHECK_FALSE(oem::hasContent(oem::fromBios(failed)));
}

// ---------------------------------------------------------------- 厂商图片（Lab_OemLogo）

namespace {

// 造一个真 BMP：24 位、不压缩。落点验证必须用真文件 —— 用假字节的话
// readBmpInfo 那一步就是在测自己编的头。
std::string pathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

void writeBmp(const std::filesystem::path& path, int width, int height)
{
    const int rowBytes = ((width * 3 + 3) / 4) * 4;
    const int pixelBytes = rowBytes * height;
    std::string data;
    data.reserve(static_cast<std::size_t>(54 + pixelBytes));
    auto push32 = [&data](unsigned int value) {
        for (int i = 0; i < 4; ++i)
        {
            data.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
        }
    };
    auto push16 = [&data](unsigned int value) {
        for (int i = 0; i < 2; ++i)
        {
            data.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
        }
    };
    data += "BM";
    push32(static_cast<unsigned int>(54 + pixelBytes));
    push16(0);
    push16(0);
    push32(54);
    push32(40);
    push32(static_cast<unsigned int>(width));
    push32(static_cast<unsigned int>(height));
    push16(1);
    push16(24);
    push32(0);
    push32(static_cast<unsigned int>(pixelBytes));
    push32(2835);
    push32(2835);
    push32(0);
    push32(0);
    data.append(static_cast<std::size_t>(pixelBytes), '\x40');
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::filesystem::path makeLogoDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

win7::OsVersion osVersionOf(unsigned int major, unsigned int minor)
{
    win7::OsVersion version;
    version.major = major;
    version.minor = minor;
    version.queriedFromNt = true;
    return version;
}

} // namespace

TEST_CASE("oem 厂商图片：落点按目标系统代次分三路")
{
    const std::string root = "C:\\Image";
    // Win7 / 8 / 8.1：%windir%\\Web\\Oemlogo.bmp + OEMInformation\\Logo
    for (const auto& pair : {std::pair<unsigned, unsigned>{6, 1}, {6, 2}, {6, 3}})
    {
        const oem::LogoPlan plan = oem::planLogo(root, osVersionOf(pair.first, pair.second));
        CHECK(plan.applicable);
        CHECK_FALSE(plan.nt5);
        CHECK(plan.imagePath == "C:\\Image\\Web\\Oemlogo.bmp");
        CHECK(plan.registryValue == plan.imagePath);
        CHECK(plan.oemInfoPath.empty());
    }
    // XP / 2003：system32\\Oemlogo.bmp + oeminfo.ini，没有注册表值
    {
        const oem::LogoPlan plan = oem::planLogo(root, osVersionOf(5, 1));
        CHECK(plan.applicable);
        CHECK(plan.nt5);
        CHECK(plan.imagePath == "C:\\Image\\system32\\Oemlogo.bmp");
        CHECK(plan.oemInfoPath == "C:\\Image\\system32\\oeminfo.ini");
        CHECK(plan.registryValue.empty());
    }
    // Win10 起不显示：明确不适用，并说明原因（不许静默）
    {
        const oem::LogoPlan plan = oem::planLogo(root, osVersionOf(10, 0));
        CHECK_FALSE(plan.applicable);
        CHECK(plan.reason.find("系统属性") != std::string::npos);
    }
    // 正斜杠的根也要拼成反斜杠（命令行里很常见）
    {
        const oem::LogoPlan plan = oem::planLogo("D:/Mount", osVersionOf(6, 1));
        CHECK(plan.imagePath == "D:\\Mount\\Web\\Oemlogo.bmp");
    }
}

TEST_CASE("oem 厂商图片：真文件铺到落点，不是 BMP 要拒绝")
{
    const std::filesystem::path dir = makeLogoDir("osp-oem-logo");
    const std::filesystem::path source = dir / L"logo.bmp";
    writeBmp(source, 120, 120);
    const std::filesystem::path root = dir / L"image";
    std::error_code ec;
    std::filesystem::create_directories(root, ec);

    int width = 0;
    int height = 0;
    int bits = 0;
    std::string error;
    REQUIRE(oem::readBmpInfo(pathUtf8(source), width, height, bits, error));
    CHECK(width == 120);
    CHECK(height == 120);
    CHECK(bits == 24);

    oem::LogoDeployOptions options;
    options.sourcePath = pathUtf8(source);
    options.systemRoot = pathUtf8(root);
    options.os = osVersionOf(6, 1);
    options.applyRegistry = false; // 单测绝不碰这台机器的 HKLM
    const oem::LogoDeployResult result = oem::deployLogo(options);
    REQUIRE(result.ok);
    CHECK_FALSE(result.skipped);
    CHECK(result.deployedPath == pathUtf8(root / L"Web" / L"Oemlogo.bmp"));
    CHECK(std::filesystem::exists(root / L"Web" / L"Oemlogo.bmp"));
    // 复制必须读回核对过大小，日志里要有这一句
    bool verified = false;
    for (const std::string& line : result.log)
    {
        if (line.find("读回大小一致") != std::string::npos)
        {
            verified = true;
        }
    }
    CHECK(verified);

    // 不是 BMP：拒绝，并说清系统属性只认 .bmp
    const std::filesystem::path textFile = dir / L"notabmp.txt";
    {
        std::ofstream out(textFile, std::ios::binary);
        out << "this is not a bitmap";
    }
    oem::LogoDeployOptions bad = options;
    bad.sourcePath = pathUtf8(textFile);
    const oem::LogoDeployResult rejected = oem::deployLogo(bad);
    CHECK_FALSE(rejected.ok);
    CHECK(rejected.reason.find("BMP") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root / L"Web" / L"Oemlogo.bmp.bak"));

    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("oem 厂商图片：NT5 走 oeminfo.ini，Win10 一个字节都不写")
{
    const std::filesystem::path dir = makeLogoDir("osp-oem-logo-nt5");
    const std::filesystem::path source = dir / L"logo.bmp";
    writeBmp(source, 180, 114);
    const std::filesystem::path root = dir / L"image";
    std::error_code ec;
    std::filesystem::create_directories(root, ec);

    oem::LogoDeployOptions options;
    options.sourcePath = pathUtf8(source);
    options.systemRoot = pathUtf8(root);
    options.os = osVersionOf(5, 1);
    options.manufacturer = "示例厂商";
    options.model = "示例型号";
    options.supportLines = {"服务电话：400-000-0000", "服务时间：7*24"};
    const oem::LogoDeployResult result = oem::deployLogo(options);
    REQUIRE(result.ok);
    CHECK(std::filesystem::exists(root / L"system32" / L"Oemlogo.bmp"));
    REQUIRE(std::filesystem::exists(root / L"system32" / L"oeminfo.ini"));
    std::ifstream in(root / L"system32" / L"oeminfo.ini", std::ios::binary);
    const std::string ini((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(ini.find("[General]") != std::string::npos);
    CHECK(ini.find("Manufacturer=示例厂商") != std::string::npos);
    CHECK(ini.find("Model=示例型号") != std::string::npos);
    CHECK(ini.find("[Support Information]") != std::string::npos);
    CHECK(ini.find("Line1=服务电话：400-000-0000") != std::string::npos);
    CHECK(ini.find("Line2=服务时间：7*24") != std::string::npos);

    // Win10：跳过，且一个文件都不留
    const std::filesystem::path root10 = dir / L"image10";
    std::filesystem::create_directories(root10, ec);
    oem::LogoDeployOptions modern = options;
    modern.systemRoot = pathUtf8(root10);
    modern.os = osVersionOf(10, 0);
    const oem::LogoDeployResult skipped = oem::deployLogo(modern);
    CHECK(skipped.ok);
    CHECK(skipped.skipped);
    CHECK(skipped.reason.find("系统属性") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root10 / L"Web"));

    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("oem 厂商图片：没配图就是 skipped，不报错")
{
    oem::LogoDeployOptions options;
    options.os = osVersionOf(6, 1);
    const oem::LogoDeployResult result = oem::deployLogo(options);
    CHECK(result.ok);
    CHECK(result.skipped);
    CHECK(result.deployedPath.empty());
}

TEST_CASE("oem 厂商图片：[Link] 段写菜单名称与说明（SC 读回来填界面）")
{
    const std::string ini = oem::buildOemInfoIni("厂商", "型号", {"服务电话：123"}, "示例技术支持", "点这里");
    CHECK(ini.find("[Link]") != std::string::npos);
    CHECK(ini.find("Info=示例技术支持") != std::string::npos);
    CHECK(ini.find("InfoTip=点这里") != std::string::npos);
    // 空值不写空行
    const std::string bare = oem::buildOemInfoIni("厂商", "型号", {});
    CHECK(bare.find("[Link]") == std::string::npos);
}

// ---------------------------------------------------------------- 预设品牌标识 / 预览

namespace {

void writeTextFile(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

TEST_CASE("oem 预设品牌：列目录里的品牌，没有 ini 的子目录不算")
{
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "osp-oem-brands";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / L"BrandB", ec);
    std::filesystem::create_directories(root / L"BrandA", ec);
    std::filesystem::create_directories(root / L"NoIni", ec); // 没有 ini，不该出现
    writeTextFile(
        root / L"BrandA" / L"nt6.ini",
        "[Support]\r\nUrl=http://a.example\r\nTel=400-111-1111\r\n"
        "[General_CHS]\r\nManufacturer=品牌甲\r\nModel=型号甲\r\n"
    );
    writeTextFile(root / L"BrandB" / L"nt5.ini", "[General]\r\nManufacturer=品牌乙\r\n");

    std::string error;
    const std::vector<oem::BrandProfile> brands = oem::listBrandProfiles(pathUtf8(root), error);
    REQUIRE(brands.size() == 2);
    CHECK(error.empty());
    // 排序稳定：BrandA 在 BrandB 前
    CHECK(brands[0].brand == "BrandA");
    CHECK(brands[0].manufacturer == "品牌甲");
    CHECK(brands[0].iniPath.find("nt6.ini") != std::string::npos);
    CHECK(brands[1].brand == "BrandB");
    CHECK(brands[1].iniPath.find("nt5.ini") != std::string::npos);

    // 空目录：给 error，不抛
    const std::filesystem::path empty = root / L"Empty";
    std::filesystem::create_directories(empty, ec);
    error.clear();
    CHECK(oem::listBrandProfiles(pathUtf8(empty), error).empty());
    CHECK(error.find("没有可用的品牌档案") != std::string::npos);

    // 目录不存在：同样只是 error
    error.clear();
    CHECK(oem::listBrandProfiles(pathUtf8(root / L"nope"), error).empty());
    CHECK(error.find("不存在") != std::string::npos);

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("oem 预设品牌：套用档案只动那几张表，不冲掉图片与开始菜单")
{
    config::OemSettings oem;
    oem.logo = "C:\\brand.bmp";
    oem.ieTitle = "定制浏览器";
    oem.menuName = "技术支持";
    oem.menuIcon = "C:\\link.ico";

    oem::Profile profile;
    profile.manufacturer = "品牌甲";
    profile.model = "型号甲";
    profile.supportPhone = "400-111-1111";
    profile.source = "X.ini（[General_CHS]）";
    oem::applyProfileToOem(profile, oem);

    CHECK(oem.manufacturer == "品牌甲");
    CHECK(oem.model == "型号甲");
    CHECK(oem.supportPhone == "400-111-1111");
    CHECK(oem.source == "X.ini（[General_CHS]）");
    // 用户自己的东西不该被换品牌冲掉
    CHECK(oem.logo == "C:\\brand.bmp");
    CHECK(oem.ieTitle == "定制浏览器");
    CHECK(oem.menuName == "技术支持");
    CHECK(oem.menuIcon == "C:\\link.ico");

    // 档案里没写的字段保持原值（不能被空串覆盖）
    config::OemSettings keep;
    keep.supportUrl = "http://keep.example";
    oem::Profile thin;
    thin.manufacturer = "只有厂商";
    oem::applyProfileToOem(thin, keep);
    CHECK(keep.manufacturer == "只有厂商");
    CHECK(keep.supportUrl == "http://keep.example");
}

TEST_CASE("oem 预览：逐项写出落点，全空时说清不生成")
{
    config::OemSettings empty;
    const std::string emptyText = oem::buildPreviewText(empty, std::string(), std::string());
    CHECK(emptyText.find("不会生成") != std::string::npos);

    config::OemSettings oem;
    oem.manufacturer = "品牌甲";
    oem.model = "型号甲";
    oem.ieTitle = "定制浏览器";
    oem.ieBottom = "内网";
    oem.menuName = "技术支持";
    oem.menuTip = "点这里";
    oem.menuAction = "https://example.invalid/help";
    const std::string text = oem::buildPreviewText(oem, "注册姓名甲", "注册单位甲");
    CHECK(text.find("品牌甲") != std::string::npos);
    CHECK(text.find("Window Title") != std::string::npos);
    CHECK(text.find("Zones\\3 的 DisplayName") != std::string::npos);
    CHECK(text.find("InitPropertyBag 的 Command") != std::string::npos);
    CHECK(text.find("RegisteredOwner") != std::string::npos);
    CHECK(text.find("注册单位甲") != std::string::npos);
    // 缺链接动作时要提前说「这一项不会出现」
    oem.menuAction.clear();
    const std::string missing = oem::buildPreviewText(oem, std::string(), std::string());
    CHECK(missing.find("目标机上这一项不会出现") != std::string::npos);
}