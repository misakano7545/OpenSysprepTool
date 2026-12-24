#include "core/sysprep.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "core/sysinfo.hpp"
#include "core/dism.hpp"
#include "core/win7.hpp"

namespace osp::sysprep {
namespace {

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

std::string lowerAscii(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::string normalizeRoot(const std::string& path)
{
    std::string out = path;
    while (out.size() > 3 && (out.back() == '\\' || out.back() == '/'))
    {
        out.pop_back();
    }
    return out;
}

// 拼接路径：根以分隔符结尾时不要重复加一个（"C:\\" + "\\Windows" -> "C:\\Windows"）
std::string joinPath(const std::string& root, const std::string& tail)
{
    if (root.empty())
    {
        return tail;
    }
    const bool rootHasSep = (root.back() == '\\' || root.back() == '/');
    const bool tailHasSep = !tail.empty() && (tail.front() == '\\' || tail.front() == '/');
    if (rootHasSep && tailHasSep)
    {
        return root + tail.substr(1);
    }
    if (rootHasSep || tailHasSep)
    {
        return root + tail;
    }
    return root + "\\" + tail;
}

std::uint16_t readU16(const std::vector<std::uint8_t>& data, std::size_t offset)
{
    if (offset + 2 > data.size())
    {
        return 0;
    }
    return static_cast<std::uint16_t>(data[offset] | (data[offset + 1] << 8));
}

std::uint32_t readU32(const std::vector<std::uint8_t>& data, std::size_t offset)
{
    if (offset + 4 > data.size())
    {
        return 0;
    }
    return static_cast<std::uint32_t>(
        data[offset] | (data[offset + 1] << 8) | (data[offset + 2] << 16) | (data[offset + 3] << 24)
    );
}

// 只读 PE 头的头 8 KB 就够，不必把 ntoskrnl.exe 整个读进来。
struct PeVersion
{
    bool ok = false;
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::string error;
};

PeVersion readPeOsVersion(const std::string& utf8Path)
{
    PeVersion result;

    std::ifstream in(osp::win7::pathFromUtf8(utf8Path), std::ios::binary);
    if (!in)
    {
        result.error = "读不到文件";
        return result;
    }
    std::vector<std::uint8_t> head(8 * 1024, 0);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    const std::size_t read = static_cast<std::size_t>(in.gcount());
    in.close();
    head.resize(read);

    if (read < 64 || head[0] != 'M' || head[1] != 'Z')
    {
        result.error = "不是 PE 文件（缺 MZ）";
        return result;
    }

    const std::uint32_t peOffset = readU32(head, 0x3C);
    if (peOffset + 24 > read || head[peOffset] != 'P' || head[peOffset + 1] != 'E')
    {
        result.error = "不是 PE 文件（缺 PE 签名）";
        return result;
    }

    const std::size_t optional = peOffset + 24;
    const std::uint16_t magic = readU16(head, optional);
    if (magic != 0x10B && magic != 0x20B)
    {
        result.error = "PE 可选头 magic 未知";
        return result;
    }

    result.major = readU16(head, optional + 40);
    result.minor = readU16(head, optional + 42);
    result.ok = true;
    return result;
}

// 审核模式下「系统准备工具」界面常驻桌面，它占着 sysprep 的单实例锁：此时再起
// sysprep.exe 只会弹「此应用程序的其他副本已经在运行」并卡在那个模态框上（19045 实测）。
// 有可见窗口的那个就是界面，关掉等同点「取消」；没有窗口的是正在跑的封装，绝不去碰。
std::vector<DWORD> sysprepProcessIds()
{
    std::vector<DWORD> pids;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return pids;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry))
    {
        do
        {
            if (::lstrcmpiW(entry.szExeFile, L"sysprep.exe") == 0)
            {
                pids.push_back(entry.th32ProcessID);
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return pids;
}

struct WindowCloser
{
    const std::vector<DWORD>* pids = nullptr;
    std::size_t closed = 0;
};

BOOL CALLBACK closeVisibleWindow(HWND window, LPARAM param)
{
    auto* closer = reinterpret_cast<WindowCloser*>(param);
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    const bool ours = std::find(closer->pids->begin(), closer->pids->end(), pid) != closer->pids->end();
    if (ours && ::IsWindowVisible(window) && ::GetWindow(window, GW_OWNER) == nullptr)
    {
        ::PostMessageW(window, WM_CLOSE, 0, 0);
        ++closer->closed;
    }
    return TRUE;
}

// 按 Windows 命令行规则给单个参数加引号：反斜杠只在引号前与参数末尾成对。
// sysprep.exe 由 CreateProcess 直接拉起、不经 cmd，这样含空格与末尾反斜杠的
// 路径不会被拆成额外参数。
std::string quoteWindowsArg(const std::string& arg)
{
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (unsigned char ch : arg)
    {
        if (ch == '\\')
        {
            ++backslashes;
            continue;
        }
        if (ch == '"')
        {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
            continue;
        }
        out.append(backslashes, '\\');
        backslashes = 0;
        out.push_back(static_cast<char>(ch));
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

// --unattend 的路径。Windows 路径不能含双引号/控制字符；这两个在命令里会
// 破坏 /unattend:"<file>" 的边界或把命令拆行，直接拒绝而不是转义。
bool isSafeUnattendPath(const std::string& path, std::string& error)
{
    if (path.empty())
    {
        return true;
    }
    for (std::size_t i = 0; i < path.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(path[i]);
        if (ch == '"' || ch < 0x20 || ch == 0x7f)
        {
            char hex[8] = {};
            std::snprintf(hex, sizeof(hex), "%02X", static_cast<unsigned int>(ch));
            error = "--unattend 路径含不安全字符 0x" + std::string(hex) + "（位置 " + std::to_string(i) +
                "）：路径不能包含双引号或控制字符";
            return false;
        }
    }
    return true;
}

} // namespace

std::string sysprepPath()
{
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetWindowsDirectoryW(buffer, MAX_PATH);
    const std::wstring windows =
        (length > 0 && length < MAX_PATH) ? std::wstring(buffer, length) : std::wstring(L"C:\\Windows");

    const std::wstring exe = windows + L"\\System32\\Sysprep\\sysprep.exe";
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, exe.c_str(), static_cast<int>(exe.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, exe.c_str(), static_cast<int>(exe.size()), text.data(), size, nullptr, nullptr
    );
    return text;
}

std::string buildCommandLine(const Options& options, const std::string& program)
{
    // 参数顺序按微软文档的语法行：
    //   Sysprep.exe [/oobe | /audit] [/generalize] [/reboot | /shutdown | /quit]
    //               [/quiet] [/unattend:<file>]
    if (options.nt5)
    {
        // SC 的 NT5 模板（Scpt 字符串：`-quiet -mini -reseal -noreboot` 与
        // `-mini -nosidgen -reseal -noreboot` 两条）：选了「生成新 SID」就不带 -nosidgen。
        std::string line = quoteWindowsArg(program);
        if (options.quiet)
        {
            line += " -quiet";
        }
        line += " -mini";
        if (!options.createNewSid)
        {
            line += " -nosidgen";
        }
        line += " -reseal -noreboot";
        return line;
    }

    std::string line = quoteWindowsArg(program);

    if (options.generalize)
    {
        line += " /generalize";
    }
    line += options.oobe ? " /oobe" : " /audit";

    // 一律 /quit：SC 实测也是 /quit（docs/SC行为对照.md §9.2），且 /shutdown 会在
    // sysprep 返回前开始关机，退出码与 --report 都来不及落盘（Win7 实测）。
    // 收尾写完结果后，由调用方按 afterAction 自己关机/重启。
    line += " /quit";

    if (options.quiet)
    {
        line += " /quiet";
    }
    if (!options.unattendPath.empty())
    {
        line += " /unattend:" + quoteWindowsArg(options.unattendPath);
    }
    return line;
}

Sha2Check checkSha2Support(const std::string& image)
{
    Sha2Check check;

    if (image.empty())
    {
        check.note = "没有给出 --image，无法离线判断目标系统版本；"
                     "Windows 7 目标上安装 SHA-2 签名的驱动前必须确认 KB4474419";
        return check;
    }

    const std::string root = normalizeRoot(image);
    const std::string kernel = joinPath(root, "Windows\\System32\\ntoskrnl.exe");

    const win7::NativeFileInfo kernelProbe = win7::probeFileNative(toWide(kernel));
    if (!kernelProbe.exists)
    {
        check.note = "找不到 " + kernel + "，无法判断目标系统版本（映像未挂载？）";
        check.evidence = kernel;
        return check;
    }

    const PeVersion version = readPeOsVersion(kernel);
    if (!version.ok)
    {
        check.note = "解析 ntoskrnl.exe 失败: " + version.error;
        return check;
    }

    check.checked = true;
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%u.%u", version.major, version.minor);
    check.targetOsVersion = buffer;
    check.targetOsEvidence = kernel + " 的 PE 头 MajorOperatingSystemVersion = " + check.targetOsVersion;

    // 6.1 = Windows 7 / Server 2008 R2；更早的版本也不带 SHA-2 支持
    check.targetIsWindows7 = (version.major < 6) || (version.major == 6 && version.minor <= 1);

    const std::string packagesDir = joinPath(root, "Windows\\servicing\\Packages");

    // 目录枚举同样要避开 WOW64 重定向（镜像里也可能出现 System32 下的路径）
    std::vector<std::string> hits;
    {
        win7::ScopedWow64FsRedirection guard;
        std::error_code ec;
        const std::filesystem::path dir(packagesDir);
        if (std::filesystem::is_directory(dir, ec))
        {
            for (std::filesystem::directory_iterator it(dir, ec), end; it != end; it.increment(ec))
            {
                if (ec)
                {
                    break;
                }
                const std::string name = lowerAscii(toUtf8(it->path().filename()));
                // KB4474419 的独立更新包；累积更新（RollupFix）也会带上它
                if (name.rfind("package_for_kb4474419", 0) == 0 ||
                    name.rfind("package_for_rollupfix", 0) == 0)
                {
                    hits.push_back(toUtf8(it->path()));
                }
            }
        }
        (void)guard.disabled();
    }

    if (hits.empty())
    {
        check.evidence = packagesDir + " 下没有 Package_for_KB4474419* 也没有 Package_for_RollupFix*";
    }
    else
    {
        check.packageFound = true;
        check.evidence =
            hits.front() + (hits.size() > 1 ? "（等 " + std::to_string(hits.size()) + " 个包）" : "");
    }

    if (!check.targetIsWindows7)
    {
        check.ok = true;
        check.note = "目标系统是 " + check.targetOsVersion +
            "，自带 SHA-2 代码签名支持，"
            "不需要 KB4474419";
    }
    else if (check.packageFound)
    {
        check.ok = true;
        check.note = "目标系统是 Windows " + check.targetOsVersion +
            "，已装 KB4474419（或含它的累积更新），可以安装 SHA-2 签名的驱动";
    }
    else
    {
        check.ok = false;
        check.note = "目标系统是 Windows " + check.targetOsVersion +
            "，未发现 KB4474419：2019-08 之后签名的驱动是 SHA-2 签名，"
            "未打该补丁的 Win7 会拒装。请先在目标上安装 KB4474419（需先装 "
            "KB4490628 服务栈更新）";
    }
    return check;
}

// 按 ImageState 决定的封装态：有的只能提示，有的必须拦。
// 单独抽出来是为了能用构造出来的 SysprepInfo 单测 —— plan() 内部那条路径
// 必须真的采集本机状态，谁也没法在测试机上把 ImageState 改成 UNDEPLOYABLE。
void appendSetupStateChecks(const sysinfo::SysprepInfo& info, Report& report)
{
    if (info.phase == "undeployable")
    {
        // 这里**不再**往 blockers 里塞一条：体检那边已经有一条 id="setup-state"
        // 的 critical 项（core/sysinfo 的 setupStateCheck），plan() 会把它翻译成
        // 阻塞项。两边都塞会让同一件事在 blockers 里出现两遍 —— 实测就是这么发现的
        // （verify_prepare.py 报「阻塞项与体检 critical 项」条数不等）。
        //
        // 判定仍然要保留：UNDEPLOYABLE 上 sysprep 一定失败，绝不能落到只给提示的分支。
        // 唯一的后果是这个函数单独调用时不再产阻塞项，所以下面补一句解释性提示。
        report.warnings.push_back(
            "镜像状态不可部署（ImageState=" + info.imageState +
            "）：sysprep 一定失败，阻塞项由体检的 setup-state 项给出"
        );
        return;
    }
    if (info.sysprepPending)
    {
        report.warnings.push_back(
            "此系统已经 generalize 完成，正在等待进入 OOBE（ImageState=" + info.imageState +
            "），再次封装大概率失败；SC 在这里会提示「此系统已经被成功封装，确定继续封装？」"
        );
        return;
    }
    if (info.auditMode)
    {
        report.warnings.push_back(
            "当前处于审核模式（ImageState=" + info.imageState +
            "）：Administrator 已启用、sysprep 界面常驻桌面属正常现象，"
            "这是 OEM 预装态，封装会在该模式下执行"
        );
    }
}

Report plan(const Options& options)
{
    return plan(options, {});
}

Report plan(const Options& options, const std::vector<sysinfo::Check>& injectedChecks)
{
    Report report;
    if (!isSafeUnattendPath(options.unattendPath, report.error))
    {
        return report;
    }
    report.program = sysprepPath();

    if (report.program.empty())
    {
        report.error = "推不出 sysprep.exe 的路径";
        return report;
    }

    // 把默认值在这里统一掉：命令行与步骤必须基于同一份取值，
    // 否则会出现「命令写 /shutdown、步骤写 /quit」这种自相矛盾。
    Options effective = options;
    if (effective.afterAction.empty())
    {
        effective.afterAction = "shutdown";
    }
    if (!effective.nt5 && win7::osVersion().queriedFromNt && win7::osVersion().major == 5)
    {
        effective.nt5 = true;
    }

    report.programExists = win7::probeFileNative(toWide(report.program)).exists;
    if (!report.programExists)
    {
        // 32 位进程 + 64 位系统时，不关重定向会看到 SysWOW64，那里没有 Sysprep 目录
        report.warnings.push_back(
            "找不到 " + report.program +
            "（32 位进程下已关掉 WOW64 重定向再探；"
            "若仍找不到，说明本机确实没有 Sysprep 组件）"
        );
    }

    report.commandLine = buildCommandLine(effective, report.program);

    // 逐个参数列出来，便于逐条核对
    {
        std::string token;
        bool inQuotes = false;
        for (std::size_t i = 0; i <= report.commandLine.size(); ++i)
        {
            const bool atEnd = (i == report.commandLine.size());
            const char ch = atEnd ? ' ' : report.commandLine[i];
            if (ch == '"')
            {
                inQuotes = !inQuotes;
                token.push_back(ch);
                continue;
            }
            if (!atEnd && (ch != ' ' || inQuotes))
            {
                token.push_back(ch);
                continue;
            }
            if (!token.empty())
            {
                report.parameters.push_back(token);
                token.clear();
            }
        }
    }

    report.sha2 = checkSha2Support(options.image);
    if (report.sha2.checked && !report.sha2.ok)
    {
        report.blockers.push_back(report.sha2.note);
    }

    // 体检的 critical 项直接当阻塞项：不再让 --sysprep 和 --checkup 各写一套判断。
    // 只有本机（非离线映像）才查 —— 查的是当前系统的状态。
    if (!injectedChecks.empty())
    {
        report.checks = injectedChecks;
        for (const sysinfo::Check& check : injectedChecks)
        {
            if (check.severity == "critical" && check.detected)
            {
                report.blockers.push_back(
                    check.title + "：" + check.message + "（处理：" + check.resolution + "）"
                );
            }
        }
    }
    else if (options.image.empty())
    {
        const sysinfo::CheckupReport checkup = sysinfo::collect();
        for (const sysinfo::Check* check : sysinfo::blockingChecks(checkup))
        {
            report.blockers.push_back(
                check->title + "：" + check->message + "（处理：" + check->resolution + "）"
            );
        }
        report.checks = checkup.checks;

        // SC 在同一位置会弹「此系统已经被成功封装，确定继续封装？」再让人决定。
        // 只有真的 generalize 完、在等 OOBE 才配这句话；
        // 审核模式（*_RESEAL_TO_AUDIT）是 OEM 预装态，正是该封装的时候，不能报警。
        appendSetupStateChecks(checkup.sysprep, report);
    }

    report.steps.push_back("1. 前置检查      sysprep.exe 存在、目标系统具备 SHA-2 签名支持");
    report.steps.push_back("2. 驱动注入      若本次要注入驱动，必须先完成（dism 或离线 hive）");
    report.steps.push_back("3. 执行封装      " + report.commandLine);
    if (effective.afterAction == "shutdown")
    {
        report.steps.push_back("4. 封装后        关机（收尾后由本工具执行）");
    }
    else if (effective.afterAction == "reboot")
    {
        report.steps.push_back("4. 封装后        重启（收尾后由本工具执行）");
    }
    else
    {
        report.steps.push_back("4. 封装后        停留在当前界面（/quit）");
    }

    if (!effective.mode.empty())
    {
        report.steps.push_back(
            "封装方式：" + effective.mode + "（三种方式的 sysprep 参数相同，区别在封装前的清理动作）"
        );
    }

    if (report.programExists)
    {
        report.ok = true;
    }
    else if (options.image.empty())
    {
        // 本机没有 Sysprep 组件但仍然可以给出命令行：dry-run 只打印
        report.ok = true;
    }

    return report;
}

std::string dryRunReport(const Report& report)
{
    std::string out;
    out += "sysprep 编排\n";
    out +=
        "  程序          : " + report.program + (report.programExists ? "（存在）" : "（**不存在**）") + "\n";

    out += "\n完整命令行\n  " + report.commandLine + "\n";

    out += "\n参数逐条\n";
    for (const std::string& parameter : report.parameters)
    {
        out += "  " + parameter + "\n";
    }

    out += "\n执行步骤（预告，--dry-run 下一条都没执行）\n";
    for (const std::string& step : report.steps)
    {
        out += "  " + step + "\n";
    }

    out += "\nSHA-2 驱动签名支持检查（KB4474419）\n";
    const Sha2Check& sha2 = report.sha2;
    const auto line = [&out](const std::string& key, const std::string& value) {
        out += "  " + key + (key.size() < 16 ? std::string(16 - key.size(), ' ') : std::string()) + ": " +
            value + "\n";
    };
    line("是否已检查", sha2.checked ? "是" : "否");
    if (sha2.checked)
    {
        line("目标系统版本", sha2.targetOsVersion);
        line("版本证据", sha2.targetOsEvidence);
        line("目标是 Win7 系", sha2.targetIsWindows7 ? "是" : "否");
        if (!sha2.evidence.empty())
        {
            line("补丁证据", sha2.evidence);
        }
        line("已具备 SHA-2 支持", sha2.ok ? "是" : "否");
    }
    else
    {
        // 没给 --image 就没有依据，不要把「未判定」印成「否」
        line("判定", "未判定（需要 --image 指向离线目标）");
    }
    if (!sha2.note.empty())
    {
        line("结论", sha2.note);
    }

    if (!report.blockers.empty())
    {
        out += "\n阻塞项（真实执行前必须先解决）\n";
        for (const std::string& blocker : report.blockers)
        {
            out += "  - " + blocker + "\n";
        }
    }

    if (!report.warnings.empty())
    {
        out += "\n告警\n";
        for (const std::string& warning : report.warnings)
        {
            out += "  - " + warning + "\n";
        }
    }

    out += "\n以上为预览（--dry-run）：没有启动 sysprep，没有改动任何设置。\n";
    return out;
}

std::string toJson(const Report& report)
{
    using nlohmann::json;

    json root;
    root["schemaVersion"] = 1;
    root["ok"] = report.ok;
    root["error"] = report.error;
    root["program"] = report.program;
    root["programExists"] = report.programExists;
    root["commandLine"] = report.commandLine;
    root["parameters"] = report.parameters;
    root["steps"] = report.steps;

    json sha2;
    sha2["checked"] = report.sha2.checked;
    sha2["targetIsWindows7"] = report.sha2.targetIsWindows7;
    sha2["targetOsVersion"] = report.sha2.targetOsVersion;
    sha2["targetOsEvidence"] = report.sha2.targetOsEvidence;
    sha2["packageFound"] = report.sha2.packageFound;
    sha2["evidence"] = report.sha2.evidence;
    sha2["ok"] = report.sha2.ok;
    sha2["note"] = report.sha2.note;
    root["sha2"] = std::move(sha2);

    root["blockers"] = report.blockers;

    json checks = json::array();
    for (const sysinfo::Check& check : report.checks)
    {
        checks.push_back({
            {"id", check.id},
            {"severity", check.severity},
            {"title", check.title},
            {"detected", check.detected},
            {"evaluated", check.evaluated},
            {"message", check.message},
            {"resolution", check.resolution},
            {"evidence", check.evidence},
        });
    }
    root["checks"] = std::move(checks);
    root["warnings"] = report.warnings;
    return root.dump(2) + "\n";
}

namespace {

std::string systemRootOr(const std::string& systemRoot)
{
    if (!systemRoot.empty())
    {
        return normalizeRoot(systemRoot);
    }
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetWindowsDirectoryW(buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::string("C:\\Windows");
    }
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
    {
        return std::string("C:\\Windows");
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), text.data(), size, nullptr, nullptr);
    return normalizeRoot(text);
}

} // namespace

std::string successTagPath(const std::string& systemRoot)
{
    // SC 的判定点：环境变量展开后是 %SystemRoot%\System32\Sysprep\Sysprep_succeeded.tag
    return joinPath(systemRootOr(systemRoot), "\\System32\\Sysprep\\Sysprep_succeeded.tag");
}

std::string setupErrLogPath(const std::string& systemRoot)
{
    return joinPath(systemRootOr(systemRoot), "\\System32\\Sysprep\\panther\\setuperr.log");
}

std::string setupActLogPath(const std::string& systemRoot)
{
    // setuperr.log 只在真有 error 级事件时才出现，绝大多数失败里它是空的或不存在；
    // 真正说明「卡在哪一步」的是 setupact.log 的末尾。
    return joinPath(systemRootOr(systemRoot), "\\System32\\Sysprep\\panther\\setupact.log");
}

std::vector<std::string> readTail(const std::string& utf8Path, std::size_t maxLines)
{
    std::vector<std::string> lines;
    if (utf8Path.empty() || maxLines == 0)
    {
        return lines;
    }
    std::ifstream in(std::filesystem::path(toWide(utf8Path)), std::ios::binary);
    if (!in)
    {
        return lines;
    }
    std::string line;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        lines.push_back(line);
        if (lines.size() > maxLines)
        {
            lines.erase(lines.begin());
        }
    }
    return lines;
}

RunResult
run(const Report& report,
    const Options& options,
    bool force,
    const std::string& programOverride,
    const std::string& systemRoot)
{
    RunResult result;
    result.commandLine = report.commandLine;

    if (!isSafeUnattendPath(options.unattendPath, result.error))
    {
        result.blocked = true;
        return result;
    }

    if (!report.ok && report.blockers.empty())
    {
        result.blocked = true;
        result.error = "计划不成立，拒绝执行：" + report.error;
        return result;
    }

    // 有阻塞项就不动手。这是 dry-run 之外的第二道闸：
    // 计划阶段已经算出「现在跑一定失败」，那就别把目标机封坏。
    if (!report.blockers.empty() && !force)
    {
        result.blocked = true;
        result.error =
            "存在 " + std::to_string(report.blockers.size()) + " 项阻塞，未执行；确需强跑请加 --force";
        for (const std::string& item : report.blockers)
        {
            result.notes.push_back("阻塞：" + item);
        }
        return result;
    }

    std::string program = programOverride.empty() ? report.program : programOverride;
    if (program.empty())
    {
        program = sysprepPath();
    }
    if (program.empty())
    {
        result.error = "程序路径为空";
        return result;
    }

    // 命令行按 options 重新拼，程序段用实际程序，
    // 避免「打印的命令」与「实际跑的命令」出现分叉。
    // 启动统一走 dism::runCommand：它处理了 32 位产物在 System32 上被 WOW64
    // 重定向到 SysWOW64 的坑（sysprep.exe 只在 System32 下）。
    Options runOptions = options;
    if (!runOptions.nt5 && win7::osVersion().queriedFromNt && win7::osVersion().major == 5)
    {
        runOptions.nt5 = true;
    }
    std::string line = buildCommandLine(runOptions, program);
    result.commandLine = line;

    // 单实例锁：审核模式常驻的 sysprep 界面不收掉，新起的进程会卡在模态框上不返回。
    const std::vector<DWORD> running = sysprepProcessIds();
    if (!running.empty())
    {
        WindowCloser closer;
        closer.pids = &running;
        ::EnumWindows(closeVisibleWindow, reinterpret_cast<LPARAM>(&closer));
        if (closer.closed > 0)
        {
            result.notes.push_back(
                "已关闭审核模式常驻的 sysprep 界面（" + std::to_string(closer.closed) +
                " 个窗口），它占着单实例锁"
            );
            ::Sleep(500);
        }
        const std::vector<DWORD> leftover = sysprepProcessIds();
        if (!leftover.empty())
        {
            result.blocked = true;
            result.error = "已有 " + std::to_string(leftover.size()) +
                " 个 sysprep.exe 在运行且没有可关闭的界面（正在进行的一次封装），拒绝再起一个："
                "两个实例只会互相挡在单实例锁上";
            return result;
        }
    }

    // 判定只看 tag 在不在，所以上一轮留下的 tag 必须先清掉 ——
    // 留着它，这一轮即便失败也会被读成成功，那是伪造结果，比直接失败更糟。
    // 清不掉就不跑：宁可报错，也不给一个假的 ok。
    result.successTag = successTagPath(systemRoot);
    std::error_code removeError;
    const std::filesystem::path wideTag(toWide(result.successTag));
    if (std::filesystem::exists(wideTag, removeError))
    {
        removeError.clear();
        const bool removed = std::filesystem::remove(wideTag, removeError);
        if (!removed || removeError)
        {
            result.error = "无法删除上一轮遗留的成功标记 " + result.successTag + "（" +
                removeError.message() + "），拒绝执行：留着它会把本次失败读成成功";
            return result;
        }
        result.staleTagRemoved = true;
        result.notes.push_back("已删除上一轮遗留的成功标记 " + result.successTag);
    }
    else if (removeError)
    {
        result.notes.push_back("探测成功标记时出错（" + removeError.message() + "）：" + result.successTag);
    }

    std::uint32_t exitCode = 0;
    std::string launchError;
    result.attempted = true;
    const auto started = std::chrono::steady_clock::now();
    const bool launched = dism::runCommand(line, exitCode, launchError);
    result.elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
            .count();
    if (!launched)
    {
        result.error = launchError;
        return result;
    }
    result.exitCode = static_cast<unsigned long>(exitCode);

    // 结果判定只看文件证据。退出码 0 但没有 tag 是「没有成功」，不是「成功」。
    result.successTagExists = std::filesystem::exists(std::filesystem::path(toWide(result.successTag)));
    result.setuperrLog = setupErrLogPath(systemRoot);
    result.setuperrTail = readTail(result.setuperrLog, 20);
    result.setupactLog = setupActLogPath(systemRoot);
    result.setupactTail = readTail(result.setupactLog, 30);

    if (result.exitCode != 0)
    {
        result.notes.push_back("sysprep 退出码非 0：" + std::to_string(result.exitCode));
    }
    result.notes.push_back("sysprep 耗时 " + std::to_string(result.elapsedMs / 1000) + " 秒");
    if (!result.successTagExists)
    {
        result.notes.push_back(
            "未生成成功标记 " + result.successTag + "；sysprep 未完成系统准备，本次封装按失败处理"
        );
        if (result.setuperrTail.empty() && !result.setupactTail.empty())
        {
            result.notes.push_back("setuperr.log 为空，失败线索看 " + result.setupactLog + " 末几行");
        }
    }
    if (result.successTagExists && result.exitCode == 0)
    {
        result.ok = true;
    }
    return result;
}

std::vector<Step> sequence()
{
    // 顺序、文案、SC 键名三列都能与 docs/SC行为对照.md 第一节逐行对上。
    // status 反映本仓库当前真实状态，不允许写成"打算做"。
    return {
        {1,
         "changeHdc",
         "正在更改IDE控制器为标准模式",
         "HdcChangeing",
         "done",
         "不改写当前控制器（NVMe/AHCI 没有 IDE 模式可切，硬切会丢盘）；改成给临界设备库补"
         "标准存储控制器兜底条目（pci#cc_0106→storahci、pci#cc_0108→stornvme），只增不覆盖"},
        {2,
         "removeDrivers",
         "正在卸载驱动",
         "RemoveDrivers",
         "done",
         "删前记账、删后双向核对：包要真的少，设备树里的问题码不许变多"},
        {3,
         "changeStandardPc",
         "正在更改电源模式",
         "StandardPCChangeing",
         "done",
         "NT6 的 HAL 由 ACPI 提供，没有 Standard PC 可切；改成保证 ACPI 的引导期兜底条目，"
         "NT5 另给 Sysprep.inf 写 UpdateHAL/UpdateUPHAL 两行"},
        {4, "writeUnattend", "正在写入无人值守文件", "WriteUnattend", "done", ""},
        {5,
         "decodeSysprep",
         "正在写入封装文件",
         "Decodesysprep",
         "done",
         "SC 解自家内嵌的 sysprep 组件；本工具核对系统自带的组件、把应答文件随映像落到 "
         "System32\\sysprep，NT5 分支补写 Sysprep.inf"},
        {6,
         "clearDllCache",
         "正在清理DllCache目录",
         "ClearDllcache",
         "done",
         "目录真存在（XP/2003）且开了 --allow-risky-steps 才真清；不存在就报组件存储的账，不动 WinSxS"},
        {7, "systemSettings", "正在进行系统配置", "Systemsettings", "done", ""},
        {8, "runSysprep", "正在系统封装", "RunSysprep", "done", ""},
        {9,
         "setHal",
         "正在处理硬件抽象层",
         "Setpchal",
         "done",
         "不删任何 Enum\\*_HAL 键（实测：管理员删不动，SYSTEM 能删但让 72 个设备变 Unknown）；"
         "改成封装后核对 HAL 仍由 ACPI 提供、设备树问题码没有增加"},
        {10, "loadSrsDrivers", "正在加载磁盘控制器扩展驱动", "LoadsrsDrivers", "done", ""},
        {11,
         "loadMsDrivers",
         "正在调整系统驱动",
         "LoadmsDrivers",
         "done",
         "在线注入驱动包（srs/ 与 vmd/），按目标架构过滤"},
        {12, "addDeployFiles", "正在加载部署组件", "AddDeployfiles", "partial", ""},
        {13, "clearJunkFiles", "正在清理系统临时文件", "ClearJunkfiles", "done", ""},
    };
}

bool performAfterAction(const std::string& afterAction, std::string& error)
{
    if (afterAction == "reboot")
    {
        return win7::requestSystemPowerAction(true, error);
    }
    if (afterAction == "shutdown")
    {
        return win7::requestSystemPowerAction(false, error);
    }
    return true;
}

std::string runResultJson(const RunResult& result)
{
    using nlohmann::json;
    json root;
    root["attempted"] = result.attempted;
    root["blocked"] = result.blocked;
    root["ok"] = result.ok;
    root["exitCode"] = result.exitCode;
    root["elapsedMs"] = result.elapsedMs;
    root["staleTagRemoved"] = result.staleTagRemoved;
    root["commandLine"] = result.commandLine;
    root["error"] = result.error;
    root["successTag"] = result.successTag;
    root["successTagExists"] = result.successTagExists;
    root["setuperrLog"] = result.setuperrLog;
    root["setuperrTail"] = result.setuperrTail;
    root["setupactLog"] = result.setupactLog;
    root["setupactTail"] = result.setupactTail;
    root["notes"] = result.notes;
    return root.dump(2) + "\n";
}

bool validateNotifyUrl(const std::string& url, std::string& error)
{
    error.clear();
    auto startsWithIgnoreCase = [&url](const char* prefix) {
        std::size_t i = 0;
        for (; prefix[i] != '\0'; ++i)
        {
            if (i >= url.size())
            {
                return false;
            }
            char left = url[i];
            char right = prefix[i];
            if (left >= 'A' && left <= 'Z')
            {
                left = static_cast<char>(left - 'A' + 'a');
            }
            if (left != right)
            {
                return false;
            }
        }
        return true;
    };

    std::size_t schemeLength = 0;
    if (startsWithIgnoreCase("http://"))
    {
        schemeLength = 7;
    }
    else if (startsWithIgnoreCase("https://"))
    {
        schemeLength = 8;
    }
    else
    {
        error = "--notify 只接受 http:// 或 https:// 开头的 URL";
        return false;
    }

    // RFC 3986 允许的 URL 字符集；% 后必须跟两位十六进制转义。
    static const std::string kAllowed =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~:/?#[]@!$&'()*+,;=%";
    for (std::size_t i = 0; i < url.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(url[i]);
        if (ch <= 0x20 || ch >= 0x7f || kAllowed.find(static_cast<char>(ch)) == std::string::npos)
        {
            char hex[8] = {};
            std::snprintf(hex, sizeof(hex), "%02X", static_cast<unsigned int>(ch));
            error = "--notify URL 含不允许的字符 0x" + std::string(hex) + "（位置 " + std::to_string(i) +
                "；空格、引号、控制符和非 ASCII 字节一律拒绝，需百分号编码）";
            return false;
        }
        if (ch == '%')
        {
            auto isHex = [](char value) {
                return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f') ||
                    (value >= 'A' && value <= 'F');
            };
            if (i + 2 >= url.size() || !isHex(url[i + 1]) || !isHex(url[i + 2]))
            {
                error = "--notify URL 的 % 转义不完整（位置 " + std::to_string(i) + "）";
                return false;
            }
        }
    }

    const std::size_t authorityEnd = url.find_first_of("/?#", schemeLength);
    const std::string authority = url.substr(
        schemeLength, authorityEnd == std::string::npos ? std::string::npos : authorityEnd - schemeLength
    );
    if (authority.empty())
    {
        error = "--notify URL 缺少主机名";
        return false;
    }
    const std::size_t at = authority.rfind('@');
    const std::string hostPort = at == std::string::npos ? authority : authority.substr(at + 1);
    if (hostPort.empty() || hostPort[0] == ':')
    {
        error = "--notify URL 缺少主机名";
        return false;
    }
    return true;
}

std::string sequenceReport()
{
    const std::vector<Step> steps = sequence();
    std::string out;
    out += "SC 封装工序（" + std::to_string(steps.size()) + " 步，1:1 对标）\n";
    for (const Step& step : steps)
    {
        std::string mark;
        if (step.status == "done")
        {
            mark = "[完成]";
        }
        else if (step.status == "partial")
        {
            mark = "[部分]";
        }
        else if (step.status == "forbidden")
        {
            mark = "[禁止]";
        }
        else
        {
            mark = "[待做]";
        }

        out +=
            "  " + std::to_string(step.index) + ". " + mark + " " + step.title + "  (" + step.scWord + ")\n";
        if (!step.gate.empty())
        {
            out += "        闸门：" + step.gate + "\n";
        }
    }
    return out;
}

} // namespace osp::sysprep
