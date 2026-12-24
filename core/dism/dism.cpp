#include "core/dism.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>

#include <nlohmann/json.hpp>

#include "core/win7.hpp"

namespace osp::dism {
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

std::string extensionOf(const std::filesystem::path& path)
{
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return ext;
}

// 去掉尾部反斜杠（保留 "C:\" 这种根路径）
std::string normalizeImage(const std::string& image)
{
    std::string out = image;
    while (out.size() > 3 && (out.back() == '\\' || out.back() == '/'))
    {
        out.pop_back();
    }
    return out;
}

// 用 Job 对象兜底清理子孙进程。Win7 上若当前进程已在不允许嵌套的 Job 里，
// AssignProcessToJobObject 可能失败 —— 那种情况下仍退化为只终止直接子进程。
HANDLE createChildJob()
{
    return ::CreateJobObjectW(nullptr, nullptr);
}

void assignChildJob(HANDLE job, HANDLE process)
{
    if (job != nullptr)
    {
        ::AssignProcessToJobObject(job, process);
    }
}

void terminateChild(HANDLE job, HANDLE process)
{
    if (job != nullptr)
    {
        ::TerminateJobObject(job, 1);
    }
    ::TerminateProcess(process, 1);
    ::WaitForSingleObject(process, 5000);
}

} // namespace

std::vector<DriverPackage> scan(const std::string& utf8Dir, std::string& error)
{
    std::vector<DriverPackage> packages;
    error.clear();

    if (utf8Dir.empty())
    {
        error = "驱动目录为空";
        return packages;
    }

    const std::filesystem::path root = osp::win7::pathFromUtf8(utf8Dir);
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec))
    {
        error = "驱动目录不存在或不是目录：" + utf8Dir;
        return packages;
    }

    // 递归收集，按目录聚合
    std::vector<std::filesystem::path> files;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec))
    {
        if (ec)
        {
            break;
        }
        std::error_code typeEc;
        if (it->is_regular_file(typeEc))
        {
            files.push_back(it->path());
        }
    }

    // 目录 -> 包
    std::vector<std::pair<std::string, DriverPackage>> byDir;
    const auto packageFor = [&byDir](const std::filesystem::path& dir) -> DriverPackage& {
        const std::string key = toUtf8(dir);
        for (auto& item : byDir)
        {
            if (item.first == key)
            {
                return item.second;
            }
        }
        DriverPackage fresh;
        fresh.dir = key;
        byDir.emplace_back(key, std::move(fresh));
        return byDir.back().second;
    };

    for (const std::filesystem::path& file : files)
    {
        const std::string ext = extensionOf(file);
        DriverPackage& package = packageFor(file.parent_path());
        const std::string name = toUtf8(file.filename());

        if (ext == ".inf")
        {
            package.infFiles.push_back(name);
        }
        else if (ext == ".sys")
        {
            package.sysFiles.push_back(name);
        }
        else if (ext == ".cat")
        {
            package.catFiles.push_back(name);
        }
        else
        {
            package.otherFiles.push_back(name);
        }
    }

    for (auto& item : byDir)
    {
        DriverPackage& package = item.second;
        if (!package.hasInf())
        {
            continue; // 模式 A 只认含 .inf 的目录
        }
        std::sort(package.infFiles.begin(), package.infFiles.end());
        std::sort(package.sysFiles.begin(), package.sysFiles.end());
        std::sort(package.catFiles.begin(), package.catFiles.end());
        std::sort(package.otherFiles.begin(), package.otherFiles.end());
        packages.push_back(std::move(package));
    }

    std::sort(packages.begin(), packages.end(), [](const DriverPackage& a, const DriverPackage& b) {
        return a.dir < b.dir;
    });
    return packages;
}

std::string dismPath()
{
    // %SystemRoot% 从系统目录取；取不到退回 C:\Windows
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetWindowsDirectoryW(buffer, MAX_PATH);
    std::wstring windows =
        (length > 0 && length < MAX_PATH) ? std::wstring(buffer, length) : std::wstring(L"C:\\Windows");

    const auto toUtf8Wide = [](const std::wstring& wide) {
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
    };

    // dism.exe 是 64 位专有工具：
    //   官方位置      %SystemRoot%\System32\Dism.exe            <- 64 位本体
    //   同目录下的 Dism\ 只是放 provider DLL 的目录，里面没有 exe
    //   32 位进程不关重定向会看到 %SystemRoot%\SysWOW64\Dism.exe <- 32 位版，管不了 64 位映像
    // 所以这里必须走 probeFileNative（内部关掉重定向），并且优先取 System32 下的那个。
    const std::vector<std::wstring> candidates{
        windows + L"\\System32\\Dism.exe",
        windows + L"\\System32\\Dism\\dism.exe",
    };
    for (const std::wstring& candidate : candidates)
    {
        if (win7::probeFileNative(candidate).exists)
        {
            return toUtf8Wide(candidate);
        }
    }
    return toUtf8Wide(candidates.front());
}

std::string
buildAddDriverCommandLine(const std::string& program, const std::string& image, const std::string& infPath)
{
    // 微软文档：dism /image:<挂载点> /add-driver:<inf>
    // 不能带 /recurse：它只对「目录」参数有效，配 .inf 用时 19041 的 dism 直接报
    // 错误 87（2026-12-19 实测）；而且这里已经逐个 .inf 列了命令，不需要递归。
    // 路径一律加引号 —— 驱动目录名带空格是常态。
    std::string line;
    line += '"';
    line += program;
    line += "\" /image:\"";
    line += normalizeImage(image);
    line += "\" /add-driver:\"";
    line += infPath;
    line += '"';
    return line;
}

Plan plan(const std::string& image, const std::string& driverDir)
{
    Plan result;
    result.image = normalizeImage(image);
    result.dismProgram = dismPath();

    if (result.image.empty())
    {
        result.error = "--image 为空";
        return result;
    }

    const win7::NativeFileInfo dismProbe = win7::probeFileNative(toWide(result.dismProgram));
    result.dismExists = dismProbe.exists;
    if (!dismProbe.exists)
    {
        // 不是致命错误：--dry-run 只打印命令行。但真实执行前必须解决。
        result.warnings.push_back("找不到 dism.exe: " + result.dismProgram);
    }

    // 挂载点下能看到 Windows 目录，才像是一个已挂载的 Windows 映像
    const std::string windowsDir = result.image + "\\Windows";
    result.imageLooksLikeWindows = win7::probeFileNative(toWide(windowsDir)).exists;
    if (!result.imageLooksLikeWindows)
    {
        result.warnings.push_back(
            "挂载点下看不到 Windows 目录: " + windowsDir + "（--dry-run 不需要它真实存在）"
        );
    }

    std::string error;
    result.packages = scan(driverDir, error);
    if (!error.empty())
    {
        result.error = error;
        return result;
    }

    if (result.packages.empty())
    {
        result.error = "在 " + driverDir +
            " 下没找到任何含 .inf 的标准驱动包（模式 A 需要 .inf；"
            "裸 .sys + Drv.reg/Drv.pesrs 请用 --srs）";
        return result;
    }

    for (const DriverPackage& package : result.packages)
    {
        if (package.sysFiles.empty())
        {
            result.warnings.push_back("驱动包只有 .inf 没有 .sys: " + package.dir);
        }
        if (package.catFiles.empty())
        {
            result.warnings.push_back(
                "驱动包没有 .cat 签名目录（Win7 上用未签名驱动会失败）: " + package.dir
            );
        }

        for (const std::string& inf : package.infFiles)
        {
            const std::string infPath = package.dir + "\\" + inf;
            Command command;
            command.infPath = infPath;
            command.commandLine = buildAddDriverCommandLine(result.dismProgram, result.image, infPath);
            result.commands.push_back(std::move(command));
        }
    }

    result.ok = true;
    return result;
}

std::string dryRunReport(const Plan& plan)
{
    std::string out;
    out += "模式 A：标准驱动包注入（dism /add-driver）\n";
    out += "  挂载点        : " + plan.image + "\n";
    out += "  驱动目录      : " + std::to_string(plan.packages.size()) + " 个包\n";
    out += "  dism.exe      : " + plan.dismProgram + (plan.dismExists ? "（存在）" : "（**不存在**）") + "\n";
    out += "  挂载点有 Windows 目录: " + std::string(plan.imageLooksLikeWindows ? "是" : "否") + "\n";
    out += "  实现方式      : CreateProcess 调 dism.exe（不链接 DismApi.dll）\n";

    for (const DriverPackage& package : plan.packages)
    {
        out += "\n驱动包 " + package.dir + "\n";
        out += "  .inf : " + std::to_string(package.infFiles.size()) + " 个";
        for (const std::string& name : package.infFiles)
        {
            out += "  " + name;
        }
        out += "\n";
        out += "  .sys : " + std::to_string(package.sysFiles.size()) + " 个\n";
        out += "  .cat : " + std::to_string(package.catFiles.size()) + " 个\n";
    }

    out += "\n将执行的完整命令行（" + std::to_string(plan.commands.size()) + " 条）\n";
    for (const Command& command : plan.commands)
    {
        out += "  " + command.commandLine + "\n";
    }

    if (!plan.warnings.empty())
    {
        out += "\n告警\n";
        for (const std::string& warning : plan.warnings)
        {
            out += "  - " + warning + "\n";
        }
    }

    out += "\n以上为预览（--dry-run）：没有调用 dism，没有改动挂载点。\n";
    return out;
}

std::string toJson(const Plan& plan)
{
    using nlohmann::json;

    json root;
    root["schemaVersion"] = 1;
    root["mode"] = "A";
    root["ok"] = plan.ok;
    root["error"] = plan.error;
    root["image"] = plan.image;
    root["dismProgram"] = plan.dismProgram;
    root["dismExists"] = plan.dismExists;
    root["imageLooksLikeWindows"] = plan.imageLooksLikeWindows;

    json packages = json::array();
    for (const DriverPackage& package : plan.packages)
    {
        json item;
        item["dir"] = package.dir;
        item["infFiles"] = package.infFiles;
        item["sysFiles"] = package.sysFiles;
        item["catFiles"] = package.catFiles;
        item["otherFiles"] = package.otherFiles;
        packages.push_back(std::move(item));
    }
    root["packages"] = std::move(packages);

    json commands = json::array();
    for (const Command& command : plan.commands)
    {
        json item;
        item["infPath"] = command.infPath;
        item["commandLine"] = command.commandLine;
        commands.push_back(std::move(item));
    }
    root["commands"] = std::move(commands);

    root["warnings"] = plan.warnings;
    return root.dump(2) + "\n";
}

bool runCommand(
    const std::string& commandLine, std::uint32_t& exitCode, std::string& error, std::uint32_t timeoutMs
)
{
    exitCode = 0;
    error.clear();

    std::wstring wide = toWide(commandLine);
    if (wide.empty())
    {
        error = "命令行无法转换为 UTF-16（空串或编码错误）";
        return false;
    }

    std::vector<wchar_t> mutableCommandLine(wide.begin(), wide.end());
    mutableCommandLine.push_back(L'\0');

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;

    HANDLE job = createChildJob();
    PROCESS_INFORMATION process = {};
    // 32 位进程直接写 C:\Windows\System32\<tool>.exe 会被 WOW64 静默重定向到
    // SysWOW64，而 bcdedit / dism / powercfg / net / sfc / wevtutil / vssadmin /
    // taskkill / bitsadmin / fsutil 都是 64 位专有工具，那里根本没有 ——
    // CreateProcess 报 ERROR_FILE_NOT_FOUND(2)。这个 bug 只在 x86 产物上出现，
    // x64 产物没有重定向，所以必须在调用点统一处理，不能靠各调用方自己记得。
    win7::ScopedWow64FsRedirection redirect;
    if (CreateProcessW(
            nullptr,
            mutableCommandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_SUSPENDED,
            nullptr,
            nullptr,
            &startup,
            &process
        ) == 0)
    {
        error = "CreateProcess 失败，GetLastError=" + std::to_string(GetLastError());
        if (job != nullptr)
        {
            ::CloseHandle(job);
        }
        return false;
    }
    assignChildJob(job, process.hProcess);
    if (::ResumeThread(process.hThread) == static_cast<DWORD>(-1))
    {
        error = "ResumeThread 失败，GetLastError=" + std::to_string(GetLastError());
        terminateChild(job, process.hProcess);
        ::CloseHandle(process.hThread);
        ::CloseHandle(process.hProcess);
        if (job != nullptr)
        {
            ::CloseHandle(job);
        }
        return false;
    }

    // 这类工具必须等它跑完 —— 不看退出码就往下走是没有意义的。
    // 但等待必须有上限：dism 等子进程一旦卡死，封装流程不能永远停在这里。
    const DWORD wait =
        ::WaitForSingleObject(process.hProcess, timeoutMs == 0 ? INFINITE : static_cast<DWORD>(timeoutMs));
    const bool timedOut = wait == WAIT_TIMEOUT;
    const bool waitFailed = wait == WAIT_FAILED;
    const DWORD waitError = waitFailed ? ::GetLastError() : 0;
    if (timedOut || waitFailed)
    {
        terminateChild(job, process.hProcess);
    }
    DWORD code = 0;
    ::GetExitCodeProcess(process.hProcess, &code);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    if (job != nullptr)
    {
        ::CloseHandle(job);
    }

    exitCode = code;
    if (timedOut)
    {
        error = "命令执行超时（" + std::to_string(timeoutMs) + " ms），已终止子进程：" + commandLine;
        return false;
    }
    if (waitFailed)
    {
        error = "WaitForSingleObject 失败，GetLastError=" + std::to_string(waitError);
        return false;
    }
    return true;
}

bool runCommandCaptured(
    const std::string& commandLine,
    std::uint32_t& exitCode,
    std::string& output,
    std::string& error,
    std::uint32_t timeoutMs
)
{
    exitCode = 0;
    output.clear();
    error.clear();

    std::wstring wide = toWide(commandLine);
    if (wide.empty())
    {
        error = "命令行无法转换为 UTF-16（空串或编码错误）";
        return false;
    }

    SECURITY_ATTRIBUTES attributes = {};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;

    HANDLE readEnd = nullptr;
    HANDLE writeEnd = nullptr;
    if (CreatePipe(&readEnd, &writeEnd, &attributes, 0) == 0)
    {
        error = "CreatePipe 失败，GetLastError=" + std::to_string(GetLastError());
        return false;
    }
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writeEnd;
    startup.hStdError = writeEnd;

    std::vector<wchar_t> mutableCommandLine(wide.begin(), wide.end());
    mutableCommandLine.push_back(L'\0');

    HANDLE job = createChildJob();
    PROCESS_INFORMATION process = {};
    // 同 runCommand：32 位进程必须关掉 WOW64 重定向才能找到 System32 下的 64 位工具
    win7::ScopedWow64FsRedirection redirect;
    const BOOL created = CreateProcessW(
        nullptr,
        mutableCommandLine.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED,
        nullptr,
        nullptr,
        &startup,
        &process
    );
    // 子进程已持有自己的写端副本，父进程必须关掉才能读到 EOF
    CloseHandle(writeEnd);

    if (created == 0)
    {
        CloseHandle(readEnd);
        if (job != nullptr)
        {
            ::CloseHandle(job);
        }
        error = "CreateProcess 失败，GetLastError=" + std::to_string(GetLastError());
        return false;
    }
    assignChildJob(job, process.hProcess);
    if (::ResumeThread(process.hThread) == static_cast<DWORD>(-1))
    {
        error = "ResumeThread 失败，GetLastError=" + std::to_string(GetLastError());
        terminateChild(job, process.hProcess);
        CloseHandle(readEnd);
        ::CloseHandle(process.hThread);
        ::CloseHandle(process.hProcess);
        if (job != nullptr)
        {
            ::CloseHandle(job);
        }
        return false;
    }

    // 不能像旧实现那样先阻塞 ReadFile 再 Wait：子进程一挂，管道不关，就永久卡死。
    // 改成边等进程边用 PeekNamedPipe 非阻塞地收输出，并给整个等待设截止时间。
    const ULONGLONG startedAt = ::GetTickCount64();
    bool timedOut = false;
    bool waitFailed = false;
    DWORD waitError = 0;
    for (;;)
    {
        for (;;)
        {
            DWORD available = 0;
            if (::PeekNamedPipe(readEnd, nullptr, 0, nullptr, &available, nullptr) == 0 || available == 0)
            {
                break;
            }
            char buffer[4096] = {};
            const DWORD want = available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
            DWORD got = 0;
            if (::ReadFile(readEnd, buffer, want, &got, nullptr) == 0 || got == 0)
            {
                break;
            }
            output.append(buffer, got);
        }

        const DWORD state = ::WaitForSingleObject(process.hProcess, 0);
        if (state == WAIT_OBJECT_0)
        {
            // 进程已退出：把管道里剩下的输出读干净再走
            for (;;)
            {
                DWORD available = 0;
                if (::PeekNamedPipe(readEnd, nullptr, 0, nullptr, &available, nullptr) == 0 || available == 0)
                {
                    break;
                }
                char buffer[4096] = {};
                const DWORD want =
                    available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
                DWORD got = 0;
                if (::ReadFile(readEnd, buffer, want, &got, nullptr) == 0 || got == 0)
                {
                    break;
                }
                output.append(buffer, got);
            }
            break;
        }
        if (state == WAIT_FAILED)
        {
            waitFailed = true;
            waitError = ::GetLastError();
            break;
        }

        DWORD waitSlice = 100;
        if (timeoutMs != 0)
        {
            const ULONGLONG elapsed = ::GetTickCount64() - startedAt;
            if (elapsed >= timeoutMs)
            {
                timedOut = true;
                break;
            }
            const ULONGLONG remaining = timeoutMs - elapsed;
            if (remaining < waitSlice)
            {
                waitSlice = static_cast<DWORD>(remaining);
            }
            if (waitSlice == 0)
            {
                waitSlice = 1;
            }
        }
        const DWORD waited = ::WaitForSingleObject(process.hProcess, waitSlice);
        if (waited == WAIT_FAILED)
        {
            waitFailed = true;
            waitError = ::GetLastError();
            break;
        }
    }

    if (timedOut || waitFailed)
    {
        terminateChild(job, process.hProcess);
    }
    CloseHandle(readEnd);

    DWORD code = 0;
    ::GetExitCodeProcess(process.hProcess, &code);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    if (job != nullptr)
    {
        ::CloseHandle(job);
    }

    exitCode = code;
    if (timedOut)
    {
        error = "命令执行超时（" + std::to_string(timeoutMs) + " ms），已终止子进程：" + commandLine;
        return false;
    }
    if (waitFailed)
    {
        error = "WaitForSingleObject 失败，GetLastError=" + std::to_string(waitError);
        return false;
    }
    return true;
}

} // namespace osp::dism
