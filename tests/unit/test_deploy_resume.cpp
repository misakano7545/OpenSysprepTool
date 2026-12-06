// 部署运行时的断点续跑与登录登记：ScRestart / ScTasks /Reg 的等价物
//
// 这两件事的价值都只体现在「出事后」：部署中途重启还能接着跑、跑完不会每次登录都再跑一遍。
// 所以这里的用例全部走真实执行（真起进程、真写 state.json），不拿桩子糊过去。

#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "core/deploy.hpp"
#include "core/deploy_register.hpp"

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

// 一个「真会跑」的任务：cmd /c exit 0 立刻结束，不依赖任何外部程序
nlohmann::json runTask(int index)
{
    nlohmann::json task;
    task["index"] = index;
    task["type"] = "run";
    task["commandLine"] = "cmd.exe /c exit 0";
    task["resolvedPath"] = "cmd.exe";
    task["waitStrategy"] = "wait";
    task["waitMode"] = "infinite";
    task["creationFlags"] = 0;
    task["showWindow"] = 1;
    return task;
}

// phases: {"preinstall": 2 个任务, "install": 1 个, "postinstall": 1 个}
std::string planJson(bool restartAfterInstall = false)
{
    nlohmann::json root;
    root["schemaVersion"] = 1;
    nlohmann::json phases = nlohmann::json::array();

    nlohmann::json pre;
    pre["phase"] = "preinstall";
    pre["label"] = "部署前";
    pre["script"] = "preinstall.cmd";
    pre["tasks"] = nlohmann::json::array({runTask(1), runTask(2)});
    phases.push_back(pre);

    nlohmann::json install;
    install["phase"] = "install";
    install["label"] = "部署中";
    install["script"] = "install.cmd";
    install["tasks"] = nlohmann::json::array({runTask(3)});
    if (restartAfterInstall)
    {
        install["restartAfter"] = true;
    }
    phases.push_back(install);

    nlohmann::json post;
    post["phase"] = "postinstall";
    post["label"] = "部署后";
    post["script"] = "postinstall.cmd";
    post["tasks"] = nlohmann::json::array({runTask(4)});
    phases.push_back(post);

    root["phases"] = std::move(phases);
    return root.dump(2) + "\n";
}

deploy::Plan loadPlan(const std::filesystem::path& dir, bool restartAfterInstall = false)
{
    writeText(dir / "runplan.json", planJson(restartAfterInstall));
    return deploy::load(pathUtf8(dir));
}

deploy::Options resuming()
{
    deploy::Options options;
    options.stopOnError = true;
    options.persistState = true;
    return options;
}

} // namespace

// ---- 状态账本 ----

TEST_CASE("deploy: 状态账本按 phase#index 记完成，读回一致")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-ledger");
    const std::string path = deploy::statePathFor(pathUtf8(dir));
    CHECK(path.find("state.json") != std::string::npos);

    deploy::Ledger ledger;
    ledger.mark("preinstall", 1);
    ledger.mark("preinstall", 2);
    ledger.mark("preinstall", 1); // 重复标记不该翻倍
    ledger.updatedAt = "2026-12-06 16:00:00";

    std::string error;
    REQUIRE(deploy::saveLedger(path, ledger, error));
    CHECK(error.empty());

    deploy::Ledger loaded;
    REQUIRE(deploy::loadLedger(path, loaded, error));
    CHECK(loaded.count() == 2);
    CHECK(loaded.has("preinstall", 1));
    CHECK(loaded.has("preinstall", 2));
    CHECK_FALSE(loaded.has("install", 1));
    CHECK(loaded.status == "running");

    // 没有账本是「首次部署」这种正常起点，不是错误
    deploy::Ledger missing;
    CHECK_FALSE(deploy::loadLedger(pathUtf8(dir / "nope.json"), missing, error));
    CHECK(error.empty());

    // 坏账本必须报错：猜不出做到哪的时候继续跑比停下更危险
    writeText(dir / "broken.json", "{ not json ");
    CHECK_FALSE(deploy::loadLedger(pathUtf8(dir / "broken.json"), missing, error));
    CHECK(error.find("state.json") != std::string::npos);
    CHECK(error.find("JSON") != std::string::npos);
}

// ---- 断点续跑 ----

TEST_CASE("deploy: 第一次跑完后账本记 done，第二次直接跳过全部任务")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-resume-done");
    const deploy::Plan plan = loadPlan(dir);
    REQUIRE(plan.ok);
    CHECK(plan.taskCount == 4);

    const deploy::RunResult first = deploy::execute(plan, resuming());
    CHECK(first.ok);
    CHECK(first.executedTasks == 4);
    CHECK(first.skippedTasks == 0);
    CHECK_FALSE(first.resumed);
    CHECK(first.stateStatus == "done");

    const deploy::RunResult second = deploy::execute(plan, resuming());
    CHECK(second.ok);
    CHECK(second.executedTasks == 0);
    CHECK(second.skippedTasks == 4);
    CHECK(second.resumed);
}

TEST_CASE("deploy: 只做了两个任务就断开，续跑时跳过它们只跑剩下的")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-resume-partial");
    const deploy::Plan plan = loadPlan(dir);
    REQUIRE(plan.ok);

    // 手工造一份「上一轮做完 preinstall 两个任务就断电了」的账本
    deploy::Ledger ledger;
    ledger.mark("preinstall", 1);
    ledger.mark("preinstall", 2);
    std::string error;
    REQUIRE(deploy::saveLedger(deploy::statePathFor(pathUtf8(dir)), ledger, error));

    const deploy::RunResult resumed = deploy::execute(plan, resuming());
    CHECK(resumed.ok);
    CHECK(resumed.resumed);
    CHECK(resumed.skippedTasks == 2);
    CHECK(resumed.executedTasks == 2); // install #3 与 postinstall #4
    CHECK(resumed.outcomes.size() == 2);
    CHECK(resumed.stateStatus == "done");
}

TEST_CASE("deploy: 阶段标记 restartAfter 时排重启、记断点，续跑从下一阶段开始")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-resume-reboot");
    const deploy::Plan plan = loadPlan(dir, /*restartAfterInstall=*/true);
    REQUIRE(plan.ok);
    REQUIRE(plan.phases.size() == 3);
    CHECK(plan.phases[1].restartAfter);

    int rebootCalls = 0;
    deploy::Options options = resuming();
    options.reboot = [&rebootCalls](std::string& error) {
        ++rebootCalls;
        error.clear();
        return true;
    };

    const deploy::RunResult first = deploy::execute(plan, options);
    CHECK(rebootCalls == 1);
    CHECK(first.rebootRequested);
    CHECK_FALSE(first.ok);           // 没跑完就不许报成功
    CHECK(first.executedTasks == 3); // preinstall 2 + install 1
    CHECK(first.stateStatus == "running");

    deploy::Ledger ledger;
    std::string error;
    REQUIRE(deploy::loadLedger(deploy::statePathFor(pathUtf8(dir)), ledger, error));
    CHECK(ledger.rebootPending);
    CHECK(ledger.count() == 3);

    // 重启后的那次：只跑 postinstall，并把 rebootPending 清掉
    const deploy::RunResult second = deploy::execute(plan, resuming());
    CHECK(second.ok);
    CHECK(second.skippedTasks == 3);
    CHECK(second.executedTasks == 1);
    CHECK_FALSE(second.rebootRequested);

    REQUIRE(deploy::loadLedger(deploy::statePathFor(pathUtf8(dir)), ledger, error));
    CHECK_FALSE(ledger.rebootPending);
    CHECK(ledger.status == "done");
}

TEST_CASE("deploy: 重启动作失败时不报成功，错误信息说清楚")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-reboot-fail");
    const deploy::Plan plan = loadPlan(dir, /*restartAfterInstall=*/true);
    REQUIRE(plan.ok);

    deploy::Options options = resuming();
    options.reboot = [](std::string& error) {
        error = "InitiateSystemShutdownExW 失败，GetLastError=1300";
        return false;
    };

    const deploy::RunResult result = deploy::execute(plan, options);
    CHECK(result.rebootRequested);
    CHECK_FALSE(result.ok);
    CHECK(result.failedTasks == 1);
    CHECK(result.error.find("重启失败") != std::string::npos);
}

TEST_CASE("deploy: 不开 persistState 时全程不碰 state.json")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-nostate");
    const deploy::Plan plan = loadPlan(dir);
    REQUIRE(plan.ok);

    deploy::Options options; // persistState 默认 false
    const deploy::RunResult result = deploy::execute(plan, options);
    CHECK(result.ok);
    CHECK(result.executedTasks == 4);
    CHECK(result.statePath.empty());
    CHECK_FALSE(std::filesystem::exists(dir / "state.json"));
}

// ---- 登录登记（ScTasks /Reg 的等价物） ----

TEST_CASE("deploy: 登记命令的形状固定，且指向工序 12 铺的启动器")
{
    runtime::RegisterOptions options;
    options.planDir = "C:\\Windows\\System32\\osp\\run";
    options.systemRoot = "C:\\Windows";

    const std::vector<std::string> commands = runtime::buildRegisterCommands(options);
    REQUIRE(commands.size() == 3);

    // 1 建计划目录（账本与日志都落在那里）
    CHECK(commands[0].find("mkdir") != std::string::npos);
    CHECK(commands[0].find("C:\\Windows\\System32\\osp\\run") != std::string::npos);

    // 2 登记「登录时以 SYSTEM 运行」，指向启动器而不是 osptd 本体
    CHECK(commands[1].find("schtasks.exe") != std::string::npos);
    CHECK(commands[1].find("/create") != std::string::npos);
    CHECK(commands[1].find("/sc onlogon") != std::string::npos);
    CHECK(commands[1].find("/ru SYSTEM") != std::string::npos);
    CHECK(commands[1].find("/rl HIGHEST") != std::string::npos);
    CHECK(commands[1].find("/f") != std::string::npos);
    CHECK(commands[1].find("osp-deploy.cmd") != std::string::npos);
    CHECK(commands[1].find("OpenSysprepDeploy") != std::string::npos);

    // 3 建完立刻核实：只创建不核实等于没登记
    CHECK(commands[2].find("/query") != std::string::npos);

    const std::vector<std::string> undo = runtime::buildUnregisterCommands(options);
    REQUIRE(undo.size() == 1);
    CHECK(undo.front().find("/delete") != std::string::npos);
    CHECK(undo.front().find("OpenSysprepDeploy") != std::string::npos);

    // 默认计划目录就是工序 12 铺的那个
    const std::string defaultDir = runtime::defaultPlanDir("osp");
    CHECK(defaultDir.find("System32\\osp\\run") != std::string::npos);
}

TEST_CASE("deploy: 登记 dry-run 只给命令、不动系统")
{
    runtime::RegisterOptions options;
    options.systemRoot = "C:\\Windows";
    options.dryRun = true;

    const runtime::RegisterResult result = runtime::registerLogon(options);
    CHECK(result.ok);
    CHECK_FALSE(result.applied);
    CHECK(result.commands.size() == 3);
    CHECK(result.taskName == "OpenSysprepDeploy");
    CHECK(result.launcher.find("osp-deploy.cmd") != std::string::npos);
    CHECK(result.notes.size() == 1);

    const runtime::RegisterResult undo = runtime::unregisterLogon(options);
    CHECK(undo.ok);
    CHECK_FALSE(undo.applied);
}

TEST_CASE("deploy: 启动器不在时拒绝登记，不给目标机埋一个每次登录都失败的任务")
{
    const std::filesystem::path dir = makeTempDir("osp-deploy-register-nolauncher");
    runtime::RegisterOptions options;
    options.planDir = pathUtf8(dir);
    options.systemRoot = pathUtf8(dir); // 假的 SystemRoot：下面没有启动器

    const runtime::RegisterResult result = runtime::registerLogon(options);
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.applied);
    CHECK(result.error.find("启动器不存在") != std::string::npos);
}
