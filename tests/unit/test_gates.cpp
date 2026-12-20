// 工序 1 / 3 / 5 / 6 / 9 的等价实现（core/gates + core/sysprep_files）
//
// 测试目标与产品一样是 asInvoker：CI 上不提权也能跑。
// 所以这里只测三样东西：
//   1. 纯函数（CDD 计划、问题设备计数、Sysprep.inf 正文）
//   2. 只动临时目录的动作（清 dllcache、封装文件就位）
//   3. 只读的现场核对（HAL 审计）
// 写 HKLM 的那两条（applyStorageStandard / applyAcpiStandard）不在这里跑 ——
// 它们要提权，实机取证在 §11.19 有记录。

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/gates.hpp"
#include "core/sysprep_files.hpp"

using namespace osp;

namespace {

namespace fs = std::filesystem;

fs::path makeTempDir(const std::string& name)
{
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void writeFile(const fs::path& path, const std::string& content)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string toUtf8Path(const fs::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

drvinv::Device makeDevice(const std::string& instanceId, const std::string& className, int problem)
{
    drvinv::Device device;
    device.instanceId = instanceId;
    device.className = className;
    device.problem = problem;
    return device;
}

} // namespace

// ---------------------------------------------------------------- 工序 1 / 3

TEST_CASE("gates: CDD 计划只补缺失的，已存在的一律不覆盖")
{
    const std::vector<gates::CddEntry> wanted = {
        {"pci#cc_0106", "storahci", "HDC", "{guid-a}"},
        {"pci#cc_0108", "stornvme", "SCSIAdapter", "{guid-b}"},
    };

    // 三种情形一次摆齐：缺、已对、服务不同。
    const auto existing = [](const std::string& id) -> std::string {
        if (id == "pci#cc_0106")
        {
            return "iaStorA"; // 厂商驱动，不许覆盖
        }
        if (id == "pci#cc_0108")
        {
            return "stornvme"; // 已经对，不用动
        }
        return std::string();
    };

    const gates::CddPlan plan = gates::planCdd(wanted, existing);
    CHECK(plan.add.empty());
    REQUIRE(plan.conflicts.size() == 1);
    CHECK(plan.conflicts[0] == "pci#cc_0106");
    REQUIRE(plan.alreadyOk.size() == 1);
    CHECK(plan.alreadyOk[0] == "pci#cc_0108");
}

TEST_CASE("gates: CDD 计划对空注册表要求两条都建")
{
    const gates::CddPlan plan = gates::planCdd(
        {{"pci#cc_0106", "storahci", "HDC", "{guid-a}"},
         {"pci#cc_0108", "stornvme", "SCSIAdapter", "{guid-b}"}},
        [](const std::string&) {
            return std::string();
        }
    );
    REQUIRE(plan.add.size() == 2);
    CHECK(plan.add[0].service == "storahci");
    CHECK(plan.add[1].service == "stornvme");
    CHECK(plan.alreadyOk.empty());
    CHECK(plan.conflicts.empty());
}

TEST_CASE("gates: 标准存储条目按映像里真实存在的驱动生成，字段一个都不许空")
{
    // 造一个只有 storahci.sys 与 pciide.sys 的「映像」：Win8+ 的 AHCI 机器。
    // 这条用例以前断言「必须是两条（storahci + stornvme）」，那是把 Win8+ 的
    // 驱动名写死了 —— Win7 的 AHCI 是 msahci，没装 NVMe 热修时压根没有 stornvme。
    const fs::path root = makeTempDir("osp-gates-storage-win8");
    const fs::path drivers = root / L"System32" / L"drivers";
    std::error_code ec;
    fs::create_directories(drivers, ec);
    writeFile(drivers / L"storahci.sys", "stub");
    writeFile(drivers / L"pciide.sys", "stub");

    const gates::StorageDrivers probed = gates::detectStorageDrivers(toUtf8Path(root));
    CHECK(probed.driversDirPresent);
    CHECK(probed.ahci == "storahci");
    CHECK(probed.ide == "pciide");
    CHECK(probed.nvme.empty());

    const std::vector<gates::CddEntry> entries = gates::standardStorageEntries(toUtf8Path(root));
    REQUIRE(entries.size() == 3); // 0101 IDE + 0104 RAID + 0106 AHCI；没有 NVMe

    const auto has = [&entries](const std::string& service) {
        for (const gates::CddEntry& entry : entries)
        {
            if (entry.service == service)
            {
                return true;
            }
        }
        return false;
    };
    CHECK(has("storahci"));       // AHCI（0106）与 RAID（0104）都用它
    CHECK(has("pciide"));         // IDE（0101）
    CHECK_FALSE(has("stornvme")); // 映像里没有 stornvme.sys 就不许写，否则 0x7B 照旧

    for (const gates::CddEntry& entry : entries)
    {
        INFO("entry id = " << entry.id);
        CHECK(entry.id.rfind("pci#cc_", 0) == 0);
        CHECK_FALSE(entry.className.empty());
        // ClassGUID 必须是带花括号的 GUID，否则 PnP 不认
        CHECK(entry.classGuid.front() == '{');
        CHECK(entry.classGuid.back() == '}');
    }
}

TEST_CASE("gates: Win7 的 AHCI 是 msahci，没有 NVMe 就一条都不补")
{
    const fs::path root = makeTempDir("osp-gates-storage-win7");
    const fs::path drivers = root / L"System32" / L"drivers";
    std::error_code ec;
    fs::create_directories(drivers, ec);
    writeFile(drivers / L"msahci.sys", "stub");

    const gates::StorageDrivers probed = gates::detectStorageDrivers(toUtf8Path(root));
    CHECK(probed.ahci == "msahci");
    CHECK(probed.nvme.empty());
    CHECK(probed.ide.empty());

    const std::vector<gates::CddEntry> entries = gates::standardStorageEntries(toUtf8Path(root));
    // 只剩 0104 与 0106，两条都指向 msahci —— 写 storahci 才是错的
    REQUIRE(entries.size() == 2);
    for (const gates::CddEntry& entry : entries)
    {
        CHECK(entry.service == "msahci");
    }

    // 两个驱动都有的机器（升级过的 Win8+）：取更新的 storahci
    writeFile(drivers / L"storahci.sys", "stub");
    CHECK(gates::detectStorageDrivers(toUtf8Path(root)).ahci == "storahci");

    fs::remove_all(root, ec);
}

TEST_CASE("gates: 目标目录不是系统目录时只报「无法判断」，不硬失败也不写本机")
{
    const fs::path root = makeTempDir("osp-gates-storage-empty");
    const gates::StorageDrivers probed = gates::detectStorageDrivers(toUtf8Path(root));
    CHECK_FALSE(probed.driversDirPresent);
    CHECK(gates::standardStorageEntries(toUtf8Path(root)).empty());

    std::map<std::string, std::string> values;
    const gates::Result result =
        gates::applyStorageStandard(toUtf8Path(root), gates::memoryCddStore(&values));
    CHECK(result.ok);            // 「无法判断」不是失败
    CHECK_FALSE(result.changed); // 但也不能假装写了东西
    CHECK(values.empty());
    CHECK(result.verdict.find("无法判断") != std::string::npos);

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("gates: 工序 1 的目标是本机还是离线映像，按 SYSTEM hive 是否就是本机那份判定")
{
    // 本机：传空，写本机 HKLM
    CHECK_FALSE(gates::storageTargetFor(std::string()).offline);

    // 临时目录（没有 System32\\config\\SYSTEM）：当本机处理，并说明理由
    const fs::path tempRoot = makeTempDir("osp-gates-target-temp");
    const gates::StorageTarget temp = gates::storageTargetFor(toUtf8Path(tempRoot));
    CHECK_FALSE(temp.offline);
    CHECK(temp.describe.find("本机") != std::string::npos);

    // 有 SYSTEM hive、但不是本机那份：判离线，并写出 hive 路径
    const fs::path imageRoot = makeTempDir("osp-gates-target-offline");
    const fs::path config = imageRoot / L"System32" / L"config";
    std::error_code ec;
    fs::create_directories(config, ec);
    writeFile(config / L"SYSTEM", "not a real hive");
    const gates::StorageTarget offline = gates::storageTargetFor(toUtf8Path(imageRoot));
    CHECK(offline.offline);
    CHECK(offline.hivePath.find("SYSTEM") != std::string::npos);
    CHECK(offline.describe.find("离线") != std::string::npos);

    fs::remove_all(tempRoot, ec);
    fs::remove_all(imageRoot, ec);
}

TEST_CASE("gates: ACPI 兜底条目指向 acpi，ID 是 pnp0a03")
{
    const std::vector<gates::CddEntry> entries = gates::acpiEntries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].id == "acpi#*pnp0a03");
    CHECK(entries[0].service == "acpi");
    CHECK(entries[0].className == "System");
}

TEST_CASE("gates: NT5 的 Sysprep.inf 两行必须是 sysprep 认的键名")
{
    const std::vector<std::string> lines = gates::sysprepInfHalLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "UpdateHAL=*");
    CHECK(lines[1].rfind("UpdateUPHAL=", 0) == 0);
}

// ---------------------------------------------------------------- 工序 2 的判定层

TEST_CASE("gates: 问题设备计数只数带问题码的，并给出前几条样本")
{
    const std::vector<drvinv::Device> devices = {
        makeDevice("PCI\\A", "Display", 0),
        makeDevice("PCI\\B", "Net", 28), // CM_PROB_FAILED_INSTALL
        makeDevice("ACPI\\C", "System", 0),
        makeDevice("USB\\D", "USB", 10),
    };
    std::vector<std::string> sample;
    CHECK(gates::countProblemDevices(devices, &sample) == 2);
    REQUIRE(sample.size() == 2);
    CHECK(sample[0].find("PCI\\B") != std::string::npos);
    CHECK(sample[0].find("28") != std::string::npos);
    CHECK(sample[1].find("USB\\D") != std::string::npos);

    // 全正常时必须返回 0，样本为空 —— 否则「删完没问题」会被误报成失败
    const std::vector<drvinv::Device> clean = {makeDevice("PCI\\A", "Display", 0)};
    std::vector<std::string> empty;
    CHECK(gates::countProblemDevices(clean, &empty) == 0);
    CHECK(empty.empty());
}

// ---------------------------------------------------------------- 工序 6

TEST_CASE("gates: dllcache 不存在时给出组件存储的账，不假装清过了")
{
    const fs::path root = makeTempDir("osp-gates-nodllcache");
    const gates::DllCacheOutcome outcome = gates::clearDllCache(toUtf8Path(root), true);
    CHECK_FALSE(outcome.existed);
    CHECK_FALSE(outcome.changed);
    CHECK(outcome.ok);
    CHECK(outcome.removedFiles == 0);
    CHECK(outcome.verdict.find("WinSxS") != std::string::npos);

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("gates: dllcache 存在但没开 --allow-risky-steps 时一个文件都不动")
{
    const fs::path root = makeTempDir("osp-gates-dllcache-keep");
    const fs::path dllcache = root / L"System32" / L"dllcache";
    writeFile(dllcache / L"a.dll", "aaaa");
    writeFile(dllcache / L"sub" / L"b.dll", "bbbbbb");

    const gates::DllCacheOutcome outcome = gates::clearDllCache(toUtf8Path(root), false);
    CHECK(outcome.existed);
    CHECK_FALSE(outcome.changed);
    CHECK(outcome.removedFiles == 0);

    int remaining = 0;
    for (auto it = fs::recursive_directory_iterator(dllcache); it != fs::recursive_directory_iterator(); ++it)
    {
        if (it->is_regular_file())
        {
            ++remaining;
        }
    }
    CHECK(remaining == 2);

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("gates: 允许清理时删文件、留目录，字节数要对得上")
{
    const fs::path root = makeTempDir("osp-gates-dllcache-clear");
    const fs::path dllcache = root / L"System32" / L"dllcache";
    writeFile(dllcache / L"a.dll", "aaaa");            // 4 字节
    writeFile(dllcache / L"sub" / L"b.dll", "bbbbbb"); // 6 字节

    const gates::DllCacheOutcome outcome = gates::clearDllCache(toUtf8Path(root), true);
    CHECK(outcome.existed);
    CHECK(outcome.changed);
    CHECK(outcome.removedFiles == 2);
    CHECK(outcome.removedBytes == 10);
    CHECK(outcome.keptFiles == 0);
    // 目录本身必须还在：SC 清的是内容，删目录会让某些系统还原流程找不到落点
    CHECK(fs::is_directory(dllcache));

    std::error_code ec;
    fs::remove_all(root, ec);
}

// ---------------------------------------------------------------- 工序 5

TEST_CASE("sysprep_files: NT5 的 Sysprep.inf 节名与键名必须对，HAL 行要并进去")
{
    const std::string inf = sysprep_files::buildSysprepInf(gates::sysprepInfHalLines());
    CHECK(inf.find("[Unattended]") != std::string::npos);
    CHECK(inf.find("[GuiUnattended]") != std::string::npos);
    CHECK(inf.find("[Sysprep]") != std::string::npos);
    CHECK(inf.find("[SysprepMassStorage]") != std::string::npos);
    // BuildMassStorageSection 是「不用再手改 IDE 模式」的那把开关
    CHECK(inf.find("BuildMassStorageSection=Yes") != std::string::npos);
    CHECK(inf.find("UpdateHAL=*") != std::string::npos);
    CHECK(inf.find("UpdateUPHAL=") != std::string::npos);
    // 行尾必须是 CRLF：XP/2003 的 sysprep 对 LF-only 的 INF 会读漏行
    CHECK(inf.find("\r\n") != std::string::npos);
}

TEST_CASE("sysprep_files: 组件齐了就位时把应答文件随映像落一份并读回")
{
    const fs::path root = makeTempDir("osp-files-ok");
    const fs::path dir = root / L"System32" / L"sysprep";
    std::error_code ec;
    fs::create_directories(dir, ec);
    writeFile(dir / L"sysprep.exe", "stub");

    sysprep_files::Options options;
    options.systemRoot = toUtf8Path(root);
    options.unattendXml = "<unattend>hello</unattend>";
    const sysprep_files::Result result = sysprep_files::stage(options);

    CHECK(result.ok);
    CHECK(result.missing.empty());
    CHECK(result.dir.find("sysprep") != std::string::npos);
    REQUIRE(result.written.size() == 1);
    CHECK(result.written[0].find("OsptSysprep.xml") != std::string::npos);
    CHECK(fs::file_size(dir / L"OsptSysprep.xml") == options.unattendXml.size());
    // NT6 不许写 Sysprep.inf：写了也不生效，只会误导人
    CHECK_FALSE(fs::exists(dir / L"Sysprep.inf"));

    fs::remove_all(root, ec);
}

TEST_CASE("sysprep_files: 缺 sysprep.exe 时这一步就失败，不等工序 8 才炸")
{
    const fs::path root = makeTempDir("osp-files-missing");
    sysprep_files::Options options;
    options.systemRoot = toUtf8Path(root);
    const sysprep_files::Result result = sysprep_files::stage(options);

    CHECK_FALSE(result.ok);
    REQUIRE(result.missing.size() == 1);
    CHECK(result.missing[0] == "sysprep.exe");
    CHECK(result.verdict.find("sysprep.exe") != std::string::npos);

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("sysprep_files: NT5 分支要自备 setupcl.exe，缺了说清是本工具不分发")
{
    const fs::path root = makeTempDir("osp-files-nt5-missing");
    const fs::path dir = root / L"System32" / L"sysprep";
    std::error_code ec;
    fs::create_directories(dir, ec);
    writeFile(dir / L"sysprep.exe", "stub");

    sysprep_files::Options options;
    options.systemRoot = toUtf8Path(root);
    options.nt5 = true;
    const sysprep_files::Result result = sysprep_files::stage(options);

    CHECK_FALSE(result.ok);
    REQUIRE(result.missing.size() == 1);
    CHECK(result.missing[0] == "setupcl.exe");
    CHECK(result.verdict.find("不分发") != std::string::npos);

    fs::remove_all(root, ec);
}

TEST_CASE("sysprep_files: NT5 组件齐了就写 Sysprep.inf，且带工序 3 给的 HAL 行")
{
    const fs::path root = makeTempDir("osp-files-nt5-ok");
    const fs::path dir = root / L"System32" / L"sysprep";
    std::error_code ec;
    fs::create_directories(dir, ec);
    writeFile(dir / L"sysprep.exe", "stub");
    writeFile(dir / L"setupcl.exe", "stub");

    sysprep_files::Options options;
    options.systemRoot = toUtf8Path(root);
    options.unattendXml = "<unattend/>";
    options.nt5 = true;
    options.infHalLines = gates::sysprepInfHalLines();
    // 服务器授权模式：真写进文件，不是只在内存里拼字符串
    options.license.applicable = true;
    options.license.perServer = true;
    options.license.maxConnections = 8;
    const sysprep_files::Result result = sysprep_files::stage(options);

    CHECK(result.ok);
    CHECK(result.written.size() == 2);

    std::ifstream in(dir / L"Sysprep.inf", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.find("UpdateHAL=*") != std::string::npos);
    CHECK(text.find("[SysprepMassStorage]") != std::string::npos);
    CHECK(text.find("[LicenseFilePrintData]") != std::string::npos);
    CHECK(text.find("AutoMode=PerServer") != std::string::npos);
    CHECK(text.find("AutoUsers=8") != std::string::npos);
    // 日志里要说清写了什么 —— 「配了没生效」最常见的形态就是这一行被静默跳过
    bool logged = false;
    for (const std::string& line : result.log)
    {
        if (line.find("每服务器，同时连接数 8") != std::string::npos)
        {
            logged = true;
        }
    }
    CHECK(logged);

    fs::remove_all(root, ec);
}

TEST_CASE("sysprep_files: 服务器授权模式写进 Sysprep.inf 的 [LicenseFilePrintData]")
{
    // SC 的 Sysprep.inf 生成函数（Scpt 0x8ae806）：OS 名含 2003/Server 才写这一节，
    // EverySer 配置值等于 "1" 走 PerServer + AutoUsers，否则 PerSeat。
    const std::vector<std::string> hal = gates::sysprepInfHalLines();

    sysprep_files::LicenseInfo perServer;
    perServer.applicable = true;
    perServer.perServer = true;
    perServer.maxConnections = 12;
    const std::string text = sysprep_files::buildSysprepInf(hal, perServer);
    CHECK(text.find("[LicenseFilePrintData]") != std::string::npos);
    CHECK(text.find("AutoMode=PerServer") != std::string::npos);
    CHECK(text.find("AutoUsers=12") != std::string::npos);
    CHECK(text.find("AutoMode=PerSeat") == std::string::npos);
    // 这一节排在 [Sysprep] 之前，与 SC 的书写顺序一致
    CHECK(text.find("[LicenseFilePrintData]") < text.find("[Sysprep]"));

    sysprep_files::LicenseInfo perSeat = perServer;
    perSeat.perServer = false;
    const std::string seat = sysprep_files::buildSysprepInf(hal, perSeat);
    CHECK(seat.find("AutoMode=PerSeat") != std::string::npos);
    CHECK(seat.find("AutoUsers=") == std::string::npos); // 每设备没有「同时连接数」
    CHECK(seat.find("AutoMode=PerServer") == std::string::npos);

    // 客户端系统（applicable=false）一个字都不写，但不能因此丢别的节
    const std::string none = sysprep_files::buildSysprepInf(hal, sysprep_files::LicenseInfo{});
    CHECK(none.find("[LicenseFilePrintData]") == std::string::npos);
    CHECK(none.find("[Unattended]") != std::string::npos);
    CHECK(none.find("[SysprepMassStorage]") != std::string::npos);
}

TEST_CASE("sysprep_files: 服务器判据照 SC 的两条 Pos（2003 / Server，大小写不敏感）")
{
    CHECK(sysprep_files::isServerProductName("Microsoft Windows Server 2003"));
    CHECK(sysprep_files::isServerProductName("Windows Server 2008 R2 Enterprise"));
    CHECK(sysprep_files::isServerProductName("Microsoft Windows Server 2019 Standard"));
    CHECK(sysprep_files::isServerProductName("Windows Storage Server 2012"));
    CHECK(sysprep_files::isServerProductName("WINDOWS SERVER 2016"));
    // 客户端系统一律不写这一节
    CHECK_FALSE(sysprep_files::isServerProductName("Microsoft Windows XP Professional"));
    CHECK_FALSE(sysprep_files::isServerProductName("Windows 7 Ultimate"));
    CHECK_FALSE(sysprep_files::isServerProductName("Windows 10 Pro for Workstations"));
    CHECK_FALSE(sysprep_files::isServerProductName(""));
}

TEST_CASE("sysprep_files: 完整 Sysprep.inf 带 SC 模板的 UserData / GuiUnattended / Identification")
{
    sysprep_files::InfInfo info;
    info.fullName = "Alice";
    info.orgName = "Acme";
    info.productKey = "12345-ABCDE-67890-FGHIJ-KLMNO";
    info.computerName = "PC-001";
    info.workgroup = "LAB";
    info.autoLogon = true;
    info.adminPassword = "pw";
    info.autoLogonCount = 3;
    info.timeZone = "China Standard Time";

    const std::string inf = sysprep_files::buildSysprepInf({}, sysprep_files::LicenseInfo{}, info);
    CHECK(inf.find("OemPreinstall=Yes") != std::string::npos);
    CHECK(inf.find("UpdateInstalledDrivers=Yes") != std::string::npos);
    CHECK(inf.find("OEMSkipRegional=1") != std::string::npos);
    CHECK(inf.find("AdminPassword=\"pw\"") != std::string::npos);
    CHECK(inf.find("AutoLogon=Yes") != std::string::npos);
    CHECK(inf.find("AutoLogonCount=3") != std::string::npos);
    CHECK(inf.find("EncryptedAdminPassword=NO") != std::string::npos);
    CHECK(inf.find("TimeZone=China Standard Time") != std::string::npos);
    CHECK(inf.find("[UserData]") != std::string::npos);
    CHECK(inf.find("FullName=Alice") != std::string::npos);
    CHECK(inf.find("OrgName=Acme") != std::string::npos);
    CHECK(inf.find("ProductKey=12345-ABCDE-67890-FGHIJ-KLMNO") != std::string::npos);
    CHECK(inf.find("ComputerName=PC-001") != std::string::npos);
    CHECK(inf.find("[RegionalSettings]") != std::string::npos);
    CHECK(inf.find("LanguageGroup=10") != std::string::npos);
    CHECK(inf.find("[Networking]") != std::string::npos);
    CHECK(inf.find("InstallDefaultComponents=Yes") != std::string::npos);
    CHECK(inf.find("[Identification]") != std::string::npos);
    CHECK(inf.find("JoinWorkgroup=LAB") != std::string::npos);
    CHECK(inf.find("[LicenseFilePrintData]") == std::string::npos); // 客户端不写授权节

    sysprep_files::InfInfo domain = info;
    domain.domain = "corp.example";
    domain.domainUser = "joinuser";
    domain.domainPassword = "joinpw";
    const std::string joined =
        sysprep_files::buildSysprepInf({}, sysprep_files::LicenseInfo{true, true, 12}, domain);
    CHECK(joined.find("JoinDomain=corp.example") != std::string::npos);
    CHECK(joined.find("DomainAdmin=joinuser") != std::string::npos);
    CHECK(joined.find("DomainAdminPassword=joinpw") != std::string::npos);
    CHECK(joined.find("JoinWorkgroup=") == std::string::npos);
    CHECK(joined.find("AutoMode=PerServer") != std::string::npos);
    CHECK(joined.find("[LicenseFilePrintData]") < joined.find("[Sysprep]"));
}

// ---------------------------------------------------------------- 工序 9

TEST_CASE("gates: 封装后核对 HAL —— ACPI 键在、设备树能数出问题码")
{
    const gates::HalAudit audit = gates::auditHal(std::string());
    // 任何还在跑的 NT6 系统都有 ACPI HAL；两个键都缺说明这台机器不是 ACPI 系统
    const bool halPresent = audit.acpiHalKey || audit.rootAcpiHalKey;
    CHECK(halPresent);
    CHECK(audit.ok == halPresent);
    CHECK(audit.problemDevices >= 0);
    CHECK(audit.verdict.find("HAL") != std::string::npos);
    // 结论里必须写清「不删键」，否则读者会以为我们偷偷改了注册表
    CHECK(audit.verdict.find("不删") != std::string::npos);
}
