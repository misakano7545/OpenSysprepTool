#include "core/sysprep_files.hpp"

#include "core/win7.hpp"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace osp::sysprep_files {
namespace {

namespace fs = std::filesystem;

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

std::string systemRootOf(const std::string& override_)
{
    if (!override_.empty())
    {
        return override_;
    }
    wchar_t buffer[MAX_PATH * 2] = {};
    const UINT length = ::GetSystemWindowsDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    return toUtf8(std::wstring(buffer, length));
}

std::string join(const fs::path& left, const std::string& right)
{
    return win7::toUtf8Path(left / win7::pathFromUtf8(right));
}

// 写文件并读回字节数。写进去不等于写成功：配额、只读重定向、被杀软拦下，
// 都出现过「CreateFile 成功但 WriteFile 短写」的情况。
bool writeAndVerify(const std::string& path, const std::string& content, std::string& error)
{
    const fs::path target = win7::pathFromUtf8(path);
    {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "打不开 " + path;
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out)
        {
            error = "写入 " + path + " 中途失败";
            return false;
        }
    }

    std::error_code code;
    const std::uintmax_t size = fs::file_size(target, code);
    if (code)
    {
        error = "读回 " + path + " 失败：" + code.message();
        return false;
    }
    if (size != content.size())
    {
        error = "读回 " + path + " 大小不符：期望 " + std::to_string(content.size()) + "、实际 " +
            std::to_string(size);
        return false;
    }
    return true;
}

} // namespace

std::vector<std::string> requiredComponents(bool nt5)
{
    if (nt5)
    {
        // XP/2003 的 sysprep 组件不在系统里：sysprep.exe + setupcl.exe 都得由封装工具提供。
        return {"sysprep.exe", "setupcl.exe"};
    }
    return {"sysprep.exe"};
}

std::vector<std::string> optionalComponents(bool nt5)
{
    if (nt5)
    {
        return {"factory.exe"};
    }
    // Win7 的 sysprep 目录里带 setuppcl.exe，Vista 起不是必需的；
    // 缺了不影响 sysprep 运行，所以只记 optional。
    return {"setuppcl.exe"};
}

bool isServerProductName(const std::string& productName)
{
    // SC 的两条 Pos 判断（0x8ae7d8 "2003" / 0x8ae7f4 "Server"），
    // 大小写不敏感：ProductName 在不同语言/版本里写法不完全一样。
    std::string lower;
    lower.reserve(productName.size());
    for (char ch : productName)
    {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return lower.find("2003") != std::string::npos || lower.find("server") != std::string::npos;
}

std::string buildSysprepInf(const std::vector<std::string>& halLines)
{
    return buildSysprepInf(halLines, LicenseInfo{});
}

std::string buildSysprepInf(const std::vector<std::string>& halLines, const LicenseInfo& license)
{
    return buildSysprepInf(halLines, license, InfInfo{});
}

std::string
buildSysprepInf(const std::vector<std::string>& halLines, const LicenseInfo& license, const InfInfo& info)
{
    std::string inf;
    inf += "; OpenSysprepTool 生成的 Sysprep.inf（NT5 分支）\r\n";
    inf += "; 这些节名与键名是 XP/2003 的 sysprep 自己认的，不能改名。\r\n";
    inf += "; 节/键取自 SC 的 Sysprep.inf 模板（0x8ae148）。\r\n";
    inf += "\r\n";
    inf += "[Unattended]\r\n";
    inf += "OemSkipEula=Yes\r\n";
    inf += "TargetPath=\\WINDOWS\r\n";
    inf += "DriverSigningPolicy=Ignore\r\n";
    inf += "NonDriverSigningPolicy=Ignore\r\n";
    inf += "OemPreinstall=Yes\r\n";
    inf += "UpdateInstalledDrivers=Yes\r\n";
    for (const std::string& line : halLines)
    {
        inf += line + "\r\n";
    }
    inf += "\r\n";
    inf += "[GuiUnattended]\r\n";
    inf += "OEMSkipRegional=1\r\n";
    inf += "OemSkipWelcome=1\r\n";
    if (info.autoLogon)
    {
        if (info.adminPassword.empty())
        {
            inf += "AdminPassword=*\r\n";
        }
        else
        {
            inf += "AdminPassword=\"" + info.adminPassword + "\"\r\n";
        }
        inf += "AutoLogon=Yes\r\n";
        inf += "AutoLogonCount=" + std::to_string(info.autoLogonCount) + "\r\n";
        inf += "EncryptedAdminPassword=NO\r\n";
    }
    else
    {
        inf += "AdminPassword=*\r\n";
        inf += "AutoLogon=No\r\n";
        inf += "EncryptedAdminPassword=NO\r\n";
    }
    if (!info.timeZone.empty())
    {
        inf += "TimeZone=" + info.timeZone + "\r\n";
    }
    inf += "\r\n";
    inf += "[UserData]\r\n";
    inf += "FullName=" + info.fullName + "\r\n";
    inf += "OrgName=" + info.orgName + "\r\n";
    inf += "ProductKey=" + info.productKey + "\r\n";
    inf += "ComputerName=" + info.computerName + "\r\n";
    inf += "\r\n";
    inf += "[RegionalSettings]\r\n";
    inf += "LanguageGroup=" + std::to_string(info.languageGroup) + "\r\n";
    inf += "\r\n";
    inf += "[Networking]\r\n";
    inf += "InstallDefaultComponents=Yes\r\n";
    inf += "\r\n";
    inf += "[Identification]\r\n";
    if (!info.domain.empty())
    {
        inf += "JoinDomain=" + info.domain + "\r\n";
        inf += "DomainAdmin=" + info.domainUser + "\r\n";
        inf += "DomainAdminPassword=" + info.domainPassword + "\r\n";
    }
    else
    {
        inf +=
            "JoinWorkgroup=" + (info.workgroup.empty() ? std::string("WORKGROUP") : info.workgroup) + "\r\n";
    }
    inf += "\r\n";
    // [LicenseFilePrintData]：只有服务器系统的 sysprep 认这一节（SC 也只在
    // OS 名含 2003/Server 时写）。位置跟 SC 一样，排在 [Sysprep] 之前。
    if (license.applicable)
    {
        inf += "[LicenseFilePrintData]\r\n";
        if (license.perServer)
        {
            inf += "AutoMode=PerServer\r\n";
            inf += "AutoUsers=" + std::to_string(license.maxConnections) + "\r\n";
        }
        else
        {
            inf += "AutoMode=PerSeat\r\n";
        }
        inf += "\r\n";
    }
    inf += "[Sysprep]\r\n";
    // BuildMassStorageSection 让 sysprep 自己去枚举存储控制器，
    // 这正是不需要再手改 IDE 模式的原因；[SysprepMassStorage] 由 sysprep 填。
    inf += "BuildMassStorageSection=Yes\r\n";
    inf += "\r\n";
    inf += "[SysprepMassStorage]\r\n";
    return inf;
}

Result stage(const Options& options)
{
    Result result;
    const std::string root = systemRootOf(options.systemRoot);
    if (root.empty())
    {
        result.ok = false;
        result.verdict = "推不出系统目录，封装文件无处可放";
        return result;
    }

    const fs::path dir = win7::pathFromUtf8(root) / L"System32" / L"sysprep";
    result.dir = win7::toUtf8Path(dir);

    std::error_code code;
    if (!fs::is_directory(dir, code) || code)
    {
        std::error_code createCode;
        if (!fs::create_directories(dir, createCode) || createCode)
        {
            result.ok = false;
            result.verdict = "建目录失败：" + result.dir +
                (createCode ? "（" + createCode.message() + "）" : std::string());
            return result;
        }
        result.log.push_back("新建 " + result.dir);
    }

    for (const std::string& name : requiredComponents(options.nt5))
    {
        std::error_code probeCode;
        if (fs::is_regular_file(dir / win7::pathFromUtf8(name), probeCode) && !probeCode)
        {
            result.present.push_back(name);
        }
        else
        {
            result.missing.push_back(name);
        }
    }
    for (const std::string& name : optionalComponents(options.nt5))
    {
        std::error_code probeCode;
        if (fs::is_regular_file(dir / win7::pathFromUtf8(name), probeCode) && !probeCode)
        {
            result.present.push_back(name + "（可选）");
        }
        else
        {
            result.optional.push_back(name);
        }
    }

    // 应答文件随映像落一份：目标机重封、排障都直接可用。
    if (!options.unattendXml.empty())
    {
        const std::string path = join(dir, options.unattendName);
        std::string error;
        if (writeAndVerify(path, options.unattendXml, error))
        {
            result.written.push_back(path);
            result.log.push_back(
                "写入 " + path + "（读回 " + std::to_string(options.unattendXml.size()) + " 字节）"
            );
        }
        else
        {
            result.log.push_back("失败 " + error);
            result.ok = false;
        }
    }

    // NT5 才有 Sysprep.inf。NT6 上写它不会生效，反而误导用户，所以不做。
    if (options.nt5)
    {
        const std::string path = join(dir, "Sysprep.inf");
        std::string error;
        const std::string inf = buildSysprepInf(options.infHalLines, options.license, options.inf);
        if (writeAndVerify(path, inf, error))
        {
            result.written.push_back(path);
            result.log.push_back("写入 " + path + "（" + std::to_string(inf.size()) + " 字节）");
            // 授权模式这一节写没写、写成什么，必须出现在日志里：
            // 「配了没生效」最典型的形态就是这一行被静默跳过。
            if (options.license.applicable)
            {
                result.log.push_back(
                    options.license.perServer
                        ? "  [LicenseFilePrintData] 每服务器，同时连接数 " +
                            std::to_string(options.license.maxConnections)
                        : std::string("  [LicenseFilePrintData] 每设备或每用户（PerSeat）")
                );
            }
            else
            {
                result.log.push_back(
                    "  [LicenseFilePrintData] 不写：目标不是服务器系统（SC 同样只在 2003/Server 上写这一节）"
                );
            }
        }
        else
        {
            result.log.push_back("失败 " + error);
            result.ok = false;
        }
    }

    if (!result.missing.empty())
    {
        // 这一步的意义就是「在调 sysprep 之前把缺件说清楚」。缺了就该失败，
        // 让工序 8 的 blocker 有据可查，而不是等 sysprep.exe 自己报错。
        result.ok = false;
        std::string list;
        for (const std::string& name : result.missing)
        {
            list += (list.empty() ? "" : "、") + name;
        }
        result.verdict = "sysprep 组件缺 " + list + "（" + result.dir + "）；" +
            (options.nt5 ? "NT5 需要自备 sysprep.exe 与 setupcl.exe，本工具不分发微软文件"
                         : "本机 Sysprep 组件不完整，请先装好");
        return result;
    }

    result.verdict = "封装文件就位：" + std::to_string(result.present.size()) + " 个组件、写入 " +
        std::to_string(result.written.size()) + " 个文件 → " + result.dir;
    if (!result.optional.empty())
    {
        result.verdict += "；可选缺件 " + std::to_string(result.optional.size()) + " 个";
    }
    return result;
}

} // namespace osp::sysprep_files
