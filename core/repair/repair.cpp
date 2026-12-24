#include "core/repair.hpp"

#include "core/win7.hpp"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <string>

namespace osp::repair {
namespace {

const char* kCmdPrefix = "cmd:";

std::wstring toWide(const std::string& text)
{
    if (text.empty())
    {
        return std::wstring();
    }
    const int size =
        ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

// 命令行里不接受 cmd 会二次解释的字符：引号会破坏参数边界，
// % 会在执行前被展开成环境变量（/v:off 只关 ! 展开）。控制字符同样拒绝。
bool hasUnsafeCmdChars(const std::string& command)
{
    for (unsigned char ch : command)
    {
        if (ch == '"' || ch == '%' || ch < 0x20 || ch == 0x7f)
        {
            return true;
        }
    }
    return false;
}

// 跑一条命令行并等它结束。用 cmd.exe /d /s /v:off /c 是为了与用户在命令行里敲的
// 效果一致：内建命令（powercfg 不是内建，但 del/mkdir 那类必须是）与带参数的形式
// 都能用；/d 跳过 AutoRun 注册表命令，/v:off 关掉 !VAR! 展开，/s 按 cmd 规则统一
// 处理最外层引号，命令正文整体用双引号包住。
bool runCommand(const std::string& command, unsigned long& exitCode, std::string& error)
{
    if (command.empty())
    {
        error = "命令为空";
        return false;
    }
    if (hasUnsafeCmdChars(command))
    {
        error = "命令含不安全字符（引号/%/控制字符），拒绝执行：" + command;
        return false;
    }
    const std::wstring wideCommand = toWide(command);
    if (wideCommand.empty())
    {
        error = "命令无法转换为 UTF-16";
        return false;
    }
    const std::wstring line = L"cmd.exe /d /s /v:off /c \"" + wideCommand + L"\"";
    std::wstring buffer(line.begin(), line.end());
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};

    if (::CreateProcessW(
            nullptr, buffer.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process
        ) == 0)
    {
        error = "CreateProcess 失败（GetLastError=" + std::to_string(::GetLastError()) + "）";
        return false;
    }
    ::WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    ::GetExitCodeProcess(process.hProcess, &code);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    exitCode = code;
    return true;
}

bool isCmdAction(const std::string& action)
{
    return action.rfind(kCmdPrefix, 0) == 0;
}

} // namespace

std::string commandOf(const std::string& action)
{
    if (!isCmdAction(action))
    {
        return std::string();
    }
    return action.substr(std::string(kCmdPrefix).size());
}

Plan build(const std::vector<sysinfo::Check>& checks)
{
    Plan plan;
    std::vector<std::string> tweakIds;

    for (const sysinfo::Check& check : checks)
    {
        if (!check.evaluated)
        {
            // 读不到 / 查不了：既不算已优化，也不算待修复。
            // 混进待修复会让「已修复 N 个」这个数虚高，用户以为好了其实没动。
            Item item;
            item.checkId = check.id;
            item.title = check.title;
            item.message = check.evidence.empty() ? check.message : check.evidence;
            item.severity = check.severity;
            plan.unknown.push_back(std::move(item));
            continue;
        }
        if (!check.detected)
        {
            ++plan.alreadyOk;
            continue;
        }
        if (check.autoFix.empty())
        {
            Item item;
            item.checkId = check.id;
            item.title = check.title;
            item.message = check.message;
            item.severity = check.severity;
            plan.manual.push_back(std::move(item));
            continue;
        }

        Item item;
        item.checkId = check.id;
        item.title = check.title;
        item.message = check.message;
        item.action = check.autoFix;
        item.severity = check.severity;
        plan.fixable.push_back(std::move(item));
        if (isCmdAction(check.autoFix))
        {
            plan.commands.push_back(commandOf(check.autoFix));
        }
        else
        {
            tweakIds.push_back(check.autoFix);
        }
    }

    if (!tweakIds.empty())
    {
        // 注册表动作复用「封装前设置」的执行器：同一套写值、同一套回滚日志。
        config::Config cfg;
        cfg.optimization.sysTweaks = tweakIds;
        prepare::Plan actions = prepare::build(cfg, prepare::defaultOptions());
        if (!actions.ok)
        {
            plan.ok = false;
            plan.error = actions.error;
            return plan;
        }
        // 只留优化项动作：默认配置里的 bootMenuTimeoutSec 也会生成一个 BcdTimeout 动作，
        // 那是「封装前设置」的事，不该被一键修复顺手改掉。白名单过滤，绝不靠默认值。
        actions.actions.erase(
            std::remove_if(
                actions.actions.begin(),
                actions.actions.end(),
                [](const prepare::Action& action) {
                    return action.sourceField != "optimization.sysTweaks";
                }
            ),
            actions.actions.end()
        );
        plan.actions = std::move(actions);
    }
    else
    {
        // 没有注册表动作时也要给出一个可用的空计划，prepare::Plan 的 ok 默认为 false
        plan.actions.ok = true;
    }
    return plan;
}

Plan buildOne(const std::vector<sysinfo::Check>& checks, const std::string& checkId)
{
    Plan plan;
    const sysinfo::Check* found = nullptr;
    for (const sysinfo::Check& check : checks)
    {
        if (check.id == checkId)
        {
            found = &check;
            break;
        }
    }
    if (found == nullptr)
    {
        plan.ok = false;
        plan.error = "体检结果里没有这一项：" + checkId;
        return plan;
    }
    if (!found->evaluated || !found->detected)
    {
        // 两种情况都不是错误：已经好了、或者查不出来。返回空计划让界面如实显示。
        plan.actions.ok = true;
        return plan;
    }
    if (found->autoFix.empty())
    {
        plan.ok = false;
        plan.error = found->title + "：只能人工处理（没有自动修复动作）";
        return plan;
    }

    Item item;
    item.checkId = found->id;
    item.title = found->title;
    item.message = found->message;
    item.action = found->autoFix;
    item.severity = found->severity;
    plan.fixable.push_back(std::move(item));

    if (isCmdAction(found->autoFix))
    {
        plan.commands.push_back(commandOf(found->autoFix));
        plan.actions.ok = true;
    }
    else
    {
        config::Config cfg;
        cfg.optimization.sysTweaks = {found->autoFix};
        prepare::Plan actions = prepare::build(cfg, prepare::defaultOptions());
        if (!actions.ok)
        {
            plan.ok = false;
            plan.error = actions.error;
            return plan;
        }
        actions.actions.erase(
            std::remove_if(
                actions.actions.begin(),
                actions.actions.end(),
                [](const prepare::Action& action) {
                    return action.sourceField != "optimization.sysTweaks";
                }
            ),
            actions.actions.end()
        );
        plan.actions = std::move(actions);
    }
    return plan;
}

Result execute(const Plan& plan, const std::string& journalPath)
{
    Result result;
    result.journalPath = journalPath.empty() ? "ospt-repair-journal.json" : journalPath;

    if (!plan.ok)
    {
        result.error = plan.error.empty() ? "计划不可执行" : plan.error;
        return result;
    }
    if (plan.fixable.empty())
    {
        result.ok = true; // 没有可修项，不算失败
        return result;
    }
    if (!plan.actions.blockers.empty())
    {
        result.error = "存在阻塞项，拒绝执行：";
        for (const std::string& blocker : plan.actions.blockers)
        {
            result.error += " " + blocker + ";";
        }
        return result;
    }

    // ---- 注册表动作
    if (!plan.actions.actions.empty())
    {
        const prepare::ExecResult executed = prepare::execute(plan.actions);
        for (const std::string& line : executed.log)
        {
            result.log.push_back(line);
        }
        result.fixed += static_cast<int>(executed.applied);
        result.failed += static_cast<int>(executed.failed);
        if (!executed.ok)
        {
            result.error = executed.error;
        }

        // 回滚日志：与 --repair 走同一条路，名子也一样，回滚工具直接能吃。
        std::ofstream out(win7::pathFromUtf8(result.journalPath), std::ios::binary | std::ios::trunc);
        if (out)
        {
            const std::string text = prepare::journalToJson(executed.journal);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.put('\n');
            result.log.push_back(
                "journal: " + result.journalPath + "（" + std::to_string(executed.journal.entries.size()) +
                " 条回滚记录）"
            );
        }
        else
        {
            result.log.push_back("写回滚日志失败：" + result.journalPath);
            result.journalPath.clear();
        }
    }

    // ---- 命令行动作（如 powercfg /hibernate off）
    for (const std::string& command : plan.commands)
    {
        unsigned long exitCode = 1;
        std::string error;
        if (!runCommand(command, exitCode, error))
        {
            ++result.failed;
            result.log.push_back("失败 " + command + "：" + error);
            continue;
        }
        if (exitCode == 0)
        {
            ++result.fixed;
            result.log.push_back("执行 " + command + " → 退出码 0");
        }
        else
        {
            ++result.failed;
            result.log.push_back(
                "失败 " + command + "：退出码 " + std::to_string(exitCode) +
                "（这条命令本身可能不支持当前系统，也可能是权限不足）"
            );
        }
    }

    result.ok = result.failed == 0 && result.error.empty();
    return result;
}

} // namespace osp::repair
