#include "core/drvpack.hpp"

#include "core/dism.hpp"
#include "core/win7.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>
#include <utility>

#include "nlohmann/json.hpp"

namespace osp::drvpack {
namespace {

namespace fs = std::filesystem;

const char kBackslash = 92;
constexpr const char* kOnlineMount = "OSPT_ONLINE";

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

std::wstring toWide(const std::string& text)
{
    if (text.empty())
    {
        return std::wstring();
    }
    const int size =
        ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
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

std::string trimTrailingSep(std::string text)
{
    while (text.size() > 3 && (text.back() == kBackslash || text.back() == '/'))
    {
        text.pop_back();
    }
    return text;
}

std::string lowerAscii(std::string text)
{
    for (char& ch : text)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

std::string systemRootDefault()
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const UINT length = ::GetSystemWindowsDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    return toUtf8(std::wstring(buffer, length));
}

// 32 位进程跑在 64 位系统上时，System32 会被重定向到 SysWOW64。
// 驱动必须落到真正的 System32\drivers，所以所有文件操作都要关掉重定向。
struct RedirectGuard
{
    bool disabled = false;
    RedirectGuard()
    {
        PVOID old = nullptr;
        disabled = ::Wow64DisableWow64FsRedirection(&old) != 0;
    }
    ~RedirectGuard()
    {
        if (disabled)
        {
            PVOID old = nullptr;
            ::Wow64RevertWow64FsRedirection(old);
        }
    }
    RedirectGuard(const RedirectGuard&) = delete;
    RedirectGuard& operator=(const RedirectGuard&) = delete;
};

bool is32On64()
{
    BOOL wow = FALSE;
    if (::IsWow64Process(::GetCurrentProcess(), &wow) == 0)
    {
        return false;
    }
    return wow != FALSE;
}

// 调用 System32 下的系统工具（pnputil 等）。32 位进程走 Sysnative。
std::string system32Tool(const std::string& systemRoot, const std::string& name)
{
    if (systemRoot.empty())
    {
        return name;
    }
    if (is32On64())
    {
        return join(systemRoot, join("Sysnative", name));
    }
    return join(systemRoot, join("System32", name));
}

bool fileExists(const std::string& utf8Path)
{
    const fs::path path = win7::pathFromUtf8(utf8Path);
    std::error_code code;
    return fs::is_regular_file(path, code);
}

// 读整个文件；失败返回空。
bool readAll(const std::string& utf8Path, std::string& data)
{
    data.clear();
    const fs::path path = win7::pathFromUtf8(utf8Path);
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    data = std::move(text);
    return true;
}

bool writeAll(const std::string& utf8Path, const std::string& data, std::string& error)
{
    const fs::path path = win7::pathFromUtf8(utf8Path);
    if (path.has_parent_path())
    {
        std::error_code code;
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
        error = "写文件失败：" + utf8Path;
        return false;
    }
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out)
    {
        error = "写文件不完整：" + utf8Path;
        return false;
    }
    return true;
}

bool fileSameContent(const std::string& leftPath, const std::string& rightPath)
{
    std::error_code code;
    const fs::path left = win7::pathFromUtf8(leftPath);
    const fs::path right = win7::pathFromUtf8(rightPath);
    const auto leftSize = fs::file_size(left, code);
    if (code)
    {
        return false;
    }
    const auto rightSize = fs::file_size(right, code);
    if (code || leftSize != rightSize)
    {
        return false;
    }
    std::string leftData;
    std::string rightData;
    if (!readAll(leftPath, leftData) || !readAll(rightPath, rightData))
    {
        return false;
    }
    return leftData == rightData;
}

DWORD regTypeOf(srsinject::RegType type)
{
    switch (type)
    {
    case srsinject::RegType::String:
        return REG_SZ;
    case srsinject::RegType::ExpandString:
        return REG_EXPAND_SZ;
    case srsinject::RegType::Dword:
        return REG_DWORD;
    case srsinject::RegType::Qword:
        return REG_QWORD;
    case srsinject::RegType::MultiString:
        return REG_MULTI_SZ;
    case srsinject::RegType::Binary:
        return REG_BINARY;
    case srsinject::RegType::Deleted:
        return REG_NONE;
    }
    return REG_BINARY;
}

// 字符串型按 UTF-16LE + 结尾 NUL 写入，其余用解析时还原出来的原始字节。
std::vector<std::uint8_t> valueBytes(const srsinject::RegValue& value)
{
    if (value.type == srsinject::RegType::String || value.type == srsinject::RegType::ExpandString ||
        value.type == srsinject::RegType::MultiString)
    {
        if (!value.bytes.empty())
        {
            return value.bytes;
        }
        const std::wstring wide = toWide(value.text);
        std::vector<std::uint8_t> bytes;
        bytes.reserve((wide.size() + 1) * sizeof(wchar_t));
        const auto* raw = reinterpret_cast<const std::uint8_t*>(wide.data());
        bytes.insert(bytes.end(), raw, raw + wide.size() * sizeof(wchar_t));
        bytes.push_back(0);
        bytes.push_back(0);
        return bytes;
    }
    return value.bytes;
}

bool keyExists(const std::string& apiPath)
{
    HKEY root = HKEY_LOCAL_MACHINE;
    const std::wstring wide = toWide(apiPath);
    HKEY key = nullptr;
    const LONG rc = ::RegOpenKeyExW(root, wide.c_str(), 0, KEY_QUERY_VALUE, &key);
    if (rc != ERROR_SUCCESS)
    {
        return false;
    }
    ::RegCloseKey(key);
    return true;
}

std::string stripMountPrefix(const std::string& apiPath)
{
    const std::string prefix = std::string(kOnlineMount) + std::string(1, kBackslash);
    if (apiPath.size() > prefix.size() && apiPath.compare(0, prefix.size(), prefix) == 0)
    {
        return apiPath.substr(prefix.size());
    }
    return apiPath;
}

// 把 "...\ControlSet001\剩下部分" 里的控制集号换掉。
std::string retargetControlSet(const std::string& relative, const std::string& controlSet)
{
    const std::size_t pos = relative.find("ControlSet");
    if (pos == std::string::npos)
    {
        return relative;
    }
    const std::size_t digitsStart = pos + 10;
    std::size_t digitsEnd = digitsStart;
    while (digitsEnd < relative.size() && std::isdigit(static_cast<unsigned char>(relative[digitsEnd])) != 0)
    {
        ++digitsEnd;
    }
    if (digitsEnd == digitsStart)
    {
        return relative;
    }
    return relative.substr(0, digitsStart) + controlSet.substr(10) + relative.substr(digitsEnd);
}

bool registrySetValue(HKEY key, const srsinject::RegValue& value, std::string& error)
{
    const std::wstring name = toWide(value.name);
    if (value.type == srsinject::RegType::Deleted)
    {
        const LONG rc = ::RegDeleteValueW(key, name.c_str());
        if (rc != ERROR_SUCCESS && rc != ERROR_FILE_NOT_FOUND)
        {
            error = "删除值失败：" + value.name + "（rc=" + std::to_string(rc) + "）";
            return false;
        }
        return true;
    }

    const std::vector<std::uint8_t> bytes = valueBytes(value);
    const LONG rc = ::RegSetValueExW(
        key,
        name.c_str(),
        0,
        regTypeOf(value.type),
        bytes.empty() ? nullptr : bytes.data(),
        static_cast<DWORD>(bytes.size())
    );
    if (rc != ERROR_SUCCESS)
    {
        error = "写值失败：" + value.name + "（rc=" + std::to_string(rc) + "）";
        return false;
    }
    return true;
}

bool registryWriteKey(const RegistryOp& op, std::string& error)
{
    const std::wstring path = toWide(op.apiPath);
    HKEY key = nullptr;
    DWORD disposition = 0;
    const LONG rc = ::RegCreateKeyExW(
        HKEY_LOCAL_MACHINE,
        path.c_str(),
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_QUERY_VALUE,
        nullptr,
        &key,
        &disposition
    );
    if (rc != ERROR_SUCCESS)
    {
        const bool denied = rc == ERROR_ACCESS_DENIED;
        error = std::string(denied ? "拒绝访问（需要管理员权限）：" : "建键失败：") + op.displayPath +
            "（rc=" + std::to_string(rc) + "）";
        return false;
    }
    for (const srsinject::RegValue& value : op.values)
    {
        if (!registrySetValue(key, value, error))
        {
            ::RegCloseKey(key);
            error += " @ " + op.displayPath;
            return false;
        }
    }
    ::RegCloseKey(key);
    return true;
}

bool registryKeyReadable(const std::string& apiPath)
{
    const std::wstring path = toWide(apiPath);
    HKEY key = nullptr;
    const LONG rc = ::RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key);
    if (rc != ERROR_SUCCESS)
    {
        return false;
    }
    ::RegCloseKey(key);
    return true;
}

std::vector<std::string> scanInfPackages(const std::string& root, std::vector<std::string>& warnings)
{
    std::vector<std::string> infFiles;
    if (root.empty())
    {
        return infFiles;
    }
    std::error_code code;
    const fs::path base = win7::pathFromUtf8(root);
    if (!fs::is_directory(base, code))
    {
        return infFiles;
    }
    std::string error;
    const std::vector<dism::DriverPackage> packages = dism::scan(root, error);
    if (!error.empty())
    {
        warnings.push_back("扫描标准驱动包：" + error);
        return infFiles;
    }
    for (const dism::DriverPackage& package : packages)
    {
        for (const std::string& name : package.infFiles)
        {
            infFiles.push_back(join(package.dir, name));
        }
    }
    std::sort(infFiles.begin(), infFiles.end());
    return infFiles;
}

std::string quotePath(const std::string& path)
{
    return "\"" + path + "\"";
}

std::string pnputilCommand(const std::string& tool, const std::string& inf, bool modern)
{
    if (modern)
    {
        return quotePath(tool) + " /add-driver " + quotePath(inf) + " /install";
    }
    return quotePath(tool) + " -i -a " + quotePath(inf);
}

bool modernPnputil()
{
    const win7::OsVersion version = win7::osVersion();
    return version.major > 6 || (version.major == 6 && version.minor >= 2);
}

std::uint16_t machineOfArch(TargetArch arch)
{
    switch (arch)
    {
    case TargetArch::X86:
        return 0x014c; // IMAGE_FILE_MACHINE_I386
    case TargetArch::X64:
        return 0x8664; // IMAGE_FILE_MACHINE_AMD64
    case TargetArch::Arm64:
        return 0xaa64; // IMAGE_FILE_MACHINE_ARM64
    case TargetArch::Auto:
        break;
    }
    return 0;
}

// 从服务键的值里取 ImagePath 的最后一段文件名（iaStor.sys）。
std::string imageFileName(const srsinject::RegistryOp& op)
{
    for (const srsinject::RegValue& value : op.values)
    {
        if (value.name != "ImagePath")
        {
            continue;
        }
        std::string text = value.text;
        if (text.empty() && !value.display.empty())
        {
            text = value.display;
        }
        if (text.empty())
        {
            continue;
        }
        const std::size_t pos = text.find_last_of("\\/");
        std::string name = pos == std::string::npos ? text : text.substr(pos + 1);
        while (!name.empty() && (name.back() == '\0' || name.back() == ' '))
        {
            name.pop_back();
        }
        return lowerAscii(name);
    }
    return std::string();
}

// CDD 条目指向哪个服务（找不到返回空）。
std::string serviceFileNameOf(const srsinject::RegistryOp& op)
{
    for (const srsinject::RegValue& value : op.values)
    {
        if (lowerAscii(value.name) == "service")
        {
            return value.text.empty() ? value.display : value.text;
        }
    }
    return std::string();
}

// srs64/（Win7 x64 SRS）的计划：
//   1. srs64/System32/** 按原布局铺到 <SystemRoot>\System32\**
//   2. win7x64srs.reg 里的 CriticalDeviceDatabase 逐条落到现场每个 ControlSet
//   3. Control\Class 的 LowerFilters 默认不写 —— 它们把 iaStorF / IaNVMe 这类过滤驱动
//      挂到 CDROM 与 DiskDrive 类上，而服务键要等 PnP 装包才建得出来。挂一个不存在的
//      过滤器会让整类设备起不来，比不挂危险得多（同一台母盘已经栽过一次 0xc0000359）。
void planSrs64(Plan& plan)
{
    const std::string system32 = join(plan.srs64Root, "System32");
    const std::string store = join(system32, "DriverStore");
    const std::string regPath = join(plan.srs64Root, "win7x64srs.reg");

    std::error_code code;
    if (fs::is_directory(win7::pathFromUtf8(system32), code))
    {
        std::vector<fs::path> files;
        for (fs::recursive_directory_iterator it(win7::pathFromUtf8(system32), code), end; it != end;
             it.increment(code))
        {
            if (code)
            {
                break;
            }
            std::error_code typeCode;
            if (it->is_regular_file(typeCode))
            {
                files.push_back(it->path());
            }
        }
        std::sort(files.begin(), files.end());

        const fs::path storePath = win7::pathFromUtf8(store);
        const std::string tool = system32Tool(plan.systemRoot, "pnputil.exe");
        const bool modern = modernPnputil();

        for (const fs::path& file : files)
        {
            // DriverStore 下的包不能直接拷：FileRepository 的 ACL 只给 SYSTEM，
            // 提权到管理员也是「拒绝访问」（实测）。改成交给 pnputil 装，
            // 由 Windows 自己把包放进 DriverStore 并建好 Services。
            const bool inStore = file.lexically_relative(storePath).string().rfind("..", 0) != 0;
            const std::string ext = lowerAscii(toUtf8(file.extension()));
            if (inStore)
            {
                if (ext == ".inf")
                {
                    PackageCommand command;
                    command.inf = toUtf8(file);
                    command.syntax = modern ? "add-driver" : "legacy";
                    command.commandLine = pnputilCommand(tool, command.inf, modern);
                    plan.packages.push_back(std::move(command));
                    ++plan.srs64InfCount;
                }
                continue;
            }

            srsinject::CopyOp op;
            op.from = toUtf8(file);
            const std::string relative = toUtf8(file.lexically_relative(win7::pathFromUtf8(system32)));
            op.to = join(plan.systemRoot, "System32\\" + relative);
            plan.srs64Bytes += static_cast<std::size_t>(fs::file_size(file, code));
            plan.copies.push_back(std::move(op));
        }
        plan.srs64FileCount = plan.copies.size();
    }

    if (!fileExists(regPath))
    {
        plan.warnings.push_back("srs64/ 里没有 win7x64srs.reg，只铺文件、不绑 CDD：" + regPath);
        return;
    }

    const srsinject::RegFile parsed = srsinject::parseRegFile(regPath);
    if (!parsed.ok)
    {
        plan.warnings.push_back("解析 win7x64srs.reg 失败：" + parsed.error);
        return;
    }

    const std::string hklm = "HKEY_LOCAL_MACHINE\\";
    for (const srsinject::RegKey& key : parsed.keys)
    {
        std::string relative = key.path;
        if (relative.rfind(hklm, 0) == 0)
        {
            relative = relative.substr(hklm.size());
        }
        if (relative.rfind("SYSTEM\\", 0) != 0)
        {
            continue; // 不属于 SYSTEM hive，在线注入无从下手
        }
        if (key.deleted)
        {
            continue;
        }
        if (relative.find("\\Control\\Class\\") != std::string::npos)
        {
            ++plan.srs64ClassSkipped;
            continue;
        }
        if (relative.find("CriticalDeviceDatabase") == std::string::npos)
        {
            continue;
        }

        for (const std::string& controlSet : plan.controlSets)
        {
            RegistryOp op;
            op.apiPath = retargetControlSet(relative, controlSet);
            op.displayPath = "HKLM\\" + op.apiPath;
            op.kind = "cdd";
            const std::size_t pos = op.apiPath.find_last_of('\\');
            op.subject = pos == std::string::npos ? op.apiPath : op.apiPath.substr(pos + 1);
            op.values = key.values;
            op.existed = keyExists(op.apiPath);
            if (op.existed)
            {
                ++plan.srs64CddSkipped;
                continue;
            }
            ++plan.srs64CddKeys;
            plan.regOps.push_back(std::move(op));
        }
    }

    if (plan.srs64ClassSkipped > 0)
    {
        plan.warnings.push_back(
            "srs64 的 " + std::to_string(plan.srs64ClassSkipped) +
            " 条 Control\\Class 过滤器未写：它们依赖 PnP 装包后才存在的过滤驱动，"
            "先挂上去会让整类设备起不来"
        );
    }
}

std::string jsonDump(const nlohmann::json& value)
{
    return value.dump(2) + "\n";
}

} // namespace

const char* setId(Set set)
{
    switch (set)
    {
    case Set::VendorSrs:
        return "vendorSrs";
    case Set::MsSrs:
        return "msSrs";
    case Set::SystemDrivers:
        return "systemDrivers";
    case Set::All:
        break;
    }
    return "all";
}

OsTarget detectOsTarget()
{
    OsTarget target;
    const win7::OsVersion version = win7::osVersion();
    target.major = version.major;
    target.minor = version.minor;
    target.nt5 = version.major == 5;

    if (version.major == 5)
    {
        // 5.1 = XP，5.2 = 2003 / XP x64
        target.name = version.minor == 1 ? "XP" : "2003";
    }
    else if (version.major == 6)
    {
        switch (version.minor)
        {
        case 0:
            target.name = "Vista";
            break;
        case 1:
            target.name = "Win7";
            break;
        case 2:
            target.name = "Win8";
            break;
        case 3:
            target.name = "Win8.1";
            break;
        default:
            target.name = "NT6." + std::to_string(version.minor);
            break;
        }
    }
    else if (version.major == 10)
    {
        // 10.0 同时是 Win10 与 Win11 —— 两者靠 build 分，而驱动包对它们是一样的
        target.name = version.build >= 22000 ? "Win11" : "Win10";
    }
    else
    {
        target.name = "未知";
    }
    return target;
}

const char* archId(TargetArch arch)
{
    switch (arch)
    {
    case TargetArch::X86:
        return "x86";
    case TargetArch::X64:
        return "x64";
    case TargetArch::Arm64:
        return "arm64";
    case TargetArch::Auto:
        break;
    }
    return "auto";
}

TargetArch detectArch()
{
    SYSTEM_INFO info = {};
    ::GetNativeSystemInfo(&info);
    switch (info.wProcessorArchitecture)
    {
    case PROCESSOR_ARCHITECTURE_AMD64:
        return TargetArch::X64;
    case PROCESSOR_ARCHITECTURE_ARM64:
        return TargetArch::Arm64;
    case PROCESSOR_ARCHITECTURE_INTEL:
        return TargetArch::X86;
    default:
        break;
    }
    return TargetArch::X64; // 认不出来就按 64 位处理：宁可少注入，也不要把 32 位驱动塞进 64 位系统
}

std::uint16_t peMachine(const std::string& utf8Path)
{
    std::ifstream in(win7::pathFromUtf8(utf8Path), std::ios::binary);
    if (!in)
    {
        return 0;
    }
    std::vector<std::uint8_t> head(0x400, 0);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    const std::size_t read = static_cast<std::size_t>(in.gcount());
    if (read < 0x40 || head[0] != 'M' || head[1] != 'Z')
    {
        return 0;
    }
    const std::uint32_t peOffset = static_cast<std::uint32_t>(head[0x3c]) |
        (static_cast<std::uint32_t>(head[0x3d]) << 8) | (static_cast<std::uint32_t>(head[0x3e]) << 16) |
        (static_cast<std::uint32_t>(head[0x3f]) << 24);
    if (peOffset + 24 > read || head[peOffset] != 'P' || head[peOffset + 1] != 'E' ||
        head[peOffset + 2] != 0 || head[peOffset + 3] != 0)
    {
        return 0;
    }
    const std::size_t machine = peOffset + 4;
    return static_cast<std::uint16_t>(head[machine] | (head[machine + 1] << 8));
}

std::vector<std::string> liveControlSets()
{
    std::vector<std::string> sets;
    for (int index = 1; index <= 10; ++index)
    {
        char buffer[32] = {};
        std::snprintf(buffer, sizeof(buffer), "SYSTEM\\ControlSet%03d", index);
        if (keyExists(buffer))
        {
            std::snprintf(buffer, sizeof(buffer), "ControlSet%03d", index);
            sets.emplace_back(buffer);
        }
    }
    return sets;
}

Plan plan(
    const std::string& packRoot,
    const std::string& systemRoot,
    const std::vector<std::string>& controlSets,
    TargetArch arch,
    Set set
)
{
    Plan result;
    result.packRoot = trimTrailingSep(packRoot);
    const std::string root = trimTrailingSep(systemRoot.empty() ? systemRootDefault() : systemRoot);
    if (root.empty())
    {
        result.error = "推不出 SystemRoot";
        return result;
    }
    result.systemRoot = root;
    result.driversDir = join(root, "System32\\drivers");
    // srsinject 的 image 参数是「Windows 目录的上一级」，不是盘符。
    // 传 C:\Windows 时两者等价，但不能写死 root.substr(0,2) —— 传别的路径会算错。
    {
        const fs::path windowsPath = win7::pathFromUtf8(root);
        std::string imageRoot = root;
        if (windowsPath.has_parent_path() && lowerAscii(toUtf8(windowsPath.filename())) == "windows")
        {
            imageRoot = trimTrailingSep(toUtf8(windowsPath.parent_path()));
        }
        result.sysDrive = imageRoot;
        result.driversDir = join(join(imageRoot, "Windows"), "System32\\drivers");
        if (lowerAscii(trimTrailingSep(result.driversDir)) != lowerAscii(join(root, "System32\\drivers")))
        {
            result.warnings.push_back(
                "传入的 systemRoot（" + root + "）不是 Windows 目录，实际落点是 " + result.driversDir
            );
        }
    }
    result.controlSets = controlSets.empty() ? liveControlSets() : controlSets;
    if (result.controlSets.empty())
    {
        result.error = "系统里没有任何 ControlSet00x，注册表注入无处落键";
        return result;
    }
    result.arch = arch == TargetArch::Auto ? detectArch() : arch;
    result.set = set;
    result.os = detectOsTarget();
    if (result.packRoot.empty())
    {
        result.error = "驱动包目录为空";
        return result;
    }
    {
        std::error_code code;
        if (!fs::is_directory(win7::pathFromUtf8(result.packRoot), code))
        {
            result.error = "驱动包目录不存在：" + result.packRoot;
            return result;
        }
    }

    // 包根既可以是 OpenSysprepDriver 的根（含 srs/、srs64/、vmd/），也可以直接给 srs/。
    std::error_code code;
    const std::string srsCandidate = join(result.packRoot, "srs");
    const std::string srs64Candidate = join(result.packRoot, "srs64");
    const std::string vmdCandidate = join(result.packRoot, "vmd");
    const bool hasSrs = fs::is_directory(win7::pathFromUtf8(srsCandidate), code);
    const bool hasSrs64 = fs::is_directory(win7::pathFromUtf8(srs64Candidate), code);
    const bool hasVmd = fs::is_directory(win7::pathFromUtf8(vmdCandidate), code);
    // 包根也可能直接就是 srs/ 本身（--srs 那种用法）：此时没有 srs/、srs64/、vmd/ 任何一个子目录。
    const bool srsIsRoot = !hasSrs && !hasSrs64 && !hasVmd;

    // SC 的 SRS 是**两套数据**：厂商 SRS（`SRS Data`）与 MS SRS（`MS SRS Data`），
    // 由 ScSRS.exe 用 `/ms` 分开解。包里它们是同级目录，所以这里按档分别选根。
    const std::string msCandidate = join(hasSrs ? srsCandidate : result.packRoot, "MS");
    const bool hasMs = fs::is_directory(win7::pathFromUtf8(msCandidate), code);
    const std::vector<std::string> skipMs = {"MS"};

    struct SrsRoot
    {
        std::string dir;
        std::vector<std::string> skip;
    };
    std::vector<SrsRoot> roots;

    const bool wantVendor = set == Set::VendorSrs || set == Set::All;
    const bool wantMs = set == Set::MsSrs || set == Set::All;

    // 工序 10 第一趟（厂商）：按目标架构与 NT 版本选包。
    //   x64 且包里有 srs64/ → srs64/（Win7 x64 SRS 切片，全部 amd64）
    //   x86（含 NT5）       → srs/ 里除 MS 以外的厂商目录
    //   x64 但没有 srs64/    → 退回 srs/，只注入其中 amd64 的那几个
    // 选不到包不算失败 —— SC 在同样的位置打的是 No Support |，我们标 Skipped 并写清原因。
    if (wantVendor)
    {
        if (result.arch == TargetArch::X64 && hasSrs64)
        {
            result.srs64Root = srs64Candidate;
            result.useSrs64 = true;
            result.srsChoice = "srs64";
        }
        else if (hasSrs || srsIsRoot)
        {
            const std::string vendorRoot = hasSrs ? srsCandidate : result.packRoot;
            // srs64 里没有 MS 那一套：它是 amd64 切片，MS 是 XP 时代的 i386 集合。
            roots.push_back({vendorRoot, skipMs});
            result.srsRoot = vendorRoot;
            result.srsChoice = "srs";
            if (result.arch == TargetArch::X64)
            {
                result.warnings.push_back("目标 x64 但没有 srs64/：退回 srs/，只注入 amd64 的那几个，"
                                          "i386 的全部跳过（塞进 64 位系统会 0xc0000359）");
            }
            else if (result.os.nt5)
            {
                result.warnings.push_back(
                    "目标是 NT5（" + result.os.name +
                    "）：用的是 srs/ 里的 i386 包，与 SC 的 OS Win7/Win8/Win10 分版不是同一套"
                );
            }
        }
        else
        {
            result.srsUnsupported = true;
            result.warnings.push_back("驱动包里既没有 srs64/ 也没有 srs/：磁盘控制器扩展驱动这一套没有包可用"
            );
        }
    }

    // 工序 10 第二趟（MS）：srs/MS 单独一套。全部是 i386，x64 目标不装
    //（与 srs64 里已有 amd64 等价物这件事并不冲突：MS 那套没有 amd64 版本）。
    if (wantMs)
    {
        if (result.arch != TargetArch::X86)
        {
            result.msUnsupported = true;
            result.warnings.push_back(
                "MS SRS 那一套全是 i386，目标 " + std::string(archId(result.arch)) +
                " 不装（SC 的 MS SRS 也只有 32 位驱动）"
            );
        }
        else if (!hasMs)
        {
            result.msUnsupported = true;
            result.warnings.push_back("驱动包里没有 srs/MS：MS SRS 这一套没有包可用");
        }
        else
        {
            roots.push_back({msCandidate, {}});
            result.msIncluded = true;
            if (result.srsRoot.empty())
            {
                result.srsRoot = msCandidate;
                result.srsChoice = "srs/MS";
            }
        }
    }

    // 标准 INF 包只归工序 11（以及「装全」那一档）。工序 10 的任何一趟都不带它，
    // 否则工序 10 会顺手把 vmd/ 也装掉，两道的分工就糊了。
    if ((set == Set::SystemDrivers || set == Set::All) && hasVmd)
    {
        result.infRoot = vmdCandidate;
    }

    RedirectGuard guard;

    // 注册表绑定式包（srs/ 的厂商目录、srs/MS）：复用 srsinject 的解析与包扫描，
    // 只借它算出来的动作表。厂商与 MS 是两套独立数据，各扫一次，再按目标路径去重合并。
    std::vector<srsinject::Plan> offlinePlans;
    for (const SrsRoot& scan : roots)
    {
        srsinject::Plan offline = srsinject::plan(result.sysDrive, scan.dir, kOnlineMount, scan.skip);
        if (!offline.ok)
        {
            result.warnings.push_back("注册表绑定式的 " + scan.dir + " 没解析出来（" + offline.error + "）");
            continue;
        }
        result.srsRoots.push_back(scan.dir);
        offlinePlans.push_back(std::move(offline));
    }

    const std::vector<std::string> infFiles = scanInfPackages(result.infRoot, result.warnings);

    if (offlinePlans.empty() && infFiles.empty() && !result.useSrs64)
    {
        if (result.srsUnsupported || (result.msUnsupported && roots.empty()))
        {
            // 选包这一步就没选上，交给调用方按 Skipped 处理，不当作错误
            result.warnings.push_back("本次没有可装的注册表绑定式驱动");
            result.ok = true;
            return result;
        }
        result.error = "在 " + result.packRoot + " 下没找到可注入的驱动";
        return result;
    }

    std::set<std::string> serviceNames;
    std::set<std::string> cddSubjects;
    std::set<std::string> copiedTargets;
    std::set<std::string> droppedDrivers;  // 架构不符、被丢弃的 .sys 文件名（小写）
    std::set<std::string> droppedServices; // 因为驱动被丢弃而没有注册的服务

    // 两趟（厂商 / MS）共用这几个集合：同名服务、同一条 CDD、同一个落点只算一次。
    std::set<std::string> keptServices;

    for (const srsinject::Plan& offline : offlinePlans)
    {
        result.packageCount += offline.packages.size();
        for (const srsinject::SrsPackage& package : offline.packages)
        {
            for (const std::string& name : package.serviceNames)
            {
                serviceNames.insert(name);
            }
        }

        const std::uint16_t want = machineOfArch(result.arch);
        for (const srsinject::CopyOp& op : offline.copyOps)
        {
            const std::string key = lowerAscii(op.to);
            if (!copiedTargets.insert(key).second)
            {
                continue;
            }
            if (want != 0)
            {
                const std::uint16_t machine = peMachine(op.from);
                if (machine != 0 && machine != want)
                {
                    const std::size_t pos = op.to.find_last_of("\\/");
                    droppedDrivers.insert(lowerAscii(pos == std::string::npos ? op.to : op.to.substr(pos + 1))
                    );
                    ++result.foreignSysFiles;
                    continue;
                }
            }
            result.copies.push_back(op);
        }

        // srsinject 的动作表挂在 OSPT_ONLINE 下；这里把它落到现场存在的每个 ControlSet。
        const auto append = [&result](const srsinject::RegistryOp& source, const std::string& kind) {
            const std::string relative = stripMountPrefix(source.apiPath);
            for (const std::string& controlSet : result.controlSets)
            {
                RegistryOp op;
                const std::string retargeted = retargetControlSet(relative, controlSet);
                op.apiPath = "SYSTEM\\" + retargeted;
                op.displayPath = "HKLM\\SYSTEM\\" + retargeted;
                op.kind = kind;
                op.subject = source.subject;
                op.values = source.values;
                op.existed = keyExists(op.apiPath);
                if (op.existed)
                {
                    ++result.existingKeys;
                }
                if (kind == "services")
                {
                    ++result.serviceKeys;
                }
                else if (kind == "cdd")
                {
                    ++result.cddKeys;
                }
                result.regOps.push_back(std::move(op));
            }
        };

        for (const srsinject::RegistryOp& op : offline.serviceOps)
        {
            // 服务指向的 .sys 被按架构丢掉了，且目标机本来也没有同名 in-box 驱动：
            // 这条服务不能再注册 —— 注册了就是「boot-start 指向一个不存在的文件」，
            // 64 位机上更惨：同名 32 位文件被装载时直接 0xc0000359（已实测）。
            const std::string image = imageFileName(op);
            if (!image.empty() && droppedDrivers.count(image) != 0 &&
                !fileExists(join(result.driversDir, image)))
            {
                droppedServices.insert(op.subject);
                ++result.foreignServices;
                continue;
            }
            // 本机已有的服务键一律不覆盖：ACPI / isapnp / pciide 这些 in-box 服务
            // 被换成 XP 时代的 Start / Group / ImagePath 就是封装后起不来的原因。
            if (keyExists("SYSTEM\\" + std::string(result.controlSets.front()) + "\\Services\\" + op.subject))
            {
                ++result.existingServicesSkipped;
                continue;
            }
            keptServices.insert(op.subject);
            append(op, "services");
        }
        for (const srsinject::RegistryOp& op : offline.cddOps)
        {
            const std::string service = serviceFileNameOf(op);
            bool serviceKnown = false;
            if (!service.empty())
            {
                serviceKnown = droppedServices.count(service) == 0 &&
                    (keptServices.count(service) != 0 ||
                     keyExists(
                         "SYSTEM\\" + std::string(result.controlSets.front()) + "\\Services\\" + service
                     ));
            }
            if (!service.empty() && !serviceKnown)
            {
                ++result.danglingCddDropped;
                continue;
            }
            append(op, "cdd");
            if (cddSubjects.insert(op.subject).second)
            {
                ++result.cddCount;
            }
        }
        for (const srsinject::RegistryOp& op : offline.otherOps)
        {
            append(op, "other");
        }
        for (const std::string& warning : offline.warnings)
        {
            result.warnings.push_back(warning);
        }
    }
    result.sysFileCount = result.copies.size();

    // ---- srs64/（Win7 x64 SRS）：整棵 System32 树按原布局铺过去，注册表只导 CDD
    if (result.useSrs64)
    {
        planSrs64(result);
    }

    for (const std::string& dropped : droppedServices)
    {
        serviceNames.erase(dropped);
    }
    result.serviceCount = serviceNames.size();

    const std::string tool = system32Tool(root, "pnputil.exe");
    const bool modern = modernPnputil();
    for (const std::string& inf : infFiles)
    {
        PackageCommand command;
        command.inf = inf;
        command.syntax = modern ? "add-driver" : "legacy";
        command.commandLine = pnputilCommand(tool, inf, modern);
        result.packages.push_back(std::move(command));
    }
    result.infPackageCount = result.packages.size();

    result.ok = true;
    return result;
}

std::string toJson(const Plan& plan)
{
    using nlohmann::json;
    json root;
    root["packRoot"] = plan.packRoot;
    root["srsRoot"] = plan.srsRoot;
    root["srs64Root"] = plan.srs64Root;
    root["useSrs64"] = plan.useSrs64;
    root["srs64FileCount"] = plan.srs64FileCount;
    root["srs64Bytes"] = plan.srs64Bytes;
    root["srs64InfCount"] = plan.srs64InfCount;
    root["srs64CddKeys"] = plan.srs64CddKeys;
    root["srs64CddSkipped"] = plan.srs64CddSkipped;
    root["srs64ClassSkipped"] = plan.srs64ClassSkipped;
    root["infRoot"] = plan.infRoot;
    root["sysDrive"] = plan.sysDrive;
    root["driversDir"] = plan.driversDir;
    root["arch"] = archId(plan.arch);
    root["set"] = setId(plan.set);
    root["os"] = plan.os.name;
    root["osVersion"] = std::to_string(plan.os.major) + "." + std::to_string(plan.os.minor);
    root["srsChoice"] = plan.srsChoice;
    root["srsUnsupported"] = plan.srsUnsupported;
    root["foreignSysFiles"] = plan.foreignSysFiles;
    root["foreignServices"] = plan.foreignServices;
    root["existingServicesSkipped"] = plan.existingServicesSkipped;
    root["danglingCddDropped"] = plan.danglingCddDropped;
    root["controlSets"] = plan.controlSets;
    root["packageCount"] = plan.packageCount;
    root["sysFileCount"] = plan.sysFileCount;
    root["serviceCount"] = plan.serviceCount;
    root["serviceKeys"] = plan.serviceKeys;
    root["cddCount"] = plan.cddCount;
    root["cddKeys"] = plan.cddKeys;
    root["infPackageCount"] = plan.infPackageCount;
    root["existingKeys"] = plan.existingKeys;

    json copies = json::array();
    for (const srsinject::CopyOp& op : plan.copies)
    {
        copies.push_back({{"from", op.from}, {"to", op.to}});
    }
    root["copies"] = copies;

    json packages = json::array();
    for (const PackageCommand& command : plan.packages)
    {
        packages.push_back(
            {{"inf", command.inf}, {"commandLine", command.commandLine}, {"syntax", command.syntax}}
        );
    }
    root["packages"] = packages;

    json keys = json::array();
    for (const RegistryOp& op : plan.regOps)
    {
        json values = json::array();
        for (const srsinject::RegValue& value : op.values)
        {
            values.push_back({
                {"name", value.name},
                {"type", srsinject::regTypeId(value.type)},
                {"display", value.display},
            });
        }
        keys.push_back({
            {"path", op.displayPath},
            {"kind", op.kind},
            {"subject", op.subject},
            {"existed", op.existed},
            {"values", values},
        });
    }
    root["registry"] = keys;
    root["warnings"] = plan.warnings;
    return jsonDump(root);
}

std::string dryRunReport(const Plan& plan)
{
    std::string out;
    out += "驱动包：" + plan.packRoot + "\n";
    out += "  注册表绑定式 srs/：" + (plan.srsRoot.empty() ? std::string("（无）") : plan.srsRoot) + "\n";
    if (!plan.srs64Root.empty())
    {
        out += "  Win7 x64 SRS srs64/：" + plan.srs64Root +
            (plan.useSrs64 ? "（本次使用）" : "（目标不是 x64，未使用）") + "\n";
    }
    out += "  标准 INF 包 vmd/：" + (plan.infRoot.empty() ? std::string("（无）") : plan.infRoot) + "\n";
    out += "目标系统：" + plan.sysDrive + "（驱动目录 " + plan.driversDir + "，架构 " + archId(plan.arch) +
        "）\n";
    std::string sets;
    for (const std::string& controlSet : plan.controlSets)
    {
        sets += (sets.empty() ? "" : ", ") + controlSet;
    }
    out += "控制集：" + sets + "\n";
    if (plan.useSrs64)
    {
        out += "srs64 铺设：" + std::to_string(plan.srs64FileCount) + " 个文件 / " +
            std::to_string(plan.srs64Bytes / 1024ULL) + " KB → " + join(plan.systemRoot, "System32") + "\n";
        out += "srs64 驱动包：" + std::to_string(plan.srs64InfCount) +
            " 个 INF 交给 pnputil（DriverStore 的 ACL 只给 SYSTEM，直接拷会被拒）\n";
        out += "srs64 CDD：写 " + std::to_string(plan.srs64CddKeys) + " 条（目标已有、跳过 " +
            std::to_string(plan.srs64CddSkipped) + " 条；Class 过滤器跳过 " +
            std::to_string(plan.srs64ClassSkipped) + " 条）\n";
    }
    if (plan.foreignSysFiles > 0)
    {
        out += "架构不符被跳过：" + std::to_string(plan.foreignSysFiles) + " 个 .sys、" +
            std::to_string(plan.foreignServices) + " 个服务（" + archId(plan.arch) + " 目标）\n";
    }
    out += "srs/ 包 / 文件 / 服务 / CDD：" + std::to_string(plan.packageCount) + " / " +
        std::to_string(plan.sysFileCount) + " / " + std::to_string(plan.serviceCount) + " / " +
        std::to_string(plan.cddCount) + "\n";
    out += "注册表写入：服务键 " + std::to_string(plan.serviceKeys) + " 条、CDD 键 " +
        std::to_string(plan.cddKeys) + " 条\n";
    if (plan.existingServicesSkipped > 0)
    {
        out += "已存在、不覆盖的服务键：" + std::to_string(plan.existingServicesSkipped) + " 条\n";
    }
    if (plan.danglingCddDropped > 0)
    {
        out += "指向不存在服务、被丢弃的 CDD：" + std::to_string(plan.danglingCddDropped) + " 条\n";
    }
    out += "标准 INF 包：" + std::to_string(plan.infPackageCount) + " 个\n";
    for (const PackageCommand& command : plan.packages)
    {
        out += "  " + command.commandLine + "\n";
    }
    for (const std::string& warning : plan.warnings)
    {
        out += "  警告：" + warning + "\n";
    }
    return out;
}

Result apply(const Plan& plan)
{
    Result result;
    if (!plan.ok)
    {
        result.error = "计划不成立，拒绝执行";
        return result;
    }

    RedirectGuard guard;

    // ---- 1. .sys 落地
    for (const srsinject::CopyOp& op : plan.copies)
    {
        if (fileExists(op.to) && fileSameContent(op.from, op.to))
        {
            ++result.unchanged;
            continue;
        }
        std::string data;
        if (!readAll(op.from, data))
        {
            result.error = "读不到源文件：" + op.from;
            return result;
        }
        std::string error;
        if (!writeAll(op.to, data, error))
        {
            result.error = error;
            return result;
        }
        ++result.copied;
        result.log.push_back(
            "复制 " + op.from + " → " + op.to + "（" + std::to_string(data.size()) + " 字节）"
        );
    }

    // ---- 2. 驱动包（pnputil）（装不上只记警告：目标机没有这类设备是正常情况）
    for (const PackageCommand& command : plan.packages)
    {
        std::uint32_t code = 0;
        std::string output;
        std::string error;
        if (!dism::runCommandCaptured(command.commandLine, code, output, error))
        {
            result.warnings.push_back("pnputil 启动失败：" + command.inf + "（" + error + "）");
            ++result.packagesFailed;
            continue;
        }
        if (code != 0)
        {
            result.warnings.push_back("pnputil 返回 " + std::to_string(code) + "：" + command.inf);
            ++result.packagesFailed;
            continue;
        }
        ++result.packagesAdded;
        result.log.push_back("pnputil 装入 " + command.inf);
    }

    // ---- 3. 注册表（CDD 绑定）
    // srs64 的 CDD 靠 DriverPackageId 指向 DriverStore 里的包；包一个都没装进去，
    // 这些绑定就是悬空的，写了只会把设备指到不存在的服务上。
    const bool skipBinding = plan.useSrs64 && !plan.packages.empty() && result.packagesAdded == 0;
    if (skipBinding)
    {
        result.warnings.push_back("srs64 的驱动包一个都没装进 DriverStore，跳过全部 CDD 绑定");
    }
    for (const RegistryOp& op : plan.regOps)
    {
        if (skipBinding)
        {
            break;
        }
        std::string error;
        if (!registryWriteKey(op, error))
        {
            result.error = error;
            return result;
        }
        if (op.kind == "services")
        {
            ++result.servicesWritten;
        }
        else if (op.kind == "cdd")
        {
            ++result.cddWritten;
        }
        result.log.push_back(
            std::string(op.existed ? "覆盖 " : "新建 ") + op.displayPath + "（" +
            std::to_string(op.values.size()) + " 个值）"
        );
    }

    // ---- 4. 读回校验
    std::size_t serviceOk = 0;
    std::size_t serviceTotal = 0;
    std::size_t cddOk = 0;
    std::size_t cddTotal = 0;
    for (const RegistryOp& op : plan.regOps)
    {
        if (op.kind == "services")
        {
            ++serviceTotal;
            if (registryKeyReadable(op.apiPath))
            {
                ++serviceOk;
            }
        }
        else if (op.kind == "cdd")
        {
            ++cddTotal;
            if (registryKeyReadable(op.apiPath))
            {
                ++cddOk;
            }
        }
    }
    std::size_t filesOk = 0;
    for (const srsinject::CopyOp& op : plan.copies)
    {
        if (fileExists(op.to))
        {
            ++filesOk;
        }
    }

    result.verifySummary = "服务键 " + std::to_string(serviceOk) + "/" + std::to_string(serviceTotal) +
        " 可读、CDD 键 " + std::to_string(cddOk) + "/" + std::to_string(cddTotal) + " 可读、.sys " +
        std::to_string(filesOk) + "/" + std::to_string(plan.copies.size()) + " 就位";

    const bool registryComplete = serviceOk == serviceTotal && cddOk == cddTotal;
    const bool filesComplete = filesOk == plan.copies.size();
    result.ok = registryComplete && filesComplete;
    if (!result.ok)
    {
        result.error = "读回校验不完整：" + result.verifySummary;
    }
    return result;
}

} // namespace osp::drvpack
