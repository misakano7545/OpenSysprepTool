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

struct Options
{
    std::string systemRoot;                       // 空 = 本机（GetSystemWindowsDirectoryW）
    std::string unattendXml;                      // 应答文件正文；空 = 只核对组件，不写
    std::string unattendName = "OsptSysprep.xml"; // 落到 sysprep 目录里的名字
    bool nt5 = false;                             // XP/2003：额外写 Sysprep.inf
    std::vector<std::string> infHalLines;         // 工序 3 给的 UpdateHAL / UpdateUPHAL 行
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

} // namespace osp::sysprep_files
