// --stage-check：工序 1 / 3 / 5 / 6 / 9 等价实现的独立入口
//
// 为什么单独开一个入口：这五步原来只有「跳过 + 一句理由」，现在各自有真动作
// （补 CDD 兜底条目、清 dllcache、把应答文件随映像落地、封装后核对 HAL）。
// 要证明它们真的做了事，就得能在**不执行 sysprep**的前提下单独跑一遍 ——
// 否则每次取证都要把母盘封掉、重启、回滚，代价太大。
//
// 默认只读：只打印每步会做什么、本机现状如何。
// --execute 才真的写（工序 1/3 要管理员，工序 6 还要 --allow-risky-steps 才会清文件）。

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include <windows.h>

#include "core/gates.hpp"
#include "core/sysprep_files.hpp"
#include "core/win7.hpp"

namespace osp::host {
namespace {

void printLines(const std::vector<std::string>& lines)
{
    for (const std::string& line : lines)
    {
        std::printf("  %s\n", line.c_str());
    }
}

} // namespace

int runStageCheck(int argc, char** argv)
{
    bool execute = false;
    bool allowRisky = false;
    std::string unattendFile;
    // 服务器授权模式（与主界面 Gb_Sysprep_Ser 同义）：默认每服务器、5 个连接，
    // 与 SC 的图纸默认值一致。这里给两个开关是为了能在客机上分别验两条分支。
    bool licensePerServer = true;
    int licenseMaxConnections = 5;
    // 目标映像根（<映像>\Windows）。空 = 本机。工序 1/3/5/6/9 都按它决定写哪儿：
    // 以前全部写死本机，指向离线映像时实际什么都没落到映像里，却报告成功。
    std::string root;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--stage-check")
        {
            continue;
        }
        if (arg == "--execute")
        {
            execute = true;
            continue;
        }
        if (arg == "--allow-risky-steps")
        {
            allowRisky = true;
            continue;
        }
        if (arg == "--root")
        {
            if (i + 1 >= argc)
            {
                std::printf("--root 需要一个目录（映像里的 Windows 目录）\n");
                return 2;
            }
            root = argv[++i];
            continue;
        }
        if (arg == "--license-per-seat")
        {
            licensePerServer = false;
            continue;
        }
        if (arg == "--license-count")
        {
            if (i + 1 >= argc)
            {
                std::printf("--license-count 需要一个数字\n");
                return 2;
            }
            licenseMaxConnections = std::atoi(argv[++i]);
            if (licenseMaxConnections < 1)
            {
                std::printf("--license-count 至少为 1\n");
                return 2;
            }
            continue;
        }
        if (arg == "--unattend")
        {
            if (i + 1 >= argc)
            {
                std::printf("--unattend 需要文件路径\n");
                return 2;
            }
            unattendFile = argv[++i];
            continue;
        }
        std::printf("unknown option: %s\n", arg.c_str());
        return 2;
    }

    std::printf("工序 1/3/5/6/9 的等价实现（%s）\n\n", execute ? "--execute" : "只读预览");

    bool ok = true;
    int index = 0;

    // ---- 工序 1：存储控制器标准化
    std::printf("[%d] 工序 1 改 IDE 控制器 → 标准存储控制器兜底\n", ++index);
    if (execute)
    {
        // 写本机还是写离线映像由 root 决定（--root 指向映像时写那份 SYSTEM hive）
        const osp::gates::Result result = osp::gates::applyStorageStandard(root);
        std::printf("  %s\n", result.verdict.c_str());
        printLines(result.log);
        for (const std::string& warning : result.warnings)
        {
            std::printf("  警告：%s\n", warning.c_str());
        }
        ok = ok && result.ok;
    }
    else
    {
        const auto entries = osp::gates::standardStorageEntries(root);
        const osp::gates::StorageDrivers drivers = osp::gates::detectStorageDrivers(root);
        const osp::gates::StorageTarget target = osp::gates::storageTargetFor(root);
        // 「写哪儿」必须打出来：以前同一句「需新建 2 条」既可能是写本机也可能是写离线映像，
        // 而代码其实永远写本机 —— 用户没法从输出里看出这一点。
        std::printf("  目标：%s\n", target.describe.c_str());
        if (!drivers.driversDirPresent)
        {
            std::printf("  目标目录里没有 System32\\drivers：无法判断该补哪几条\n");
        }
        else
        {
            std::printf(
                "  目标映像的标准存储驱动：IDE=%s AHCI=%s NVMe=%s\n",
                drivers.ide.empty() ? "-" : drivers.ide.c_str(),
                drivers.ahci.empty() ? "-" : drivers.ahci.c_str(),
                drivers.nvme.empty() ? "-" : drivers.nvme.c_str()
            );
        }
        const osp::gates::CddPlan plan = osp::gates::planCdd(entries, osp::gates::existingService);
        std::printf(
            "  需新建 %zu 条 / 已就位 %zu 条 / 冲突 %zu 条\n",
            plan.add.size(),
            plan.alreadyOk.size(),
            plan.conflicts.size()
        );
        for (const osp::gates::CddEntry& entry : plan.add)
        {
            std::printf("  待建 %s → %s\n", entry.id.c_str(), entry.service.c_str());
        }
        for (const std::string& id : plan.conflicts)
        {
            std::printf("  冲突 %s（服务不同，不覆盖）\n", id.c_str());
        }
        std::printf("  不补 pci#cc_0107 / pci#cc_0180：微软 in-box 没有通用 SAS 功能驱动，依据不足不猜\n");
    }
    std::printf("\n");

    // ---- 工序 3：ACPI 引导期兜底
    std::printf("[%d] 工序 3 改电源模式 → ACPI 引导期兜底\n", ++index);
    if (execute)
    {
        const osp::gates::Result result = osp::gates::applyAcpiStandard(root);
        std::printf("  %s\n", result.verdict.c_str());
        printLines(result.log);
        for (const std::string& warning : result.warnings)
        {
            std::printf("  警告：%s\n", warning.c_str());
        }
        ok = ok && result.ok;
    }
    else
    {
        const osp::gates::CddPlan plan =
            osp::gates::planCdd(osp::gates::acpiEntries(), osp::gates::existingService);
        std::printf(
            "  需新建 %zu 条 / 已就位 %zu 条 / 冲突 %zu 条\n",
            plan.add.size(),
            plan.alreadyOk.size(),
            plan.conflicts.size()
        );
        std::printf(
            "  NT5 分支 Sysprep.inf 会写 %zu 行 HAL 重识别\n", osp::gates::sysprepInfHalLines().size()
        );
    }
    std::printf("\n");

    // ---- 工序 5：封装文件就位
    std::printf("[%d] 工序 5 写封装文件 → 组件核对 + 应答文件随映像\n", ++index);
    {
        osp::sysprep_files::Options options;
        options.systemRoot = root;
        const osp::win7::OsVersion version = osp::win7::osVersion();
        options.nt5 = version.queriedFromNt && version.major == 5;
        if (!unattendFile.empty())
        {
            // 传了就把它随映像落一份，验证「写进去并读回」这条真的通。
            // 不传时只核对组件：默认不在别人的 System32 里留东西。
            std::ifstream in(osp::win7::pathFromUtf8(unattendFile), std::ios::binary);
            if (!in)
            {
                std::printf("  读不到应答文件：%s\n", unattendFile.c_str());
                return 2;
            }
            options.unattendXml.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (options.unattendXml.empty())
            {
                std::printf("  应答文件是空的：%s\n", unattendFile.c_str());
                return 2;
            }
        }
        if (execute)
        {
            // 这里不生成应答文件正文：--stage-check 的目的只是证明目录与组件就位。
            // 应答文件正文由工序 4 产出，真正封装时才会一起落。
            if (options.nt5)
            {
                options.infHalLines = osp::gates::sysprepInfHalLines();
            }
            options.license.applicable = osp::sysprep_files::isServerProductName(version.productName);
            options.license.perServer = licensePerServer;
            options.license.maxConnections = licenseMaxConnections;
            const osp::sysprep_files::Result result = osp::sysprep_files::stage(options);
            std::printf("  %s\n", result.verdict.c_str());
            printLines(result.log);
            ok = ok && result.ok;
        }
        else
        {
            const std::vector<std::string> required = osp::sysprep_files::requiredComponents(options.nt5);
            std::printf(
                "  系统版本：%s，%s分支\n", osp::win7::describe(version).c_str(), options.nt5 ? "NT5" : "NT6"
            );
            for (const std::string& name : required)
            {
                std::printf("  必需组件：%s\n", name.c_str());
            }
            for (const std::string& name : osp::sysprep_files::optionalComponents(options.nt5))
            {
                std::printf("  可选组件：%s\n", name.c_str());
            }
            // 服务器授权模式会落到 NT5 的 Sysprep.inf；这里先把它会写成什么讲清楚
            const bool serverOs = osp::sysprep_files::isServerProductName(version.productName);
            std::printf(
                "  服务器授权模式：%s（ProductName=%s）\n",
                serverOs ? (licensePerServer ? "每服务器" : "每设备或每用户")
                         : "不适用（本机不是服务器系统，[LicenseFilePrintData] 只有 2003/Server 认）",
                version.productName.empty() ? "未知" : version.productName.c_str()
            );
            if (serverOs && licensePerServer)
            {
                std::printf("    同时连接数：%d\n", licenseMaxConnections);
            }
        }
    }
    std::printf("\n");

    // ---- 工序 6：dllcache
    std::printf("[%d] 工序 6 清 DllCache → 存在才清，否则报组件存储的账\n", ++index);
    {
        const osp::gates::DllCacheOutcome outcome = osp::gates::clearDllCache(root, execute && allowRisky);
        std::printf("  %s\n", outcome.verdict.c_str());
        printLines(outcome.log);
        for (const std::string& warning : outcome.warnings)
        {
            std::printf("  警告：%s\n", warning.c_str());
        }
        ok = ok && outcome.ok;
    }
    std::printf("\n");

    // ---- 工序 9：封装后的 HAL 核对
    std::printf("[%d] 工序 9 处理硬件抽象层 → 只核对，不删键\n", ++index);
    {
        const osp::gates::HalAudit audit = osp::gates::auditHal(root);
        std::printf("  %s\n", audit.verdict.c_str());
        printLines(audit.log);
        for (const std::string& sample : audit.problemSample)
        {
            std::printf("  问题设备：%s\n", sample.c_str());
        }
        ok = ok && audit.ok;
    }

    std::printf("\nRESULT: %s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}

} // namespace osp::host
