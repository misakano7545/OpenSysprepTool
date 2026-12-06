#include "core/deploy_install.hpp"

#include "core/dism.hpp"
#include "core/runplan.hpp"
#include "core/win7.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace osp::runtime {
namespace {

namespace fs = std::filesystem;

const char kBackslash = 92;

std::string toUtf8(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string utf8(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr
    );
    return utf8;
}

std::string join(const std::string& left, const std::string& right)
{
    if (left.empty())
    {
        return right;
    }
    if (right.empty())
    {
        return left;
    }
    std::string base = left;
    const bool leftSep = base.back() == kBackslash || base.back() == '/';
    const bool rightSep = right.front() == kBackslash || right.front() == '/';
    if (leftSep && rightSep)
    {
        return base + right.substr(1);
    }
    if (leftSep || rightSep)
    {
        return base + right;
    }
    return base + kBackslash + right;
}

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

std::string tempDir()
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = ::GetTempPathW(static_cast<DWORD>(std::size(buffer)), buffer);
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    std::string text = toUtf8(std::wstring(buffer, length));
    while (!text.empty() && (text.back() == kBackslash || text.back() == '/'))
    {
        text.pop_back();
    }
    return text;
}

// 本进程所在目录 —— 部署组件 osptd.exe 默认就在 ospt.exe 旁边。
std::string moduleDir()
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    const fs::path path(toUtf8(std::wstring(buffer, length)));
    const fs::path parent = path.parent_path();
    return parent.empty() ? std::string() : toUtf8(parent.wstring());
}

bool writeTextFile(const std::string& utf8Path, const std::string& text, std::string& error)
{
    const fs::path path = win7::pathFromUtf8(utf8Path);
    std::error_code code;
    if (path.has_parent_path() && !fs::exists(path.parent_path(), code))
    {
        fs::create_directories(path.parent_path(), code);
        if (code)
        {
            error = "建目录失败：" + utf8Path + "（" + code.message() + "）";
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
    out.close();
    if (!out)
    {
        error = "写入中断：" + utf8Path;
        return false;
    }
    return true;
}

bool copyOne(const std::string& from, const std::string& to, std::string& error)
{
    std::error_code code;
    const fs::path target = win7::pathFromUtf8(to);
    if (target.has_parent_path() && !fs::exists(target.parent_path(), code))
    {
        fs::create_directories(target.parent_path(), code);
        if (code)
        {
            error = "建目录失败：" + to + "（" + code.message() + "）";
            return false;
        }
    }
    fs::copy_file(win7::pathFromUtf8(from), target, fs::copy_options::overwrite_existing, code);
    if (code)
    {
        error = "复制失败：" + from + " → " + to + "（" + code.message() + "）";
        return false;
    }
    return true;
}

// 递归复制一个目录，把每个落地的文件都记进 files。
bool copyTree(
    const std::string& from,
    const std::string& to,
    std::vector<InstalledFile>& files,
    std::uint64_t& totalBytes,
    std::string& error
)
{
    std::error_code code;
    for (fs::recursive_directory_iterator it(win7::pathFromUtf8(from), code), end; it != end;
         it.increment(code))
    {
        if (code)
        {
            error = "遍历失败：" + from + "（" + code.message() + "）";
            return false;
        }
        if (!it->is_regular_file(code) || code)
        {
            continue;
        }
        const fs::path relative = fs::relative(it->path(), win7::pathFromUtf8(from), code);
        if (code)
        {
            error = "取相对路径失败：" + toUtf8(it->path().wstring());
            return false;
        }
        const std::string source = toUtf8(it->path().wstring());
        const std::string destination = join(to, toUtf8(relative.wstring()));
        if (!copyOne(source, destination, error))
        {
            return false;
        }
        InstalledFile file;
        file.path = destination;
        file.size = static_cast<std::uint64_t>(it->file_size(code));
        totalBytes += file.size;
        files.push_back(std::move(file));
    }
    return true;
}

// 只取输出前几行：报告里贴一大段没有意义，判定只看能不能跑起来。
std::string firstLines(const std::string& text, std::size_t maxLines)
{
    std::string out;
    std::size_t lines = 0;
    std::size_t begin = 0;
    while (begin < text.size() && lines < maxLines)
    {
        std::size_t end = text.find('\n', begin);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        out.append(text, begin, end - begin);
        out.push_back('\n');
        begin = end + 1;
        ++lines;
    }
    return out;
}

} // namespace

std::string defaultTargetDir(const std::string& subDir)
{
    const std::string root = systemRoot();
    if (root.empty())
    {
        return std::string();
    }
    const std::string sub = subDir.empty() ? std::string("osp") : subDir;
    return join(join(root, "System32"), sub);
}

std::string launcherScript(const std::string& planDir)
{
    // 为什么要有这个启动器，而不是让 unattend 直接调 osptd：
    //   钩子在**通用化之前**就写进应答文件了，而组件是工序 12 才铺的。
    //   一旦封装在工序 8 之后失败，盘上就没有这些文件，而钩子还在。
    //   直接调 osptd 会让目标机首次登录时弹「找不到文件」；包一层脚本就能静默跳过。
    //
    // 为什么带 --resume：这个启动器有两个调用者 —— 首次登录的 FirstLogonCommands，
    // 以及 specialize 阶段登记的「登录时以 SYSTEM 运行」计划任务。目标机在部署中途重启时，
    // 后来那一次要从 state.json 的断点接着跑，而不是把已装好的东西再装一遍。
    std::string script;
    script += "@echo off\r\n";
    script += "rem OpenSysprepTool 部署运行时启动器（工序 12 铺设）\r\n";
    script += "setlocal\r\n";
    script += "set OSPD=%~dp0osptd.exe\r\n";
    script += "set OSPPLAN=" + planDir + "\r\n";
    script += "if not exist \"%OSPD%\" exit /b 0\r\n";
    script += "if not exist \"%OSPPLAN%\\runplan.json\" exit /b 0\r\n";
    script += "\"%OSPD%\" --plan \"%OSPPLAN%\" --resume --allow-reboot "
              "--log \"%OSPPLAN%\\deploy.log\" --report \"%OSPPLAN%\\deploy-report.json\"\r\n";
    script += "set OSPRC=%errorlevel%\r\n";
    // 只有「全部完成」才撤掉登录任务：要求重启（3）和失败（1）都要留着下次再来
    script += "if \"%OSPRC%\"==\"0\" \"%OSPD%\" --unregister --plan \"%OSPPLAN%\"\r\n";
    script += "exit /b %OSPRC%\r\n";
    return script;
}

std::string hookCommandLine(const std::string& subDir)
{
    const std::string sub = subDir.empty() ? std::string("osp") : subDir;
    // %SystemRoot% 在 FirstLogonCommands 里由 cmd 展开，路径含空格也能过（有引号）。
    return "cmd /c \"if exist %SystemRoot%\\System32\\" + sub +
        "\\osp-deploy.cmd call %SystemRoot%\\System32\\" + sub + "\\osp-deploy.cmd\"";
}

InstallResult install(const config::Config& cfg, const InstallOptions& options)
{
    InstallResult result;

    const std::string root = options.systemRoot.empty() ? systemRoot() : options.systemRoot;
    if (root.empty())
    {
        result.error = "推不出 SystemRoot";
        return result;
    }
    result.targetDir =
        join(join(root, "System32"), options.targetSubDir.empty() ? "osp" : options.targetSubDir);

    // 源 osptd.exe：与本进程同目录，或调用方显式指定。
    std::string sourceOsptd = options.osptdPath;
    if (sourceOsptd.empty())
    {
        const std::string dir = moduleDir();
        if (dir.empty())
        {
            result.error = "推不出自身目录，找不到 osptd.exe";
            return result;
        }
        sourceOsptd = join(dir, "osptd.exe");
    }
    std::error_code code;
    if (!fs::exists(win7::pathFromUtf8(sourceOsptd), code) || code)
    {
        result.error = "找不到部署运行时：" + sourceOsptd +
            "（osptd.exe 必须与 ospt.exe 放在同一目录；CHANGELOG 里记着它是独立产物）";
        return result;
    }

    // ---- 先算运行计划，落到暂存目录
    std::string staging = options.stagingDir;
    if (staging.empty())
    {
        const std::string temp = tempDir();
        if (temp.empty())
        {
            result.error = "推不出 %TEMP%，无法暂存运行计划";
            return result;
        }
        staging = join(temp, "osp-deploy-stage");
    }
    {
        std::error_code ec;
        fs::remove_all(win7::pathFromUtf8(staging), ec);
    }

    const runplan::PlanResult plan = runplan::build(cfg, options.drives);
    if (!plan.ok)
    {
        result.error = "运行计划生成失败：" + plan.error;
        return result;
    }
    if (!options.drivesInjected && plan.driveTable.drives.empty())
    {
        result.warnings.push_back(
            "运行计划的盘符表来自本机枚举：铺到别的机器上时路径可能对不上，建议用 --drives 指定目标机的盘符表"
        );
    }

    std::string writeError;
    if (!runplan::writePlanDirectory(plan, staging, writeError))
    {
        result.error = "写运行计划目录失败：" + writeError;
        return result;
    }

    // ---- 铺设
    std::error_code ec;
    fs::create_directories(win7::pathFromUtf8(result.targetDir), ec);
    if (ec)
    {
        result.error = "建目标目录失败：" + result.targetDir + "（" + ec.message() + "）";
        return result;
    }

    result.osptdPath = join(result.targetDir, "osptd.exe");
    if (!copyOne(sourceOsptd, result.osptdPath, writeError))
    {
        result.error = writeError;
        return result;
    }
    {
        InstalledFile file;
        file.path = result.osptdPath;
        file.size = static_cast<std::uint64_t>(fs::file_size(win7::pathFromUtf8(result.osptdPath), ec));
        result.totalBytes += file.size;
        result.files.push_back(std::move(file));
    }

    result.planDir = join(result.targetDir, "run");
    if (!copyTree(staging, result.planDir, result.files, result.totalBytes, writeError))
    {
        result.error = writeError;
        return result;
    }

    result.launcherPath = join(result.targetDir, "osp-deploy.cmd");
    if (!writeTextFile(result.launcherPath, launcherScript(result.planDir), writeError))
    {
        result.error = writeError;
        return result;
    }
    {
        InstalledFile file;
        file.path = result.launcherPath;
        file.size = static_cast<std::uint64_t>(fs::file_size(win7::pathFromUtf8(result.launcherPath), ec));
        result.totalBytes += file.size;
        result.files.push_back(std::move(file));
    }

    // ---- 验：真的跑一次装好的 osptd。只拷文件不算「加载部署组件」。
    if (options.verify)
    {
        const std::string probe = "\"" + result.osptdPath + "\" --version";
        std::uint32_t exitCode = 0;
        std::string output;
        std::string launchError;
        if (!dism::runCommandCaptured(probe, exitCode, output, launchError))
        {
            result.error = "装好的 osptd 起不来：" + launchError;
            return result;
        }
        result.verifyOutput = firstLines(output, 4);
        result.verified = exitCode == 0 && !output.empty();
        if (!result.verified)
        {
            result.error =
                "装好的 osptd 跑不起来（退出码 " + std::to_string(exitCode) + "）：" + firstLines(output, 3);
            return result;
        }
    }

    result.ok = true;
    return result;
}

bool uninstall(const std::string& targetDir, std::string& error)
{
    if (targetDir.empty())
    {
        error = "目标目录为空";
        return false;
    }
    const fs::path dir = win7::pathFromUtf8(targetDir);
    const fs::path parent = dir.parent_path();
    // 只允许删 System32 下的一层子目录：写错一个字符就删到 System32 的风险不能留。
    const std::string parentName = toUtf8(parent.filename().wstring());
    if (parentName != "System32")
    {
        error = "拒绝删除：" + targetDir + " 不在 System32 下的一层子目录里";
        return false;
    }
    std::error_code code;
    fs::remove_all(dir, code);
    if (code)
    {
        error = "删除失败：" + targetDir + "（" + code.message() + "）";
        return false;
    }
    return true;
}

} // namespace osp::runtime
