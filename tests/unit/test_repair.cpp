// 一键修复（core/repair）的单元测试
//
// 这里一条注册表都不写：只验「体检结果 → 可修 / 需人工 / 未知」的切分，
// 以及「只碰 optimization.sysTweaks 的动作」这条边界。
// 真实修复由 verify_tweaks.py 在提权步骤里跑，单测重复它没有意义。

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "core/repair.hpp"
#include "core/sysinfo.hpp"
#include "core/tweaks.hpp"

using namespace osp;

namespace {

sysinfo::Check makeCheck(
    const std::string& id,
    const std::string& severity,
    bool detected,
    const std::string& autoFix,
    bool evaluated = true
)
{
    sysinfo::Check check;
    check.id = id;
    check.severity = severity;
    check.title = id + " 的标题";
    check.message = id + "：当前未设置，期望 1";
    check.resolution = "一键修复可自动设置";
    check.detected = detected;
    check.autoFix = autoFix;
    check.evaluated = evaluated;
    return check;
}

// 一个真实存在、且走注册表的优化项 id（tweaks::all() 的第一条）
std::string realTweakId()
{
    const std::vector<tweaks::Tweak> all = tweaks::all();
    REQUIRE_FALSE(all.empty());
    return all.front().id;
}

} // namespace

TEST_CASE("repair: 体检结果按「可修 / 需人工 / 未检查 / 已正常」四类切开")
{
    const std::string tweak = realTweakId();
    std::vector<sysinfo::Check> checks = {
        makeCheck(tweak, "info", true, tweak),                                    // 可修（注册表）
        makeCheck("hibernateSpace", "info", true, "cmd:powercfg /hibernate off"), // 可修（命令行）
        makeCheck("antivirus", "warning", true, ""),                              // 需人工
        makeCheck("winregPipe", "info", false, "", false),                        // 未检查
        makeCheck("optimize_Pro", "info", false, "optimize_Pro"),                 // 已正常
    };

    const repair::Plan plan = repair::build(checks);
    REQUIRE(plan.ok);

    CHECK(plan.alreadyOk == 1);
    CHECK(plan.manual.size() == 1);
    CHECK(plan.unknown.size() == 1);
    REQUIRE(plan.fixable.size() == 2);

    // 可修项里，注册表的进动作表，命令行的进命令表 —— 不许串台
    CHECK(plan.actions.actions.size() == 1);
    REQUIRE(plan.commands.size() == 1);
    CHECK(plan.commands[0] == "powercfg /hibernate off");

    // 动作只能来自优化项：默认配置里的 BcdTimeout 不许混进来
    for (const prepare::Action& action : plan.actions.actions)
    {
        CHECK(action.sourceField == "optimization.sysTweaks");
        CHECK(action.kind != prepare::ActionKind::BcdTimeout);
    }

    // 需人工的那条不许被塞进可修项
    for (const repair::Item& item : plan.fixable)
    {
        CHECK(item.checkId != "antivirus");
    }
}

TEST_CASE("repair: 只修一项时动作表里只剩那一项")
{
    const std::string tweak = realTweakId();
    const std::vector<sysinfo::Check> checks = {
        makeCheck(tweak, "info", true, tweak),
        makeCheck("hibernateSpace", "info", true, "cmd:powercfg /hibernate off"),
    };

    const repair::Plan one = repair::buildOne(checks, "hibernateSpace");
    REQUIRE(one.ok);
    REQUIRE(one.fixable.size() == 1);
    CHECK(one.fixable[0].checkId == "hibernateSpace");
    CHECK(one.actions.actions.empty()); // 命令行项不该产出注册表动作
    REQUIRE(one.commands.size() == 1);

    const repair::Plan reg = repair::buildOne(checks, tweak);
    REQUIRE(reg.ok);
    REQUIRE(reg.fixable.size() == 1);
    CHECK(reg.commands.empty());
    CHECK(reg.actions.actions.size() == 1);
}

TEST_CASE("repair: 找不到的项 / 只能人工的项要如实报错，不许静默成功")
{
    const std::vector<sysinfo::Check> checks = {makeCheck("antivirus", "warning", true, "")};

    const repair::Plan missing = repair::buildOne(checks, "no-such-check");
    CHECK_FALSE(missing.ok);
    CHECK(missing.error.find("no-such-check") != std::string::npos);

    const repair::Plan manual = repair::buildOne(checks, "antivirus");
    CHECK_FALSE(manual.ok);
    CHECK(manual.error.find("只能人工处理") != std::string::npos);
}

TEST_CASE("repair: 已经正常的项被「立即处理」时是空计划，不是错误")
{
    const std::vector<sysinfo::Check> checks = {makeCheck("optimize_Pro", "info", false, "optimize_Pro")};
    const repair::Plan plan = repair::buildOne(checks, "optimize_Pro");
    CHECK(plan.ok);
    CHECK(plan.fixable.empty());
    CHECK(plan.commands.empty());
    CHECK(plan.actions.actions.empty());
}

TEST_CASE("repair: 命令行前缀只在 cmd: 时才切出来")
{
    CHECK(repair::commandOf("cmd:powercfg /hibernate off") == "powercfg /hibernate off");
    CHECK(repair::commandOf("optimize_Pro").empty());
    CHECK(repair::commandOf("").empty());
    // 前缀必须正好是 cmd:，cmd 后面少个冒号不算
    CHECK(repair::commandOf("cmd powercfg /hibernate off").empty());
}

TEST_CASE("repair: 没有可修项时执行直接算成功，不去碰注册表")
{
    const repair::Plan plan = repair::build({makeCheck("antivirus", "warning", true, "")});
    REQUIRE(plan.ok);
    CHECK(plan.fixable.empty());
    const repair::Result result = repair::execute(plan, std::string());
    CHECK(result.ok);
    CHECK(result.fixed == 0);
    CHECK(result.failed == 0);
}
