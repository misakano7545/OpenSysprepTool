#pragma once

#include <cstdint>
#include <string>
#include <vector>

// M2 系统体检：只依赖 Win32 API 与注册表（杀软状态经 WMI COM 的 root\SecurityCenter2）。
// 所有采集函数都不抛异常；失败项写进 warnings 并保持字段为默认值。

namespace osp::sysinfo {

// ---------------------------------------------------------------- 系统版本
struct OsInfo
{
    std::string productName;    // 注册表 ProductName，注意 Win11 上仍可能显示 "Windows 10"
    std::string editionId;      // 如 Professional
    std::string displayVersion; // 如 24H2
    std::string buildLab;       // BuildLabEx
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t build = 0;
    std::uint32_t revision = 0; // UBR
    std::string version;        // "10.0.26100.6899"
    std::string architecture;   // x64 / x86 / arm64 / unknown
    bool is64BitOs = false;
    bool isServer = false;
};

// ---------------------------------------------------------------- sysprep
struct SysprepInfo
{
    bool available = false;                // sysprep.exe 存在且可读
    std::string exePath;                   // 绝对路径
    std::string imageState;                // HKLM\...\Setup\State\ImageState，如 IMAGE_STATE_COMPLETE
    bool sysprepPending = false;           // 已 generalize 且等待进 OOBE（不可逆风险）
    bool oobeInProgress = false;           // HKLM\SYSTEM\Setup\OOBEInProgress
    std::uint32_t cleanupState = 0;        // HKLM\SYSTEM\Setup\Status\SysprepStatus（可能不存在）
    std::uint32_t generalizationState = 0; // 注意：7 是装完系统的默认值，不能单独作为判据
    bool auditMode = false;                // 审核模式（OEM 预装态）：ImageState 落在 *_RESEAL_TO_AUDIT
    std::string phase;                     // complete / auditMode / pendingOobe / unknown
    std::string note;
};

// 镜像所处阶段。ImageState 是唯一权威信号，OOBEInProgress 只能作旁证：
// 审核模式下 OOBEInProgress 同样为 1，若拿它单独判定会把 OEM 预装态误报成"待部署"。
enum class SetupPhase
{
    Unknown,     // 读不到 ImageState
    Complete,    // IMAGE_STATE_COMPLETE：正常系统
    AuditMode,   // *_RESEAL_TO_AUDIT：审核模式，Ctrl+Shift+F3 进入，封装的标准起点
    PendingOobe, // *_RESEAL_TO_OOBE：generalize 已执行，等待重启进 OOBE
    Undeployable // IMAGE_STATE_UNDEPLOYABLE：镜像不可部署
};

SetupPhase classifyImageState(const std::string& imageState, bool oobeInProgress);
const char* setupPhaseId(SetupPhase phase);
std::string setupPhaseText(SetupPhase phase);

// ---------------------------------------------------------------- 分区
struct PartitionInfo
{
    std::string drive;       // "C:"
    std::string volumeLabel; // 卷标，可能为空
    std::string fileSystem;  // NTFS / FAT32 ...
    std::string driveType;   // fixed / removable / cdrom / network / ramdisk / unknown
    std::uint64_t totalBytes = 0;
    std::uint64_t freeBytes = 0;
    std::uint64_t usedBytes = 0;
    double usedPercent = 0.0;
    bool systemDrive = false;
};

// ---------------------------------------------------------------- 必备文件
struct RequiredFile
{
    std::string path;
    bool exists = false;
    std::uint64_t sizeBytes = 0;
};

// ---------------------------------------------------------------- 克隆版检测
struct CloneIndicator
{
    std::string name;
    bool detected = false;
    std::string detail;
};

// ---------------------------------------------------------------- 杀软
struct AntivirusProduct
{
    std::string displayName;
    std::uint32_t productState = 0;
    bool enabled = false;
    bool upToDate = false;
};

struct AntivirusInfo
{
    bool queried = false; // WMI 查询是否成功执行
    std::string error;    // queried=false 时的原因
    std::vector<AntivirusProduct> products;
    bool anyEnabled = false;
};

// ---------------------------------------------------------------- 启动项
struct StartupItem
{
    std::string scope; // 注册表键路径或 "StartupFolder:<dir>"
    std::string name;
    std::string command;
    // 任务管理器「启动」页里的开/关状态（来自 Explorer\StartupApproved）。
    // 关掉只是「开机不自动跑」，条目还留在 Run 键里 —— 所以必须分开数：
    // 把已禁用的算进启动项，会让人以为开机背着几十个程序。
    bool enabled = true;
};

// 任务管理器那条 StartupApproved 记录的开关状态。
// REG_BINARY 的第一个字节就是它：0x02 / 0x06 = 启用，0x03 = 禁用。
// 其余取值（更老的系统、损坏的记录）按「启用」处理 —— 宁可多数一个，也不要
// 把真在自动运行的东西报成已禁用。
bool startupApprovedEnabled(const std::vector<std::uint8_t>& blob);

// ---------------------------------------------------------------- 体检项

// 一项体检结论。severity 决定它会不会阻断封装：
//   critical —— 阻断（sysprep 会失败或让数据不可恢复）
//   warning  —— 提示（会随镜像带走，但能继续）
//   info     —— 只是记录（例如待重命名文件，实测在大量健康机器上存在）
struct Check
{
    std::string id;
    std::string severity; // critical / warning / info
    std::string title;
    std::string message;    // 检测到问题时的一句话
    std::string resolution; // 怎么处理
    std::string evidence;   // 命中的路径 / 注册表值 / 原始输出
    bool detected = false;  // 是否命中问题
    // 一键修复（SC 的 Btn_OsRepair）：这一项能否由「立即处理」自动修掉。
    // 能修的填建议动作（tweaks::Tweak::id，或内建修复 id），不能修的留空 ——
    // 空值表示只能人工处理，界面与 --checkup 都要如实区分，不能假装都能修。
    std::string autoFix;
    bool evaluated = true; // false = 本次没查（例如需要管理员）
};

// ---------------------------------------------------------------- 汇总
struct CheckupReport
{
    std::string generatedAtUtc; // "2026-10-24T13:20:00Z"
    std::string hostName;
    OsInfo os;
    SysprepInfo sysprep;
    std::vector<PartitionInfo> partitions;
    std::vector<RequiredFile> requiredFiles;
    std::vector<CloneIndicator> cloneIndicators;
    bool isLikelyClone = false;
    AntivirusInfo antivirus;
    std::vector<StartupItem> startupItems;
    std::vector<Check> checks;
    std::vector<std::string> warnings;
};

// 系统设置体检：休眠占用、Dllcache 占用（对齐 SC 的 [Scandata] Ossetinspect）
void checkHibernateSpace(std::vector<Check>& checks);
void checkDllCacheSpace(std::vector<Check>& checks);

// 开机启动项体检里 SC 另有「服务名」与「计划任务」两栏，补进 startupItems。
// 返回扫描本身是否读得到：System32\Tasks 的 ACL 只给 SYSTEM，非提权读不到，
// 这种情况必须报「无法判定」，不能当成「没有计划任务」。
struct StartupScan
{
    bool accessible = false;
    std::size_t count = 0;
    std::string error;
};
StartupScan fillStartupServices(std::vector<StartupItem>& out);
StartupScan fillStartupTasks(std::vector<StartupItem>& out);

// 启动项_文件（SC 的 Osstartrun_Path）：注册表里那四个 Run 类自启动键（两个 hive、
// 32/64 两个视图）加上两个启动文件夹（当前用户 / 所有用户）。
//
// 不复用 fillStartupItems 的老实现：那个只读了 HKCU 的启动文件夹，漏了
// SC 明确读过的「所有用户启动文件夹」（HKLM Shell Folders\Common Startup），
// 也漏了 Policies\Explorer\Run(Once) 这四个策略键。
struct StartupFileScan
{
    bool accessible = false; // 有没有读不动的落点（权限）
    std::size_t registryCount = 0;
    std::size_t folderCount = 0;
    std::size_t disabledCount = 0;      // 被任务管理器禁用、开机不会跑的
    std::vector<std::string> locations; // 真正读过的落点，进 evidence
    // 落点不存在 / 当前身份没有自己的 Shell Folders 这类「不是故障」的情况。
    // 与 error 分开：error 让整个体检项变成「无法判定」，note 只写进依据。
    std::vector<std::string> notes;
    std::string error; // 读不到的落点及原因（权限之类，会让这一项报无法判定）
};
StartupFileScan fillStartupFiles(std::vector<StartupItem>& out);

// 把三份扫描结果落成体检项（读不到就如实报未检查）
void checkStartupCoverage(
    std::vector<Check>& checks,
    const StartupFileScan& files,
    const StartupScan& services,
    const StartupScan& tasks
);

// 系统插件体检：BHO / BE / ActiveX
void checkBrowserPlugins(std::vector<Check>& checks);

// 逐条比对 SC 优化表（见 core/tweaks），命中的项带 autoFix = 优化项 id。
// 单独暴露出来是为了让「一键修复」能只跑这一遍而不必跑完整采集。
void checkTweaks(std::vector<Check>& checks);

// 采集全量体检报告。永不抛异常；单项失败写入 warnings。
CheckupReport collect();

// severity == critical 且 detected 的项。--sysprep 直接拿它当 blockers，
// 不再各写一套判断。
std::vector<const Check*> blockingChecks(const CheckupReport& report);

// 本机时区的 Windows 键名，如 "China Standard Time"。
//
// 读 HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation\TimeZoneKeyName。
// 读不到返回空串（调用方据此不写 <TimeZone>，而不是瞎猜一个）。
// 用途：生成应答文件时决定目标机时区 —— SC 写死 "China Standard Time"，
// 我们跟随本机，详见 docs/SC行为对照.md §十。
std::string localTimeZoneId();

// 封装态这一条体检项（id "setup-state"）。
//
// 单独导出是为了能单测：出错的那种情形（镜像 UNDEPLOYABLE）在测试机上造不出来，
// 只能拿构造出来的 SysprepInfo 走一遍。
//
// 分档必须与 core/sysprep 的 appendSetupStateChecks 一致，否则
// 「--prepare 拦下了、体检却说没事」—— verify_prepare.py 有专门一条闸盯这个。
Check setupStateCheck(const SysprepInfo& info);

// 序列化为 JSON 文本（2 空格缩进）。
std::string toJson(const CheckupReport& report);

// 人类可读摘要，供 --checkup 不带 --json 时打印。
std::string toSummaryText(const CheckupReport& report);

} // namespace osp::sysinfo
