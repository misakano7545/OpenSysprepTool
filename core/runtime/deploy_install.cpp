#include "core/deploy_install.hpp"

#include "core/dism.hpp"
#include "core/runplan.hpp"
#include "core/win7.hpp"

#include <windows.h>

#include <bcrypt.h>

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

bool isReparsePoint(const fs::path& path)
{
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

// 暂存目录必须在 %TEMP% 之下（严格子目录），不能是根目录或重解析点。
// remove_all 之前必须过这一关：stagingDir 来自调用方，写错/被改就会删到别处。
bool validateStagingDir(const std::string& staging, const std::string& temp, std::string& error)
{
    if (staging.empty())
    {
        error = "暂存目录为空";
        return false;
    }
    std::error_code ec;
    const fs::path candidate = fs::absolute(win7::pathFromUtf8(staging), ec).lexically_normal();
    const fs::path root = fs::absolute(win7::pathFromUtf8(temp), ec).lexically_normal();
    if (ec)
    {
        error = "无法解析暂存目录路径：" + staging;
        return false;
    }
    if (!candidate.is_absolute() || !root.is_absolute())
    {
        error = "暂存目录必须是绝对路径：" + staging;
        return false;
    }
    const fs::path rootPath = root.parent_path().empty() ? root : root;
    std::string candText = toUtf8(candidate.wstring());
    std::string rootText = toUtf8(rootPath.wstring());
    std::transform(candText.begin(), candText.end(), candText.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    std::transform(rootText.begin(), rootText.end(), rootText.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    while (!rootText.empty() && (rootText.back() == kBackslash || rootText.back() == '/'))
    {
        rootText.pop_back();
    }
    const std::string prefix = rootText + kBackslash;
    if (candText.size() <= prefix.size() || candText.compare(0, prefix.size(), prefix) != 0)
    {
        error = "拒绝使用暂存目录：" + staging + " 不在 %TEMP% 之下";
        return false;
    }
    // 归一化后仍出现 .. 说明越出了根；上面前缀比较已挡住，这里再留一道校验
    for (const auto& part : candidate)
    {
        if (part == L"..")
        {
            error = "拒绝使用含 .. 的暂存目录：" + staging;
            return false;
        }
    }
    if (fs::exists(candidate, ec) && (fs::is_symlink(candidate, ec) || isReparsePoint(candidate)))
    {
        error = "拒绝删除重解析点暂存目录：" + staging;
        return false;
    }
    return true;
}

bool randomStagingSuffix(std::string& out)
{
    unsigned char bytes[8] = {};
    if (::BCryptGenRandom(
            nullptr, bytes, static_cast<ULONG>(sizeof(bytes)), BCRYPT_USE_SYSTEM_PREFERRED_RNG
        ) != 0)
    {
        return false;
    }
    char buffer[17] = {};
    for (std::size_t i = 0; i < sizeof(bytes); ++i)
    {
        std::snprintf(buffer + i * 2, 3, "%02x", static_cast<unsigned int>(bytes[i]));
    }
    out = buffer;
    return true;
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

// 批处理 set 的右侧必须整体包在双引号里，否则路径里的 & | < > ^ 会被当成语法。
// 批处理还会在执行前展开 %VAR%，字面 % 要写成 %%。引号/换行无法安全放进 set，
// 返回 false 由调用方选择安全退化。
bool escapeBatchSetValue(const std::string& value, std::string& out)
{
    out.clear();
    for (unsigned char ch : value)
    {
        if (ch == '"' || ch == '\r' || ch == '\n' || ch == 0)
        {
            return false;
        }
        if (ch == '%')
        {
            out += "%%";
        }
        else
        {
            out.push_back(static_cast<char>(ch));
        }
    }
    return true;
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
    std::string batchPlan;
    if (!escapeBatchSetValue(planDir, batchPlan))
    {
        script += "rem 运行计划路径含无法安全写入批处理的字符，静默退出\r\n";
        script += "exit /b 0\r\n";
        return script;
    }
    script += "setlocal\r\n";
    script += "set \"OSPD=%~dp0osptd.exe\"\r\n";
    script += "set \"OSPPLAN=" + batchPlan + "\"\r\n";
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
    // /d 跳过 AutoRun、/v:off 关闭 ! 展开、/s 按 cmd 规则剥掉最外层引号。
    const std::string script = "%SystemRoot%\\System32\\" + sub + "\\osp-deploy.cmd";
    return "cmd.exe /d /s /v:off /c \"if exist \"" + script + "\" call \"" + script + "\"\"";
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
    const std::string temp = tempDir();
    if (temp.empty())
    {
        result.error = "推不出 %TEMP%，无法暂存运行计划";
        return result;
    }
    std::string staging = options.stagingDir;
    const bool autoStaging = staging.empty();
    if (autoStaging)
    {
        // 不可预测的目录名 + 原子创建：避免共享 %TEMP% 下被预先放置目录/重解析点。
        std::error_code mkec;
        for (int attempt = 0; attempt < 16; ++attempt)
        {
            std::string suffix;
            if (!randomStagingSuffix(suffix))
            {
                result.error = "生成暂存目录随机名失败（BCryptGenRandom）";
                return result;
            }
            const std::string candidate =
                join(temp, "osp-deploy-" + std::to_string(::GetCurrentProcessId()) + "-" + suffix);
            if (fs::create_directory(win7::pathFromUtf8(candidate), mkec))
            {
                staging = candidate;
                break;
            }
            if (mkec && mkec != std::errc::file_exists)
            {
                result.error = "创建暂存目录失败：" + candidate + "（" + mkec.message() + "）";
                return result;
            }
        }
        if (staging.empty())
        {
            result.error = "无法创建唯一的暂存目录";
            return result;
        }
    }
    else
    {
        std::string stagingError;
        if (!validateStagingDir(staging, temp, stagingError))
        {
            result.error = stagingError;
            return result;
        }
        std::error_code ec;
        fs::remove_all(win7::pathFromUtf8(staging), ec);
    }

    // 自动创建的临时目录用完即删；显式指定的目录保持调用方原有语义（不代删）。
    struct StagingGuard
    {
        bool active = false;
        std::string path;
        ~StagingGuard()
        {
            if (!active)
            {
                return;
            }
            std::error_code ec;
            fs::remove_all(win7::pathFromUtf8(path), ec);
        }
    } stagingGuard{autoStaging, staging};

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
