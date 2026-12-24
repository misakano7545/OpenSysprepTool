#include "core/deploy.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>

#include <nlohmann/json.hpp>

#include "core/log.hpp"
#include "core/win7.hpp"

namespace osp::deploy {
namespace {

// 超时被 TerminateProcess 终止时写回的退出码。
// waitResult == "timeout-killed" 才是权威信号，这个码只是给日志一个可读值。
constexpr DWORD kTimeoutKillExitCode = 1;

// 手改或旧版本 runplan.json 里 waitMode=timeout 但 timeoutMs 缺失/为 0
// 时不能直接拿去 WaitForSingleObject（会立刻超时并可能杀掉刚起头的进程）。
constexpr int kDefaultWaitTimeoutMs = 10 * 60 * 1000;

std::string toUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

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

std::string describeWin32Error(DWORD code)
{
    LPWSTR buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer),
        0,
        nullptr
    );
    if (length == 0 || buffer == nullptr)
    {
        return std::string();
    }

    std::wstring wide(buffer, length);
    LocalFree(buffer);
    while (!wide.empty() && (wide.back() == L'\r' || wide.back() == L'\n' || wide.back() == L' '))
    {
        wide.pop_back();
    }

    const int size = WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), text.data(), size, nullptr, nullptr
    );
    return text;
}

std::string hex32(std::uint32_t value)
{
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", value);
    return std::string(buffer);
}

std::string taskFromJson(const nlohmann::json& item)
{
    return item.value("commandLine", std::string{});
}

// 单条任务的执行。返回的 TaskOutcome 是判定的唯一依据。
TaskOutcome runTask(const Phase& phase, const Task& task)
{
    TaskOutcome outcome;
    outcome.index = task.index;
    outcome.phase = phase.id;
    outcome.commandLine = task.commandLine;

    const std::uint64_t startedAt = win7::tickCountMs();

    std::wstring wide = toWide(task.commandLine);
    if (wide.empty())
    {
        outcome.waitResult = "launch-failed";
        outcome.message = "命令行无法转换为 UTF-16（空串或编码错误）";
        outcome.elapsedMs = win7::tickCountMs() - startedAt;
        return outcome;
    }

    std::vector<wchar_t> mutableCommandLine(wide.begin(), wide.end());
    mutableCommandLine.push_back(L'\0');

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    // 运行方式 -> wShowWindow，必须配 STARTF_USESHOWWINDOW 才生效
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = task.showWindow;

    PROCESS_INFORMATION process = {};

    // 等待策略的两列表：dwCreationFlags 原样传给 CreateProcess（宪章 §8 M4）
    if (CreateProcessW(
            nullptr,
            mutableCommandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            task.creationFlags,
            nullptr,
            nullptr,
            &startup,
            &process
        ) == 0)
    {
        const DWORD error = GetLastError();
        outcome.waitResult = "launch-failed";
        outcome.message = "CreateProcess 失败，GetLastError=" + std::to_string(error);
        const std::string detail = describeWin32Error(error);
        if (!detail.empty())
        {
            outcome.message += " " + detail;
        }
        outcome.elapsedMs = win7::tickCountMs() - startedAt;
        return outcome;
    }

    outcome.launched = true;
    outcome.pid = process.dwProcessId;

    if (task.waitMode == "none")
    {
        // 不等待：立刻关句柄，进程继续跑
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        outcome.waitResult = "not-waited";
        outcome.ok = true;
        outcome.message = "已启动，未等待（句柄已关闭）";
    }
    else
    {
        const DWORD timeoutMs = (task.waitMode == "timeout") ? static_cast<DWORD>(task.timeoutMs) : INFINITE;
        const DWORD waited = WaitForSingleObject(process.hProcess, timeoutMs);

        if (waited == WAIT_OBJECT_0)
        {
            DWORD code = 0;
            GetExitCodeProcess(process.hProcess, &code);
            outcome.exitCode = code;
            outcome.waitResult = "exited";
            outcome.ok = (code == 0);
            outcome.message = "已结束，退出码 " + std::to_string(code);
        }
        else if (waited == WAIT_TIMEOUT)
        {
            // 超时：按 timeoutAction 决定终止还是继续，两种结果都要留证据
            if (task.timeoutAction == "kill")
            {
                TerminateProcess(process.hProcess, kTimeoutKillExitCode);
                WaitForSingleObject(process.hProcess, 5000);
                DWORD code = 0;
                GetExitCodeProcess(process.hProcess, &code);
                outcome.exitCode = code;
                outcome.waitResult = "timeout-killed";
                outcome.ok = true; // 操作员显式配了超时，终止即为预期行为，不算失败
                outcome.message = "等待超时 " + std::to_string(task.timeoutMs) + "ms，已按 " +
                    task.timeoutAction + " 终止进程";
            }
            else
            {
                outcome.waitResult = "timeout-continued";
                outcome.ok = true;
                outcome.message = "等待超时 " + std::to_string(task.timeoutMs) + "ms，已按 " +
                    task.timeoutAction + " 继续后续执行";
            }
        }
        else
        {
            const DWORD error = GetLastError();
            // 进程已经起来了，这是等待失败而不是启动失败，别把两者混成同一种标签。
            outcome.waitResult = "wait-failed";
            outcome.ok = false;
            outcome.message = "WaitForSingleObject 失败，GetLastError=" + std::to_string(error);
        }

        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }

    outcome.elapsedMs = win7::tickCountMs() - startedAt;
    return outcome;
}

} // namespace

// ---------------------------------------------------------------- 计划加载

Plan load(const std::string& utf8Directory)
{
    Plan plan;
    plan.directory = utf8Directory;

    if (utf8Directory.empty())
    {
        plan.error = "运行计划目录为空";
        return plan;
    }

    const std::filesystem::path directory = osp::win7::pathFromUtf8(utf8Directory);
    const std::filesystem::path file = directory / "runplan.json";
    plan.planFile = toUtf8(file);

    std::ifstream in(file, std::ios::binary);
    if (!in)
    {
        plan.error = "读不到运行计划：" + plan.planFile + "（先跑 ospt --gen-runplan）";
        return plan;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    nlohmann::json root;
    try
    {
        root = nlohmann::json::parse(text);
    }
    catch (const nlohmann::json::exception& exc)
    {
        plan.error = std::string("runplan.json 不是合法 JSON：") + exc.what();
        return plan;
    }

    if (!root.contains("phases") || !root["phases"].is_array())
    {
        plan.error = "runplan.json 缺少 phases 数组";
        return plan;
    }

    // 呈现设置是可选段：老计划文件没有它时按默认值跑控制台进度页
    if (root.contains("deployChecks") && root["deployChecks"].is_object())
    {
        const auto& checks = root["deployChecks"];
        plan.verifyIntegrity = checks.value("verifyIntegrity", false);
        plan.blockVirtualMachine = checks.value("blockVirtualMachine", false);
        plan.hijackMode = checks.value("hijackMode", std::string("terminate"));
        plan.hijackTip = checks.value("hijackTip", std::string{});
        plan.hijackShowTip = checks.value("hijackShowTip", true);
        plan.controllerMd5 = checks.value("controllerMd5", std::string{});
        plan.tamperFiles.clear();
        if (checks.contains("tamperFiles") && checks["tamperFiles"].is_array())
        {
            for (const auto& item : checks["tamperFiles"])
            {
                osp::config::DeploySettings::TamperEntry entry;
                entry.path = item.value("path", std::string{});
                entry.md5 = item.value("md5", std::string{});
                entry.tip = item.value("tip", std::string{});
                if (!entry.path.empty())
                {
                    plan.tamperFiles.push_back(std::move(entry));
                }
            }
        }
    }

    if (root.contains("presentation") && root["presentation"].is_object())
    {
        const auto& presentation = root["presentation"];
        plan.presentationModule = presentation.value("module", std::string("grid"));
        plan.presentationBackground = presentation.value("background", std::string("systemDefault"));
        plan.presentationTitle = presentation.value("titleText", std::string());
        plan.presentationImage = presentation.value("backgroundImage", std::string());
        plan.presentationSwitchSeconds = presentation.value("imageSwitchSeconds", 10);
        plan.presentationResolutionX = presentation.value("resolutionX", 0);
        plan.presentationResolutionY = presentation.value("resolutionY", 0);
        plan.presentationFontColor = presentation.value("fontColor", std::string());

        plan.presentationStages.clear();
        if (presentation.contains("stages") && presentation["stages"].is_array())
        {
            for (const auto& item : presentation["stages"])
            {
                StageText stage;
                stage.id = item.value("id", std::string());
                stage.title = item.value("title", std::string());
                stage.text = item.value("text", std::string());
                if (!stage.id.empty())
                {
                    plan.presentationStages.push_back(std::move(stage));
                }
            }
        }
        plan.presentationModuleStyles.clear();
        if (presentation.contains("moduleStyles") && presentation["moduleStyles"].is_array())
        {
            for (const auto& item : presentation["moduleStyles"])
            {
                Plan::ModuleStyle style;
                style.id = item.value("id", std::string());
                if (style.id.empty())
                {
                    continue;
                }
                style.fontColor = item.value("fontColor", std::string());
                style.fontHotColor = item.value("fontHotColor", std::string());
                style.barColor = item.value("barColor", std::string());
                style.barHotColor = item.value("barHotColor", std::string());
                style.picType = item.value("picType", std::string());
                if (item.contains("stageTitles") && item["stageTitles"].is_array())
                {
                    const auto& titles = item["stageTitles"];
                    for (std::size_t i = 0; i < 4 && i < titles.size(); ++i)
                    {
                        style.stageTitles[i] = titles[i].get<std::string>();
                    }
                }
                if (item.contains("stageTexts") && item["stageTexts"].is_array())
                {
                    const auto& texts = item["stageTexts"];
                    for (std::size_t i = 0; i < 4 && i < texts.size(); ++i)
                    {
                        style.stageTexts[i] = texts[i].get<std::string>();
                    }
                }
                plan.presentationModuleStyles.push_back(std::move(style));
            }
        }
        plan.presentationProgressBarStyle = presentation.value("progressBarStyle", std::string());
        plan.presentationProgressBarBgImage = presentation.value("progressBarBgImage", std::string());
        plan.presentationProgressBarFillImage = presentation.value("progressBarFillImage", std::string());
        plan.presentationShowElapsed = presentation.value("showElapsed", true);
        plan.presentationShowInstallTimer = presentation.value("showInstallTimer", false);
        plan.presentationShowSystemTime = presentation.value("showSystemTime", false);
        plan.presentationEnableHotkeys = presentation.value("enableHotkeys", false);
        if (presentation.contains("hotkeys") && presentation["hotkeys"].is_array())
        {
            const auto& arr = presentation["hotkeys"];
            for (std::size_t i = 0; i < plan.presentationHotkeys.size() && i < arr.size(); ++i)
            {
                if (!arr[i].is_object())
                {
                    continue;
                }
                plan.presentationHotkeys[i].tip = arr[i].value("tip", std::string());
                plan.presentationHotkeys[i].key = arr[i].value("key", std::string());
                plan.presentationHotkeys[i].tool = arr[i].value("tool", std::string());
            }
        }
        plan.rebootAfterDeploy = presentation.value("rebootAfterDeploy", false);
        plan.rebootSilent = presentation.value("rebootSilent", true);
        plan.rebootSeconds = presentation.value("rebootSeconds", 10);
    }

    for (const auto& item : root["phases"])
    {
        Phase phase;
        phase.id = item.value("phase", std::string{});
        phase.label = item.value("label", std::string{});
        phase.restartAfter = item.value("restartAfter", false);
        phase.script = item.value("script", std::string{});

        if (item.contains("tasks") && item["tasks"].is_array())
        {
            for (const auto& entry : item["tasks"])
            {
                Task task;
                task.index = entry.value("index", 0);
                task.type = entry.value("type", std::string{});
                task.sourceTarget = entry.value("sourceTarget", std::string{});
                task.resolvedPath = entry.value("resolvedPath", std::string{});
                task.searchedDrive = entry.value("searchedDrive", std::string{});
                task.resolvedFromDriveTable = entry.value("resolvedFromDriveTable", false);
                task.isCleanupCommand = entry.value("isCleanupCommand", false);
                task.commandLine = taskFromJson(entry);
                task.windowStyle = entry.value("windowStyle", std::string{});
                task.showWindow = static_cast<std::uint16_t>(entry.value("showWindow", 1));
                task.showWindowName = entry.value("showWindowName", std::string{});
                task.waitStrategy = entry.value("waitStrategy", std::string{});
                task.creationFlags = entry.value("creationFlags", 0u);
                task.creationFlagsName = entry.value("creationFlagsName", std::string{});
                task.waitMode = entry.value("waitMode", std::string{});
                task.timeoutMs = 0;
                if (entry.contains("timeoutMs") && entry["timeoutMs"].is_number_integer())
                {
                    if (entry["timeoutMs"].is_number_unsigned())
                    {
                        const std::uint64_t raw = entry["timeoutMs"].get<std::uint64_t>();
                        if (raw > 0 && raw <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
                        {
                            task.timeoutMs = static_cast<int>(raw);
                        }
                    }
                    else
                    {
                        const std::int64_t raw = entry["timeoutMs"].get<std::int64_t>();
                        if (raw > 0 && raw <= std::numeric_limits<int>::max())
                        {
                            task.timeoutMs = static_cast<int>(raw);
                        }
                    }
                }
                task.timeoutAction = entry.value("timeoutAction", std::string{});
                if (task.waitMode == "timeout")
                {
                    if (task.timeoutMs <= 0)
                    {
                        task.timeoutMs = kDefaultWaitTimeoutMs;
                    }
                    if (task.timeoutAction != "kill" && task.timeoutAction != "continue")
                    {
                        task.timeoutAction = "continue";
                    }
                }
                phase.tasks.push_back(std::move(task));
            }
        }

        phase.taskCount = static_cast<int>(phase.tasks.size());
        plan.taskCount += phase.taskCount;
        plan.phases.push_back(std::move(phase));
    }

    if (root.contains("warnings") && root["warnings"].is_array())
    {
        for (const auto& warning : root["warnings"])
        {
            plan.warnings.push_back(warning.get<std::string>());
        }
    }

    if (plan.phases.empty())
    {
        plan.error = "runplan.json 里没有任何阶段";
        return plan;
    }

    plan.ok = true;
    return plan;
}

// ---------------------------------------------------------------- 状态账本

namespace {

std::string nowText()
{
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    char buffer[32] = {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%04u-%02u-%02u %02u:%02u:%02u",
        st.wYear,
        st.wMonth,
        st.wDay,
        st.wHour,
        st.wMinute,
        st.wSecond
    );
    return std::string(buffer);
}

std::string completionKey(const std::string& phase, int index)
{
    return phase + "#" + std::to_string(index);
}

} // namespace

bool Ledger::has(const std::string& phase, int index) const
{
    const std::string key = completionKey(phase, index);
    return std::find(completed.begin(), completed.end(), key) != completed.end();
}

void Ledger::mark(const std::string& phase, int index)
{
    const std::string key = completionKey(phase, index);
    if (!has(phase, index))
    {
        completed.push_back(key);
    }
}

std::string statePathFor(const std::string& planDirectory)
{
    if (planDirectory.empty())
    {
        return std::string();
    }
    return planDirectory + "\\state.json";
}

std::string ledgerToJson(const Ledger& ledger)
{
    using nlohmann::json;
    json root;
    root["version"] = ledger.version;
    root["status"] = ledger.status;
    root["updatedAt"] = ledger.updatedAt;
    root["rebootPending"] = ledger.rebootPending;
    root["completed"] = ledger.completed;
    return root.dump(2) + "\n";
}

bool loadLedger(const std::string& utf8Path, Ledger& out, std::string& error)
{
    error.clear();
    out = Ledger{};
    if (utf8Path.empty())
    {
        error = "状态账本路径为空";
        return false;
    }
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        // 没有账本是正常起点（首次部署），不算错误
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    nlohmann::json root;
    try
    {
        root = nlohmann::json::parse(text);
    }
    catch (const nlohmann::json::exception& exc)
    {
        error = std::string("state.json 不是合法 JSON：") + exc.what();
        return false;
    }
    out.version = root.value("version", 1);
    out.status = root.value("status", std::string("running"));
    out.updatedAt = root.value("updatedAt", std::string{});
    out.rebootPending = root.value("rebootPending", false);
    out.completed.clear();
    if (root.contains("completed") && root["completed"].is_array())
    {
        for (const auto& item : root["completed"])
        {
            if (item.is_string())
            {
                out.completed.push_back(item.get<std::string>());
            }
        }
    }
    return true;
}

bool saveLedger(const std::string& utf8Path, const Ledger& ledger, std::string& error)
{
    error.clear();
    if (utf8Path.empty())
    {
        error = "状态账本路径为空";
        return false;
    }
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    // 先写临时文件再改名：断电或重启落在中间时，宁可丢一次进度也不要留半截 JSON
    const std::filesystem::path temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "写不了临时账本：" + toUtf8(temp);
            return false;
        }
        const std::string text = ledgerToJson(ledger);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out)
        {
            error = "账本写入失败：" + toUtf8(temp);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec)
    {
        std::filesystem::remove(temp, ec);
        error = "账本改名失败：" + toUtf8(path) + "（" + ec.message() + "）";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- 描述

const StageText* stageTextFor(const Plan& plan, const std::string& phaseId)
{
    // SC 只有三格：部署前 / 部署中 / 部署后。desktop 与 logon 都算「部署后」。
    const char* wanted = "after";
    if (phaseId == "preinstall")
    {
        wanted = "before";
    }
    else if (phaseId == "install")
    {
        wanted = "during";
    }
    for (const StageText& stage : plan.presentationStages)
    {
        if (stage.id == wanted)
        {
            return &stage;
        }
    }
    return nullptr;
}

const char* taskTypeLabel(const std::string& type)
{
    if (type == "run")
    {
        return "运行程序";
    }
    if (type == "reg")
    {
        return "导入注册表";
    }
    if (type == "deleteFile")
    {
        return "删除文件";
    }
    if (type == "deleteDir")
    {
        return "删除目录";
    }
    return "未知任务类型";
}

std::string describeWait(const Task& task)
{
    if (task.waitMode == "none")
    {
        return "不等待";
    }
    if (task.waitMode == "timeout")
    {
        return "自定义 " + std::to_string(task.timeoutMs) + "ms（动作：" +
            (task.timeoutAction == "kill" ? "终止" : "继续") + "）";
    }
    return "等待完成";
}

std::string dryRunReport(const Plan& plan)
{
    std::string out;
    out += "运行计划：" + plan.directory + "\n";
    out += "  阶段 " + std::to_string(plan.phases.size()) + " 个，任务 " + std::to_string(plan.taskCount) +
        " 个\n";

    if (!plan.phases.empty())
    {
        out += "  阶段顺序：";
        for (std::size_t i = 0; i < plan.phases.size(); ++i)
        {
            out += plan.phases[i].label + "（" + plan.phases[i].id + "）";
            if (i + 1 < plan.phases.size())
            {
                out += " -> ";
            }
        }
        out += "\n";
    }

    // 部署画面与收尾：这三样决定了「部署时屏幕上写什么、跑完要不要重启」
    if (plan.presentationResolutionX > 0 && plan.presentationResolutionY > 0)
    {
        out += "  部署分辨率：" + std::to_string(plan.presentationResolutionX) + "x" +
            std::to_string(plan.presentationResolutionY) + "\n";
    }
    else
    {
        out += "  部署分辨率：不改（系统默认）\n";
    }
    out += std::string("  已用时间显示：") + (plan.presentationShowElapsed ? "开\n" : "关\n");
    out += std::string("  安装计时显示：") + (plan.presentationShowInstallTimer ? "开\n" : "关\n");
    out += std::string("  系统时间显示：") + (plan.presentationShowSystemTime ? "开\n" : "关\n");
    out += std::string("  快捷键启动：") + (plan.presentationEnableHotkeys ? "开" : "关");
    if (plan.presentationEnableHotkeys)
    {
        out += "（";
        bool first = true;
        for (const auto& hk : plan.presentationHotkeys)
        {
            if (hk.tool.empty() || hk.key.empty())
            {
                continue;
            }
            if (!first)
            {
                out += "、";
            }
            out += hk.key + "→" + (hk.tip.empty() ? hk.tool : hk.tip);
            first = false;
        }
        if (first)
        {
            out += "三格都没填，不注册";
        }
        out += "）";
    }
    out += "\n";
    out += "  部署完成后重启：";
    if (!plan.rebootAfterDeploy)
    {
        out += "不重启\n";
    }
    else if (plan.rebootSilent)
    {
        out += "静默重启\n";
    }
    else
    {
        out += "倒计时重启（" + std::to_string(plan.rebootSeconds) + " 秒，可取消）\n";
    }
    if (!plan.presentationStages.empty())
    {
        out += "  部署文案：\n";
        for (const StageText& stage : plan.presentationStages)
        {
            out += "    " + stage.id + "：" + (stage.title.empty() ? std::string("(标题空)") : stage.title) +
                " / " + (stage.text.empty() ? std::string("(正文空)") : stage.text) + "\n";
        }
    }

    int phaseOrdinal = 0;
    for (const Phase& phase : plan.phases)
    {
        ++phaseOrdinal;

        char header[256] = {};
        std::snprintf(
            header,
            sizeof(header),
            "\n[%d/%zu] %s（%s）  %s — %d 个任务\n",
            phaseOrdinal,
            plan.phases.size(),
            phase.label.c_str(),
            phase.id.c_str(),
            phase.script.c_str(),
            phase.taskCount
        );
        out += header;

        if (phase.tasks.empty())
        {
            out += "      （该阶段没有任务，执行时直接跳过）\n";
            continue;
        }

        int ordinal = 0;
        for (const Task& task : phase.tasks)
        {
            ++ordinal;

            char prefix[64] = {};
            std::snprintf(prefix, sizeof(prefix), "      %d/%d  ", ordinal, phase.taskCount);
            out += prefix;
            out += taskTypeLabel(task.type);
            out += "：" + task.resolvedPath;
            if (task.isCleanupCommand)
            {
                out += "（善后处理）";
            }
            if (task.resolvedFromDriveTable && !task.searchedDrive.empty())
            {
                out += "（经驱动器表解析，命中 " + task.searchedDrive + "）";
            }
            out += "\n";

            out += "            命令：" + task.commandLine + "\n";
            out += "            等待：" + describeWait(task) + "\n";
            out += "            标志：" + task.creationFlagsName + " (" + hex32(task.creationFlags) + ")\n";

            char window[128] = {};
            std::snprintf(
                window,
                sizeof(window),
                "            窗口：%s (wShowWindow=%u)\n",
                task.showWindowName.c_str(),
                static_cast<unsigned>(task.showWindow)
            );
            out += window;
        }
    }

    if (!plan.warnings.empty())
    {
        out += "\n计划生成时的告警：\n";
        for (const std::string& warning : plan.warnings)
        {
            out += "  - " + warning + "\n";
        }
    }

    out += "\n以上为预览（--dry-run）：没有启动任何进程，也没有改动任何文件。\n";
    return out;
}

// ---------------------------------------------------------------- 执行

RunResult execute(const Plan& plan, const Options& options)
{
    RunResult result;
    result.totalTasks = plan.taskCount;

    if (!plan.ok)
    {
        result.error = plan.error;
        return result;
    }

    if (!options.logPath.empty())
    {
        if (!osp::log::openFile(options.logPath))
        {
            result.error = "无法打开日志文件：" + options.logPath + "（" + osp::log::lastError() + "）";
            return result;
        }
    }

    const std::uint64_t startedAt = win7::tickCountMs();
    const osp::win7::OsVersion version = osp::win7::osVersion();

    osp::log::info("osptd 开始执行运行计划：" + plan.planFile);
    osp::log::info(
        "系统：" + osp::win7::describe(version) + "，是否满足最低目标（Win7 SP1）：" +
        (osp::win7::isSupportedTarget(version) ? "是" : "否")
    );
    osp::log::info(
        "阶段 " + std::to_string(plan.phases.size()) + " 个，任务 " + std::to_string(plan.taskCount) +
        " 个，失败即停：" + (options.stopOnError ? "是" : "否")
    );

    // ---- 断点续跑的起点 ----
    // 账本坏了就报错停下：猜不出「做到哪」时继续跑，比停下来更危险。
    Ledger ledger;
    ledger.updatedAt = nowText();
    const std::string statePath =
        options.statePath.empty() ? statePathFor(plan.directory) : options.statePath;
    result.statePath = options.persistState ? statePath : std::string();
    if (options.persistState)
    {
        std::string ledgerError;
        if (loadLedger(statePath, ledger, ledgerError))
        {
            result.resumed = ledger.count() > 0;
            osp::log::info(
                "读到状态账本：" + statePath + "，已完成 " + std::to_string(ledger.count()) +
                " 个任务，状态 " + ledger.status
            );
        }
        else if (!ledgerError.empty())
        {
            result.error = ledgerError;
            if (!options.logPath.empty())
            {
                osp::log::error(ledgerError);
                osp::log::close();
            }
            return result;
        }
        ledger.rebootPending = false;

        // 上一轮已经跑完：不重复执行，也不假装这次做了事
        if (ledger.status == "done" && ledger.count() >= plan.taskCount)
        {
            result.skippedTasks = plan.taskCount;
            result.stateStatus = "done";
            result.ok = true;
            osp::log::info("状态账本显示部署已完成，跳过全部任务");
            if (!options.logPath.empty())
            {
                osp::log::close();
            }
            return result;
        }
    }

    bool aborted = false;
    bool rebootRequested = false;
    int phaseOrdinal = 0;

    for (const Phase& phase : plan.phases)
    {
        ++phaseOrdinal;
        if (aborted)
        {
            break;
        }

        if (options.sink != nullptr)
        {
            options.sink->phaseStart(phase, phaseOrdinal, static_cast<int>(plan.phases.size()));
        }
        osp::log::info(
            "阶段 " + std::to_string(phaseOrdinal) + "/" + std::to_string(plan.phases.size()) + " 开始：" +
            phase.label + "（" + phase.id + "），" + std::to_string(phase.taskCount) + " 个任务"
        );

        int okCount = 0;
        int failedCount = 0;
        int ordinal = 0;
        // 本阶段这次真的执行了几个任务（跳过的已完成任务不算）
        int executedInPhase = 0;

        for (const Task& task : phase.tasks)
        {
            ++ordinal;

            // 断点续跑：上一轮已经做完的任务直接跳过，但不计入「本次执行」
            if (options.persistState && ledger.has(phase.id, task.index))
            {
                ++result.skippedTasks;
                ++okCount;
                continue;
            }

            if (options.sink != nullptr)
            {
                options.sink->taskStart(phase, task, ordinal, phase.taskCount);
            }

            ++executedInPhase;
            const TaskOutcome outcome = runTask(phase, task);
            result.outcomes.push_back(outcome);
            result.executedTasks += 1;

            osp::log::write(
                outcome.ok ? osp::log::Level::Info : osp::log::Level::Error,
                "[" + phase.id + " #" + std::to_string(task.index) + "] " + taskTypeLabel(task.type) + " " +
                    task.commandLine + " -> " + outcome.waitResult + "（" + outcome.message + "，" +
                    std::to_string(outcome.elapsedMs) + "ms" +
                    (outcome.launched ? "，pid=" + std::to_string(outcome.pid) : "") + "）"
            );

            if (outcome.waitResult == "timeout-killed" || outcome.waitResult == "timeout-continued")
            {
                // 两种超时结果都要留证据
                osp::log::warn(
                    "[" + phase.id + " #" + std::to_string(task.index) + "] 超时处理：" + outcome.waitResult +
                    " —— " + outcome.message
                );
            }

            if (options.sink != nullptr)
            {
                options.sink->taskFinish(phase, task, outcome);
            }

            if (outcome.ok)
            {
                ++okCount;
                if (options.persistState)
                {
                    // 粒度是「任务完成」：只有跑成功的任务才记账，失败的不记，
                    // 这样下次登录会重试它，而不是把它当成已完成。
                    ledger.mark(phase.id, task.index);
                    ledger.updatedAt = nowText();
                    std::string saveError;
                    if (!saveLedger(statePath, ledger, saveError))
                    {
                        osp::log::warn("状态账本写不进去：" + saveError);
                    }
                }
            }
            else
            {
                ++failedCount;
                result.failedTasks += 1;
                result.abortedAtPhase = phase.id;
                result.abortedAtIndex = task.index;
                osp::log::error(
                    "任务失败，位置：" + phase.id + " #" + std::to_string(task.index) + "：" + outcome.message
                );

                if (options.stopOnError)
                {
                    aborted = true;
                    break;
                }
            }
        }

        if (options.sink != nullptr)
        {
            options.sink->phaseFinish(phase, okCount, failedCount);
        }
        osp::log::info(
            "阶段结束：" + phase.id + " 成功 " + std::to_string(okCount) + " 个，失败 " +
            std::to_string(failedCount) + " 个"
        );

        // 只有「这次真的干活了」才排重启：续跑时整段跳过的阶段不该把机器再重启一次
        const bool morePhasesLeft = phaseOrdinal < static_cast<int>(plan.phases.size());
        if (!aborted && failedCount == 0 && executedInPhase > 0 && phase.restartAfter && morePhasesLeft)
        {
            // SC 用 ScRestart.exe 在阶段之间重启；我们记住断点，交给下次登录续跑
            if (options.persistState)
            {
                ledger.status = "running";
                ledger.rebootPending = true;
                ledger.updatedAt = nowText();
                std::string saveError;
                if (!saveLedger(statePath, ledger, saveError))
                {
                    result.error = "状态账本写不进去，无法安全重启：" + saveError;
                    result.failedTasks += 1;
                    aborted = true;
                    break;
                }
            }
            rebootRequested = true;
            osp::log::info("阶段 " + phase.id + " 标记了 restartAfter：安排重启，重启后从断点继续");
            if (options.reboot)
            {
                std::string rebootError;
                if (!options.reboot(rebootError))
                {
                    result.error = "重启失败：" + rebootError;
                    result.failedTasks += 1;
                    aborted = true;
                }
            }
            break;
        }
    }

    if (aborted)
    {
        // M5 的中止语义：停干净 + 留下可追溯的反序清单。
        // 真正的「撤销」需要宪章明确各任务类型的可逆性（见 §8 M5 待定项），
        // 这里不假装回滚已经发生。
        for (auto it = result.outcomes.rbegin(); it != result.outcomes.rend(); ++it)
        {
            result.rollbackRecord.push_back(
                "[" + it->phase + " #" + std::to_string(it->index) + "] " + it->commandLine + " -> " +
                it->waitResult
            );
        }
        osp::log::error(
            "执行已中止：阶段 " + result.abortedAtPhase + " #" + std::to_string(result.abortedAtIndex) +
            " 失败，后续任务与阶段未执行"
        );
        osp::log::info(
            "已执行任务反序清单（共 " + std::to_string(result.rollbackRecord.size()) + " 条）已写入报告与日志"
        );
    }

    result.elapsedMs = win7::tickCountMs() - startedAt;
    result.rebootRequested = rebootRequested;
    result.ok = (result.failedTasks == 0) && !rebootRequested;

    if (options.persistState)
    {
        if (result.ok)
        {
            ledger.status = "done";
            ledger.rebootPending = false;
        }
        ledger.updatedAt = nowText();
        result.stateStatus = ledger.status;
        std::string saveError;
        if (!saveLedger(statePath, ledger, saveError))
        {
            // 账本写不进去只降级成告警：任务结果本身已经有日志与报告
            osp::log::warn("状态账本写不进去：" + saveError);
        }
    }

    osp::log::info(
        "osptd 结束：成功 " + std::to_string(result.executedTasks - result.failedTasks) + " 个，失败 " +
        std::to_string(result.failedTasks) + " 个，耗时 " + std::to_string(result.elapsedMs) + "ms"
    );

    if (!options.logPath.empty())
    {
        osp::log::close();
    }
    return result;
}

std::string toJson(const RunResult& result)
{
    using nlohmann::json;

    json root;
    root["schemaVersion"] = 1;
    root["ok"] = result.ok;
    root["error"] = result.error;
    root["totalTasks"] = result.totalTasks;
    root["executedTasks"] = result.executedTasks;
    root["failedTasks"] = result.failedTasks;
    root["abortedAtPhase"] = result.abortedAtPhase;
    root["abortedAtIndex"] = result.abortedAtIndex;
    root["elapsedMs"] = result.elapsedMs;
    root["skippedTasks"] = result.skippedTasks;
    root["resumed"] = result.resumed;
    root["rebootRequested"] = result.rebootRequested;
    root["statePath"] = result.statePath;
    root["stateStatus"] = result.stateStatus;

    json outcomes = json::array();
    for (const TaskOutcome& outcome : result.outcomes)
    {
        json item;
        item["index"] = outcome.index;
        item["phase"] = outcome.phase;
        item["commandLine"] = outcome.commandLine;
        item["launched"] = outcome.launched;
        item["pid"] = outcome.pid;
        item["exitCode"] = outcome.exitCode;
        item["waitResult"] = outcome.waitResult;
        item["elapsedMs"] = outcome.elapsedMs;
        item["ok"] = outcome.ok;
        item["message"] = outcome.message;
        outcomes.push_back(std::move(item));
    }
    root["outcomes"] = std::move(outcomes);
    root["rollbackRecord"] = result.rollbackRecord;

    return root.dump(2) + "\n";
}

} // namespace osp::deploy
