#include "core/pipeline.hpp"

#include "core/deploy_install.hpp"
#include "core/drvpack.hpp"
#include "core/stepprobe.hpp"
#include "core/unattend.hpp"
#include "core/win7.hpp"

// NOMINMAX：windows.h 的 min/max 宏会把 std::min/std::max 和 nlohmann 里的同名
// 模板一起吃掉，编译期报一堆看不懂的错。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

#include <nlohmann/json.hpp>

namespace osp::pipeline {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

// ---------------------------------------------------------------- 字符串与路径

std::wstring toWide(const std::string& text)
{
    if (text.empty())
    {
        return std::wstring();
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

std::string toUtf8(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string utf8(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr
    );
    return utf8;
}

std::string joinPath(const std::string& left, const std::string& right)
{
    if (left.empty())
    {
        return right;
    }
    if (right.empty())
    {
        return left;
    }
    const bool leftSep = left.back() == '\\' || left.back() == '/';
    const bool rightSep = right.front() == '\\' || right.front() == '/';
    if (leftSep && rightSep)
    {
        return left + right.substr(1);
    }
    if (leftSep || rightSep)
    {
        return left + right;
    }
    return left + "\\" + right;
}

// 系统目录。用 GetSystemWindowsDirectoryW 而不是读 %windir%：
// 32 位进程在 64 位系统上访问 System32 会被重定向到 SysWOW64，而 Sysprep 只在 System32 下。
std::string systemRoot()
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const UINT length = ::GetSystemWindowsDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    return toUtf8(std::wstring(buffer, length));
}

std::string tempPath()
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = ::GetTempPathW(static_cast<DWORD>(std::size(buffer)), buffer);
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    std::string text = toUtf8(std::wstring(buffer, length));
    while (!text.empty() && (text.back() == '\\' || text.back() == '/'))
    {
        text.pop_back();
    }
    return text;
}

bool writeTextFile(const std::string& utf8Path, const std::string& text, std::string& error)
{
    const fs::path path = toWide(utf8Path);
    std::error_code code;
    const fs::path parent = path.parent_path();
    if (!parent.empty() && !fs::exists(parent, code))
    {
        fs::create_directories(parent, code);
        if (code)
        {
            error = "建目录失败：" + toUtf8(parent.wstring()) + "（" + code.message() + "）";
            return false;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "写入失败：" + utf8Path;
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out)
    {
        error = "写入中断：" + utf8Path;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- 阶段执行器

// 每一步挂哪种执行器。gate 的步即便 status 写着 done 也不许自动跑 ——
// 它们改写存储控制器 / HAL，失败会留下无法引导的系统。
enum class Exec
{
    Gate,        // 高风险改写，默认不执行
    Drivers,     // 工序 2：卸载第三方驱动包（prepare 的一个子集）
    SrsDrivers,  // 工序 10：磁盘控制器扩展驱动（srs/ 或 srs64/，按 OS 版本选包）
    DriverPack,  // 工序 11：系统驱动（vmd/ 标准 INF，x86 再加 srs/MS）
    Unattend,    // 工序 4：生成并落盘应答文件
    Settings,    // 工序 7：系统信息 / 优化 / 首次进桌面 / 部署设置 / OEM
    Sysprep,     // 工序 8：真执行 sysprep.exe
    Junk,        // 工序 13：清理临时文件与封装前清理
    DeployFiles, // 工序 12：把部署组件（osptd + 运行计划）铺到目标机
    Missing,     // 本版本没有等价实现
};

Exec execOf(const std::string& id)
{
    if (id == "removeDrivers")
    {
        return Exec::Drivers;
    }
    if (id == "loadSrsDrivers")
    {
        return Exec::SrsDrivers;
    }
    if (id == "loadMsDrivers")
    {
        return Exec::DriverPack;
    }
    if (id == "writeUnattend")
    {
        return Exec::Unattend;
    }
    if (id == "systemSettings")
    {
        return Exec::Settings;
    }
    if (id == "runSysprep")
    {
        return Exec::Sysprep;
    }
    if (id == "clearJunkFiles")
    {
        return Exec::Junk;
    }
    if (id == "addDeployFiles")
    {
        return Exec::DeployFiles;
    }
    if (id == "changeHdc" || id == "changeStandardPc" || id == "clearDllCache" || id == "setHal")
    {
        return Exec::Gate;
    }
    return Exec::Missing;
}

// 没有等价实现的四步：说清楚为什么，而不是含糊地写「跳过」。
std::string missingReason(const std::string& id)
{
    if (id == "decodeSysprep")
    {
        return "SC 这一步是把自家语言包/AppPatch 组件写进系统（Scchs.sc、AppAssociations.dll、"
               "StartLayout.dll），属它的私货，本工具不提供等价物";
    }
    return "本版本没有等价实现";
}

// 工序 10/11 共用的预览文案：这一套装什么、装多少。
std::string describeDriverPlan(const drvpack::Plan& plan)
{
    std::string out;
    if (plan.useSrs64)
    {
        out = "将铺设 srs64（" + plan.os.name + " x64 SRS）：" + std::to_string(plan.srs64FileCount) +
            " 个文件 / " + std::to_string(plan.srs64Bytes / 1024ULL) + " KB → " + plan.systemRoot +
            "；CDD 绑定 " + std::to_string(plan.srs64CddKeys) + " 条";
        if (plan.srs64ClassSkipped > 0)
        {
            out += "；Class 过滤器 " + std::to_string(plan.srs64ClassSkipped) +
                " 条不写（依赖 PnP 装包后的过滤驱动）";
        }
    }
    else if (!plan.srsChoice.empty())
    {
        out = "将注入 " + plan.srsChoice + "（" + plan.os.name + "）：" + std::to_string(plan.packageCount) +
            " 个包 / " + std::to_string(plan.sysFileCount) + " 个 .sys / " +
            std::to_string(plan.serviceCount) + " 个服务 / " + std::to_string(plan.cddCount) + " 条 CDD";
    }
    if (plan.infPackageCount > 0)
    {
        out += (out.empty() ? "" : "；") + std::to_string(plan.infPackageCount) + " 个标准 INF 包";
    }
    if (plan.foreignSysFiles > 0)
    {
        out += "；" + std::to_string(plan.foreignSysFiles) + " 个 .sys 架构不符（" +
            drvpack::archId(plan.arch) + " 目标），将跳过";
    }
    return out.empty() ? "没有可装的驱动" : out;
}

std::vector<Stage> makeStages()
{
    std::vector<Stage> stages;
    for (const sysprep::Step& step : sysprep::sequence())
    {
        Stage stage;
        stage.index = step.index;
        stage.id = step.id;
        stage.title = step.title;
        stage.scWord = step.scWord;
        stages.push_back(std::move(stage));
    }
    return stages;
}

bool startsWith(const std::string& text, const std::string& prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

// 闸门工序（1 / 3 / 6 / 9）：现场取证 + 是否真的有动作可做
struct GateInfo
{
    std::string verdict;
    std::vector<std::string> evidence;
    bool actionable = false; // 打开 allowRiskySteps 之后是否真的会做事
};

GateInfo gateInfoFor(const std::string& id)
{
    GateInfo info;
    if (id == "changeHdc")
    {
        const stepprobe::StorageProbe probe = stepprobe::storage();
        info.verdict = probe.verdict;
        info.evidence = probe.evidence;
        // 改存储控制器只能离线做（注驱动 + 回滚验证），不在在线流程里自动执行
        info.actionable = false;
    }
    else if (id == "changeStandardPc")
    {
        const stepprobe::HalProbe probe = stepprobe::hal();
        info.verdict = probe.verdict;
        info.evidence = probe.evidence;
        info.actionable = false;
    }
    else if (id == "clearDllCache")
    {
        const stepprobe::DllCacheProbe probe = stepprobe::dllCache();
        info.verdict = probe.verdict;
        info.evidence.push_back("dllcache 目录: " + probe.path + (probe.exists ? "（存在）" : "（不存在）"));
        info.evidence.push_back(
            "文件数 " + std::to_string(probe.fileCount) + " / 字节 " + std::to_string(probe.bytes) +
            "；WinSxS " + (probe.winSxS ? "存在" : "不存在")
        );
        info.actionable = probe.exists && probe.fileCount > 0;
    }
    else if (id == "setHal")
    {
        const stepprobe::HalProbe probe = stepprobe::hal();
        info.verdict =
            "实测（2026-12-05，Win10 22H2）：管理员直接删 Enum\\ACPI_HAL 报 GetLastError=5 拒绝访问；"
            "改用 SYSTEM 计划任务能删掉，重启后 PnP 自己重建、系统照常启动，"
            "但 72 个设备变 Unknown（ACPI\\PNP0xxx 与 PCI 根端口一片）。所以这一步在 Vista+ 上"
            "要么删不动、要么删了伤系统，本工具不执行，也不提供 SYSTEM 变体";
        info.evidence = probe.evidence;
        info.actionable = false;
    }
    else
    {
        info.verdict = "高风险改写，默认不执行";
    }
    return info;
}

// 工序 6 真正执行时的动作。工序 9 不提供动作（见下）。
std::vector<prepare::Action>
riskyActionsFor(const std::string& id, const stepprobe::DllCacheProbe& dllCacheProbe)
{
    std::vector<prepare::Action> actions;

    if (id == "clearDllCache" && dllCacheProbe.exists)
    {
        prepare::Action action;
        action.kind = prepare::ActionKind::DeleteTree;
        action.id = "sysprep.clearDllCache";
        action.group = "封装清理";
        action.title = "清空 DllCache 目录";
        action.sourceField = "sysprep.cleanDllCache";
        action.path = dllCacheProbe.path;
        action.irreversible = true;
        action.note = "占用中的文件会跳过；清后由部署阶段还原";
        actions.push_back(std::move(action));
    }

    // 工序 9（清 HAL）刻意不提供动作。实测（2026-12-05，Win10 22H2）：
    //   管理员身份 RegDeleteTree → GetLastError=5 拒绝访问，删不动；
    //   改用 SYSTEM 计划任务能删掉，重启后系统照常启动、PnP 自己重建，
    //   但 72 个设备变 Unknown（ACPI\PNP0xxx 与 PCI 根端口一片）。
    // 两条路都不该走：一条无效，一条伤系统。所以只做取证与说明。
    return actions;
}

std::vector<prepare::Action> pickActions(
    const prepare::Plan& plan,
    const std::vector<std::string>& prefixes,
    const std::vector<std::string>& groups
)
{
    std::vector<prepare::Action> picked;
    for (const prepare::Action& action : plan.actions)
    {
        bool hit = false;
        for (const std::string& prefix : prefixes)
        {
            if (startsWith(action.id, prefix))
            {
                hit = true;
                break;
            }
        }
        if (!hit)
        {
            for (const std::string& group : groups)
            {
                if (action.group == group)
                {
                    hit = true;
                    break;
                }
            }
        }
        if (hit)
        {
            picked.push_back(action);
        }
    }
    return picked;
}

void appendJournal(prepare::Journal& target, const prepare::Journal& source)
{
    for (const prepare::JournalEntry& entry : source.entries)
    {
        target.entries.push_back(entry);
    }
}

std::string defaultAfterAction(const Options& options)
{
    if (!options.afterAction.empty())
    {
        return options.afterAction;
    }
    if (!options.cfg.sysprep.afterAction.empty())
    {
        return options.cfg.sysprep.afterAction;
    }
    return "shutdown";
}

} // namespace

// ---------------------------------------------------------------- 状态文本

const char* stageStateId(StageState state)
{
    switch (state)
    {
    case StageState::Pending:
        return "pending";
    case StageState::Running:
        return "running";
    case StageState::Ok:
        return "ok";
    case StageState::Skipped:
        return "skipped";
    case StageState::Failed:
        return "failed";
    }
    return "pending";
}

const char* stageStateText(StageState state)
{
    switch (state)
    {
    case StageState::Pending:
        return "待办";
    case StageState::Running:
        return "进行中";
    case StageState::Ok:
        return "完成";
    case StageState::Skipped:
        return "跳过";
    case StageState::Failed:
        return "失败";
    }
    return "待办";
}

// ---------------------------------------------------------------- 计划

Report plan(const Options& options)
{
    Report report;
    report.dryRun = true;
    report.stages = makeStages();

    // ---- 闸门 1：体检
    if (options.hasInjectedChecks)
    {
        report.checkup.checks = options.injectedChecks;
    }
    else if (!options.skipCheckup)
    {
        report.checkup = sysinfo::collect();
    }
    for (const sysinfo::Check* check : sysinfo::blockingChecks(report.checkup))
    {
        report.blockers.push_back(
            check->title + "：" + check->message + "（处理：" + check->resolution + "）"
        );
    }

    // ---- 封装前设置
    const prepare::Options prepareOptions = [&options] {
        prepare::Options base = prepare::defaultOptions();
        base.devices = options.injectedDevices2;
        base.devicesInjected = options.hasInjectedDevices2;
        return base;
    }();
    report.preparePlan = prepare::build(options.cfg, prepareOptions);
    for (const std::string& blocker : report.preparePlan.blockers)
    {
        report.blockers.push_back(blocker);
    }
    for (const std::string& warning : report.preparePlan.warnings)
    {
        report.warnings.push_back("封装前设置：" + warning);
    }

    // ---- 应答文件：先算文本。生成失败就是硬阻塞。
    const unattend::GenResult generated = unattend::generate(options.cfg);
    if (!generated.ok)
    {
        report.blockers.push_back("应答文件生成失败：" + generated.error);
    }

    // ---- 两份交付路径（与 SC 同构：一份临时、一份 Panther）
    const std::string root = systemRoot();
    report.pantherPath =
        options.unattendPath.empty() ? joinPath(root, "Panther\\unattend.xml") : options.unattendPath;
    const std::string temp = tempPath();
    report.unattendPath = temp.empty() ? report.pantherPath : joinPath(temp, "OsptSysprep.xml");

    // ---- 工序 8 的命令行
    //
    // 这里不用 sysprep::plan()：那个函数在 checks 为空时会现场再 collect 一次体检，
    // 编排器已经把体检结果拿在手里了，再采集一遍既慢又会让单测结果依赖跑测试的机器。
    sysprep::Options sp;
    sp.unattendPath = report.unattendPath;
    sp.afterAction = defaultAfterAction(options);
    sp.oobe = options.oobe;
    sp.generalize = options.cfg.sysprep.generateNewSid;

    const std::string program = sysprep::sysprepPath();
    report.commandLine = sysprep::buildCommandLine(sp, program);
    if (program.empty() || !win7::probeFileNative(toWide(program)).exists)
    {
        report.blockers.push_back(
            "找不到 sysprep.exe（" + (program.empty() ? std::string("路径推不出来") : program) +
            "）：本机没有 Sysprep 组件，或 32 位进程下被 WOW64 重定向遮蔽"
        );
    }
    const sysprep::Sha2Check sha2 = sysprep::checkSha2Support(options.image);
    if (sha2.checked && !sha2.ok)
    {
        report.blockers.push_back(sha2.note);
    }

    report.blocked = !report.blockers.empty() && !options.force;
    report.ok = !report.blocked && report.error.empty();

    // 预览态：把每步会做什么写清楚，不执行
    for (Stage& stage : report.stages)
    {
        switch (execOf(stage.id))
        {
        case Exec::Gate: {
            const GateInfo info = gateInfoFor(stage.id);
            stage.state = StageState::Skipped;
            stage.detail = info.verdict;
            stage.lines = info.evidence;
            const bool runnable = (stage.id == "clearDllCache" || stage.id == "setHal") && info.actionable;
            if (options.allowRiskySteps && runnable)
            {
                stage.state = StageState::Pending;
                stage.detail += "；已开启 --allow-risky-steps，本次会执行";
            }
            break;
        }
        case Exec::Missing:
            stage.state = StageState::Skipped;
            stage.detail = missingReason(stage.id);
            break;
        case Exec::DeployFiles: {
            // 预览：只报「铺到哪、铺什么」，不真拷。
            const std::string target = runtime::defaultTargetDir();
            if (!options.cfg.deploy.installRuntime)
            {
                stage.state = StageState::Skipped;
                stage.detail = "配置关闭了「铺设部署组件」（deploy.installRuntime=false）";
            }
            else if (target.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = "推不出 SystemRoot，无法确定铺设位置";
            }
            else
            {
                stage.state = StageState::Pending;
                stage.detail = "将把 osptd.exe + 运行计划铺到 " + target;
            }
            break;
        }
        case Exec::Drivers: {
            const auto picked = pickActions(report.preparePlan, {"sysprep.uninstallDriver."}, {});
            stage.state = picked.empty() ? StageState::Skipped : StageState::Pending;
            stage.detail = picked.empty() ? "配置未开启「卸载本机设备驱动」"
                                          : "将卸载 " + std::to_string(picked.size()) + " 个第三方驱动包";
            break;
        }
        case Exec::SrsDrivers:
        case Exec::DriverPack: {
            const bool isSrs = execOf(stage.id) == Exec::SrsDrivers;
            drvpack::Plan& target = isSrs ? report.srsPlan : report.driverPlan;
            if (options.cfg.sysprep.driverPackPath.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail =
                    "没有配置驱动包（sysprep.driverPackPath 为空）。本工具不内置驱动，"
                    "要跑这一步请指向 OpenSysprepDriver 的克隆目录：ospt --pack --driver-pack <目录>";
                break;
            }
            target = drvpack::plan(
                options.cfg.sysprep.driverPackPath,
                std::string(),
                {},
                drvpack::TargetArch::Auto,
                isSrs ? drvpack::Set::VendorSrs : drvpack::Set::SystemDrivers
            );
            if (!target.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = "驱动包不可用：" + target.error;
                break;
            }
            for (const std::string& warning : target.warnings)
            {
                report.warnings.push_back("驱动包：" + warning);
            }
            if (target.srsUnsupported)
            {
                stage.state = StageState::Skipped;
                stage.detail = "No Support：目标 " + std::string(drvpack::archId(target.arch)) + " / " +
                    target.os.name + " 没有对应的驱动包，本步不做";
                break;
            }
            stage.state = StageState::Pending;
            stage.detail = describeDriverPlan(target);
            break;
        }
        case Exec::Unattend:
            stage.state = generated.ok ? StageState::Pending : StageState::Failed;
            stage.detail =
                generated.ok ? "生成并写到 " + report.unattendPath : "生成失败：" + generated.error;
            break;
        case Exec::Settings: {
            const auto picked = pickActions(
                report.preparePlan, {}, {"系统信息", "系统优化", "首次进桌面", "部署设置", "OEM"}
            );
            stage.state = picked.empty() ? StageState::Skipped : StageState::Pending;
            stage.detail = picked.empty() ? "配置里没有要落地的系统设置"
                                          : "将执行 " + std::to_string(picked.size()) + " 条设置动作";
            break;
        }
        case Exec::Sysprep:
            stage.state = StageState::Pending;
            stage.detail = report.commandLine;
            break;
        case Exec::Junk: {
            const auto picked = pickActions(report.preparePlan, {"sysprep.cleanTemp."}, {"封装前清理"});
            stage.state = picked.empty() ? StageState::Skipped : StageState::Pending;
            stage.detail =
                picked.empty() ? "配置未开启清理" : "将执行 " + std::to_string(picked.size()) + " 条清理动作";
            break;
        }
        }
    }

    if (report.blocked)
    {
        for (Stage& stage : report.stages)
        {
            if (stage.state == StageState::Pending)
            {
                stage.state = StageState::Skipped;
                stage.detail = "存在阻塞项，未执行";
            }
        }
    }
    return report;
}

// ---------------------------------------------------------------- 执行

Report run(const Options& options, const ProgressFn& onStage)
{
    Report report = plan(options);
    report.dryRun = false;

    // plan() 已经算好的东西直接沿用：体检、设置计划、应答文件文本、命令行。
    if (report.blocked)
    {
        return report;
    }

    const unattend::GenResult generated = unattend::generate(options.cfg);
    if (!generated.ok)
    {
        report.error = "应答文件生成失败：" + generated.error;
        return report;
    }

    prepare::Journal journal;
    std::string journalError;
    bool failed = false;

    const auto notify = [&onStage](const Stage& stage) {
        if (onStage)
        {
            onStage(stage);
        }
    };

    for (std::size_t i = 0; i < report.stages.size(); ++i)
    {
        Stage& stage = report.stages[i];

        if (stage.state == StageState::Skipped)
        {
            notify(stage);
            continue;
        }
        if (failed)
        {
            stage.state = StageState::Skipped;
            stage.detail = "前序步骤失败，未执行";
            notify(stage);
            continue;
        }

        stage.state = StageState::Running;
        notify(stage);

        const Exec exec = execOf(stage.id);

        if (exec == Exec::Gate)
        {
            const GateInfo info = gateInfoFor(stage.id);
            stage.lines = info.evidence;

            const bool runnable = options.allowRiskySteps && info.actionable &&
                (stage.id == "clearDllCache" || stage.id == "setHal");
            if (!runnable)
            {
                stage.state = StageState::Skipped;
                stage.detail = info.verdict;
                notify(stage);
                continue;
            }

            // 真执行：动作表里带 reg export 备份，删坏了还能导回去
            const auto actions = riskyActionsFor(stage.id, stepprobe::dllCache());
            if (actions.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = info.verdict + "；没有可执行的动作";
                notify(stage);
                continue;
            }

            const prepare::ExecResult executed = prepare::executeActions(actions);
            appendJournal(journal, executed.journal);
            report.prepareResult.applied += executed.applied;
            report.prepareResult.failed += executed.failed;
            for (const std::string& line : executed.log)
            {
                stage.lines.push_back(line);
            }
            for (const std::string& nte : executed.warnings)
            {
                report.warnings.push_back(nte);
            }

            if (executed.failed > 0)
            {
                stage.state = StageState::Failed;
                stage.detail = std::to_string(executed.failed) + " 条动作失败" +
                    (executed.error.empty() ? std::string() : "：" + executed.error);
                failed = true;
            }
            else
            {
                stage.state = StageState::Ok;
                stage.detail = info.verdict + "；本次已执行 " + std::to_string(executed.applied) + " 条动作";
            }
            notify(stage);
            continue;
        }
        if (exec == Exec::Missing)
        {
            stage.state = StageState::Skipped;
            stage.detail = missingReason(stage.id);
            notify(stage);
            continue;
        }

        if (exec == Exec::SrsDrivers || exec == Exec::DriverPack)
        {
            const bool isSrs = exec == Exec::SrsDrivers;
            drvpack::Plan& target = isSrs ? report.srsPlan : report.driverPlan;
            drvpack::Result& outcome = isSrs ? report.srsResult : report.driverResult;

            if (options.cfg.sysprep.driverPackPath.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = "没有配置驱动包（sysprep.driverPackPath 为空），本步不做";
                notify(stage);
                continue;
            }
            if (!target.ok)
            {
                target = drvpack::plan(
                    options.cfg.sysprep.driverPackPath,
                    std::string(),
                    {},
                    drvpack::TargetArch::Auto,
                    isSrs ? drvpack::Set::VendorSrs : drvpack::Set::SystemDrivers
                );
            }
            if (!target.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = "驱动包不可用：" + target.error;
                failed = true;
                notify(stage);
                continue;
            }
            if (target.srsUnsupported)
            {
                stage.state = StageState::Skipped;
                stage.detail = "No Support：目标 " + std::string(drvpack::archId(target.arch)) + " / " +
                    target.os.name + " 没有对应的驱动包，本步不做";
                notify(stage);
                continue;
            }

            outcome = drvpack::apply(target);
            stage.lines = outcome.log;
            for (const std::string& warning : outcome.warnings)
            {
                report.warnings.push_back("驱动包：" + warning);
            }

            if (!outcome.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = outcome.error;
                failed = true;
            }
            else if (target.useSrs64)
            {
                stage.state = StageState::Ok;
                stage.detail = "铺设 srs64：" + std::to_string(outcome.copied) + " 个文件（" +
                    std::to_string(outcome.unchanged) + " 个已是最新）、CDD " +
                    std::to_string(outcome.cddWritten) + " 条" +
                    (outcome.packagesAdded > 0 ? "、" + std::to_string(outcome.packagesAdded) + " 个 INF 包"
                                               : std::string()) +
                    "；" + outcome.verifySummary;
            }
            else
            {
                stage.state = StageState::Ok;
                stage.detail = "注入 " + std::to_string(outcome.copied) + " 个 .sys（" +
                    std::to_string(outcome.unchanged) + " 个已是最新）、" +
                    std::to_string(outcome.servicesWritten) + " 条服务键、" +
                    std::to_string(outcome.cddWritten) + " 条 CDD 键" +
                    (outcome.packagesAdded > 0 ? "、" + std::to_string(outcome.packagesAdded) + " 个 INF 包"
                                               : std::string()) +
                    "；" + outcome.verifySummary;
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::Drivers || exec == Exec::Settings || exec == Exec::Junk)
        {
            std::vector<prepare::Action> picked;
            if (exec == Exec::Drivers)
            {
                picked = pickActions(report.preparePlan, {"sysprep.uninstallDriver."}, {});
            }
            else if (exec == Exec::Settings)
            {
                picked = pickActions(
                    report.preparePlan, {}, {"系统信息", "系统优化", "首次进桌面", "部署设置", "OEM"}
                );
            }
            else
            {
                picked = pickActions(report.preparePlan, {"sysprep.cleanTemp."}, {"封装前清理"});
            }

            if (picked.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = "没有要做的动作（配置未开启）";
                notify(stage);
                continue;
            }

            const prepare::ExecResult executed = prepare::executeActions(picked);
            appendJournal(journal, executed.journal);
            report.prepareResult.applied += executed.applied;
            report.prepareResult.failed += executed.failed;
            for (const std::string& line : executed.log)
            {
                stage.lines.push_back(line);
            }
            for (const std::string& warning : executed.warnings)
            {
                report.warnings.push_back(warning);
            }

            if (executed.failed > 0 || !executed.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = std::to_string(executed.failed) + " 条动作失败";
                if (!executed.error.empty())
                {
                    stage.detail += "：" + executed.error;
                }
                failed = true;
            }
            else
            {
                stage.state = StageState::Ok;
                stage.detail = "执行 " + std::to_string(executed.applied) + " 条动作";
            }

            // 工序 2 的读回：删完之后再枚举一遍，确认第三方驱动包真的少了。
            // SC 在同一位置打的是 RemoveDriver.ID / RemoveDriver.Count，我们是删除前后各数一次。
            if (exec == Exec::Drivers && !options.hasInjectedDevices2)
            {
                const drvinv::Inventory after = drvinv::inventory();
                stage.lines.push_back(
                    "读回：本机第三方驱动包 " + std::to_string(after.packages.size()) + " 个、设备 " +
                    std::to_string(after.presentDevices) + " 个"
                );
                if (after.packages.empty() && stage.state == StageState::Ok)
                {
                    stage.detail += "；读回确认已无第三方驱动包";
                }
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::Unattend)
        {
            // 先写临时份（这一份交给 /unattend:），再复制到 Panther —— 与 SC 的落盘顺序一致。
            std::string error;
            if (!writeTextFile(report.unattendPath, generated.xml, error))
            {
                stage.state = StageState::Failed;
                stage.detail = error;
                failed = true;
                notify(stage);
                continue;
            }
            stage.lines.push_back("写入 " + report.unattendPath);

            if (report.pantherPath != report.unattendPath &&
                !writeTextFile(report.pantherPath, generated.xml, error))
            {
                // Panther 那份是 oobeSystem 段的兜底，写不进去要记下来，但不算硬失败：
                // /unattend: 指向的临时份仍然是有效的。
                report.warnings.push_back("写入 " + report.pantherPath + " 失败：" + error);
            }
            else if (report.pantherPath != report.unattendPath)
            {
                stage.lines.push_back("复制 " + report.pantherPath);
            }

            stage.state = StageState::Ok;
            stage.detail = "已交付 " + report.unattendPath;
            notify(stage);
            continue;
        }

        if (exec == Exec::Sysprep)
        {
            // 关机/重启就发生在这条命令里，之后什么都不会再执行。
            // 所以日志与回滚记录必须在调 sysprep 之前落盘。
            if (!options.journalPath.empty() && !journal.entries.empty())
            {
                if (!writeTextFile(options.journalPath, prepare::journalToJson(journal), journalError))
                {
                    report.warnings.push_back("回滚日志写入失败：" + journalError);
                }
                else
                {
                    report.journalPath = options.journalPath;
                    stage.lines.push_back("回滚日志：" + options.journalPath);
                }
            }

            // 调 sysprep 之前先把「到这一步为止」的进度写盘。
            // 成功会立刻关机，进程可能没机会返回 —— 这份文件就是那一刻的唯一证据。
            if (!options.reportPath.empty())
            {
                std::string preError;
                if (!writeTextFile(options.reportPath, toJson(report), preError))
                {
                    report.warnings.push_back("调用 sysprep 前写结果文件失败：" + preError);
                }
            }

            sysprep::Options sp;
            sp.unattendPath = report.unattendPath;
            sp.afterAction = defaultAfterAction(options);
            sp.oobe = options.oobe;
            sp.generalize = options.cfg.sysprep.generateNewSid;

            // 自己拼 Report，不调 sysprep::plan()：那个函数会再采集一次体检，
            // 而这里的阻塞项已经在 plan() 阶段判定并放行过了。
            // ok=true 是必须的：sysprep::run 开头的「计划不成立就拒绝」闸门读的就是它。
            sysprep::Report sprep;
            sprep.ok = true;
            sprep.program = sysprep::sysprepPath();
            sprep.programExists =
                !sprep.program.empty() && win7::probeFileNative(toWide(sprep.program)).exists;
            sprep.commandLine = report.commandLine;
            report.sysprep = sysprep::run(sprep, sp, options.force, options.sysprepProgram);

            if (report.sysprep.ok)
            {
                stage.state = StageState::Ok;
                stage.detail = "退出码 0 且已生成 " + report.sysprep.successTag + "（耗时 " +
                    std::to_string(report.sysprep.elapsedMs / 1000) + " 秒）";
            }
            else
            {
                stage.state = StageState::Failed;
                stage.detail = report.sysprep.error.empty()
                    ? (report.sysprep.notes.empty() ? "sysprep 未成功" : report.sysprep.notes.front())
                    : report.sysprep.error;
                failed = true;
            }
            for (const std::string& note : report.sysprep.notes)
            {
                stage.lines.push_back(note);
            }
            for (const std::string& line : report.sysprep.setuperrTail)
            {
                stage.lines.push_back("setuperr: " + line);
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::DeployFiles)
        {
            // 工序 12：把部署组件铺到目标机。
            // SC 这一步在工序 8 之后（sysprep 用 /quit，返回后还能写盘），我们也放在这里：
            // 应急答文件里的钩子已在工序 4 写好，这里铺的正是钩子要调的文件。
            if (!options.cfg.deploy.installRuntime)
            {
                stage.state = StageState::Skipped;
                stage.detail = "配置关闭了「铺设部署组件」（deploy.installRuntime=false）";
                notify(stage);
                continue;
            }

            runtime::InstallOptions installOptions;
            installOptions.verify = !options.skipRuntimeVerify;
            if (options.hasInjectedDrives)
            {
                installOptions.drives = options.injectedDrives;
                installOptions.drivesInjected = true;
            }

            const runtime::InstallResult installed = runtime::install(options.cfg, installOptions);
            report.runtime = installed;
            if (!installed.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = installed.error;
                failed = true;
                notify(stage);
                continue;
            }

            stage.state = StageState::Ok;
            stage.detail = "已铺 " + std::to_string(installed.files.size()) + " 个文件 / " +
                std::to_string(installed.totalBytes / 1024ULL) + " KB 到 " + installed.targetDir;
            stage.lines.push_back("osptd: " + installed.osptdPath);
            stage.lines.push_back("运行计划: " + installed.planDir);
            stage.lines.push_back("启动器: " + installed.launcherPath);
            if (installed.verified)
            {
                stage.lines.push_back("拉起校验通过（osptd --version）：");
                std::size_t begin = 0;
                while (begin < installed.verifyOutput.size())
                {
                    const std::size_t end = installed.verifyOutput.find('\n', begin);
                    if (end == std::string::npos)
                    {
                        break;
                    }
                    stage.lines.push_back("  " + installed.verifyOutput.substr(begin, end - begin));
                    begin = end + 1;
                }
            }
            for (const std::string& warning : installed.warnings)
            {
                report.warnings.push_back(warning);
            }
            notify(stage);
            continue;
        }

        // 兜底：没挂执行器的步不许悄悄算通过
        stage.state = StageState::Skipped;
        stage.detail = "本版本没有等价实现";
        notify(stage);
    }

    report.ok = !failed && report.sysprep.ok;
    // 失败原因必须落在 report.error 上：界面只用这一句告诉用户卡在哪，
    // 空着就变成「封装失败」四个字，等于什么都没说。
    if (!report.ok && report.error.empty())
    {
        for (const Stage& stage : report.stages)
        {
            if (stage.state == StageState::Failed && !stage.detail.empty())
            {
                report.error =
                    "工序 " + std::to_string(stage.index) + "「" + stage.title + "」：" + stage.detail;
                break;
            }
        }
    }
    if (!report.ok && report.error.empty() && !report.sysprep.error.empty())
    {
        report.error = report.sysprep.error;
    }

    if (!options.journalPath.empty() && !journal.entries.empty())
    {
        if (!writeTextFile(options.journalPath, prepare::journalToJson(journal), journalError))
        {
            report.warnings.push_back("回滚日志写入失败：" + journalError);
        }
        else
        {
            report.journalPath = options.journalPath;
        }
    }
    return report;
}

// ---------------------------------------------------------------- 输出

std::string toJson(const Report& report)
{
    json root;
    root["ok"] = report.ok;
    root["blocked"] = report.blocked;
    root["dryRun"] = report.dryRun;
    root["error"] = report.error;
    root["unattendPath"] = report.unattendPath;
    root["pantherPath"] = report.pantherPath;
    root["commandLine"] = report.commandLine;
    root["journalPath"] = report.journalPath;

    json stages = json::array();
    for (const Stage& stage : report.stages)
    {
        json item;
        item["index"] = stage.index;
        item["id"] = stage.id;
        item["title"] = stage.title;
        item["scWord"] = stage.scWord;
        item["state"] = stageStateId(stage.state);
        item["detail"] = stage.detail;
        item["lines"] = stage.lines;
        stages.push_back(std::move(item));
    }
    root["stages"] = std::move(stages);
    root["blockers"] = report.blockers;
    root["warnings"] = report.warnings;

    root["prepareApplied"] = report.prepareResult.applied;
    root["prepareFailed"] = report.prepareResult.failed;

    json rt;
    rt["ok"] = report.runtime.ok;
    rt["attempted"] = !report.runtime.targetDir.empty();
    rt["error"] = report.runtime.error;
    rt["targetDir"] = report.runtime.targetDir;
    rt["osptdPath"] = report.runtime.osptdPath;
    rt["planDir"] = report.runtime.planDir;
    rt["launcherPath"] = report.runtime.launcherPath;
    rt["verified"] = report.runtime.verified;
    rt["verifyOutput"] = report.runtime.verifyOutput;
    rt["totalBytes"] = report.runtime.totalBytes;
    json files = json::array();
    for (const runtime::InstalledFile& file : report.runtime.files)
    {
        json item;
        item["path"] = file.path;
        item["size"] = file.size;
        files.push_back(std::move(item));
    }
    rt["files"] = std::move(files);
    root["runtime"] = std::move(rt);

    const auto driverJson = [](const drvpack::Plan& plan, const drvpack::Result& result) {
        json out;
        out["planned"] = plan.ok;
        out["set"] = drvpack::setId(plan.set);
        out["os"] = plan.os.name;
        out["srsChoice"] = plan.srsChoice;
        out["srsUnsupported"] = plan.srsUnsupported;
        out["error"] = plan.error;
        out["packRoot"] = plan.packRoot;
        out["sysDrive"] = plan.sysDrive;
        out["driversDir"] = plan.driversDir;
        out["controlSets"] = plan.controlSets;
        out["packageCount"] = plan.packageCount;
        out["sysFileCount"] = plan.sysFileCount;
        out["serviceCount"] = plan.serviceCount;
        out["cddCount"] = plan.cddCount;
        out["infPackageCount"] = plan.infPackageCount;
        out["useSrs64"] = plan.useSrs64;
        out["srs64FileCount"] = plan.srs64FileCount;
        out["srs64CddKeys"] = plan.srs64CddKeys;
        out["applied"] = result.ok;
        out["copied"] = result.copied;
        out["unchanged"] = result.unchanged;
        out["servicesWritten"] = result.servicesWritten;
        out["cddWritten"] = result.cddWritten;
        out["packagesAdded"] = result.packagesAdded;
        out["packagesFailed"] = result.packagesFailed;
        out["verify"] = result.verifySummary;
        out["applyError"] = result.error;
        return out;
    };

    root["srsDrivers"] = driverJson(report.srsPlan, report.srsResult);
    root["driverPack"] = driverJson(report.driverPlan, report.driverResult);

    json sp;
    sp["attempted"] = report.sysprep.attempted;
    sp["ok"] = report.sysprep.ok;
    sp["exitCode"] = report.sysprep.exitCode;
    sp["successTag"] = report.sysprep.successTag;
    sp["successTagExists"] = report.sysprep.successTagExists;
    sp["setuperrLog"] = report.sysprep.setuperrLog;
    sp["setuperrTail"] = report.sysprep.setuperrTail;
    sp["notes"] = report.sysprep.notes;
    root["sysprep"] = std::move(sp);

    return root.dump(2) + "\n";
}

std::string textReport(const Report& report)
{
    std::string out;
    out += report.dryRun ? "封装流程预览（一条命令都没执行）\n\n" : "封装流程执行结果\n\n";

    out += "应答文件   : " + report.unattendPath + "\n";
    if (!report.pantherPath.empty() && report.pantherPath != report.unattendPath)
    {
        out += "Panther 副本: " + report.pantherPath + "\n";
    }
    out += "命令行     : " + report.commandLine + "\n\n";

    for (const Stage& stage : report.stages)
    {
        out += "  " + std::to_string(stage.index) + ". [" + stageStateText(stage.state) + "] " + stage.title;
        if (!stage.detail.empty())
        {
            out += "  —— " + stage.detail;
        }
        out += "\n";
        for (const std::string& line : stage.lines)
        {
            out += "        " + line + "\n";
        }
    }

    // 驱动（工序 10 与 11）
    const auto driverText =
        [&out](const char* title, const drvpack::Plan& plan, const drvpack::Result& result) {
            if (!plan.ok)
            {
                return;
            }
            out += std::string("\n") + title + "\n";
            out += "  来源      : " + plan.packRoot + "（" + std::string(drvpack::setId(plan.set)) +
                "，目标 " + plan.os.name + " " + std::string(drvpack::archId(plan.arch)) + "）\n";
            if (plan.srsUnsupported)
            {
                out += "  结论      : No Support —— 目标 OS/架构没有对应的包\n";
                return;
            }
            if (!plan.srsChoice.empty())
            {
                out += "  选包      : " + plan.srsChoice + "/\n";
            }
            if (plan.useSrs64)
            {
                out += "  铺设      : " + std::to_string(plan.srs64FileCount) + " 个文件 / " +
                    std::to_string(plan.srs64Bytes / 1024ULL) + " KB → " + plan.systemRoot + "\n";
            }
            else
            {
                out += "  规模      : " + std::to_string(plan.packageCount) + " 个包 / " +
                    std::to_string(plan.sysFileCount) + " 个 .sys / " + std::to_string(plan.serviceCount) +
                    " 个服务 / " + std::to_string(plan.cddCount) + " 条 CDD\n";
                out += "  落点      : " + plan.driversDir + "\n";
            }
            if (result.ok)
            {
                out += "  执行      : 写文件 " + std::to_string(result.copied) + " 个、服务键 " +
                    std::to_string(result.servicesWritten) + " 条、CDD 键 " +
                    std::to_string(result.cddWritten) + " 条、INF 包 " +
                    std::to_string(result.packagesAdded) + " 个\n";
                out += "  读回校验  : " + result.verifySummary + "\n";
            }
            else if (!result.error.empty())
            {
                out += "  执行失败  : " + result.error + "\n";
            }
        };
    driverText("磁盘控制器扩展驱动（工序 10）", report.srsPlan, report.srsResult);
    driverText("系统驱动（工序 11）", report.driverPlan, report.driverResult);

    // 部署组件
    if (report.runtime.ok)
    {
        out += "\n部署组件\n";
        out += "  目录      : " + report.runtime.targetDir + "\n";
        out += "  文件      : " + std::to_string(report.runtime.files.size()) + " 个 / " +
            std::to_string(report.runtime.totalBytes / 1024ULL) + " KB\n";
        out += "  拉起校验  : " + std::string(report.runtime.verified ? "通过" : "未做") + "\n";
    }

    if (!report.blockers.empty())
    {
        out += "\n阻塞项（" + std::to_string(report.blockers.size()) + " 项）：\n";
        for (const std::string& blocker : report.blockers)
        {
            out += "  · " + blocker + "\n";
        }
    }
    if (!report.warnings.empty())
    {
        out += "\n提示（" + std::to_string(report.warnings.size()) + " 项）：\n";
        for (const std::string& warning : report.warnings)
        {
            out += "  · " + warning + "\n";
        }
    }
    return out;
}

std::string toSummaryText(const Report& report)
{
    if (report.blocked)
    {
        std::string out = "存在 " + std::to_string(report.blockers.size()) + " 项阻塞，已拒绝封装：\n\n";
        for (const std::string& blocker : report.blockers)
        {
            out += "  · " + blocker + "\n";
        }
        out += "\n处理完阻塞项再点「开始封装」。";
        return out;
    }

    if (report.dryRun)
    {
        int willRun = 0;
        int skipped = 0;
        for (const Stage& stage : report.stages)
        {
            if (stage.state == StageState::Pending)
            {
                ++willRun;
            }
            else if (stage.state == StageState::Skipped)
            {
                ++skipped;
            }
        }
        return "将执行 " + std::to_string(willRun) + " 步，跳过 " + std::to_string(skipped) +
            " 步。\n\n命令行：\n  " + report.commandLine;
    }

    if (report.ok)
    {
        return "封装已完成，成功标记已生成：\n  " + report.sysprep.successTag + "\n\n系统即将关机。";
    }

    std::string out = "封装失败。\n\n";
    for (const Stage& stage : report.stages)
    {
        if (stage.state == StageState::Failed)
        {
            out += "失败在工序 " + std::to_string(stage.index) + "「" + stage.title + "」\n  " +
                stage.detail + "\n\n";
        }
    }
    if (!report.sysprep.setuperrLog.empty())
    {
        out += "错误日志：" + report.sysprep.setuperrLog + "\n";
        for (const std::string& line : report.sysprep.setuperrTail)
        {
            out += "  " + line + "\n";
        }
    }
    if (out.size() > 1500)
    {
        out.resize(1500);
        out += "…";
    }
    return out;
}

} // namespace osp::pipeline
