#include "core/stepprobe.hpp"

#include "core/regio.hpp"
#include "core/win7.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

namespace osp::stepprobe {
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

bool fileExists(const std::string& utf8Path)
{
    std::error_code code;
    return !utf8Path.empty() && fs::exists(win7::pathFromUtf8(utf8Path), code) && !code;
}

bool directoryExists(const std::string& utf8Path)
{
    std::error_code code;
    return !utf8Path.empty() && fs::is_directory(win7::pathFromUtf8(utf8Path), code) && !code;
}

// 系统目录。GetSystemWindowsDirectoryW 不受 WOW64 重定向影响。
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

std::string join(const std::string& left, const std::string& right)
{
    if (left.empty())
    {
        return right;
    }
    const char backslash = static_cast<char>(92);
    std::string base = left;
    if (base.back() == backslash || base.back() == '/')
    {
        base.pop_back();
    }
    return base + backslash + right;
}

bool containsNoCase(const std::string& haystack, const std::string& needle)
{
    if (needle.empty() || haystack.size() < needle.size())
    {
        return false;
    }
    const auto lower = [](char ch) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    };
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i)
    {
        bool hit = true;
        for (std::size_t j = 0; j < needle.size(); ++j)
        {
            if (lower(haystack[i + j]) != lower(needle[j]))
            {
                hit = false;
                break;
            }
        }
        if (hit)
        {
            return true;
        }
    }
    return false;
}

// 服务的 Start 值：0/1 = 引导/系统启动时加载，3 = 按需，4 = 禁用。
// 不存在返回 -1。
int serviceStart(const std::string& service)
{
    std::string error;
    regio::Key key = regio::open(
        regio::Hive::LocalMachine,
        "SYSTEM" + std::string(1, static_cast<char>(92)) + "CurrentControlSet" + static_cast<char>(92) +
            "Services" + static_cast<char>(92) + service,
        false,
        error
    );
    if (!key.valid())
    {
        return -1;
    }
    regio::Value value;
    bool exists = false;
    if (!regio::readValue(key, "Start", value, exists, error) || !exists)
    {
        return -1;
    }
    if (value.type != regio::ValueType::Dword)
    {
        return -1;
    }
    return static_cast<int>(value.dword);
}

std::string readString(regio::Hive hive, const std::string& subKey, const std::string& name, bool& exists)
{
    exists = false;
    std::string error;
    regio::Key key = regio::open(hive, subKey, false, error);
    if (!key.valid())
    {
        return std::string();
    }
    regio::Value value;
    if (!regio::readValue(key, name, value, exists, error) || !exists)
    {
        exists = false;
        return std::string();
    }
    switch (value.type)
    {
    case regio::ValueType::String:
    case regio::ValueType::ExpandString:
        return value.text;
    case regio::ValueType::Dword:
        return std::to_string(value.dword);
    default:
        return regio::describeValue(value);
    }
}

bool keyExists(const std::string& subKey)
{
    std::string error;
    regio::Key key = regio::open(regio::Hive::LocalMachine, subKey, false, error);
    return key.valid();
}

} // namespace

// ---------------------------------------------------------------- 工序 1

StorageProbe storage()
{
    StorageProbe probe;
    const char bs = static_cast<char>(92);
    const std::string services = "SYSTEM" + std::string(1, bs) + "CurrentControlSet" + bs + "Services";

    bool exists = false;
    probe.bootDeviceInstance =
        readString(regio::Hive::LocalMachine, services + bs + "disk" + bs + "Enum", "0", exists);
    if (!exists)
    {
        probe.bootDeviceInstance.clear();
    }

    // 控制器驱动：只看 Start<=1（引导期加载）的那几个，避免把按需加载的也算进来。
    const int nvmeStart = serviceStart("stornvme");
    const int ahciStart = serviceStart("storahci");
    const int ideStart = serviceStart("pciide");
    const int vendorStart = std::max(serviceStart("iaStorA"), serviceStart("iaStorAV"));

    const bool instanceNvme = containsNoCase(probe.bootDeviceInstance, "NVMe");

    probe.nvme = instanceNvme || (nvmeStart == 0 || nvmeStart == 1);
    probe.ahci = !probe.nvme && (ahciStart == 0 || ahciStart == 1);
    probe.ide = !probe.nvme && !probe.ahci && (ideStart == 0 || ideStart == 1);
    probe.vendorDriver = vendorStart == 0 || vendorStart == 1;

    if (probe.nvme)
    {
        probe.driverName = "stornvme";
        probe.controllerName = "Standard NVM Express Controller";
    }
    else if (probe.ahci)
    {
        probe.driverName = "storahci";
        probe.controllerName = "Standard SATA AHCI Controller";
    }
    else if (probe.vendorDriver)
    {
        probe.driverName = "iaStorA/iaStorAV";
        probe.controllerName = "Vendor RAID/AHCI controller";
    }
    else if (probe.ide)
    {
        probe.driverName = "pciide";
        probe.controllerName = "Standard Dual Channel PCI IDE Controller";
    }

    const std::string root = systemRoot();
    probe.mshdcInf = fileExists(join(join(root, "inf"), "mshdc.inf"));
    probe.schdcInf = fileExists(join(join(root, "inf"), "Schdc.inf"));

    probe.evidence.push_back(
        "启动盘设备实例: " +
        (probe.bootDeviceInstance.empty() ? std::string("（未知）") : probe.bootDeviceInstance)
    );
    probe.evidence.push_back(
        "控制器驱动: " + (probe.driverName.empty() ? std::string("（未识别）") : probe.driverName) + " / " +
        (probe.controllerName.empty() ? std::string("（未识别）") : probe.controllerName)
    );
    probe.evidence.push_back(
        "服务 Start 值: stornvme=" + std::to_string(nvmeStart) + " storahci=" + std::to_string(ahciStart) +
        " pciide=" + std::to_string(ideStart) + " iaStorA=" + std::to_string(vendorStart)
    );
    probe.evidence.push_back(
        std::string("mshdc.inf=") + (probe.mshdcInf ? "有" : "无") +
        " Schdc.inf=" + (probe.schdcInf ? "有" : "无")
    );

    if (probe.nvme)
    {
        probe.verdict =
            "启动盘走 NVMe（stornvme）。SC 这一步是把 IDE 控制器在「厂商模式」与「标准双通道」之间切换，"
            "NVMe 没有 IDE 模式可切，本步不适用";
    }
    else if (probe.vendorDriver)
    {
        probe.verdict = "启动盘走厂商 SATA/RAID 驱动（iaStorA/iaStorAV）。这才是 SC 这一步真正要处理的场景："
                        "不换驱动就搬到别的机器会蓝屏。自动切换需要离线注入 + 回滚验证，本版本不自动做";
    }
    else if (probe.ahci)
    {
        probe.verdict = "启动盘走 AHCI（storahci），这已是微软的标准控制器驱动，SC 想要的结果已经达成；"
                        "再改回 legacy IDE 会让系统丢盘，本步不执行";
    }
    else if (probe.ide)
    {
        probe.verdict = "启动盘走 legacy IDE（pciide），已经是 SC 口中的「标准模式」，无需改动";
    }
    else
    {
        probe.verdict = "识别不出启动盘控制器驱动，本步不执行（不猜）";
    }
    return probe;
}

// ---------------------------------------------------------------- 工序 3

HalProbe hal()
{
    HalProbe probe;
    const char bs = static_cast<char>(92);
    const std::string enumRoot = "SYSTEM" + std::string(1, bs) + "CurrentControlSet" + bs + "Enum";

    const std::string root = systemRoot();
    probe.dtecthalInf = fileExists(join(join(root, "inf"), "dtecthal.inf"));

    probe.acpiHal = keyExists(enumRoot + bs + "ACPI_HAL");
    probe.rootAcpiHal = keyExists(enumRoot + bs + "Root" + bs + "ACPI_HAL");
    probe.pciHal = keyExists(enumRoot + bs + "PCI_HAL");

    bool exists = false;
    probe.halDesc = readString(
        regio::Hive::LocalMachine,
        enumRoot + bs + "Root" + bs + "ACPI_HAL" + bs + "0000",
        "DeviceDesc",
        exists
    );
    if (!exists)
    {
        probe.halDesc.clear();
    }

    probe.evidence.push_back(
        std::string("dtecthal.inf=") + (probe.dtecthalInf ? "有" : "无") + "（只有 XP/2003 带这个文件）"
    );
    probe.evidence.push_back(
        std::string("Enum\\ACPI_HAL=") + (probe.acpiHal ? "有" : "无") + " Enum\\Root\\ACPI_HAL=" +
        (probe.rootAcpiHal ? "有" : "无") + " Enum\\PCI_HAL=" + (probe.pciHal ? "有" : "无")
    );
    probe.evidence.push_back(
        "当前 HAL: " + (probe.halDesc.empty() ? std::string("（未知）") : probe.halDesc)
    );

    if (probe.acpiHal && !probe.dtecthalInf)
    {
        probe.verdict = "Vista 起 HAL 统一成 ACPI，这台机器没有 Standard PC 模式可切（dtecthal.inf 不存在）。"
                        "SC 这一步在 XP 上才成立";
    }
    else if (probe.pciHal)
    {
        probe.verdict = "这是台非 ACPI 的老机器（Enum\\PCI_HAL 存在），SC 的换 HAL 流程适用；本版本不自动做";
    }
    else
    {
        probe.verdict = "HAL 结构识别不出（既没有 ACPI_HAL 也没有 PCI_HAL），本步不执行";
    }
    return probe;
}

// ---------------------------------------------------------------- 工序 6

DllCacheProbe dllCache()
{
    DllCacheProbe probe;
    const std::string root = systemRoot();
    probe.path = join(join(root, "System32"), "dllcache");

    probe.exists = directoryExists(probe.path);
    probe.winSxS = directoryExists(join(root, "WinSxS"));

    if (probe.exists)
    {
        std::error_code code;
        for (fs::recursive_directory_iterator it(win7::pathFromUtf8(probe.path), code), end; it != end;
             it.increment(code))
        {
            if (code)
            {
                break;
            }
            if (it->is_regular_file(code) && !code)
            {
                ++probe.fileCount;
                probe.bytes += it->file_size(code);
                if (code)
                {
                    break;
                }
            }
        }
    }

    if (!probe.exists && probe.winSxS)
    {
        probe.verdict =
            "本机没有 %SystemRoot%\\System32\\dllcache（Vista 起由 WinSxS 组件存储取代），无缓存可清。"
            "SC 这一步针对 XP/2003";
    }
    else if (probe.exists)
    {
        probe.verdict = "dllcache 存在，共 " + std::to_string(probe.fileCount) + " 个文件 / " +
            std::to_string(probe.bytes / (1024ULL * 1024ULL)) + " MB，可清理（清后由部署阶段从 WinSxS 还原）";
    }
    else
    {
        probe.verdict = "既没有 dllcache 也没有 WinSxS，本步不执行（不猜）";
    }
    return probe;
}

// ---------------------------------------------------------------- 汇总

std::string gateReport()
{
    const StorageProbe s = storage();
    const HalProbe h = hal();
    const DllCacheProbe d = dllCache();

    std::string out;
    out += "闸门工序的现场取证（只读，不改任何东西）\n\n";
    out += "工序 1  改 IDE 控制器为标准模式\n";
    for (const std::string& line : s.evidence)
    {
        out += "  " + line + "\n";
    }
    out += "  结论：" + s.verdict + "\n\n";

    out += "工序 3  改电源模式（Standard PC）\n";
    for (const std::string& line : h.evidence)
    {
        out += "  " + line + "\n";
    }
    out += "  结论：" + h.verdict + "\n\n";

    out += "工序 6  清 DllCache\n";
    out += "  dllcache=" + std::string(d.exists ? "有" : "无") +
        " WinSxS=" + std::string(d.winSxS ? "有" : "无") + " 文件数=" + std::to_string(d.fileCount) +
        " 字节=" + std::to_string(d.bytes) + "\n";
    out += "  结论：" + d.verdict + "\n\n";

    out += "工序 9  处理硬件抽象层\n";
    out += "  实测（2026-12-05，Win10 22H2）：\n"
           "  ① 管理员身份 RegDeleteTree → GetLastError=5 拒绝访问，删不动；\n"
           "  ② 改用 SYSTEM 计划任务（schtasks /ru SYSTEM）能删掉，重启后系统照常启动、\n"
           "     PnP 自己重建 Enum\\ACPI_HAL，HAL 仍是 hal.inf —— 但 72 个设备变 Unknown\n"
           "     （ACPI\\PNP0xxx 系统设备与 PCI 根端口一片）。\n";
    out += "  结论：Vista 起 HAL 统一为 ACPI，这一步在 XP 上才有意义；在 Win10 上\n"
           "        要么删不动、要么删了伤系统。本工具只取证不执行，也不提供 SYSTEM 变体\n";
    return out;
}

} // namespace osp::stepprobe
