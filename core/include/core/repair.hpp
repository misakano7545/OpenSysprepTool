#pragma once

// 一键修复（SC 的 Btn_OsRepair / Btn_Execute）
//
// SC 的做法：体检 → 列出可修项 → 「立即处理」逐项修，或「一键修复」全修
// → 结果页打「优化完成，已修复 N 个问题」。
//
// 这一层只做两件事：
//   1. 把体检结果翻成「能修的」与「只能人工的」两摞，绝不把人工项混进可修项
//   2. 执行可修项（注册表走 prepare 的同一套执行器，命令行走 CreateProcess）
//
// 为什么从 host/cli_repair.cpp 提到 core：界面上的「一键修复」「立即处理」与
// 命令行的 --repair 必须是同一套行为。写在 CLI 里，界面就只能复制一份，
// 迟早出现「界面修的是 A、命令行修的是 B」。界面与命令行现在共用这个模块。
//
// 判据是体检项自带的 autoFix：
//   - autoFix = 优化项 id   → 进 prepare 的动作表（可回滚）
//   - autoFix = "cmd:..."   → 直接跑那条命令（如 powercfg /hibernate off）
//   - autoFix 为空          → 只能人工处理，界面如实标「需手动」

#include <string>
#include <vector>

#include "core/prepare.hpp"
#include "core/sysinfo.hpp"

namespace osp::repair {

// 一条待修复项：把体检项与它对应的动作绑在一起，界面按这个列表画行。
struct Item
{
    std::string checkId; // 体检项 id（= 优化项 id，或 envcheck 的 id）
    std::string title;
    std::string message; // 「当前 X，期望 Y」这类现场说明
    std::string action;  // 优化项 id，或 "cmd:<命令行>"
    std::string severity;
};

struct Plan
{
    bool ok = true;
    std::string error;

    std::vector<Item> fixable; // 能自动修
    std::vector<Item> manual;  // 只能人工
    std::vector<Item> unknown; // 本次无法判定
    int alreadyOk = 0;         // 已经是对的

    prepare::Plan actions;             // 注册表动作（已滤掉非优化项来源的动作）
    std::vector<std::string> commands; // 要跑的命令行（已去掉 cmd: 前缀）
};

// 全量：体检结果里所有「命中且 autoFix 非空」的项
Plan build(const std::vector<sysinfo::Check>& checks);

// 单项（SC 的「立即处理」）：只保留这一项的动作。找不到该 id 时返回 ok=false。
Plan buildOne(const std::vector<sysinfo::Check>& checks, const std::string& checkId);

struct Result
{
    bool ok = false;
    std::string error;
    int fixed = 0;  // 真的改成功的条数
    int failed = 0; // 失败的条数
    std::vector<std::string> log;
    std::string journalPath; // 回滚日志落盘位置（空 = 没写）
};

// 真执行。journalPath 为空时用 <当前目录>\ospt-repair-journal.json。
// 命令行的失败不中断其余项：一条命令失败只让它自己不计入 fixed。
Result execute(const Plan& plan, const std::string& journalPath = std::string());

// "cmd:powercfg /hibernate off" → "powercfg /hibernate off"。
// 不是 cmd: 前缀则返回空串（调用方据此判断该走注册表而不是命令行）。
std::string commandOf(const std::string& action);

} // namespace osp::repair
