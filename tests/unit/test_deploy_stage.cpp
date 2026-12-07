// 部署画面三段文案、已用时间、部署后重启、部署分辨率（ScDeploy 主程序的配置面）
//
// 参考点全部来自 SC 的语言文件：Text1/2/4_DM1_Tilte（部署前/中/后标题与正文）、
// Cb_DM1_Timer（显示计时）、Cb_Reboot + Rb_Silence/Rb_Show（静默或倒计时重启）、
// Lab_DeployResolution（部署分辨率设置）。

#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "core/config.hpp"
#include "core/deploy.hpp"
#include "core/runplan.hpp"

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

void writeText(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string pathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

config::Config sampleConfig()
{
    config::Config cfg;
    cfg.deploy.module = "grid";
    cfg.deploy.stageTitleBefore = "正在准备部署";
    cfg.deploy.stageTextBefore = "请不要关闭计算机";
    cfg.deploy.stageTitleAfter = "部署完成";
    cfg.deploy.stageTextAfter = "即将进入系统";
    cfg.deploy.showElapsed = false;
    cfg.deploy.showInstallTimer = true;
    cfg.deploy.showSystemTime = true;
    cfg.deploy.enableHotkeys = true;
    cfg.deploy.hotkeys[0] = {"任务管理器", "F1", "C:\\Windows\\System32\\taskmgr.exe"};
    cfg.deploy.hotkeys[1] = {"设备管理器", "F2", "C:\\Windows\\System32\\devmgmt.msc"};
    cfg.deploy.hotkeys[2] = {"命令提示符", "F3", "C:\\Windows\\System32\\cmd.exe"};
    cfg.deploy.rebootAfterDeploy = true;
    cfg.deploy.rebootSilent = false;
    cfg.deploy.rebootSeconds = 15;
    cfg.deploy.deployResolutionX = 1024;
    cfg.deploy.deployResolutionY = 768;
    return cfg;
}

} // namespace

TEST_CASE("deploy: 三段文案只收用户填过的，且按 before/during/after 落在计划里")
{
    const config::Config cfg = sampleConfig();
    const runplan::PlanResult built = runplan::build(cfg, runplan::DriveTable{});
    REQUIRE(built.ok);

    REQUIRE(built.presentation.stages.size() == 2); // during 没填，不该凭空出现
    CHECK(built.presentation.stages[0].id == "before");
    CHECK(built.presentation.stages[0].title == "正在准备部署");
    CHECK(built.presentation.stages[0].text == "请不要关闭计算机");
    CHECK(built.presentation.stages[1].id == "after");
    CHECK(built.presentation.stages[1].title == "部署完成");
    CHECK(built.presentation.stages[1].text == "即将进入系统");

    CHECK_FALSE(built.presentation.showElapsed);
    CHECK(built.presentation.showInstallTimer);
    CHECK(built.presentation.showSystemTime);
    CHECK(built.presentation.enableHotkeys);
    CHECK(built.presentation.hotkeys[0].key == "F1");
    CHECK(built.presentation.hotkeys[0].tip == "任务管理器");
    CHECK(built.presentation.rebootAfterDeploy);
    CHECK_FALSE(built.presentation.rebootSilent);
    CHECK(built.presentation.rebootSeconds == 15);

    // JSON 往返：部署端读回来的必须与生成时一致
    const std::filesystem::path dir = makeTempDir("osp-deploy-stage-json");
    writeText(dir / "runplan.json", runplan::toJson(built));
    const deploy::Plan loaded = deploy::load(pathUtf8(dir));
    REQUIRE(loaded.ok);
    REQUIRE(loaded.presentationStages.size() == 2);
    CHECK(loaded.presentationStages[0].id == "before");
    CHECK(loaded.presentationStages[1].title == "部署完成");
    CHECK_FALSE(loaded.presentationShowElapsed);
    CHECK(loaded.presentationShowInstallTimer);
    CHECK(loaded.presentationShowSystemTime);
    CHECK(loaded.presentationEnableHotkeys);
    // 三个槽一个不落：读回时按数组顺序还原，空槽也不会让后面的槽前移
    CHECK(loaded.presentationHotkeys[1].key == "F2");
    CHECK(loaded.presentationHotkeys[1].tip == "设备管理器");
    CHECK(loaded.presentationHotkeys[2].tool.find("cmd.exe") != std::string::npos);
    CHECK(loaded.rebootAfterDeploy);
    CHECK_FALSE(loaded.rebootSilent);
    CHECK(loaded.rebootSeconds == 15);
}

TEST_CASE("deploy: 阶段到文案的映射是 preinstall->before、install->during、其余->after")
{
    deploy::Plan plan;
    plan.presentationStages.push_back({"before", "前", "前文"});
    plan.presentationStages.push_back({"during", "中", "中文"});
    plan.presentationStages.push_back({"after", "后", "后文"});

    const deploy::StageText* before = deploy::stageTextFor(plan, "preinstall");
    REQUIRE(before != nullptr);
    CHECK(before->title == "前");

    const deploy::StageText* during = deploy::stageTextFor(plan, "install");
    REQUIRE(during != nullptr);
    CHECK(during->title == "中");

    // desktop 与 logon 都算「部署后」，SC 也只有三格
    CHECK(deploy::stageTextFor(plan, "postinstall")->title == "后");
    CHECK(deploy::stageTextFor(plan, "desktop")->title == "后");
    CHECK(deploy::stageTextFor(plan, "logon")->title == "后");

    // 计划里没配就该返回空，调用方回退到阶段名
    deploy::Plan empty;
    CHECK(deploy::stageTextFor(empty, "preinstall") == nullptr);
}

TEST_CASE("deploy: dry-run 报告把分辨率、计时、重启策略与三段文案都写清楚")
{
    const runplan::PlanResult built = runplan::build(sampleConfig(), runplan::DriveTable{});
    REQUIRE(built.ok);

    const std::filesystem::path dir = makeTempDir("osp-deploy-stage-dry");
    writeText(dir / "runplan.json", runplan::toJson(built));
    const deploy::Plan plan = deploy::load(pathUtf8(dir));
    REQUIRE(plan.ok);

    const std::string report = deploy::dryRunReport(plan);
    CHECK(report.find("部署分辨率：1024x768") != std::string::npos);
    CHECK(report.find("已用时间显示：关") != std::string::npos);
    CHECK(report.find("安装计时显示：开") != std::string::npos);
    CHECK(report.find("系统时间显示：开") != std::string::npos);
    // 快捷键那行要把「哪个键 → 哪个程序」写出来，否则报告看不出它真会注册
    CHECK(report.find("快捷键启动：开（F1→任务管理器、F2→设备管理器、F3→命令提示符）") != std::string::npos);
    CHECK(report.find("倒计时重启（15 秒，可取消）") != std::string::npos);
    CHECK(report.find("正在准备部署") != std::string::npos);
    CHECK(report.find("部署完成") != std::string::npos);
    CHECK(report.find("没有启动任何进程") != std::string::npos);
}

TEST_CASE("deploy: 部署分辨率参数不合法时拒绝，而不是悄悄按默认跑")
{
    deploy::DisplayChange change;
    std::string error;

    // 0/0 = 不设置，是合法的「没配置」
    CHECK(deploy::applyResolution(0, 0, change, error));
    CHECK_FALSE(change.applied);

    // 只给一半必须报错：SC 的「部署分辨率」是宽×高成对出现
    CHECK_FALSE(deploy::applyResolution(1024, 0, change, error));
    CHECK(error.find("宽和高") != std::string::npos);

    CHECK_FALSE(deploy::applyResolution(-1, 768, change, error));
    CHECK(error.find("宽和高") != std::string::npos);
}

TEST_CASE("deploy: 读得出当前分辨率，且「恢复」在没应用过时是空操作")
{
    int width = 0;
    int height = 0;
    const bool known = deploy::currentResolution(width, height);
    if (known)
    {
        CHECK(width > 0);
        CHECK(height > 0);
    }

    deploy::DisplayChange untouched;
    std::string error;
    CHECK(deploy::restoreResolution(untouched, error));
    CHECK(error.empty());
}
