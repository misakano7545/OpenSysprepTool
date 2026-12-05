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

std::string jsonDump(const nlohmann::json& value)
{
    return value.dump(2) + "\n";
}

} // namespace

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
    TargetArch arch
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

    // 包根既可以是 OpenSysprepDriver 的根（含 srs/ 与 vmd/），也可以直接给 srs/。
    const std::string srsCandidate = join(result.packRoot, "srs");
    const std::string vmdCandidate = join(result.packRoot, "vmd");
    std::error_code code;
    if (fs::is_directory(win7::pathFromUtf8(srsCandidate), code))
    {
        result.srsRoot = srsCandidate;
    }
    else
    {
        result.srsRoot = result.packRoot;
    }
    if (fs::is_directory(win7::pathFromUtf8(vmdCandidate), code))
    {
        result.infRoot = vmdCandidate;
    }

    RedirectGuard guard;

    // 注册表绑定式（srs/）：复用 srsinject 的解析与包扫描，只借它算出来的动作表。
    srsinject::Plan offline;
    if (!result.srsRoot.empty())
    {
        offline = srsinject::plan(result.sysDrive, result.srsRoot, kOnlineMount);
    }

    const std::vector<std::string> infFiles = scanInfPackages(result.infRoot, result.warnings);

    if (!offline.ok && infFiles.empty())
    {
        result.error =
            offline.error.empty() ? ("在 " + result.packRoot + " 下没找到可注入的驱动") : offline.error;
        return result;
    }
    if (!offline.ok && !infFiles.empty())
    {
        result.warnings.push_back(
            "注册表绑定式的 srs/ 一个包都没解析出来（" + offline.error + "），本次只装标准 INF 包"
        );
    }

    std::set<std::string> serviceNames;
    std::set<std::string> cddSubjects;
    std::set<std::string> copiedTargets;
    std::set<std::string> droppedDrivers;  // 架构不符、被丢弃的 .sys 文件名（小写）
    std::set<std::string> droppedServices; // 因为驱动被丢弃而没有注册的服务

    if (offline.ok)
    {
        result.packageCount = offline.packages.size();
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

        std::set<std::string> keptServices;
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
        result.sysFileCount = result.copies.size();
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
    root["infRoot"] = plan.infRoot;
    root["sysDrive"] = plan.sysDrive;
    root["driversDir"] = plan.driversDir;
    root["arch"] = archId(plan.arch);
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
    out += "  标准 INF 包 vmd/：" + (plan.infRoot.empty() ? std::string("（无）") : plan.infRoot) + "\n";
    out += "目标系统：" + plan.sysDrive + "（驱动目录 " + plan.driversDir + "，架构 " + archId(plan.arch) +
        "）\n";
    std::string sets;
    for (const std::string& controlSet : plan.controlSets)
    {
        sets += (sets.empty() ? "" : ", ") + controlSet;
    }
    out += "控制集：" + sets + "\n";
    if (plan.foreignSysFiles > 0)
    {
        out += "架构不符被跳过：" + std::to_string(plan.foreignSysFiles) + " 个 .sys、" +
            std::to_string(plan.foreignServices) + " 个服务（" + archId(plan.arch) + " 目标）\n";
    }
    out += "包 / 文件 / 服务 / CDD：" + std::to_string(plan.packageCount) + " / " +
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

    // ---- 2. 注册表
    for (const RegistryOp& op : plan.regOps)
    {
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

    // ---- 3. 标准 INF 包（装不上只记警告：目标机没有这类设备是正常情况）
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
