#include "core/hotfix.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

#include "core/dism.hpp"
#include "core/win7.hpp"

namespace osp::hotfix {
namespace {

std::string lowerAscii(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (char ch : text)
    {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::string trimTrailingSeparators(std::string text)
{
    while (text.size() > 3 && (text.back() == '\\' || text.back() == '/'))
    {
        text.pop_back();
    }
    return text;
}

std::string quote(const std::string& value)
{
    return "\"" + value + "\"";
}

} // namespace

const std::vector<std::string>& supportedExtensions()
{
    static const std::vector<std::string> kExtensions{".msu", ".cab", ".exe"};
    return kExtensions;
}

bool isSupportedPackage(const std::string& fileName)
{
    const std::string lower = lowerAscii(fileName);
    for (const std::string& extension : supportedExtensions())
    {
        if (lower.size() > extension.size() &&
            lower.compare(lower.size() - extension.size(), extension.size(), extension) == 0)
        {
            return true;
        }
    }
    return false;
}

ScanResult scanDirectory(const std::string& utf8Dir)
{
    ScanResult result;
    if (utf8Dir.empty())
    {
        result.error = "没有给出补丁目录";
        return result;
    }
    const std::filesystem::path dir = osp::win7::pathFromUtf8(utf8Dir);
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec)
    {
        result.error = "补丁目录不存在：" + utf8Dir;
        return result;
    }
    for (std::filesystem::directory_iterator it(dir, ec), end; it != end; it.increment(ec))
    {
        if (ec)
        {
            result.error = "枚举补丁目录失败：" + utf8Dir;
            return result;
        }
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc) || fileEc)
        {
            continue;
        }
        const std::string name = osp::win7::toUtf8Path(it->path().filename());
        if (!isSupportedPackage(name))
        {
            continue;
        }
        Package package;
        std::error_code absEc;
        const std::filesystem::path absolute = std::filesystem::absolute(it->path(), absEc);
        package.path = osp::win7::toUtf8Path(absEc ? it->path() : absolute);
        package.name = name;
        package.extension = lowerAscii(name.substr(name.size() - 4));
        const std::uintmax_t size = it->file_size(fileEc);
        package.size = fileEc ? 0 : static_cast<std::uint64_t>(size);
        result.packages.push_back(std::move(package));
    }
    std::sort(result.packages.begin(), result.packages.end(), [](const Package& a, const Package& b) {
        return lowerAscii(a.name) < lowerAscii(b.name);
    });
    result.ok = true;
    return result;
}

std::string addPackageCommandLine(
    const std::string& dismProgram, const std::string& imageRoot, const std::string& packagePath
)
{
    const std::string program = quote(dismProgram.empty() ? osp::dism::dismPath() : dismProgram);
    if (imageRoot.empty())
    {
        return program + " /online /add-package /packagepath:" + quote(packagePath);
    }
    return program + " /image:" + quote(trimTrailingSeparators(imageRoot)) +
        " /add-package /packagepath:" + quote(packagePath);
}

std::vector<std::string> restartCommandLines(const std::string& dismProgramUnused)
{
    (void)dismProgramUnused;
    // SC 的两个重启片段：Windows 自带 shutdown 为主；pecmd.exe 是 PE 环境下的兜底。
    return {"\"cmd.exe\" /c shutdown /r /t 0", "\"cmd.exe\" /c pecmd.exe shut r"};
}

Plan build(const std::string& utf8Dir, const std::string& imageRoot)
{
    Plan plan;
    plan.directory = utf8Dir;
    plan.imageRoot = trimTrailingSeparators(imageRoot);
    plan.online = plan.imageRoot.empty();
    plan.dismProgram = osp::dism::dismPath();
    if (plan.dismProgram.empty())
    {
        plan.error = "找不到 dism.exe";
        return plan;
    }
    const ScanResult scanned = scanDirectory(utf8Dir);
    if (!scanned.ok)
    {
        plan.error = scanned.error;
        return plan;
    }
    plan.packages = scanned.packages;
    if (plan.packages.empty())
    {
        plan.warnings.push_back("目录里没有 .msu / .cab / .exe 补丁文件：" + utf8Dir);
    }
    for (const Package& package : plan.packages)
    {
        plan.commands.push_back(addPackageCommandLine(plan.dismProgram, plan.imageRoot, package.path));
    }
    if (!plan.online)
    {
        const std::filesystem::path root = osp::win7::pathFromUtf8(plan.imageRoot);
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec) || ec)
        {
            plan.warnings.push_back("离线映像挂载点不存在：" + plan.imageRoot + "（dism 会自己报错）");
        }
    }
    plan.ok = true;
    return plan;
}

std::string dryRunReport(const Plan& plan)
{
    std::string out;
    out += "补丁安装：" + std::to_string(plan.packages.size()) + " 个补丁（" +
        (plan.online ? std::string("在线 /online") : "离线映像 " + plan.imageRoot) + "）\n";
    out += "  dism: " + plan.dismProgram + "\n";
    for (const std::string& warning : plan.warnings)
    {
        out += "  [警告] " + warning + "\n";
    }
    for (std::size_t i = 0; i < plan.packages.size(); ++i)
    {
        out += "  " + plan.packages[i].name + "（" + std::to_string(plan.packages[i].size) + " 字节）\n";
        out += "    执行  " + plan.commands[i] + "\n";
    }
    if (plan.packages.empty())
    {
        out += "  没有需要安装的补丁\n";
    }
    return out;
}

RunResult install(const Plan& plan)
{
    RunResult result;
    if (!plan.ok)
    {
        result.log.push_back("计划无效：" + plan.error);
        return result;
    }
    for (std::size_t i = 0; i < plan.commands.size(); ++i)
    {
        std::uint32_t exitCode = 0;
        std::string error;
        const bool started = osp::dism::runCommand(plan.commands[i], exitCode, error);
        if (!started)
        {
            result.log.push_back("失败  " + plan.packages[i].name + "：启动 dism 失败：" + error);
            ++result.failed;
            continue;
        }
        if (exitCode == 0)
        {
            result.log.push_back("成功  " + plan.packages[i].name + "（退出码 0）");
            ++result.installed;
        }
        else if (exitCode == 3010 || exitCode == 1641)
        {
            result.log.push_back(
                "成功  " + plan.packages[i].name + "（退出码 " + std::to_string(exitCode) + "，需要重启）"
            );
            ++result.installed;
            result.rebootRequired = true;
        }
        else
        {
            result.log.push_back(
                "失败  " + plan.packages[i].name + "：dism 退出码 " + std::to_string(exitCode)
            );
            ++result.failed;
        }
    }
    result.ok = result.failed == 0;
    return result;
}

} // namespace osp::hotfix
