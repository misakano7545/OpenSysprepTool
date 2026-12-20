// 体检的「系统设置 / 开机启动项 / 系统插件」三组，对齐 SC 的 [Scandata]：
//
//   Ossetinspect + Dormancyon      -> 休眠占用大小
//   optimize_Dllcache              -> Dllcache 占用大小
//   Osstartrun_Sname / _Task       -> 启动项_服务名 / 启动项_计划任务
//   Osobj_BHO / _BE / _ActiveX     -> BHO / BE / ActiveX 插件
//
// 全是本机注册表与文件系统的只读查询，不碰 WMI（避免在坏掉的 WMI 环境里卡住）。

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <windows.h>

#include "core/sysinfo.hpp"
#include "core/win7.hpp"

namespace osp::sysinfo {
namespace {

std::string toUtf8(const wchar_t* text)
{
    if (text == nullptr || text[0] == L'\0')
    {
        return std::string();
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1)
    {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

std::string toUtf8(const std::wstring& text)
{
    return toUtf8(text.c_str());
}

std::filesystem::path system32Dir()
{
    wchar_t buffer[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::filesystem::path(L"C:\\Windows\\System32");
    }
    return std::filesystem::path(std::wstring(buffer, length));
}

// 递归累加目录占用。单个文件取不到大小就跳过，不因为一个坏链接整个失败。
std::uint64_t directoryBytes(const std::filesystem::path& root)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec))
    {
        return 0;
    }
    std::uint64_t total = 0;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec))
    {
        if (ec)
        {
            break;
        }
        std::error_code fileEc;
        if (it->is_regular_file(fileEc))
        {
            const auto size = it->file_size(fileEc);
            if (!fileEc)
            {
                total += size;
            }
        }
    }
    return total;
}

std::string formatMb(std::uint64_t bytes)
{
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buffer;
}

// 枚举某个键下的子键名
std::vector<std::string> subKeyNames(HKEY root, const wchar_t* path, REGSAM extra)
{
    std::vector<std::string> names;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | extra, &key) != ERROR_SUCCESS)
    {
        return names;
    }
    for (DWORD index = 0;; ++index)
    {
        wchar_t name[512] = {};
        DWORD length = static_cast<DWORD>(std::size(name));
        const LSTATUS status = RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        if (status != ERROR_SUCCESS)
        {
            break;
        }
        names.push_back(toUtf8(std::wstring(name, length)));
    }
    RegCloseKey(key);
    return names;
}

std::string readStringValue(HKEY root, const wchar_t* path, const wchar_t* name, REGSAM extra)
{
    wchar_t buffer[1024] = {};
    DWORD bytes = sizeof(buffer);
    DWORD type = 0;
    if (RegGetValueW(root, path, name, RRF_RT_REG_SZ | extra, &type, buffer, &bytes) != ERROR_SUCCESS)
    {
        return std::string();
    }
    return toUtf8(buffer);
}

std::uint32_t readDwordValue(HKEY root, const wchar_t* path, const wchar_t* name, REGSAM extra)
{
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    DWORD type = 0;
    if (RegGetValueW(root, path, name, RRF_RT_REG_DWORD | extra, &type, &value, &bytes) != ERROR_SUCCESS)
    {
        return 0;
    }
    return value;
}

std::string lowerCopy(const std::string& text)
{
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return out;
}

// Shell Folders 里的路径多半是 REG_EXPAND_SZ（%USERPROFILE%\...\Startup），
// 所以不能只按 RRF_RT_REG_SZ 读 —— 那样会拿不到值，然后被误报成「没有启动项」。
std::wstring readExpandedPath(HKEY root, const wchar_t* path, const wchar_t* name, REGSAM extra)
{
    wchar_t buffer[1024] = {};
    DWORD bytes = sizeof(buffer);
    DWORD type = 0;
    if (RegGetValueW(root, path, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | extra, &type, buffer, &bytes) !=
        ERROR_SUCCESS)
    {
        return std::wstring();
    }
    wchar_t expanded[1024] = {};
    const DWORD length = ExpandEnvironmentStringsW(buffer, expanded, static_cast<DWORD>(std::size(expanded)));
    if (length == 0 || length >= std::size(expanded))
    {
        return std::wstring(buffer);
    }
    return std::wstring(expanded);
}

// 任务管理器的开关状态存在 Explorer\StartupApproved 下，四个子键：
// Run / Run32（注册表项）与 StartupFolder / StartupFolder32（启动文件夹里的快捷方式）。
// 值名 = 条目名，值 = REG_BINARY，第一个字节 0x02/0x06 启用、0x03 禁用。
void readStartupApprovals(HKEY root, REGSAM extra, std::map<std::string, bool>& out)
{
    const wchar_t* base = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved";
    for (const wchar_t* sub : {L"Run", L"Run32", L"StartupFolder", L"StartupFolder32"})
    {
        const std::wstring path = std::wstring(base) + L"\\" + sub;
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | extra, &key) != ERROR_SUCCESS)
        {
            continue;
        }
        for (DWORD index = 0;; ++index)
        {
            wchar_t name[512] = {};
            DWORD nameLength = static_cast<DWORD>(std::size(name));
            std::uint8_t data[64] = {};
            DWORD bytes = sizeof(data);
            DWORD type = 0;
            const LSTATUS status = RegEnumValueW(key, index, name, &nameLength, nullptr, &type, data, &bytes);
            if (status == ERROR_NO_MORE_ITEMS || status != ERROR_SUCCESS)
            {
                break;
            }
            if (type != REG_BINARY || bytes == 0)
            {
                continue;
            }
            const std::vector<std::uint8_t> blob(data, data + bytes);
            out[lowerCopy(toUtf8(std::wstring(name, nameLength)))] = startupApprovedEnabled(blob);
        }
        RegCloseKey(key);
    }
}

Check baseCheck(const char* id, const char* severity, const char* title, std::string resolution)
{
    Check check;
    check.id = id;
    check.severity = severity;
    check.title = title;
    check.resolution = std::move(resolution);
    check.detected = false;
    check.evaluated = true;
    return check;
}

} // namespace

// ---------------------------------------------------------------- 系统设置体检

void checkHibernateSpace(std::vector<Check>& checks)
{
    Check check = baseCheck(
        "hibernateSpace",
        "info",
        "休眠占用",
        "不需要休眠可关掉释放空间：powercfg /hibernate off（一键修复会做）"
    );
    // SC 的 Dormancyon 文案就是「系统休眠已开启,占用大小:」。hiberfil.sys 在系统盘根。
    wchar_t systemDrive[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"SystemDrive", systemDrive, static_cast<DWORD>(std::size(systemDrive)));
    if (length == 0)
    {
        check.evaluated = false;
        check.evidence = "取不到 %SystemDrive%";
        checks.push_back(std::move(check));
        return;
    }
    const std::filesystem::path hiveFile =
        std::filesystem::path(std::wstring(systemDrive, length)) / L"hiberfil.sys";
    std::error_code ec;
    const bool exists = std::filesystem::exists(hiveFile, ec);
    check.detected = exists;
    if (exists)
    {
        const auto size = std::filesystem::file_size(hiveFile, ec);
        const std::uint64_t bytes = ec ? 0 : static_cast<std::uint64_t>(size);
        check.message = "系统休眠已开启，占用 " + formatMb(bytes);
        check.evidence = win7::toUtf8Path(hiveFile);
        check.autoFix = "cmd:powercfg /hibernate off";
    }
    else
    {
        check.message = "系统休眠未开启，未占用空间";
        check.evidence = win7::toUtf8Path(hiveFile);
    }
    checks.push_back(std::move(check));
}

void checkDllCacheSpace(std::vector<Check>& checks)
{
    Check check = baseCheck(
        "dllCacheSpace", "info", "Dllcache 占用", "封装时勾选「清理 DLLcache 目录并在部署时还原」可减小体积"
    );
    // 位置可由 SfcDllCacheDir 改写，先问注册表，取不到再退回默认路径
    std::string configured = readStringValue(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
        L"SfcDllCacheDir",
        KEY_WOW64_64KEY
    );
    std::filesystem::path dir;
    if (!configured.empty())
    {
        dir = win7::pathFromUtf8(configured);
    }
    else
    {
        dir = system32Dir() / L"dllcache";
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec))
    {
        check.message = "本机没有 DLLcache 目录（已由系统清理或本就不存在）";
        check.evidence = win7::toUtf8Path(dir);
        checks.push_back(std::move(check));
        return;
    }

    const std::uint64_t bytes = directoryBytes(dir);
    check.detected = bytes > 0;
    check.message = check.detected ? "DLLcache 占用 " + formatMb(bytes) : "DLLcache 为空";
    check.evidence = win7::toUtf8Path(dir);
    checks.push_back(std::move(check));
}

// ---------------------------------------------------------------- 开机启动项体检

StartupScan fillStartupServices(std::vector<StartupItem>& out)
{
    StartupScan scan;
    // 只收「自动启动的 Win32 服务」：Start==2，Type 里的 0x10（独立进程）或 0x20（共享进程）。
    // 驱动（Type==1/2）不算启动项，收了只会把报告淹掉。
    HKEY services = nullptr;
    const LSTATUS openStatus = RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services",
        0,
        KEY_ENUMERATE_SUB_KEYS | KEY_READ | KEY_WOW64_64KEY,
        &services
    );
    if (openStatus != ERROR_SUCCESS)
    {
        scan.error = "RegOpenKeyEx(Services) 失败，GetLastError=" + std::to_string(openStatus);
        return scan;
    }
    scan.accessible = true;

    std::vector<std::string> names;
    for (DWORD index = 0;; ++index)
    {
        wchar_t name[512] = {};
        DWORD length = static_cast<DWORD>(std::size(name));
        const LSTATUS status =
            RegEnumKeyExW(services, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS || status != ERROR_SUCCESS)
        {
            break;
        }
        names.push_back(toUtf8(std::wstring(name, length)));
    }
    RegCloseKey(services);

    for (const std::string& name : names)
    {
        // 服务名是 ASCII 键名，直接宽化即可（这里不走 UTF-8 往返，避免多一次转换）
        std::wstring wideName(name.begin(), name.end());
        const std::wstring sub = L"SYSTEM\\CurrentControlSet\\Services\\" + wideName;
        const std::uint32_t start =
            readDwordValue(HKEY_LOCAL_MACHINE, sub.c_str(), L"Start", KEY_WOW64_64KEY);
        const std::uint32_t type = readDwordValue(HKEY_LOCAL_MACHINE, sub.c_str(), L"Type", KEY_WOW64_64KEY);
        if (start != 2 || (type & 0x30u) == 0)
        {
            continue;
        }
        StartupItem item;
        item.scope = "Service";
        item.name = name;
        item.command = readStringValue(HKEY_LOCAL_MACHINE, sub.c_str(), L"ImagePath", KEY_WOW64_64KEY);
        out.push_back(std::move(item));
        ++scan.count;
    }
    return scan;
}

StartupScan fillStartupTasks(std::vector<StartupItem>& out)
{
    StartupScan scan;
    // 计划任务在磁盘上就是 Tasks 目录下的一棵 xml 树，目录结构即任务路径。
    // 该目录的 ACL 只给 SYSTEM，非提权时**列不出来** —— 这与「目录不存在」必须分开：
    // 前者报「无法判定」，后者才能说「没有计划任务」。
    // 注意不能用 std::filesystem::exists 判存在性：权限不足时它返回 false，
    // 会把「读不到」伪装成「不存在」。用 GetFileAttributesW 才准。
    const std::filesystem::path root = system32Dir() / L"Tasks";
    if (::GetFileAttributesW(root.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        scan.accessible = true;
        scan.error = "目录不存在：" + win7::toUtf8Path(root);
        return scan;
    }

    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(root, ec);
    if (ec)
    {
        scan.accessible = false;
        scan.error = "目录存在但打不开（需要管理员权限）：" + ec.message();
        return scan;
    }

    std::vector<std::string> found;
    const std::filesystem::recursive_directory_iterator end;
    for (; it != end; it.increment(ec))
    {
        if (ec)
        {
            scan.accessible = false;
            scan.error = "枚举中断（" + ec.message() + "）：" + win7::toUtf8Path(root);
            return scan;
        }
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc))
        {
            continue;
        }
        std::string relative = win7::toUtf8Path(std::filesystem::relative(it->path(), root, fileEc));
        if (fileEc || relative.empty())
        {
            continue;
        }
        found.push_back(relative);
    }

    scan.accessible = true;
    std::sort(found.begin(), found.end());
    for (const std::string& relative : found)
    {
        StartupItem item;
        item.scope = "Task";
        std::string name = relative;
        std::replace(name.begin(), name.end(), '/', '\\');
        item.name = name;
        item.command = win7::toUtf8Path(root) + "\\" + name;
        out.push_back(std::move(item));
        ++scan.count;
    }
    return scan;
}

// ---------------------------------------------------------------- 启动项_文件
//
// SC 的 Osstartrun_Path（启动项_文件）。落点来自 SC 自己的字符串：
//   'Software\\Microsoft\\Windows\\CurrentVersion\\Run' / 'RunOnce'
//   '...\\Policies\\Explorer\\Run' / 'RunOnce'
//   'Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders'
//   值名 'Startup'（当前用户启动文件夹）与 'Common Startup'（所有用户启动文件夹）
// 前四个键在两个 hive、两个 WOW64 视图下都读；启动文件夹读两个 —— 老实现只读了
// 当前用户那个，所有用户那一个整个漏掉了。

bool startupApprovedEnabled(const std::vector<std::uint8_t>& blob)
{
    // 空记录按启用处理：没有记录通常意味着从来没被任务管理器动过。
    if (blob.empty())
    {
        return true;
    }
    return blob[0] != 0x03;
}

namespace {

struct RunKeySpec
{
    HKEY root;
    const wchar_t* path;
    REGSAM view;
    const char* label;
};

// 一个键下的全部自启动值。键不存在是正常情况（没装过这类东西），
// 只有「打不开且原因不是不存在」才记成读不到。
void collectRunKey(
    const RunKeySpec& spec,
    const std::map<std::string, bool>& approvals,
    StartupFileScan& scan,
    std::vector<StartupItem>& out
)
{
    // 落点先记进 locations 再判断键在不在：键不存在只是 0 项，不是没扫描
    // （干净系统可能没有 HKCU\Run；漏记会让证据看着像少扫了一处）。
    scan.locations.push_back(spec.label);
    HKEY key = nullptr;
    const LSTATUS status = RegOpenKeyExW(spec.root, spec.path, 0, KEY_READ | spec.view, &key);
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return; // 这个落点不存在：不算问题
    }
    if (status != ERROR_SUCCESS)
    {
        scan.error += std::string(scan.error.empty() ? "" : "；") + spec.label +
            " 打不开（GetLastError=" + std::to_string(status) + "）";
        return;
    }

    for (DWORD index = 0;; ++index)
    {
        wchar_t name[512] = {};
        DWORD nameLength = static_cast<DWORD>(std::size(name));
        wchar_t data[4096] = {};
        DWORD bytes = (sizeof(data) - sizeof(wchar_t));
        DWORD type = 0;
        const LSTATUS each = RegEnumValueW(
            key, index, name, &nameLength, nullptr, &type, reinterpret_cast<LPBYTE>(data), &bytes
        );
        if (each == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        if (each != ERROR_SUCCESS)
        {
            continue;
        }
        if (type != REG_SZ && type != REG_EXPAND_SZ)
        {
            continue;
        }
        data[bytes / sizeof(wchar_t)] = L'\0';

        StartupItem item;
        item.scope = spec.label;
        item.name = toUtf8(std::wstring(name, nameLength));
        item.command = toUtf8(std::wstring(data));
        const auto found = approvals.find(lowerCopy(item.name));
        item.enabled = found == approvals.end() ? true : found->second;
        if (!item.enabled)
        {
            ++scan.disabledCount;
        }
        out.push_back(std::move(item));
        ++scan.registryCount;
    }
    RegCloseKey(key);
}

// 一个启动文件夹里的全部文件。SkipDesktopIni：这两个目录里都有 desktop.ini，
// 它是资源管理器自己放的，不是启动项。
void collectStartupFolder(
    const std::wstring& dir,
    const char* label,
    bool skipDesktopIni,
    StartupFileScan& scan,
    std::vector<StartupItem>& out
)
{
    if (dir.empty())
    {
        // 路径定不下来不是故障：以 SYSTEM 身份跑时，SYSTEM 的 hive 里根本没有
        // Shell Folders，此时用户的启动文件夹本来就不属于它。把它记成 note，
        // 让「启动项_文件」仍然是可判定，而不是整项报无法判定（实测踩过：
        // 客机上用 SYSTEM 计划任务跑，本来读到 1 个所有用户启动项，
        // 却因为这一条被整项判成无法判定）。
        scan.notes.push_back(std::string(label) + " 路径定不下来（当前身份没有自己的 Shell Folders）");
        return;
    }
    if (::GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        // 目录不存在 = 没有启动项，正常。但要留一句 note：
        // 「当前用户的启动文件夹压根没扫」与「扫了是空的」是两件事，
        // 不写清楚，读的人会以为这一栏覆盖了。
        scan.notes.push_back(std::string(label) + " 目录不存在（没有启动项）");
        return;
    }
    scan.locations.push_back(label);

    WIN32_FIND_DATAW fd = {};
    const std::wstring pattern = dir + L"\\*";
    const HANDLE find = ::FindFirstFileW(pattern.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE)
    {
        const DWORD error = ::GetLastError();
        if (error != ERROR_FILE_NOT_FOUND)
        {
            scan.error += std::string(scan.error.empty() ? "" : "；") + label +
                " 打不开（GetLastError=" + std::to_string(error) + "）";
        }
        return;
    }
    do
    {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            continue;
        }
        const std::string name = toUtf8(fd.cFileName);
        if (skipDesktopIni && lowerCopy(name) == "desktop.ini")
        {
            continue;
        }
        StartupItem item;
        item.scope = label;
        item.name = name;
        item.command = toUtf8(dir + L"\\" + fd.cFileName);
        // 启动文件夹里的快捷方式同样受任务管理器控制，值名是文件名（含扩展名）
        item.enabled = true;
        out.push_back(std::move(item));
        ++scan.folderCount;
    } while (::FindNextFileW(find, &fd) != 0);
    ::FindClose(find);
}

} // namespace

StartupFileScan fillStartupFiles(std::vector<StartupItem>& out)
{
    StartupFileScan scan;

    std::map<std::string, bool> approvals;
    readStartupApprovals(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, approvals);
    readStartupApprovals(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, approvals);
    readStartupApprovals(HKEY_CURRENT_USER, 0, approvals);

    // 四个 Run 类落点 × 两个 hive × 两个视图。HKCU 在 64 位系统上没有 WOW64
    // 重定向，32 位视图与 64 位是同一个键，所以只读一次。
    const wchar_t* const runPaths[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\Run",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\RunOnce",
    };
    const char* const runLabels[] = {
        "HKLM\\Run",
        "HKLM\\RunOnce",
        "HKLM\\Policies\\Explorer\\Run",
        "HKLM\\Policies\\Explorer\\RunOnce",
    };
    for (std::size_t i = 0; i < std::size(runPaths); ++i)
    {
        collectRunKey({HKEY_LOCAL_MACHINE, runPaths[i], KEY_WOW64_64KEY, runLabels[i]}, approvals, scan, out);
    }

    const char* const run32Labels[] = {
        "HKLM\\Wow6432Node\\Run",
        "HKLM\\Wow6432Node\\RunOnce",
        "HKLM\\Wow6432Node\\Policies\\Explorer\\Run",
        "HKLM\\Wow6432Node\\Policies\\Explorer\\RunOnce",
    };
    for (std::size_t i = 0; i < std::size(runPaths); ++i)
    {
        collectRunKey(
            {HKEY_LOCAL_MACHINE, runPaths[i], KEY_WOW64_32KEY, run32Labels[i]}, approvals, scan, out
        );
    }

    const char* const userRunLabels[] = {
        "HKCU\\Run",
        "HKCU\\RunOnce",
        "HKCU\\Policies\\Explorer\\Run",
        "HKCU\\Policies\\Explorer\\RunOnce",
    };
    for (std::size_t i = 0; i < std::size(runPaths); ++i)
    {
        collectRunKey({HKEY_CURRENT_USER, runPaths[i], 0, userRunLabels[i]}, approvals, scan, out);
    }

    // 启动文件夹：当前用户 + 所有用户。SC 读的是 Shell Folders 里登记的值名
    // 'Startup' 与 'Common Startup'，我们也走这条路 —— 比 CSIDL 更能反映真实位置
    // （用户可以改到别的盘，SC 同样会跟过去）。
    const wchar_t* const shellFolders =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders";
    // 注册表里登记的位置优先（SC 也是读这个值）；取不到就退回环境变量拼的默认路径：
    //   %USERPROFILE%\AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Startup
    //   %ProgramData%\Microsoft\Windows\Start Menu\Programs\Startup
    // 后者是为了 SYSTEM 身份（它没有 Shell Folders）与注册表被改坏这两种情况。
    const auto fallback = [](const wchar_t* variable, const wchar_t* suffix) {
        wchar_t base[MAX_PATH * 2] = {};
        if (::GetEnvironmentVariableW(variable, base, static_cast<DWORD>(std::size(base))) == 0)
        {
            return std::wstring();
        }
        return std::wstring(base) + suffix;
    };
    std::wstring userFolder = readExpandedPath(HKEY_CURRENT_USER, shellFolders, L"Startup", 0);
    if (userFolder.empty())
    {
        userFolder = fallback(
            L"USERPROFILE", L"\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup"
        );
    }
    std::wstring commonFolder =
        readExpandedPath(HKEY_LOCAL_MACHINE, shellFolders, L"Common Startup", KEY_WOW64_64KEY);
    if (commonFolder.empty())
    {
        commonFolder = fallback(L"ProgramData", L"\\Microsoft\\Windows\\Start Menu\\Programs\\Startup");
    }
    collectStartupFolder(userFolder, "StartupFolder:user", true, scan, out);
    collectStartupFolder(commonFolder, "StartupFolder:common", true, scan, out);

    scan.accessible = scan.error.empty();
    return scan;
}

// ---------------------------------------------------------------- 启动项覆盖

void checkStartupCoverage(
    std::vector<Check>& checks,
    const StartupFileScan& files,
    const StartupScan& services,
    const StartupScan& tasks
)
{
    {
        // 启动项_文件：SC 的 Osstartrun_Path。三栏里最先出现的这一栏，
        // 老版本根本没有对应的体检项 —— 只把条目收集进列表，报告里看不到。
        Check check = baseCheck(
            "startupPaths",
            "info",
            "启动项_文件",
            "确认没有陌生项；不认识的可在任务管理器「启动」里禁用（禁用不等于删除，随时能开回来）"
        );
        check.evaluated = files.accessible;
        check.detected = files.accessible && (files.registryCount + files.folderCount) > 0;
        if (!files.accessible)
        {
            check.evidence = files.error;
            check.message = "启动项_文件：无法判定（" + files.error + "）";
        }
        else
        {
            const std::size_t total = files.registryCount + files.folderCount;
            std::string message = "启动项_文件：" + std::to_string(total) + " 项（注册表 " +
                std::to_string(files.registryCount) + " 项、启动文件夹 " + std::to_string(files.folderCount) +
                " 个" +
                (files.disabledCount > 0 ? "，其中 " + std::to_string(files.disabledCount) + " 项已禁用"
                                         : std::string()) +
                "）";
            check.message = std::move(message);
            std::string evidence;
            for (const std::string& location : files.locations)
            {
                evidence += (evidence.empty() ? "" : "、") + location;
            }
            for (const std::string& note : files.notes)
            {
                evidence += std::string("；注：") + note;
            }
            check.evidence = evidence;
        }
        checks.push_back(std::move(check));
    }

    {
        Check check = baseCheck(
            "startupServices",
            "info",
            "启动项_服务名",
            "自动启动的服务过多会拖慢开机；不需要的可在「服务」里改成手动"
        );
        check.evaluated = services.accessible;
        check.detected = services.accessible && services.count > 0;
        if (!services.accessible)
        {
            check.evidence = services.error;
            check.message = "启动项_服务名：无法判定（" + services.error + "）";
        }
        else
        {
            check.message = "启动项_服务名：自动启动 " + std::to_string(services.count) + " 个服务";
            check.evidence = "HKLM\\SYSTEM\\CurrentControlSet\\Services（Start=2 且 Type 含 0x10/0x20）";
        }
        checks.push_back(std::move(check));
    }

    {
        Check check = baseCheck(
            "startupTasks",
            "info",
            "启动项_计划任务",
            "确认计划任务里没有陌生项；不认识的可在任务计划程序里禁用"
        );
        check.evaluated = tasks.accessible;
        check.detected = tasks.accessible && tasks.count > 0;
        if (!tasks.accessible)
        {
            check.evidence = tasks.error;
            check.message = "启动项_计划任务：无法判定（" + tasks.error + "）";
        }
        else
        {
            check.message = "启动项_计划任务：" + std::to_string(tasks.count) + " 个任务";
            check.evidence = win7::toUtf8Path(system32Dir() / L"Tasks");
        }
        checks.push_back(std::move(check));
    }
}

// ---------------------------------------------------------------- 系统插件体检

void checkBrowserPlugins(std::vector<Check>& checks)
{
    // BHO：浏览器帮助对象，装了就会随 IE 一起加载
    {
        Check check = baseCheck(
            "browserBho",
            "warning",
            "BHO 插件",
            "确认不认识的可卸载：注册表里删掉对应的 Browser Helper Objects 子键"
        );
        std::vector<std::string> names;
        for (const auto& name : subKeyNames(
                 HKEY_LOCAL_MACHINE,
                 L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Browser Helper Objects",
                 KEY_WOW64_64KEY
             ))
        {
            names.push_back(name);
        }
        for (const auto& name : subKeyNames(
                 HKEY_LOCAL_MACHINE,
                 L"SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Browser Helper "
                 L"Objects",
                 0
             ))
        {
            names.push_back(name);
        }
        check.detected = !names.empty();
        check.message =
            names.empty() ? "没有 BHO 插件" : "发现 " + std::to_string(names.size()) + " 个 BHO 插件";
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            check.evidence += (i == 0 ? "" : "、") + names[i];
        }
        checks.push_back(std::move(check));
    }

    // BE：IE 的工具栏扩展
    {
        Check check = baseCheck(
            "browserBe",
            "warning",
            "BE 插件",
            "确认不认识的可卸载：删除 Internet Explorer\\Extensions 下对应子键"
        );
        std::vector<std::string> names = subKeyNames(
            HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Internet Explorer\\Extensions", KEY_WOW64_64KEY
        );
        check.detected = !names.empty();
        check.message =
            names.empty() ? "没有 BE 插件" : "发现 " + std::to_string(names.size()) + " 个 BE 插件";
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            check.evidence += (i == 0 ? "" : "、") + names[i];
        }
        checks.push_back(std::move(check));
    }

    // ActiveX：已下载安装到本机的控件，是恶意插件最常见的落点
    {
        Check check = baseCheck(
            "browserActiveX",
            "warning",
            "ActiveX 插件",
            "确认不认识的可卸载：删除 Code Store Database\\Distribution Units 下对应项"
        );
        std::vector<std::string> names = subKeyNames(
            HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Code Store Database\\Distribution Units",
            KEY_WOW64_64KEY
        );
        check.detected = !names.empty();
        check.message = names.empty() ? "没有已安装的 ActiveX 控件"
                                      : "发现 " + std::to_string(names.size()) + " 个 ActiveX 控件";
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            check.evidence += (i == 0 ? "" : "、") + names[i];
        }
        checks.push_back(std::move(check));
    }
}

} // namespace osp::sysinfo
