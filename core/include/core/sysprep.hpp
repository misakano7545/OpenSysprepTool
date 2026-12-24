#pragma once

// sysprep 编排（宪章 §8 M6）
//
// 负责：定位 sysprep.exe（64 位专有工具，必须关掉 WOW64 重定向再探）、
// 按微软文档拼出完整命令行、检查目标系统是否具备 SHA-2 驱动签名支持
// （Win7 上必须先装 KB4474419），并在真实执行前把阻塞项列清楚。
//
// `--dry-run` 只计算与打印，不启动任何进程。

#include <string>
#include <vector>

#include "core/sysinfo.hpp"

namespace osp::sysprep {

struct Options
{
    std::string image;        // 可选：离线目标根（用于 KB4474419 检查）
    std::string unattendPath; // 生成的 unattend.xml
    std::string afterAction;  // quit / reboot / shutdown
    std::string mode;         // classic / antiRogue / volume（传统 / 防流氓 / 大客户高级）
    bool generalize = true;   // /generalize
    bool oobe = true;         // /oobe（与 /audit 互斥）
    bool quiet = true;        // /quiet
    bool nt5 = false;         // XP/2003：SC 的 NT5 命令行模板（-mini / -reseal / -noreboot）
    bool createNewSid = true; // NT5：有 SID 则省 -nosidgen（SC 模板）
};

// KB4474419 = Win7 的 SHA-2 代码签名支持更新。
// 2019 年 8 月之后签名的驱动一律是 SHA-2，未打该补丁的 Win7 会拒装。
struct Sha2Check
{
    bool checked = false; // 是否真的查过（需要 --image 才查得了）
    bool targetIsWindows7 = false;
    std::string targetOsVersion; // 从 <image>\Windows\System32\ntoskrnl.exe 的 PE 头读
    std::string targetOsEvidence;
    bool packageFound = false;
    std::string evidence; // 命中的 .mum 路径，或"没找到"的说明
    bool ok = false;      // 可以安装 SHA-2 签名的驱动
    std::string note;
};

struct Report
{
    bool ok = false;
    std::string error;
    std::string program; // sysprep.exe 全路径
    bool programExists = false;
    std::string commandLine;
    std::vector<std::string> steps;
    std::vector<std::string> parameters; // 命令行里的每个参数，便于逐条核对
    Sha2Check sha2;
    std::vector<sysinfo::Check> checks; // 本机体检项（离线映像时不查）
    std::vector<std::string> warnings;
    std::vector<std::string> blockers; // 非空 = 真实执行前必须先解决
};

// %SystemRoot%\System32\Sysprep\sysprep.exe
std::string sysprepPath();

// 与微软文档一致：
//   Sysprep.exe [/oobe | /audit] [/generalize] [/reboot | /shutdown | /quit] [/quiet]
//               [/unattend:<file>]
std::string buildCommandLine(const Options& options, const std::string& program);

// 离线读 <image>\Windows\System32\ntoskrnl.exe 的 PE 头拿目标系统版本，
// 再按版本决定是否需要 KB4474419，并去 servicing\Packages 里找它的 .mum。
Sha2Check checkSha2Support(const std::string& image);

Report plan(const Options& options);

// 用给定的体检结果代替本机采集。空 vector = 照常采集本机状态。
// 存在的意义是让「critical 项真的进 blockers」这条能被单测证明，
// 而不是只能在恰好有挂起更新的机器上验证。
Report plan(const Options& options, const std::vector<sysinfo::Check>& checks);

// 按 ImageState 判定封装态：UNDEPLOYABLE 记阻塞项，待 OOBE / 审核模式记提示。
// 拆出来是为了能用构造出来的 SysprepInfo 直接验证这四条分支。
void appendSetupStateChecks(const sysinfo::SysprepInfo& info, Report& report);

std::string dryRunReport(const Report& report);
std::string toJson(const Report& report);

// --notify 的结果回调地址校验：只接受 ASCII 的 http:// 或 https:// URL，
// 拒绝空白、引号、控制符、反斜杠与非 ASCII 原始字节（需百分号编码），
// 避免调用 curl 时被拆出额外参数或被 cmd/curl 当成选项/配置注入。
bool validateNotifyUrl(const std::string& url, std::string& error);

// ---- 真实执行（工序 8） ----
//
// SC 的工序 8 是 "RunSysprep=正在系统封装"：调 sysprep.exe，然后看结果标记。
// 逆向得到的判定证据（见 docs/SC行为对照.md 工序 8）：
//   %SystemRoot%\System32\Sysprep\Sysprep_succeeded.tag   成功标记
//   %SystemRoot%\System32\Sysprep\panther\setuperr.log    失败原因
//
// 本实现只做「调起来 + 读证据 + 如实回报」，不做任何结果伪造：
// 没有 tag 就是没成功，无论退出码是不是 0。
struct RunResult
{
    bool attempted = false; // 是否真的启动了进程
    bool blocked = false;   // plan 有阻塞项，按规矩拒绝执行
    bool ok = false;        // 退出码为 0 且成功标记存在
    unsigned long exitCode = 0;
    long long elapsedMs = 0;      // sysprep 从启动到退出的耗时（SC 实测约 113 秒）
    bool staleTagRemoved = false; // 是否清掉过上一轮遗留的成功标记
    std::string commandLine;
    std::string error;      // 启动失败的原因
    std::string successTag; // 判定用的 tag 全路径
    bool successTagExists = false;
    std::string setuperrLog;               // 失败原因文件全路径
    std::vector<std::string> setuperrTail; // 最后若干行，便于直接贴进报告
    std::string setupactLog;               // 主过程日志：setuperr 常常是空的，真正的线索在这
    std::vector<std::string> setupactTail;
    std::vector<std::string> notes; // 过程说明（含"退出码 0 但无 tag"这类矛盾）
};

// 成功标记与错误日志的位置（可用 systemRoot 覆盖，便于单测）。
std::string successTagPath(const std::string& systemRoot = std::string());
std::string setupErrLogPath(const std::string& systemRoot = std::string());
std::string setupActLogPath(const std::string& systemRoot = std::string());

// 只读最后 maxLines 行；文件不存在返回空。
std::vector<std::string> readTail(const std::string& utf8Path, std::size_t maxLines);

// 执行。force=false 时若 report.blockers 非空则直接返回 blocked，不启动进程。
// 单测通过 programOverride 指到可控的假程序，从而不真的封装本机；
// systemRoot 只影响「成功标记 / 日志从哪里读」，空 = 用本机 %SystemRoot%。
RunResult
run(const Report& report,
    const Options& options,
    bool force = false,
    const std::string& programOverride = std::string(),
    const std::string& systemRoot = std::string());

// sysprep 固定以 /quit 返回；收尾（校验、写报告）结束后按 afterAction 关机/重启。
// quit / stay / 空 不动电源。失败时 error 写明 Win32 原因。
bool performAfterAction(const std::string& afterAction, std::string& error);

// ---- 工序序列（1:1 对标 SC 的 13 步） ----
//
// 顺序与命名取自 SC 自己的进度文案（厂商语言文件 [Word] 节）与它自己的日志节名，
// 证据逐条记在 docs/SC行为对照.md 第一节。这里只描述"有哪些步、按什么顺序"，
// 每步的实际动作由调用方决定——SC 的第 1/3/9 步（改 IDE/电源模式/清 HAL）
// 属高风险改写，本工具默认不执行，见 Step::gate。
struct Step
{
    int index = 0;
    std::string id;     // 稳定标识，日志与 JSON 用
    std::string title;  // 与 SC 进度文案对应
    std::string scWord; // SC 的 [Word] 键名，便于与语言文件对照
    std::string status; // done / partial / todo / forbidden
    // 非空 = 与 SC 原行为的差异说明：这一步我们怎么做等价物、为什么不能照抄。
    // 历史语义是「默认不执行的理由」；工序 1/3/9 现在有等价实现并会执行，
    // 这里仍然保留说明，免得下一个人以为我们真的去改了 IDE 模式或删了 HAL 键。
    std::string gate;
};

// 13 步，顺序固定。任何"我们不做"的步骤也必须留在表里，
// 否则无法证明 1:1 的缺口在哪里。
std::vector<Step> sequence();

std::string sequenceReport();

// 执行结果的 JSON 形式。--report 时写盘，便于在没有 shell 的 guest 里取证。
std::string runResultJson(const RunResult& result);

} // namespace osp::sysprep
