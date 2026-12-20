#pragma once

// 补丁安装（SC 的「补丁安装」页 / Pm_hotfix）
//
// 依据（D:\dev\scpt 12 月重构源码 + SC 字符串，只读参考、独立实现）：
//   - 扫描目录顶层的 *.msu / *.cab / *.exe（scpt/modules/hotfix.py）
//   - 在线安装：dism /online /add-package /packagepath:"<包>"
//     离线映像：dism /image:"<挂载点>" /add-package /packagepath:"<包>"
//   - 字符串 `[HotFix.Install] /image:"`、`/online /add-package /packagepath:"`、
//     重启片段 `shutdown /r /t 0` 与 `pecmd.exe shut r`
//   - 列表列：路径 / 日期 / 大小 / 状态（Items_HotfixPath/Date/Size/state）
//
// 边界：只调 dism.exe（CreateProcess），不链接 DismApi；NT5 没有 DISM，明确报不支持。

#include <cstdint>
#include <string>
#include <vector>

namespace osp::hotfix {

struct Package
{
    std::string path; // 完整路径（UTF-8）
    std::string name; // 文件名
    std::uint64_t size = 0;
    std::string extension; // 小写，含点
};

// 支持的扩展名：.msu / .cab / .exe
const std::vector<std::string>& supportedExtensions();

bool isSupportedPackage(const std::string& fileName);

// 扫描目录顶层（不递归），按文件名排序。目录不存在时 ok=false 并填 error。
struct ScanResult
{
    bool ok = false;
    std::string error;
    std::vector<Package> packages;
};

ScanResult scanDirectory(const std::string& utf8Dir);

// 生成一条 dism 命令行（已带引号，可直接交给 CreateProcess）。
// imageRoot 为空 = 在线（/online）；否则为离线映像（/image:"<root>"）。
std::string addPackageCommandLine(
    const std::string& dismProgram, const std::string& imageRoot, const std::string& packagePath
);

// 安装完成后的重启命令（SC 的两个片段之一，默认用 Windows 自带的 shutdown）。
std::vector<std::string> restartCommandLines(const std::string& dismProgramUnused = {});

struct Plan
{
    bool ok = false;
    std::string error;
    std::string directory;
    std::string imageRoot;
    bool online = true;
    std::string dismProgram;
    std::vector<Package> packages;
    std::vector<std::string> commands; // 与 packages 一一对应
    std::vector<std::string> warnings;
};

Plan build(const std::string& utf8Dir, const std::string& imageRoot);

std::string dryRunReport(const Plan& plan);

struct RunResult
{
    bool ok = false;
    int installed = 0;
    int failed = 0;
    bool rebootRequired = false;
    std::vector<std::string> log;
};

// 真跑：逐条 dism /add-package。退出码 0 / 3010 / 1641 视为成功（后两者记需要重启）。
RunResult install(const Plan& plan);

} // namespace osp::hotfix
