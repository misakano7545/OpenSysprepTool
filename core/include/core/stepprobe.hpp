#pragma once

// 闸门工序的现场取证（SC 的工序 1 / 3 / 6 / 9）
//
// 为什么需要这一层：这四步以前在工序表里只写「高风险改写，默认不执行」，
// 既不说明「为什么不做」，也不说明「在这台机器上到底需不需要做」。
// SC 写的这三步（改 IDE 控制器、改电源模式、清 DllCache、清 HAL）全部是
// XP/2003 时代的动作，在现代 Windows 上要么不适用、要么做了没有意义。
// 与其猜，不如在运行时把证据抓出来，逐条说清楚。
//
// 全部只读：这些函数不写注册表、不删文件。真正的动作由 pipeline 决定要不要调。

#include <string>
#include <vector>

namespace osp::stepprobe {

// 工序 1：存储控制器
struct StorageProbe
{
    std::string bootDeviceInstance; // HKLM\SYSTEM\CurrentControlSet\Services\disk\Enum\0
    std::string controllerName;     // 「Standard NVM Express Controller」这类
    std::string driverName;         // stornvme / storahci / iaStorA / pciide ...
    bool nvme = false;
    bool ahci = false;
    bool ide = false;
    bool vendorDriver = false; // iaStorA / iaStorAV 这类厂商驱动
    bool mshdcInf = false;     // %SystemRoot%\inf\mshdc.inf（标准磁盘控制器）
    bool schdcInf = false;     // %SystemRoot%\inf\Schdc.inf（SC 自带，本机通常没有）
    std::string verdict;       // 一句话结论
    std::vector<std::string> evidence;
};

StorageProbe storage();

// 工序 3：电源模式 / HAL
struct HalProbe
{
    bool dtecthalInf = false; // %SystemRoot%\inf\dtecthal.inf —— 只有 XP/2003 有
    bool acpiHal = false;     // Enum\ACPI_HAL 存在
    bool rootAcpiHal = false; // Enum\Root\ACPI_HAL 存在
    bool pciHal = false;      // Enum\PCI_HAL 存在（非 ACPI 的老机器）
    std::string halDesc;      // Root\ACPI_HAL\0000 的 DeviceDesc
    std::string verdict;
    std::vector<std::string> evidence;
};

HalProbe hal();

// 工序 6：DllCache
struct DllCacheProbe
{
    bool exists = false;
    std::string path; // %SystemRoot%\System32\dllcache
    unsigned long long fileCount = 0;
    unsigned long long bytes = 0;
    bool winSxS = false; // %SystemRoot%\WinSxS 存在（Vista 起的替代机制）
    std::string verdict;
};

DllCacheProbe dllCache();

// 工序 1/3/6/9 的统一汇报：给界面与 --sequence 用的一段文字
std::string gateReport();

} // namespace osp::stepprobe
