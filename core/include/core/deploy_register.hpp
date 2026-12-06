#pragma once

// 部署入口登记（SC 的 ScTasks.exe /Reg 与 /Logon）
//
// SC 把部署链撑起来靠的是两根钩子：specialize 阶段 `ScTasks.exe /Reg` 把「部署期任务」
// 登记进系统，oobeSystem 阶段 `ScTasks.exe /Logon` 在首次登录时把它们拉起来。
// 我们只有后一根（unattend 的 FirstLogonCommands → osp-deploy.cmd），
// 于是「首次登录之后重启一次，部署就再也不会继续」—— 这正是 ScRestart 在补的洞。
//
// 这里补上前一根的等价物：在 specialize 阶段登记一个「登录时以 SYSTEM 运行」的计划任务。
// 它和 FirstLogonCommands 共用同一个启动器，靠核心的互斥量保证同一时刻只有一个在跑。
//
// 为什么用 SYSTEM 而不是当前用户：specialize 阶段还没有任何用户会话，
// 也没有「当前用户」可以登记。SYSTEM 的代价是没有交互桌面，所以这条路径一律 --no-ui；
// 有界面的那条走 FirstLogonCommands（首次登录，用户在、桌面也在）。

#include <string>
#include <vector>

namespace osp::runtime {

struct RegisterOptions
{
    std::string planDir;    // 运行计划目录（绝对路径），空 = <System32>\osp\run
    std::string systemRoot; // 空 = GetSystemWindowsDirectoryW()
    std::string subDir = "osp";
    std::string taskName = "OpenSysprepDeploy";
    bool dryRun = false; // true = 只算出命令行，不碰系统
};

struct RegisterResult
{
    bool ok = false;
    bool applied = false; // dryRun 下恒为 false：只给了命令，没登记
    std::string error;
    std::string taskName;
    std::string launcher;              // 登记时指向的启动器
    std::vector<std::string> commands; // 实际执行（或将要执行）的命令行
    std::vector<std::string> notes;    // 过程说明，含「登记后核实」的结论
    std::vector<std::string> warnings;
};

// 纯函数：算出登记/撤销要执行哪些命令行。单测直接核对形状，不碰注册表。
std::vector<std::string> buildRegisterCommands(const RegisterOptions& options);
std::vector<std::string> buildUnregisterCommands(const RegisterOptions& options);

// 登记：建计划任务 + 建计划目录（互斥量与账本都落在那里）。
RegisterResult registerLogon(const RegisterOptions& options);

// 撤销：删计划任务。部署跑完后由启动器自己调，避免每次登录都空跑一次。
RegisterResult unregisterLogon(const RegisterOptions& options);

// 该登记到哪：<SystemRoot>\System32\<sub>\run
std::string defaultPlanDir(const std::string& subDir = std::string());

// 登记出来的任务命令行（供文档与界面显示核对）
std::string registerCommandLine(const RegisterOptions& options);

} // namespace osp::runtime
