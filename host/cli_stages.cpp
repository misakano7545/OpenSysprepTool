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
        const osp::gates::Result result = osp::gates::applyStorageStandard(std::string());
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
        const auto entries = osp::gates::standardStorageEntries();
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
    }
    std::printf("\n");

    // ---- 工序 3：ACPI 引导期兜底
    std::printf("[%d] 工序 3 改电源模式 → ACPI 引导期兜底\n", ++index);
    if (execute)
    {
        const osp::gates::Result result = osp::gates::applyAcpiStandard(std::string());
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
        }
    }
    std::printf("\n");

    // ---- 工序 6：dllcache
    std::printf("[%d] 工序 6 清 DllCache → 存在才清，否则报组件存储的账\n", ++index);
    {
        const osp::gates::DllCacheOutcome outcome =
            osp::gates::clearDllCache(std::string(), execute && allowRisky);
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
        const osp::gates::HalAudit audit = osp::gates::auditHal(std::string());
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
