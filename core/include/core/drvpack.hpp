#pragma once

// 工序 11「正在调整系统驱动」—— 把 SC 驱动包注入**运行中的系统**（在线注入）
//
// 为什么不复用 srsinject 的执行路径：srsinject 面向离线映像，第一步就是
// RegLoadKey 挂载 <映像>\Windows\System32\config\SYSTEM。在线封装时系统正在跑，
// 目标 hive 就是 HKLM\SYSTEM 本身，既挂不上也不需要挂 —— 直接写当前注册表即可。
// 所以这里只复用它的 .reg 解析与包扫描（那份 1399 行代码已经被 12 个用例压过），
// 执行路径另写。
//
// 动作（与 驱动集说明.md 第 2 节同构）：
//   1. 复制 <包>\drivers\*.sys → <SystemRoot>\System32\drivers\
//   2. 写 HKLM\SYSTEM\ControlSet00x\Services\<name>（Type / Start / ImagePath…）
//   3. 写 HKLM\SYSTEM\ControlSet00x\Control\CriticalDeviceDatabase\<硬件ID>
//   4. 标准 INF 包（vmd/ 那类）走 pnputil 装进驱动库
//   5. 读回校验：服务键、CDD 键、.sys 文件各数一遍
//
// 写哪个 ControlSet：Drv.reg 里只声明 ControlSet001，但真实系统当前控制集可能不是 001
// （装机过程选过不同硬件配置就会多出 002/003）。所以对**现场存在的每一个** ControlSet00x
// 都写一遍，与 SC 只写 001 相比是更保守的方向：写到多出来的控制集不会坏事，漏写会。
//
// 不做的事：不删除既有驱动（那是工序 2 与 SC 的「清理多余的 SRS 驱动」，另一个开关）。

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/dism.hpp"
#include "core/srsinject.hpp"

namespace osp::drvpack {

// 目标系统架构。SC 的 srs/ 驱动包是 XP/2003 时代的 32 位驱动，往 64 位系统上
// 当 boot-start 服务注册会直接让目标机起不来（实测 0xc0000359，见文档 §11.8），
// 所以驱动按 PE 头的 Machine 字段过滤：与目标架构不符的既不复制也不注册。
enum class TargetArch
{
    Auto, // 取当前运行的系统
    X86,
    X64,
    Arm64,
};

// 工序 10 与工序 11 在 SC 里是两步（日志里分别叫 LoadsrsDrivers / Systemsettings.Driver），
// 跑的是同一套注入引擎，差别在**装哪一套**。所以这里显式分出三档，
// 免得两步各挂一次执行器时把同一批驱动装两遍。
// SC 把 SRS 拆成**两套独立数据**：厂商 SRS 与 MS SRS（`ScSRS.exe /ms` 是第二套）。
// 它俩在包里是同级目录（`srs/AMD`、`srs/MS`），所以这里也必须分成两档，
// 否则工序 10 会把 MS 混进厂商那一批里，既数不清也选不了。
enum class Set
{
    All,           // --adjust-drivers 的默认：厂商 SRS + MS SRS + 系统驱动全装
    VendorSrs,     // 工序 10 第一趟：厂商 SRS —— srs/ 里除 MS 以外的厂商目录，或 srs64/
    MsSrs,         // 工序 10 第二趟：MS SRS —— srs/MS 这一套（i386，x64 目标不装）
    SystemDrivers, // 工序 11：vmd/ 的标准 INF 包
};

const char* setId(Set set);

// SC 的 LoadsrsDrivers 按 OS 版本选包 —— 它的日志里就是
//   [Sysprep.LoadsrsDrivers] OS Win7 | / OS Win8 | / OS Win8.1 | / OS Win10 | / No Support | / not support OS>>
// 我们按 NT 版本 + 架构映射：NT5 用 srs/（XP/2003 那批 i386），NT6.1 起 x64 用 srs64/、x86 用 srs/。
struct OsTarget
{
    std::string name; // Win7 / Win8 / Win8.1 / Win10 / Win11 / XP / 2003 / 未知
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    bool nt5 = false;
};

OsTarget detectOsTarget();

const char* archId(TargetArch arch);
TargetArch detectArch();
// 读 PE 头的 Machine 字段（0x14c / 0x8664 / 0xaa64）；不是合法 PE 返回 0。
std::uint16_t peMachine(const std::string& utf8Path);

// 一条注册表写入，已经落到具体的 ControlSet 上。
struct RegistryOp
{
    std::string apiPath;     // SYSTEM\ControlSet001\Services\iaStor
    std::string displayPath; // HKLM\SYSTEM\ControlSet001\Services\iaStor
    std::string kind;        // services / cdd / other
    std::string subject;     // 服务名或硬件 ID
    std::vector<srsinject::RegValue> values;
    bool existed = false; // 计划时该键是否已经存在（覆盖 vs 新建）
};

// 一条 pnputil 命令（标准 INF 包）
struct PackageCommand
{
    std::string inf;         // 绝对路径
    std::string commandLine; // 已带引号，可直接 CreateProcess
    std::string syntax;      // add-driver（Win8+） / legacy（Win7 的 -i -a）
};

struct Plan
{
    bool ok = false;
    std::string error;

    std::string packRoot;                 // 驱动包根（OpenSysprepDriver）
    std::string srsRoot;                  // <<根>>\srs，注册表绑定式（x86）；多份时取第一份
    std::vector<std::string> srsRoots;    // 本次真正扫过的注册表绑定式目录（厂商 / MS 各一份）
    bool msIncluded = false;              // 本次是否带上了 MS SRS 那一套
    bool msUnsupported = false;           // MS 那套没有（或目标架构不装）—— 不是失败
    std::string srs64Root;                // <根>\srs64，Win7 x64 SRS 切片（DriverStore + CDD 绑定）
    std::string infRoot;                  // <根>\vmd，标准 INF 包
    std::string systemRoot;               // C:\Windows
    std::string sysDrive;                 // C:
    std::string driversDir;               // C:\Windows\System32\drivers
    std::vector<std::string> controlSets; // 现场存在的 ControlSet00x
    TargetArch arch = TargetArch::Auto;   // 目标架构（Auto 已解析成实际值）
    Set set = Set::All;                   // 本次装哪一套
    OsTarget os;                          // 目标 OS（工序 10 据此选包）
    std::string srsChoice;                // 工序 10 选中的包：srs / srs64 / 空
    bool srsUnsupported = false;          // 目标 OS/架构没有对应的包（SC 的 No Support|）
    std::size_t foreignSysFiles = 0;      // 架构不符、被跳过的 .sys
    std::size_t foreignServices = 0;      // 因驱动被跳过而没注册的服务
    // 已经存在的服务键：默认不覆盖。封装工具往正在运行的系统里改写 ACPI / isapnp /
    // pciide 这类 in-box 服务的 Start / Group / ImagePath，等于拿 XP 时代的参数
    // 覆盖现代系统，实测直接起不来（见文档 §11.8）。要补的是「本机没有的」，
    // 「本机已有的」一律不动。
    std::size_t existingServicesSkipped = 0;
    // CDD 条目指向的服务在本机既没有、本包也不提供的，一律不写：
    // 悬空的硬件 ID → 服务映射会把目标机的设备绑到不存在的服务上。
    std::size_t danglingCddDropped = 0;

    std::vector<srsinject::CopyOp> copies;
    std::vector<RegistryOp> regOps;
    std::vector<PackageCommand> packages;
    std::vector<std::string> warnings;

    std::size_t packageCount = 0; // 注册表绑定式包个数（厂商目录）
    std::size_t sysFileCount = 0;
    std::size_t serviceCount = 0; // 唯一服务名
    std::size_t serviceKeys = 0;  // 写下去的服务键条数（含多控制集重复）
    std::size_t cddCount = 0;     // 唯一 CDD 硬件 ID
    std::size_t cddKeys = 0;
    std::size_t infPackageCount = 0;
    // srs64（Win7 x64 SRS）：整棵 System32 树按原布局铺到目标，注册表只导 CDD。
    bool useSrs64 = false;          // 目标 x64 且包里有 srs64/ 时走这条
    std::size_t srs64FileCount = 0; // 要铺的文件数
    std::size_t srs64Bytes = 0;
    std::size_t srs64InfCount = 0;     // 交给 pnputil 的 INF 包个数
    std::size_t srs64CddKeys = 0;      // 写下去的 CDD 键条数
    std::size_t srs64CddSkipped = 0;   // 目标已有、不覆盖
    std::size_t srs64ClassSkipped = 0; // Class LowerFilters：默认不动
    std::size_t existingKeys = 0;      // 计划时已经存在的键（会被覆盖）
};

// 枚举现场存在的 HKLM\SYSTEM\ControlSet00x（001..010），升序。
std::vector<std::string> liveControlSets();

// 只计算。systemRoot 为空时取 GetSystemWindowsDirectoryW()；
// controlSets 为空时用 liveControlSets() 枚举（单测可显式传入，避免依赖机器状态）。
Plan plan(
    const std::string& packRoot,
    const std::string& systemRoot = std::string(),
    const std::vector<std::string>& controlSets = {},
    TargetArch arch = TargetArch::Auto,
    Set set = Set::All
);

std::string toJson(const Plan& plan);
std::string dryRunReport(const Plan& plan);

struct Result
{
    bool ok = false;
    std::string error;
    std::size_t copied = 0;    // 新写入的 .sys
    std::size_t unchanged = 0; // 内容一致、跳过的 .sys
    std::size_t servicesWritten = 0;
    std::size_t cddWritten = 0;
    std::size_t packagesAdded = 0;  // pnputil 成功条数
    std::size_t packagesFailed = 0; // pnputil 失败条数（记警告，不判整步失败）
    std::vector<std::string> log;
    std::vector<std::string> warnings;
    std::string verifySummary; // 读回校验的一句话结论
};

// 真执行。需要管理员权限（写 HKLM\SYSTEM 与 System32\drivers）。
// .sys 覆写与注册表写入失败都是硬错误；pnputil 装不上（目标机没这种设备）只记警告。
Result apply(const Plan& plan);

} // namespace osp::drvpack
