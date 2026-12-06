#include "core/deploy_register.hpp"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string>

#include "core/dism.hpp"
#include "core/win7.hpp"

namespace osp::runtime {
namespace {

const char kBackslash = 92;

std::string toUtf8(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string utf8(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr
    );
    return utf8;
}

std::string join(const std::string& left, const std::string& right)
{
    if (left.empty())
    {
        return right;
    }
    if (right.empty())
    {
        return left;
    }
    std::string base = left;
    const bool leftSep = base.back() == kBackslash || base.back() == '/';
    const bool rightSep = right.front() == kBackslash || right.front() == '/';
    if (leftSep && rightSep)
    {
        return base + right.substr(1);
    }
    if (leftSep || rightSep)
    {
        return base + right;
    }
    return base + kBackslash + right;
}

std::string systemRootOr(const std::string& override)
{
    std::string root = override;
    if (root.empty())
    {
        wchar_t buffer[MAX_PATH * 2] = {};
        const UINT length = ::GetSystemWindowsDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
        if (length == 0 || length >= std::size(buffer))
        {
            root = "C:\\Windows";
        }
        else
        {
            root = toUtf8(std::wstring(buffer, length));
        }
    }
    while (root.size() > 1 && (root.back() == kBackslash || root.back() == '/'))
    {
        root.pop_back();
    }
    return root;
}

std::string quote(const std::string& text)
{
    return "\"" + text + "\"";
}

std::string planDirOf(const RegisterOptions& options)
{
    if (!options.planDir.empty())
    {
        return options.planDir;
    }
    const std::string sub = options.subDir.empty() ? std::string("osp") : options.subDir;
    return join(systemRootOr(options.systemRoot), "System32\\" + sub + "\\run");
}

std::string launcherOf(const RegisterOptions& options)
{
    const std::string sub = options.subDir.empty() ? std::string("osp") : options.subDir;
    return join(systemRootOr(options.systemRoot), "System32\\" + sub + "\\osp-deploy.cmd");
}

std::string taskNameOf(const RegisterOptions& options)
{
    return options.taskName.empty() ? std::string("OpenSysprepDeploy") : options.taskName;
}

std::string schtasksOf(const RegisterOptions& options)
{
    return join(systemRootOr(options.systemRoot), "System32\\schtasks.exe");
}

} // namespace

std::string defaultPlanDir(const std::string& subDir)
{
    RegisterOptions options;
    options.subDir = subDir.empty() ? std::string("osp") : subDir;
    return planDirOf(options);
}

std::vector<std::string> buildRegisterCommands(const RegisterOptions& options)
{
    // 一条命令干一件事，顺序固定：
    //   1 建计划目录（互斥量与状态账本都落在这里）
    //   2 登记「登录时以 SYSTEM 运行」的计划任务
    //   3 立刻查一次，证明登记成功（不看退出码就等于没登记）
    const std::string taskName = taskNameOf(options);
    const std::string launcher = launcherOf(options);
    const std::string planDir = planDirOf(options);

    std::vector<std::string> commands;
    commands.push_back(
        join(systemRootOr(options.systemRoot), "System32\\cmd.exe") + " /c if not exist " + quote(planDir) +
        " mkdir " + quote(planDir)
    );
    // /sc onlogon 每次登录都会触发；启动器自己看账本决定「继续跑」还是「立刻退出」，
    // 跑完会调 --unregister 把这个任务删掉，所以不会长期驻留。
    commands.push_back(
        quote(schtasksOf(options)) + " /create /tn " + quote(taskName) + " /tr " + quote(quote(launcher)) +
        " /sc onlogon /ru SYSTEM /rl HIGHEST /f"
    );
    commands.push_back(quote(schtasksOf(options)) + " /query /tn " + quote(taskName) + " /fo LIST");
    return commands;
}

std::vector<std::string> buildUnregisterCommands(const RegisterOptions& options)
{
    const std::string taskName = taskNameOf(options);
    std::vector<std::string> commands;
    commands.push_back(quote(schtasksOf(options)) + " /delete /tn " + quote(taskName) + " /f");
    return commands;
}

RegisterResult registerLogon(const RegisterOptions& options)
{
    RegisterResult result;
    result.taskName = taskNameOf(options);
    result.launcher = launcherOf(options);
    result.commands = buildRegisterCommands(options);
    if (result.commands.size() < 3)
    {
        result.error = "登记命令不完整";
        return result;
    }

    if (options.dryRun)
    {
        result.ok = true;
        result.notes.push_back("dry-run：只算出命令，没有改系统");
        return result;
    }

    // 没铺过启动器就登记，等于给目标机埋一个每次登录都失败的任务
    const std::filesystem::path launcherPath = osp::win7::pathFromUtf8(result.launcher);
    std::error_code ec;
    if (!std::filesystem::exists(launcherPath, ec))
    {
        result.error = "启动器不存在：" + result.launcher + "（先跑工序 12 铺组件）";
        return result;
    }

    std::uint32_t exitCode = 0;
    std::string output;
    std::string launchError;
    if (!dism::runCommandCaptured(result.commands[0], exitCode, output, launchError))
    {
        result.error = "建计划目录失败：" + launchError;
        return result;
    }
    if (exitCode != 0)
    {
        result.warnings.push_back("建计划目录返回 " + std::to_string(exitCode) + "（目录可能已存在）");
    }

    if (!dism::runCommandCaptured(result.commands[1], exitCode, output, launchError))
    {
        result.error = "登记计划任务失败：" + launchError;
        return result;
    }
    if (exitCode != 0)
    {
        result.error = "schtasks /create 返回 " + std::to_string(exitCode) + "：" + output;
        return result;
    }
    result.applied = true;

    // 登记完立刻核实：schtasks 建完就消失、或被策略拦掉，只看创建命令的退出码看不出来
    std::string verifyOutput;
    if (!dism::runCommandCaptured(result.commands[2], exitCode, verifyOutput, launchError))
    {
        result.error = "核实计划任务失败：" + launchError;
        return result;
    }
    if (exitCode != 0)
    {
        result.error = "登记后查不到计划任务 " + result.taskName + "：" + verifyOutput;
        return result;
    }
    if (verifyOutput.find(result.taskName) == std::string::npos)
    {
        result.error = "核实输出里没有任务名 " + result.taskName;
        return result;
    }

    result.notes.push_back("已登记登录任务 " + result.taskName + " -> " + result.launcher);
    result.ok = true;
    return result;
}

RegisterResult unregisterLogon(const RegisterOptions& options)
{
    RegisterResult result;
    result.taskName = taskNameOf(options);
    result.launcher = launcherOf(options);
    result.commands = buildUnregisterCommands(options);

    if (options.dryRun)
    {
        result.ok = true;
        result.notes.push_back("dry-run：只算出命令，没有改系统");
        return result;
    }

    std::uint32_t exitCode = 0;
    std::string output;
    std::string launchError;
    if (!dism::runCommandCaptured(result.commands[0], exitCode, output, launchError))
    {
        result.error = "删除计划任务失败：" + launchError;
        return result;
    }
    // 任务本来就不存在时 schtasks 也会返回非 0：那不是失败，撤销本来就是幂等的
    if (exitCode != 0)
    {
        result.notes.push_back(
            "schtasks /delete 返回 " + std::to_string(exitCode) + "（任务可能本来就不存在）"
        );
    }
    else
    {
        result.applied = true;
    }
    result.ok = true;
    return result;
}

std::string registerCommandLine(const RegisterOptions& options)
{
    const std::vector<std::string> commands = buildRegisterCommands(options);
    return commands.size() >= 2 ? commands[1] : std::string();
}

} // namespace osp::runtime
