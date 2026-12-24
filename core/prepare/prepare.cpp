#include "core/prepare.hpp"

#include "core/ini.hpp"
#include "core/sysprep_files.hpp"
#include "core/win7.hpp"
#include "core/netcfg.hpp"
#include "core/pppoe.hpp"
#include "core/tweaks.hpp"

#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <iphlpapi.h>
#include <sddl.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

#include <nlohmann/json.hpp>

#include "core/dism.hpp"
#include "core/drvinv.hpp"
#include "core/regio.hpp"
#include "core/win7.hpp"

namespace osp::prepare {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

// ---------------------------------------------------------------- 字符串与路径

std::string trim(const std::string& text)
{
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])) != 0)
    {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0)
    {
        --end;
    }
    return text.substr(begin, end - begin);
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

std::string toUtf8(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string utf8(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr
    );
    return utf8;
}

std::string env(const char* name)
{
    const std::wstring wideName = toWide(name);
    if (wideName.empty())
    {
        return std::string();
    }
    DWORD size = GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
    if (size == 0)
    {
        return std::string();
    }
    std::wstring value(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(wideName.c_str(), value.data(), size);
    if (written == 0)
    {
        return std::string();
    }
    value.resize(written);
    return toUtf8(value);
}

std::string joinPath(const std::string& root, const std::string& tail)
{
    if (root.empty())
    {
        return tail;
    }
    if (tail.empty())
    {
        return root;
    }
    if (root.back() == '\\' || root.back() == '/')
    {
        return root + tail;
    }
    return root + "\\" + tail;
}

std::string normalizeDir(std::string path)
{
    path = trim(path);
    std::replace(path.begin(), path.end(), '/', '\\');
    if (path.size() == 2 && path[1] == ':')
    {
        path += '\\';
    }
    if (!path.empty() && path.back() != '\\')
    {
        path += '\\';
    }
    return path;
}

bool hasDriveLetter(const std::string& path)
{
    return path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) != 0 && path[1] == ':';
}

std::string lowerAscii(const std::string& text)
{
    std::string out = text;
    for (char& ch : out)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

// 现场枚举可放页面文件的固定磁盘（排除可移动盘与光驱：
// 把 pagefile 放到 U 盘上会让系统在拔盘后直接起不来）。
std::vector<PagefileCandidate> enumeratePagefileCandidates(const std::string& systemDrive)
{
    std::vector<PagefileCandidate> candidates;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
    {
        if ((mask & (1u << i)) == 0)
        {
            continue;
        }
        const std::string drive = std::string(1, static_cast<char>('A' + i)) + ":";
        // DRIVE_FIXED 才考虑；DRIVE_REMOVABLE / DRIVE_CDROM / DRIVE_NETWORK 一律跳过
        if (GetDriveTypeW((std::wstring(drive.begin(), drive.end()) + L"\\").c_str()) != DRIVE_FIXED)
        {
            continue;
        }
        ULARGE_INTEGER freeForCaller = {};
        if (GetDiskFreeSpaceExW(
                (std::wstring(drive.begin(), drive.end()) + L"\\").c_str(), &freeForCaller, nullptr, nullptr
            ) == 0)
        {
            continue;
        }
        PagefileCandidate candidate;
        candidate.drive = drive;
        candidate.freeBytes = freeForCaller.QuadPart;
        candidates.push_back(candidate);
    }
    // 系统盘不参与「智能转移」：原本就在那里，搬一圈没意义
    const std::string system = lowerAscii(systemDrive);
    candidates.erase(
        std::remove_if(
            candidates.begin(),
            candidates.end(),
            [&system](const PagefileCandidate& item) {
                return lowerAscii(item.drive) == system;
            }
        ),
        candidates.end()
    );
    return candidates;
}

// 智能转移：选剩余空间最大的那个分区。并列时按盘符排序取前者，保证结果可复现。
// 返回空表示没有可用分区（只剩系统盘，或都被排除）。
std::string pickPagefileDrive(const std::vector<PagefileCandidate>& candidates)
{
    const PagefileCandidate* best = nullptr;
    for (const PagefileCandidate& item : candidates)
    {
        if (best == nullptr || item.freeBytes > best->freeBytes ||
            (item.freeBytes == best->freeBytes && item.drive < best->drive))
        {
            best = &item;
        }
    }
    return best == nullptr ? std::string() : best->drive;
}

fs::path pathFromUtf8(const std::string& text)
{
    const std::u8string u8(reinterpret_cast<const char8_t*>(text.data()), text.size());
    return fs::path(u8);
}

std::string toUtf8Path(const fs::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string quoteIfNeeded(const std::string& program)
{
    if (program.empty())
    {
        return program;
    }
    if (program.front() == '"' && program.back() == '"')
    {
        return program;
    }
    if (program.find(' ') == std::string::npos && program.find('\t') == std::string::npos)
    {
        return program;
    }
    return "\"" + program + "\"";
}

std::string hexEncode(const std::vector<std::uint8_t>& bytes)
{
    static const char* digits = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (std::uint8_t byte : bytes)
    {
        text.push_back(digits[(byte >> 4) & 0x0F]);
        text.push_back(digits[byte & 0x0F]);
    }
    return text;
}

std::vector<std::uint8_t> hexDecode(const std::string& text)
{
    std::vector<std::uint8_t> bytes;
    if (text.size() % 2 != 0)
    {
        return bytes;
    }
    const auto digit = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
        {
            return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f')
        {
            return ch - 'a' + 10;
        }
        if (ch >= 'A' && ch <= 'F')
        {
            return ch - 'A' + 10;
        }
        return -1;
    };
    for (std::size_t i = 0; i + 1 < text.size(); i += 2)
    {
        const int high = digit(text[i]);
        const int low = digit(text[i + 1]);
        if (high < 0 || low < 0)
        {
            return std::vector<std::uint8_t>();
        }
        bytes.push_back(static_cast<std::uint8_t>((high << 4) | low));
    }
    return bytes;
}

std::string nowText()
{
    return win7::formatFileTime(win7::fileTimeNow());
}

// 当前用户 SID 的字符串形式（S-1-5-21-...）。清空回收站要按 SID 定位子目录。
std::string currentUserSid()
{
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
    {
        return std::string();
    }

    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0)
    {
        CloseHandle(token);
        return std::string();
    }

    std::vector<std::uint8_t> buffer(size, 0);
    if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size) == 0)
    {
        CloseHandle(token);
        return std::string();
    }
    CloseHandle(token);

    auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
    LPWSTR sidText = nullptr;
    if (ConvertSidToStringSidW(user->User.Sid, &sidText) == 0)
    {
        return std::string();
    }
    const std::string text = toUtf8(std::wstring(sidText));
    LocalFree(sidText);
    return text;
}

// ---------------------------------------------------------------- 读命令输出

// 「先读旧值再改」的场合（bcdedit 的启动菜单超时）需要捕获 stdout，
// 统一走 core/dism 的 runCommandCaptured，避免两处各写一份 CreateProcess + 管道。

// bcdedit /enum {bootmgr} 里的启动菜单超时。中文系统写作「超时」，英文写作 timeout。
bool parseBcdTimeout(const std::string& text, int& seconds)
{
    const char* keys[] = {"timeout", "Timeout", "TIMEOUT", "超时"};
    std::size_t begin = 0;
    while (begin <= text.size())
    {
        std::size_t end = text.find('\n', begin);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string line = trim(text.substr(begin, end - begin));
        begin = end + 1;

        for (const char* key : keys)
        {
            const std::size_t keyLength = std::strlen(key);
            if (line.size() <= keyLength || line.compare(0, keyLength, key) != 0)
            {
                continue;
            }
            const std::string rest = trim(line.substr(keyLength));
            if (rest.empty())
            {
                continue;
            }
            bool numeric = true;
            for (char ch : rest)
            {
                if (std::isdigit(static_cast<unsigned char>(ch)) == 0)
                {
                    numeric = false;
                    break;
                }
            }
            if (numeric)
            {
                seconds = std::atoi(rest.c_str());
                return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------- 动作辅助

std::string actionValueText(const Action& action)
{
    if (action.valueType == "dword")
    {
        return std::to_string(action.dword);
    }
    if (action.valueType == "qword")
    {
        return std::to_string(action.qword);
    }
    if (action.valueType == "multiSz")
    {
        std::string text;
        for (const std::string& item : action.multi)
        {
            if (!text.empty())
            {
                text += "|";
            }
            text += item;
        }
        return text;
    }
    if (action.valueType == "binary")
    {
        return action.bytesHex;
    }
    return action.text;
}

Action makeRegistryAction(
    ActionKind kind,
    std::string id,
    std::string group,
    std::string title,
    std::string sourceField,
    std::string hive,
    std::string key,
    std::string valueName,
    std::string valueType
)
{
    Action action;
    action.kind = kind;
    action.id = std::move(id);
    action.group = std::move(group);
    action.title = std::move(title);
    action.sourceField = std::move(sourceField);
    action.hive = std::move(hive);
    action.key = std::move(key);
    action.valueName = std::move(valueName);
    action.valueType = std::move(valueType);
    return action;
}

// 找「有默认网关且已连接」的网卡名（GetAdaptersAddresses 的 FriendlyName）。
// 为什么选这个判据：SC 的自动 IP 是设给正在用的那块网卡，没有网关的适配器
// （虚拟网卡、断开的无线）设了也没意义。
std::string activeAdapterName()
{
    ULONG size = 16 * 1024;
    std::vector<std::uint8_t> buffer(size);
    auto* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    // 必须带 INCLUDE_GATEWAYS，否则 FirstGatewayAddress 恒为 nullptr，
    // 看起来「所有网卡都没有网关」——这个坑不实测会一直返回空。
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
        GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG status = GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size);
    if (status == ERROR_BUFFER_OVERFLOW)
    {
        buffer.resize(size);
        addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        status = GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size);
    }
    if (status != NO_ERROR)
    {
        return std::string();
    }

    for (auto* item = addresses; item != nullptr; item = item->Next)
    {
        if (item->OperStatus != IfOperStatusUp || item->FirstGatewayAddress == nullptr)
        {
            continue;
        }
        if (item->FriendlyName != nullptr && item->FriendlyName[0] != L'\0')
        {
            return toUtf8(std::wstring(item->FriendlyName));
        }
    }
    return std::string();
}

// 读某块网卡当前的 IPv4 地址（随机模式用来决定落在哪个 /24）
std::uint32_t currentAdapterAddress(const std::string& adapterName)
{
    ULONG size = 16 * 1024;
    std::vector<std::uint8_t> buffer(size);
    auto* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
        GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG status = GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size);
    if (status == ERROR_BUFFER_OVERFLOW)
    {
        buffer.resize(size);
        addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        status = GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size);
    }
    if (status != NO_ERROR)
    {
        return 0;
    }

    for (auto* item = addresses; item != nullptr; item = item->Next)
    {
        if (item->FriendlyName == nullptr || toUtf8(std::wstring(item->FriendlyName)) != adapterName)
        {
            continue;
        }
        for (auto* unicast = item->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next)
        {
            if (unicast->Address.lpSockaddr == nullptr || unicast->Address.lpSockaddr->sa_family != AF_INET)
            {
                continue;
            }
            const auto* ipv4 = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
            return ntohl(ipv4->sin_addr.s_addr);
        }
    }
    return 0;
}

// 取路径末段（兼容 / 与 \）
std::string baseName(const std::string& utf8Path)
{
    const std::size_t pos = utf8Path.find_last_of("\\/");
    return pos == std::string::npos ? utf8Path : utf8Path.substr(pos + 1);
}

// oem2.inf 排在 oem10.inf 前面（纯字典序会把 oem10 放到 oem2 之前，读起来很乱）
bool naturalLess(const std::string& left, const std::string& right)
{
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < left.size() && j < right.size())
    {
        if (std::isdigit(static_cast<unsigned char>(left[i])) &&
            std::isdigit(static_cast<unsigned char>(right[j])))
        {
            std::size_t iEnd = i;
            std::size_t jEnd = j;
            while (iEnd < left.size() && std::isdigit(static_cast<unsigned char>(left[iEnd])))
            {
                ++iEnd;
            }
            while (jEnd < right.size() && std::isdigit(static_cast<unsigned char>(right[jEnd])))
            {
                ++jEnd;
            }
            const long long a = std::stoll(left.substr(i, iEnd - i));
            const long long b = std::stoll(right.substr(j, jEnd - j));
            if (a != b)
            {
                return a < b;
            }
            i = iEnd;
            j = jEnd;
            continue;
        }
        if (left[i] != right[j])
        {
            return left[i] < right[j];
        }
        ++i;
        ++j;
    }
    return left.size() < right.size();
}

std::string lowerAsciiName(std::string text)
{
    for (char& ch : text)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

// 存储/引导类绝不能卸：删掉之后目标机直接起不来（0x7B 蓝屏）。
// 这一类必须留给 sysprep 的 PnP 重新识别，不能为了「干净」把引导搭进去。
bool neverUninstallClass(const std::string& className)
{
    static const char* const kNever[] = {
        "SCSIAdapter",
        "HDC",
        "Volume",
        "VolumeSnapshot",
        "DiskDrive",
        "CDROM",
        "FloppyDisk",
        "StorageVolume",
        "USBSTOR", // U 盘类：参考机上插过的 U 盘驱动不带到目标机，但包本身留着更稳妥
    };
    for (const char* blocked : kNever)
    {
        if (className == blocked)
        {
            return true;
        }
    }
    return false;
}

// Win8 起 pnputil 才有 /delete-driver … /uninstall /force；Win7/2008R2 只有 -f -d <inf>。
bool pnputilSupportsDeleteDriver()
{
    const osp::win7::OsVersion version = osp::win7::osVersion();
    return version.major > 6 || (version.major == 6 && version.minor >= 2);
}

// 报告里那句话：类 + 设备数 + 前几条 HWID（对应 SC 的 RemoveDriver.ID / .Count 两行日志）。
std::string describeDriverPackage(const drvinv::InfPackage& package)
{
    std::string out = package.className;
    if (!package.version.empty())
    {
        out += " / " + package.version;
    }
    out += " / " + std::to_string(package.deviceCount) + " 个设备在用";
    if (!package.hardwareIds.empty())
    {
        out += " / " + package.hardwareIds.front();
        if (package.hardwareIds.size() > 1)
        {
            out += " 等 " + std::to_string(package.hardwareIds.size()) + " 条 HWID";
        }
    }
    return out;
}

// 文件是否存在。用 GetFileAttributesW 而不是 std::filesystem::exists：
// 后者在权限不足时返回 false，会把「读不到」说成「不存在」。
bool fileExists(const std::string& utf8Path)
{
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    return ::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// 目录是否真的存在（fileExists 对目录也返回 true，这里要区分「能搬」和「只是个同名文件」）。
bool dirExists(const std::string& utf8Path)
{
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 收藏夹目标是不是「公共/所有用户」那种位置。
// 为什么要在意：Win10 22H2 上 C:\Users\Public\Favorites 根本不存在，
// HKLM 的 Shell Folders/User Shell Folders 也没有 CommonFavorites 这个值，
// CSIDL_COMMON_FAVORITES 直接返回 ERROR_FILE_NOT_FOUND；
// 而且微软早就说过这个公共收藏夹「从来没接上」（见 docs/SC行为对照.md §11.25）。
// 所以配到这里不会报错，但 IE 一条也不会显示 —— 必须明确告警，不能让人以为成了。
bool looksLikeSharedFavorites(const std::string& utf8Path)
{
    const std::string lowered = lowerAscii(utf8Path);
    return lowered.find("\\users\\public\\favorites") != std::string::npos ||
        lowered.find("\\all users\\favorites") != std::string::npos;
}

// 当前用户的 IE 主页。SC 的「同步封装前 IE 主页」就是把它搬到默认配置里去。
std::string currentUserIeHomePage()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER, L"Software\\Microsoft\\Internet Explorer\\Main", 0, KEY_READ, &key
        ) != ERROR_SUCCESS)
    {
        return std::string();
    }
    wchar_t buffer[2048] = {};
    DWORD bytes = sizeof(buffer);
    DWORD type = 0;
    std::string result;
    if (RegGetValueW(key, nullptr, L"Start Page", RRF_RT_REG_SZ, &type, buffer, &bytes) == ERROR_SUCCESS)
    {
        result = toUtf8(std::wstring(buffer));
    }
    RegCloseKey(key);
    return result;
}

// 机器的 IE 默认主页（HKLM 的 Start Page）。为什么需要它：
// `--prepare` 在部署/封装脚本里常常以 SYSTEM 身份跑，那时 HKCU 是 SYSTEM 自己的 hive，
// 里面根本没有 IE 的 Start Page —— 只看 HKCU 就会得到「读不到主页」然后整项跳过。
// HKLM 值是安装时就有的机器默认（实测 Win10/11 都是
// http://go.microsoft.com/fwlink/p/?LinkId=255141），拿它兜底比直接放弃合理。
std::string machineIeHomePage()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Internet Explorer\\Main", 0, KEY_READ, &key
        ) != ERROR_SUCCESS)
    {
        return std::string();
    }
    wchar_t buffer[2048] = {};
    DWORD bytes = sizeof(buffer);
    DWORD type = 0;
    std::string result;
    if (RegGetValueW(key, nullptr, L"Start Page", RRF_RT_REG_SZ, &type, buffer, &bytes) == ERROR_SUCCESS)
    {
        result = toUtf8(std::wstring(buffer));
    }
    RegCloseKey(key);
    return result;
}

regio::Value valueOf(const Action& action)
{
    regio::Value value;
    std::string parseError;
    regio::parseValueType(action.valueType, value.type, parseError);
    if (value.type == regio::ValueType::Dword)
    {
        value.dword = action.dword;
    }
    else if (value.type == regio::ValueType::Qword)
    {
        value.qword = action.qword;
    }
    else if (value.type == regio::ValueType::MultiString)
    {
        value.multi = action.multi;
    }
    else if (value.type == regio::ValueType::Binary)
    {
        value.bytes = hexDecode(action.bytesHex);
    }
    else
    {
        value.text = action.text;
    }
    return value;
}

JournalEntry journalOfValue(const Action& action, const regio::Value& previous, bool existed)
{
    JournalEntry entry;
    entry.actionId = action.id;
    entry.kind = "registry";
    entry.hive = action.hive;
    entry.key = action.key;
    entry.valueName = action.valueName;
    entry.existed = existed;
    if (!existed)
    {
        return entry;
    }
    entry.valueType = regio::valueTypeId(previous.type);
    entry.text = previous.text;
    entry.dword = previous.dword;
    entry.qword = previous.qword;
    entry.multi = previous.multi;
    entry.bytesHex = hexEncode(previous.bytes);
    return entry;
}

bool registrySet(const Action& action, ExecResult& result, std::string& error)
{
    regio::Hive hive;
    if (!regio::parseHive(action.hive, hive, error))
    {
        return false;
    }
    regio::Key key = regio::create(hive, action.key, error);
    if (!key.valid())
    {
        return false;
    }

    regio::Value previous;
    bool existed = false;
    if (!regio::readValue(key, action.valueName, previous, existed, error))
    {
        return false;
    }
    result.journal.entries.push_back(journalOfValue(action, previous, existed));

    if (!regio::writeValue(key, action.valueName, valueOf(action), error))
    {
        return false;
    }

    result.log.push_back(
        "RegSetValueEx  " + action.hive + "\\" + action.key + "  \"" + action.valueName + "\" (" +
        action.valueType + ") = " + actionValueText(action)
    );
    return true;
}

bool registryDelete(const Action& action, ExecResult& result, std::string& error)
{
    regio::Hive hive;
    if (!regio::parseHive(action.hive, hive, error))
    {
        return false;
    }
    regio::Key key = regio::open(hive, action.key, true, error);
    if (!key.valid())
    {
        // 键不存在 = 值也不存在，删掉是幂等的
        if (error.find("GetLastError=2") != std::string::npos)
        {
            error.clear();
            result.log.push_back("RegDeleteValue  " + action.hive + "\\" + action.key + "（键不存在，跳过）");
            return true;
        }
        return false;
    }

    regio::Value previous;
    bool existed = false;
    if (!regio::readValue(key, action.valueName, previous, existed, error))
    {
        return false;
    }
    result.journal.entries.push_back(journalOfValue(action, previous, existed));
    if (!regio::deleteValue(key, action.valueName, error))
    {
        return false;
    }
    result.log.push_back(
        "RegDeleteValue  " + action.hive + "\\" + action.key + "  \"" + action.valueName + "\""
    );
    return true;
}

bool runCommand(const Action& action, ExecResult& result, std::string& error)
{
    std::string commandLine = quoteIfNeeded(action.program);
    if (!action.arguments.empty())
    {
        commandLine += " " + action.arguments;
    }

    std::uint32_t code = 0;
    if (!dism::runCommand(commandLine, code, error))
    {
        return false;
    }
    result.log.push_back("执行  " + commandLine + "  → 退出码 " + std::to_string(code));
    // 3010 = ERROR_SUCCESS_REBOOT_REQUIRED，1641 = ERROR_SUCCESS_REBOOT_INITIATED：
    // 都是 Windows 明确定义的「成功，只是需要重启」。实测 pnputil /delete-driver 在
    // 设备还在用时会返回 3010 —— 包确实删掉了，但按「非 0 即失败」处理会让整份计划
    // 中途停在第一个这样的动作上，后面的驱动包一个都不删（真实踩过）。
    const bool rebootOnly = code == 3010 || code == 1641;
    if (rebootOnly)
    {
        result.log.push_back("        " + std::to_string(code) + " = 成功，但需要重启");
    }
    else if (code != 0)
    {
        if (!action.tolerateNonZeroExit)
        {
            error = "命令退出码非 0（" + std::to_string(code) + "）：" + commandLine;
            return false;
        }
        result.warnings.push_back("命令退出码 " + std::to_string(code) + "（已容忍）：" + commandLine);
    }

    // 回滚日志只记结构化撤销类型，不接受任意命令字符串。
    if (!action.undoKind.empty())
    {
        if (action.undoKind == "hibernateOff")
        {
            JournalEntry entry;
            entry.actionId = action.id;
            entry.kind = "hibernateOff";
            result.journal.entries.push_back(entry);
        }
        else
        {
            result.warnings.push_back("动作声明了未知的撤销类型，已跳过回滚记录：" + action.id);
        }
    }
    else if (!action.undoCommand.empty())
    {
        result.warnings.push_back("动作只提供了命令字符串、没有结构化撤销类型，已跳过回滚记录：" + action.id);
    }
    return true;
}

bool createDirectory(const Action& action, ExecResult& result, std::string& error)
{
    const fs::path path = pathFromUtf8(action.path);
    std::error_code ec;
    if (fs::exists(path, ec))
    {
        if (!fs::is_directory(path, ec))
        {
            error = "目标已存在且不是目录：" + action.path;
            return false;
        }
        result.log.push_back("目录已存在  " + action.path);
        return true;
    }

    fs::create_directories(path, ec);
    if (ec)
    {
        error = "创建目录失败（" + action.path + "）：" + ec.message();
        return false;
    }
    JournalEntry entry;
    entry.actionId = action.id;
    entry.kind = "createDir";
    entry.path = action.path;
    result.journal.entries.push_back(entry);
    result.log.push_back("创建目录  " + action.path);
    return true;
}

bool copyFileIfMissing(
    const fs::path& source,
    const fs::path& target,
    const Action& action,
    ExecResult& result,
    std::string& error
)
{
    std::error_code ec;
    if (fs::exists(target, ec))
    {
        result.warnings.push_back("目标已存在，跳过：" + toUtf8Path(target));
        return true;
    }
    fs::copy_file(source, target, fs::copy_options::none, ec);
    if (ec)
    {
        error = "复制失败（" + toUtf8Path(source) + " → " + toUtf8Path(target) + "）：" + ec.message();
        return false;
    }
    JournalEntry entry;
    entry.actionId = action.id;
    entry.kind = "copy";
    entry.path = toUtf8Path(target);
    result.journal.entries.push_back(entry);
    return true;
}

bool copyTree(const Action& action, ExecResult& result, std::string& error)
{
    const fs::path source = pathFromUtf8(action.path);
    const fs::path destination = pathFromUtf8(action.destination);

    std::error_code ec;
    if (!fs::exists(source, ec))
    {
        result.warnings.push_back("源目录不存在，跳过：" + action.path);
        return true;
    }
    if (!fs::is_directory(source, ec))
    {
        error = "源不是目录：" + action.path;
        return false;
    }

    if (!fs::exists(destination, ec))
    {
        fs::create_directories(destination, ec);
        if (ec)
        {
            error = "创建目标目录失败（" + action.destination + "）：" + ec.message();
            return false;
        }
        JournalEntry entry;
        entry.actionId = action.id;
        entry.kind = "createDir";
        entry.path = action.destination;
        result.journal.entries.push_back(entry);
    }

    std::size_t copied = 0;
    fs::recursive_directory_iterator it(source, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec))
    {
        if (ec)
        {
            result.warnings.push_back("遍历源目录时跳过：" + ec.message());
            ec.clear();
            continue;
        }
        const fs::path relative = fs::relative(it->path(), source, ec);
        if (ec)
        {
            ec.clear();
            continue;
        }
        const fs::path target = destination / relative;
        if (it->is_directory(ec))
        {
            if (!fs::exists(target, ec))
            {
                fs::create_directories(target, ec);
                if (ec)
                {
                    error = "创建子目录失败（" + toUtf8Path(target) + "）：" + ec.message();
                    return false;
                }
                JournalEntry entry;
                entry.actionId = action.id;
                entry.kind = "createDir";
                entry.path = toUtf8Path(target);
                result.journal.entries.push_back(entry);
            }
        }
        else if (it->is_regular_file(ec))
        {
            if (!copyFileIfMissing(it->path(), target, action, result, error))
            {
                return false;
            }
            ++copied;
        }
    }

    result.log.push_back(
        "复制目录  " + action.path + " → " + action.destination + "（" + std::to_string(copied) + " 个文件）"
    );
    return true;
}

bool movePath(const fs::path& from, const fs::path& to, std::string& error)
{
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec)
    {
        return true;
    }

    // 跨卷 rename 会失败（ERROR_NOT_SAME_DEVICE）：退化为复制后删除
    ec.clear();
    if (fs::is_directory(from, ec))
    {
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        if (ec)
        {
            error = "跨卷复制失败（" + toUtf8Path(from) + " → " + toUtf8Path(to) + "）：" + ec.message();
            return false;
        }
        fs::remove_all(from, ec);
    }
    else
    {
        fs::copy_file(from, to, fs::copy_options::none, ec);
        if (ec)
        {
            error = "跨卷复制失败（" + toUtf8Path(from) + " → " + toUtf8Path(to) + "）：" + ec.message();
            return false;
        }
        fs::remove(from, ec);
    }
    if (ec)
    {
        error = "复制后删除源失败（" + toUtf8Path(from) + "）：" + ec.message();
        return false;
    }
    return true;
}

bool moveTree(const Action& action, ExecResult& result, std::string& error)
{
    const fs::path source = pathFromUtf8(action.path);
    const fs::path destination = pathFromUtf8(action.destination);

    std::error_code ec;
    if (!fs::exists(source, ec))
    {
        result.warnings.push_back("源目录不存在，跳过：" + action.path);
        return true;
    }
    if (!fs::is_directory(source, ec))
    {
        error = "源不是目录：" + action.path;
        return false;
    }
    if (!fs::exists(destination, ec))
    {
        fs::create_directories(destination, ec);
        if (ec)
        {
            error = "创建目标目录失败（" + action.destination + "）：" + ec.message();
            return false;
        }
        JournalEntry entry;
        entry.actionId = action.id;
        entry.kind = "createDir";
        entry.path = action.destination;
        result.journal.entries.push_back(entry);
    }

    std::size_t moved = 0;
    fs::directory_iterator it(source, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec))
    {
        if (ec)
        {
            result.warnings.push_back("遍历源目录时跳过：" + ec.message());
            ec.clear();
            continue;
        }
        const fs::path target = destination / it->path().filename();
        if (fs::exists(target, ec))
        {
            result.warnings.push_back("目标已存在，跳过：" + toUtf8Path(target));
            continue;
        }
        if (!movePath(it->path(), target, error))
        {
            return false;
        }
        JournalEntry entry;
        entry.actionId = action.id;
        entry.kind = "move";
        entry.from = toUtf8Path(it->path());
        entry.to = toUtf8Path(target);
        result.journal.entries.push_back(entry);
        ++moved;
    }

    result.log.push_back(
        "移动目录内容  " + action.path + " → " + action.destination + "（" + std::to_string(moved) +
        " 个条目）"
    );
    return true;
}

// 覆盖/删除文件前把原文件备份到 %TEMP%\osp-backup-*，回滚时还原。
// 随机名 + 仅允许回滚读取同一前缀下的备份，避免被篡改的日志借备份路径读写任意文件。
bool isSafeBackupPath(const fs::path& backup)
{
    std::error_code ec;
    const fs::path abs = fs::absolute(backup, ec).lexically_normal();
    const fs::path temp = fs::absolute(fs::temp_directory_path(ec), ec).lexically_normal();
    if (ec || !abs.is_absolute() || !temp.is_absolute())
    {
        return false;
    }
    std::string absText = toUtf8Path(abs);
    std::string tempText = toUtf8Path(temp);
    const auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        return text;
    };
    absText = lower(absText);
    tempText = lower(tempText);
    while (!tempText.empty() && (tempText.back() == '\\' || tempText.back() == '/'))
    {
        tempText.pop_back();
    }
    const std::string prefix = tempText + "\\osp-backup-";
    if (absText.size() <= prefix.size() || absText.compare(0, prefix.size(), prefix) != 0)
    {
        return false;
    }
    // 备份必须直接位于 %TEMP% 下（名字里不允许再出现路径分隔符）
    return absText.find_first_of("\\/", prefix.size()) == std::string::npos;
}

bool makeBackupPath(fs::path& backup, std::string& error)
{
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        unsigned char bytes[8] = {};
        if (::BCryptGenRandom(
                nullptr, bytes, static_cast<ULONG>(sizeof(bytes)), BCRYPT_USE_SYSTEM_PREFERRED_RNG
            ) != 0)
        {
            error = "生成备份文件名失败（BCryptGenRandom）";
            return false;
        }
        char buffer[17] = {};
        for (std::size_t i = 0; i < sizeof(bytes); ++i)
        {
            std::snprintf(buffer + i * 2, 3, "%02x", static_cast<unsigned int>(bytes[i]));
        }
        backup = fs::temp_directory_path() / (std::string("osp-backup-") + buffer);
        if (!fs::exists(backup))
        {
            return true;
        }
    }
    error = "无法生成唯一的备份文件名";
    return false;
}

bool backupTargetFile(const fs::path& target, std::string& backupUtf8, std::string& error)
{
    std::error_code ec;
    if (!fs::is_regular_file(target, ec))
    {
        error = "目标不是普通文件：" + toUtf8Path(target);
        return false;
    }
    fs::path backup;
    if (!makeBackupPath(backup, error))
    {
        return false;
    }
    fs::copy_file(target, backup, fs::copy_options::none, ec);
    if (ec)
    {
        error = "备份旧文件失败（" + toUtf8Path(target) + " → " + toUtf8Path(backup) + "）：" + ec.message();
        return false;
    }
    backupUtf8 = toUtf8Path(backup);
    return true;
}

// 单个文件复制（任务栏固定的快捷方式走这条）
bool copyOneFile(const Action& action, ExecResult& result, std::string& error)
{
    const std::filesystem::path source = osp::win7::pathFromUtf8(action.path);
    const std::filesystem::path target = osp::win7::pathFromUtf8(action.destination);
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec)
    {
        error = "创建目标目录失败：" + action.destination + "（" + ec.message() + "）";
        return false;
    }
    const bool targetExists = std::filesystem::exists(target, ec);
    std::string backupUtf8;
    if (targetExists)
    {
        if (!backupTargetFile(target, backupUtf8, error))
        {
            return false;
        }
    }
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error = "复制失败：" + action.path + " → " + action.destination + "（" + ec.message() + "）";
        if (!backupUtf8.empty())
        {
            std::error_code cleanupError;
            std::filesystem::remove(pathFromUtf8(backupUtf8), cleanupError);
        }
        return false;
    }
    JournalEntry entry;
    entry.actionId = action.id;
    if (targetExists)
    {
        entry.kind = "replaceFile";
        entry.backup = backupUtf8;
    }
    else
    {
        entry.kind = "copy";
    }
    entry.path = toUtf8Path(target);
    result.journal.entries.push_back(entry);
    result.log.push_back(action.id + "：完成");
    return true;
}

// 单个文件删除。文件本来就不在算成功——「取消固定」的目标就是它不在。
// 删除前备份并记 journal，回滚可以还原。
bool deleteOneFile(const Action& action, ExecResult& result, std::string& error)
{
    const std::filesystem::path target = osp::win7::pathFromUtf8(action.path);
    std::error_code ec;
    if (!std::filesystem::exists(target, ec))
    {
        return true;
    }
    if (!std::filesystem::is_regular_file(target, ec))
    {
        error = "目标不是普通文件：" + action.path;
        return false;
    }
    std::string backupUtf8;
    if (!backupTargetFile(target, backupUtf8, error))
    {
        return false;
    }
    if (!std::filesystem::remove(target, ec))
    {
        error = "删除失败：" + action.path + (ec ? "（" + ec.message() + "）" : "");
        std::error_code cleanupError;
        std::filesystem::remove(pathFromUtf8(backupUtf8), cleanupError);
        return false;
    }
    JournalEntry entry;
    entry.actionId = action.id;
    entry.kind = "deleteFile";
    entry.path = toUtf8Path(target);
    entry.backup = backupUtf8;
    result.journal.entries.push_back(entry);
    result.log.push_back(action.id + "：完成");
    return true;
}

// 单个文件复制（任务栏固定的快捷方式走这条）
// 静默创建宽带（PPPoE）连接：让 Windows 写进临时 pbk，再复制到默认用户配置目录。
//
// 为什么要经过临时文件：RasSetEntryProperties 支持指定 pbk 路径，但目标目录
// （默认用户的 Network\Connections\Pbk）在封装前不一定已被系统创建好；
// 先写到 %TEMP% 里、确认读得回来，再复制过去，任何一步失败都能明确报出来，
// 不会留下一个「看起来有、其实连不上」的半成品。
// %TEMP% 下的 PPPoE 探测目录用随机名并独占创建：固定名字
// （ospt-pppoe\probe.pbk）可能被同机其他用户预先占位/种重解析点，
// 而且所有提前返回都要把里面可能残留的凭据文件一起删掉。
struct PppoeTempCleanup
{
    std::filesystem::path dir;
    ~PppoeTempCleanup()
    {
        if (!dir.empty())
        {
            std::error_code cleanupError;
            std::filesystem::remove_all(dir, cleanupError);
        }
    }
};

bool pppoeCreate(const Action& action, ExecResult& result, std::string& error)
{
    const std::filesystem::path target = osp::win7::pathFromUtf8(action.destination);
    std::error_code ec;
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path(ec);
    if (ec || tempRoot.empty())
    {
        error = "无法取得临时目录：" + (ec ? ec.message() : std::string("空路径"));
        return false;
    }

    std::filesystem::path tempDir;
    for (int attempt = 0; attempt < 16 && tempDir.empty(); ++attempt)
    {
        unsigned char bytes[8] = {};
        if (::BCryptGenRandom(
                nullptr, bytes, static_cast<ULONG>(sizeof(bytes)), BCRYPT_USE_SYSTEM_PREFERRED_RNG
            ) != 0)
        {
            error = "生成临时目录名失败（BCryptGenRandom）";
            return false;
        }
        char suffix[17] = {};
        for (std::size_t i = 0; i < sizeof(bytes); ++i)
        {
            std::snprintf(suffix + i * 2, 3, "%02x", static_cast<unsigned int>(bytes[i]));
        }
        const std::filesystem::path candidate = tempRoot / (std::string("ospt-pppoe-") + suffix);
        std::error_code dirError;
        if (std::filesystem::create_directory(candidate, dirError))
        {
            tempDir = candidate;
        }
        else if (dirError)
        {
            error = "创建 PPPoE 临时目录失败：" + dirError.message();
            return false;
        }
    }
    if (tempDir.empty())
    {
        error = "无法生成唯一的 PPPoE 临时目录";
        return false;
    }
    PppoeTempCleanup tempCleanup{tempDir};
    const std::string tempPbk = osp::win7::toUtf8Path(tempDir / "probe.pbk");

    std::string createError;
    if (!osp::netcfg::createPppoeEntry(
            tempPbk, action.connName, action.connUser, action.connPassword, createError
        ))
    {
        error = createError;
        return false;
    }
    if (!createError.empty())
    {
        // 条目建好但凭据没写进去：如实告警，不当成成功掩盖过去
        result.warnings.push_back(action.id + "：" + createError);
    }

    // 读回确认 Windows 真的接受了这个条目（写失败却不报错是 RAS 的常见坑）
    std::string readUser;
    std::string readError;
    if (!osp::netcfg::readPppoeEntry(tempPbk, action.connName, readUser, readError))
    {
        error = "创建后读不回宽带连接：" + readError;
        return false;
    }
    // 账号密码是否真的落进了电话簿，只能读回来才知道：RasSetCredentials 会返回 0
    // 却没写进指定的 pbk（实测如此）。所以这里核对一次，没写进去就如实告警，
    // 不要让用户以为「已经存好密码了」。
    if (!action.connUser.empty() && readUser != action.connUser)
    {
        result.warnings.push_back(
            action.id + "：账号密码未能写入电话簿（Windows 未持久化），首次连接时需要用户自己填"
        );
    }

    std::error_code copyError;
    std::filesystem::create_directories(target.parent_path(), copyError);
    std::filesystem::copy_file(
        osp::win7::pathFromUtf8(tempPbk), target, std::filesystem::copy_options::overwrite_existing, copyError
    );
    if (copyError)
    {
        error = "复制宽带连接配置失败：" + action.destination + "（" + copyError.message() + "）";
        return false;
    }
    // 临时目录（含 pbk 里的凭据）由 tempCleanup 在返回时统一删除；
    // 删不掉不影响复制结果，忽略清理错误。
    result.log.push_back(action.id + "：完成");
    return true;
}

bool isReparsePointPath(const fs::path& path)
{
    const DWORD attributes = ::GetFileAttributesW(path.wstring().c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

std::string normalizePathKey(const fs::path& path)
{
    std::error_code ec;
    std::string text = toUtf8Path(fs::absolute(path, ec).lexically_normal());
    if (ec)
    {
        text = toUtf8Path(path.lexically_normal());
    }
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    while (text.size() > 1 && (text.back() == '\\' || text.back() == '/'))
    {
        text.pop_back();
    }
    return text;
}

std::string envUtf8(const wchar_t* name)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = ::GetEnvironmentVariableW(name, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    return toUtf8(std::wstring(buffer, length));
}

bool pathKeyUnder(const std::string& key, const std::string& root)
{
    if (root.empty())
    {
        return false;
    }
    return key == root ||
        (key.size() > root.size() && key.compare(0, root.size(), root) == 0 && key[root.size()] == '\\');
}

// deleteTreeContents 是破坏性操作：拒绝磁盘根、系统目录、用户配置根与重解析点，
// 避免配置写错/路径为空时把系统盘或用户目录清掉。
std::string protectedDeleteReason(const fs::path& path)
{
    std::error_code ec;
    const fs::path abs = fs::absolute(path, ec).lexically_normal();
    if (ec || !abs.is_absolute())
    {
        return "不是绝对路径";
    }
    if (abs == abs.root_path() || abs.parent_path() == abs)
    {
        return "磁盘根目录";
    }
    const std::string key = normalizePathKey(abs);

    wchar_t windowsBuffer[MAX_PATH * 2] = {};
    const UINT windowsLength =
        ::GetSystemWindowsDirectoryW(windowsBuffer, static_cast<UINT>(std::size(windowsBuffer)));
    if (windowsLength > 0 && windowsLength < std::size(windowsBuffer))
    {
        const std::string windows = normalizePathKey(fs::path(std::wstring(windowsBuffer, windowsLength)));
        if (key == windows)
        {
            return "%SystemRoot%";
        }
        for (const char* relative : {"system32", "syswow64", "winsxs", "boot"})
        {
            if (pathKeyUnder(
                    key, normalizePathKey(fs::path(std::wstring(windowsBuffer, windowsLength)) / relative)
                ))
            {
                return std::string("%SystemRoot%\\") + relative;
            }
        }
    }

    const std::string systemDrive = envUtf8(L"SystemDrive");
    const std::string usersRoot =
        systemDrive.empty() ? std::string() : normalizePathKey(fs::path(systemDrive + "\\Users"));
    if (!usersRoot.empty() && pathKeyUnder(key, usersRoot))
    {
        if (key == usersRoot)
        {
            return "Users 根目录";
        }
        const std::string rest = key.substr(usersRoot.size() + 1);
        if (rest.find('\\') == std::string::npos)
        {
            return "用户配置根目录";
        }
    }

    for (const wchar_t* name :
         {L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramData", L"USERPROFILE", L"PUBLIC"})
    {
        const std::string root = envUtf8(name);
        if (!root.empty() && key == normalizePathKey(fs::path(root)))
        {
            return "受保护目录（" + normalizePathKey(fs::path(root)) + "）";
        }
    }
    return std::string();
}

bool deleteTreeContents(const Action& action, ExecResult& result, std::string& error)
{
    const fs::path root = pathFromUtf8(action.path);
    if (const std::string reason = protectedDeleteReason(root); !reason.empty())
    {
        error = "拒绝清空受保护路径（" + reason + "）：" + action.path;
        return false;
    }
    std::error_code ec;
    if (!fs::exists(root, ec))
    {
        result.warnings.push_back("路径不存在，跳过：" + action.path);
        return true;
    }
    if (isReparsePointPath(root) || fs::is_symlink(root, ec))
    {
        error = "拒绝清空重解析点/符号链接：" + action.path;
        return false;
    }

    // 文件：直接删（残留的 unattend.xml 这类单文件清理走同一条路径）
    if (fs::is_regular_file(root, ec))
    {
        fs::remove(root, ec);
        if (ec)
        {
            error = "删除文件失败（" + action.path + "）：" + ec.message();
            return false;
        }
        result.log.push_back("删除文件  " + action.path);
        return true;
    }

    if (!fs::is_directory(root, ec))
    {
        error = "既不是文件也不是目录：" + action.path;
        return false;
    }

    std::size_t removed = 0;
    std::size_t failed = 0;
    fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec))
    {
        if (ec)
        {
            result.warnings.push_back("遍历目录时跳过：" + ec.message());
            ec.clear();
            continue;
        }
        if (isReparsePointPath(it->path()) || it->is_symlink(ec))
        {
            result.warnings.push_back("跳过重解析点：" + toUtf8Path(it->path()));
            continue;
        }
        std::error_code removeError;
        fs::remove_all(it->path(), removeError);
        if (removeError)
        {
            ++failed;
            result.warnings.push_back("删除失败（" + toUtf8Path(it->path()) + "）：" + removeError.message());
        }
        else
        {
            ++removed;
        }
    }

    result.log.push_back(
        "清空目录  " + action.path + "（删除 " + std::to_string(removed) + " 个条目，失败 " +
        std::to_string(failed) + " 个）"
    );
    return true;
}

bool registryDeleteKey(const Action& action, ExecResult& result, std::string& error)
{
    regio::Hive hive;
    if (!regio::parseHive(action.hive, hive, error))
    {
        return false;
    }
    if (!regio::deleteTree(hive, action.key, error))
    {
        return false;
    }
    result.log.push_back("RegDeleteTree  " + action.hive + "\\" + action.key);
    return true;
}

bool bcdTimeoutSet(const Action& action, ExecResult& result, std::string& error)
{
    if (action.program.empty())
    {
        error = "没有 bcdedit.exe 的路径";
        return false;
    }

    const std::string bcd = quoteIfNeeded(action.program);
    std::uint32_t enumCode = 0;
    std::string enumOutput;
    std::string enumError;
    const bool enumOk = dism::runCommandCaptured(bcd + " /enum {bootmgr}", enumCode, enumOutput, enumError);
    int oldSeconds = -1;
    const bool haveOld = enumOk && parseBcdTimeout(enumOutput, oldSeconds);

    std::uint32_t code = 0;
    const std::string commandLine = bcd + " /set {bootmgr} timeout " + std::to_string(action.dword);
    if (!dism::runCommand(commandLine, code, error))
    {
        return false;
    }
    result.log.push_back("执行  " + commandLine + "  → 退出码 " + std::to_string(code));
    if (code != 0)
    {
        error = "bcdedit 退出码非 0（" + std::to_string(code) + "）：" + commandLine;
        return false;
    }

    if (haveOld)
    {
        JournalEntry entry;
        entry.actionId = action.id;
        entry.kind = "bcdTimeout";
        entry.oldSeconds = oldSeconds;
        result.journal.entries.push_back(entry);
        result.log.push_back("原启动菜单超时 = " + std::to_string(oldSeconds) + " 秒，已记入回滚日志");
    }
    else
    {
        result.warnings.push_back("读不到原来的启动菜单超时（bcdedit /enum 解析失败），回滚需要手工执行 "
                                  "bcdedit /set {bootmgr} timeout <原值>");
    }
    return true;
}

// 写进离线挂载的用户 hive（Users\Default\NTUSER.DAT）。
// 流程：Load -> 建键 -> 读旧值进 journal -> 写 -> Unload。
// 失败时也必须卸载：LoadedHive 的析构会做，这里再显式调一次以拿到错误信息。

// 回读校验用：写入的值与期望一致吗
bool matchesExpected(const Action& action, const regio::Value& value, bool exists)
{
    if (!exists)
    {
        return false;
    }
    switch (value.type)
    {
    case regio::ValueType::Dword:
        return value.dword == action.dword;
    case regio::ValueType::Qword:
        return value.qword == action.qword;
    case regio::ValueType::String:
    case regio::ValueType::ExpandString:
        return value.text == action.text;
    case regio::ValueType::MultiString:
        return value.multi == action.multi;
    case regio::ValueType::Binary:
        return true; // 二进制比较留给调用方，这里不重复实现
    }
    return false;
}

bool hiveSet(const Action& action, ExecResult& result, std::string& error)
{
    if (action.hiveFile.empty())
    {
        error = action.id + "：hiveFile 为空";
        return false;
    }

    regio::LoadedHive hive;
    std::string loadError;
    if (!hive.load(action.hiveFile, action.hiveName, loadError))
    {
        error = action.id + "：" + loadError;
        return false;
    }

    bool ok = true;
    {
        // 子键可能还不存在（新用户的默认配置里 User Shell Folders 一般有，但不能假设）
        std::string keyError;
        regio::Key key = regio::openUserHiveKey(action.hiveName, action.key, true, keyError);
        if (!key.valid())
        {
            if (!regio::createUserHiveKey(action.hiveName, action.key, key, keyError))
            {
                error = action.id + "：建键失败 " + action.key + " —— " + keyError;
                ok = false;
            }
        }

        if (ok && key.valid())
        {
            regio::Value previous;
            bool existed = false;
            if (!regio::readValue(key, action.valueName, previous, existed, error))
            {
                ok = false;
            }
            else
            {
                JournalEntry entry = journalOfValue(action, previous, existed);
                entry.kind = "hiveRegistry";
                entry.hiveFile = action.hiveFile;
                entry.hiveName = action.hiveName;
                result.journal.entries.push_back(entry);

                if (!regio::writeValue(key, action.valueName, valueOf(action), error))
                {
                    if (action.tolerateFailure)
                    {
                        result.warnings.push_back(
                            action.id + "：写入被系统拒绝，已跳过（" + action.key + "\\" + action.valueName +
                            "）：" + error
                        );
                        error.clear();
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else
                {
                    // 写后回读：某些系统键（如 IE 的 Main）带拒绝写入的 ACL，
                    // 会出现「写入返回成功但值根本没进去」的静默失败（实测 reg.exe
                    // 在这种键上就返回 0 却查不到值）。不校验就等于假装做成了。
                    regio::Value readBack;
                    bool existsAfter = false;
                    std::string readError;
                    const bool verified =
                        regio::readValue(key, action.valueName, readBack, existsAfter, readError) &&
                        matchesExpected(action, readBack, existsAfter);
                    if (!verified)
                    {
                        if (action.tolerateFailure)
                        {
                            error.clear();
                        }
                        result.warnings.push_back(
                            action.id + "：写入后回读不一致（该键可能被系统保护，拒绝写入）：" + action.key +
                            "\\" + action.valueName + "（" + readError + "）"
                        );
                    }
                    else
                    {
                        result.log.push_back(
                            "HiveSet  " + action.hiveFile + "  [" + action.key + "] \"" + action.valueName +
                            "\" (" + action.valueType + ") = " + actionValueText(action)
                        );
                    }
                }
            }
        }
    }

    std::string unloadError;
    if (!hive.unload(unloadError))
    {
        result.warnings.push_back(unloadError);
    }
    return ok;
}

bool executeOne(const Action& action, ExecResult& result, std::string& error)
{
    switch (action.kind)
    {
    case ActionKind::RegistrySet:
        return registrySet(action, result, error);
    case ActionKind::RegistryDelete:
        return registryDelete(action, result, error);
    case ActionKind::RunCommand:
        return runCommand(action, result, error);
    case ActionKind::MakeDirectory:
        return createDirectory(action, result, error);
    case ActionKind::CopyTree:
        return copyTree(action, result, error);
    case ActionKind::MoveTree:
        return moveTree(action, result, error);
    case ActionKind::DeleteTree:
        return deleteTreeContents(action, result, error);
    case ActionKind::BcdTimeout:
        return bcdTimeoutSet(action, result, error);
    case ActionKind::RegistryDeleteKey:
        return registryDeleteKey(action, result, error);
    case ActionKind::FileCopy:
        return copyOneFile(action, result, error);
    case ActionKind::FileDelete:
        return deleteOneFile(action, result, error);
    case ActionKind::PppoeCreate:
        return pppoeCreate(action, result, error);
    case ActionKind::HiveSet:
        return hiveSet(action, result, error);
    }
    error = "未知的动作类型";
    return false;
}

// ---------------------------------------------------------------- 回滚辅助

regio::Value valueOfEntry(const JournalEntry& entry)
{
    regio::Value value;
    std::string error;
    regio::parseValueType(entry.valueType, value.type, error);
    value.text = entry.text;
    value.dword = entry.dword;
    value.qword = entry.qword;
    value.multi = entry.multi;
    value.bytes = hexDecode(entry.bytesHex);
    return value;
}

std::string system32ExePath(const wchar_t* name)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const UINT length = ::GetSystemDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    fs::path path(std::wstring(buffer, length));
    path /= name;
    return toUtf8Path(path);
}

// 旧版 journal（schemaVersion=1）只存撤销命令字符串。只识别本工具当年生成过的
// 两种格式，并丢弃其中的程序路径，回滚时改用 System32 下的系统程序重建命令。
bool parseLegacyUndoCommand(const std::string& raw, JournalEntry& entry, std::string& error)
{
    const std::string command = trim(raw);
    if (command.empty())
    {
        error = "撤销命令为空";
        return false;
    }
    const std::string lower = lowerAscii(command);
    const auto basenameMatches = [](const std::string& prefix, const char* expected) {
        std::string text = trim(prefix);
        if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
        {
            text = text.substr(1, text.size() - 2);
        }
        const std::size_t pos = text.find_last_of("\\/");
        const std::string name = lowerAscii(pos == std::string::npos ? text : text.substr(pos + 1));
        return name == expected;
    };

    for (const char* suffix : {" /hibernate off", " /h off"})
    {
        const std::string tail(suffix);
        if (command.size() > tail.size() && lower.compare(lower.size() - tail.size(), tail.size(), tail) == 0)
        {
            const std::string prefix = command.substr(0, command.size() - tail.size());
            if (basenameMatches(prefix, "powercfg.exe"))
            {
                entry.kind = "hibernateOff";
                return true;
            }
        }
    }

    const std::string marker = " /set {bootmgr} timeout ";
    const std::size_t pos = lower.rfind(marker);
    if (pos != std::string::npos)
    {
        const std::string prefix = command.substr(0, pos);
        const std::string value = trim(command.substr(pos + marker.size()));
        if (basenameMatches(prefix, "bcdedit.exe") && !value.empty() &&
            std::all_of(value.begin(), value.end(), [](unsigned char ch) {
                return std::isdigit(ch) != 0;
            }))
        {
            try
            {
                const long long seconds = std::stoll(value);
                if (seconds >= 0 && seconds <= 31536000)
                {
                    entry.kind = "bcdTimeout";
                    entry.oldSeconds = static_cast<int>(seconds);
                    return true;
                }
            }
            catch (const std::exception&)
            {}
        }
    }

    error = "不支持的旧版撤销命令：" + command;
    return false;
}

bool rollbackOne(const JournalEntry& entry, bool dryRun, ExecResult& result, std::string& error)
{
    if (entry.kind == "registry")
    {
        regio::Hive hive;
        if (!regio::parseHive(entry.hive, hive, error))
        {
            return false;
        }
        if (dryRun)
        {
            result.log.push_back(
                entry.existed
                    ? "将还原注册表值  " + entry.hive + "\\" + entry.key + "  \"" + entry.valueName + "\""
                    : "将删除注册表值  " + entry.hive + "\\" + entry.key + "  \"" + entry.valueName + "\""
            );
            return true;
        }
        regio::Key key = regio::create(hive, entry.key, error);
        if (!key.valid())
        {
            return false;
        }
        if (entry.existed)
        {
            if (!regio::writeValue(key, entry.valueName, valueOfEntry(entry), error))
            {
                return false;
            }
            result.log.push_back(
                "还原注册表值  " + entry.hive + "\\" + entry.key + "  \"" + entry.valueName + "\""
            );
        }
        else
        {
            if (!regio::deleteValue(key, entry.valueName, error))
            {
                return false;
            }
            result.log.push_back(
                "删除注册表值  " + entry.hive + "\\" + entry.key + "  \"" + entry.valueName + "\""
            );
        }
        return true;
    }

    if (entry.kind == "hiveRegistry")
    {
        if (entry.hiveFile.empty() || entry.hiveName.empty())
        {
            error = "回滚条目缺少离线 hive 文件或挂载名";
            return false;
        }
        if (dryRun)
        {
            result.log.push_back(
                entry.existed ? "将还原离线注册表值  " + entry.hiveFile + " [" + entry.key + "] \"" +
                        entry.valueName + "\""
                              : "将删除离线注册表值  " + entry.hiveFile + " [" + entry.key + "] \"" +
                        entry.valueName + "\""
            );
            return true;
        }
        regio::LoadedHive hive;
        std::string loadError;
        if (!hive.load(entry.hiveFile, entry.hiveName, loadError))
        {
            error = loadError;
            return false;
        }
        std::string keyError;
        regio::Key key = regio::openUserHiveKey(entry.hiveName, entry.key, true, keyError);
        if (!key.valid())
        {
            if (!regio::createUserHiveKey(entry.hiveName, entry.key, key, keyError))
            {
                error = "回滚建键失败 " + entry.key + " —— " + keyError;
                return false;
            }
        }
        if (entry.existed)
        {
            if (!regio::writeValue(key, entry.valueName, valueOfEntry(entry), error))
            {
                return false;
            }
            result.log.push_back(
                "还原离线注册表值  " + entry.hiveFile + " [" + entry.key + "] \"" + entry.valueName + "\""
            );
        }
        else
        {
            if (!regio::deleteValue(key, entry.valueName, error))
            {
                return false;
            }
            result.log.push_back(
                "删除离线注册表值  " + entry.hiveFile + " [" + entry.key + "] \"" + entry.valueName + "\""
            );
        }
        return true;
    }

    if (entry.kind == "bcdTimeout")
    {
        if (entry.oldSeconds < 0 || entry.oldSeconds > 31536000)
        {
            error = "回滚日志里的启动菜单超时数值无效";
            return false;
        }
        const std::string bcd = system32ExePath(L"bcdedit.exe");
        if (bcd.empty())
        {
            error = "无法定位 System32\\bcdedit.exe";
            return false;
        }
        const std::string command =
            quoteIfNeeded(bcd) + " /set {bootmgr} timeout " + std::to_string(entry.oldSeconds);
        if (dryRun)
        {
            result.log.push_back("将执行撤销命令  " + command);
            return true;
        }
        std::uint32_t code = 0;
        if (!dism::runCommand(command, code, error))
        {
            return false;
        }
        result.log.push_back("撤销命令  " + command + "  → 退出码 " + std::to_string(code));
        if (code != 0)
        {
            result.warnings.push_back("撤销命令退出码非 0：" + command);
        }
        return true;
    }

    if (entry.kind == "hibernateOff")
    {
        const std::string powercfg = system32ExePath(L"powercfg.exe");
        if (powercfg.empty())
        {
            error = "无法定位 System32\\powercfg.exe";
            return false;
        }
        const std::string command = quoteIfNeeded(powercfg) + " /hibernate off";
        if (dryRun)
        {
            result.log.push_back("将执行撤销命令  " + command);
            return true;
        }
        std::uint32_t code = 0;
        if (!dism::runCommand(command, code, error))
        {
            return false;
        }
        result.log.push_back("撤销命令  " + command + "  → 退出码 " + std::to_string(code));
        if (code != 0)
        {
            result.warnings.push_back("撤销命令退出码非 0：" + command);
        }
        return true;
    }

    if (entry.kind == "command")
    {
        error = "拒绝执行回滚日志里的命令字符串（仅允许结构化撤销动作）：" + entry.actionId;
        return false;
    }

    if (entry.kind == "replaceFile" || entry.kind == "deleteFile")
    {
        const fs::path backup = pathFromUtf8(entry.backup);
        if (entry.backup.empty() || !isSafeBackupPath(backup))
        {
            error = "回滚备份路径不在允许范围（应为 %TEMP%\\osp-backup-*）：" + entry.backup;
            return false;
        }
        if (dryRun)
        {
            result.log.push_back("将还原  " + entry.path + "（来自备份 " + entry.backup + "）");
            return true;
        }
        std::error_code ec;
        if (!fs::exists(backup, ec))
        {
            result.warnings.push_back("回滚备份已不存在，无法还原：" + entry.path);
            return true;
        }
        const fs::path target = pathFromUtf8(entry.path);
        if (target.empty() || entry.path.empty())
        {
            error = "回滚条目缺少目标路径";
            return false;
        }
        fs::create_directories(target.parent_path(), ec);
        if (ec)
        {
            error = "回滚创建目标目录失败（" + entry.path + "）：" + ec.message();
            return false;
        }
        fs::copy_file(backup, target, fs::copy_options::overwrite_existing, ec);
        if (ec)
        {
            error = "回滚还原文件失败（" + entry.path + "）：" + ec.message();
            return false;
        }
        fs::remove(backup, ec);
        result.log.push_back("还原  " + entry.path);
        return true;
    }

    if (entry.kind == "move")
    {
        if (dryRun)
        {
            result.log.push_back("将移回  " + entry.to + " → " + entry.from);
            return true;
        }
        const fs::path from = pathFromUtf8(entry.from);
        const fs::path to = pathFromUtf8(entry.to);
        std::error_code ec;
        if (!fs::exists(to, ec))
        {
            result.warnings.push_back("回滚时源已不存在：" + entry.to);
            return true;
        }
        if (fs::exists(from, ec))
        {
            result.warnings.push_back("回滚目标已存在，跳过：" + entry.from);
            return true;
        }
        if (!movePath(to, from, error))
        {
            return false;
        }
        result.log.push_back("移回  " + entry.to + " → " + entry.from);
        return true;
    }

    if (entry.kind == "copy" || entry.kind == "createDir")
    {
        if (dryRun)
        {
            result.log.push_back("将删除  " + entry.path);
            return true;
        }
        const fs::path path = pathFromUtf8(entry.path);
        if (const std::string reason = protectedDeleteReason(path); !reason.empty())
        {
            error = "拒绝回滚删除受保护路径（" + reason + "）：" + entry.path;
            return false;
        }
        std::error_code ec;
        if (!fs::exists(path, ec))
        {
            return true;
        }
        if (entry.kind == "createDir")
        {
            fs::remove(path, ec); // 只删空目录
        }
        else
        {
            fs::remove(path, ec);
        }
        if (ec)
        {
            result.warnings.push_back("回滚删除失败（" + entry.path + "）：" + ec.message());
            return true;
        }
        result.log.push_back("删除  " + entry.path);
        return true;
    }

    result.warnings.push_back("未知的回滚条目类型：" + entry.kind);
    return true;
}

} // namespace

// ---------------------------------------------------------------- 动作类型

const char* actionKindId(ActionKind kind)
{
    switch (kind)
    {
    case ActionKind::RegistrySet:
        return "registrySet";
    case ActionKind::RegistryDelete:
        return "registryDelete";
    case ActionKind::RunCommand:
        return "runCommand";
    case ActionKind::MakeDirectory:
        return "createDirectory";
    case ActionKind::CopyTree:
        return "copyTree";
    case ActionKind::MoveTree:
        return "moveTree";
    case ActionKind::DeleteTree:
        return "deleteTree";
    case ActionKind::BcdTimeout:
        return "bcdTimeout";
    case ActionKind::RegistryDeleteKey:
        return "registryDeleteKey";
    case ActionKind::HiveSet:
        return "hiveSet";
    case ActionKind::FileCopy:
        return "fileCopy";
    case ActionKind::FileDelete:
        return "fileDelete";
    case ActionKind::PppoeCreate:
        return "pppoeCreate";
    }
    return "unknown";
}

// ---------------------------------------------------------------- 选项

Options defaultOptions()
{
    Options options;
    options.systemDrive = normalizeDir(env("SystemDrive"));
    options.userProfile = env("USERPROFILE");
    options.publicProfile = env("PUBLIC");
    options.windowsDir = env("SystemRoot");
    options.tempDir = env("TEMP");
    options.defaultUserProfile = joinPath(options.systemDrive, "Users\\Default");
    return options;
}

// ---------------------------------------------------------------- 构建计划

namespace {

// 现场取物理内存 MB（Options 没给注入值时用）
int detectPhysicalMemoryMb()
{
    MEMORYSTATUSEX status = {};
    status.dwLength = sizeof(status);
    if (::GlobalMemoryStatusEx(&status) != FALSE)
    {
        return static_cast<int>(status.ullTotalPhys / (1024ull * 1024ull));
    }
    return 0;
}

} // namespace

// 目标分区的剩余空间（MB）。SC 在部署时也做这件事：算出来的最大值放不下就不写
// （日志 "Less than maximum | <剩余> | <最大值>"，然后回退到智能选盘）。
// 返回 -1 表示查不到（盘符不存在 / 未就绪），调用方据此跳过这项检查。
int freeSpaceMbForDrive(const std::string& drive)
{
    const std::filesystem::path path = osp::win7::pathFromUtf8(normalizeDir(drive));
    ULARGE_INTEGER freeBytes{};
    if (::GetDiskFreeSpaceExW(path.c_str(), &freeBytes, nullptr, nullptr) == 0)
    {
        return -1;
    }
    return static_cast<int>(freeBytes.QuadPart / (1024ull * 1024ull));
}
std::string pageFileSizeFields(const config::Optimization& opt, int physicalMemoryMb)
{
    const std::string mode = opt.pageFileSizeMode.empty() ? "system" : opt.pageFileSizeMode;

    if (mode == "system")
    {
        // SC 的两个单选都不选：交给系统管理
        return "0 0";
    }

    if (mode == "multiplier")
    {
        // SC 这一路是「物理内存(MB) × 倍数」，倍数取自 StrToFloat，允许 1.5 这种小数；
        // 乘完再取整（Delphi 的 Round = 四舍六入五成双，这里用 nearbyint 对齐同一语义，
        // 否则 1.5 倍在奇数 MB 上会差 1 MB）。
        if (opt.pageFileMinMultiplier <= 0.0 || opt.pageFileMaxMultiplier <= 0.0)
        {
            return std::string();
        }
        if (opt.pageFileMinMultiplier > opt.pageFileMaxMultiplier)
        {
            return std::string();
        }
        if (physicalMemoryMb <= 0)
        {
            return std::string();
        }
        const double minMb =
            std::nearbyint(static_cast<double>(physicalMemoryMb) * opt.pageFileMinMultiplier);
        const double maxMb =
            std::nearbyint(static_cast<double>(physicalMemoryMb) * opt.pageFileMaxMultiplier);
        if (minMb < 1.0 || maxMb < 1.0)
        {
            // 倍数小到不足 1 MB：写进去只会让系统忽略这条 pagefile，不如如实报不完整
            return std::string();
        }
        return std::to_string(static_cast<long long>(minMb)) + " " +
            std::to_string(static_cast<long long>(maxMb));
    }

    if (mode == "fixed")
    {
        if (opt.pageFileMinFixedMb <= 0 || opt.pageFileMaxFixedMb <= 0)
        {
            return std::string();
        }
        if (opt.pageFileMinFixedMb > opt.pageFileMaxFixedMb)
        {
            return std::string();
        }
        return std::to_string(opt.pageFileMinFixedMb) + " " + std::to_string(opt.pageFileMaxFixedMb);
    }

    // 认不出的模式不猜
    return std::string();
}

Plan build(const config::Config& cfg, const Options& options)
{
    Plan plan;
    plan.ok = true;

    Options opt = options;
    const Options defaults = defaultOptions();
    if (opt.systemDrive.empty())
    {
        opt.systemDrive = defaults.systemDrive;
    }
    if (opt.userProfile.empty())
    {
        opt.userProfile = defaults.userProfile;
    }
    if (opt.publicProfile.empty())
    {
        opt.publicProfile = defaults.publicProfile;
    }
    if (opt.windowsDir.empty())
    {
        opt.windowsDir = defaults.windowsDir;
    }
    if (opt.tempDir.empty())
    {
        opt.tempDir = defaults.tempDir;
    }
    if (opt.defaultUserProfile.empty())
    {
        opt.defaultUserProfile = joinPath(normalizeDir(opt.systemDrive), "Users\\Default");
    }
    opt.systemDrive = normalizeDir(opt.systemDrive);
    opt.windowsDir = normalizeDir(opt.windowsDir);

    if (opt.systemDrive.empty())
    {
        plan.ok = false;
        plan.error = "无法确定系统盘路径（%SystemDrive% 为空）";
        return plan;
    }

    const auto defer = [&plan](std::string field, std::string reason) {
        Deferred item;
        item.sourceField = std::move(field);
        item.reason = std::move(reason);
        plan.deferred.push_back(std::move(item));
    };

    // ------------------------------------------------------------ 系统信息
    // 启动菜单等待时间是 BCD 的 {bootmgr} timeout，不是 unattend 元素 ——
    // 早期版本只把它存进 cfg.json，界面上填了也不生效。0 = 不修改。
    if (cfg.systemInfo.bootMenuTimeoutSec > 0)
    {
        if (opt.windowsDir.empty())
        {
            plan.warnings.push_back("无法确定 %SystemRoot%，已跳过设置启动菜单时间");
        }
        else
        {
            Action action;
            action.kind = ActionKind::BcdTimeout;
            action.id = "systemInfo.bootMenuTimeoutSec";
            action.group = "系统信息";
            action.title = "设置启动菜单等待时间（BCD {bootmgr} timeout）";
            action.sourceField = "systemInfo.bootMenuTimeoutSec";
            action.program = joinPath(opt.windowsDir, "System32\\bcdedit.exe");
            action.dword = static_cast<std::uint32_t>(cfg.systemInfo.bootMenuTimeoutSec);
            action.requiresReboot = true;
            action.note = "改的是引导菜单的等待秒数；执行时先读原值，回滚能写回去";
            plan.actions.push_back(std::move(action));
        }
    }

    // ------------------------------------------------------------ 系统优化
    if (cfg.optimization.closeNumLock)
    {
        Action action = makeRegistryAction(
            ActionKind::RegistrySet,
            "optimization.closeNumLock",
            "系统优化",
            "关闭笔记本小键盘（登录时 NumLock 默认关闭）",
            "optimization.closeNumLock",
            "HKU\\.DEFAULT",
            "Control Panel\\Keyboard",
            "InitialKeyboardIndicators",
            "sz"
        );
        action.text = "2";
        action.note = "2 = 登录时 NumLock 关闭；写在 .DEFAULT 上，对所有新用户生效";
        plan.actions.push_back(std::move(action));
    }

    if (cfg.optimization.autoNetworkLocation || !cfg.optimization.networkLocation.empty())
    {
        // Win7 首次连到网络会弹「设置网络位置」向导，把无人值守卡住；应答文件的
        // NetworkLocation 只在 OOBE 生效，实测拦不住它（Win7 实测）。
        // 关掉的是「键」本身：Control\Network\NewNetworkWindowOff 存在即可，不看值。
        Action action = makeRegistryAction(
            ActionKind::RegistrySet,
            "optimization.networkLocation",
            "系统优化",
            "关闭「设置网络位置」向导",
            "optimization.networkLocation",
            "HKLM",
            "SYSTEM\\CurrentControlSet\\Control\\Network\\NewNetworkWindowOff",
            "",
            "dword"
        );
        action.dword = 1;
        plan.actions.push_back(std::move(action));
    }

    if (cfg.optimization.enableHibernate)
    {
        if (opt.windowsDir.empty())
        {
            plan.warnings.push_back("无法确定 %SystemRoot%，已跳过开启休眠");
        }
        else
        {
            Action action;
            action.kind = ActionKind::RunCommand;
            action.id = "optimization.enableHibernate";
            action.group = "系统优化";
            action.title = "开启系统休眠";
            action.sourceField = "optimization.enableHibernate";
            action.program = joinPath(opt.windowsDir, "System32\\powercfg.exe");
            action.arguments = "/hibernate on";
            action.undoCommand =
                quoteIfNeeded(joinPath(opt.windowsDir, "System32\\powercfg.exe")) + " /hibernate off";
            action.undoKind = "hibernateOff";
            action.note = "开启后会创建 hiberfil.sys；不需要时可在系统里再关掉（回滚会替你关）";
            plan.actions.push_back(std::move(action));
        }
    }

    if (cfg.optimization.closeRebootDialog)
    {
        const std::string key = "SOFTWARE\\Policies\\Microsoft\\Windows NT\\Reliability";

        Action on = makeRegistryAction(
            ActionKind::RegistrySet,
            "optimization.closeRebootDialog.reasonOn",
            "系统优化",
            "关闭关机事件跟踪（不再要求填写原因）",
            "optimization.closeRebootDialog",
            "HKLM",
            key,
            "ShutdownReasonOn",
            "dword"
        );
        on.dword = 0;
        on.note = "策略键，对所有用户生效";
        plan.actions.push_back(std::move(on));

        Action ui = makeRegistryAction(
            ActionKind::RegistrySet,
            "optimization.closeRebootDialog.reasonUi",
            "系统优化",
            "关闭关机事件跟踪界面",
            "optimization.closeRebootDialog",
            "HKLM",
            key,
            "ShutdownReasonUI",
            "dword"
        );
        ui.dword = 0;
        plan.actions.push_back(std::move(ui));
    }

    // 转移虚拟内存：启用条件是三个入口任一（主窗体 Cb_MovePageFile = 智能转移，
    // 或 TMFFUN 页里指定了盘符/目录）。三者都没有就整段不做。
    const bool pageFileEnabled = !cfg.optimization.pageFileTarget.empty() ||
        cfg.optimization.autoPagefileDrive || !cfg.optimization.pageFileDrive.empty();
    if (pageFileEnabled)
    {
        // 目标优先级：显式目录 > 指定盘符（pageFileSmart=false）> 智能选最大剩余分区。
        std::string rawTarget = cfg.optimization.pageFileTarget;
        std::string sizeSource;
        const std::string sizeFields = pageFileSizeFields(
            cfg.optimization,
            options.physicalMemoryMb > 0 ? options.physicalMemoryMb : detectPhysicalMemoryMb()
        );

        if (!rawTarget.empty())
        {
            if (cfg.optimization.autoPagefileDrive ||
                (!cfg.optimization.pageFileSmart && !cfg.optimization.pageFileDrive.empty()))
            {
                plan.warnings.push_back(
                    "optimization.pageFileTarget 与 TMFFUN 里的转移方式同时开启，"
                    "按 pageFileTarget 处理：" +
                    rawTarget
                );
            }
            sizeSource = "optimization.pageFileTarget";
        }
        else if (!cfg.optimization.pageFileSmart && !cfg.optimization.pageFileDrive.empty())
        {
            // Rb_DiyMovePageFile + Cb_MovePageFileDrive：指定盘符
            rawTarget = cfg.optimization.pageFileDrive;
            sizeSource = "optimization.pageFileDrive";
        }
        else
        {
            if (!cfg.optimization.pageFileDrive.empty())
            {
                // 指定了盘符却仍是智能转移：不静默按智能处理，把冲突说出来
                plan.warnings.push_back(
                    "虚拟内存指定了盘符 " + cfg.optimization.pageFileDrive +
                    "，但转移方式仍是智能转移（pageFileSmart=true），已按智能转移处理；"
                    "要按指定盘符走请把 pageFileSmart 设为 false"
                );
            }
            const std::vector<PagefileCandidate> candidates = options.pagefileCandidates.empty()
                ? enumeratePagefileCandidates(options.systemDrive)
                : options.pagefileCandidates;
            const std::string picked = pickPagefileDrive(candidates);
            if (picked.empty())
            {
                plan.warnings.push_back("智能转移虚拟内存：除系统盘外没有可用的固定磁盘，改为系统盘");
                rawTarget = options.systemDrive;
            }
            else
            {
                rawTarget = picked;
            }
            sizeSource = "optimization.autoPagefileDrive";
        }

        const std::string target = normalizeDir(rawTarget);
        // 放不放得下：算出来的最大值必须小于目标分区剩余空间，否则这条 pagefile 建不出来。
        // SC 在这种情况下回退智能选盘；我们**不换盘** —— 用户明确指定的盘被悄悄换掉比报错更糟，
        // 所以如实告警并跳过（要换盘就显式改配置）。
        int freeMb = -1;
        if (hasDriveLetter(target) && !sizeFields.empty())
        {
            freeMb = options.pageFileFreeMb >= 0 ? options.pageFileFreeMb : freeSpaceMbForDrive(target);
        }
        const std::size_t space = sizeFields.find(' ');
        long long wantMaxMb = 0;
        if (space != std::string::npos)
        {
            wantMaxMb = std::atoll(sizeFields.c_str() + space + 1);
        }
        const bool doesNotFit = freeMb >= 0 && wantMaxMb > 0 && wantMaxMb > freeMb;
        if (!hasDriveLetter(target))
        {
            plan.warnings.push_back("虚拟内存目标不是盘符路径，已跳过：" + rawTarget);
        }
        else if (doesNotFit)
        {
            plan.warnings.push_back(
                "虚拟内存放不下：" + target + " 剩余 " + std::to_string(freeMb) + " MB，而最大值要 " +
                std::to_string(wantMaxMb) + " MB。已跳过（不自动换盘 —— 要换就改配置里的盘符）"
            );
        }
        else if (sizeFields.empty())
        {
            // 配置不完整（倍数/固定值缺失或大小关系反了）时不猜一个值，如实报出来
            plan.warnings.push_back(
                "虚拟内存大小配置不完整（pageFileSizeMode=" +
                (cfg.optimization.pageFileSizeMode.empty() ? std::string("system")
                                                           : cfg.optimization.pageFileSizeMode) +
                "），已跳过转移虚拟内存"
            );
        }
        else
        {
            Action action = makeRegistryAction(
                ActionKind::RegistrySet,
                sizeSource,
                "系统优化",
                "把虚拟内存放到 " + target + "（" + sizeFields + "）",
                "optimization.pageFileTarget",
                "HKLM",
                "SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management",
                "PagingFiles",
                "multiSz"
            );
            // SC 写的是**两条**多字符串（FUNM.exe 的 DiyPageFiles：先 Add(SystemDrive +
            // "\pagefile.sys 2 2")，再 Add(目标盘条目)，然后把整个列表写进 PagingFiles）。
            // 系统盘那条 2 MB 存根是有意义的：Windows 要求引导卷上有 pagefile，
            // 全搬走会让「系统属性→高级→性能」报「没有分页文件」，崩溃转储也无处可写。
            // 目标盘就是系统盘时不加存根 —— 同一个文件写两条是无效配置。
            const std::string systemRoot = normalizeDir(options.systemDrive);
            action.multi.clear();
            if (lowerAscii(normalizeDir(target)) != lowerAscii(systemRoot))
            {
                action.multi.push_back(systemRoot + "pagefile.sys 2 2");
            }
            action.multi.push_back(target + "pagefile.sys " + sizeFields);
            action.requiresReboot = true;
            action.note = cfg.optimization.pageFileSizeMode == "multiplier"
                ? "大小 = 物理内存 × 倍数"
                : (cfg.optimization.pageFileSizeMode == "fixed" ? "大小 = 配置的固定值（MB）"
                                                                : "0 0 = 由系统管理大小；重启后生效");
            plan.actions.push_back(std::move(action));
        }
    }

    // IE 窗口标题（SC 的 Ed_Oemietitle）。这是 OEM 品牌字样，不是主页/默认搜索 ——
    // §7 禁止的是改主页，改窗口标题不在其中。
    // 写到默认用户的 NTUSER.DAT。这个键在 Win10 22H2 / Win11 上实测是
    // Administrators+SYSTEM FullControl（没有拒绝写入的 ACE），所以 tolerateFailure
    // 只为「hive 文件被占用」这种情形留的余地，不是预期的常态。
    if (!cfg.oem.ieTitle.empty())
    {
        Action action = makeRegistryAction(
            ActionKind::HiveSet,
            "oem.ieTitle",
            "OEM 信息",
            "设置 IE 窗口标题",
            "oem.ieTitle",
            "HKU",
            "Software\\Microsoft\\Internet Explorer\\Main",
            "Window Title",
            "sz"
        );
        action.text = cfg.oem.ieTitle;
        // 与下面「我的文档/收藏夹」用的落点算法一致：配置给了就用配置，否则取默认用户配置单元
        action.hiveFile = cfg.optimization.defaultUserHive.empty()
            ? joinPath(opt.defaultUserProfile, "NTUSER.DAT")
            : cfg.optimization.defaultUserHive;
        action.tolerateFailure = true;
        // 配置单元不存在时别安排这个动作 —— 兄弟动作（文档/收藏夹/壁纸）都先探过文件，
        // 只有这里漏了，结果会是「计划里有、执行时才报读不到」。
        if (fileExists(action.hiveFile))
        {
            plan.actions.push_back(std::move(action));
        }
        else
        {
            plan.warnings.push_back("IE 窗口标题：默认用户配置单元不存在，已跳过：" + action.hiveFile);
        }
    }

    if (!cfg.optimization.sysTweaks.empty())
    {
        // SC 的系统优化项：数据表在 core/tweaks，这里只负责翻译成动作。
        // 未知 id 不静默丢弃 —— 写进 warnings，让人一眼看出配置里的名字打错了。
        for (const std::string& id : cfg.optimization.sysTweaks)
        {
            const tweaks::Tweak* tweak = tweaks::find(id);
            if (tweak == nullptr)
            {
                plan.warnings.push_back("optimization.sysTweaks 里有未知优化项，已跳过：" + id);
                continue;
            }

            // 一条优化项可能写多个值（SC 的 `reg|aero` 要写 7 个），
            // 所以这里按值展开成多条动作；只有一个值的项保持原来的 id 不变，
            // 多值的按 `tweak.aeroEffects[3]` 编号 —— 回滚账本按 id 记，
            // 没有后缀就分不清是哪一条值了。
            for (std::size_t index = 0; index < tweak->values.size(); ++index)
            {
                const tweaks::ValueEntry& entry = tweak->values[index];
                std::string actionId = tweak->id;
                if (tweak->values.size() > 1)
                {
                    actionId += "[" + std::to_string(index) + "]";
                }

                Action action = makeRegistryAction(
                    ActionKind::RegistrySet,
                    actionId,
                    "系统优化（SC 优化项）",
                    tweak->title,
                    "optimization.sysTweaks",
                    entry.hive == tweaks::Hive::CurrentUser ? "HKCU" : "HKLM",
                    entry.path,
                    entry.name,
                    entry.type == tweaks::ValueType::Integer
                        ? "dword"
                        : (entry.type == tweaks::ValueType::String ? "sz" : "binary")
                );

                if (entry.type == tweaks::ValueType::Integer)
                {
                    action.dword = static_cast<std::uint32_t>(std::stoul(entry.value));
                }
                else if (entry.type == tweaks::ValueType::String)
                {
                    action.text = entry.value;
                }
                else
                {
                    // SC 表里的 binary 值是 "00000000" 这种以字节为单位的十六进制串，
                    // 而 Action::bytesHex 按字节对存，所以原样搬即可。
                    action.bytesHex = entry.value;
                }
                action.requiresReboot = tweak->requiresReboot;
                if (!tweak->scLabel.empty())
                {
                    action.note = "SC " + tweak->scLabel;
                }
                plan.actions.push_back(std::move(action));
            }
        }

        // 语言文件里有描述、但没有原始数据的那几条：如实报「尚未实现」，
        // 不假装做了（见 core/tweaks 的 unresolvedLabels）。
        std::string tail;
        for (const std::string& label : tweaks::unresolvedLabels())
        {
            tail += (tail.empty() ? "" : "、") + label;
        }
        if (!tail.empty())
        {
            plan.warnings.push_back("SC 优化表里有以下项缺少原始数据，尚未实现：" + tail);
        }
    }

    if (cfg.optimization.pinTaskbarItems)
    {
        defer("optimization.pinTaskbarItems", "需要调用 Shell 的固定动词并处理用户配置文件，M9 不做");
    }
    // 我的文档 / IE 收藏夹 / IE 主页：都要写进「所有新用户」的默认配置，
    // 落点是 <系统盘>\Users\Default\NTUSER.DAT，必须离线挂载后写。
    const std::string defaultHive = cfg.optimization.defaultUserHive.empty()
        ? joinPath(opt.defaultUserProfile, "NTUSER.DAT")
        : cfg.optimization.defaultUserHive;
    const bool defaultHiveExists = fileExists(defaultHive);

    if (cfg.optimization.moveDocuments || !cfg.optimization.myDocumentsTarget.empty())
    {
        std::string target = cfg.optimization.myDocumentsTarget;
        if (cfg.optimization.documentsSmart || target.empty())
        {
            // 智能转移：SC 的说明是「自动扫描目标系统最大剩余容量的分区，条件不成立则不转移」
            const std::vector<PagefileCandidate> candidates = options.pagefileCandidates.empty()
                ? enumeratePagefileCandidates(options.systemDrive)
                : options.pagefileCandidates;
            const std::string picked = pickPagefileDrive(candidates);
            if (picked.empty())
            {
                plan.warnings.push_back("智能转移我的文档：除系统盘外没有可用固定磁盘，按 SC 的规矩不转移");
                target.clear();
            }
            else
            {
                target = picked + "\\My Documents";
            }
        }

        if (!target.empty())
        {
            // 找不到文件时仍然出动作：dry-run 要看得见意图，真实执行由 hiveSet 报清楚的错。
            // 静默跳过会让人以为「配置没生效是因为没这项功能」。
            if (!defaultHiveExists)
            {
                plan.warnings.push_back("找不到默认用户配置 " + defaultHive + "，我的文档位置在执行时会失败");
            }
            {
                Action action;
                action.kind = ActionKind::HiveSet;
                action.id = "optimization.myDocumentsTarget";
                action.group = "系统优化";
                action.title = "转移我的文档并让所有新用户继承";
                action.sourceField = cfg.optimization.documentsSmart ? "optimization.documentsSmart"
                                                                     : "optimization.myDocumentsTarget";
                action.hiveFile = defaultHive;
                action.key = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders";
                action.valueName = "Personal";
                action.valueType = "expandSz";
                action.text = target;
                action.note = "离线写 " + defaultHive + "；已存在的用户配置不受影响";
                plan.actions.push_back(std::move(action));
            }
        }
    }

    if (cfg.optimization.moveFavorites)
    {
        std::string target = cfg.optimization.favoritesTarget;
        if (cfg.optimization.favoritesSmart || target.empty())
        {
            const std::vector<PagefileCandidate> candidates = options.pagefileCandidates.empty()
                ? enumeratePagefileCandidates(options.systemDrive)
                : options.pagefileCandidates;
            const std::string picked = pickPagefileDrive(candidates);
            if (picked.empty())
            {
                plan.warnings.push_back("智能转移 IE 收藏夹：除系统盘外没有可用固定磁盘，按 SC 的规矩不转移");
                target.clear();
            }
            else
            {
                target = picked + "\\Favorites";
            }
        }

        if (!target.empty())
        {
            if (!defaultHiveExists)
            {
                plan.warnings.push_back("找不到默认用户配置 " + defaultHive + "，收藏夹位置在执行时会失败");
            }
            {
                Action action;
                action.kind = ActionKind::HiveSet;
                action.id = "optimization.moveFavorites";
                action.group = "系统优化";
                action.title = "转移 IE 收藏夹并让所有新用户继承";
                action.sourceField = cfg.optimization.favoritesSmart ? "optimization.favoritesSmart"
                                                                     : "optimization.favoritesTarget";
                action.hiveFile = defaultHive;
                action.key = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders";
                action.valueName = "Favorites";
                action.valueType = "expandSz";
                action.text = target;
                action.note = "离线写 " + defaultHive + "；已存在的用户配置不受影响";
                plan.actions.push_back(std::move(action));
            }

            // 公共位置（C:\Users\Public\Favorites 这类）单独告警：配上去不会报错，
            // 但 IE 一条也不会显示 —— 实测三个证据见 §11.25。不拦着，只是不许它悄悄过去。
            if (looksLikeSharedFavorites(target))
            {
                plan.warnings.push_back(
                    "收藏夹目标 " + target +
                    " 是公共/所有用户位置：Win10 起这个文件夹默认不存在，IE 也只读每个用户自己的收藏夹，"
                    "写进去不会显示在 IE 里（见 docs/SC行为对照.md §11.25）"
                );
            }

            // 只改路径 = 新用户拿到一个空收藏夹。SC 那一栏叫「同步封装前收藏夹数据」，
            // 数据本身也要搬过去：取封装前那个用户的 <USERPROFILE>\Favorites（可用
            // optimization.favoritesSource 指定），整棵树复制到新位置，同名文件不覆盖。
            const std::string source = cfg.optimization.favoritesSource.empty()
                ? joinPath(opt.userProfile, "Favorites")
                : cfg.optimization.favoritesSource;
            const bool samePlace = lowerAscii(normalizeDir(source)) == lowerAscii(normalizeDir(target));
            if (!samePlace)
            {
                if (dirExists(source))
                {
                    Action copy;
                    copy.kind = ActionKind::CopyTree;
                    copy.id = "optimization.moveFavorites.data";
                    copy.group = "系统优化";
                    copy.title = "把封装前的收藏夹数据搬到新位置";
                    copy.sourceField = cfg.optimization.favoritesSource.empty()
                        ? "optimization.moveFavorites"
                        : "optimization.favoritesSource";
                    copy.path = source;
                    copy.destination = target;
                    copy.note = "源 " + source + "；已存在的同名文件不覆盖";
                    plan.actions.push_back(std::move(copy));
                }
                else
                {
                    plan.warnings.push_back(
                        "同步收藏夹数据：找不到封装前的收藏夹目录 " + source +
                        "，只改路径（新用户的收藏夹会是空的）。可用 optimization.favoritesSource 指定来源"
                    );
                }
            }
        }
    }

    if (cfg.optimization.saveIeHomePage)
    {
        // SC 的语义是「同步封装前 IE 主页网址」：把封装前那个主页写进默认配置，
        // 这样新用户进桌面看到的还是封装前那个主页。三个来源按优先级取：
        //   配置里显式给的 → 当前进程 HKCU → 机器默认 HKLM
        // 第三个来源是必须的：以 SYSTEM 跑 `--prepare` 时 HKCU 是 SYSTEM 的 hive，
        // 里面没有 Start Page，只看 HKCU 会得到「读不到」然后整项跳过（实测踩到）。
        std::string homePage = cfg.optimization.ieHomePage;
        std::string homeSource = "optimization.ieHomePage";
        if (homePage.empty())
        {
            homePage = currentUserIeHomePage();
            homeSource = "当前用户的 HKCU";
        }
        if (homePage.empty())
        {
            homePage = machineIeHomePage();
            homeSource = "机器默认的 HKLM";
        }
        if (homePage.empty())
        {
            plan.warnings.push_back("同步 IE 主页：三处都读不到主页（配置 / HKCU / HKLM），跳过"
                                    "（可用 optimization.ieHomePage 显式指定）");
        }
        else
        {
            const std::string ieHive = cfg.optimization.defaultUserHive.empty()
                ? joinPath(opt.defaultUserProfile, "NTUSER.DAT")
                : cfg.optimization.defaultUserHive;
            const bool ieHiveExists = fileExists(ieHive);
            if (!ieHiveExists)
            {
                plan.warnings.push_back(
                    "同步 IE 主页：找不到默认用户配置 " + ieHive +
                    "，只写机器默认（新用户第一次运行 IE 时从 HKLM 继承）"
                );
            }

            // 落点一、二：机器默认。IE 首次运行时把这两个值复制进用户的 HKCU，
            // 也是微软 unattend 的 Home_Page 走的那条路
            // （Microsoft-Windows-IE-InternetExplorer\Home_Page → HKLM 的 Main）。
            // 实测 Win10 22H2 与 Win11 上 HKLM 的 Main 键都是
            // Administrators/SYSTEM FullControl，没有拒绝写入的 ACE。
            Action machine = makeRegistryAction(
                ActionKind::RegistrySet,
                "optimization.saveIeHomePage.machine",
                "首次进桌面",
                "同步 IE 主页到机器默认（新用户首次运行 IE 时继承）",
                "optimization.saveIeHomePage",
                "HKLM",
                "SOFTWARE\\Microsoft\\Internet Explorer\\Main",
                "Start Page",
                "sz"
            );
            machine.text = homePage;
            machine.note = "来源：" + homeSource + "；起始页 = " + homePage;
            plan.actions.push_back(std::move(machine));

            Action machineDefault = makeRegistryAction(
                ActionKind::RegistrySet,
                "optimization.saveIeHomePage.defaultPageUrl",
                "首次进桌面",
                "同步 IE 默认页（Default_Page_URL）",
                "optimization.saveIeHomePage",
                "HKLM",
                "SOFTWARE\\Microsoft\\Internet Explorer\\Main",
                "Default_Page_URL",
                "sz"
            );
            machineDefault.text = homePage;
            machineDefault.note = "与 Start Page 同值；IE 的「还原默认」读这个值";
            plan.actions.push_back(std::move(machineDefault));

            // 落点三：默认用户的配置单元。直接写进去的新用户连「首次运行」都不用等。
            // 这里 tolerateFailure 不是因为 ACL（实测该键对 SYSTEM 是 FullControl），
            // 而是这枚 hive 文件可能被别的进程占用：那时机器默认那两个动作已经落地，
            // 不值得为一份离线 hive 让整次封装失败。
            if (ieHiveExists)
            {
                Action action;
                action.kind = ActionKind::HiveSet;
                action.id = "optimization.saveIeHomePage";
                action.group = "首次进桌面";
                action.title = "同步封装前 IE 主页到所有新用户";
                action.sourceField = "optimization.saveIeHomePage";
                action.hiveFile = ieHive;
                action.key = "Software\\Microsoft\\Internet Explorer\\Main";
                action.valueName = "Start Page";
                action.valueType = "sz";
                action.text = homePage;
                action.tolerateFailure = true;
                action.note = "离线写入 " + ieHive + "；来源：" + homeSource;
                plan.actions.push_back(std::move(action));
            }
        }
    }

    // ------------------------------------------------------------ OEM 信息（SC 的 OEM 页）
    //
    // 这一组不是「写进应答文件就完事」：SC 是把它们**直接落到映像里**，
    // 所以「系统属性 / winver / IE 标题栏」在封装完的机器上立刻就能看到。
    // 依据是 Scpt 的 OEM 页加载函数（0x8e2d00–0x8e3120，读的就是下列位置）
    // 与 ScTasks 的写入函数（FUNN.exe 0x69b99c）。
    {
        const std::string group = "首次进桌面";
        const std::string kOemInfoKey = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";

        // 注册姓名 / 注册单位：系统属性「注册到」那一行。
        // 这两个字段与系统信息页共用同一份配置（Ed_OemRegname → systemInfo.registeredName），
        // 所以这里写 HKLM 是「让映像里立刻显示」，应答文件里那份由 <RegisteredOwner> 负责。
        if (!cfg.systemInfo.registeredName.empty())
        {
            Action action = makeRegistryAction(
                ActionKind::RegistrySet,
                "oem.registeredName",
                group,
                "写入注册姓名（系统属性「注册到」）",
                "systemInfo.registeredName",
                "HKLM",
                kOemInfoKey,
                "RegisteredOwner",
                "sz"
            );
            action.text = cfg.systemInfo.registeredName;
            action.note = "Scpt 0x8e2f1e 读的就是这个值；应答文件的 <RegisteredOwner> 是另一份";
            plan.actions.push_back(std::move(action));
        }
        if (!cfg.systemInfo.registeredOrg.empty())
        {
            Action action = makeRegistryAction(
                ActionKind::RegistrySet,
                "oem.registeredUnit",
                group,
                "写入注册单位（系统属性「注册到」）",
                "systemInfo.registeredOrg",
                "HKLM",
                kOemInfoKey,
                "RegisteredOrganization",
                "sz"
            );
            action.text = cfg.systemInfo.registeredOrg;
            action.note = "Scpt 0x8e2f4c 读的就是这个值";
            plan.actions.push_back(std::move(action));
        }

        // IE 标题栏 / IE 底部：都写在用户 hive 里，所以落到「默认用户」那份，
        // 新用户一登录就带着这两样（与 IE 主页那组同一个做法）。
        const std::string oemHive = cfg.optimization.defaultUserHive.empty()
            ? joinPath(opt.defaultUserProfile, "NTUSER.DAT")
            : cfg.optimization.defaultUserHive;
        const bool oemHiveExists = fileExists(oemHive);
        const auto addHiveSet = [&](const char* id,
                                    const char* title,
                                    const char* key,
                                    const char* value,
                                    const std::string& text,
                                    const std::string& note) {
            if (!oemHiveExists)
            {
                return;
            }
            Action action;
            action.kind = ActionKind::HiveSet;
            action.id = id;
            action.group = group;
            action.title = title;
            action.sourceField = id;
            action.hiveFile = oemHive;
            action.key = key;
            action.valueName = value;
            action.valueType = "sz";
            action.text = text;
            action.tolerateFailure = true;
            action.note = note + "；离线写入 " + oemHive;
            plan.actions.push_back(std::move(action));
        };

        if (!cfg.oem.ieTitle.empty())
        {
            if (!oemHiveExists)
            {
                plan.warnings.push_back(
                    "IE 标题栏：找不到默认用户配置 " + oemHive + "，跳过（新用户会用系统默认标题）"
                );
            }
            addHiveSet(
                "oem.ieTitle",
                "写入 IE 窗口标题",
                "Software\\Microsoft\\Internet Explorer\\Main",
                "Window Title",
                cfg.oem.ieTitle,
                "Scpt 0x8e2f7a 读的就是这个值；不是主页（主页是 §7 红线）"
            );
        }
        if (!cfg.oem.ieBottom.empty())
        {
            if (!oemHiveExists)
            {
                plan.warnings.push_back(
                    "IE 底部：找不到默认用户配置 " + oemHive + "，跳过（状态栏仍是「Internet」）"
                );
            }
            addHiveSet(
                "oem.ieBottom",
                "写入 IE 状态栏区域名",
                "Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Zones\\3",
                "DisplayName",
                cfg.oem.ieBottom,
                "Scpt 0x8e2fa8 读的就是这个值：IE 右下角那个「Internet」就是它"
            );
        }

        // 开始菜单信息：XP 的「开始菜单右侧 OEM 链接」，靠一个 CLSID 注册项实现。
        // 五格落到五处（菜单图标落成文件 + DefaultIcon）。
        const std::string kOemLinkClsid = "SOFTWARE\\Classes\\CLSID\\{2559a1f6-21d7-11d4-bdaf-00c04f60b9f0}";
        const std::string kOemLinkBag = kOemLinkClsid + "\\Instance\\InitPropertyBag";
        const bool anyMenuInfo = !cfg.oem.menuName.empty() || !cfg.oem.menuTip.empty() ||
            !cfg.oem.menuRightClick.empty() || !cfg.oem.menuAction.empty();

        if (anyMenuInfo)
        {
            if (cfg.oem.menuName.empty() || cfg.oem.menuAction.empty())
            {
                plan.warnings.push_back(
                    "开始菜单信息：菜单名称与链接动作是必需的（缺一个系统不会显示这一项），"
                    "已按现有内容写入，但目标机上可能看不到"
                );
            }
            const auto addClsid = [&](const char* id,
                                      const char* title,
                                      const std::string& key,
                                      const char* valueName,
                                      const std::string& text,
                                      const std::string& note) {
                Action action = makeRegistryAction(
                    ActionKind::RegistrySet, id, group, title, id, "HKLM", key, valueName, "sz"
                );
                action.text = text;
                action.note = note;
                plan.actions.push_back(std::move(action));
            };
            if (!cfg.oem.menuName.empty())
            {
                addClsid(
                    "oem.menuName",
                    "写入开始菜单项名称",
                    kOemLinkClsid,
                    "",
                    cfg.oem.menuName,
                    "CLSID 的默认值就是开始菜单上显示的那行字（Scpt 0x8e2fec 读它）"
                );
            }
            if (!cfg.oem.menuTip.empty())
            {
                addClsid(
                    "oem.menuTip",
                    "写入开始菜单项链接说明",
                    kOemLinkClsid,
                    "InfoTip",
                    cfg.oem.menuTip,
                    "鼠标悬停时的提示（Scpt 0x8e301a 读 InfoTip）"
                );
            }
            if (!cfg.oem.menuAction.empty())
            {
                addClsid(
                    "oem.menuAction",
                    "写入开始菜单项链接动作",
                    kOemLinkBag,
                    "Command",
                    cfg.oem.menuAction,
                    "点下去要跑的程序或网址（Scpt 0x8e3048 读 Command）"
                );
            }
            if (!cfg.oem.menuRightClick.empty())
            {
                addClsid(
                    "oem.menuRightClick",
                    "写入开始菜单项右键说明",
                    kOemLinkBag,
                    "Param1",
                    cfg.oem.menuRightClick,
                    "Scpt 0x8e3076 读 Param1 —— 这一格与 Command 谁对谁，"
                    "代码里是相邻两行，没有 XP 实机验证"
                );
            }
        }

        if (!cfg.oem.menuIcon.empty())
        {
            // 图标要落成文件，CLSID 的 DefaultIcon 才指得到。
            // SC 两个名字都写（OemLink.ico 给链接、OemLinkIcon.ico 给旧版系统属性），照做。
            for (const char* leaf : {"OemLink.ico", "OemLinkIcon.ico"})
            {
                Action copy;
                copy.kind = ActionKind::FileCopy;
                copy.id = std::string("oem.menuIcon.") + leaf;
                copy.group = group;
                copy.title = std::string("铺开始菜单图标 ") + leaf;
                copy.sourceField = "oem.menuIcon";
                copy.path = cfg.oem.menuIcon;
                copy.destination = "%SystemRoot%\\system32\\" + std::string(leaf);
                copy.note = "Scpt 用 windir + \\system32\\" + std::string(leaf);
                plan.actions.push_back(std::move(copy));
            }
            Action icon = makeRegistryAction(
                ActionKind::RegistrySet,
                "oem.menuIcon",
                group,
                "写入开始菜单项图标",
                "oem.menuIcon",
                "HKLM",
                kOemLinkClsid + "\\DefaultIcon",
                "",
                "expandSz"
            );
            // 用 %SystemRoot% 而不是编死盘符：这份计划是在封装机上生成的，
            // 目标机的系统盘不一定是 C:。
            icon.text = "%SystemRoot%\\system32\\OemLink.ico";
            icon.note = "SC 写的是裸文件名 OemLink.ico；我们写成完整路径，免得依赖 PATH";
            plan.actions.push_back(std::move(icon));
        }
    }

    if (cfg.optimization.autoSetIp)
    {
        // SC 的三种模式：固定 IP / 随机 IP / IP 段
        const std::string mode = cfg.optimization.ipMode.empty() ? "fixed" : cfg.optimization.ipMode;
        const std::string ifName = options.ipInterface.empty() ? activeAdapterName() : options.ipInterface;

        if (ifName.empty())
        {
            plan.warnings.push_back("自动设置 IP：找不到可用的网卡（没有带网关的已连接适配器），已跳过");
        }
        else if (mode == "fixed" || mode == "random" || mode == "range")
        {
            std::string address = cfg.optimization.ipAddress;
            std::uint32_t chosen = 0;

            if (mode == "fixed")
            {
                std::uint32_t parsed = 0;
                if (!netcfg::parseIpv4(address, parsed))
                {
                    plan.warnings.push_back("自动设置 IP：指定 IP 不是合法 IPv4，已跳过：" + address);
                    address.clear();
                }
            }
            else if (mode == "range" || mode == "random")
            {
                std::uint32_t startIp = 0;
                std::uint32_t endIp = 0;
                const bool hasRange = netcfg::parseIpv4(cfg.optimization.ipRangeStart, startIp) &&
                    netcfg::parseIpv4(cfg.optimization.ipRangeEnd, endIp);

                if (mode == "range" && !hasRange)
                {
                    plan.warnings.push_back(
                        "自动设置 IP：IP 段模式的起始/结束 IP 不合法，已跳过：" +
                        cfg.optimization.ipRangeStart + " - " + cfg.optimization.ipRangeEnd
                    );
                }
                else if (hasRange)
                {
                    chosen = netcfg::pickInRange(startIp, endIp, options.ipRandomSeed);
                    address = netcfg::formatIpv4(chosen);
                }
                else if (!cfg.optimization.ipRandomBase.empty())
                {
                    // SC 的随机 IP：Ed_ips 给三段基址，Ed_Startip/Ed_Endip 给末段范围。
                    // 拼成两个完整地址再走同一个拾取函数，边界校验收敛到一处。
                    std::string base = cfg.optimization.ipRandomBase;
                    while (!base.empty() && (base.back() == '.' || base.back() == ' '))
                    {
                        base.pop_back();
                    }
                    const int low = cfg.optimization.ipRandomOctetStart;
                    const int high = cfg.optimization.ipRandomOctetEnd;
                    std::uint32_t fromIp = 0;
                    std::uint32_t toIp = 0;
                    const std::string fromText = base + "." + std::to_string(low);
                    const std::string toText = base + "." + std::to_string(high);

                    if (low < 1 || high > 254 || low > high || !netcfg::parseIpv4(fromText, fromIp) ||
                        !netcfg::parseIpv4(toText, toIp))
                    {
                        plan.warnings.push_back(
                            "自动设置 IP：随机模式的网段/末段范围不合法，已跳过：" + fromText + " - " + toText
                        );
                        address.clear();
                    }
                    else
                    {
                        chosen = netcfg::pickInRange(fromIp, toIp, options.ipRandomSeed);
                        address = netcfg::formatIpv4(chosen);
                    }
                }
                else
                {
                    // 随机模式既没给网段也没给基址：在本机当前地址的同一 /24 里取，
                    // 保证网关仍可达。这是本实现的兜底，SC 的界面里其实总要填 Ed_ips。
                    // 这是本实现的取舍，SC 的原始算法未在产物中体现，已在文档中注明。
                    std::uint32_t current = currentAdapterAddress(ifName);
                    if (current == 0)
                    {
                        plan.warnings.push_back(
                            "自动设置 IP：随机模式既没给 IP 段，也读不到本机当前地址，已跳过"
                        );
                        address.clear();
                    }
                    else
                    {
                        chosen = netcfg::pickSameSubnet24(current, options.ipRandomSeed);
                        address = netcfg::formatIpv4(chosen);
                    }
                }
            }

            if (!address.empty())
            {
                const std::string mask =
                    cfg.optimization.subnetMask.empty() ? "255.255.255.0" : cfg.optimization.subnetMask;
                std::uint32_t maskValue = 0;
                if (!netcfg::parseIpv4(mask, maskValue))
                {
                    plan.warnings.push_back("自动设置 IP：子网掩码不合法，已跳过：" + mask);
                }
                else
                {
                    std::uint32_t addressValue = 0;
                    netcfg::parseIpv4(address, addressValue);
                    if (!cfg.optimization.gateway.empty())
                    {
                        std::uint32_t gatewayValue = 0;
                        if (!netcfg::parseIpv4(cfg.optimization.gateway, gatewayValue))
                        {
                            plan.warnings.push_back(
                                "自动设置 IP：默认网关不合法，忽略：" + cfg.optimization.gateway
                            );
                        }
                        else if ((gatewayValue & maskValue) != (addressValue & maskValue))
                        {
                            // 随机/网段模式很容易撞到这种情况：地址落在 A 网段、网关填的是 B 网段，
                            // 执行完就直接断网。这不是可以用「用户自己知道」带过的错误。
                            plan.warnings.push_back(
                                "自动设置 IP：地址 " + address + " 与网关 " + cfg.optimization.gateway +
                                " 不在同一子网（掩码 " + mask + "），执行后可能直接断网，请核对配置"
                            );
                        }
                    }

                    Action addressAction;
                    addressAction.kind = ActionKind::RunCommand;
                    addressAction.id = "optimization.autoSetIp";
                    addressAction.group = "系统优化";
                    addressAction.title = "设置静态 IP（" + mode + "）";
                    addressAction.sourceField = "optimization.autoSetIp";
                    addressAction.program = "netsh";
                    addressAction.arguments =
                        "interface ipv4 set address name=\"" + ifName + "\" static " + address + " " + mask;
                    if (!cfg.optimization.gateway.empty())
                    {
                        addressAction.arguments += " " + cfg.optimization.gateway;
                    }
                    addressAction.note = "网卡：" + ifName + "；地址 " + address + "/" + mask +
                        (cfg.optimization.gateway.empty() ? "" : " 网关 " + cfg.optimization.gateway);
                    plan.actions.push_back(std::move(addressAction));

                    if (!cfg.optimization.dnsPreferred.empty())
                    {
                        Action dnsAction;
                        dnsAction.kind = ActionKind::RunCommand;
                        dnsAction.id = "optimization.autoSetIp.dns";
                        dnsAction.group = "系统优化";
                        dnsAction.title = "设置首选 DNS";
                        dnsAction.sourceField = "optimization.dnsPreferred";
                        dnsAction.program = "netsh";
                        dnsAction.arguments = "interface ipv4 set dns name=\"" + ifName + "\" static " +
                            cfg.optimization.dnsPreferred;
                        plan.actions.push_back(std::move(dnsAction));

                        if (!cfg.optimization.dnsAlternate.empty())
                        {
                            Action altAction;
                            altAction.kind = ActionKind::RunCommand;
                            altAction.id = "optimization.autoSetIp.dnsAlt";
                            altAction.group = "系统优化";
                            altAction.title = "设置备用 DNS";
                            altAction.sourceField = "optimization.dnsAlternate";
                            altAction.program = "netsh";
                            altAction.arguments = "interface ipv4 add dns name=\"" + ifName + "\" " +
                                cfg.optimization.dnsAlternate + " index=2";
                            plan.actions.push_back(std::move(altAction));
                        }
                    }
                }
            }
        }
        else
        {
            plan.warnings.push_back(
                "自动设置 IP：未知模式 \"" + mode + "\"（允许 fixed/random/range），已跳过"
            );
        }
    }
    if (cfg.optimization.clearSrsDrivers)
    {
        defer(
            "optimization.clearSrsDrivers",
            "需要枚举 Services 与 CriticalDeviceDatabase 并排除存储控制器，归入驱动模块"
        );
    }
    if (cfg.optimization.setResolution)
    {
        defer(
            "optimization.setResolution",
            "首登分辨率已由 unattend 的 Display 组件处理；智能检测当前分辨率未实现"
        );
    }

    // ------------------------------------------------------------ 隐私痕迹
    // SC 在封装前会清一百多条痕迹。这里只做位置确定、清掉不影响功能的那批：
    // 地址栏历史、运行对话框、最近文档、文件对话框历史、托盘缓存、压缩软件路径历史。
    // 删的是整个键，值集合没法逐条还原，所以标为不可回滚。

    // ------------------------------------------------------------ 首次进桌面
    if (cfg.firstLogon.syncIeFavorites)
    {
        if (opt.userProfile.empty() || opt.defaultUserProfile.empty())
        {
            plan.warnings.push_back("无法确定用户配置目录，已跳过同步 IE 收藏夹");
        }
        else
        {
            Action action;
            action.kind = ActionKind::CopyTree;
            action.id = "firstLogon.syncIeFavorites";
            action.group = "首次进桌面";
            action.title = "同步 IE 收藏夹到默认用户配置";
            action.sourceField = "firstLogon.syncIeFavorites";
            action.path = joinPath(opt.userProfile, "Favorites");
            action.destination = joinPath(opt.defaultUserProfile, "Favorites");
            action.note = "把当前用户的收藏夹复制到默认用户；已存在的同名文件不覆盖";
            plan.actions.push_back(std::move(action));
        }
    }

    if (cfg.firstLogon.syncIeHomepage)
    {
        defer(
            "firstLogon.syncIeHomepage",
            "要写到所有新用户必须离线加载 " + joinPath(opt.defaultUserProfile, "NTUSER.DAT") + "；归入 M10"
        );
    }
    if (cfg.firstLogon.rebootAfterRun)
    {
        defer(
            "firstLogon.rebootAfterRun",
            "需要在 FirstLogonCommands 末尾追加 shutdown 命令，M9 未改 unattend 生成器"
        );
    }

    // ------------------------------------------------------------ 部署设置
    if (cfg.deploy.enableAdministrator)
    {
        // 这一项**不能**在封装前做。实测（2026-12-05，Win10 22H2）：
        // 封装前 `net user Administrator /active:yes` 确实启用了（Enabled=True），
        // 但 sysprep /generalize 之后又变回「帐户启用 No」—— 通用化会把它抹掉。
        // 正确时序是 specialize（通用化之后、OOBE 之前，每台目标机各一次），
        // 所以改由 unattend 的 RunSynchronous 下发，见 core/unattend/unattend.cpp。
        defer(
            "deploy.enableAdministrator",
            "封装前启用会被 sysprep /generalize 抹掉；已改由应答文件的 specialize "
            "RunSynchronous 下发，在目标机上执行"
        );
    }

    if (cfg.deploy.blockVirtualMachine)
    {
        defer("deploy.blockVirtualMachine", "由部署运行时 osptd 在目标机上判定，封装前不适用");
    }
    // ---------------------------------------------------------- OEM 壁纸（SC 的 SA_Lab_oembgpic）
    // 「遇品牌电脑则设置相应品牌桌面壁纸」：图片由用户提供，复制进映像后写进
    // **默认用户**的桌面壁纸设置，新用户登录即是这张壁纸。本仓库不带任何品牌素材。
    if (!cfg.oem.wallpaper.empty())
    {
        if (!fileExists(cfg.oem.wallpaper))
        {
            plan.warnings.push_back("OEM 壁纸：文件不存在，已跳过：" + cfg.oem.wallpaper);
        }
        else if (options.windowsDir.empty())
        {
            plan.warnings.push_back("OEM 壁纸：无法确定 %SystemRoot%，已跳过");
        }
        else
        {
            const std::string name = baseName(cfg.oem.wallpaper);
            const std::string target = joinPath(options.windowsDir, "Web\\Wallpaper\\" + name);

            Action copy;
            copy.kind = ActionKind::FileCopy;
            copy.id = "oem.wallpaper.copy";
            copy.group = "OEM";
            copy.title = "复制 OEM 壁纸进映像";
            copy.sourceField = "oem.wallpaper";
            copy.path = cfg.oem.wallpaper;
            copy.destination = target;
            copy.note = "放到 %SystemRoot%\\Web\\Wallpaper 下，卸载映像前就在位";
            plan.actions.push_back(std::move(copy));

            // 壁纸设置写在默认用户的 NTUSER.DAT 里，与我的文档/收藏夹同一套离线 hive 机制
            // 名字不能叫 defaultHive：本函数前面已经有一个同名局部变量（离线 hive 三条
            // 动作用的），重名在 /W4 下是 C4456，开 /WX 就编不过。
            const std::string wallpaperHive = cfg.optimization.defaultUserHive.empty()
                ? joinPath(options.defaultUserProfile, "NTUSER.DAT")
                : cfg.optimization.defaultUserHive;
            struct WallpaperValue
            {
                const char* valueName;
                const char* type;
                std::string text;
            };
            const std::vector<WallpaperValue> values{
                // WallpaperStyle=10 + TileWallpaper=0 等于「填充」，Win7 起通用
                {"Wallpaper", "expandSz", target},
                {"WallpaperStyle", "sz", "10"},
                {"TileWallpaper", "sz", "0"},
            };
            for (const WallpaperValue& value : values)
            {
                Action action;
                action.kind = ActionKind::HiveSet;
                action.id = std::string("oem.wallpaper.") + value.valueName;
                action.group = "OEM";
                action.title = std::string("默认用户桌面壁纸：") + value.valueName;
                action.sourceField = "oem.wallpaper";
                action.hiveFile = wallpaperHive;
                action.hive = "HKU";
                action.key = "Control Panel\\Desktop";
                action.valueName = value.valueName;
                action.valueType = value.type;
                action.text = value.text;
                action.tolerateFailure = true;
                action.note = "写进默认用户配置单元，新用户登录即生效";
                plan.actions.push_back(std::move(action));
            }
        }
    }

    // ---------------------------------------------------------- 宽带连接（SC 的 Cb_CreateConnection）
    // 静默模式（Rb_Silence_nc）：把连接建在**默认用户**的电话簿里，新用户登录即有，
    // 全程无界面。展示模式（Rb_Show_nc）：改成在首次进桌面时弹创建向导，见 unattend。
    if (cfg.firstLogon.createConnection)
    {
        const std::string mode =
            cfg.firstLogon.connectionMode.empty() ? "show" : cfg.firstLogon.connectionMode;
        if (mode == "silent")
        {
            if (cfg.firstLogon.connectionName.empty())
            {
                plan.warnings.push_back("宽带连接：连接名为空，已跳过");
            }
            else
            {
                Action action;
                action.kind = ActionKind::PppoeCreate;
                action.id = "firstLogon.createConnection";
                action.group = "首次进桌面";
                action.title = "静默创建宽带连接";
                action.sourceField = "firstLogon.createConnection";
                action.connName = cfg.firstLogon.connectionName;
                action.connUser = cfg.firstLogon.connectionUser;
                action.connPassword = cfg.firstLogon.connectionPassword;
                action.destination = joinPath(
                    options.defaultUserProfile,
                    "AppData\\Roaming\\Microsoft\\Network\\Connections\\Pbk\\rasphone.pbk"
                );
                action.note = "写进默认用户的电话簿，新用户登录即有该连接；不执行拨号";
                plan.actions.push_back(std::move(action));
            }
        }
        else if (mode != "show")
        {
            plan.warnings.push_back("宽带连接：未知模式 \"" + mode + "\"（允许 silent/show），已跳过");
        }
    }

    // ---------------------------------------------------------- 任务栏固定 / 取消固定（SC 的 Cb_Locktaskbar）
    // 落点是「默认用户」的 User Pinned\TaskBar：新用户建配置目录时由系统复制过去。
    // 只写用户自己列出来的文件，绝不预置任何推广快捷方式（宪章 §7）。
    const std::string pinnedDir = joinPath(
        options.defaultUserProfile,
        "AppData\\Roaming\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar"
    );
    for (const std::string& file : cfg.optimization.lockTaskbarFiles)
    {
        const std::string name = baseName(file);
        if (file.empty() || name.empty())
        {
            plan.warnings.push_back("任务栏固定：条目为空，已跳过");
            continue;
        }
        if (!fileExists(file))
        {
            plan.warnings.push_back("任务栏固定：源文件不存在，已跳过：" + file);
            continue;
        }
        Action action;
        action.kind = ActionKind::FileCopy;
        action.id = "optimization.lockTaskbar." + name;
        action.group = "系统优化";
        action.title = "固定到任务栏";
        action.sourceField = "optimization.lockTaskbarFiles";
        action.path = file;
        action.destination = joinPath(pinnedDir, name);
        action.note = "写入默认用户的任务栏固定目录，新用户登录即可见";
        plan.actions.push_back(std::move(action));
    }
    for (const std::string& file : cfg.optimization.unlockTaskbarFiles)
    {
        const std::string name = baseName(file);
        if (name.empty())
        {
            plan.warnings.push_back("任务栏取消固定：条目为空，已跳过");
            continue;
        }
        Action action;
        action.kind = ActionKind::FileDelete;
        action.id = "optimization.unlockTaskbar." + name;
        action.group = "系统优化";
        action.title = "从任务栏取消固定";
        action.sourceField = "optimization.unlockTaskbarFiles";
        action.path = joinPath(pinnedDir, name);
        action.note = "只删默认用户里的同名快捷方式，本机其他用户不受影响";
        plan.actions.push_back(std::move(action));
    }

    // ---------------------------------------------------------- 卸载本机设备驱动（SC 的 Cb_Uninstalldriver）
    // 两件事分开看，缺一不可：
    //   包表 —— %SystemRoot%\INF\oem*.inf 决定「本机装了哪些第三方驱动包」；
    //   设备表 —— SetupAPI 按 HWID 枚举，决定「哪些包有设备在用」（SC 日志里的 Read Hwid / ID / Count）。
    // 只按包删会漏判「有没有设备在用」，只按设备删会漏掉「装着但当下没设备的包」，
    // 所以两边都取，删之前统一过一遍安全规则。
    if (cfg.sysprep.uninstallDrivers)
    {
        const drvinv::Inventory inv =
            options.devicesInjected ? drvinv::groupOnly(options.devices) : drvinv::inventory();
        if (!inv.ok)
        {
            plan.warnings.push_back("卸载本机设备驱动：枚举设备失败 —— " + inv.error);
        }

        std::vector<drvinv::InfPackage> packages = drvinv::mergeWithInventory(
            options.infPackagesInjected ? options.infPackages : drvinv::scanInfPackages(), inv
        );
        if (packages.empty())
        {
            plan.warnings.push_back(
                "卸载本机设备驱动：%SystemRoot%\\INF 下没有 oem*.inf，本机没有第三方驱动包可删"
            );
        }

        // oem2.inf 排在 oem10.inf 前面：计划里的顺序要跟人在资源管理器里看到的一致
        std::sort(
            packages.begin(),
            packages.end(),
            [](const drvinv::InfPackage& a, const drvinv::InfPackage& b) {
                return naturalLess(a.publishedName, b.publishedName);
            }
        );

        const bool modern =
            options.pnputilSyntax == 0 ? pnputilSupportsDeleteDriver() : options.pnputilSyntax == 1;

        std::size_t planned = 0;
        std::size_t devicesInPlay = 0;
        for (drvinv::InfPackage& package : packages)
        {
            if (package.publishedName.empty())
            {
                continue;
            }
            // 微软自带的（in-box）包不卸：卸了会把系统驱动弄坏
            if (package.provider.find("Microsoft") != std::string::npos)
            {
                continue;
            }
            if (neverUninstallClass(package.className))
            {
                plan.warnings.push_back(
                    "卸载本机设备驱动：跳过 " + package.publishedName + "（" + package.className +
                    "，存储/引导类，卸载会导致目标机无法启动）"
                );
                continue;
            }

            bool bootStart = package.bootStart;
            if (!bootStart)
            {
                if (options.devicesInjected)
                {
                    bootStart = std::find(
                                    options.bootStartPackages.begin(),
                                    options.bootStartPackages.end(),
                                    lowerAsciiName(package.publishedName)
                                ) != options.bootStartPackages.end();
                }
                else
                {
                    bool known = false;
                    bootStart = drvinv::bootStartOfInf(package.publishedName, known);
                }
            }
            if (bootStart)
            {
                plan.warnings.push_back(
                    "卸载本机设备驱动：跳过 " + package.publishedName +
                    "（包内服务是 boot-start，删掉可能起不来）"
                );
                continue;
            }

            Action action;
            action.kind = ActionKind::RunCommand;
            action.id = "sysprep.uninstallDriver." + package.publishedName;
            action.group = "封装清理";
            action.title = "卸载第三方驱动包";
            action.sourceField = "sysprep.uninstallDrivers";
            action.program = "pnputil";
            action.arguments = modern ? ("/delete-driver " + package.publishedName + " /uninstall /force")
                                      : ("-f -d " + package.publishedName);
            action.note = describeDriverPackage(package);
            action.irreversible = true; // 驱动包删掉就回不来了
            plan.actions.push_back(std::move(action));
            ++planned;
            devicesInPlay += package.deviceCount;
        }

        if (planned > 0)
        {
            plan.warnings.push_back(
                "卸载本机设备驱动：将删除 " + std::to_string(planned) + " 个第三方驱动包（其中 " +
                std::to_string(devicesInPlay) + " 个设备在用）"
            );
        }
    }

    // ------------------------------------------------------------ 封装清理
    if (cfg.sysprep.transferDesktopFiles)
    {
        if (opt.userProfile.empty() || opt.publicProfile.empty())
        {
            plan.warnings.push_back("无法确定桌面目录，已跳过转移桌面文件");
        }
        else
        {
            Action action;
            action.kind = ActionKind::MoveTree;
            action.id = "sysprep.transferDesktopFiles";
            action.group = "封装清理";
            action.title = "把当前用户桌面文件转移到公共桌面";
            action.sourceField = "sysprep.transferDesktopFiles";
            action.path = joinPath(opt.userProfile, "Desktop");
            action.destination = joinPath(opt.publicProfile, "Desktop");
            action.note = "目标已存在同名项时跳过；移动记录写入回滚日志";
            plan.actions.push_back(std::move(action));
        }
    }

    if (cfg.sysprep.cleanTemp)
    {
        if (!opt.tempDir.empty())
        {
            Action userTemp;
            userTemp.kind = ActionKind::DeleteTree;
            userTemp.id = "sysprep.cleanTemp.user";
            userTemp.group = "封装清理";
            userTemp.title = "清空当前用户临时目录";
            userTemp.sourceField = "sysprep.cleanTemp";
            userTemp.path = opt.tempDir;
            userTemp.irreversible = true;
            userTemp.note = "占用中的文件会跳过；删除内容不可恢复";
            plan.actions.push_back(std::move(userTemp));
        }
        else
        {
            plan.warnings.push_back("无法确定 %TEMP%，已跳过清理用户临时目录");
        }

        if (!opt.windowsDir.empty())
        {
            Action windowsTemp;
            windowsTemp.kind = ActionKind::DeleteTree;
            windowsTemp.id = "sysprep.cleanTemp.windows";
            windowsTemp.group = "封装清理";
            windowsTemp.title = "清空 Windows 临时目录";
            windowsTemp.sourceField = "sysprep.cleanTemp";
            windowsTemp.path = joinPath(opt.windowsDir, "Temp");
            windowsTemp.irreversible = true;
            windowsTemp.note = "占用中的文件会跳过；删除内容不可恢复";
            plan.actions.push_back(std::move(windowsTemp));
        }
        else
        {
            plan.warnings.push_back("无法确定 %SystemRoot%，已跳过清理 Windows 临时目录");
        }

        // SC 的 Cb_Cleanjunkfiles（ClearJunkfiles）清的不只是 Temp：
        // scpt/modules/cleanup.py 从字符串表还原的落点是 Recent（含 Custom/Automatic
        // Destinations）、Office Recent、WER（用户 + ProgramData）、INetCache、
        // NT5 的 Temporary Internet Files、Terminal Server Client 缓存（*.bmc）。
        // 这里按同一批路径补上动作；目录不存在时执行器会告警跳过。
        const int osMajorForJunk = opt.osMajor != 0 ? opt.osMajor : static_cast<int>(win7::osVersion().major);
        const auto addJunk = [&plan](const char* id, const char* title, const std::string& path) {
            if (path.empty())
            {
                return;
            }
            Action action;
            action.kind = ActionKind::DeleteTree;
            action.id = id;
            action.group = "封装清理";
            action.title = title;
            action.sourceField = "sysprep.cleanTemp";
            action.path = path;
            action.irreversible = true;
            action.note = "SC ClearJunkfiles 的清理路径；占用中的文件会跳过";
            plan.actions.push_back(std::move(action));
        };
        if (!opt.userProfile.empty())
        {
            addJunk(
                "sysprep.cleanTemp.recent",
                "清理最近使用文件记录（Recent）",
                joinPath(opt.userProfile, "AppData\\Roaming\\Microsoft\\Windows\\Recent")
            );
            addJunk(
                "sysprep.cleanTemp.officeRecent",
                "清理 Office 最近使用记录",
                joinPath(opt.userProfile, "AppData\\Roaming\\Microsoft\\Office\\Recent")
            );
            addJunk(
                "sysprep.cleanTemp.werUser",
                "清理用户 WER 报告",
                joinPath(opt.userProfile, "AppData\\Local\\Microsoft\\Windows\\WER")
            );
            addJunk(
                "sysprep.cleanTemp.inetCache",
                "清理 IE/系统网络缓存（INetCache）",
                joinPath(opt.userProfile, "AppData\\Local\\Microsoft\\Windows\\INetCache")
            );
            addJunk(
                "sysprep.cleanTemp.rdpCache",
                "清理远程桌面缓存（*.bmc）",
                joinPath(opt.userProfile, "AppData\\Local\\Microsoft\\Terminal Server Client\\Cache")
            );
            if (osMajorForJunk < 6)
            {
                addJunk(
                    "sysprep.cleanTemp.inetCacheNt5",
                    "清理 NT5 Temporary Internet Files",
                    joinPath(opt.userProfile, "Local Settings\\Temporary Internet Files")
                );
            }
        }
        if (!opt.systemDrive.empty())
        {
            addJunk(
                "sysprep.cleanTemp.werProgramData",
                "清理 ProgramData WER 报告",
                joinPath(opt.systemDrive, "ProgramData\\Microsoft\\Windows\\WER")
            );
        }
    }

    if (cfg.sysprep.cleanDllCache)
    {
        // sfc /purgecache 是 XP/2003 的开关：Vista 起 dllcache 由 WinSxS 接管，
        // Win10 的 sfc 见到它只打用法并返回 1，会把整次 --execute 判成失败（19045 实测）。
        const int osMajor = opt.osMajor != 0 ? opt.osMajor : static_cast<int>(win7::osVersion().major);
        if (opt.windowsDir.empty())
        {
            plan.warnings.push_back("无法确定 %SystemRoot%，已跳过清理 DLLCache");
        }
        else if (osMajor >= 6)
        {
            plan.warnings.push_back(
                "已跳过清理 DLLCache：sfc /purgecache 是 XP/2003 的开关，Vista 起 dllcache 由 "
                "WinSxS 接管，本机 sfc 不支持它"
            );
        }
        else
        {
            Action action;
            action.kind = ActionKind::RunCommand;
            action.id = "sysprep.cleanDllCache";
            action.group = "封装清理";
            action.title = "清理 DLLCache（sfc /purgecache）";
            action.sourceField = "sysprep.cleanDllCache";
            action.program = joinPath(opt.windowsDir, "System32\\sfc.exe");
            action.arguments = "/purgecache";
            action.irreversible = true;
            action.note = "清除 WinSxS 的缓存副本，系统需要时会从安装源还原";
            plan.actions.push_back(std::move(action));
        }
    }

    // ------------------------------------------------------------ 防流氓清理
    // 对标产品的「防流氓封装方式」：把我们逆向出来的推广残留清掉。
    // 只清有确凿证据的落地物（见 ES5P 报告 §9 的产物清单），不猜别的路径。
    if (cfg.sysprep.mode == "antiRogue")
    {
        Action softInst;
        softInst.kind = ActionKind::DeleteTree;
        softInst.id = "sysprep.antiRogue.softInst";
        softInst.group = "防流氓清理";
        softInst.title = "清空 SoftInst 推广载荷目录";
        softInst.sourceField = "sysprep.mode";
        softInst.path = joinPath(opt.systemDrive, "SoftInst");
        softInst.irreversible = true;
        softInst.note = "ES5P 用它放 wget/inst.cmd/inst.vbs 静默装推广软件；不存在时跳过";
        plan.actions.push_back(std::move(softInst));

        for (const char* hive : {"HKLM", "HKCU"})
        {
            Action runOnce = makeRegistryAction(
                ActionKind::RegistryDelete,
                std::string("sysprep.antiRogue.runOnce.") + (std::string(hive) == "HKLM" ? "hklm" : "hkcu"),
                "防流氓清理",
                std::string("删除 RunOnce 里的推广启动项（") + hive + "）",
                "sysprep.mode",
                hive,
                "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
                "inst.vbs",
                "sz"
            );
            runOnce.note = "ES5P 在 Deploy 阶段无条件注册它，SSP 开关关掉也会跑一次";
            plan.actions.push_back(std::move(runOnce));
        }
    }
    else if (cfg.sysprep.mode == "volume")
    {
        plan.warnings.push_back("封装方式 volume（大客户高级）：反编译里只找到它与「每服务器授权」同现，"
                                "sysprep 参数与 classic 相同，本次按 classic 执行");
    }

    // ------------------------------------------------------------ 封装前清理
    // 对齐 SysprepPreparator 的 PreparationTasks（docs/开源参考调研.md §2.2）。
    // 这些动作都会改系统状态且大多不可回滚，逐项默认关闭，必须显式勾选。
    const auto addCleanup = [&plan,
                             &opt](ActionKind kind, const char* id, const char* title, const char* field) {
        Action action;
        action.kind = kind;
        action.id = id;
        action.group = "封装前清理";
        action.title = title;
        action.sourceField = field;
        action.irreversible = true;
        return action;
    };

    if (cfg.sysprep.loadSrsDrivers)
    {
        defer("sysprep.loadSrsDrivers", "由 --inject-drivers --srs 处理（M6 已实现），不在封装前设置里重复");
    }
    // 服务器授权模式不是封装前的注册表动作：它是 Sysprep.inf 的 [LicenseFilePrintData] 节，
    // 由工序 5 在写 Sysprep.inf 时落地（SC 也是这么做的，见 core/sysprep_files）。
    // 这里只把「会不会生效」讲清楚 —— 客户端系统没有「每服务器授权」这回事。
    if (cfg.sysprep.perServerLicensing || cfg.sysprep.maxConnections != 5)
    {
        const win7::OsVersion version = win7::osVersion();
        if (sysprep_files::isServerProductName(version.productName))
        {
            plan.warnings.push_back(
                std::string("服务器授权模式：") +
                (cfg.sysprep.perServerLicensing
                     ? "每服务器，同时连接数 " + std::to_string(cfg.sysprep.maxConnections)
                     : std::string("每设备或每用户")) +
                " —— 由工序 5 写进 Sysprep.inf 的 [LicenseFilePrintData]，封装前不做注册表动作"
            );
        }
        else
        {
            plan.warnings.push_back(
                "服务器授权模式已配置，但本机不是服务器系统（ProductName=" +
                (version.productName.empty() ? std::string("未知") : version.productName) +
                "）—— 这一节只有 2003/Server 的 sysprep 认，SC 同样不会写"
            );
        }
    }

    if (plan.actions.empty() && plan.deferred.empty())
    {
        plan.warnings.push_back("配置里没有需要封装前执行的设置");
    }

    return plan;
}

// ---------------------------------------------------------------- 报告

std::string dryRunReport(const Plan& plan)
{
    std::string out;
    out += "封装前设置：" + std::to_string(plan.actions.size()) + " 个动作\n";

    std::string group;
    for (const Action& action : plan.actions)
    {
        if (action.group != group)
        {
            group = action.group;
            out += "\n[" + group + "]\n";
        }
        out += "  " + action.id + "  " + action.title + "\n";

        switch (action.kind)
        {
        case ActionKind::RegistrySet:
        case ActionKind::RegistryDelete:
            out += "    " +
                std::string(action.kind == ActionKind::RegistrySet ? "RegSetValueEx" : "RegDeleteValue") +
                "  " + action.hive + "\\" + action.key + "  \"" + action.valueName + "\"";
            if (action.kind == ActionKind::RegistrySet)
            {
                out += " (" + action.valueType + ") = " + actionValueText(action);
            }
            out += "\n";
            break;
        case ActionKind::RunCommand:
            out += "    执行  " + quoteIfNeeded(action.program);
            if (!action.arguments.empty())
            {
                out += " " + action.arguments;
            }
            out += "\n";
            break;
        case ActionKind::MakeDirectory:
            out += "    创建目录  " + action.path + "\n";
            break;
        case ActionKind::CopyTree:
            out += "    复制目录  " + action.path + " → " + action.destination + "\n";
            break;
        case ActionKind::MoveTree:
            out += "    移动目录内容  " + action.path + " → " + action.destination + "\n";
            break;
        case ActionKind::DeleteTree:
            out += "    删除路径  " + action.path + "（文件直接删，目录清空内容）\n";
            break;
        case ActionKind::FileCopy:
            out += "    复制文件  " + action.path + " → " + action.destination + "\n";
            break;
        case ActionKind::FileDelete:
            out += "    删除文件  " + action.path + "（不存在算成功）\n";
            break;
        case ActionKind::BcdTimeout:
            out += "    执行  " + quoteIfNeeded(action.program) + " /set {bootmgr} timeout " +
                std::to_string(action.dword) + "（执行时读取原值写入回滚日志）\n";
            break;
        case ActionKind::RegistryDeleteKey:
            out += "    RegDeleteTree  " + action.hive + "\\" + action.key + "\n";
            break;
        case ActionKind::HiveSet:
            out += "    离线写 hive  " + action.hiveFile + "  [HKU\\" + action.hiveName + "\\" + action.key +
                "] \"" + action.valueName + "\" (" + action.valueType + ") = " + actionValueText(action) +
                "\n";
            break;
        }

        if (action.requiresReboot)
        {
            out += "    需要重启后生效\n";
        }
        if (action.irreversible)
        {
            out += "    不可回滚\n";
        }
        if (!action.note.empty())
        {
            out += "    说明：" + action.note + "\n";
        }
    }

    if (!plan.deferred.empty())
    {
        out += "\n[本里程碑不执行]\n";
        for (const Deferred& item : plan.deferred)
        {
            out += "  " + item.sourceField + " —— " + item.reason + "\n";
        }
    }

    if (!plan.warnings.empty())
    {
        out += "\n[警告]\n";
        for (const std::string& warning : plan.warnings)
        {
            out += "  " + warning + "\n";
        }
    }
    if (!plan.blockers.empty())
    {
        out += "\n[阻塞项]\n";
        for (const std::string& blocker : plan.blockers)
        {
            out += "  " + blocker + "\n";
        }
    }

    out += "\nRESULT: DRY-RUN OK  （" + std::to_string(plan.actions.size()) + " 个动作，" +
        std::to_string(plan.deferred.size()) + " 项推迟）\n";
    return out;
}

std::string toJson(const Plan& plan)
{
    json root;
    root["schemaVersion"] = 1;
    root["generatedAt"] = nowText();
    root["ok"] = plan.ok;
    if (!plan.error.empty())
    {
        root["error"] = plan.error;
    }
    root["actionCount"] = plan.actions.size();

    json actions = json::array();
    for (const Action& action : plan.actions)
    {
        json item;
        item["id"] = action.id;
        item["group"] = action.group;
        item["title"] = action.title;
        item["sourceField"] = action.sourceField;
        item["kind"] = actionKindId(action.kind);
        item["requiresReboot"] = action.requiresReboot;
        item["irreversible"] = action.irreversible;
        // 允许写入失败降级的动作要显式标出来，验收脚本据此判断
        // （IE 主页在 Win10+ 的键带拒绝写入 ACL）
        item["tolerateFailure"] = action.tolerateFailure;
        item["note"] = action.note;

        switch (action.kind)
        {
        case ActionKind::RegistrySet:
        case ActionKind::RegistryDelete:
        case ActionKind::RegistryDeleteKey:
            item["hive"] = action.hive;
            item["key"] = action.key;
            item["valueName"] = action.valueName;
            item["valueType"] = action.valueType;
            item["value"] = actionValueText(action);
            break;
        case ActionKind::RunCommand:
            item["program"] = action.program;
            item["arguments"] = action.arguments;
            break;
        case ActionKind::MakeDirectory:
        case ActionKind::DeleteTree:
            item["path"] = action.path;
            break;
        case ActionKind::FileCopy:
            item["path"] = action.path;
            item["destination"] = action.destination;
            break;
        case ActionKind::FileDelete:
            item["path"] = action.path;
            break;
        case ActionKind::PppoeCreate:
            item["path"] = action.destination;
            item["connectionName"] = action.connName;
            break;
        case ActionKind::CopyTree:
        case ActionKind::MoveTree:
            item["path"] = action.path;
            item["destination"] = action.destination;
            break;
        case ActionKind::HiveSet:
            item["hiveFile"] = action.hiveFile;
            item["hiveName"] = action.hiveName;
            item["key"] = action.key;
            item["valueName"] = action.valueName;
            item["valueType"] = action.valueType;
            item["value"] = actionValueText(action);
            break;
        case ActionKind::BcdTimeout:
            item["program"] = action.program;
            item["seconds"] = action.dword;
            break;
        }
        actions.push_back(std::move(item));
    }
    root["actions"] = std::move(actions);

    json deferred = json::array();
    for (const Deferred& item : plan.deferred)
    {
        deferred.push_back({{"sourceField", item.sourceField}, {"reason", item.reason}});
    }
    root["deferred"] = std::move(deferred);
    root["warnings"] = plan.warnings;
    root["blockers"] = plan.blockers;
    return root.dump(2) + "\n";
}

// ---------------------------------------------------------------- 回滚日志

std::string journalToJson(const Journal& journal)
{
    json root;
    root["schemaVersion"] = journal.schemaVersion;
    root["createdAt"] = journal.createdAt;

    const auto writeValueFields = [](json& item, const JournalEntry& entry) {
        if (!entry.existed)
        {
            return;
        }
        item["valueType"] = entry.valueType;
        if (entry.valueType == "dword")
        {
            item["dword"] = entry.dword;
        }
        else if (entry.valueType == "qword")
        {
            item["qword"] = entry.qword;
        }
        else if (entry.valueType == "multiSz")
        {
            item["multi"] = entry.multi;
        }
        else if (entry.valueType == "binary")
        {
            item["bytesHex"] = entry.bytesHex;
        }
        else
        {
            item["text"] = entry.text;
        }
    };

    json entries = json::array();
    for (const JournalEntry& entry : journal.entries)
    {
        json item;
        item["actionId"] = entry.actionId;
        item["kind"] = entry.kind;
        if (entry.kind == "registry" || entry.kind == "hiveRegistry")
        {
            if (entry.kind == "hiveRegistry")
            {
                item["hiveFile"] = entry.hiveFile;
                item["hiveName"] = entry.hiveName;
            }
            else
            {
                item["hive"] = entry.hive;
            }
            item["key"] = entry.key;
            item["valueName"] = entry.valueName;
            item["existed"] = entry.existed;
            writeValueFields(item, entry);
        }
        else if (entry.kind == "move")
        {
            item["from"] = entry.from;
            item["to"] = entry.to;
        }
        else if (entry.kind == "bcdTimeout")
        {
            item["oldSeconds"] = entry.oldSeconds;
        }
        else if (entry.kind == "hibernateOff")
        {
            // 无附加字段：回滚时由 System32\powercfg.exe 重建命令
        }
        else if (entry.kind == "replaceFile" || entry.kind == "deleteFile")
        {
            item["path"] = entry.path;
            item["backup"] = entry.backup;
        }
        else
        {
            item["path"] = entry.path;
        }
        entries.push_back(std::move(item));
    }
    root["entries"] = std::move(entries);
    return root.dump(2) + "\n";
}

bool journalFromJson(const std::string& text, Journal& journal, std::string& error)
{
    error.clear();
    json root;
    try
    {
        root = json::parse(text);
    }
    catch (const json::exception& exception)
    {
        error = exception.what();
        return false;
    }

    if (!root.is_object())
    {
        error = "回滚日志的根不是 JSON 对象";
        return false;
    }

    Journal parsed;
    parsed.schemaVersion = root.value("schemaVersion", 1);
    parsed.createdAt = root.value("createdAt", std::string());
    if (parsed.schemaVersion != 1 && parsed.schemaVersion != 2)
    {
        error = "不支持的回滚日志版本：" + std::to_string(parsed.schemaVersion);
        return false;
    }
    const bool legacy = parsed.schemaVersion == 1;
    if (!root.contains("entries") || !root["entries"].is_array())
    {
        error = "回滚日志缺少 entries 数组";
        return false;
    }

    try
    {
        for (const auto& item : root["entries"])
        {
            if (!item.is_object())
            {
                error = "回滚日志条目不是 JSON 对象";
                return false;
            }
            JournalEntry entry;
            entry.actionId = item.value("actionId", std::string());
            entry.kind = item.value("kind", std::string());
            if (entry.kind == "registry" || entry.kind == "hiveRegistry")
            {
                if (entry.kind == "hiveRegistry")
                {
                    entry.hiveFile = item.value("hiveFile", std::string());
                    entry.hiveName = item.value("hiveName", std::string());
                }
                else
                {
                    entry.hive = item.value("hive", std::string());
                }
                entry.key = item.value("key", std::string());
                entry.valueName = item.value("valueName", std::string());
                entry.existed = item.value("existed", false);
                if (entry.existed)
                {
                    entry.valueType = item.value("valueType", std::string("sz"));
                    entry.text = item.value("text", std::string());
                    entry.dword = item.value("dword", 0u);
                    entry.qword = item.value("qword", 0ull);
                    entry.bytesHex = item.value("bytesHex", std::string());
                    if (item.contains("multi") && item["multi"].is_array())
                    {
                        for (const auto& value : item["multi"])
                        {
                            entry.multi.push_back(value.get<std::string>());
                        }
                    }
                }
            }
            else if (entry.kind == "move")
            {
                entry.from = item.value("from", std::string());
                entry.to = item.value("to", std::string());
            }
            else if (entry.kind == "command")
            {
                if (!legacy)
                {
                    error = "v2 回滚日志不允许命令字符串条目";
                    return false;
                }
                entry.undoCommand = item.value("undoCommand", std::string());
                std::string parseError;
                if (!parseLegacyUndoCommand(entry.undoCommand, entry, parseError))
                {
                    error = "旧版回滚日志包含无法安全识别的撤销命令，拒绝执行：" + entry.undoCommand;
                    return false;
                }
            }
            else if (entry.kind == "bcdTimeout")
            {
                if (!item.contains("oldSeconds") || !item["oldSeconds"].is_number_integer())
                {
                    error = "回滚日志的 bcdTimeout 条目缺少整数 oldSeconds";
                    return false;
                }
                entry.oldSeconds = item["oldSeconds"].get<int>();
                if (entry.oldSeconds < 0 || entry.oldSeconds > 31536000)
                {
                    error = "回滚日志的 bcdTimeout 数值超出范围";
                    return false;
                }
            }
            else if (entry.kind == "hibernateOff")
            {
                // 无附加字段
            }
            else if (entry.kind == "replaceFile" || entry.kind == "deleteFile")
            {
                entry.path = item.value("path", std::string());
                entry.backup = item.value("backup", std::string());
                if (entry.path.empty() || entry.backup.empty())
                {
                    error = "回滚日志的文件还原条目缺少 path 或 backup";
                    return false;
                }
            }
            else if (entry.kind == "copy" || entry.kind == "createDir")
            {
                entry.path = item.value("path", std::string());
                if (entry.path.empty())
                {
                    error = "回滚日志条目缺少 path";
                    return false;
                }
            }
            else
            {
                error = "不支持的回滚条目类型：" + entry.kind;
                return false;
            }
            parsed.entries.push_back(std::move(entry));
        }
    }
    catch (const json::exception& exception)
    {
        error = exception.what();
        return false;
    }

    std::uint32_t schemaVersion = parsed.schemaVersion;
    parsed.schemaVersion = 2; // 旧版条目已转换成结构化动作；后续只写 v2
    journal = std::move(parsed);
    journal.schemaVersion = schemaVersion == 1 ? 2 : schemaVersion;
    return true;
}

// ---------------------------------------------------------------- 执行与回滚

ExecResult executeActions(const std::vector<Action>& actions)
{
    ExecResult result;
    result.ok = true;
    result.journal.schemaVersion = 2;
    result.journal.createdAt = nowText();

    for (const Action& action : actions)
    {
        std::string error;
        if (!executeOne(action, result, error))
        {
            result.ok = false;
            result.failed += 1;
            result.error = action.id + "：" + error;
            result.log.push_back("失败  " + action.id + "：" + error);
            return result;
        }
        ++result.applied;
    }
    return result;
}

ExecResult execute(const Plan& plan)
{
    return executeActions(plan.actions);
}

ExecResult rollback(const Journal& journal, bool dryRun)
{
    ExecResult result;
    result.ok = true;
    result.journal = journal;

    for (auto it = journal.entries.rbegin(); it != journal.entries.rend(); ++it)
    {
        std::string error;
        if (!rollbackOne(*it, dryRun, result, error))
        {
            result.ok = false;
            result.failed += 1;
            result.error = it->actionId + "：" + error;
            result.log.push_back("回滚失败  " + it->actionId + "：" + error);
            return result;
        }
        ++result.applied;
    }
    return result;
}

// ---------------------------------------------------------------- 自检

bool selfTest(std::string& report, std::string& error)
{
    const std::string key = "Software\\OpenSysprepTool\\SelfTest";

    std::string cleanupError;
    regio::deleteTree(regio::Hive::CurrentUser, key, cleanupError);

    std::vector<Action> actions;

    Action text = makeRegistryAction(
        ActionKind::RegistrySet, "selftest.text", "自检", "写字符串", "selftest", "HKCU", key, "Text", "sz"
    );
    text.text = "hello 自检";
    actions.push_back(std::move(text));

    Action number = makeRegistryAction(
        ActionKind::RegistrySet,
        "selftest.dword",
        "自检",
        "写 DWORD",
        "selftest",
        "HKCU",
        key,
        "Number",
        "dword"
    );
    number.dword = 42;
    actions.push_back(std::move(number));

    Action list = makeRegistryAction(
        ActionKind::RegistrySet,
        "selftest.multi",
        "自检",
        "写多字符串",
        "selftest",
        "HKCU",
        key,
        "List",
        "multiSz"
    );
    list.multi = {"a", "b"};
    actions.push_back(std::move(list));

    const ExecResult applied = executeActions(actions);
    if (!applied.ok)
    {
        error = "写入失败：" + applied.error;
        return false;
    }
    if (applied.journal.entries.size() != 3)
    {
        error = "回滚记录数量不符：期望 3，实际 " + std::to_string(applied.journal.entries.size());
        return false;
    }

    regio::Key handle = regio::open(regio::Hive::CurrentUser, key, false, error);
    if (!handle.valid())
    {
        return false;
    }
    regio::Value value;
    bool exists = false;
    if (!regio::readValue(handle, "Text", value, exists, error) || !exists || value.text != "hello 自检")
    {
        error = error.empty() ? "字符串值读回不一致" : error;
        return false;
    }
    if (!regio::readValue(handle, "Number", value, exists, error) || !exists || value.dword != 42)
    {
        error = error.empty() ? "DWORD 值读回不一致" : error;
        return false;
    }
    if (!regio::readValue(handle, "List", value, exists, error) || !exists ||
        value.multi != std::vector<std::string>{"a", "b"})
    {
        error = error.empty() ? "多字符串值读回不一致" : error;
        return false;
    }
    handle.close();

    const ExecResult reverted = rollback(applied.journal, false);
    if (!reverted.ok)
    {
        error = "回滚失败：" + reverted.error;
        return false;
    }

    handle = regio::open(regio::Hive::CurrentUser, key, false, error);
    if (handle.valid())
    {
        bool stillThere = false;
        if (!regio::readValue(handle, "Text", value, stillThere, error))
        {
            return false;
        }
        if (stillThere)
        {
            error = "回滚后值仍然存在";
            return false;
        }
    }
    else if (error.find("GetLastError=2") != std::string::npos)
    {
        error.clear();
    }

    regio::deleteTree(regio::Hive::CurrentUser, key, cleanupError);

    report = "prepare selftest OK（3 个动作已写入并回滚，值已还原）";
    return true;
}

} // namespace osp::prepare
