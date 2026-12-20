#include "core/prepare.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/regio.hpp"

namespace {

osp::prepare::Options testOptions()
{
    osp::prepare::Options options;
    options.systemDrive = "C:\\";
    options.userProfile = "C:\\Users\\Tester";
    options.publicProfile = "C:\\Users\\Public";
    options.windowsDir = "C:\\Windows";
    options.tempDir = "C:\\Users\\Tester\\AppData\\Local\\Temp";
    options.defaultUserProfile = "C:\\Users\\Default";
    // 默认注入一份空设备表：工序 2 会用 SetupAPI 现场枚举，「装了哪些第三方驱动包」
    // 随测试机硬件变化，断言必须与机器无关。
    options.devicesInjected = true;
    options.infPackagesInjected = true;
    return options;
}

const osp::prepare::Action* findAction(const osp::prepare::Plan& plan, const std::string& id)
{
    for (const osp::prepare::Action& action : plan.actions)
    {
        if (action.id == id)
        {
            return &action;
        }
    }
    return nullptr;
}

bool hasDeferred(const osp::prepare::Plan& plan, const std::string& field)
{
    return std::any_of(plan.deferred.begin(), plan.deferred.end(), [&field](const auto& item) {
        return item.sourceField == field;
    });
}

} // namespace

TEST_CASE("prepare: default config only sets the boot menu timeout")
{
    osp::config::Config cfg;
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    CHECK(plan.ok);
    // 默认配置里的启动菜单时间不再是死字段：它会生成一个 BCD 动作
    REQUIRE(plan.actions.size() == 1);
    CHECK(plan.actions[0].id == "systemInfo.bootMenuTimeoutSec");
    CHECK(plan.actions[0].kind == osp::prepare::ActionKind::BcdTimeout);
    CHECK(plan.actions[0].dword == 30);
    CHECK(plan.deferred.empty());
    CHECK(plan.blockers.empty());
    CHECK(plan.warnings.empty());
}

TEST_CASE("prepare: boot menu timeout 0 means do not touch")
{
    osp::config::Config cfg;
    cfg.systemInfo.bootMenuTimeoutSec = 0;
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    CHECK(plan.ok);
    CHECK(plan.actions.empty());
    CHECK(plan.warnings.size() == 1);
}

TEST_CASE("prepare: optimization fields become explicit actions")
{
    osp::config::Config cfg;
    cfg.optimization.closeNumLock = true;
    cfg.optimization.enableHibernate = true;
    cfg.optimization.closeRebootDialog = true;
    cfg.optimization.pageFileTarget = "D:\\";

    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);

    const osp::prepare::Action* numLock = findAction(plan, "optimization.closeNumLock");
    REQUIRE(numLock != nullptr);
    CHECK(numLock->hive == "HKU\\.DEFAULT");
    CHECK(numLock->key == "Control Panel\\Keyboard");
    CHECK(numLock->valueName == "InitialKeyboardIndicators");
    CHECK(numLock->text == "2");

    const osp::prepare::Action* hibernate = findAction(plan, "optimization.enableHibernate");
    REQUIRE(hibernate != nullptr);
    CHECK(hibernate->kind == osp::prepare::ActionKind::RunCommand);
    CHECK(hibernate->program == "C:\\Windows\\System32\\powercfg.exe");
    CHECK(hibernate->arguments == "/hibernate on");

    REQUIRE(findAction(plan, "optimization.closeRebootDialog.reasonOn") != nullptr);
    REQUIRE(findAction(plan, "optimization.closeRebootDialog.reasonUi") != nullptr);

    const osp::prepare::Action* pageFile = findAction(plan, "optimization.pageFileTarget");
    REQUIRE(pageFile != nullptr);
    CHECK(pageFile->requiresReboot);
    // 两条：系统盘 2 MB 存根 + 目标盘（SC 的 FUNM 就这么写）
    REQUIRE(pageFile->multi.size() == 2);
    CHECK(pageFile->multi[0] == "C:\\pagefile.sys 2 2");
    CHECK(pageFile->multi[1] == "D:\\pagefile.sys 0 0");
}

TEST_CASE("prepare: unimplemented fields are reported with reasons")
{
    osp::config::Config cfg;
    cfg.optimization.myDocumentsTarget = "D:\\Docs";
    cfg.optimization.autoSetIp = true;
    cfg.optimization.pinTaskbarItems = true;
    cfg.firstLogon.syncIeHomepage = true;
    cfg.firstLogon.syncIeFavorites = true;
    cfg.deploy.verifyIntegrity = true;
    cfg.deploy.blockVirtualMachine = true;
    cfg.sysprep.uninstallDrivers = true;
    cfg.sysprep.loadSrsDrivers = true;
    cfg.sysprep.perServerLicensing = true;

    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);

    // 我的文档转移已在 B3 落地（离线 hive），不再是推迟项
    CHECK_FALSE(hasDeferred(plan, "optimization.myDocumentsTarget"));
    // 自动 IP 已在 B5 落地（netsh 动作），不再是推迟项
    CHECK_FALSE(hasDeferred(plan, "optimization.autoSetIp"));
    CHECK(hasDeferred(plan, "optimization.pinTaskbarItems"));
    CHECK(hasDeferred(plan, "firstLogon.syncIeHomepage"));
    // 文件防篡改已在 B7 落地（osptd 的部署前闸门），不再是推迟项
    CHECK_FALSE(hasDeferred(plan, "deploy.verifyIntegrity"));
    CHECK(hasDeferred(plan, "deploy.blockVirtualMachine"));
    // 卸载本机驱动已在 B9 落地（pnputil 动作），不再是推迟项
    CHECK_FALSE(hasDeferred(plan, "sysprep.uninstallDrivers"));
    CHECK(hasDeferred(plan, "sysprep.loadSrsDrivers"));
    // 服务器授权模式不再是推迟项：它落在 Sysprep.inf 的 [LicenseFilePrintData]，
    // 由工序 5 写。这里只该给一句「本机是不是服务器系统」的说明。
    CHECK_FALSE(hasDeferred(plan, "sysprep.perServerLicensing"));

    // 收藏夹同步是实现了的，不应该出现在 deferred 里
    CHECK_FALSE(hasDeferred(plan, "firstLogon.syncIeFavorites"));
    REQUIRE(findAction(plan, "firstLogon.syncIeFavorites") != nullptr);
}

TEST_CASE("工序 2：包表与设备表合并，只删该删的")
{
    using osp::drvinv::Device;
    using osp::drvinv::InfPackage;

    const auto device =
        [](std::string instanceId, std::string className, std::string infPath, std::vector<std::string> hwids
        ) {
            Device item;
            item.instanceId = std::move(instanceId);
            item.className = std::move(className);
            item.infPath = std::move(infPath);
            item.hardwareIds = std::move(hwids);
            item.driverDesc = "测试设备";
            return item;
        };
    const auto package = [](std::string name, std::string provider, std::string className) {
        InfPackage item;
        item.publishedName = std::move(name);
        item.provider = std::move(provider);
        item.className = std::move(className);
        item.version = "1.0.0.0";
        return item;
    };

    osp::config::Config cfg;
    cfg.sysprep.uninstallDrivers = true;
    osp::prepare::Options options = testOptions();
    options.pnputilSyntax = 1; // 新语法，断言与跑测试的系统版本无关
    options.bootStartPackages = {"oem7.inf"};

    // 设备表：oem3 有两个设备在用；oem9 是存储控制器；in-box 设备没有包
    options.devices = {
        device("PCI\\VEN_10EC&DEV_8168", "Net", "oem3.inf", {"PCI\\VEN_10EC&DEV_8168&SUBSYS_1"}),
        device("PCI\\VEN_10EC&DEV_8168&SUB2", "Net", "oem3.inf", {"PCI\\VEN_10EC&DEV_8168&SUBSYS_2"}),
        device("PCI\\VEN_8086&DEV_1234", "Display", "", {"PCI\\VEN_8086&DEV_1234"}),
        device("PCI\\VEN_8086&DEV_9D03", "SCSIAdapter", "oem9.inf", {"PCI\\VEN_8086&DEV_9D03"}),
    };
    // 包表：oem3 / oem7（boot-start）/ oem9（存储类）/ oem11（装着但当下没设备）/ oem13（微软）
    options.infPackages = {
        package("oem3.inf", "Realtek", "Net"),
        package("oem7.inf", "ASMedia", "System"),
        package("oem9.inf", "Intel", "SCSIAdapter"),
        package("oem11.inf", "Marvell", "Net"),
        package("oem13.inf", "Microsoft", "Net"),
    };

    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    std::vector<const osp::prepare::Action*> driverActions;
    for (const osp::prepare::Action& action : plan.actions)
    {
        if (action.sourceField == "sysprep.uninstallDrivers")
        {
            driverActions.push_back(&action);
        }
    }
    // oem3（有设备）+ oem11（无设备但确实是第三方包）都该删；oem7/oem9/oem13 不该
    REQUIRE(driverActions.size() == 2);
    CHECK(driverActions[0]->id == "sysprep.uninstallDriver.oem3.inf");
    CHECK(driverActions[1]->id == "sysprep.uninstallDriver.oem11.inf");
    CHECK(driverActions[0]->program == "pnputil");
    CHECK(driverActions[0]->arguments == "/delete-driver oem3.inf /uninstall /force");
    CHECK(driverActions[0]->irreversible);
    // note 要写明设备数与 HWID，对应 SC 的 RemoveDriver.ID / .Count
    CHECK(driverActions[0]->note.find("2 个设备在用") != std::string::npos);
    CHECK(driverActions[0]->note.find("VEN_10EC") != std::string::npos);
    // 没有设备在用的包如实写 0，不能假装它在用
    CHECK(driverActions[1]->note.find("0 个设备在用") != std::string::npos);

    const auto warnHas = [&plan](const std::string& needle) {
        for (const std::string& warning : plan.warnings)
        {
            if (warning.find(needle) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    };
    CHECK(warnHas("oem9.inf（SCSIAdapter，存储/引导类"));
    CHECK(warnHas("oem7.inf"));
    CHECK(warnHas("boot-start"));
}

TEST_CASE("工序 2：Win7 上用旧语法 -f -d，不是 /delete-driver")
{
    using osp::drvinv::Device;
    osp::config::Config cfg;
    cfg.sysprep.uninstallDrivers = true;

    osp::prepare::Options options = testOptions();
    options.pnputilSyntax = 2; // 强制旧语法（Win7 分支）
    options.devicesInjected = true;
    Device item;
    item.instanceId = "PCI\\VEN_1234";
    item.className = "Net";
    item.infPath = "oem12.inf";
    item.hardwareIds = {"PCI\\VEN_1234&DEV_0001"};
    options.devices = {item};
    osp::drvinv::InfPackage package;
    package.publishedName = "oem12.inf";
    package.provider = "TestVendor";
    package.className = "Net";
    options.infPackages = {package};

    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);
    const osp::prepare::Action* action = findAction(plan, "sysprep.uninstallDriver.oem12.inf");
    REQUIRE(action != nullptr);
    // Win7/2008R2 的 pnputil 只认 -f -d；写 /delete-driver 会 exit 1
    CHECK(action->arguments == "-f -d oem12.inf");
}

TEST_CASE("工序 2：一个第三方包都没有时给明确原因，不产动作")
{
    osp::config::Config cfg;
    cfg.sysprep.uninstallDrivers = true;
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions()); // 注入的是空设备表
    REQUIRE(plan.ok);
    for (const osp::prepare::Action& action : plan.actions)
    {
        CHECK(action.sourceField != "sysprep.uninstallDrivers");
    }
    bool explained = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("没有第三方驱动包可删") != std::string::npos)
        {
            explained = true;
        }
    }
    CHECK(explained);
}

TEST_CASE("prepare: cleanup fields become file and command actions")
{
    osp::config::Config cfg;
    cfg.deploy.enableAdministrator = true;
    cfg.sysprep.transferDesktopFiles = true;
    cfg.sysprep.cleanTemp = true;
    cfg.sysprep.cleanDllCache = true;

    // Vista 起 sfc 不再支持 /purgecache，按注入的 XP 版本号走老分支
    osp::prepare::Options options = testOptions();
    options.osMajor = 5;
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    const osp::prepare::Action* admin = findAction(plan, "deploy.enableAdministrator");
    // 封装前**不能**做这一项：实测 sysprep /generalize 会把启用的 Administrator 又禁回去。
    // 它改由 unattend 的 specialize RunSynchronous 下发，这里必须显式进 deferred。
    CHECK(admin == nullptr);
    CHECK(hasDeferred(plan, "deploy.enableAdministrator"));

    const osp::prepare::Action* desktop = findAction(plan, "sysprep.transferDesktopFiles");
    REQUIRE(desktop != nullptr);
    CHECK(desktop->kind == osp::prepare::ActionKind::MoveTree);
    CHECK(desktop->path == "C:\\Users\\Tester\\Desktop");
    CHECK(desktop->destination == "C:\\Users\\Public\\Desktop");

    const osp::prepare::Action* userTemp = findAction(plan, "sysprep.cleanTemp.user");
    REQUIRE(userTemp != nullptr);
    CHECK(userTemp->irreversible);

    REQUIRE(findAction(plan, "sysprep.cleanTemp.windows") != nullptr);
    // SC ClearJunkfiles 的其余落点（Recent / Office Recent / WER / INetCache / RDP 缓存）
    REQUIRE(findAction(plan, "sysprep.cleanTemp.recent") != nullptr);
    REQUIRE(findAction(plan, "sysprep.cleanTemp.officeRecent") != nullptr);
    REQUIRE(findAction(plan, "sysprep.cleanTemp.werUser") != nullptr);
    REQUIRE(findAction(plan, "sysprep.cleanTemp.inetCache") != nullptr);
    REQUIRE(findAction(plan, "sysprep.cleanTemp.rdpCache") != nullptr);
    REQUIRE(findAction(plan, "sysprep.cleanTemp.werProgramData") != nullptr);
    // NT5 的 Temporary Internet Files 只在 XP/2003 分支生成（注入的 osMajor=5）
    REQUIRE(findAction(plan, "sysprep.cleanTemp.inetCacheNt5") != nullptr);
    const osp::prepare::Action* sfc = findAction(plan, "sysprep.cleanDllCache");
    REQUIRE(sfc != nullptr);
    CHECK(sfc->arguments == "/purgecache");
    CHECK(sfc->irreversible);
}

TEST_CASE("prepare: cleanDllCache is skipped where sfc has no /purgecache")
{
    osp::config::Config cfg;
    cfg.sysprep.cleanDllCache = true;

    // Win10 上 sfc 不认 /purgecache（实测 19045：退出码 1 + 打用法），
    // 照旧下发会把整次 --execute 判成失败 —— 只能跳过并说明原因。
    osp::prepare::Options options = testOptions();
    options.osMajor = 10;
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);
    CHECK(findAction(plan, "sysprep.cleanDllCache") == nullptr);

    bool explained = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("已跳过清理 DLLCache") != std::string::npos)
        {
            explained = true;
        }
    }
    CHECK(explained);
}

TEST_CASE("prepare: plan JSON and dry-run report contain the actions")
{
    osp::config::Config cfg;
    cfg.optimization.closeNumLock = true;
    cfg.optimization.pageFileTarget = "E:";

    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    const std::string json = osp::prepare::toJson(plan);
    CHECK(json.find("optimization.closeNumLock") != std::string::npos);
    CHECK(json.find("PagingFiles") != std::string::npos);
    CHECK(json.find("E:\\\\pagefile.sys 0 0") != std::string::npos);

    const std::string report = osp::prepare::dryRunReport(plan);
    CHECK(report.find("optimization.closeNumLock") != std::string::npos);
    CHECK(report.find("RESULT: DRY-RUN OK") != std::string::npos);
}

TEST_CASE("prepare: journal JSON round-trip")
{
    osp::prepare::Journal journal;
    journal.createdAt = "2026-10-26 10:00:00.000";

    osp::prepare::JournalEntry registry;
    registry.actionId = "optimization.closeNumLock";
    registry.kind = "registry";
    registry.hive = "HKU\\.DEFAULT";
    registry.key = "Control Panel\\Keyboard";
    registry.valueName = "InitialKeyboardIndicators";
    registry.existed = true;
    registry.valueType = "sz";
    registry.text = "2147483648";
    journal.entries.push_back(registry);

    osp::prepare::JournalEntry move;
    move.actionId = "sysprep.transferDesktopFiles";
    move.kind = "move";
    move.from = "C:\\Users\\Tester\\Desktop\\a.txt";
    move.to = "C:\\Users\\Public\\Desktop\\a.txt";
    journal.entries.push_back(move);

    osp::prepare::JournalEntry copy;
    copy.actionId = "firstLogon.syncIeFavorites";
    copy.kind = "copy";
    copy.path = "C:\\Users\\Default\\Favorites\\x.url";
    journal.entries.push_back(copy);

    const std::string text = osp::prepare::journalToJson(journal);
    osp::prepare::Journal parsed;
    std::string error;
    REQUIRE(osp::prepare::journalFromJson(text, parsed, error));
    REQUIRE(parsed.entries.size() == 3);
    CHECK(parsed.createdAt == journal.createdAt);
    CHECK(parsed.entries[0].kind == "registry");
    CHECK(parsed.entries[0].existed);
    CHECK(parsed.entries[0].text == "2147483648");
    CHECK(parsed.entries[1].from == move.from);
    CHECK(parsed.entries[2].path == copy.path);
}

TEST_CASE("prepare: execute and rollback registry actions")
{
    const std::string key = "Software\\OpenSysprepTool\\PrepareTest";
    std::string error;
    osp::regio::deleteTree(osp::regio::Hive::CurrentUser, key, error);

    std::vector<osp::prepare::Action> actions;

    osp::prepare::Action text;
    text.kind = osp::prepare::ActionKind::RegistrySet;
    text.id = "test.text";
    text.hive = "HKCU";
    text.key = key;
    text.valueName = "Text";
    text.valueType = "sz";
    text.text = "value";
    actions.push_back(text);

    osp::prepare::Action number;
    number.kind = osp::prepare::ActionKind::RegistrySet;
    number.id = "test.number";
    number.hive = "HKCU";
    number.key = key;
    number.valueName = "Number";
    number.valueType = "dword";
    number.dword = 7;
    actions.push_back(number);

    const osp::prepare::ExecResult applied = osp::prepare::executeActions(actions);
    REQUIRE(applied.ok);
    CHECK(applied.applied == 2);
    CHECK(applied.journal.entries.size() == 2);
    CHECK_FALSE(applied.journal.entries[0].existed);

    osp::regio::Key handle = osp::regio::open(osp::regio::Hive::CurrentUser, key, false, error);
    REQUIRE(handle.valid());
    osp::regio::Value value;
    bool exists = false;
    CHECK(osp::regio::readValue(handle, "Text", value, exists, error));
    CHECK(exists);
    CHECK(value.text == "value");
    CHECK(osp::regio::readValue(handle, "Number", value, exists, error));
    CHECK(exists);
    CHECK(value.dword == 7);
    handle.close();

    const osp::prepare::ExecResult reverted = osp::prepare::rollback(applied.journal, false);
    REQUIRE(reverted.ok);

    handle = osp::regio::open(osp::regio::Hive::CurrentUser, key, false, error);
    if (handle.valid())
    {
        CHECK(osp::regio::readValue(handle, "Text", value, exists, error));
        CHECK_FALSE(exists);
    }
    handle.close();

    osp::regio::deleteTree(osp::regio::Hive::CurrentUser, key, error);
}

TEST_CASE("prepare: execute stops at the first failure and keeps the journal")
{
    std::vector<osp::prepare::Action> actions;

    osp::prepare::Action bad;
    bad.kind = osp::prepare::ActionKind::RegistrySet;
    bad.id = "test.badHive";
    bad.hive = "HKCR";
    bad.key = "Whatever";
    bad.valueName = "X";
    bad.valueType = "sz";
    bad.text = "x";
    actions.push_back(bad);

    const osp::prepare::ExecResult result = osp::prepare::executeActions(actions);
    CHECK_FALSE(result.ok);
    CHECK(result.failed == 1);
    CHECK(result.applied == 0);
    CHECK_FALSE(result.error.empty());
}

TEST_CASE("prepare: anti-rogue mode cleans the promotion payloads")
{
    osp::config::Config cfg;
    cfg.sysprep.mode = "antiRogue";
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);

    const osp::prepare::Action* softInst = findAction(plan, "sysprep.antiRogue.softInst");
    REQUIRE(softInst != nullptr);
    CHECK(softInst->kind == osp::prepare::ActionKind::DeleteTree);
    CHECK(softInst->path == "C:\\SoftInst");
    CHECK(softInst->irreversible);

    const osp::prepare::Action* hklm = findAction(plan, "sysprep.antiRogue.runOnce.hklm");
    REQUIRE(hklm != nullptr);
    CHECK(hklm->kind == osp::prepare::ActionKind::RegistryDelete);
    CHECK(hklm->valueName == "inst.vbs");
    REQUIRE(findAction(plan, "sysprep.antiRogue.runOnce.hkcu") != nullptr);

    // classic 不产生任何清理动作
    osp::config::Config classic;
    classic.sysprep.mode = "classic";
    const osp::prepare::Plan plain = osp::prepare::build(classic, testOptions());
    CHECK(findAction(plain, "sysprep.antiRogue.softInst") == nullptr);
}

TEST_CASE("prepare: volume mode warns that it behaves like classic")
{
    osp::config::Config cfg;
    cfg.sysprep.mode = "volume";
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);
    const bool warned = std::any_of(plan.warnings.begin(), plan.warnings.end(), [](const std::string& text) {
        return text.find("大客户高级") != std::string::npos;
    });
    CHECK(warned);
}

TEST_CASE("prepare: hibernate carries an undo command")
{
    osp::config::Config cfg;
    cfg.optimization.enableHibernate = true;
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    const osp::prepare::Action* hibernate = findAction(plan, "optimization.enableHibernate");
    REQUIRE(hibernate != nullptr);
    CHECK(hibernate->undoCommand.find("/hibernate off") != std::string::npos);
}

TEST_CASE("prepare: self-test writes and restores HKCU values")
{
    std::string report;
    std::string error;
    CHECK(osp::prepare::selfTest(report, error));
    CHECK(report.find("prepare selftest OK") != std::string::npos);
    CHECK(error.empty());
}

TEST_CASE("prepare: deleting a registry key is idempotent")
{
    const std::string key = "Software\\OpenSysprepTool\\NoSuchKey";
    std::string error;
    osp::regio::deleteTree(osp::regio::Hive::CurrentUser, key, error);

    osp::prepare::Action action;
    action.kind = osp::prepare::ActionKind::RegistryDeleteKey;
    action.id = "test.deleteKey";
    action.hive = "HKCU";
    action.key = key;
    action.valueType = "sz";

    const osp::prepare::ExecResult result = osp::prepare::executeActions({action});
    CHECK(result.ok);
    CHECK(result.applied == 1);
    CHECK(result.journal.entries.empty()); // 不可回滚的动作不进 journal
}

TEST_CASE("prepare: 3010 / 1641 是「成功但需重启」，不算失败")
{
    // 实测：pnputil /delete-driver 在设备还在用时会返回 3010，包其实已经删掉了。
    // 按「非 0 即失败」处理会让整份计划停在第一个这样的动作上，后面的都跑不到。
    const auto runWithExit = [](const char* code) {
        osp::prepare::Action action;
        action.kind = osp::prepare::ActionKind::RunCommand;
        action.id = "test.exit";
        action.program = "cmd.exe";
        action.arguments = std::string("/c exit ") + code;
        return osp::prepare::executeActions({action});
    };

    const osp::prepare::ExecResult reboot = runWithExit("3010");
    CHECK(reboot.ok);
    CHECK(reboot.applied == 1);
    CHECK(reboot.failed == 0);
    bool noted = false;
    for (const std::string& line : reboot.log)
    {
        if (line.find("成功，但需要重启") != std::string::npos)
        {
            noted = true;
        }
    }
    CHECK(noted);

    CHECK(runWithExit("1641").ok);
    // 真正的错误码不能顺带被放过
    const osp::prepare::ExecResult failed = runWithExit("2");
    CHECK_FALSE(failed.ok);
    CHECK(failed.failed == 1);
}

TEST_CASE("prepare: delete tree removes a single file as well as directory contents")
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "ospt_prepare_delete_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path file = dir / "residue.xml";
    {
        std::ofstream out(file);
        out << "x";
    }
    REQUIRE(fs::exists(file));

    osp::prepare::Action action;
    action.kind = osp::prepare::ActionKind::DeleteTree;
    action.id = "test.deleteFile";
    action.path = (dir / "residue.xml").string();

    const osp::prepare::ExecResult result = osp::prepare::executeActions({action});
    CHECK(result.ok);
    CHECK_FALSE(fs::exists(file));

    // 再跑一次：不存在时跳过而不是报错
    const osp::prepare::ExecResult again = osp::prepare::executeActions({action});
    CHECK(again.ok);
    CHECK_FALSE(again.warnings.empty());

    fs::remove_all(dir, ec);
}

TEST_CASE("prepare: 智能转移虚拟内存选剩余空间最大的分区")
{
    // SC 的 Rb_SmartMovePageFile 就是这件事：只搬位置，大小仍交给系统（0 0）
    {
        osp::config::Config cfg;
        cfg.optimization.autoPagefileDrive = true;
        osp::prepare::Options options = osp::prepare::defaultOptions();
        options.systemDrive = "C:\\";
        options.pagefileCandidates = {
            {"D:", 100ull * 1024 * 1024 * 1024}, {"E:", 300ull * 1024 * 1024 * 1024}
        };

        const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
        REQUIRE(plan.ok);
        const osp::prepare::Action* action = findAction(plan, "optimization.autoPagefileDrive");
        REQUIRE(action != nullptr);
        CHECK(action->requiresReboot);
        REQUIRE(action->multi.size() == 2);
        CHECK(action->multi[0] == "C:\\pagefile.sys 2 2");
        CHECK(action->multi[1] == "E:\\pagefile.sys 0 0");
    }

    // 并列时按盘符取前者，保证同样输入同样输出
    {
        osp::config::Config cfg;
        cfg.optimization.autoPagefileDrive = true;
        osp::prepare::Options options = osp::prepare::defaultOptions();
        options.systemDrive = "C:\\";
        options.pagefileCandidates = {{"E:", 200ull}, {"D:", 200ull}};

        const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
        REQUIRE(plan.ok);
        const osp::prepare::Action* action = findAction(plan, "optimization.autoPagefileDrive");
        REQUIRE(action != nullptr);
        CHECK(action->multi.back() == "D:\\pagefile.sys 0 0");
    }

    // 没有别的固定磁盘：退回系统盘，并明确告警而不是静默失败
    {
        osp::config::Config cfg;
        cfg.optimization.autoPagefileDrive = true;
        osp::prepare::Options options = osp::prepare::defaultOptions();
        options.systemDrive = "C:\\";
        options.pagefileCandidates = {}; // 空 = 退回现场枚举；本机有别的盘就会选中它

        const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
        CHECK(plan.ok);
        const osp::prepare::Action* action = findAction(plan, "optimization.autoPagefileDrive");
        REQUIRE(action != nullptr);
        CHECK_FALSE(action->multi.empty());
        CHECK(action->multi.back().find("pagefile.sys 0 0") != std::string::npos);
    }
}

TEST_CASE("prepare: 指定分区与智能转移同时开启时以指定为准并告警")
{
    osp::config::Config cfg;
    cfg.optimization.autoPagefileDrive = true;
    cfg.optimization.pageFileTarget = "F:\\";
    osp::prepare::Options options = osp::prepare::defaultOptions();
    options.systemDrive = "C:\\";
    options.pagefileCandidates = {{"E:", 999ull * 1024 * 1024 * 1024}};

    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);
    // 动作落在「指定分区」这条腿上
    const osp::prepare::Action* action = findAction(plan, "optimization.pageFileTarget");
    REQUIRE(action != nullptr);
    CHECK(action->multi.back() == "F:\\pagefile.sys 0 0");
    CHECK(findAction(plan, "optimization.autoPagefileDrive") == nullptr);

    bool warned = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("同时开启") != std::string::npos)
        {
            warned = true;
        }
    }
    CHECK(warned);
}

TEST_CASE("prepare: 两个开关都不开时不碰 PagingFiles")
{
    osp::config::Config cfg;
    osp::prepare::Options options = osp::prepare::defaultOptions();
    options.systemDrive = "C:\\";
    options.pagefileCandidates = {{"D:", 1024ull * 1024 * 1024}};

    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);
    CHECK(findAction(plan, "optimization.pageFileTarget") == nullptr);
    CHECK(findAction(plan, "optimization.autoPagefileDrive") == nullptr);
}

TEST_CASE("prepare: 我的文档与收藏夹走离线 hive，智能/指定两种目标都对")
{
    // 指定目录（Rb_Diy）：直接用配置里的路径
    {
        osp::config::Config cfg;
        cfg.optimization.moveDocuments = true;
        cfg.optimization.documentsSmart = false;
        cfg.optimization.myDocumentsTarget = "D:\\Docs";
        cfg.optimization.moveFavorites = true;
        cfg.optimization.favoritesSmart = false;
        cfg.optimization.favoritesTarget = "D:\\Favs";

        osp::prepare::Options options = osp::prepare::defaultOptions();
        const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
        REQUIRE(plan.ok);

        const osp::prepare::Action* docs = findAction(plan, "optimization.myDocumentsTarget");
        REQUIRE(docs != nullptr);
        CHECK(docs->kind == osp::prepare::ActionKind::HiveSet);
        CHECK(docs->hiveFile.find("NTUSER.DAT") != std::string::npos);
        CHECK(docs->key.find("User Shell Folders") != std::string::npos);
        CHECK(docs->valueName == "Personal");
        CHECK(docs->text == "D:\\Docs");
        CHECK(docs->valueType == "expandSz");

        const osp::prepare::Action* favs = findAction(plan, "optimization.moveFavorites");
        REQUIRE(favs != nullptr);
        CHECK(favs->valueName == "Favorites");
        CHECK(favs->text == "D:\\Favs");
    }

    // 智能转移（Rb_Smart）：选剩余最大的非系统盘
    {
        osp::config::Config cfg;
        cfg.optimization.moveDocuments = true;
        cfg.optimization.documentsSmart = true;
        cfg.optimization.myDocumentsTarget = "D:\\Ignored";

        osp::prepare::Options options = osp::prepare::defaultOptions();
        options.pagefileCandidates = {
            {"E:", 500ull * 1024 * 1024 * 1024}, {"F:", 900ull * 1024 * 1024 * 1024}
        };
        const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
        REQUIRE(plan.ok);

        const osp::prepare::Action* docs = findAction(plan, "optimization.myDocumentsTarget");
        REQUIRE(docs != nullptr);
        // 智能模式下忽略显式路径，改用剩余最大的 F:
        CHECK(docs->text == "F:\\My Documents");
    }

    // 没有第二个固定盘：按 SC 的说明「条件不成立则不转移」
    {
        osp::config::Config cfg;
        cfg.optimization.moveDocuments = true;
        cfg.optimization.documentsSmart = true;

        osp::prepare::Options options = osp::prepare::defaultOptions();
        options.pagefileCandidates = {}; // 现场枚举；本机有别的盘就会选到它
        const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
        CHECK(plan.ok);
        // 无论是否转移成功，都不许抛异常或产出空路径的动作
        const osp::prepare::Action* docs = findAction(plan, "optimization.myDocumentsTarget");
        if (docs != nullptr)
        {
            CHECK(!docs->text.empty());
        }
    }
}

TEST_CASE("prepare: IE 主页同步写三个落点（机器默认两个 + 默认用户 hive）")
{
    osp::config::Config cfg;
    cfg.optimization.saveIeHomePage = true;
    cfg.optimization.ieHomePage = "http://example.com/osp";

    osp::prepare::Options options = osp::prepare::defaultOptions();
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    // 机器默认：IE 首次运行时把这两个值复制进用户 HKCU（微软 unattend 的 Home_Page 同路）
    const osp::prepare::Action* machine = findAction(plan, "optimization.saveIeHomePage.machine");
    REQUIRE(machine != nullptr);
    CHECK(machine->kind == osp::prepare::ActionKind::RegistrySet);
    CHECK(machine->hive == "HKLM");
    CHECK(machine->key == "SOFTWARE\\Microsoft\\Internet Explorer\\Main");
    CHECK(machine->valueName == "Start Page");
    CHECK(machine->text == "http://example.com/osp");

    const osp::prepare::Action* defaultPage = findAction(plan, "optimization.saveIeHomePage.defaultPageUrl");
    REQUIRE(defaultPage != nullptr);
    CHECK(defaultPage->hive == "HKLM");
    CHECK(defaultPage->valueName == "Default_Page_URL");
    CHECK(defaultPage->text == "http://example.com/osp");

    // 默认用户 hive：直接写进去，新用户连「首次运行」都不用等
    const osp::prepare::Action* ie = findAction(plan, "optimization.saveIeHomePage");
    REQUIRE(ie != nullptr);
    CHECK(ie->kind == osp::prepare::ActionKind::HiveSet);
    CHECK(ie->valueName == "Start Page");
    CHECK(ie->text == "http://example.com/osp");
    // 留着 tolerateFailure 是为了 hive 被占用时不拖垮整份封装；
    // 机器默认那两条已经落地，主页照样同步得到
    CHECK(ie->tolerateFailure);

    // 三个落点的值必须一致 —— 不一致就是「机器默认是新站、老用户还是旧站」
    REQUIRE(plan.actions.size() >= 3);
}

TEST_CASE("prepare: 默认用户 hive 不存在时 IE 主页只写机器默认，并如实告警")
{
    osp::config::Config cfg;
    cfg.optimization.saveIeHomePage = true;
    cfg.optimization.ieHomePage = "http://example.com/osp";
    cfg.optimization.defaultUserHive = "T:\\no-such-dir\\ntuser.dat";

    osp::prepare::Options options = osp::prepare::defaultOptions();
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    CHECK(findAction(plan, "optimization.saveIeHomePage") == nullptr);
    CHECK(findAction(plan, "optimization.saveIeHomePage.machine") != nullptr);
    bool warned = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("同步 IE 主页：找不到默认用户配置") != std::string::npos)
        {
            warned = true;
        }
    }
    CHECK(warned);
}

TEST_CASE("prepare: 转移收藏夹时把封装前的收藏夹数据一起搬过去")
{
    namespace fs = std::filesystem;
    const fs::path source = fs::temp_directory_path() / "ospt_prepare_fav_src";
    std::error_code ec;
    fs::remove_all(source, ec);
    fs::create_directories(source / "Sub", ec);
    {
        std::ofstream out(source / "bookmark.url");
        out << "[InternetShortcut]\r\nURL=http://fav.test/\r\n";
    }
    REQUIRE(fs::exists(source / "bookmark.url"));

    osp::config::Config cfg;
    cfg.optimization.moveFavorites = true;
    cfg.optimization.favoritesSmart = false;
    cfg.optimization.favoritesTarget = "D:\\Favs";
    cfg.optimization.favoritesSource = source.string();

    osp::prepare::Options options = testOptions();
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    // 改路径的那条动作还在
    CHECK(findAction(plan, "optimization.moveFavorites") != nullptr);
    // 数据也要搬：只改路径等于给新用户一个空收藏夹
    const osp::prepare::Action* copy = findAction(plan, "optimization.moveFavorites.data");
    REQUIRE(copy != nullptr);
    CHECK(copy->kind == osp::prepare::ActionKind::CopyTree);
    CHECK(copy->path == source.string());
    CHECK(copy->destination == "D:\\Favs");
    // 搬数据是可回滚的复制，不是移动
    CHECK_FALSE(copy->irreversible);

    fs::remove_all(source, ec);
}

TEST_CASE("prepare: 找不到封装前的收藏夹就只改路径，并如实告警")
{
    osp::config::Config cfg;
    cfg.optimization.moveFavorites = true;
    cfg.optimization.favoritesSmart = false;
    cfg.optimization.favoritesTarget = "D:\\Favs";
    cfg.optimization.favoritesSource = "T:\\no-such-favorites";

    osp::prepare::Options options = testOptions();
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    CHECK(findAction(plan, "optimization.moveFavorites") != nullptr);
    CHECK(findAction(plan, "optimization.moveFavorites.data") == nullptr);
    bool warned = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("同步收藏夹数据：找不到封装前的收藏夹目录") != std::string::npos)
        {
            warned = true;
        }
    }
    CHECK(warned);
}

TEST_CASE("prepare: 收藏夹目标指到公共/所有用户位置必须明确告警")
{
    // Win10 上 C:\Users\Public\Favorites 默认不存在，IE 也不读它；
    // 配上去不会报错，但一条收藏夹都不会显示 —— 不许它悄悄过去。
    osp::config::Config cfg;
    cfg.optimization.moveFavorites = true;
    cfg.optimization.favoritesSmart = false;
    cfg.optimization.favoritesTarget = "C:\\Users\\Public\\Favorites";

    osp::prepare::Options options = testOptions();
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);

    bool warned = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("公共/所有用户位置") != std::string::npos)
        {
            warned = true;
        }
    }
    CHECK(warned);
}

TEST_CASE("prepare: 默认用户 hive 路径可覆盖")
{
    osp::config::Config cfg;
    cfg.optimization.moveDocuments = true;
    cfg.optimization.documentsSmart = false;
    cfg.optimization.myDocumentsTarget = "D:\\Docs";
    cfg.optimization.defaultUserHive = "T:\\copy\\ntuser.dat";

    osp::prepare::Options options = osp::prepare::defaultOptions();
    const osp::prepare::Plan plan = osp::prepare::build(cfg, options);
    REQUIRE(plan.ok);
    const osp::prepare::Action* docs = findAction(plan, "optimization.myDocumentsTarget");
    REQUIRE(docs != nullptr);
    CHECK(docs->hiveFile == "T:\\copy\\ntuser.dat");
}

TEST_CASE("prepare: OEM 页的注册姓名/单位、IE 标题与底部落到实测位置")
{
    // 依据 Scpt 的 OEM 页加载函数（0x8e2d00–0x8e3120）：这些值就是从那几个键读回来的，
    // 所以写入位置必须是同一批键。
    osp::config::Config cfg;
    cfg.systemInfo.registeredName = "示例公司";
    cfg.systemInfo.registeredOrg = "示例单位";
    cfg.oem.ieTitle = "示例定制浏览器";
    cfg.oem.ieBottom = "示例内网";
    // 默认用户 hive：造一个真文件，否则那两条 HiveSet 会被跳过（这是有意的降级）
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "osp-prepare-oem";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path hive = dir / "NTUSER.DAT";
    {
        std::ofstream out(hive, std::ios::binary);
        out << "hive";
    }
    cfg.optimization.defaultUserHive = hive.string();

    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);

    const osp::prepare::Action* name = findAction(plan, "oem.registeredName");
    REQUIRE(name != nullptr);
    CHECK(name->kind == osp::prepare::ActionKind::RegistrySet);
    CHECK(name->hive == "HKLM");
    CHECK(name->key == "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");
    CHECK(name->valueName == "RegisteredOwner");
    CHECK(name->text == "示例公司");

    const osp::prepare::Action* unit = findAction(plan, "oem.registeredUnit");
    REQUIRE(unit != nullptr);
    CHECK(unit->valueName == "RegisteredOrganization");
    CHECK(unit->text == "示例单位");

    // IE 标题栏：默认用户 hive 的 IE\\Main\\Window Title（不是主页）
    const osp::prepare::Action* title = findAction(plan, "oem.ieTitle");
    REQUIRE(title != nullptr);
    CHECK(title->kind == osp::prepare::ActionKind::HiveSet);
    CHECK(title->key == "Software\\Microsoft\\Internet Explorer\\Main");
    CHECK(title->valueName == "Window Title");
    CHECK(title->text == "示例定制浏览器");

    // IE 底部：Zones\\3 的 DisplayName —— IE 状态栏右下角那个区域名
    const osp::prepare::Action* bottom = findAction(plan, "oem.ieBottom");
    REQUIRE(bottom != nullptr);
    CHECK(bottom->kind == osp::prepare::ActionKind::HiveSet);
    CHECK(bottom->key == "Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Zones\\3");
    CHECK(bottom->valueName == "DisplayName");
    CHECK(bottom->text == "示例内网");

    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("prepare: 开始菜单五项各落到 CLSID 对应位置，图标落成文件")
{
    osp::config::Config cfg;
    cfg.oem.menuName = "示例技术支持";
    cfg.oem.menuTip = "点这里找我们";
    cfg.oem.menuRightClick = "示例说明";
    cfg.oem.menuAction = "https://example.invalid/help";
    cfg.oem.menuIcon = "C:\\src\\brand.ico";

    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);
    const std::string clsid = "SOFTWARE\\Classes\\CLSID\\{2559a1f6-21d7-11d4-bdaf-00c04f60b9f0}";

    const osp::prepare::Action* name = findAction(plan, "oem.menuName");
    REQUIRE(name != nullptr);
    CHECK(name->key == clsid);
    CHECK(name->valueName.empty()); // 默认值就是菜单上显示的那行字
    CHECK(name->text == "示例技术支持");

    const osp::prepare::Action* tip = findAction(plan, "oem.menuTip");
    REQUIRE(tip != nullptr);
    CHECK(tip->key == clsid);
    CHECK(tip->valueName == "InfoTip");

    const osp::prepare::Action* actionRun = findAction(plan, "oem.menuAction");
    REQUIRE(actionRun != nullptr);
    CHECK(actionRun->key == clsid + "\\Instance\\InitPropertyBag");
    CHECK(actionRun->valueName == "Command");
    CHECK(actionRun->text == "https://example.invalid/help");

    const osp::prepare::Action* rc = findAction(plan, "oem.menuRightClick");
    REQUIRE(rc != nullptr);
    CHECK(rc->key == clsid + "\\Instance\\InitPropertyBag");
    CHECK(rc->valueName == "Param1");

    // 图标：两个文件名各复制一份（SC 两个都写），DefaultIcon 用 %SystemRoot% 而不是编死盘符
    const osp::prepare::Action* icon1 = findAction(plan, "oem.menuIcon.OemLink.ico");
    const osp::prepare::Action* icon2 = findAction(plan, "oem.menuIcon.OemLinkIcon.ico");
    REQUIRE(icon1 != nullptr);
    REQUIRE(icon2 != nullptr);
    CHECK(icon1->kind == osp::prepare::ActionKind::FileCopy);
    CHECK(icon1->path == "C:\\src\\brand.ico");
    CHECK(icon1->destination.find("OemLink.ico") != std::string::npos);
    CHECK(icon2->destination.find("OemLinkIcon.ico") != std::string::npos);

    const osp::prepare::Action* defaultIcon = findAction(plan, "oem.menuIcon");
    REQUIRE(defaultIcon != nullptr);
    CHECK(defaultIcon->key == clsid + "\\DefaultIcon");
    CHECK(defaultIcon->valueType == "expandSz");
    CHECK(defaultIcon->text == "%SystemRoot%\\system32\\OemLink.ico");
}

TEST_CASE("prepare: networkLocation 关闭 Win7「设置网络位置」向导")
{
    osp::config::Config cfg;
    cfg.optimization.networkLocation = "work";
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    REQUIRE(plan.ok);
    const osp::prepare::Action* action = findAction(plan, "optimization.networkLocation");
    REQUIRE(action != nullptr);
    CHECK(action->hive == "HKLM");
    CHECK(action->key == "SYSTEM\\CurrentControlSet\\Control\\Network\\NewNetworkWindowOff");
    CHECK(action->valueName.empty());
    CHECK(action->dword == 1);
}

TEST_CASE("prepare: 菜单名称或链接动作缺一个时给出告警，而不是静默生成半截项")
{
    osp::config::Config cfg;
    cfg.oem.menuName = "只有名字";
    const osp::prepare::Plan plan = osp::prepare::build(cfg, testOptions());
    bool warned = false;
    for (const std::string& warning : plan.warnings)
    {
        if (warning.find("开始菜单信息") != std::string::npos)
        {
            warned = true;
        }
    }
    CHECK(warned);
}