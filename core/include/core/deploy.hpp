#pragma once

// 部署运行时（宪章 §8 M5）
//
// osptd 不重新解析配置，只消费 ospt --gen-runplan 产出的 run/runplan.json ——
// 路径、命令行、等待策略、创建标志在 M4 就已定下来，这里只负责**执行**它们。
// 单一事实来源的好处是：验收脚本查过的产物，就是运行时真正执行的东西。

#include <cstdint>
#include <functional>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "core/config.hpp"

namespace osp::deploy {

// ---------------------------------------------------------------- 计划模型

struct Task
{
    int index = 0;
    std::string type; // run / reg / deleteFile / deleteDir
    std::string sourceTarget;
    std::string resolvedPath;
    std::string searchedDrive;
    bool resolvedFromDriveTable = false;
    bool isCleanupCommand = false; // 「善后处理」追加的删除命令
    std::string commandLine;
    std::string windowStyle;
    std::uint16_t showWindow = 1;
    std::string showWindowName;
    std::string waitStrategy;
    std::uint32_t creationFlags = 0;
    std::string creationFlagsName;
    std::string waitMode; // none / infinite / timeout
    int timeoutMs = 0;
    std::string timeoutAction; // kill / continue
};

struct Phase
{
    std::string id; // preinstall / install / postinstall / logon / desktop
    // 这一阶段跑完要重启（SC 用 ScRestart.exe 干这件事），重启后靠 state.json 续跑。
    // 只在计划文件里显式写了 restartAfter 才成立，不由界面开关控制。
    bool restartAfter = false;
    std::string label;
    std::string script;
    int taskCount = 0;
    std::vector<Task> tasks;
};

// 部署画面三段文案（SC 部署模块的 Text1/2/4_Tilte/Text）：before=部署前，
// during=部署中，after=部署后（desktop 与 logon 都算部署后）。
struct StageText
{
    std::string id;
    std::string title;
    std::string text;
};

struct Plan
{
    bool ok = false;
    std::string error;
    std::string directory; // run/
    std::string planFile;  // run/runplan.json
    int taskCount = 0;
    std::vector<Phase> phases;
    // 部署过程的呈现设置（由 --gen-runplan 从配置写进计划文件）
    std::string presentationModule; // grid / colorBar / image
    std::string presentationBackground;
    std::string presentationTitle;
    std::string presentationImage;
    int presentationSwitchSeconds = 10;
    int presentationResolutionX = 0;
    int presentationResolutionY = 0;
    std::string presentationFontColor;         // "#RRGGBB"，空 = 默认
    std::vector<StageText> presentationStages; // 三段部署文案（SC 部署模块的 Text1/2/4）
    // 四套模块各自的配色与文字（SC 的 Gb_DM*_Fontset / Probarset / Textset）。
    // 与 runplan 里的同名结构一一对应，部署端按当前 module 取自己那条。
    struct ModuleStyle
    {
        std::string id;
        std::string fontColor;
        std::string fontHotColor;
        std::string barColor;
        std::string barHotColor;
        std::string picType;
        std::array<std::string, 4> stageTitles;
        std::array<std::string, 4> stageTexts;
    };
    std::vector<ModuleStyle> presentationModuleStyles;
    std::string presentationProgressBarStyle;
    std::string presentationProgressBarBgImage;
    std::string presentationProgressBarFillImage;
    bool presentationShowElapsed = true;
    bool presentationShowInstallTimer = false;
    bool presentationShowSystemTime = false;
    // 快捷键启动（Cb_Openhotkey + Gb_Hotkeyinfo 三格）
    struct HotkeySpec
    {
        std::string tip;
        std::string key;
        std::string tool;
    };
    bool presentationEnableHotkeys = false;
    std::array<HotkeySpec, 3> presentationHotkeys;
    // 部署完成后的重启（SC 的 Cb_Reboot + Rb_Silence/Rb_Show）
    bool rebootAfterDeploy = false;
    bool rebootSilent = true;
    int rebootSeconds = 10;
    // 部署校验（SC 的 Cb_Tampering / Btn_DisableVmrun / SA_Rb_hijack_*）
    bool verifyIntegrity = false;
    std::vector<config::DeploySettings::TamperEntry> tamperFiles;
    bool blockVirtualMachine = false;
    std::string hijackMode = "terminate";
    std::string hijackTip;
    bool hijackShowTip = true;
    std::string controllerMd5; // 生成计划时 osptd 自身的 MD5，用于判断主控是否被替换
    std::vector<std::string> warnings;
};

// 部署前闸门的判定结果
struct PreflightResult
{
    bool blocked = false;     // true = 拒绝部署
    std::string reason;       // 拒绝原因（原样给用户看）
    std::string tamperedFile; // 命中的被篡改文件（空 = 不是防篡改导致的）
    bool controllerHijacked = false;
    std::string tip;                  // SC 的「被劫持弹出提示告之用户」
    std::vector<std::string> checked; // 通过的检查项，便于逐条打印
    std::vector<std::string> warnings;
};

// 执行任何任务前先跑这三道闸门：虚拟机检测、文件防篡改、部署主控校验。
// 纯只读，不改目标机。
PreflightResult preflight(const Plan& plan);

// 当前进程有没有可用的交互桌面（窗口站是否可见）。
// 用来决定「能不能弹提示框」：CI / 计划任务里没有可见窗口站，弹框会永久阻塞。
bool interactiveDesktopAvailable();

// 从运行计划目录读 run/runplan.json（UTF-8 路径）
Plan load(const std::string& utf8Directory);

// 任务类型的中文动作描述：运行程序 / 导入注册表 / 删除文件 / 删除目录
const char* taskTypeLabel(const std::string& type);

// --dry-run 的报告：逐阶段逐任务说明「将要执行什么」，不需要任何权限
std::string dryRunReport(const Plan& plan);

// 把该任务的等待策略落到具体语义上，供 dry-run 与日志共用
std::string describeWait(const Task& task);

// ---------------------------------------------------------------- 执行

struct TaskOutcome
{
    int index = 0;
    std::string phase;
    std::string commandLine;
    bool launched = false;
    std::uint32_t pid = 0;
    std::uint32_t exitCode = 0;
    // exited          等待完成，进程正常结束
    // not-waited      不等待，句柄已关
    // timeout-killed  超时且 timeoutAction=kill，进程被终止
    // timeout-continued 超时且 timeoutAction=continue，进程留着继续跑
    // launch-failed   CreateProcess 失败
    // wait-failed     进程已启动，但 WaitForSingleObject 本身失败
    std::string waitResult;
    std::uint64_t elapsedMs = 0;
    bool ok = false;
    std::string message;
};

// 进度汇报回调。dry-run 不触发；真实执行时由 deploy/ 的进度页实现。
struct Sink
{
    virtual ~Sink() = default;
    virtual void phaseStart(const Phase& phase, int ordinal, int total)
    {
        (void)phase;
        (void)ordinal;
        (void)total;
    }
    virtual void taskStart(const Phase& phase, const Task& task, int ordinal, int total)
    {
        (void)phase;
        (void)task;
        (void)ordinal;
        (void)total;
    }
    virtual void taskFinish(const Phase& phase, const Task& task, const TaskOutcome& outcome)
    {
        (void)phase;
        (void)task;
        (void)outcome;
    }
    virtual void phaseFinish(const Phase& phase, int okCount, int failedCount)
    {
        (void)phase;
        (void)okCount;
        (void)failedCount;
    }
};

struct Options
{
    bool stopOnError = true; // 失败即中止后续任务与阶段
    std::string logPath;     // 为空则不落盘（日志仍走 sink 与返回值）
    Sink* sink = nullptr;
    // ---- 断点续跑（ScRestart 的等价物） ----
    // 账本默认落在 <计划目录>\state.json。persistState=false 时完全不碰盘，
    // 保证「手工跑一次」不会给下次留下半截状态。
    bool persistState = false;
    std::string statePath; // 空 = statePathFor(plan.directory)
    // 阶段跑完要求重启时调这个。为空 = 只把 rebootRequested 记进结果，不真重启
    // （单测与 CI 都走这条路，谁也不会把自己重启掉）。
    std::function<bool(std::string& error)> reboot;
};

struct RunResult
{
    bool ok = false;
    std::string error;
    int totalTasks = 0;
    int executedTasks = 0;
    int skippedTasks = 0;         // 上一轮已完成、本次跳过的任务数（resumed 才有）
    bool resumed = false;         // 是否从 state.json 接过断点
    bool rebootRequested = false; // 有阶段要求重启，且后面还有事要做
    std::string statePath;
    std::string stateStatus; // running / done
    int failedTasks = 0;
    std::string abortedAtPhase;
    int abortedAtIndex = 0;
    std::vector<TaskOutcome> outcomes;
    // 中止时留下的「已执行任务」反序清单，供续跑与人工回滚判断。
    // M5 只做到「停干净 + 可追溯」；真正的撤销语义需要宪章明确（见 §8 M5 待定项）。
    std::vector<std::string> rollbackRecord;
    std::uint64_t elapsedMs = 0;
};

// ---------------------------------------------------------------- 状态账本
//
// SC 把「部署到哪一步了」交给 ScTasks 自己记，重启后 ScRestart 拉起来接着干。
// 我们等价做一份最小的账本：每个完成的任务记一个 "phase#index"，重启后跳过它们。
// 只记「已完成」，不记「做了一半」—— 任务粒度的原子性就是这个文件的全部语义。
struct Ledger
{
    int version = 1;
    std::string status = "running"; // running / done
    std::string updatedAt;          // 本机时间，给人看的
    std::vector<std::string> completed;
    // 正在重启途中（阶段 restartAfter 已排重启）：下次登录要先跑剩下的
    bool rebootPending = false;

    bool has(const std::string& phase, int index) const;
    void mark(const std::string& phase, int index);
    int count() const
    {
        return static_cast<int>(completed.size());
    }
};

std::string statePathFor(const std::string& planDirectory);
bool loadLedger(const std::string& utf8Path, Ledger& out, std::string& error);
bool saveLedger(const std::string& utf8Path, const Ledger& ledger, std::string& error);
std::string ledgerToJson(const Ledger& ledger);

// 按阶段取部署文案：preinstall -> before，install -> during，其余 -> after。
// 计划里没填时返回空指针，调用方回退到阶段自己的 label。
const StageText* stageTextFor(const Plan& plan, const std::string& phaseId);

// 部署分辨率（SC 的「部署前 → 部署分辨率设置」）。真的改显示模式，
// 不是只记配置：部署程序常在有桌面的 WinPE / 已进系统的机器上跑，
// 分辨率变了才能保证进度页不被裁切。
struct DisplayChange
{
    bool applied = false;
    int previousX = 0;
    int previousY = 0;
    int currentX = 0;
    int currentY = 0;
};
bool applyResolution(int width, int height, DisplayChange& change, std::string& error);
bool restoreResolution(const DisplayChange& change, std::string& error);
// 当前主显示器的分辨率；读不到返回 false
bool currentResolution(int& width, int& height);

// 重启/关机（SC 的 Rb_Silence=静默、Rb_Show=倒计时）。
// silent=true 时 delaySeconds 忽略；否则按 delaySeconds 给系统倒计时。
bool requestRestart(bool silent, int delaySeconds, std::string& error);

RunResult execute(const Plan& plan, const Options& options);

// --report 的内容
std::string toJson(const RunResult& result);

} // namespace osp::deploy
