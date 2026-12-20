#include "core/pipeline.hpp"

#include "core/oem.hpp"

#include "core/deploy_install.hpp"
#include "core/drvpack.hpp"
#include "core/gates.hpp"
#include "core/stepprobe.hpp"
#include "core/sysinfo.hpp"
#include "core/sysprep_files.hpp"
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

// NT5 的 oeminfo.ini 只认 [Support Information] 的 Line1..N 纯文本，
// 没有 Win7 那套分字段的 SupportHours/SupportPhone。这里把已填的几项按顺序排成行，
// 一项一行，标签沿用 SC 在「系统属性」里显示的样子。
std::vector<std::string> oemSupportLines(const osp::config::OemSettings& oem)
{
    std::vector<std::string> lines;
    if (!oem.supportProvider.empty())
    {
        lines.push_back("技术支持：" + oem.supportProvider);
    }
    if (!oem.supportPhone.empty())
    {
        lines.push_back("服务电话：" + oem.supportPhone);
    }
    if (!oem.supportHours.empty())
    {
        lines.push_back("服务时间：" + oem.supportHours);
    }
    if (!oem.supportUrl.empty())
    {
        lines.push_back("网站：" + oem.supportUrl);
    }
    return lines;
}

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

// 每一步挂哪种执行器。
enum class Exec
{
    StorageStandard, // 工序 1：标准存储控制器兜底（CDD）
    Drivers,         // 工序 2：卸载第三方驱动包（prepare 的一个子集）+ 设备树核对
    AcpiStandard,    // 工序 3：ACPI 引导期兜底（CDD），NT5 另给 Sysprep.inf 两行
    Unattend,        // 工序 4：生成并落盘应答文件
    SysprepFiles,    // 工序 5：封装文件就位（组件核对 + 应答文件随映像 + NT5 Sysprep.inf）
    DllCache,        // 工序 6：清 dllcache（存在才清），否则报组件存储的账
    Settings,        // 工序 7：系统信息 / 优化 / 首次进桌面 / 部署设置 / OEM
    Sysprep,         // 工序 8：真执行 sysprep.exe
    HalAudit,        // 工序 9：封装后核对 HAL 与设备树（不删任何键）
    SrsDrivers,      // 工序 10：厂商 SRS（srs/ 除 MS，或 srs64/），ScSRS.exe -winxpx86/-win7x64
    MsDrivers,       // 工序 11：MS SRS（srs/MS，ScSRS.exe -ms）+ 标准 INF 包（vmd/）
    DeployFiles,     // 工序 12：把部署组件（osptd + 运行计划）铺到目标机
    Junk,            // 工序 13：清理临时文件与封装前清理
    Missing,         // 本版本没有等价实现
};

Exec execOf(const std::string& id)
{
    if (id == "changeHdc")
    {
        return Exec::StorageStandard;
    }
    if (id == "changeStandardPc")
    {
        return Exec::AcpiStandard;
    }
    if (id == "decodeSysprep")
    {
        return Exec::SysprepFiles;
    }
    if (id == "clearDllCache")
    {
        return Exec::DllCache;
    }
    if (id == "setHal")
    {
        return Exec::HalAudit;
    }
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
        return Exec::MsDrivers;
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

// 工序 1/3 的预览：只算「要建几条、已就位几条、冲突几条」，不写注册表。
// 真正的写入在 run() 里，这里只让界面与 dry-run 说得出人话。
std::string describeCddPlan(const gates::CddStore& store, const std::vector<gates::CddEntry>& wanted)
{
    const gates::CddPlan plan = gates::planCdd(wanted, store.existing);
    std::string out = "需新建 " + std::to_string(plan.add.size()) + " 条、已就位 " +
        std::to_string(plan.alreadyOk.size()) + " 条";
    if (!plan.conflicts.empty())
    {
        out += "、冲突 " + std::to_string(plan.conflicts.size()) + " 条（已存在但服务不同，不覆盖）";
    }
    return out;
}

// 工序 5 的预览：封装文件目录在哪、组件齐不齐。只读文件系统，不落任何东西。
struct SysprepFilesPreview
{
    bool ok = true;
    std::string dir;
    std::string detail;
};

SysprepFilesPreview previewSysprepFiles(const std::string& root)
{
    SysprepFilesPreview preview;
    if (root.empty())
    {
        preview.ok = false;
        preview.detail = "推不出系统目录，封装文件无处可放";
        return preview;
    }
    preview.dir = joinPath(root, "System32\\sysprep");
    const win7::OsVersion version = win7::osVersion();
    const bool nt5 = version.queriedFromNt && version.major == 5;
    std::string missing;
    for (const std::string& name : sysprep_files::requiredComponents(nt5))
    {
        const std::string path = joinPath(preview.dir, name);
        const win7::NativeFileInfo info = win7::probeFileNative(toWide(path));
        if (!info.exists)
        {
            missing += (missing.empty() ? "" : "、") + name;
        }
    }
    if (!missing.empty())
    {
        preview.ok = false;
        preview.detail = "组件缺 " + missing + "（" + preview.dir + "）";
        return preview;
    }
    preview.detail = "封装文件将落到 " + preview.dir + "（应答文件随映像一份" +
        (nt5 ? std::string("，NT5 另写 Sysprep.inf") : std::string()) + "）";
    return preview;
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

    // ---- 厂商图片（SC 的 Lab_OemLogo）：先把「会铺到哪」算出来，再拿这个落点生成应答文件。
    // 不这么做的话 <Logo> 会写着用户本机的原始路径 —— 那条路径在目标机上不存在，等于没设。
    const win7::OsVersion targetOs = win7::osVersion();
    const std::string logoRoot =
        options.equivalentSystemRoot.empty() ? std::string() : options.equivalentSystemRoot;
    const oem::LogoPlan logoPlan = oem::planLogo(logoRoot, targetOs);
    config::Config unattendCfg = options.cfg;
    if (!unattendCfg.oem.logo.empty())
    {
        if (logoPlan.applicable)
        {
            unattendCfg.oem.logo =
                logoPlan.registryValue.empty() ? logoPlan.imagePath : logoPlan.registryValue;
            report.warnings.push_back(
                "厂商图片会铺到 " + logoPlan.imagePath +
                (logoPlan.registryValue.empty() ? "（NT5：另写 oeminfo.ini）"
                                                : "（并写 OEMInformation\\Logo）")
            );
        }
        else
        {
            // 目标系统不显示这块图：应答文件里也不写，免得指一个不存在的文件。
            unattendCfg.oem.logo.clear();
            report.warnings.push_back("厂商图片不会生效：" + logoPlan.reason);
        }
    }

    // ---- 应答文件：先算文本。生成失败就是硬阻塞。
    const unattend::GenResult generated = unattend::generate(unattendCfg);
    report.unattendText = generated.xml;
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
    sp.createNewSid = options.cfg.sysprep.generateNewSid;
    sp.unattendPath = report.unattendPath;
    sp.afterAction = defaultAfterAction(options);
    sp.oobe = options.oobe;
    sp.generalize = options.cfg.sysprep.generateNewSid;

    const std::string program = sysprep::sysprepPath();
    report.commandLine = sysprep::buildCommandLine(sp, program);
    report.afterAction = defaultAfterAction(options);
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
        case Exec::StorageStandard: {
            // 工序 1：SC 改 IDE 模式的目的 = 映像换台机器还能起来。
            // 现代等价物是给临界设备库补标准控制器的兜底条目（只增不覆盖）。
            const stepprobe::StorageProbe probe = stepprobe::storage();
            stage.lines = probe.evidence;
            stage.state = StageState::Pending;
            stage.detail = probe.verdict + "；" +
                describeCddPlan(
                               options.cddStore != nullptr ? *options.cddStore : gates::systemCddStore(),
                               gates::standardStorageEntries()
                );
            break;
        }
        case Exec::AcpiStandard: {
            // 工序 3：SC 换 Standard PC HAL；NT6 的 HAL 由 ACPI 提供，能等价的是
            // 「ACPI 一定在引导期加载」。
            const stepprobe::HalProbe probe = stepprobe::hal();
            stage.lines = probe.evidence;
            stage.state = StageState::Pending;
            stage.detail = probe.verdict + "；" +
                describeCddPlan(
                               options.cddStore != nullptr ? *options.cddStore : gates::systemCddStore(),
                               gates::acpiEntries()
                );
            break;
        }
        case Exec::SysprepFiles: {
            const SysprepFilesPreview preview = previewSysprepFiles(
                options.equivalentSystemRoot.empty() ? systemRoot() : options.equivalentSystemRoot
            );
            stage.state = preview.ok ? StageState::Pending : StageState::Failed;
            stage.detail = preview.detail;
            break;
        }
        case Exec::DllCache: {
            // 工序 6：目录存在才清（而且要 --allow-risky-steps），不存在就报组件存储的账。
            const stepprobe::DllCacheProbe probe = stepprobe::dllCache();
            stage.lines.push_back(
                "dllcache 路径：" + probe.path + (probe.exists ? "（存在）" : "（不存在）")
            );
            stage.lines.push_back(
                "文件数 " + std::to_string(probe.fileCount) + " / 字节 " + std::to_string(probe.bytes) +
                "；WinSxS " + (probe.winSxS ? "存在（Vista 起由它接管）" : "不存在")
            );
            if (probe.exists && !options.allowRiskySteps)
            {
                stage.state = StageState::Skipped;
                stage.detail = "dllcache 存在（" + std::to_string(probe.fileCount) +
                    " 个文件），但没开 --allow-risky-steps，本步只取证不清";
            }
            else
            {
                stage.state = StageState::Pending;
                stage.detail = probe.verdict;
            }
            break;
        }
        case Exec::HalAudit: {
            // 工序 9：不删键。封装后核对 HAL 与设备树。
            const stepprobe::HalProbe probe = stepprobe::hal();
            stage.lines = probe.evidence;
            stage.state = StageState::Pending;
            stage.detail = "封装后核对 HAL 与设备树（Enum\\*_HAL 一个键都不删）：" + probe.verdict;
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
        case Exec::SrsDrivers: {
            // 工序 10：厂商 SRS。选包规则：x64 有 srs64/ 就用它，否则 srs/ 里除 MS 以外的厂商目录。
            if (options.cfg.sysprep.driverPackPath.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail =
                    "没有配置驱动包（sysprep.driverPackPath 为空）。本工具不内置驱动，"
                    "要跑这一步请指向 OpenSysprepDriver 的克隆目录：ospt --pack --driver-pack <目录>";
                break;
            }
            report.srsPlan = drvpack::plan(
                options.cfg.sysprep.driverPackPath,
                std::string(),
                {},
                drvpack::TargetArch::Auto,
                drvpack::Set::VendorSrs
            );
            if (!report.srsPlan.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = "驱动包不可用：" + report.srsPlan.error;
                break;
            }
            for (const std::string& warning : report.srsPlan.warnings)
            {
                report.warnings.push_back("驱动包（厂商 SRS）：" + warning);
            }
            if (report.srsPlan.srsUnsupported)
            {
                stage.state = StageState::Skipped;
                stage.detail = "No Support：目标 " + std::string(drvpack::archId(report.srsPlan.arch)) +
                    " / " + report.srsPlan.os.name + " 没有对应的驱动包，本步不做";
                break;
            }
            stage.state = StageState::Pending;
            stage.detail = describeDriverPlan(report.srsPlan);
            break;
        }
        case Exec::MsDrivers: {
            // 工序 11：MS SRS（srs/MS）+ 标准 INF 包（vmd/）。两块各自可缺，缺了不算失败。
            if (options.cfg.sysprep.driverPackPath.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = "没有配置驱动包（sysprep.driverPackPath 为空），本步不做";
                break;
            }
            report.msSrsPlan = drvpack::plan(
                options.cfg.sysprep.driverPackPath,
                std::string(),
                {},
                drvpack::TargetArch::Auto,
                drvpack::Set::MsSrs
            );
            report.driverPlan = drvpack::plan(
                options.cfg.sysprep.driverPackPath,
                std::string(),
                {},
                drvpack::TargetArch::Auto,
                drvpack::Set::SystemDrivers
            );

            std::string detail;
            if (report.msSrsPlan.ok && !report.msSrsPlan.msUnsupported && !report.msSrsPlan.srsUnsupported)
            {
                detail = "MS SRS：" + describeDriverPlan(report.msSrsPlan);
            }
            else
            {
                detail = "MS SRS 跳过（" +
                    (report.msSrsPlan.warnings.empty() ? std::string("没有可用的包")
                                                       : report.msSrsPlan.warnings.front()) +
                    "）";
            }
            if (report.driverPlan.ok)
            {
                for (const std::string& warning : report.driverPlan.warnings)
                {
                    report.warnings.push_back("驱动包（INF）：" + warning);
                }
                detail += "；标准 INF 包：" + describeDriverPlan(report.driverPlan);
            }
            else
            {
                detail += "；标准 INF 包：无（" + report.driverPlan.error + "）";
            }
            stage.state = StageState::Pending;
            stage.detail = detail;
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

// SC 的真实执行顺序（不是工序表 1..13 的编号顺序）。
// 依据：解包后的 Scpt 里 `[Sysprep.*]` 各节日志的唯一引用点，落在同一个函数体内
// （0x8b3c10 起），按地址顺序是：
//   ChangeHdc → ChangeStandardPC → WriteUnattend → Decodesysprep → ClearDllcache
//   → Systemsettings → Run（sysprep.exe） → RemoveDriver → LoadsrsDrivers(-winxpx86)
//   → LoadmsDrivers(-ms) → Shal → AddDeployfiles → ClearJunkfiles
// 也就是说：**工序 2 在 sysprep 之后**，10/11 也在之后，而 9 排在 10/11 之后。
// 工序表仍按 1..13 显示（与 SC 的进度文案同序），执行走这一份。
std::vector<std::string> executionOrder()
{
    return {
        "changeHdc",        // 1
        "changeStandardPc", // 3
        "writeUnattend",    // 4
        "decodeSysprep",    // 5
        "clearDllCache",    // 6
        "systemSettings",   // 7
        "runSysprep",       // 8
        "removeDrivers",    // 2 —— SC 放在 sysprep 之后
        "loadSrsDrivers",   // 10 —— 厂商 SRS（ScSRS.exe -winxpx86 / -win7x64）
        "loadMsDrivers",    // 11 —— MS SRS（ScSRS.exe -ms）
        "setHal",           // 9 —— 排在 10/11 之后
        "addDeployFiles",   // 12
        "clearJunkFiles",   // 13
    };
}

Report run(const Options& options, const ProgressFn& onStage)
{
    Report report = plan(options);
    report.dryRun = false;

    // plan() 已经算好的东西直接沿用：体检、设置计划、应答文件文本、命令行。
    if (report.blocked)
    {
        return report;
    }

    // 厂商图片先落盘，再生成应答文件 —— 顺序反过来的话 <Logo> 会指向一个还没写进去的路径。
    // 落点由 oem::planLogo() 按目标系统版本算（与 plan() 里预览的是同一个函数）。
    config::Config effective = options.cfg;
    {
        oem::LogoDeployOptions logoOptions;
        logoOptions.sourcePath = options.cfg.oem.logo;
        logoOptions.systemRoot = options.equivalentSystemRoot;
        logoOptions.os = win7::osVersion();
        logoOptions.manufacturer = options.cfg.oem.manufacturer;
        logoOptions.model = options.cfg.oem.model;
        logoOptions.applyRegistry = true;
        logoOptions.linkInfo = options.cfg.oem.menuName;
        logoOptions.linkTip = options.cfg.oem.menuTip;
        for (const std::string& line : oemSupportLines(options.cfg.oem))
        {
            logoOptions.supportLines.push_back(line);
        }
        report.logoDeploy = oem::deployLogo(logoOptions);
        for (const std::string& line : report.logoDeploy.log)
        {
            report.warnings.push_back("厂商图片：" + line);
        }
        for (const std::string& warning : report.logoDeploy.warnings)
        {
            report.warnings.push_back("厂商图片：" + warning);
        }
        if (report.logoDeploy.ok && !report.logoDeploy.deployedPath.empty())
        {
            effective.oem.logo = report.logoDeploy.registryValue.empty() ? report.logoDeploy.deployedPath
                                                                         : report.logoDeploy.registryValue;
        }
        else
        {
            // 没铺成（或目标系统不显示）就别在应答文件里留一个指向空处的 <Logo>。
            effective.oem.logo.clear();
        }
    }

    const unattend::GenResult generated = unattend::generate(effective);
    report.unattendText = generated.xml;
    if (!generated.ok)
    {
        report.error = "应答文件生成失败：" + generated.error;
        return report;
    }

    prepare::Journal journal;
    std::string journalError;
    bool failed = false;

    // 工序 1/3/5/6/9 的根目录。单测指到临时目录，产品里就是本机 System32 所在的根。
    const std::string stageRoot =
        options.equivalentSystemRoot.empty() ? systemRoot() : options.equivalentSystemRoot;

    const auto notify = [&onStage](const Stage& stage) {
        if (onStage)
        {
            onStage(stage);
        }
    };

    for (const std::string& stageId : executionOrder())
    {
        Stage* found = nullptr;
        for (Stage& candidate : report.stages)
        {
            if (candidate.id == stageId)
            {
                found = &candidate;
                break;
            }
        }
        if (found == nullptr)
        {
            continue; // 工序表里没有这个 id，属于配置错误，plan() 已经报过
        }
        Stage& stage = *found;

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

        if (exec == Exec::StorageStandard || exec == Exec::AcpiStandard)
        {
            // 工序 1 / 3 的正体。两条都只增不覆盖，写完读回。
            const bool storage = exec == Exec::StorageStandard;
            const gates::CddStore store =
                options.cddStore != nullptr ? *options.cddStore : gates::systemCddStore();
            const gates::Result outcome = storage ? gates::applyStorageStandard(stageRoot, store)
                                                  : gates::applyAcpiStandard(systemRoot(), store);
            if (storage)
            {
                report.storageFix = outcome;
            }
            else
            {
                report.acpiFix = outcome;
            }
            stage.lines = outcome.log;
            for (const std::string& warning : outcome.warnings)
            {
                report.warnings.push_back(warning);
            }
            stage.state = outcome.ok ? StageState::Ok : StageState::Failed;
            stage.detail = outcome.verdict;
            if (!outcome.ok)
            {
                failed = true;
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::SysprepFiles)
        {
            // 工序 5：组件核对 + 应答文件随映像一份 + NT5 的 Sysprep.inf。
            sysprep_files::Options files;
            files.systemRoot = stageRoot;
            files.unattendXml = generated.xml;
            const win7::OsVersion version = win7::osVersion();
            files.nt5 = version.queriedFromNt && version.major == 5;
            if (files.nt5)
            {
                files.infHalLines = gates::sysprepInfHalLines();
                const config::Config& cfg = options.cfg;
                files.inf.fullName = cfg.systemInfo.registeredName;
                files.inf.orgName = cfg.systemInfo.registeredOrg;
                files.inf.productKey = cfg.systemInfo.serialNumber;
                std::string computerName;
                std::string nameError;
                if (unattend::resolveComputerName(cfg.systemInfo, computerName, nameError))
                {
                    files.inf.computerName = computerName;
                }
                files.inf.workgroup = cfg.sysprep.workgroup.empty() ? "WORKGROUP" : cfg.sysprep.workgroup;
                files.inf.domain = cfg.sysprep.domain;
                files.inf.domainUser = cfg.sysprep.domainUser;
                files.inf.domainPassword = cfg.sysprep.domainPassword;
                files.inf.autoLogon = cfg.sysprep.autoLogon;
                files.inf.adminPassword = cfg.sysprep.autoLogonPassword;
                files.inf.autoLogonCount = cfg.sysprep.autoLogonCount > 0 ? cfg.sysprep.autoLogonCount : 1;
                files.inf.timeZone =
                    cfg.systemInfo.timeZone.empty() ? sysinfo::localTimeZoneId() : cfg.systemInfo.timeZone;
            }
            // 服务器授权模式：[LicenseFilePrintData] 只对服务器系统的 sysprep 有意义
            // （SC 用 ProductName 里有没有 2003/Server 来判断）。
            files.license.applicable = sysprep_files::isServerProductName(version.productName);
            files.license.perServer = options.cfg.sysprep.perServerLicensing;
            files.license.maxConnections = options.cfg.sysprep.maxConnections;

            const sysprep_files::Result staged = sysprep_files::stage(files);
            report.sysprepFiles = staged;
            stage.lines = staged.log;
            stage.state = staged.ok ? StageState::Ok : StageState::Failed;
            stage.detail = staged.verdict;
            if (!staged.ok)
            {
                failed = true;
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::DllCache)
        {
            // 工序 6：目录真存在（XP/2003）且开了 --allow-risky-steps 才真清；
            // 不存在时给出组件存储的账，不假装「清过了」。
            const gates::DllCacheOutcome outcome = gates::clearDllCache(stageRoot, options.allowRiskySteps);
            report.dllCache = outcome;
            stage.lines = outcome.log;
            for (const std::string& warning : outcome.warnings)
            {
                report.warnings.push_back(warning);
            }
            stage.state = outcome.ok ? StageState::Ok : StageState::Failed;
            stage.detail = outcome.verdict;
            if (!outcome.ok)
            {
                failed = true;
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::HalAudit)
        {
            // 工序 9：封装之后核对 HAL 与设备树。一个注册表键都不删。
            const gates::HalAudit audit = gates::auditHal(stageRoot);
            report.halAudit = audit;
            stage.lines = audit.log;
            for (const std::string& sample : audit.problemSample)
            {
                stage.lines.push_back("问题设备：" + sample);
            }
            for (const std::string& warning : audit.warnings)
            {
                report.warnings.push_back(warning);
            }
            stage.state = audit.ok ? StageState::Ok : StageState::Failed;
            stage.detail = audit.verdict;
            if (!audit.ok)
            {
                failed = true;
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

        if (exec == Exec::SrsDrivers)
        {
            // 工序 10：厂商 SRS。SC 这一步调 ScSRS.exe 带 -winxpx86 / -win7x64 那一套。
            if (options.cfg.sysprep.driverPackPath.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = "没有配置驱动包（sysprep.driverPackPath 为空），本步不做";
                notify(stage);
                continue;
            }
            if (!report.srsPlan.ok)
            {
                report.srsPlan = drvpack::plan(
                    options.cfg.sysprep.driverPackPath,
                    std::string(),
                    {},
                    drvpack::TargetArch::Auto,
                    drvpack::Set::VendorSrs
                );
            }
            if (!report.srsPlan.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = "驱动包不可用：" + report.srsPlan.error;
                failed = true;
                notify(stage);
                continue;
            }
            if (report.srsPlan.srsUnsupported)
            {
                stage.state = StageState::Skipped;
                stage.detail = "No Support：目标 " + std::string(drvpack::archId(report.srsPlan.arch)) +
                    " / " + report.srsPlan.os.name + " 没有对应的驱动包，本步不做";
                notify(stage);
                continue;
            }

            report.srsResult = drvpack::apply(report.srsPlan);
            stage.lines = report.srsResult.log;
            for (const std::string& warning : report.srsResult.warnings)
            {
                report.warnings.push_back("驱动包（厂商 SRS）：" + warning);
            }
            if (!report.srsResult.ok)
            {
                stage.state = StageState::Failed;
                stage.detail = report.srsResult.error;
                failed = true;
            }
            else if (report.srsPlan.useSrs64)
            {
                stage.state = StageState::Ok;
                stage.detail = "铺设 srs64：" + std::to_string(report.srsResult.copied) + " 个文件（" +
                    std::to_string(report.srsResult.unchanged) + " 个已是最新）、CDD " +
                    std::to_string(report.srsResult.cddWritten) + " 条" +
                    (report.srsResult.packagesAdded > 0
                         ? "、" + std::to_string(report.srsResult.packagesAdded) + " 个 INF 包"
                         : std::string()) +
                    "；" + report.srsResult.verifySummary;
            }
            else
            {
                stage.state = StageState::Ok;
                stage.detail = "注入 " + std::to_string(report.srsResult.copied) + " 个 .sys（" +
                    std::to_string(report.srsResult.unchanged) + " 个已是最新）、" +
                    std::to_string(report.srsResult.servicesWritten) + " 条服务键、" +
                    std::to_string(report.srsResult.cddWritten) + " 条 CDD 键；" +
                    report.srsResult.verifySummary;
            }
            notify(stage);
            continue;
        }

        if (exec == Exec::MsDrivers)
        {
            // 工序 11：MS SRS（srs/MS）+ 标准 INF 包（vmd/）。
            // 依据：SC 在这一步调 ScSRS.exe 带 -ms，配置键就叫 LoadmsDrivers；
            // 工序 10 的开关是 LoadsrsDrivers、带 -winxpx86/-win7x64。
            if (options.cfg.sysprep.driverPackPath.empty())
            {
                stage.state = StageState::Skipped;
                stage.detail = "没有配置驱动包（sysprep.driverPackPath 为空），本步不做";
                notify(stage);
                continue;
            }

            std::string summary;
            bool anyFailed = false;
            bool anyApplied = false;

            // 11a：MS SRS。全是 i386，x64 目标上这一趟不装（不是失败）。
            report.msSrsPlan = drvpack::plan(
                options.cfg.sysprep.driverPackPath,
                std::string(),
                {},
                drvpack::TargetArch::Auto,
                drvpack::Set::MsSrs
            );
            if (!report.msSrsPlan.ok)
            {
                summary = "MS SRS 不可用：" + report.msSrsPlan.error;
                anyFailed = true;
            }
            else if (report.msSrsPlan.msUnsupported || report.msSrsPlan.srsUnsupported)
            {
                summary = "MS SRS 跳过（" +
                    (report.msSrsPlan.warnings.empty() ? std::string("没有可用的包")
                                                       : report.msSrsPlan.warnings.front()) +
                    "）";
                stage.lines.push_back("[MS SRS] " + summary);
            }
            else
            {
                report.msSrsResult = drvpack::apply(report.msSrsPlan);
                for (const std::string& line : report.msSrsResult.log)
                {
                    stage.lines.push_back("[MS SRS] " + line);
                }
                for (const std::string& warning : report.msSrsResult.warnings)
                {
                    report.warnings.push_back("驱动包（MS SRS）：" + warning);
                }
                if (!report.msSrsResult.ok)
                {
                    summary = "MS SRS 失败：" + report.msSrsResult.error;
                    anyFailed = true;
                }
                else
                {
                    anyApplied = true;
                    summary = "MS SRS：" + std::to_string(report.msSrsResult.copied) + " 个 .sys、" +
                        std::to_string(report.msSrsResult.servicesWritten) + " 条服务键、" +
                        std::to_string(report.msSrsResult.cddWritten) + " 条 CDD 键";
                }
            }

            // 11b：标准 INF 包（vmd/）。这一块是本工具额外加的：SC 那套在驱动总裁里，
            // 宪章 §7 不做，所以这里只装用户自己提供的标准 INF 包。
            report.driverPlan = drvpack::plan(
                options.cfg.sysprep.driverPackPath,
                std::string(),
                {},
                drvpack::TargetArch::Auto,
                drvpack::Set::SystemDrivers
            );
            if (!report.driverPlan.ok)
            {
                // 驱动包里没有 vmd/ 不是失败：这一块本来就是可选的。
                stage.lines.push_back("[INF] 没有可装的标准 INF 包（" + report.driverPlan.error + "）");
            }
            else
            {
                report.driverResult = drvpack::apply(report.driverPlan);
                for (const std::string& line : report.driverResult.log)
                {
                    stage.lines.push_back("[INF] " + line);
                }
                for (const std::string& warning : report.driverResult.warnings)
                {
                    report.warnings.push_back("驱动包（INF）：" + warning);
                }
                if (!report.driverResult.ok)
                {
                    summary += "；标准 INF 包失败：" + report.driverResult.error;
                    anyFailed = true;
                }
                else if (report.driverResult.packagesAdded > 0 || report.driverResult.packagesFailed > 0)
                {
                    anyApplied = true;
                    summary +=
                        "；标准 INF 包 " + std::to_string(report.driverResult.packagesAdded) + " 个装上";
                }
            }

            if (anyFailed)
            {
                stage.state = StageState::Failed;
                stage.detail = summary;
                failed = true;
            }
            else if (!anyApplied)
            {
                stage.state = StageState::Skipped;
                stage.detail = summary.empty() ? "没有可装的系统驱动" : summary;
            }
            else
            {
                stage.state = StageState::Ok;
                stage.detail = summary;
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

            // 工序 2 的判定层：删之前先给设备树拍一张照。
            // 只数「包少了几个」是不够的 —— pnputil 退出码 0 也可能让某台设备
            // 落到「没有可用驱动」的黄色感叹号状态，那台机器封出来就是坏的。
            int healthBefore = -1;
            if (exec == Exec::Drivers && !options.hasInjectedDevices2)
            {
                const drvinv::Inventory baseline = drvinv::inventory();
                if (baseline.ok)
                {
                    healthBefore = gates::countProblemDevices(baseline.devices, nullptr);
                    stage.lines.push_back(
                        "删除前：设备 " + std::to_string(baseline.presentDevices) + " 个、带问题码 " +
                        std::to_string(healthBefore) + " 个"
                    );
                }
                else
                {
                    stage.lines.push_back("删除前设备枚举失败（" + baseline.error + "），删后无法比对");
                }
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

                // 反方向的核对：包少了但设备树被弄花，照样算这步失败。
                if (healthBefore >= 0)
                {
                    std::vector<std::string> samples;
                    const int healthAfter = gates::countProblemDevices(after.devices, &samples);
                    stage.lines.push_back(
                        "删除后：带问题码设备 " + std::to_string(healthAfter) + " 个（前 " +
                        std::to_string(healthBefore) + " 个）"
                    );
                    for (const std::string& sample : samples)
                    {
                        stage.lines.push_back("  问题设备：" + sample);
                    }
                    if (healthAfter > healthBefore)
                    {
                        stage.state = StageState::Failed;
                        stage.detail += "；" + std::to_string(healthAfter - healthBefore) +
                            " 个设备被删成带问题码，目标机会是坏的";
                        failed = true;
                    }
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
            sp.createNewSid = options.cfg.sysprep.generateNewSid;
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
    root["afterAction"] = report.afterAction;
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
    // 执行顺序与工序表顺序不同（见 executionOrder 的说明）：落盘一份，便于核对。
    root["executionOrder"] = executionOrder();
    root["blockers"] = report.blockers;
    root["warnings"] = report.warnings;

    // 工序 1/3/5/6/9 的等价实现：每条都把结论与动作行落盘。
    const auto gatesJson = [](const gates::Result& result) {
        json out;
        out["ok"] = result.ok;
        out["changed"] = result.changed;
        out["verdict"] = result.verdict;
        out["log"] = result.log;
        out["warnings"] = result.warnings;
        return out;
    };
    root["storageFix"] = gatesJson(report.storageFix);
    root["acpiFix"] = gatesJson(report.acpiFix);

    json filesJson;
    filesJson["ok"] = report.sysprepFiles.ok;
    filesJson["dir"] = report.sysprepFiles.dir;
    filesJson["present"] = report.sysprepFiles.present;
    filesJson["missing"] = report.sysprepFiles.missing;
    filesJson["optionalMissing"] = report.sysprepFiles.optional;
    filesJson["written"] = report.sysprepFiles.written;
    filesJson["log"] = report.sysprepFiles.log;
    filesJson["verdict"] = report.sysprepFiles.verdict;
    root["sysprepFiles"] = std::move(filesJson);

    json dllcache;
    dllcache["ok"] = report.dllCache.ok;
    dllcache["changed"] = report.dllCache.changed;
    dllcache["path"] = report.dllCache.path;
    dllcache["existed"] = report.dllCache.existed;
    dllcache["removedFiles"] = report.dllCache.removedFiles;
    dllcache["removedBytes"] = report.dllCache.removedBytes;
    dllcache["keptFiles"] = report.dllCache.keptFiles;
    dllcache["verdict"] = report.dllCache.verdict;
    root["dllCache"] = std::move(dllcache);

    json hal;
    hal["ok"] = report.halAudit.ok;
    hal["acpiHalKey"] = report.halAudit.acpiHalKey;
    hal["rootAcpiHalKey"] = report.halAudit.rootAcpiHalKey;
    hal["halImagePath"] = report.halAudit.halImagePath;
    hal["halDesc"] = report.halAudit.halDesc;
    hal["problemDevices"] = report.halAudit.problemDevices;
    hal["problemSample"] = report.halAudit.problemSample;
    hal["verdict"] = report.halAudit.verdict;
    root["halAudit"] = std::move(hal);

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
    root["msSrsDrivers"] = driverJson(report.msSrsPlan, report.msSrsResult);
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
    out += "命令行     : " + report.commandLine + "\n";
    // 工序表按 1..13 显示，实际执行顺序取自 SC 的反汇编（工序 2 在 sysprep 之后）。
    std::string orderText;
    for (const std::string& id : executionOrder())
    {
        for (const Stage& stage : report.stages)
        {
            if (stage.id == id)
            {
                orderText += (orderText.empty() ? "" : " → ") + std::to_string(stage.index);
                break;
            }
        }
    }
    out += "执行顺序   : " + orderText + "\n\n";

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
    driverText("磁盘控制器扩展驱动（工序 10 · 厂商 SRS）", report.srsPlan, report.srsResult);
    driverText("系统驱动（工序 11 · MS SRS）", report.msSrsPlan, report.msSrsResult);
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
