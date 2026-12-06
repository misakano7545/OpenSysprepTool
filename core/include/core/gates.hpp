#pragma once

// 工序 1 / 3 / 6 / 9 的等价实现层
//
// stepprobe 只回答「SC 那四步在这台机器上还成不成立」，回答不了
// 「那它们的**目的**在我们的工具里怎么落地」。SC 这四步全是 XP/2003 时代的动作：
// 切 IDE 控制器到标准模式、把 HAL 换成 Standard PC、清空 dllcache、
// 删 Enum\{ACPI_HAL,PCI_HAL} 四组键。在 Vista+ 上原样执行不是无效就是伤系统。
//
// 本模块把四步的意图翻成 NT6 能做的事：
//
//   1 改 IDE 控制器 → 「映像换台机器还能起来」：给临界设备库补标准存储控制器的兜底条目
//   3 改电源模式   → 「目标机重新识别 HAL 且 ACPI 一定在引导期加载」：ACPI 的 CDD 兜底
//   6 清 DllCache  → 目录真存在（XP/2003）才清；不存在就报组件存储的账，不动它
//   9 清 HAL      → 不删任何键；改成封装完成之后核对 HAL 与设备树是否完好
//
// 三条硬规矩，都是踩出来的：
//   - 只增不覆盖。CDD 条目已存在但服务不同，一律不动 —— 覆盖会把当前这台机器
//     变成 0x7B 蓝屏（引导期加载的驱动换成了没装的那个）。
//   - 写一个、读回一个。读不回来就当没写成，报失败。
//   - 不删注册表键。工序 9 只核对；删除路径在本模块里根本不存在。

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/drvinv.hpp"

namespace osp::gates {

struct Result
{
    bool ok = true;
    bool changed = false;
    std::string verdict;          // 一句话结论，直接进阶段说明
    std::vector<std::string> log; // 逐条动作与读回
    std::vector<std::string> warnings;
};

// ---------------------------------------------------------------- 工序 1

// 临界设备库（CriticalDeviceDatabase）里的一条。
// SC 靠 Schdc.inf/mshdc.inf 把控制器切到标准模式；现代做法是让标准控制器
// 在引导期就能被识别 —— 那正是 CDD 的用途。
struct CddEntry
{
    std::string id;        // 子键名，如 pci#cc_0106
    std::string service;   // 引导期要加载的服务
    std::string className; // HDC / SCSIAdapter / System
    std::string classGuid;
};

// 要补的兜底条目：AHCI 与 NVMe 各一条。
// 只补这两条的理由：它们是 Vista+ 唯一的两个「微软标准」存储控制器，
// 也是映像从厂商 RAID 机器搬到普通机器时唯一会缺的两条。
std::vector<CddEntry> standardStorageEntries();

// 纯函数：算「该新建哪些、哪些已经对、哪些有冲突不许动」。
// existing(id) 返回该条目当前的 Service，空串 = 条目不存在。
// 传函数而不是直接读注册表，是为了让单测能把三种情形都摆出来。
struct CddPlan
{
    std::vector<CddEntry> add;
    std::vector<std::string> alreadyOk;
    std::vector<std::string> conflicts;
};

CddPlan
planCdd(const std::vector<CddEntry>& wanted, const std::function<std::string(const std::string&)>& existing);

// 读注册表版的 existing()：返回 <CDD>\<id> 的 Service，不存在返回空串。
std::string existingService(const std::string& cddId);

// 临界设备库的读写接口。抽成两个函数而不是直接调注册表，是为了让单测
// 能用一张内存表把「不存在 / 已对 / 服务不同」三种情形摆出来 ——
// 否则每次跑测试都要提权往 HKLM 写东西，CI 上根本跑不了。
struct CddStore
{
    std::function<std::string(const std::string& id)> existing;
    std::function<bool(const CddEntry& entry, std::string& error)> write;
};

// 真注册表（HKLM\SYSTEM\CurrentControlSet\Control\CriticalDeviceDatabase，64 位视图）
CddStore systemCddStore();
// 内存表：写进 values，不碰注册表。单测用。
CddStore memoryCddStore(std::map<std::string, std::string>* values);

// 只补缺失 + 每个写入读回。工序 1/3 共用这一条。
Result applyCdd(const CddStore& store, const std::vector<CddEntry>& wanted, const std::string& what);

// 工序 1 的正体：现场取证 → 算计划 → 只补缺失 → 每个写入读回。
Result applyStorageStandard(const std::string& systemRoot, const CddStore& store = systemCddStore());

// ---------------------------------------------------------------- 工序 3

// ACPI 的引导期兜底。NT6 的 HAL 由 ACPI 驱动提供，没有 Standard PC 可切；
// 能等价的是「ACPI 一定能在引导期被认出来」。缺条目就补，已有就不动。
std::vector<CddEntry> acpiEntries();
Result applyAcpiStandard(const std::string& systemRoot, const CddStore& store = systemCddStore());

// NT5（XP/2003）才有意义的部分：Sysprep.inf 里让目标机重新识别 HAL 的两行。
// NT6 上 SC 的 dtecthal.inf 那套已经不存在，所以这个函数只给工序 5 的 NT5 分支用。
std::vector<std::string> sysprepInfHalLines();

// ---------------------------------------------------------------- 工序 6

struct DllCacheOutcome : Result
{
    std::string path;
    unsigned long long removedFiles = 0;
    unsigned long long removedBytes = 0;
    unsigned long long keptFiles = 0; // 占用中删不掉的
    bool existed = false;
};

// 工序 6 的正体。allowDestroy=false 时只取数、不动文件（默认）。
// 目录不存在时给出 WinSxS 组件存储的账：清 dllcache 的目的在现代系统上
// 由组件存储承担，动它反而会让 Windows Update 之后重装。
DllCacheOutcome clearDllCache(const std::string& systemRoot, bool allowDestroy);

// ---------------------------------------------------------------- 工序 9

struct HalAudit : Result
{
    bool acpiHalKey = false; // Enum\ACPI_HAL 存在
    bool rootAcpiHalKey = false;
    std::string halImagePath; // Services\hal 的 ImagePath
    std::string halDesc;      // Root\ACPI_HAL\0000 的 DeviceDesc
    int problemDevices = 0;   // 设备树里带问题码的设备数
    std::vector<std::string> problemSample;
};

// 工序 9 的正体：封装之后核对，不删任何键。
// 判成败的依据是「HAL 仍在、设备树没被打花」—— 而不是「键删掉没有」。
HalAudit auditHal(const std::string& systemRoot);

// 纯函数：从设备表里数出带问题码的设备，单测用（不依赖跑测试那台机器）。
int countProblemDevices(const std::vector<drvinv::Device>& devices, std::vector<std::string>* sample);

} // namespace osp::gates
