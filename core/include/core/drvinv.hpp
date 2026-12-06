#pragma once

// 工序 2「正在卸载驱动」的取证层：按 HWID 枚举本机设备，再把设备归到驱动包上。
//
// 为什么要有这一层：prepare 原来只扫 %SystemRoot%\INF\oem*.inf —— 那是「本机装了哪些
// 第三方驱动包」，回答不了「这些包有没有设备在用它」。而 SC 的第 2 步日志给的正是设备侧
// 的线索：
//   [Sysprep.RemoveDriver] Begin---------------- / End------------------
//   [Sysprep.RemoveDriver] Read Hwid Fail!
//   [Sysprep.RemoveDriver.ID]      ← 每条 ID 打一行
//   [Sysprep.RemoveDriver.Count]   ← 一共多少条
//   [Sysprep.Enum] Delolddrives Fail,Error Code:
// 所以它按硬件 ID 枚举设备、再删对应的旧驱动。本模块补的就是「设备 → 包」这半张表。
//
// 只读：不做任何删除，也不改注册表。删除动作仍由 prepare 产出的 pnputil 命令执行。

#include <string>
#include <vector>

namespace osp::drvinv {

struct Device
{
    std::string instanceId;               // PCI\VEN_8086&DEV_A102&SUBSYS_...
    std::vector<std::string> hardwareIds; // SPDRP_HARDWAREID，可能多条
    std::string className;                // Display / Net / SCSIAdapter …
    std::string classGuid;                // {4d36e97b-...}
    std::string driverDesc;               // 设备友好名
    std::string infPath;                  // oem12.inf；空 = 由 in-box 驱动服务，没有第三方包
    // CM_PROB_* 问题码，0 = 正常。工序 2 删完驱动包后靠它核对
    // 「有没有把设备弄成带感叹号的」—— 只数包少了多少个是不够的。
    int problem = 0;
};

struct DriverPackage
{
    std::string publishedName; // oem12.inf
    std::string className;     // 取包内第一条设备的类名
    std::string driverDesc;
    std::vector<std::string> hardwareIds; // 这个包在用的全部硬件 ID（去重）
    std::size_t deviceCount = 0;
    // 包里注册的任一服务是 boot-start（Start=0）。这类包删掉可能让目标机起不来，
    // 计划端一律跳过。无法判定时按 false 处理并在告警里写明。
    bool bootStart = false;
    std::string services; // 逗号分隔，供报告核对
};

// 本机 DriverStore 里的第三方驱动包（%SystemRoot%\INF\oem*.inf）。
// 与 Device 是两件事：包可以装着但没有设备在用（比如刚 pnputil /add-driver 装进去、
// 或者设备已经拔了）。删不删要看包，设备数只是证据。
struct InfPackage
{
    std::string publishedName;            // oem12.inf
    std::string provider;                 // [Version] Provider，已展开 %Strings%
    std::string className;                // [Version] Class
    std::string version;                  // [Version] DriverVer
    std::size_t deviceCount = 0;          // 合并自 Inventory，0 = 当下没有设备在用
    std::vector<std::string> hardwareIds; // 合并自 Inventory
    bool bootStart = false;
};

// 扫 %SystemRoot%\INF\oem*.inf。不含任何筛选，筛选交给调用方（便于报告里说明跳过了谁）。
std::vector<InfPackage> scanInfPackages();

struct Inventory
{
    bool ok = false;
    std::string error;
    std::vector<Device> devices;
    std::vector<DriverPackage> packages;
    std::size_t presentDevices = 0;
};
// 把设备侧证据并进包表：同名（大小写不敏感）就在一起，设备数/HWID/boot-start 全部填上。
// 包装着但没有设备在用时，deviceCount 保持 0 —— 那是事实，不是缺失。
std::vector<InfPackage> mergeWithInventory(std::vector<InfPackage> packages, const Inventory& inventory);

// 现场枚举（SetupAPI，DIGCF_PRESENT | DIGCF_ALLCLASSES）。
Inventory inventory();

// 某个 oemNN.inf 里声明的服务是不是 boot-start（Start=0）。
// 不走 inventory 也能问 —— 「装了但当下没有设备在用」的包不在 inventory 里，
// 可它照样可能被别的设备在目标机上装载，删之前要按同样的规则判一次。
// 读不到 INF 或服务不存在时返回 false，并通过 known 表示「有没有判成」。
bool bootStartOfInf(const std::string& infName, bool& known);

// 纯函数：把已经拿到的设备表归成包表。单测用它，避免断言依赖跑测试那台机器的硬件。
Inventory groupOnly(const std::vector<Device>& devices);

std::string toJson(const Inventory& inventory);
// 一行一条：包名 / 类 / 设备数 / boot-start / 前三条 HWID。
std::string textReport(const Inventory& inventory);

} // namespace osp::drvinv
