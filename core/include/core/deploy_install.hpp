#pragma once

// 部署组件铺设（SC 的工序 12「正在加载部署组件」）
//
// SC 在这一步把 ScDeploy.exe / ScTasks.exe / 进度条 / 语言包等十几个 exe 铺到
// 目标机的 System32 与 AppPatch 下，再由 unattend 的两个钩子（ScTasks /Reg 与
// /Logon）把它们拉起来。本工具没有那一堆 exe，等价物只有两个：
//   osptd.exe      部署运行时（消费 runplan.json，按阶段执行任务）
//   run/           运行计划目录（runplan.json + 五个阶段脚本）
//
// 所以这里的等价实现是：把这两个东西铺到 <SystemRoot>\System32\osp\ 下，
// 写一个能自我保护的启动器，再**真的跑一次**装好的 osptd 证明它在本机能起来。
// 最后一条是关键 —— 只拷文件不算「加载部署组件」，能跑起来才算。

#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/runplan.hpp"

namespace osp::runtime {

struct InstallOptions
{
    std::string systemRoot; // 空 = GetSystemWindowsDirectoryW()
    std::string osptdPath;  // 待铺的 osptd.exe；空 = 与本进程同目录
    // 运行计划的暂存目录；空 = %TEMP%\osp-deploy-<pid>-<随机>（不可预测，用完清理）。
    // 显式指定时必须是 %TEMP% 下的子目录，且不能是重解析点。
    std::string stagingDir;
    std::string targetSubDir; // System32 下的子目录名，默认 osp
    bool verify = true;       // 铺完跑一次 osptd --version 证明能起
    // 驱动器表：部署目标是**另一台机器**，盘符解析必须靠计划里给的模拟表。
    // 空 = 用本机枚举（只在「就地封装、就地部署」时成立，会记进告警）。
    runplan::DriveTable drives;
    bool drivesInjected = false;
};

struct InstalledFile
{
    std::string path; // 目标机上的绝对路径（UTF-8）
    std::uint64_t size = 0;
};

struct InstallResult
{
    bool ok = false;
    std::string error;
    std::string targetDir;            // <SystemRoot>\System32\osp
    std::string osptdPath;            // 装好后的 osptd.exe
    std::string planDir;              // 装好后的 run 目录
    std::string launcherPath;         // osp-deploy.cmd
    std::vector<InstalledFile> files; // 全部铺下去的文件（含计划目录内容）
    std::uint64_t totalBytes = 0;
    bool verified = false;    // osptd --version 是否真的跑起来了
    std::string verifyOutput; // 实测输出前若干行，失败时贴进报告
    std::vector<std::string> warnings;
};

// 铺部署组件。可重复执行（覆盖同名文件），失败时返回 error 且不改动源文件。
InstallResult install(const config::Config& cfg, const InstallOptions& options);

// 卸载：删掉整个 targetDir。isUninstallable 为 false 时说明为什么不能删。
bool uninstall(const std::string& targetDir, std::string& error);

// 该铺到哪：<SystemRoot>\System32\<sub>，供 dry-run 与界面显示。
std::string defaultTargetDir(const std::string& subDir = std::string());

// 启动器的内容。单独暴露是为了让单测能核对「文件不存在时静默退出」这条。
std::string launcherScript(const std::string& planDir);

// unattend 里那条钩子的命令行。指向启动器而不是 osptd，缺文件时不会在登录时弹错。
std::string hookCommandLine(const std::string& subDir = std::string());

} // namespace osp::runtime
