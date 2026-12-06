#include "core/drvinv.hpp"

#include "core/ini.hpp"
#include "core/win7.hpp"

#include <windows.h>
#include <cfgmgr32.h>
#include <devguid.h>
#include <setupapi.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <utility>

#include <nlohmann/json.hpp>

namespace osp::drvinv {
namespace {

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

std::string lowerAscii(std::string text)
{
    for (char& ch : text)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

// SPDRP_HARDWAREID 是 REG_MULTI_SZ，两条之间用单个 NUL 分隔、末尾再多一个 NUL。
std::vector<std::string> splitMultiSz(const std::vector<wchar_t>& raw)
{
    std::vector<std::string> out;
    std::wstring current;
    for (wchar_t ch : raw)
    {
        if (ch == L'\0')
        {
            if (current.empty())
            {
                break; // 双 NUL 结尾
            }
            out.push_back(toUtf8(current));
            current.clear();
            continue;
        }
        current.push_back(ch);
    }
    if (!current.empty())
    {
        out.push_back(toUtf8(current));
    }
    return out;
}

// 读字符串型设备属性（SPDRP_CLASS / SPDRP_CLASSGUID / SPDRP_DRIVER 都用它）。
std::string stringProperty(HDEVINFO set, SP_DEVINFO_DATA& info, DWORD property)
{
    wchar_t buffer[512] = {};
    DWORD type = 0;
    DWORD size = 0;
    if (::SetupDiGetDeviceRegistryPropertyW(
            set, &info, property, &type, reinterpret_cast<PBYTE>(buffer), sizeof(buffer), &size
        ) == 0)
    {
        return std::string();
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ)
    {
        return std::string();
    }
    return toUtf8(std::wstring(buffer));
}

std::vector<std::string> multiSzProperty(HDEVINFO set, SP_DEVINFO_DATA& info, DWORD property)
{
    std::vector<wchar_t> buffer(2048, 0);
    DWORD type = 0;
    DWORD needed = 0;
    if (::SetupDiGetDeviceRegistryPropertyW(
            set,
            &info,
            property,
            &type,
            reinterpret_cast<PBYTE>(buffer.data()),
            static_cast<DWORD>(buffer.size() * sizeof(wchar_t)),
            &needed
        ) == 0)
    {
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0)
        {
            return {};
        }
        buffer.assign(static_cast<std::size_t>(needed / sizeof(wchar_t)) + 2, 0);
        if (::SetupDiGetDeviceRegistryPropertyW(
                set,
                &info,
                property,
                &type,
                reinterpret_cast<PBYTE>(buffer.data()),
                static_cast<DWORD>(buffer.size() * sizeof(wchar_t)),
                &needed
            ) == 0)
        {
            return {};
        }
    }
    if (type != REG_MULTI_SZ)
    {
        return {};
    }
    return splitMultiSz(buffer);
}

// 设备的驱动键（HKLM\SYSTEM\...\Control\Class\{GUID}\NNNN）里的 InfPath 就是
// 这次安装用的 oemNN.inf。这是「设备 → 包」唯一可靠的官方映射，不用猜。
void readDriverKey(HDEVINFO set, SP_DEVINFO_DATA& info, std::string& infPath, std::string& driverDesc)
{
    const HKEY key = ::SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE);
    if (key == INVALID_HANDLE_VALUE)
    {
        return;
    }
    wchar_t buffer[512] = {};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    if (::RegQueryValueExW(key, L"InfPath", nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size) ==
            ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ))
    {
        infPath = toUtf8(std::wstring(buffer));
    }
    size = sizeof(buffer);
    if (::RegQueryValueExW(key, L"DriverDesc", nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size) ==
            ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ))
    {
        driverDesc = toUtf8(std::wstring(buffer));
    }
    ::RegCloseKey(key);
}

std::uint32_t serviceStart(const std::string& service)
{
    const std::wstring path = L"SYSTEM\\CurrentControlSet\\Services\\" + toWide(service);
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
    {
        return 0xFFFFFFFF; // 服务不存在
    }
    DWORD value = 0xFFFFFFFF;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const LONG rc =
        ::RegQueryValueExW(key, L"Start", nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size);
    ::RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD)
    {
        return 0xFFFFFFFF;
    }
    return value;
}

// 从 INF 里找 AddService 声明的服务名。写法可能是
//   AddService=iaStorA,2,iaStorA_ServiceInstall
//   AddService=iaStorA            （罕见，但不排除）
// 同一个 INF 里可能有多个，全部收下。
std::vector<std::string> servicesOfInf(const std::string& infFile)
{
    std::vector<std::string> services;
    const std::string systemRoot = [] {
        wchar_t buffer[MAX_PATH * 2] = {};
        const UINT length = ::GetSystemWindowsDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
        return length == 0 ? std::string() : toUtf8(std::wstring(buffer, length));
    }();
    if (systemRoot.empty() || infFile.empty())
    {
        return services;
    }
    const std::string path = systemRoot + "\\INF\\" + infFile;
    std::ifstream in(win7::pathFromUtf8(path), std::ios::binary);
    if (!in)
    {
        return services;
    }
    std::string line;
    while (std::getline(in, line))
    {
        // INF 可能是 UTF-16；UTF-16 的 ASCII 字节会夹着 NUL，这里把它当噪声跳过，
        // 真正的 AddService 行在两种编码下都能被下面的前缀匹配到（UTF-16 时字符间有 NUL，
        // 所以额外按「去掉 NUL 再比」处理）。
        std::string compact;
        compact.reserve(line.size());
        for (char ch : line)
        {
            if (ch != '\0')
            {
                compact.push_back(ch);
            }
        }
        const std::string trimmed = [&compact] {
            const std::size_t first = compact.find_first_not_of(" \t");
            return first == std::string::npos ? std::string() : compact.substr(first);
        }();
        if (trimmed.size() < 11 || lowerAscii(trimmed.substr(0, 11)) != "addservice=")
        {
            continue;
        }
        const std::string rest = trimmed.substr(11);
        const std::size_t comma = rest.find(',');
        const std::string name = (comma == std::string::npos ? rest : rest.substr(0, comma));
        const std::string clean = [&name] {
            std::string out;
            for (char ch : name)
            {
                if (!std::isspace(static_cast<unsigned char>(ch)))
                {
                    out.push_back(ch);
                }
            }
            return out;
        }();
        if (!clean.empty())
        {
            services.push_back(clean);
        }
    }
    return services;
}

} // namespace

Inventory groupOnly(const std::vector<Device>& devices)
{
    Inventory result;
    result.ok = true;
    result.devices = devices;
    result.presentDevices = devices.size();

    std::vector<std::string> order; // 保持包名的自然顺序，输出稳定
    std::map<std::string, DriverPackage> byPackage;
    for (const Device& device : devices)
    {
        // 只有 oemNN.inf 才是「装进来的第三方包」。in-box 驱动也会写 InfPath，
        // 但值是 input.inf / machine.inf / disk.inf 这类系统自带名 —— 那些不是包，
        // 把它们当包会把报告刷成 41 条毫无意义的条目（实测过）。
        const std::string infLower = lowerAscii(device.infPath);
        if (infLower.rfind("oem", 0) != 0 || infLower.size() <= 3)
        {
            continue;
        }
        auto it = byPackage.find(lowerAscii(device.infPath));
        if (it == byPackage.end())
        {
            DriverPackage package;
            package.publishedName = device.infPath;
            package.className = device.className;
            package.driverDesc = device.driverDesc;
            it = byPackage.emplace(lowerAscii(device.infPath), std::move(package)).first;
            order.push_back(lowerAscii(device.infPath));
        }
        DriverPackage& package = it->second;
        ++package.deviceCount;
        for (const std::string& hwid : device.hardwareIds)
        {
            if (std::find(package.hardwareIds.begin(), package.hardwareIds.end(), hwid) ==
                package.hardwareIds.end())
            {
                package.hardwareIds.push_back(hwid);
            }
        }
    }

    for (const std::string& key : order)
    {
        DriverPackage package = std::move(byPackage[key]);
        // boot-start 判定要读 INF 与注册表，只有在现场环境下才有意义；
        // groupOnly 是纯函数，这里不做，留给 inventory() 填。
        result.packages.push_back(std::move(package));
    }
    return result;
}

Inventory inventory()
{
    Inventory result;
    const HDEVINFO set = ::SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
    {
        result.error = "SetupDiGetClassDevs 失败（GetLastError=" + std::to_string(::GetLastError()) + "）";
        return result;
    }

    for (DWORD index = 0;; ++index)
    {
        SP_DEVINFO_DATA info = {};
        info.cbSize = sizeof(info);
        if (::SetupDiEnumDeviceInfo(set, index, &info) == 0)
        {
            break;
        }

        Device device;
        wchar_t instanceId[1024] = {};
        if (::SetupDiGetDeviceInstanceIdW(
                set, &info, instanceId, static_cast<DWORD>(std::size(instanceId)), nullptr
            ) != 0)
        {
            device.instanceId = toUtf8(std::wstring(instanceId));
        }
        device.hardwareIds = multiSzProperty(set, info, SPDRP_HARDWAREID);
        device.className = stringProperty(set, info, SPDRP_CLASS);
        device.classGuid = stringProperty(set, info, SPDRP_CLASSGUID);
        readDriverKey(set, info, device.infPath, device.driverDesc);
        if (device.driverDesc.empty())
        {
            device.driverDesc = stringProperty(set, info, SPDRP_DEVICEDESC);
        }
        // 问题码：设备管理器里那个黄色感叹号。删驱动包最容易造成的后果就是
        // 某个设备的驱动被删而系统又找不到替代品，这里先记下来，删完再比一次。
        {
            ULONG status = 0;
            ULONG problem = 0;
            if (::CM_Get_DevNode_Status(&status, &problem, info.DevInst, 0) == CR_SUCCESS)
            {
                device.problem = static_cast<int>(problem);
            }
        }
        result.devices.push_back(std::move(device));
    }
    ::SetupDiDestroyDeviceInfoList(set);

    result = groupOnly(result.devices);

    // 补 boot-start 判定：包里的任一服务 Start=0 就算 boot-start。
    for (DriverPackage& package : result.packages)
    {
        const std::vector<std::string> services = servicesOfInf(package.publishedName);
        std::string joined;
        for (const std::string& service : services)
        {
            if (!joined.empty())
            {
                joined += ",";
            }
            joined += service;
            if (serviceStart(service) == 0)
            {
                package.bootStart = true;
            }
        }
        package.services = joined;
    }
    return result;
}

std::vector<InfPackage> scanInfPackages()
{
    std::vector<InfPackage> packages;
    wchar_t rootBuffer[MAX_PATH * 2] = {};
    const UINT rootLength =
        ::GetSystemWindowsDirectoryW(rootBuffer, static_cast<UINT>(std::size(rootBuffer)));
    if (rootLength == 0)
    {
        return packages;
    }
    const std::string pattern = toUtf8(std::wstring(rootBuffer, rootLength)) + "\\INF\\oem*.inf";

    WIN32_FIND_DATAW data = {};
    HANDLE handle = ::FindFirstFileW(toWide(pattern).c_str(), &data);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return packages;
    }

    const std::string infDir = toUtf8(std::wstring(rootBuffer, rootLength)) + "\\INF";
    do
    {
        const std::string name = toUtf8(std::wstring(data.cFileName));
        const osp::ini::Document document = osp::ini::loadFile(infDir + "\\" + name);
        if (!document.ok)
        {
            continue; // INF 解析不出来就跳过，不阻断整份计划
        }
        // INF 里的 Provider 常写成 %ManufacturerName%，真名在 [Strings] 段里。
        // 不展开的话微软自家包也会显示成 %ManufacturerName%，靠它过滤 Microsoft 会失灵。
        const auto expand = [&document](std::string text) {
            const std::string::size_type begin = text.find('%');
            const std::string::size_type end = text.rfind('%');
            if (begin == std::string::npos || end == begin || end - begin < 2)
            {
                return text;
            }
            const std::string key = text.substr(begin + 1, end - begin - 1);
            const std::string resolved = document.get("Strings", key);
            return resolved.empty() ? text : resolved;
        };

        InfPackage package;
        package.publishedName = name;
        package.provider = expand(document.get("Version", "Provider"));
        package.className = document.get("Version", "Class");
        package.version = document.get("Version", "DriverVer");
        packages.push_back(std::move(package));
    } while (::FindNextFileW(handle, &data));
    ::FindClose(handle);

    std::sort(packages.begin(), packages.end(), [](const InfPackage& a, const InfPackage& b) {
        return a.publishedName.size() != b.publishedName.size()
            ? a.publishedName.size() < b.publishedName.size()
            : a.publishedName < b.publishedName;
    });
    return packages;
}

std::vector<InfPackage> mergeWithInventory(std::vector<InfPackage> packages, const Inventory& inv)
{
    for (InfPackage& package : packages)
    {
        for (const DriverPackage& fromDevices : inv.packages)
        {
            if (lowerAscii(fromDevices.publishedName) != lowerAscii(package.publishedName))
            {
                continue;
            }
            package.deviceCount = fromDevices.deviceCount;
            package.hardwareIds = fromDevices.hardwareIds;
            package.bootStart = fromDevices.bootStart;
            break;
        }
    }
    return packages;
}

bool bootStartOfInf(const std::string& infName, bool& known)
{
    known = false;
    const std::vector<std::string> services = servicesOfInf(infName);
    if (services.empty())
    {
        return false;
    }
    known = true;
    for (const std::string& service : services)
    {
        if (serviceStart(service) == 0)
        {
            return true;
        }
    }
    return false;
}

std::string toJson(const Inventory& inv)
{
    using nlohmann::json;
    json root;
    root["ok"] = inv.ok;
    root["error"] = inv.error;
    root["presentDevices"] = inv.presentDevices;

    json packages = json::array();
    for (const DriverPackage& package : inv.packages)
    {
        packages.push_back({
            {"publishedName", package.publishedName},
            {"class", package.className},
            {"desc", package.driverDesc},
            {"deviceCount", package.deviceCount},
            {"bootStart", package.bootStart},
            {"services", package.services},
            {"hardwareIds", package.hardwareIds},
        });
    }
    root["packages"] = packages;

    json devices = json::array();
    for (const Device& device : inv.devices)
    {
        devices.push_back({
            {"instanceId", device.instanceId},
            {"class", device.className},
            {"desc", device.driverDesc},
            {"infPath", device.infPath},
            {"hardwareIds", device.hardwareIds},
        });
    }
    root["devices"] = devices;
    return root.dump(2) + "\n";
}

std::string textReport(const Inventory& inv)
{
    std::string out;
    out += "设备 " + std::to_string(inv.presentDevices) + " 个；带第三方驱动包的 " +
        std::to_string(inv.packages.size()) + " 个包\n";
    for (const DriverPackage& package : inv.packages)
    {
        out += "  " + package.publishedName + "  [" + package.className + "]  " +
            std::to_string(package.deviceCount) + " 个设备";
        if (package.bootStart)
        {
            out += "  boot-start";
        }
        out += "\n";
        const std::size_t shown = std::min<std::size_t>(package.hardwareIds.size(), 3);
        for (std::size_t i = 0; i < shown; ++i)
        {
            out += "      " + package.hardwareIds[i] + "\n";
        }
        if (package.hardwareIds.size() > shown)
        {
            out += "      …共 " + std::to_string(package.hardwareIds.size()) + " 条 HWID\n";
        }
    }
    return out;
}

} // namespace osp::drvinv
