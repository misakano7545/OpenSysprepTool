#include <doctest/doctest.h>

#include <string>

#include "core/config.hpp"
#include "core/scimport.hpp"

namespace {

std::string fixturePath(const char* name)
{
    return std::string(OSP_FIXTURE_DIR) + "\\" + name;
}

void checkSampleMapping(const osp::config::Config& cfg)
{
    CHECK(cfg.systemInfo.registeredName == "TestUser");
    CHECK(cfg.systemInfo.registeredOrg == "TestOrg");
    CHECK(cfg.systemInfo.serialNumber == "12345-ABCDE-67890-FGHIJ-KLMNO");
    CHECK(cfg.systemInfo.computerNameMode == "prefixRandom");
    CHECK(cfg.systemInfo.computerName == "SC-");
    CHECK(cfg.systemInfo.bootMenuTimeoutSec == 7);

    CHECK(cfg.optimization.closeNumLock);
    CHECK(cfg.optimization.enableHibernate);
    CHECK(cfg.optimization.moveDocuments);
    CHECK(cfg.optimization.moveFavorites);
    CHECK(cfg.optimization.pageFileDrive == "D:");
    CHECK(cfg.optimization.pageFileSizeMode == "multiplier");
    CHECK(cfg.optimization.pageFileMinMultiplier == doctest::Approx(1.5));
    CHECK(cfg.optimization.pageFileMaxMultiplier == doctest::Approx(3.0));
    CHECK(cfg.optimization.autoSetIp);
    CHECK(cfg.optimization.ipMode == "random");
    CHECK(cfg.optimization.ipRandomBase == "192.168.5");
    CHECK(cfg.optimization.ipRandomOctetStart == 10);
    CHECK(cfg.optimization.ipRandomOctetEnd == 200);
    CHECK(cfg.optimization.subnetMask == "255.255.255.0");
    CHECK(cfg.optimization.gateway == "192.168.5.1");
    CHECK(cfg.optimization.dnsPreferred == "8.8.8.8");
    CHECK(cfg.optimization.dnsAlternate == "1.1.1.1");
    CHECK(cfg.optimization.autoNetworkLocation);
    CHECK(cfg.optimization.networkLocation == "work");
    CHECK(cfg.optimization.closeRebootDialog);
    CHECK(cfg.optimization.clearSrsDrivers);
    CHECK(cfg.optimization.setResolution);
    CHECK(cfg.optimization.saveIeHomePage);
    CHECK(cfg.optimization.pinTaskbarItems);
    REQUIRE(cfg.optimization.lockTaskbarFiles.size() == 1);
    CHECK(cfg.optimization.lockTaskbarFiles[0] == "C:\\app.exe");

    CHECK(cfg.firstLogon.rebootAfterRun);
    CHECK(cfg.firstLogon.syncIeFavorites);
    CHECK(cfg.firstLogon.resolutionX == 1920);
    CHECK(cfg.firstLogon.resolutionY == 1080);
    CHECK(cfg.firstLogon.refreshRate == 60);

    CHECK(cfg.deploy.module == "grid");
    CHECK(cfg.deploy.background == "multi");
    CHECK(cfg.deploy.backgroundImage == "C:\\bg");
    CHECK(cfg.deploy.imageSwitchSeconds == 5);
    CHECK(cfg.deploy.titleText == "Deploying...");
    CHECK(cfg.deploy.titleEnabled);
    CHECK(cfg.deploy.deployResolutionX == 1600);
    CHECK(cfg.deploy.deployResolutionY == 900);
    CHECK(cfg.deploy.fontColor == "#0080FF");
    CHECK(cfg.deploy.skipOobe);
    CHECK(cfg.deploy.blockVirtualMachine);
    CHECK(cfg.deploy.verifyIntegrity);
    REQUIRE(cfg.deploy.tamperFiles.size() == 1);
    CHECK(cfg.deploy.tamperFiles[0].path == "C:\\locked.bin");
    CHECK(cfg.deploy.tamperFiles[0].md5 == "0123456789abcdef0123456789abcdef");
    CHECK(cfg.deploy.tamperFiles[0].tip == "Tampered!");
    CHECK(cfg.deploy.autoCreateUser);
    CHECK(cfg.deploy.userName == "alice");
    CHECK(cfg.deploy.userGroup == "Administrators");

    CHECK(cfg.deploy.progressBarStyle == "fillet");
    CHECK(cfg.deploy.showInstallTimer);
    CHECK(cfg.deploy.showElapsed);
    CHECK(cfg.deploy.showSystemTime);
    CHECK(cfg.deploy.enableHotkeys);
    CHECK(cfg.deploy.hotkeys[0].tip == "F1:Task Manager");
    CHECK(cfg.deploy.hotkeys[0].key == "F1");
    CHECK(cfg.deploy.hotkeys[0].tool == "%windir%\\system32\\taskmgr.exe");
    CHECK(cfg.deploy.hotkeys[1].key == "F2");

    REQUIRE(cfg.deploy.moduleStyles.count("grid") == 1);
    const auto& grid = cfg.deploy.moduleStyles.at("grid");
    CHECK(grid.fontColor == "#FFFFFF");
    CHECK(grid.fontHotColor == "#EC6026");
    CHECK(grid.barColor == "#EAEAEA");
    CHECK(grid.barHotColor == "#1295F1");
    CHECK(grid.stageTitles[0] == "Init");
    CHECK(grid.stageTexts[3] == "Finish text");

    CHECK(cfg.sysprep.mode == "classic");
    CHECK_FALSE(cfg.sysprep.generateNewSid);
    CHECK(cfg.sysprep.uninstallDrivers);
    CHECK(cfg.sysprep.loadSrsDrivers);
    CHECK(cfg.sysprep.transferDesktopFiles);
    CHECK(cfg.sysprep.cleanTemp);
    CHECK(cfg.sysprep.cleanDllCache);
    CHECK(cfg.sysprep.workgroup == "LAB");
    CHECK(cfg.sysprep.perServerLicensing);
    CHECK(cfg.sysprep.maxConnections == 12);
    CHECK(cfg.sysprep.autoLogon);
    CHECK(cfg.sysprep.autoLogonPassword == "secret");
    CHECK(cfg.sysprep.autoLogonCount == 3);
    CHECK(cfg.sysprep.restartSilent);

    REQUIRE(cfg.runPlan.size() == 5);
    CHECK(cfg.runPlan[0].phase == "preinstall");
    CHECK(cfg.runPlan[0].searchScope == "usbDrive");
    CHECK(cfg.runPlan[0].target == "setup.exe");
    CHECK(cfg.runPlan[0].arguments == "/silent");
    CHECK(cfg.runPlan[0].waitMode == "custom");
    CHECK(cfg.runPlan[0].waitSeconds == 15);
    CHECK(cfg.runPlan[0].windowStyle == "hidden");
    CHECK(cfg.runPlan[0].cleanup == "keep");

    CHECK(cfg.runPlan[1].phase == "install");
    CHECK(cfg.runPlan[1].searchScope == "systemPath");
    CHECK(cfg.runPlan[1].target == "cmd");
    CHECK(cfg.runPlan[1].arguments == "/c devmgmt.msc");
    CHECK(cfg.runPlan[1].waitMode == "noWait");

    // 第 5 列 = 1 → 任务后删除（SC 的 [..RunAfter] DeleteFile）
    CHECK(cfg.runPlan[2].phase == "postinstall");
    CHECK(cfg.runPlan[2].target == "C:\\Windows\\System32\\calc.exe");
    CHECK(cfg.runPlan[2].cleanup == "deleteFile");

    CHECK(cfg.runPlan[3].phase == "logon");
    CHECK(cfg.runPlan[3].waitMode == "wait");
    CHECK(cfg.runPlan[3].windowStyle == "normal");
    CHECK(cfg.runPlan[3].target == "C:\\Windows\\System32\\notepad.exe");

    // 第 1 列 2 = 删文件
    CHECK(cfg.runPlan[4].phase == "desktop");
    CHECK(cfg.runPlan[4].type == "deleteFile");
    CHECK(cfg.runPlan[4].target == "C:\\Windows\\Temp\\junk.tmp");
}

} // namespace

TEST_CASE("scimport: Scset.ini settings are mapped into osp::config::Config")
{
    const osp::scimport::ImportResult imported =
        osp::scimport::importScConfigFile(fixturePath("scset_sample.ini"));
    REQUIRE(imported.ok);
    CHECK(imported.format == "ini");
    checkSampleMapping(imported.config);

    bool sawVkpWarning = false;
    for (const std::string& warning : imported.warnings)
    {
        if (warning.find("VKPBIZBE") != std::string::npos)
        {
            sawVkpWarning = true;
        }
    }
    CHECK(sawVkpWarning);

    // 导入结果必须能作为正常配置继续走 JSON 往返
    const std::string json = osp::config::toJson(imported.config);
    const osp::config::ParseResult parsed = osp::config::fromJson(json);
    REQUIRE(parsed.ok);
    CHECK(osp::config::toJson(parsed.config) == json);
}

TEST_CASE("scimport: .sc archive is decrypted and yields the same config")
{
    const osp::scimport::ExtractResult archived =
        osp::scimport::extractScArchive(fixturePath("scdata_sample.sc"));
    REQUIRE(archived.ok);
    CHECK(archived.member == "Scset.ini");
    CHECK_FALSE(archived.bytes.empty());

    const osp::scimport::ImportResult imported =
        osp::scimport::importScConfigFile(fixturePath("scdata_sample.sc"));
    REQUIRE(imported.ok);
    CHECK(imported.format == "sc");
    checkSampleMapping(imported.config);
}

TEST_CASE("scimport: data-descriptor archive layout (real Scpt.exe .sc) imports the same")
{
    // 实机导出的 orig.sc 是 flag 0x000f + data descriptor，本地头里 CRC/大小写 0；
    // 校验字节取 modTime 高字节而不是 CRC 高字节。fixture 按这个布局生成。
    const osp::scimport::ExtractResult archived =
        osp::scimport::extractScArchive(fixturePath("scdata_descriptor.sc"));
    REQUIRE(archived.ok);
    CHECK(archived.member == "Scset.ini");

    const osp::scimport::ImportResult fromArchive =
        osp::scimport::importScConfigFile(fixturePath("scdata_descriptor.sc"));
    const osp::scimport::ImportResult fromIni =
        osp::scimport::importScConfigFile(fixturePath("scset_sample.ini"));
    REQUIRE(fromArchive.ok);
    REQUIRE(fromIni.ok);
    CHECK(osp::config::toJson(fromArchive.config) == osp::config::toJson(fromIni.config));
}

TEST_CASE("scimport: wrong password fails with a clear error")
{
    const osp::scimport::ExtractResult bad =
        osp::scimport::extractScArchive(fixturePath("scdata_sample.sc"), "wrong-password");
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("口令") != std::string::npos);
}

TEST_CASE("scimport: GBK encoded ini bytes are decoded before mapping")
{
    // “中文”的 GBK 字节 D6 D0 CE C4
    const std::string gbk = std::string("[System]\r\nFullName=") + "\xD6\xD0\xCE\xC4" + "\r\n";
    const osp::scimport::ImportResult imported = osp::scimport::importScConfigBytes(gbk, "gbk.ini");
    REQUIRE(imported.ok);
    CHECK(imported.config.systemInfo.registeredName == "中文");
}

TEST_CASE("scimport: [VKPBIZBE] keys all stay dropped (round 28: FCTJPTNN is a union switch)")
{
    // 第 28 轮更正：FCTJPTNN 是「绑定总裁装机联盟账户」开关，不是防篡改开关；
    // 防篡改只认 [Deploy] Tampering + TamperingList。
    const std::string withList = "[Deploy]\r\nTampering=0\r\n[TamperingList]\r\n"
                                 "C:\\a.bin=0123456789ABCDEF0123456789ABCDEF\r\n"
                                 "[VKPBIZBE]\r\nFCTJPTNN=1\r\nIOHKZBPQ=1\r\n";
    const osp::scimport::ImportResult a = osp::scimport::importScIniText(withList, "vkp.ini");
    REQUIRE(a.ok);
    CHECK_FALSE(a.config.deploy.verifyIntegrity);
    CHECK(a.config.deploy.tamperFiles.size() == 1);
    bool sawLicense = false;
    bool sawFct = false;
    for (const std::string& warning : a.warnings)
    {
        sawLicense = sawLicense || warning.find("[VKPBIZBE].IOHKZBPQ") != std::string::npos;
        sawFct = sawFct || warning.find("[VKPBIZBE].FCTJPTNN") != std::string::npos;
    }
    CHECK(sawLicense);
    CHECK(sawFct);

    // [Deploy] Tampering=1 + 清单才开校验
    const std::string tamperOn = "[Deploy]\r\nTampering=1\r\n[TamperingList]\r\n"
                                 "C:\\a.bin=0123456789ABCDEF0123456789ABCDEF\r\n";
    const osp::scimport::ImportResult b = osp::scimport::importScIniText(tamperOn, "tamper.ini");
    REQUIRE(b.ok);
    CHECK(b.config.deploy.verifyIntegrity);
}

TEST_CASE("scimport: red-line settings are dropped with warnings")
{
    const std::string text = "[System]\r\nDriveinstall=1\r\n[VKPBIZBE]\r\nFCTJPTNN=0\r\nBRXYDFWE=1\r\n"
                             "[TrueTrans.exe]\r\nshow=1\r\n[Deploy]\r\nAdpetip=tip\r\n";
    const osp::scimport::ImportResult imported = osp::scimport::importScIniText(text, "redline.ini");
    REQUIRE(imported.ok);
    REQUIRE(imported.warnings.size() >= 4);
    bool sawDrive = false;
    bool sawVkp = false;
    bool sawTrueTrans = false;
    bool sawAdpe = false;
    for (const std::string& warning : imported.warnings)
    {
        sawDrive = sawDrive || warning.find("Driveinstall") != std::string::npos;
        sawVkp = sawVkp || warning.find("VKPBIZBE") != std::string::npos;
        sawTrueTrans = sawTrueTrans || warning.find("TrueTrans") != std::string::npos;
        sawAdpe = sawAdpe || warning.find("Adpetip") != std::string::npos;
    }
    CHECK(sawDrive);
    CHECK(sawVkp);
    CHECK(sawTrueTrans);
    CHECK(sawAdpe);
    CHECK(imported.config.deploy.module == "grid");
}
