// 工序 11：驱动包在线注入的计划层单元测试
//
// 这里只压纯计算部分（扫描 / 计数 / 落点 / 控制集重定向 / pnputil 命令行）。
// 真正写 HKLM 与 System32\drivers 的执行路径需要管理员权限，放在客机 E2E 里做
// （ospt --adjust-drivers --pack <目录> --execute），不在单测里碰注册表。

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/drvpack.hpp"

using namespace osp;

namespace {

std::filesystem::path makeTempDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void writeUtf16(const std::filesystem::path& path, const std::vector<std::string>& lines)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    const unsigned char bom[2] = {0xFF, 0xFE};
    out.write(reinterpret_cast<const char*>(bom), 2);
    for (const std::string& line : lines)
    {
        for (char ch : line)
        {
            if (static_cast<unsigned char>(ch) < 0x80)
            {
                out.put(ch);
                out.put('\0');
            }
        }
        out.put('\r');
        out.put('\0');
        out.put('\n');
        out.put('\0');
    }
}

void writeBinary(const std::filesystem::path& path, const std::string& data);

// 造一个只有 PE 头的「驱动文件」：drvpack 只读 Machine 字段判架构，不需要真驱动。
void writeSys(const std::filesystem::path& path, std::uint16_t machine)
{
    std::vector<std::uint8_t> data(0x200, 0);
    data[0] = 'M';
    data[1] = 'Z';
    const std::uint32_t peOffset = 0x80;
    data[0x3c] = static_cast<std::uint8_t>(peOffset & 0xFF);
    data[0x3d] = static_cast<std::uint8_t>((peOffset >> 8) & 0xFF);
    data[peOffset] = 'P';
    data[peOffset + 1] = 'E';
    data[peOffset + 4] = static_cast<std::uint8_t>(machine & 0xFF);
    data[peOffset + 5] = static_cast<std::uint8_t>((machine >> 8) & 0xFF);
    writeBinary(path, std::string(reinterpret_cast<const char*>(data.data()), data.size()));
}

void writeBinary(const std::filesystem::path& path, const std::string& data)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string pathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

// 造一个最小的 OpenSysprepDriver 骨架：srs/<厂>/<n>/{Drv.reg,drivers/*.sys}
void buildPackRoot(const std::filesystem::path& root)
{
    writeUtf16(
        root / "srs" / "Demo" / "1" / "Drv.reg",
        {
            "Windows Registry Editor Version 5.00",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Services\demo])",
            R"("Type"=dword:00000001)",
            R"("Start"=dword:00000000)",
            R"("ImagePath"=hex(2):73,00,79,00,73,00,74,00,65,00,6d,00,33,00,32,00,5c,00,64,00,72,00,69,00,76,00,65,00,72,00,73,00,5c,00,64,00,65,00,6d,00,6f,00,2e,00,73,00,79,00,73,00,00,00)",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\CriticalDeviceDatabase\PCI#VEN_1234&DEV_5678])",
            R"("ClassGUID"="{4D36E97B-E325-11CE-BFC1-08002BE10318}")",
            R"("Service"="demo")",
        }
    );
    writeSys(root / "srs" / "Demo" / "1" / "drivers" / "demo.sys", 0x014c); // i386
    writeUtf16(
        root / "srs" / "MS" / "Drv.reg",
        {
            "Windows Registry Editor Version 5.00",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Services\msdrv])",
            R"("Type"=dword:00000001)",
            R"("Start"=dword:00000001)",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\CriticalDeviceDatabase\PCI#VEN_9999&DEV_0001])",
            R"("Service"="msdrv")",
        }
    );
    writeSys(root / "srs" / "MS" / "drivers" / "msdrv.sys", 0x014c); // i386

    writeBinary(
        root / "vmd" / "intel" / "rstvmd" / "1.0" / "iaStorVD.inf", "[Version]\nSignature=\"$WINDOWS NT$\"\n"
    );
    writeBinary(root / "vmd" / "intel" / "rstvmd" / "1.0" / "iaStorVD.sys", std::string(16, 'V'));
}

} // namespace

TEST_CASE("扫描驱动包：厂商包与 MS 包都算进来，.sys 与注册表条目逐个计数")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-scan");
    buildPackRoot(root);

    const drvpack::Plan plan = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    REQUIRE(plan.ok);
    CHECK(plan.srsRoot == pathUtf8(root / "srs"));
    CHECK(plan.infRoot == pathUtf8(root / "vmd"));
    CHECK(plan.sysDrive == "C:\\FakeWindows");
    CHECK(plan.driversDir == "C:\\FakeWindows\\Windows\\System32\\drivers");

    CHECK(plan.packageCount == 2);    // Demo/1 + MS
    CHECK(plan.sysFileCount == 2);    // demo.sys + msdrv.sys
    CHECK(plan.serviceCount == 2);    // demo + msdrv
    CHECK(plan.cddCount == 2);        // 两条 CDD 硬件 ID
    CHECK(plan.infPackageCount == 1); // vmd 里的 iaStorVD.inf

    // 落点必须是真的 System32\drivers，不是 SysWOW64
    for (const srsinject::CopyOp& op : plan.copies)
    {
        CHECK(op.to.rfind("C:\\FakeWindows\\Windows\\System32\\drivers\\", 0) == 0);
    }
}

TEST_CASE("控制集重定向：Drv.reg 只写 001，现场有 001/002 就都要写")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-sets");
    buildPackRoot(root);

    const drvpack::Plan one = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    REQUIRE(one.ok);
    CHECK(one.serviceKeys == 2); // 2 个服务 × 1 个控制集
    CHECK(one.cddKeys == 2);

    const drvpack::Plan two = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001", "ControlSet002"},
        drvpack::TargetArch::X86
    );
    REQUIRE(two.ok);
    CHECK(two.serviceKeys == 4);
    CHECK(two.cddKeys == 4);

    std::size_t inSecond = 0;
    for (const drvpack::RegistryOp& op : two.regOps)
    {
        CHECK(op.apiPath.rfind("SYSTEM\\ControlSet00", 0) == 0);
        CHECK(op.displayPath.rfind("HKLM\\SYSTEM\\ControlSet00", 0) == 0);
        if (op.apiPath.find("ControlSet002") != std::string::npos)
        {
            ++inSecond;
        }
    }
    CHECK(inSecond == 4);
    CHECK(two.cddCount == 2); // 硬件 ID 去重后仍是 2 条
}

TEST_CASE("标准 INF 包：Win7 用 -i -a，Win8+ 用 /add-driver")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-inf");
    buildPackRoot(root);

    const drvpack::Plan plan = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    REQUIRE(plan.ok);
    REQUIRE(plan.packages.size() == 1);
    CHECK(plan.packages[0].inf.find("iaStorVD.inf") != std::string::npos);
    // 本机是 Win10，走新语法；命令行必须带 /install 与引号路径
    const std::string& line = plan.packages[0].commandLine;
    CHECK(line.find("pnputil") != std::string::npos);
    CHECK(line.find("\"") != std::string::npos);
    CHECK(line.find("iaStorVD.inf") != std::string::npos);
}

TEST_CASE("报告与 JSON：数字对得上，警告能带出来")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-report");
    buildPackRoot(root);

    drvpack::Plan plan = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    REQUIRE(plan.ok);
    plan.warnings.push_back("合成警告");

    const std::string text = drvpack::dryRunReport(plan);
    CHECK(text.find("0 个包 / 2 个 .sys") == std::string::npos); // 不是这个组合
    CHECK(text.find("2 / 2 / 2 / 2") != std::string::npos);      // 包/文件/服务/CDD
    CHECK(text.find("合成警告") != std::string::npos);

    const std::string json = drvpack::toJson(plan);
    CHECK(json.find("\"packageCount\"") != std::string::npos);
    CHECK(json.find("\"sysFileCount\"") != std::string::npos);
    CHECK(json.find("ControlSet001") != std::string::npos);
}

TEST_CASE("包目录不存在 / 什么都没有：给出明确错误而不是空计划")
{
    const drvpack::Plan missing = drvpack::plan(
        "C:\\NoSuchDriverPack_OSPT", "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    CHECK_FALSE(missing.ok);
    CHECK(missing.error.find("不存在") != std::string::npos);

    const std::filesystem::path empty = makeTempDir("osp-drvpack-empty");
    const drvpack::Plan nothing = drvpack::plan(
        pathUtf8(empty), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    CHECK_FALSE(nothing.ok);
    CHECK_FALSE(nothing.error.empty());
}

TEST_CASE("架构过滤：32 位驱动不能塞进 64 位系统（实测 0xc0000359）")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-arch");
    // 同一套包里一个 32 位驱动、一个 64 位驱动
    writeUtf16(
        root / "srs" / "Demo" / "1" / "Drv.reg",
        {
            "Windows Registry Editor Version 5.00",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Services\oldx86])",
            R"("Type"=dword:00000001)",
            R"("Start"=dword:00000000)",
            R"("ImagePath"="system32\drivers\oldx86.sys")",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\CriticalDeviceDatabase\PCI#VEN_AAAA&DEV_0001])",
            R"("Service"="oldx86")",
        }
    );
    writeSys(root / "srs" / "Demo" / "1" / "drivers" / "oldx86.sys", 0x014c);
    writeUtf16(
        root / "srs" / "Vendor2" / "Drv.reg",
        {
            "Windows Registry Editor Version 5.00",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Services\newx64])",
            R"("Type"=dword:00000001)",
            R"("Start"=dword:00000000)",
            R"("ImagePath"="system32\drivers\newx64.sys")",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\CriticalDeviceDatabase\PCI#VEN_BBBB&DEV_0002])",
            R"("Service"="newx64")",
        }
    );
    writeSys(root / "srs" / "Vendor2" / "drivers" / "newx64.sys", 0x8664);

    const drvpack::Plan x64 = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X64
    );
    REQUIRE(x64.ok);
    CHECK(x64.arch == drvpack::TargetArch::X64);
    REQUIRE(x64.copies.size() == 1);
    CHECK(x64.copies[0].to.find("newx64.sys") != std::string::npos);
    CHECK(x64.foreignSysFiles == 1);
    CHECK(x64.foreignServices == 1);
    // oldx86 的服务与 CDD 都不许注册
    for (const drvpack::RegistryOp& op : x64.regOps)
    {
        CHECK(op.apiPath.find("oldx86") == std::string::npos);
    }
    CHECK(x64.serviceCount == 1);

    const drvpack::Plan x86 = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    REQUIRE(x86.ok);
    REQUIRE(x86.copies.size() == 1);
    CHECK(x86.copies[0].to.find("oldx86.sys") != std::string::npos);
    CHECK(x86.foreignSysFiles == 1);
    for (const drvpack::RegistryOp& op : x86.regOps)
    {
        CHECK(op.apiPath.find("newx64") == std::string::npos);
    }
}

TEST_CASE("srs64：x64 目标走 DriverStore 铺树 + 只导 CDD，Class 过滤器不写")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-srs64");
    writeUtf16(
        root / "srs64" / "win7x64srs.reg",
        {
            "Windows Registry Editor Version 5.00",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\CriticalDeviceDatabase\*NVRAID20])",
            R"("Service"="nvrd64")",
            R"("DriverPackageId"="nvrd64.inf_amd64_neutral_47389fb7dbed30ad")",
            "",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\Class\{4D36E967-E325-11CE-BFC1-08002BE10318}])",
            R"("LowerFilters"=hex(7):69,00,61,00,53,00,74,00,6f,00,72,00,46,00,00,00,00,00)",
        }
    );
    writeSys(root / "srs64" / "System32" / "drivers" / "nvrd64.sys", 0x8664);
    writeBinary(
        root / "srs64" / "System32" / "DriverStore" / "FileRepository" / "nvrd64.inf_amd64_neutral_x" /
            "nvrd64.inf",
        "[Version]\n"
    );

    const drvpack::Plan x64 = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X64
    );
    REQUIRE(x64.ok);
    CHECK(x64.useSrs64);
    // DriverStore 下的包交给 pnputil（FileRepository 的 ACL 只给 SYSTEM，直接拷会被拒）
    CHECK(x64.srs64FileCount == 1); // 只有 System32\drivers\nvrd64.sys 要拷
    CHECK(x64.srs64InfCount == 1);  // nvrd64.inf 走 pnputil
    CHECK(x64.srs64CddKeys == 1);
    CHECK(x64.srs64ClassSkipped == 1);

    bool hasDriver = false;
    for (const srsinject::CopyOp& op : x64.copies)
    {
        CHECK(op.to.rfind("C:\\FakeWindows\\Windows\\System32\\", 0) == 0);
        CHECK(op.to.find("DriverStore") == std::string::npos);
        if (op.to.find("System32\\drivers\\nvrd64.sys") != std::string::npos)
        {
            hasDriver = true;
        }
    }
    CHECK(hasDriver);
    REQUIRE(x64.packages.size() == 1);
    CHECK(x64.packages[0].inf.find("nvrd64.inf") != std::string::npos);
    CHECK(x64.packages[0].commandLine.find("pnputil") != std::string::npos);

    // 只写 CDD，不写 Class 过滤器
    REQUIRE(x64.regOps.size() == 1);
    CHECK(x64.regOps[0].kind == "cdd");
    CHECK(x64.regOps[0].apiPath.find("CriticalDeviceDatabase") != std::string::npos);
    CHECK(x64.regOps[0].apiPath.find("*NVRAID20") != std::string::npos);

    // x86 目标不碰 srs64
    const drvpack::Plan x86 = drvpack::plan(
        pathUtf8(root), "C:\\FakeWindows\\Windows", {"ControlSet001"}, drvpack::TargetArch::X86
    );
    CHECK_FALSE(x86.useSrs64);
    CHECK(x86.srs64CddKeys == 0);
}

namespace {

// 一套完整的驱动包骨架：srs/（x86 厂商 + MS）+ srs64/（Win7 x64）+ vmd/（标准 INF）
void buildSplitPack(const std::filesystem::path& root)
{
    writeUtf16(
        root / "srs" / "Demo" / "1" / "Drv.reg",
        {
            "Windows Registry Editor Version 5.00",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Services\demoSata])",
            R"("Type"=dword:00000001)",
            R"("Start"=dword:00000000)",
            R"("ImagePath"="system32\\drivers\\demoSata.sys")",
        }
    );
    writeSys(root / "srs" / "Demo" / "1" / "drivers" / "demoSata.sys", 0x014c);

    writeUtf16(
        root / "srs" / "MS" / "Drv.reg",
        {
            "Windows Registry Editor Version 5.00",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Services\msInbox])",
            R"("Type"=dword:00000001)",
            R"("Start"=dword:00000001)",
            R"("ImagePath"="system32\\drivers\\msInbox.sys")",
        }
    );
    writeSys(root / "srs" / "MS" / "drivers" / "msInbox.sys", 0x014c);

    writeUtf16(
        root / "srs64" / "win7x64srs.reg",
        {
            "Windows Registry Editor Version 5.00",
            R"([HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\CriticalDeviceDatabase\*NVRAID20])",
            R"("Service"="nvrd64")",
        }
    );
    writeSys(root / "srs64" / "System32" / "drivers" / "nvrd64.sys", 0x8664);

    writeBinary(root / "vmd" / "intel" / "rstvmd" / "1.0" / "iaStorVD.inf", "[Version]\n");
}

} // namespace

TEST_CASE("两套不重叠：工序 10 只装磁盘控制器，工序 11 只装系统驱动")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-split");
    buildSplitPack(root);

    // 工序 10（x64）：只走 srs64，不碰 vmd
    const drvpack::Plan srs64Plan = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X64,
        drvpack::Set::VendorSrs
    );
    REQUIRE(srs64Plan.ok);
    CHECK(srs64Plan.set == drvpack::Set::VendorSrs);
    CHECK(srs64Plan.srsChoice == "srs64");
    CHECK(srs64Plan.useSrs64);
    CHECK(srs64Plan.infPackageCount == 0); // 工序 11 的 vmd 不许跟过来

    // 工序 11（x64）：只装 vmd，不碰 srs64
    const drvpack::Plan sys64Plan = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X64,
        drvpack::Set::SystemDrivers
    );
    REQUIRE(sys64Plan.ok);
    CHECK(sys64Plan.set == drvpack::Set::SystemDrivers);
    CHECK_FALSE(sys64Plan.useSrs64);
    CHECK(sys64Plan.srs64CddKeys == 0);
    CHECK(sys64Plan.infPackageCount == 1);

    // 工序 10 第一趟（x86）：只拿厂商目录，srs/MS 必须被排除在外
    const drvpack::Plan srs86Plan = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X86,
        drvpack::Set::VendorSrs
    );
    REQUIRE(srs86Plan.ok);
    CHECK(srs86Plan.srsChoice == "srs");
    CHECK(srs86Plan.packageCount == 1);
    CHECK_FALSE(srs86Plan.msIncluded);
    CHECK(srs86Plan.infPackageCount == 0);
    for (const drvpack::RegistryOp& op : srs86Plan.regOps)
    {
        CHECK(op.apiPath.find("msInbox") == std::string::npos);
    }

    // 工序 10 第二趟（x86）：MS SRS 单独一套
    const drvpack::Plan ms86Plan = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X86,
        drvpack::Set::MsSrs
    );
    REQUIRE(ms86Plan.ok);
    CHECK(ms86Plan.msIncluded);
    CHECK(ms86Plan.packageCount == 1);
    CHECK(ms86Plan.infPackageCount == 0);
    bool hasMs = false;
    for (const drvpack::RegistryOp& op : ms86Plan.regOps)
    {
        if (op.apiPath.find("msInbox") != std::string::npos)
        {
            hasMs = true;
        }
        CHECK(op.apiPath.find("demoSata") == std::string::npos);
    }
    CHECK(hasMs);

    // 工序 11（x86）：只装 vmd，MS 已经归工序 10 的第二趟，不再混进来
    const drvpack::Plan sys86Plan = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X86,
        drvpack::Set::SystemDrivers
    );
    REQUIRE(sys86Plan.ok);
    CHECK(sys86Plan.packageCount == 0);
    CHECK(sys86Plan.infPackageCount == 1);
    for (const drvpack::RegistryOp& op : sys86Plan.regOps)
    {
        CHECK(op.apiPath.find("msInbox") == std::string::npos);
        CHECK(op.apiPath.find("demoSata") == std::string::npos);
    }
}

TEST_CASE("MS SRS 是 i386 专用：x64 目标明确不装，但不算失败")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-ms-x64");
    buildSplitPack(root);

    const drvpack::Plan ms64 = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X64,
        drvpack::Set::MsSrs
    );
    CHECK(ms64.ok); // No Support 同义：跳过，不报错
    CHECK(ms64.msUnsupported);
    CHECK_FALSE(ms64.msIncluded);
    CHECK(ms64.copies.empty());
    CHECK_FALSE(ms64.warnings.empty());
}

TEST_CASE("Set::All 一次装全：厂商 + MS 两套都在，且各自只出自己那部分")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-all");
    buildSplitPack(root);

    const drvpack::Plan all86 = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X86,
        drvpack::Set::All
    );
    REQUIRE(all86.ok);
    CHECK(all86.msIncluded);
    CHECK(all86.packageCount == 2);    // Demo + MS
    CHECK(all86.srsRoots.size() == 2); // 两个根各扫一次
    CHECK(all86.infPackageCount == 1);

    bool hasVendor = false;
    bool hasMs = false;
    for (const drvpack::RegistryOp& op : all86.regOps)
    {
        hasVendor = hasVendor || op.apiPath.find("demoSata") != std::string::npos;
        hasMs = hasMs || op.apiPath.find("msInbox") != std::string::npos;
    }
    CHECK(hasVendor);
    CHECK(hasMs);
}

TEST_CASE("No Support：x64 目标但没有 srs64/ 时，工序 10 明确不装而不是报错")
{
    const std::filesystem::path root = makeTempDir("osp-drvpack-nosupport");
    // 只有 vmd/ 的标准 INF 包，既没有 srs64/ 也没有 srs/
    writeBinary(root / "vmd" / "intel" / "rstvmd" / "1.0" / "iaStorVD.inf", "[Version]\n");

    const drvpack::Plan plan = drvpack::plan(
        pathUtf8(root),
        "C:\\FakeWindows\\Windows",
        {"ControlSet001"},
        drvpack::TargetArch::X64,
        drvpack::Set::VendorSrs
    );
    CHECK(plan.ok); // 选不上包不算失败，与 SC 的 No Support | 同义
    CHECK(plan.srsUnsupported);
    CHECK(plan.srsChoice.empty());
    CHECK(plan.copies.empty());
    CHECK_FALSE(plan.warnings.empty());
}

TEST_CASE("setId 与 OS 名字能直接进报告")
{
    CHECK(std::string(drvpack::setId(drvpack::Set::All)) == "all");
    CHECK(std::string(drvpack::setId(drvpack::Set::VendorSrs)) == "vendorSrs");
    CHECK(std::string(drvpack::setId(drvpack::Set::MsSrs)) == "msSrs");
    CHECK(std::string(drvpack::setId(drvpack::Set::SystemDrivers)) == "systemDrivers");

    const drvpack::OsTarget os = drvpack::detectOsTarget();
    // 本机必然是 NT 系统，名字不能是空的
    CHECK_FALSE(os.name.empty());
    CHECK(os.major >= 5);
}

TEST_CASE("计划不成立时 apply 拒绝执行")
{
    drvpack::Plan broken;
    const drvpack::Result result = drvpack::apply(broken);
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("拒绝执行") != std::string::npos);
}
