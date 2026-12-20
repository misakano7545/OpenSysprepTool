#include <doctest/doctest.h>

#include <cctype>
#include <string>

#include <nlohmann/json.hpp>

#include "core/sysinfo.hpp"

TEST_CASE("checkup report contains every required section")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();

    CHECK_FALSE(report.generatedAtUtc.empty());
    CHECK_FALSE(report.hostName.empty());
    CHECK_FALSE(report.os.version.empty());
    CHECK_FALSE(report.os.architecture.empty());
    CHECK_FALSE(report.partitions.empty());
    CHECK(report.requiredFiles.size() == 4);
    CHECK(report.cloneIndicators.size() == 4);
}

TEST_CASE("os version string is dotted numeric with four parts")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();

    int dots = 0;
    for (const char c : report.os.version)
    {
        if (c == '.')
        {
            ++dots;
        }
        else
        {
            CHECK(std::isdigit(static_cast<unsigned char>(c)) != 0);
        }
    }
    CHECK(dots == 3);

    CHECK(report.os.major >= 6); // 最低支持 Windows Vista 之后
}

TEST_CASE("exactly one partition is flagged as the system drive")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();

    int systemDrives = 0;
    for (const osp::sysinfo::PartitionInfo& p : report.partitions)
    {
        CHECK(p.drive.size() == 2);
        CHECK(p.drive[1] == ':');
        if (p.systemDrive)
        {
            ++systemDrives;
            CHECK(p.totalBytes > 0);
        }
        CHECK(p.usedBytes + p.freeBytes == p.totalBytes);
    }
    CHECK(systemDrives == 1);
}

TEST_CASE("sysprep availability matches the reported path")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();

    CHECK_FALSE(report.sysprep.exePath.empty());
    CHECK(report.sysprep.exePath.find("Sysprep") != std::string::npos);
    // available 与 exePath 必须自洽：路径非空即代表探测过该路径
    CHECK(report.sysprep.available == !report.sysprep.exePath.empty());
    CHECK_FALSE(report.sysprep.note.empty());
    // GeneralizationState 单独不能作为"已封装"判据，正常机器上它也是 7
    if (report.sysprep.imageState == "IMAGE_STATE_COMPLETE")
    {
        CHECK_FALSE(report.sysprep.sysprepPending);
    }
}

TEST_CASE("required file entries carry absolute paths")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();

    for (const osp::sysinfo::RequiredFile& f : report.requiredFiles)
    {
        CHECK_FALSE(f.path.empty());
        // 绝对路径：形如 C:\Windows\...
        CHECK(f.path.size() > 3);
        CHECK(f.path[1] == ':');
        if (f.exists)
        {
            CHECK(f.sizeBytes > 0);
        }
    }
}

TEST_CASE("json output parses and exposes the documented keys")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();
    const std::string text = osp::sysinfo::toJson(report);

    const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
    REQUIRE_FALSE(parsed.is_discarded());

    CHECK(parsed["schemaVersion"].get<int>() == 1);
    CHECK(parsed["os"]["version"].get<std::string>() == report.os.version);
    CHECK(parsed["os"]["architecture"].get<std::string>() == report.os.architecture);
    CHECK(parsed["partitions"].is_array());
    CHECK(parsed["partitions"].size() == report.partitions.size());
    CHECK(parsed["requiredFiles"].is_array());
    CHECK(parsed["cloneIndicators"].is_array());
    CHECK(parsed["antivirus"].contains("queried"));
    CHECK(parsed["antivirus"].contains("products"));
    CHECK(parsed["startupItems"].is_array());
    CHECK(parsed["isLikelyClone"].is_boolean());
    CHECK(parsed["warnings"].is_array());
}

TEST_CASE("summary text mentions every section header")
{
    const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();
    const std::string text = osp::sysinfo::toSummaryText(report);

    CHECK(text.find("[系统]") != std::string::npos);
    CHECK(text.find("[sysprep]") != std::string::npos);
    CHECK(text.find("[分区]") != std::string::npos);
    CHECK(text.find("[必备文件]") != std::string::npos);
    CHECK(text.find("[克隆版检测]") != std::string::npos);
    CHECK(text.find("[杀软]") != std::string::npos);
    CHECK(text.find("[启动项]") != std::string::npos);
}

TEST_CASE("sysinfo: blockingChecks only returns detected critical items")
{
    osp::sysinfo::CheckupReport report;

    osp::sysinfo::Check criticalHit;
    criticalHit.id = "pendingServicing";
    criticalHit.severity = "critical";
    criticalHit.detected = true;
    report.checks.push_back(criticalHit);

    osp::sysinfo::Check criticalClean;
    criticalClean.id = "bitlocker";
    criticalClean.severity = "critical";
    criticalClean.detected = false;
    report.checks.push_back(criticalClean);

    osp::sysinfo::Check warningHit;
    warningHit.id = "domainJoin";
    warningHit.severity = "warning";
    warningHit.detected = true;
    report.checks.push_back(warningHit);

    osp::sysinfo::Check infoHit;
    infoHit.id = "pendingFileRename";
    infoHit.severity = "info";
    infoHit.detected = true;
    report.checks.push_back(infoHit);

    const auto blocking = osp::sysinfo::blockingChecks(report);
    REQUIRE(blocking.size() == 1);
    CHECK(blocking.front()->id == "pendingServicing");
}

TEST_CASE("sysinfo: pending file rename is info, never blocking")
{
    // 这条来自上游实测：PFRO 在大量健康机器上存在，sysprep 不会因此失败。
    osp::sysinfo::CheckupReport report;
    const auto collected = osp::sysinfo::collect();
    for (const auto& check : collected.checks)
    {
        if (check.id == "pendingFileRename")
        {
            CHECK(check.severity == "info");
        }
        if (check.severity == "critical")
        {
            // critical 项只可能是这四条：
            //   pendingServicing / bitlocker —— 会让 generalize 直接失败的机器状态
            //   appxPackages    —— 装给某个用户却没 provision 给所有用户的 AppX（0x80073cf2）
            //   setup-state     —— 镜像本身不可部署（UNDEPLOYABLE）或找不到 sysprep.exe，
            //                      与 core/sysprep 的 blockers 一一对应，见 checkSetupState
            CHECK(
                (check.id == "pendingServicing" || check.id == "bitlocker" || check.id == "setup-state" ||
                 check.id == "appxPackages")
            );
        }
    }
    for (const osp::sysinfo::Check* hit : osp::sysinfo::blockingChecks(collected))
    {
        CHECK(
            (hit->id == "pendingServicing" || hit->id == "bitlocker" || hit->id == "setup-state" ||
             hit->id == "appxPackages")
        );
    }
}

TEST_CASE("sysinfo: collect evaluates every check with a known severity")
{
    const auto report = osp::sysinfo::collect();
    REQUIRE(report.checks.size() >= 8);

    const std::vector<std::string> expected{
        "pendingServicing",
        "pendingFileRename",
        "bitlocker",
        "domainJoin",
        "inPlaceUpgrade",
        "unattendResidue",
        "dirtyBit",
        "appxPackages",
    };
    for (const std::string& id : expected)
    {
        bool found = false;
        for (const auto& check : report.checks)
        {
            if (check.id == id)
            {
                found = true;
                CHECK_FALSE(check.title.empty());
                CHECK_FALSE(check.message.empty());
                CHECK_FALSE(check.resolution.empty());
                CHECK(
                    (check.severity == "critical" || check.severity == "warning" || check.severity == "info")
                );
            }
        }
        CHECK(found);
    }

    // JSON 里必须有 checks 与 blocking 两段
    const std::string json = osp::sysinfo::toJson(report);
    CHECK(json.find("\"checks\"") != std::string::npos);
    CHECK(json.find("\"blocking\"") != std::string::npos);
    CHECK(json.find("pendingServicing") != std::string::npos);
}

// ---- ImageState 分类：审核模式不是"已封装" ----
//
// 实机取证（Win10 19045 审核模式，Ctrl+Shift+F3）：
//   ImageState = IMAGE_STATE_SPECIALIZE_RESEAL_TO_AUDIT
//   OOBEInProgress = 1
// 旧实现把 OOBEInProgress=1 当成"待部署"，把 OEM 预装态误报成了克隆版。

TEST_CASE("sysinfo: audit mode is recognised, not treated as already sealed")
{
    using osp::sysinfo::SetupPhase;
    using osp::sysinfo::classifyImageState;

    CHECK(classifyImageState("IMAGE_STATE_SPECIALIZE_RESEAL_TO_AUDIT", true) == SetupPhase::AuditMode);
    CHECK(classifyImageState("IMAGE_STATE_GENERALIZE_RESEAL_TO_AUDIT", false) == SetupPhase::AuditMode);

    // OOBEInProgress=1 在审核模式下同样成立，不能把它当成强信号
    CHECK(classifyImageState("IMAGE_STATE_COMPLETE", true) == SetupPhase::Complete);
    CHECK(classifyImageState("IMAGE_STATE_COMPLETE", false) == SetupPhase::Complete);
}

TEST_CASE("sysinfo: only *_RESEAL_TO_OOBE counts as pending deployment")
{
    using osp::sysinfo::SetupPhase;
    using osp::sysinfo::classifyImageState;

    CHECK(classifyImageState("IMAGE_STATE_GENERALIZE_RESEAL_TO_OOBE", true) == SetupPhase::PendingOobe);
    CHECK(classifyImageState("IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE", false) == SetupPhase::PendingOobe);

    CHECK(classifyImageState("IMAGE_STATE_UNDEPLOYABLE", false) == SetupPhase::Undeployable);
    CHECK(classifyImageState("", true) == SetupPhase::Unknown);
    CHECK(classifyImageState("IMAGE_STATE_WHATEVER_NEW", false) == SetupPhase::Unknown);
}

// ---- 封装态这条体检项：必须与 core/sysprep 的 blockers 同步 ----
//
// 实机踩到的坑：虚拟机上 ImageState=IMAGE_STATE_UNDEPLOYABLE，
// --prepare 把「镜像状态不可部署」列进 blockers（对），
// --checkup 却一条 critical 都不出（错）。两条路径对同一台机器给出矛盾结论，
// verify_prepare.py 的「阻塞项与体检 critical 项一致」直接红。
TEST_CASE("sysinfo: setup-state check mirrors the sysprep blockers")
{
    using osp::sysinfo::setupStateCheck;
    using osp::sysinfo::SysprepInfo;

    SUBCASE("UNDEPLOYABLE 是阻塞项，不是提示")
    {
        SysprepInfo info;
        info.available = true;
        info.imageState = "IMAGE_STATE_UNDEPLOYABLE";
        info.phase = "undeployable";
        const osp::sysinfo::Check check = setupStateCheck(info);
        CHECK(check.id == "setup-state");
        CHECK(check.detected);
        CHECK(check.severity == "critical");
        CHECK(check.title.find("不可部署") != std::string::npos);
        // 原始取值要能追到，不能只剩一句中文
        CHECK(check.evidence.find("IMAGE_STATE_UNDEPLOYABLE") != std::string::npos);
    }

    SUBCASE("已 generalize 等 OOBE 是提示，不是阻塞")
    {
        SysprepInfo info;
        info.available = true;
        info.imageState = "IMAGE_STATE_GENERALIZE_RESEAL_TO_OOBE";
        info.phase = "pendingOobe";
        info.sysprepPending = true;
        const osp::sysinfo::Check check = setupStateCheck(info);
        CHECK(check.detected);
        CHECK(check.severity == "warning");
    }

    SUBCASE("审核模式只作说明，不吓人")
    {
        SysprepInfo info;
        info.available = true;
        info.imageState = "IMAGE_STATE_SPECIALIZE_RESEAL_TO_AUDIT";
        info.phase = "auditMode";
        info.auditMode = true;
        const osp::sysinfo::Check check = setupStateCheck(info);
        CHECK(check.detected);
        CHECK(check.severity == "info");
        CHECK(check.title.find("审核模式") != std::string::npos);
    }

    SUBCASE("正常完成态不出条目，但仍要带处理建议")
    {
        SysprepInfo info;
        info.available = true;
        info.imageState = "IMAGE_STATE_COMPLETE";
        info.phase = "complete";
        const osp::sysinfo::Check check = setupStateCheck(info);
        CHECK_FALSE(check.detected);
        // verify_prepare.py 要求每条体检项都有 resolution（含未命中的），
        // 语义是「用户看到这条时该怎么办」；正常态就写「不用处理」。
        CHECK_FALSE(check.resolution.empty());
    }

    SUBCASE("没有 sysprep.exe 本身就是阻塞")
    {
        SysprepInfo info;
        info.available = false;
        info.exePath = "C:\\Windows\\System32\\Sysprep\\sysprep.exe";
        info.phase = "unknown";
        const osp::sysinfo::Check check = setupStateCheck(info);
        CHECK(check.detected);
        CHECK(check.severity == "critical");
    }
}

TEST_CASE("sysinfo: setup phase ids are stable for JSON consumers")
{
    using osp::sysinfo::SetupPhase;
    CHECK(std::string(osp::sysinfo::setupPhaseId(SetupPhase::AuditMode)) == "auditMode");
    CHECK(std::string(osp::sysinfo::setupPhaseId(SetupPhase::PendingOobe)) == "pendingOobe");
    CHECK(std::string(osp::sysinfo::setupPhaseId(SetupPhase::Complete)) == "complete");
    CHECK(std::string(osp::sysinfo::setupPhaseId(SetupPhase::Unknown)) == "unknown");
    CHECK(osp::sysinfo::setupPhaseText(SetupPhase::AuditMode).find("审核模式") != std::string::npos);
}
