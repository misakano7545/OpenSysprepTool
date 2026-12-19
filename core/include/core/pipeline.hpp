#pragma once

// 封装全流程编排（「点一下，从体检跑到关机」）
//
// 为什么需要这一层：在此之前 sysprep::run() 只是「调一次 sysprep.exe」，
// 体检、封装前设置、应答文件、结果取证是四件互不相干的事，得人工按顺序敲四条命令。
// SC 的形态是点一次「开始封装」，它自己把这串跑完并关机。本模块补的就是这条链。
//
// 与 SC 13 步工序的关系：
//   工序表仍然只有 sysprep::sequence() 一份（序号/文案/SC 键名与对照文档逐行对齐），
//   本模块按 id 给每一步挂一个执行器。没有等价实现或属高风险改写的步，一律标
//   Skipped 并写明理由，绝不假装执行过。
//
// 闸门只有三道，且都不许绕过（--force 只跳过「阻塞项」这一条）：
//   1. 体检的 critical 项非空 → 拒绝执行（UNDEPLOYABLE / 缺必需文件 / 非管理员…）
//   2. 封装前设置的 blockers 非空 → 拒绝执行
//   3. 应答文件生成失败 → 拒绝执行（没有应答文件的封装等于白封）

#include <functional>
#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/deploy_install.hpp"
#include "core/drvpack.hpp"
#include "core/gates.hpp"
#include "core/oem.hpp"
#include "core/sysprep_files.hpp"
#include "core/prepare.hpp"
#include "core/sysinfo.hpp"
#include "core/sysprep.hpp"

namespace osp::pipeline {

enum class StageState
{
    Pending,
    Running,
    Ok,
    Skipped,
    Failed,
};

const char* stageStateId(StageState state);
const char* stageStateText(StageState state);

struct Stage
{
    int index = 0;      // SC 工序号 1..13
    std::string id;     // sysprep::sequence() 的稳定标识
    std::string title;  // SC 进度文案
    std::string scWord; // SC 语言文件里的键名
    StageState state = StageState::Pending;
    std::string detail;             // 一句话结果（跳过原因 / 动作条数 / 失败原因）
    std::vector<std::string> lines; // 子步骤日志，失败时用于定位
};

struct Options
{
    config::Config cfg;
    bool force = false;       // 有阻塞项也照跑（危险，仅供明确知情时使用）
    bool skipCheckup = false; // 跳过现场体检（单测用；界面永远不跳过）
    bool oobe = true;         // false = /audit，封装后仍可登录核对
    std::string image;        // 可选：离线目标根（用于 KB4474419 检查）
    // 允许执行工序 6（清 DllCache）与工序 9（清 HAL 键）。
    // 这两步在 Vista+ 上要么不适用、要么做了没效果，所以默认关闭；
    // 打开前会先导出一份注册表备份，动作全部进回滚日志。
    bool allowRiskySteps = false;
    // 工序 12 铺完组件后要不要真跑一次 osptd 证明能起来。单测里关掉，
    // 因为测试机上没有装好的 osptd.exe；真实封装永远开着。
    bool skipRuntimeVerify = false;
    // 目标机的盘符表。部署发生在**另一台机器**上，路径解析必须靠这份模拟表，
    // 不能用本机枚举 —— 否则计划里的 D:\ 到了目标机可能根本没有 D 盘。
    bool hasInjectedDrives = false;
    runplan::DriveTable injectedDrives;

    // 应答文件的交付位置。空 = <SystemRoot>\Panther\unattend.xml。
    // 无论这里填什么，都会同时在 %TEMP% 里留一份并把它交给 /unattend:（与 SC 同构：
    // SC 先写 %LOCALAPPDATA%\Temp\ScSysprep.xml，再复制到 %windir%\Panther）。
    std::string unattendPath;
    std::string journalPath; // 封装前设置的回滚日志，空 = 不写
    // 结果 JSON 的落盘位置。**在调 sysprep 之前就会写一份**：
    // 封装成功会立刻关机，进程可能来不及返回，那一刻的进度与命令行就是唯一证据。
    std::string reportPath;

    // 封装后动作：空 = 取 cfg.sysprep.afterAction；仍为空 = shutdown
    std::string afterAction;

    // 单测注入：非空时用它代替真实 sysprep.exe（避免测试机上真的把系统封了）
    std::string sysprepProgram;
    // 单测注入：工序 2 的设备表（true 时用它代替 SetupAPI 现场枚举）
    bool hasInjectedDevices2 = false;
    std::vector<drvinv::Device> injectedDevices2;
    // 单测注入：用给定体检结果代替现场采集
    bool hasInjectedChecks = false;
    std::vector<sysinfo::Check> injectedChecks;
    // 单测注入：工序 1/3 的临界设备库读写。空 = 真注册表。
    // 单测必须注入内存表 —— 否则每跑一次测试都要提权往 HKLM 写东西。
    const gates::CddStore* cddStore = nullptr;
    // 工序 1/3/5/6/9 用的系统目录。空 = 本机（GetSystemWindowsDirectory）。
    // 单测指到临时目录：否则工序 5 会往真实的 System32\sysprep 写应答文件，
    // 那是不该由「跑测试」造成的系统改动。
    std::string equivalentSystemRoot;
};

struct Report
{
    bool ok = false;
    bool blocked = false;
    bool dryRun = true;
    std::string error;

    std::vector<Stage> stages;
    std::vector<std::string> blockers;
    std::vector<std::string> warnings;

    std::string unattendPath; // 交给 /unattend: 的那份（%TEMP% 下）
    // 应答文件正文。留在报告里是为了「跑之前先看它到底写了什么」——
    // 厂商图片的 <Logo> 指向哪、OEM 段有没有生成，都能在这里直接核对。
    std::string unattendText;
    std::string pantherPath; // %SystemRoot%\Panther 下的副本
    std::string commandLine;
    // 封装后动作（quit / reboot / shutdown / stay）。sysprep 命令行固定 /quit，
    // 关机/重启由调用方在写完成果后执行；这里是算好的有效值，调用方照它办。
    std::string afterAction;

    sysinfo::CheckupReport checkup;
    prepare::Plan preparePlan;
    prepare::ExecResult prepareResult;
    sysprep::RunResult sysprep;
    runtime::InstallResult runtime;
    drvpack::Plan srsPlan; // 工序 10 第一趟：厂商 SRS（srs/ 除 MS，或 srs64/）
    drvpack::Result srsResult;
    // 工序 10 第二趟：MS SRS（srs/MS）。SC 用 ScSRS.exe /ms 单独解这一套，
    // 我们照做 —— 两套各自出结论，不再混成一个数。
    drvpack::Plan msSrsPlan;
    drvpack::Result msSrsResult;
    drvpack::Plan driverPlan;     // 工序 11：系统驱动（vmd/ 标准 INF，x86 再加 srs/MS）
    drvpack::Result driverResult; // 工序 11 的执行与读回校验
    // 工序 1/3/5/6/9 的等价实现结果。这五步以前只有「跳过」和一句理由，
    // 现在各自有真正的动作与读回，证据必须一并落盘 —— 否则又变成「说做了」。
    gates::Result storageFix;           // 工序 1：标准存储控制器兜底
    gates::Result acpiFix;              // 工序 3：ACPI 引导期兜底
    sysprep_files::Result sysprepFiles; // 工序 5：封装文件就位
    gates::DllCacheOutcome dllCache;    // 工序 6：清 dllcache / 组件存储的账
    gates::HalAudit halAudit;           // 工序 9：封装后 HAL 与设备树核对
    // 厂商图片（SC 的 Lab_OemLogo）：铺到哪、有没有铺成。工序 4 之前就落盘，
    // 因为应答文件的 <Logo> 要指向映像内的那个路径。
    oem::LogoDeployResult logoDeploy;
    std::string journalPath;
};

using ProgressFn = std::function<void(const Stage&)>;

// 只计算：跑体检、算封装前设置、生成应答文件文本、拼命令行，不改任何东西。
Report plan(const Options& options);

// SC 的真实执行顺序（不是工序表 1..13 的编号顺序）。
// 依据是解包后的 Scpt：`[Sysprep.*]` 各节日志的唯一引用点都落在同一个函数体内，
// 按地址顺序排出来是 1,3,4,5,6,7,8,2,10,11,9,12,13 —— 工序 2 在 sysprep 之后，
// 10/11 也在之后，而 9 排在 10/11 之后。工序表仍按 1..13 显示。
std::vector<std::string> executionOrder();

// 真跑。onStage 在每个阶段开始/结束时触发（在工作线程里，调用方负责转线程）。
// 阶段按 executionOrder() 的顺序推进，不是工序表顺序。
Report run(const Options& options, const ProgressFn& onStage = ProgressFn());

std::string toJson(const Report& report);
std::string textReport(const Report& report);

// 给界面用的一段话：哪一步做了什么、卡在哪
std::string toSummaryText(const Report& report);

} // namespace osp::pipeline
