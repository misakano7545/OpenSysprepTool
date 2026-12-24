// osptd —— 部署运行时（宪章 §8 M5）
//
// 消费 ospt --gen-runplan 产出的 run/ 目录，按阶段执行任务。
// 它是唯一在**目标系统**上运行的产物，所以必须能在 Windows 7 SP1 x64 / x86 上跑起来。

#include <cstdio>
#include <memory>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/deploy.hpp"
#include "core/deploy_register.hpp"
#include "core/runplan.hpp"
#include "core/version.hpp"
#include "core/win7.hpp"

#include <windows.h>
#include <shellapi.h>

#include "progress.hpp"
#include "progress_ui.hpp"

namespace {

constexpr const char* kRepoUrl = "https://github.com/misakano7545/OpenSysprepTool";

void printVersion()
{
    std::printf("osptd %s\n", osp::versionString());
    std::printf("source: %s\n", kRepoUrl);
    std::printf("license: GPL-3.0\n");
}

void printUsage()
{
    std::printf("osptd %s —— 部署运行时\n\n", osp::versionString());
    std::printf("usage:\n");
    std::printf("  osptd --dry-run --plan <run/>              逐阶段打印将要执行的动作，不启动进程\n");
    std::printf("  osptd --plan <run/> [--log <log.txt>] [--report <report.json>]\n");
    std::printf("                                             真正执行运行计划\n");
    std::printf("  osptd --plan <run/> --continue-on-error    失败不中止，继续后续任务\n");
    std::printf("  osptd --preview-presentation --plan <run/> [--seconds <n>]\n");
    std::printf("                                             只画部署进度页，不执行任何任务（验收/演示用）\n"
    );
    std::printf("  osptd --plan <run/> --resume               断点续跑：跳过 state.json 里已完成的任务\n");
    std::printf("  osptd --plan <run/> --allow-reboot         阶段标记 restartAfter 时真的重启本机\n");
    std::printf("  osptd --probe-display [<宽>x<高>]         报告/切换/恢复显示分辨率（诊断）\n");
    std::printf("  osptd --register [--plan <run/>] [--dry-run]\n");
    std::printf("                                             登记「登录时以 SYSTEM 运行」的部署入口\n");
    std::printf("  osptd --unregister [--plan <run/>]         撤销上面的登记（部署跑完后自动调）\n");
    std::printf("  osptd --win7-compat [--json]               Windows 7 兼容自述（供闸门脚本比对）\n");
    std::printf("  osptd --version                            版本与源码地址\n");
}

bool writeTextFile(const std::string& utf8Path, const std::string& text, std::string& error)
{
    std::ofstream out(osp::win7::pathFromUtf8(utf8Path), std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "cannot open for writing: " + utf8Path;
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out)
    {
        error = "write failed: " + utf8Path;
        return false;
    }
    return true;
}

std::string hex32(std::uint32_t value)
{
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", value);
    return std::string(buffer);
}

// --win7-compat：把编译期常量、运行期系统、动态解析白名单一并吐出来。
// 闸门脚本拿它和 PE 实测值交叉比对 —— 自述值与实测值不一致就算失败。
int runWin7Compat(int argc, char** argv)
{
    bool json = false;
    for (int i = 2; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--json") == 0)
        {
            json = true;
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    // 先走一遍会触发动态解析的路径，resolvedProcs() 才有内容
    const osp::win7::OsVersion version = osp::win7::osVersion();
    const std::uint64_t stamp = osp::win7::fileTimeNow();
    (void)osp::win7::tickCountMs();

    if (json)
    {
        using nlohmann::json;

        json root;
        root["schemaVersion"] = 1;
        root["compileTime"]["WINVER"] = hex32(osp::win7::kWinVer);
        root["compileTime"]["_WIN32_WINNT"] = hex32(osp::win7::kWin32WinNt);
        root["compileTime"]["NTDDI_VERSION"] = hex32(osp::win7::kNtddiVersion);
        root["expected"]["subsystemMajor"] = osp::win7::kExpectedSubsystemMajor;
        root["expected"]["subsystemMinor"] = osp::win7::kExpectedSubsystemMinor;

        json forbidden = json::array();
        for (const char* dll : osp::win7::forbiddenRuntimeDlls())
        {
            forbidden.push_back(dll);
        }
        root["forbiddenRuntimeDlls"] = std::move(forbidden);

        json whitelist = json::array();
        for (const osp::win7::DynamicApi& api : osp::win7::dynamicApiWhitelist())
        {
            json item;
            item["module"] = api.module;
            item["proc"] = api.proc;
            item["since"] = api.since;
            item["purpose"] = api.purpose;
            item["fallback"] = api.fallback;
            whitelist.push_back(std::move(item));
        }
        root["dynamicApiWhitelist"] = std::move(whitelist);
        root["resolvedProcs"] = osp::win7::resolvedProcs();

        // osptd 的 manifest 要求管理员权限：能跑到这里就说明已经提权。
        // 闸门脚本用这一项确认「产物确实在要权限」，也用来记录 CI runner 的令牌状态。
        root["elevated"] = osp::win7::isElevated();

        json os;
        os["major"] = version.major;
        os["minor"] = version.minor;
        os["build"] = version.build;
        os["servicePackMajor"] = version.servicePackMajor;
        os["productName"] = version.productName;
        os["queriedFromNt"] = version.queriedFromNt;
        os["supported"] = osp::win7::isSupportedTarget(version);
        root["os"] = std::move(os);

        root["sampleFileTime"] = osp::win7::formatFileTime(stamp);

        std::printf("%s\n", root.dump(2).c_str());
        return 0;
    }

    std::printf("osptd %s  Windows 7 兼容自述\n\n", osp::versionString());
    std::printf("编译期（第一道闸，须在 sdkddkver.h 之前生效）\n");
    std::printf("  WINVER             = %s\n", hex32(osp::win7::kWinVer).c_str());
    std::printf("  _WIN32_WINNT       = %s\n", hex32(osp::win7::kWin32WinNt).c_str());
    std::printf("  NTDDI_VERSION      = %s\n", hex32(osp::win7::kNtddiVersion).c_str());
    std::printf(
        "  期望子系统版本     = %d.%d\n",
        osp::win7::kExpectedSubsystemMajor,
        osp::win7::kExpectedSubsystemMinor
    );

    std::printf("\n运行库（第三道闸）\n");
    std::printf("  链接方式           = 静态 /MT\n");
    std::printf("  禁止的动态依赖     =");
    for (const char* dll : osp::win7::forbiddenRuntimeDlls())
    {
        std::printf(" %s", dll);
    }
    std::printf(" api-ms-win-*\n");

    std::printf("\n动态解析的 Win8+ API 白名单（第二道闸）\n");
    if (osp::win7::dynamicApiWhitelist().empty())
    {
        std::printf("  （空 —— 没有用到任何 Win8+ 的 API）\n");
    }
    for (const osp::win7::DynamicApi& api : osp::win7::dynamicApiWhitelist())
    {
        std::printf("  %s!%s\n", api.module, api.proc);
        std::printf("      起始系统  : %s\n", api.since);
        std::printf("      用途      : %s\n", api.purpose);
        std::printf("      Win7 回退 : %s\n", api.fallback);
    }

    std::printf("\n本次解析成功的 API\n");
    for (const std::string& proc : osp::win7::resolvedProcs())
    {
        std::printf("  %s\n", proc.c_str());
    }

    std::printf("\n运行期系统\n");
    std::printf("  %s\n", osp::win7::describe(version).c_str());
    std::printf("  是否满足最低目标（Win7 SP1）: %s\n", osp::win7::isSupportedTarget(version) ? "是" : "否");
    std::printf("  已提权（管理员令牌）: %s\n", osp::win7::isElevated() ? "是" : "否");
    std::printf("  时间戳样例: %s\n", osp::win7::formatFileTime(stamp).c_str());
    return 0;
}

// 只画部署进度页，不执行任何任务。
// 存在的意义：图形页是本项目的验收难点 —— 没有它就只能靠「人肉看一眼」，
// 有了它，verify_presentation.py 能断言「窗口真的建起来了、真的在画、能正常退出」。
int runPreviewPresentation(int argc, char** argv)
{
    const char* planDir = nullptr;
    int seconds = 4;
    std::string screenshotPath;
    int fireHotkey = -1;   // 验收用：直接触发第 n 个快捷键槽的动作
    int forcePercent = -1; // 验收用：把进度钉在真机帧的百分比上（逐像素比要用）
    int canvasWidth = 0;   // 验收用：把画布钉成真机帧的尺寸（无桌面会话里改不了分辨率）
    int canvasHeight = 0;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--preview-presentation")
        {
            continue;
        }
        if (arg == "--plan")
        {
            if (i + 1 >= argc)
            {
                std::printf("--plan 需要一个目录\n");
                return 2;
            }
            planDir = argv[++i];
        }
        else if (arg == "--seconds")
        {
            if (i + 1 >= argc)
            {
                std::printf("--seconds 需要一个值\n");
                return 2;
            }
            seconds = std::atoi(argv[++i]);
            if (seconds <= 0 || seconds > 120)
            {
                std::printf("--seconds 取值 1..120\n");
                return 2;
            }
        }
        else if (arg == "--screenshot")
        {
            if (i + 1 >= argc)
            {
                std::printf("--screenshot 需要一个路径\n");
                return 2;
            }
            screenshotPath = argv[++i];
        }
        else if (arg == "--percent")
        {
            if (i + 1 >= argc)
            {
                std::printf("--percent 需要一个值\n\n");
                return 2;
            }
            forcePercent = std::atoi(argv[++i]);
            if (forcePercent < 0 || forcePercent > 100)
            {
                std::printf("--percent 取值 0..100\n\n");
                return 2;
            }
        }
        else if (arg == "--canvas")
        {
            if (i + 1 >= argc)
            {
                std::printf("--canvas 要写成 1718x918\n\n");
                return 2;
            }
            const std::string spec = argv[++i];
            const std::size_t sep = spec.find('x');
            if (sep == std::string::npos)
            {
                std::printf("--canvas 要写成 1718x918\n\n");
                return 2;
            }
            canvasWidth = std::atoi(spec.substr(0, sep).c_str());
            canvasHeight = std::atoi(spec.substr(sep + 1).c_str());
            if (canvasWidth <= 0 || canvasHeight <= 0)
            {
                std::printf("--canvas 尺寸必须为正\n\n");
                return 2;
            }
        }
        else if (arg == "--fire-hotkey")
        {
            if (i + 1 >= argc)
            {
                std::printf("--fire-hotkey 需要一个下标\n");
                return 2;
            }
            fireHotkey = std::atoi(argv[++i]);
            if (fireHotkey < 0 || fireHotkey > 2)
            {
                std::printf("--fire-hotkey 取值 0..2\n");
                return 2;
            }
        }
        else
        {
            std::printf("unknown option: %s\n\n", arg.c_str());
            printUsage();
            return 2;
        }
    }

    if (!osp::deploy::graphicalPageAvailable())
    {
        std::printf("当前会话没有可见窗口站，图形进度页不可用（这不算失败）\n");
        std::printf("RESULT: SKIP\n");
        return 0;
    }

    osp::deploy::Presentation presentation;
    int totalTasks = 8;
    if (planDir != nullptr)
    {
        const osp::deploy::Plan plan = osp::deploy::load(planDir);
        if (!plan.ok)
        {
            std::printf("%s\n", plan.error.c_str());
            return 1;
        }
        presentation = osp::deploy::Presentation::fromPlan(plan);
        // 预览固定画 5 阶段 × 2 任务 = 10 条，总条数要跟着它走，
        // 否则会显示成「完成 2 / 1」这种自相矛盾的计数
        totalTasks = 10;
    }

    osp::deploy::GraphProgressPage page(presentation, totalTasks);
    if (!page.ok())
    {
        std::printf("图形进度页创建失败\n");
        std::printf("RESULT: FAILED\n");
        return 1;
    }

    if (forcePercent >= 0)
    {
        page.forcePercent(forcePercent);
        std::printf("进度已钉在 %d%%\n\n", forcePercent);
    }

    if (canvasWidth > 0 && canvasHeight > 0)
    {
        page.forceCanvas(canvasWidth, canvasHeight);
        std::printf("画布已钉在 %dx%d\n\n", canvasWidth, canvasHeight);
    }

    if (fireHotkey >= 0)
    {
        // 验收：证明「按下快捷键会真的把程序拉起来」，而不是只注册了个空壳
        page.fireHotkey(fireHotkey);
        std::printf("已触发快捷键槽 %d\n", fireHotkey);
    }

    // 造一个进度：5 个阶段、每个阶段两个任务，按秒推进
    const char* phases[] = {"preinstall", "install", "postinstall", "logon", "desktop"};
    const char* labels[] = {"部署前", "部署中", "部署后", "登录时", "进桌面"};

    for (int p = 0; p < 5; ++p)
    {
        osp::deploy::Phase phase;
        phase.id = phases[p];
        phase.label = labels[p];
        page.phaseStart(phase, p + 1, 5);

        for (int t = 0; t < 2; ++t)
        {
            osp::deploy::Task task;
            task.index = p * 2 + t + 1;
            task.commandLine = std::string("C:\\Windows\\System32\\cmd.exe /c echo ") + labels[p];
            page.taskStart(phase, task, t + 1, 2);

            const DWORD until = GetTickCount() + static_cast<DWORD>(seconds * 1000 / 10);
            while (GetTickCount() < until)
            {
                page.pump();
                Sleep(16);
            }

            osp::deploy::TaskOutcome outcome;
            outcome.index = task.index;
            outcome.ok = true;
            outcome.message = "exited 0";
            page.taskFinish(phase, task, outcome);
        }
        page.phaseFinish(phase, 2, 0);

        // 第一阶段结束就存一张：既能验收「真的画出了东西」，也方便人工看样式
        if (p == 0 && !screenshotPath.empty())
        {
            std::string error;
            if (!page.saveToBmp(screenshotPath, error))
            {
                std::printf("%s\n", error.c_str());
                std::printf("RESULT: FAILED\n");
                return 1;
            }
            std::printf("画面已保存: %s\n", screenshotPath.c_str());
        }
    }

    std::printf(
        "图形进度页已绘制完毕（模块 %s，背景 %s）\n",
        presentation.module.c_str(),
        presentation.background.c_str()
    );
    // 多图模式会把「按品牌挑子目录」的结果打出来：验收脚本据此确认品牌目录生效
    std::printf("背景品牌：%s\n", page.backgroundBrand().c_str());
    // 时间栏与快捷键：这两个开关「配了要真的变」，光断言配置里有字段等于没验，
    // 所以把页面上真拼出来的那一行打出来，验收脚本按它比。
    std::printf("时间栏：%s\n", page.timeLineText().c_str());
    std::printf("快捷键：%s\n", page.hotkeySummary().c_str());
    std::printf("RESULT: OK\n");
    return 0;
}

// 把 Sink 的四个回调写成一行一个 JSON，供 ospt 的「运行」页读。
//
// 为什么单独实现而不复用 consolePage：控制台页是给人看的、带 ASCII 进度条、
// 还会随手加中文说明；界面需要的是稳定字段。两条通道各走各的，互不影响。
class JsonLineSink : public osp::deploy::Sink
{
public:
    explicit JsonLineSink(int totalTasks) : totalTasks_(totalTasks)
    {}

    void phaseStart(const osp::deploy::Phase& phase, int ordinal, int total) override
    {
        nlohmann::json line;
        line["event"] = "phaseStart";
        line["phase"] = phase.id;
        line["phaseOrdinal"] = ordinal;
        line["phaseTotal"] = total;
        line["finished"] = finished_;
        line["totalTasks"] = totalTasks_;
        emit(line);
    }

    void
    taskStart(const osp::deploy::Phase& phase, const osp::deploy::Task& task, int ordinal, int total) override
    {
        nlohmann::json line;
        line["event"] = "taskStart";
        line["phase"] = phase.id;
        line["taskIndex"] = ordinal;
        line["taskTotal"] = total;
        line["finished"] = finished_;
        line["totalTasks"] = totalTasks_;
        line["title"] = task.commandLine;
        emit(line);
    }

    void taskFinish(
        const osp::deploy::Phase& phase,
        const osp::deploy::Task& task,
        const osp::deploy::TaskOutcome& outcome
    ) override
    {
        (void)task;
        ++finished_;
        nlohmann::json line;
        line["event"] = "taskFinish";
        line["phase"] = phase.id;
        line["ok"] = outcome.ok;
        line["elapsedMs"] = outcome.elapsedMs;
        line["finished"] = finished_;
        line["totalTasks"] = totalTasks_;
        emit(line);
    }

    void phaseFinish(const osp::deploy::Phase& phase, [[maybe_unused]] int okCount, int failedCount) override
    {
        nlohmann::json line;
        line["event"] = "phaseFinish";
        line["phase"] = phase.id;
        line["ok"] = failedCount == 0;
        line["failed"] = failedCount;
        line["finished"] = finished_;
        line["totalTasks"] = totalTasks_;
        emit(line);
    }

    void emitResult(bool ok, int executed, int failed, std::uint64_t elapsedMs)
    {
        nlohmann::json line;
        line["event"] = "result";
        line["ok"] = ok;
        line["executed"] = executed;
        line["failed"] = failed;
        line["elapsedMs"] = elapsedMs;
        line["finished"] = finished_;
        line["totalTasks"] = totalTasks_;
        emit(line);
    }

private:
    static void emit(const nlohmann::json& line)
    {
        // 一行一个对象，末尾必带换行：ospt 按行读，flush 保证不攒在缓冲区里
        std::printf("%s\n", line.dump().c_str());
        std::fflush(stdout);
    }

    int totalTasks_ = 0;
    int finished_ = 0;
};

int runDeploy(int argc, char** argv, bool dryRun)
{
    const char* planDir = nullptr;
    const char* logPath = nullptr;
    const char* reportPath = nullptr;
    bool continueOnError = false;
    bool noUi = false;
    bool progressJson = false;
    bool resume = false;
    bool allowReboot = false;

    // 从 argv[1] 开始解析：入口既可能是 --dry-run，也可能是 --plan <dir>，
    // 后者把目录放在 argv[2]，从 2 起会把目录当成未知选项。
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--plan") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--plan requires a directory\n");
                return 2;
            }
            planDir = argv[++i];
        }
        else if (std::strcmp(argv[i], "--log") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--log requires a path\n");
                return 2;
            }
            logPath = argv[++i];
        }
        else if (std::strcmp(argv[i], "--report") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--report requires a path\n");
                return 2;
            }
            reportPath = argv[++i];
        }
        else if (std::strcmp(argv[i], "--continue-on-error") == 0)
        {
            continueOnError = true;
        }
        else if (std::strcmp(argv[i], "--progress-json") == 0)
        {
            progressJson = true;
        }
        else if (std::strcmp(argv[i], "--no-ui") == 0)
        {
            // 无人值守运行：一律不弹任何窗口（包括被劫持提示），只写控制台。
            // CI 和计划任务应该显式带上它，不要依赖「窗口站是否可见」这种环境推断。
            noUi = true;
        }
        else if (std::strcmp(argv[i], "--dry-run") == 0)
        {
            dryRun = true;
        }
        else if (std::strcmp(argv[i], "--resume") == 0)
        {
            // 从 <计划目录>\state.json 接着上次做完的地方跑（ScRestart 的等价物）
            resume = true;
        }
        else if (std::strcmp(argv[i], "--allow-reboot") == 0)
        {
            // 阶段标记了 restartAfter 时真的重启本机。不带它就只记录、不重启
            allowReboot = true;
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    if (planDir == nullptr)
    {
        std::printf("--plan <run/> is required\n\n");
        printUsage();
        return 2;
    }

    // 同一时刻只允许一个部署实例：首次登录钩子与登录计划任务可能同时被拉起，
    // 两个实例同时跑会把同一批任务执行两遍。后来的直接退出 0，不报错也不弹窗。
    if (!dryRun)
    {
        const HANDLE singleInstance = ::CreateMutexW(nullptr, FALSE, L"Global\\OpenSysprepDeployRun");
        if (singleInstance != nullptr && ::GetLastError() == ERROR_ALREADY_EXISTS)
        {
            std::printf("另一个部署实例正在运行，本次直接退出\n");
            return 0;
        }
    }

    const osp::deploy::Plan plan = osp::deploy::load(planDir);
    if (!plan.ok)
    {
        std::printf("%s\n", plan.error.c_str());
        return 1;
    }

    // 部署前闸门：虚拟机检测 / 文件防篡改 / 部署主控校验。
    // 一律在**执行任何任务之前**跑：跑了一半才发现被篡改是最坏的情况。
    const osp::deploy::PreflightResult preflight = osp::deploy::preflight(plan);
    if (dryRun)
    {
        std::printf("=== 部署前闸门 ===\n");
        for (const std::string& line : preflight.checked)
        {
            std::printf("  [通过] %s\n", line.c_str());
        }
        for (const std::string& warning : preflight.warnings)
        {
            std::printf("  [告警] %s\n", warning.c_str());
        }
        if (preflight.blocked)
        {
            std::printf("  [拒绝] %s\n", preflight.reason.c_str());
            std::printf("（干跑只报告，不中止；真实执行会在这里停下）\n");
        }
        std::printf("\n");

        const std::string report = osp::deploy::dryRunReport(plan);
        std::fputs(report.c_str(), stdout);

        // dry-run 也要能被闸门查：给出机器可读的产物
        if (reportPath != nullptr)
        {
            using nlohmann::json;

            json root;
            root["schemaVersion"] = 1;
            root["dryRun"] = true;
            root["planDirectory"] = plan.directory;
            root["planFile"] = plan.planFile;
            root["taskCount"] = plan.taskCount;
            root["phaseCount"] = static_cast<int>(plan.phases.size());

            json phases = json::array();
            for (const osp::deploy::Phase& phase : plan.phases)
            {
                json item;
                item["phase"] = phase.id;
                item["label"] = phase.label;
                item["script"] = phase.script;
                item["taskCount"] = phase.taskCount;

                json tasks = json::array();
                for (const osp::deploy::Task& task : phase.tasks)
                {
                    json entry;
                    entry["index"] = task.index;
                    entry["type"] = task.type;
                    entry["action"] = osp::deploy::taskTypeLabel(task.type);
                    entry["resolvedPath"] = task.resolvedPath;
                    entry["commandLine"] = task.commandLine;
                    entry["isCleanupCommand"] = task.isCleanupCommand;
                    entry["windowStyle"] = task.windowStyle;
                    entry["showWindow"] = task.showWindow;
                    entry["waitMode"] = task.waitMode;
                    entry["waitDescription"] = osp::deploy::describeWait(task);
                    entry["creationFlags"] = task.creationFlags;
                    entry["creationFlagsName"] = task.creationFlagsName;
                    entry["timeoutMs"] = task.timeoutMs;
                    entry["timeoutAction"] = task.timeoutAction;
                    tasks.push_back(std::move(entry));
                }
                item["tasks"] = std::move(tasks);
                phases.push_back(std::move(item));
            }
            root["phases"] = std::move(phases);

            std::string error;
            if (!writeTextFile(reportPath, root.dump(2) + "\n", error))
            {
                std::printf("%s\n", error.c_str());
                return 1;
            }
            std::printf("\ndry-run 报告: %s\n", reportPath);
        }

        std::printf(
            "RESULT: DRY-RUN OK  （%d 个阶段 / %d 个任务）\n",
            static_cast<int>(plan.phases.size()),
            plan.taskCount
        );
        return 0;
    }

    // 闸门不放行就停在这里，一个任务都不跑
    if (preflight.blocked)
    {
        std::printf("=== 部署前闸门 ===\n");
        for (const std::string& line : preflight.checked)
        {
            std::printf("  [通过] %s\n", line.c_str());
        }
        std::printf("  [拒绝] %s\n", preflight.reason.c_str());
        // SC 的 SA_Lab_ShowTip：被劫持时把提示弹给用户
        // 只在有交互桌面时弹框：CI / 计划任务里没有可见窗口站，
        // MessageBox 会一直等不到人点，把整个部署挂死（CI 上实测过）。
        if (preflight.controllerHijacked && !preflight.tip.empty() && !noUi &&
            osp::deploy::interactiveDesktopAvailable())
        {
            // SC 的 SA_Lab_ShowTip：被劫持时把提示弹给用户（GUI 子系统可弹窗）
            const int wideLen = ::MultiByteToWideChar(CP_UTF8, 0, preflight.tip.c_str(), -1, nullptr, 0);
            if (wideLen > 0)
            {
                std::wstring wideTip(static_cast<std::size_t>(wideLen), L'\0');
                ::MultiByteToWideChar(CP_UTF8, 0, preflight.tip.c_str(), -1, wideTip.data(), wideLen);
                ::MessageBoxW(nullptr, wideTip.c_str(), L"部署已中止", MB_OK | MB_ICONWARNING);
            }
        }
        std::printf("RESULT: FAILED（部署前校验未通过，未执行任何任务）\n");
        return 1;
    }
    for (const std::string& line : preflight.checked)
    {
        std::printf("  [通过] %s\n", line.c_str());
    }
    for (const std::string& warning : preflight.warnings)
    {
        std::printf("  [告警] %s\n", warning.c_str());
    }

    // 真实执行：图形页优先（若 presentation 要求且当前会话能开窗口），否则控制台单页
    const osp::deploy::Presentation presentation = osp::deploy::Presentation::fromPlan(plan);
    std::unique_ptr<osp::deploy::GraphProgressPage> graphPage;
    std::unique_ptr<osp::deploy::ConsoleProgressPage> consolePage;
    osp::deploy::Sink* sink = nullptr;

    const bool wantsGraph = plan.presentationModule != "console";
    if (wantsGraph && osp::deploy::graphicalPageAvailable())
    {
        graphPage = std::make_unique<osp::deploy::GraphProgressPage>(presentation, plan.taskCount);
        if (graphPage->ok())
        {
            sink = graphPage.get();
        }
        else
        {
            graphPage.reset();
            std::printf("图形进度页创建失败，退回控制台进度页\n");
        }
    }
    if (sink == nullptr)
    {
        consolePage = std::make_unique<osp::deploy::ConsoleProgressPage>(
            std::string("OpenSysprepTool 部署运行时  osptd ") + osp::versionString(), plan.taskCount
        );
        sink = consolePage.get();
    }

    // --progress-json 时另挂一条结构化通道（与控制台/图形页并行，不互相顶掉）
    std::unique_ptr<JsonLineSink> jsonSink;
    if (progressJson)
    {
        jsonSink = std::make_unique<JsonLineSink>(plan.taskCount);
        sink = jsonSink.get();
    }

    // 部署前设置分辨率（SC 的 Deploy.Before.DeployResolution）：无界面时也要生效，
    // 否则「部署到一半分辨率被裁掉」的问题只在有 UI 的机器上没有。
    osp::deploy::DisplayChange display;
    std::string displayError;
    if (plan.presentationResolutionX > 0 && plan.presentationResolutionY > 0)
    {
        if (osp::deploy::applyResolution(
                plan.presentationResolutionX, plan.presentationResolutionY, display, displayError
            ))
        {
            std::printf(
                "部署分辨率：%dx%d（原 %dx%d）\n",
                display.currentX,
                display.currentY,
                display.previousX,
                display.previousY
            );
        }
        else
        {
            std::printf("[告警] 设置部署分辨率失败：%s（继续部署）\n", displayError.c_str());
        }
    }

    osp::deploy::Options options;
    options.stopOnError = !continueOnError;
    options.logPath = logPath != nullptr ? std::string(logPath) : std::string();
    options.sink = sink;
    options.persistState = resume;
    if (allowReboot)
    {
        options.reboot = [](std::string& error) -> bool {
            // 阶段间重启：静默，立刻重启（倒计时留给部署完成后的那次）
            return osp::deploy::requestRestart(true, 0, error);
        };
    }

    const osp::deploy::RunResult result = osp::deploy::execute(plan, options);

    if (reportPath != nullptr)
    {
        std::string error;
        if (!writeTextFile(reportPath, osp::deploy::toJson(result), error))
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
    }

    if (jsonSink != nullptr)
    {
        jsonSink->emitResult(result.ok, result.executedTasks, result.failedTasks, result.elapsedMs);
    }

    if (!result.error.empty())
    {
        std::printf("%s\n", result.error.c_str());
        return 1;
    }

    // 阶段要求重启：这次没跑完，但也没失败。退出码 3 让启动器知道「别注销登记」。
    if (result.rebootRequested)
    {
        std::printf(
            "已执行 %d 个任务，跳过 completed 的 %d 个；下一阶段需要重启（state.json 已记断点）\n",
            result.executedTasks,
            result.skippedTasks
        );
        std::printf("RESULT: REBOOT-PENDING\n");
        return 3;
    }

    if (!result.ok)
    {
        std::printf(
            "执行失败：阶段 %s #%d 出错，共 %d 个任务失败（耗时 %llums）\n",
            result.abortedAtPhase.c_str(),
            result.abortedAtIndex,
            result.failedTasks,
            static_cast<unsigned long long>(result.elapsedMs)
        );
        if (!result.rollbackRecord.empty())
        {
            std::printf("已执行任务反序清单（%zu 条）:\n", result.rollbackRecord.size());
            for (const std::string& line : result.rollbackRecord)
            {
                std::printf("  %s\n", line.c_str());
            }
        }
        std::printf("RESULT: FAILED\n");
        return 1;
    }

    std::printf(
        "执行完成：%d 个任务全部成功（耗时 %llums）%s\n",
        result.executedTasks,
        static_cast<unsigned long long>(result.elapsedMs),
        result.skippedTasks > 0 ? "，其中续跑跳过上一轮已完成的任务" : ""
    );
    if (result.resumed)
    {
        std::printf("本次是续跑：跳过 %d 个已完成任务\n", result.skippedTasks);
    }

    // 部署完成后的重启（SC 的 Cb_Reboot + Rb_Silence/Rb_Show）。
    // 只在全部成功时排：失败时要留着机器让人看日志，重启等于把证据关掉。
    if (plan.rebootAfterDeploy)
    {
        std::string rebootError;
        if (osp::deploy::requestRestart(plan.rebootSilent, plan.rebootSeconds, rebootError))
        {
            if (plan.rebootSilent)
            {
                std::printf("部署完成后重启：静默\n");
            }
            else
            {
                std::printf("部署完成后重启：倒计时（%d 秒，可用 shutdown /a 取消）\n", plan.rebootSeconds);
            }
        }
        else
        {
            // 重启失败不改「部署本身成功」的结论，但必须写清楚
            std::printf("[告警] 部署已完成，但重启调度失败：%s\n", rebootError.c_str());
        }
    }
    std::printf("RESULT: OK\n");
    return 0;
}

// 显示模式诊断（部署分辨率那条路的可验证入口）：
//   osptd --probe-display          只报当前分辨率
//   osptd --probe-display 1280x720 切换、回读、再切回原值
// 存在的理由：分辨率能否真的切换，取决于进程在哪个会话里跑 ——
// Session 0 的虚拟显示是固定的 1024x768，改了也只会得到 DISP_CHANGE_FAILED。
// 把它做成一个命令，就不必靠「部署跑一次猜一次」。
static int runProbeDisplay(int argc, char** argv)
{
    int width = 0;
    int height = 0;
    const bool known = osp::deploy::currentResolution(width, height);
    std::printf(
        "当前分辨率：%s\n", known ? (std::to_string(width) + "x" + std::to_string(height)).c_str() : "读不到"
    );

    const char* target = nullptr;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strncmp(argv[i], "--probe-display", 15) != 0)
        {
            target = argv[i];
        }
    }
    if (target == nullptr)
    {
        std::printf("RESULT: OK\n");
        return 0;
    }

    int wantX = 0;
    int wantY = 0;
    if (::sscanf_s(target, "%dx%d", &wantX, &wantY) != 2 || wantX <= 0 || wantY <= 0)
    {
        std::printf("用法：osptd --probe-display [<宽>x<高>]，例如 1024x768\n");
        std::printf("RESULT: FAILED\n");
        return 2;
    }

    osp::deploy::DisplayChange change;
    std::string error;
    std::printf("切换到 %dx%d ...\n", wantX, wantY);
    const bool applied = osp::deploy::applyResolution(wantX, wantY, change, error);
    if (!applied)
    {
        std::printf("切换失败：%s\n", error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf(
        "切换后回读：%dx%d（原 %dx%d）\n",
        change.currentX,
        change.currentY,
        change.previousX,
        change.previousY
    );

    std::string restoreError;
    if (!osp::deploy::restoreResolution(change, restoreError))
    {
        std::printf("[告警] 恢复原分辨率失败：%s\n", restoreError.c_str());
    }
    else if (osp::deploy::currentResolution(width, height))
    {
        std::printf("已恢复：%dx%d\n", width, height);
    }
    std::printf("RESULT: %s\n", applied ? "OK" : "FAILED");
    return applied ? 0 : 1;
}

// 登记 / 撤销部署入口（SC 的 ScTasks.exe /Reg 与把任务删掉的那一步）。
// 两个模式都只动计划任务，不跑任何部署任务。
static int runRegisterMode(int argc, char** argv, bool unregister)
{
    osp::runtime::RegisterOptions options;
    bool dryRun = false;

    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--register") == 0 || std::strcmp(argv[i], "--unregister") == 0)
        {
            continue;
        }
        if (std::strcmp(argv[i], "--plan") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--plan 需要一个目录\n");
                return 2;
            }
            options.planDir = argv[++i];
        }
        else if (std::strcmp(argv[i], "--dry-run") == 0)
        {
            dryRun = true;
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    options.dryRun = dryRun;
    if (options.planDir.empty())
    {
        options.planDir = osp::runtime::defaultPlanDir();
    }

    const osp::runtime::RegisterResult result =
        unregister ? osp::runtime::unregisterLogon(options) : osp::runtime::registerLogon(options);

    std::printf("计划目录: %s\n", options.planDir.c_str());
    std::printf("计划任务: %s\n", result.taskName.c_str());
    for (const std::string& command : result.commands)
    {
        std::printf("  $ %s\n", command.c_str());
    }
    for (const std::string& note : result.notes)
    {
        std::printf("  %s\n", note.c_str());
    }
    for (const std::string& warning : result.warnings)
    {
        std::printf("  [告警] %s\n", warning.c_str());
    }
    if (!result.ok)
    {
        std::printf("%s\n", result.error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: %s\n", dryRun ? "DRY-RUN OK" : "OK");
    return 0;
}

// 当前进程是否已提权（管理员令牌）。
static bool isElevated()
{
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
    {
        return false;
    }
    TOKEN_ELEVATION elevation = {};
    DWORD returned = 0;
    const BOOL ok = ::GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &returned);
    ::CloseHandle(token);
    return ok != 0 && elevation.TokenIsElevated != 0;
}

// 提权重启时把每个参数都包成引号：既满足子进程 CRT 的参数解析（尾随反斜杠
// 要成对），也满足 cmd /c 的引号规则。osptd 的提权一律经 cmd.exe 转发，
// 所以固定按 cmd 规则拒绝内嵌引号、换行与 %（cmd 在双引号内仍会展开 %VAR%）。
static bool quoteElevationArg(const std::wstring& arg, bool cmdSafe, std::wstring& out)
{
    if (arg.find_first_of(L"\r\n") != std::wstring::npos)
    {
        return false;
    }
    if (cmdSafe && arg.find_first_of(L"\"%") != std::wstring::npos)
    {
        return false;
    }
    out = L"\"";
    for (std::size_t i = 0; i < arg.size();)
    {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\')
        {
            ++backslashes;
            ++i;
        }
        if (i == arg.size())
        {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"')
        {
            out.append(backslashes * 2, L'\\');
            out += L"\\\"";
            ++i;
        }
        else
        {
            out.append(backslashes, L'\\');
            out += arg[i];
            ++i;
        }
    }
    out += L"\"";
    return true;
}

static bool isCmdSafeLiteral(const std::wstring& text)
{
    return text.find_first_of(L"\"\r\n%") == std::wstring::npos;
}

// 未提权时用 runas 重启，等待并返回真实退出码；控制台输出经临时文件回传。
static int relaunchElevatedAndWait(int argc, char** argv)
{
    if (isElevated())
    {
        return -1;
    }

    std::wstring args;
    for (int i = 1; i < argc; ++i)
    {
        if (i > 1)
        {
            args += L" ";
        }
        const char* a = argv[i];
        const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, a, -1, nullptr, 0);
        if (wlen <= 0)
        {
            std::fprintf(stderr, "提权失败：参数编码无法转换为 UTF-16\n");
            return -2;
        }
        std::wstring wa(static_cast<size_t>(wlen - 1), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, a, -1, wa.data(), wlen);
        std::wstring quoted;
        if (!quoteElevationArg(wa, true, quoted))
        {
            std::fprintf(stderr, "提权失败：参数含无法安全传递的字符（引号/换行/%%）\n");
            return -2;
        }
        args += quoted;
    }

    wchar_t exePath[MAX_PATH] = {};
    if (::GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0)
    {
        std::fprintf(stderr, "提权失败：无法取得自身程序路径\n");
        return -2;
    }
    wchar_t tempDir[MAX_PATH] = {};
    wchar_t logPath[MAX_PATH] = {};
    if (::GetTempPathW(MAX_PATH, tempDir) == 0 || ::GetTempFileNameW(tempDir, L"osp", 0, logPath) == 0)
    {
        std::fprintf(stderr, "提权失败：无法创建临时输出文件\n");
        return -2;
    }
    if (!isCmdSafeLiteral(exePath) || !isCmdSafeLiteral(logPath))
    {
        ::DeleteFileW(logPath);
        std::fprintf(stderr, "提权失败：程序路径/日志路径含 cmd 无法安全传递的字符\n");
        return -2;
    }
    const std::wstring inner =
        L"\"" + std::wstring(exePath) + L"\" " + args + L" > \"" + std::wstring(logPath) + L"\" 2>&1";
    const std::wstring command = L"/d /s /v:off /c \"" + inner + L"\"";

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = L"cmd.exe";
    sei.lpParameters = command.c_str();
    sei.nShow = SW_HIDE;
    if (::ShellExecuteExW(&sei) == 0 || sei.hProcess == nullptr)
    {
        ::DeleteFileW(logPath);
        return -2;
    }

    DWORD exitCode = 1;
    ::WaitForSingleObject(sei.hProcess, INFINITE);
    ::GetExitCodeProcess(sei.hProcess, &exitCode);
    ::CloseHandle(sei.hProcess);

    std::ifstream log(logPath, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
    if (!bytes.empty())
    {
        std::fwrite(bytes.data(), 1, bytes.size(), stdout);
        std::fflush(stdout);
    }
    log.close();
    ::DeleteFileW(logPath);
    return static_cast<int>(exitCode);
}

} // namespace

int main(int argc, char** argv)
{
    // Windows 的 argv 是 ANSI 编码：中文路径在非中文代码页的系统上会变成 '?'。
    // 换成从 GetCommandLineW 取的 UTF-8 版本。
    std::vector<std::string> utf8Args = osp::win7::utf8CommandLineArguments();
    std::vector<char*> utf8Argv;
    utf8Argv.reserve(utf8Args.size());
    for (std::string& item : utf8Args)
    {
        utf8Argv.push_back(item.data());
    }
    if (!utf8Argv.empty())
    {
        argc = static_cast<int>(utf8Argv.size());
        argv = utf8Argv.data();
    }

    // 只读开关不自动提权：--version / --help / --win7-compat / --dry-run 这些不需要管理员。
    // 只有真正需要管理员的操作（--plan 不带 --dry-run）才提权。
    // 登记/撤销要动计划任务，同样需要管理员；带 --dry-run 时不需要。
    const bool registerMode =
        argc >= 2 && (std::strcmp(argv[1], "--register") == 0 || std::strcmp(argv[1], "--unregister") == 0);
    bool registerDryRun = false;
    for (int i = 2; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--dry-run") == 0)
        {
            registerDryRun = true;
        }
    }
    const bool needsAdmin =
        (argc >= 2 && std::strcmp(argv[1], "--plan") == 0) || (registerMode && !registerDryRun);

    if (needsAdmin)
    {
        const int elevatedExit = relaunchElevatedAndWait(argc, argv);
        if (elevatedExit == -2)
        {
            std::fprintf(stderr, "需要管理员权限：用户拒绝了 UAC 提权，或系统不允许提权\n");
            return 1;
        }
        if (elevatedExit >= 0)
        {
            return elevatedExit;
        }
    }

    if (argc < 2)
    {
        printUsage();
        return 0;
    }

    const char* arg = argv[1];

    if (std::strcmp(arg, "--version") == 0)
    {
        printVersion();
        return 0;
    }

    if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0)
    {
        printUsage();
        return 0;
    }

    if (std::strcmp(arg, "--win7-compat") == 0)
    {
        return runWin7Compat(argc, argv);
    }

    if (std::strcmp(arg, "--preview-presentation") == 0)
    {
        return runPreviewPresentation(argc, argv);
    }

    if (std::strcmp(arg, "--probe-display") == 0)
    {
        return runProbeDisplay(argc, argv);
    }

    if (std::strcmp(arg, "--register") == 0)
    {
        return runRegisterMode(argc, argv, false);
    }

    if (std::strcmp(arg, "--unregister") == 0)
    {
        return runRegisterMode(argc, argv, true);
    }

    if (std::strcmp(arg, "--dry-run") == 0)
    {
        return runDeploy(argc, argv, true);
    }

    if (std::strcmp(arg, "--plan") == 0)
    {
        return runDeploy(argc, argv, false);
    }

    if (std::strcmp(arg, "--progress-json") == 0)
    {
        bool dryRunEntry = false;
        for (int i = 2; i < argc; ++i)
        {
            if (std::strcmp(argv[i], "--dry-run") == 0)
            {
                dryRunEntry = true;
            }
        }
        return runDeploy(argc, argv, dryRunEntry);
    }

    // --no-ui 是修饰性开关，可能出现在 --plan/--dry-run 之前，也可能之后。
    // 入口分发只看第一个参数，所以这里把「首个参数是 --no-ui」单独接住：
    // 真正决定跑什么的仍是它后面的那个参数。
    if (std::strcmp(arg, "--no-ui") == 0)
    {
        bool dryRunEntry = false;
        for (int i = 2; i < argc; ++i)
        {
            if (std::strcmp(argv[i], "--dry-run") == 0)
            {
                dryRunEntry = true;
            }
        }
        return runDeploy(argc, argv, dryRunEntry);
    }

    std::printf("unknown option: %s\n\n", arg);
    printUsage();
    return 2;
}
