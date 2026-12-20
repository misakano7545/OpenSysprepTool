#pragma once

// 工序 5「正在写入封装文件」的等价实现
//
// SC 这一步（`[Sysprep.Decodesysprep]`，`TSyspreping`）干的是：把它内嵌的一份
// sysprep 组件解出来写进 `%SystemRoot%\System32\sysprep`，顺手把应答文件也放到
// 目标机能继续用的位置；失败时打 `Error:File extraction failed!`。
// 它必须这么做，是因为 XP/2003 默认不带 sysprep —— 那份 exe 得由工具提供。
//
// 我们不内嵌、也不分发任何微软文件（宪章 §2 的分发边界），所以等价物是：
//   - 核对 `System32\sysprep` 里的组件是否就位（NT6 由系统自带；NT5 需要用户自备，
//     缺了就在这一步说清楚，不要让工序 8 到调 exe 那一步才炸）
//   - 把应答文件**随映像落一份**到 `System32\sysprep\OsptSysprep.xml`：
//     目标机重封或排查时可以拿同一份，不用去翻 `Panther` 目录
//   - NT5 分支补写 `Sysprep.inf`（HAL 重识别那两行来自工序 3）
//
// 每个落盘文件都读回核对大小 —— 「写过了」和「写成功了」是两件事。

#include <string>
#include <vector>

namespace osp::sysprep_files {

// 服务器授权模式（SC 的 Gb_Sysprep_Ser：Rb_EveryOne / Rb_EverySer + Se_Serconut）。
//
// 它不是 unattend.xml 里的组件，而是 **Sysprep.inf 的 [LicenseFilePrintData] 节**：
//   AutoMode=PerServer + AutoUsers=<同时连接数>   （每服务器）
//   AutoMode=PerSeat                            （每设备或每用户）
// 依据是 Scpt 的 Sysprep.inf 生成函数（0x8ae806）：先判 OS 名里有没有 "2003" 或
// "Server"，命中才写这一节；EverySer 配置值等于 "1" 走 PerServer，否则 PerSeat。
// 客户端系统（XP/7/10）没有「每服务器授权」这回事，SC 也不写 —— 我们同样不写，
// 但在日志里说清楚，而不是让用户以为它生效了。
struct LicenseInfo
{
    bool applicable = false; // 目标是不是服务器系统（2003 / Server 系列）
    bool perServer = true;   // true = 每服务器（AutoMode=PerServer）
    int maxConnections = 5;  // AutoUsers，只在 perServer 时有意义
};

// SC 的判据：ProductName 里含 "2003" 或 "Server"。抽出来是为了能单测。
bool isServerProductName(const std::string& productName);

// SC 的 Sysprep.inf 模板（scpt/modules/sysprep_nt5.py + 0x8ae148 字符串表）里，
// 除了 HAL 两行与服务器授权，还认这些用户数据/网络/自动登录字段。全空时按 SC 默认值输出。
struct InfInfo
{
    std::string fullName;
    std::string orgName;
    std::string productKey;
    std::string computerName = "*";
    std::string workgroup = "WORKGROUP";
    std::string domain;
    std::string domainUser;
    std::string domainPassword;
    bool autoLogon = false;
    std::string adminPassword;
    int autoLogonCount = 1;
    std::string timeZone;
    int languageGroup = 10; // SC 模板默认 10（简体中文）
};

struct Options
{
    std::string systemRoot;                       // 空 = 本机（GetSystemWindowsDirectoryW）
    std::string unattendXml;                      // 应答文件正文；空 = 只核对组件，不写
    std::string unattendName = "OsptSysprep.xml"; // 落到 sysprep 目录里的名字
    bool nt5 = false;                             // XP/2003：额外写 Sysprep.inf
    std::vector<std::string> infHalLines;         // 工序 3 给的 UpdateHAL / UpdateUPHAL 行
    // NT5 分支的 [LicenseFilePrintData]。applicable=false 时不写这一节。
    LicenseInfo license;
    InfInfo inf; // NT5 分支的用户数据/自动登录/网络
};

struct Result
{
    bool ok = true;
    std::string dir;                   // <root>\System32\sysprep
    std::vector<std::string> present;  // 目录里已就位的组件
    std::vector<std::string> missing;  // 必需但缺的组件
    std::vector<std::string> optional; // 缺了不影响，但值得知道
    std::vector<std::string> written;  // 本次写成功的文件
    std::vector<std::string> log;      // 逐条动作与读回
    std::string verdict;
};

// 组件清单：NT6 只要 sysprep.exe；NT5 还要 setupcl.exe 与 factory.exe。
// 宿主机上是哪个版本就用哪一套，避免在 Win10 上误报 setupcl 缺失。
std::vector<std::string> requiredComponents(bool nt5);
std::vector<std::string> optionalComponents(bool nt5);

Result stage(const Options& options);

// NT5 的 Sysprep.inf 正文。单独抽出来是为了让单测能逐节核对，
// 不必真的在测试机上跑一遍 sysprep。
std::string buildSysprepInf(const std::vector<std::string>& halLines);

// 同上，另带服务器授权模式。两套签名并存：老调用方（单测里核对基础节）不用改。
std::string buildSysprepInf(const std::vector<std::string>& halLines, const LicenseInfo& license);

// 完整版：再带 [UserData] / [RegionalSettings] / [Networking] / [Identification] 与自动登录。
std::string
buildSysprepInf(const std::vector<std::string>& halLines, const LicenseInfo& license, const InfInfo& info);

} // namespace osp::sysprep_files
