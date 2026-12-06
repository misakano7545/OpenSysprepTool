// --adjust-drivers —— 工序 11 的独立入口
//
// 存在的理由：封装流程里这一步夹在 sysprep 之前，一旦中途出错整个镜像就得重做，
// 而且在客机里「封装」一次就封印一次（sysprep /generalize 同一套安装只能跑一次）。
// 所以给一个可以单独跑、可以 --dry-run、可以反复跑的入口，用来在真机上取证与回归。
//
// 用法：
//   ospt --adjust-drivers --pack <OpenSysprepDriver 目录> --dry-run
//   ospt --adjust-drivers --pack <目录> --execute [--report <json>]

#include <cstdio>
#include <cstring>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "core/drvinv.hpp"
#include "core/drvpack.hpp"
#include "core/win7.hpp"

namespace osp::host {

namespace {

bool writeReportFile(const std::string& utf8Path, const std::string& text)
{
    const std::wstring wide = [&utf8Path]() {
        const int size = ::MultiByteToWideChar(
            CP_UTF8, 0, utf8Path.c_str(), static_cast<int>(utf8Path.size()), nullptr, 0
        );
        std::wstring out(static_cast<std::size_t>(size), L'\0');
        ::MultiByteToWideChar(
            CP_UTF8, 0, utf8Path.c_str(), static_cast<int>(utf8Path.size()), out.data(), size
        );
        return out;
    }();
    FILE* file = nullptr;
    if (_wfopen_s(&file, wide.c_str(), L"wb") != 0 || file == nullptr)
    {
        return false;
    }
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
    return true;
}

} // namespace

int runAdjustDriversCommandLine(int argc, char** argv)
{
    std::string packRoot;
    std::string systemRoot;
    std::string reportPath;
    std::string archText = "auto";
    std::string setText = "all";
    bool dryRun = false;
    bool execute = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        const auto value = [&i, argc, argv](const char* name) -> const char* {
            if (i + 1 >= argc)
            {
                std::printf("%s 需要一个值\n", name);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--adjust-drivers")
        {
            continue;
        }
        if (arg == "--pack" || arg == "--driver-pack")
        {
            const char* v = value("--pack");
            if (v == nullptr)
            {
                return 2;
            }
            packRoot = v;
        }
        else if (arg == "--system-root")
        {
            const char* v = value("--system-root");
            if (v == nullptr)
            {
                return 2;
            }
            systemRoot = v;
        }
        else if (arg == "--set")
        {
            const char* v = value("--set");
            if (v == nullptr)
            {
                return 2;
            }
            setText = v;
        }
        else if (arg == "--arch")
        {
            const char* v = value("--arch");
            if (v == nullptr)
            {
                return 2;
            }
            archText = v;
        }
        else if (arg == "--report")
        {
            const char* v = value("--report");
            if (v == nullptr)
            {
                return 2;
            }
            reportPath = v;
        }
        else if (arg == "--dry-run")
        {
            dryRun = true;
        }
        else if (arg == "--execute")
        {
            execute = true;
        }
        else
        {
            std::printf("unknown option: %s\n", arg.c_str());
            return 2;
        }
    }

    if (packRoot.empty())
    {
        std::printf("需要 --pack <驱动包目录>（OpenSysprepDriver 的克隆目录，含 srs/ 与 vmd/）\n"
                    "  ospt --adjust-drivers --pack <目录> --dry-run\n"
                    "  ospt --adjust-drivers --pack <目录> --execute\n");
        return 2;
    }

    osp::drvpack::TargetArch arch = osp::drvpack::TargetArch::Auto;
    if (archText == "x86")
    {
        arch = osp::drvpack::TargetArch::X86;
    }
    else if (archText == "x64")
    {
        arch = osp::drvpack::TargetArch::X64;
    }
    else if (archText == "arm64")
    {
        arch = osp::drvpack::TargetArch::Arm64;
    }
    else if (archText != "auto")
    {
        std::printf("--arch 只接受 auto / x86 / x64 / arm64，收到 %s\n", archText.c_str());
        return 2;
    }

    osp::drvpack::Set set = osp::drvpack::Set::All;
    if (setText == "srs")
    {
        set = osp::drvpack::Set::VendorSrs; // 工序 10
    }
    else if (setText == "ms")
    {
        set = osp::drvpack::Set::MsSrs; // 工序 10 第二趟：srs/MS
    }
    else if (setText == "system")
    {
        set = osp::drvpack::Set::SystemDrivers; // 工序 11
    }
    else if (setText != "all")
    {
        std::printf("--set 只接受 all / srs / ms / system，收到 %s\n", setText.c_str());
        return 2;
    }

    const osp::drvpack::Plan plan = osp::drvpack::plan(packRoot, systemRoot, {}, arch, set);
    if (!plan.ok)
    {
        std::printf("%s\n", plan.error.c_str());
        return 1;
    }

    std::fputs(osp::drvpack::dryRunReport(plan).c_str(), stdout);

    if (!reportPath.empty() && !writeReportFile(reportPath, osp::drvpack::toJson(plan)))
    {
        std::printf("写报告失败: %s\n", reportPath.c_str());
        return 1;
    }

    if (plan.srsUnsupported)
    {
        std::printf(
            "No Support：目标 %s / %s 没有对应的磁盘控制器扩展驱动包\n",
            osp::drvpack::archId(plan.arch),
            plan.os.name.c_str()
        );
    }
    if (dryRun)
    {
        if (plan.useSrs64)
        {
            std::printf(
                "RESULT: DRY-RUN OK  （srs64：%zu 个文件 / %zu KB / %zu 条 CDD；标准 INF 包 %zu 个）\n",
                plan.srs64FileCount,
                static_cast<std::size_t>(plan.srs64Bytes / 1024ULL),
                plan.srs64CddKeys,
                plan.infPackageCount
            );
        }
        else
        {
            std::printf(
                "RESULT: DRY-RUN OK  （%zu 个 .sys / %zu 条服务键 / %zu 条 CDD 键）\n",
                plan.sysFileCount,
                plan.serviceKeys,
                plan.cddKeys
            );
        }
        return 0;
    }
    if (!execute)
    {
        std::printf("\n真实执行会往 System32\\drivers 写文件并改 HKLM\\SYSTEM，需要显式加 --execute；"
                    "只想看将做什么请加 --dry-run\n");
        return 2;
    }

    const osp::drvpack::Result result = osp::drvpack::apply(plan);
    for (const std::string& line : result.log)
    {
        std::printf("  %s\n", line.c_str());
    }
    for (const std::string& warning : result.warnings)
    {
        std::printf("  警告: %s\n", warning.c_str());
    }
    std::printf("读回校验: %s\n", result.verifySummary.c_str());
    if (!result.ok)
    {
        std::printf("%s\n", result.error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf(
        "RESULT: OK  （铺文件 %zu / 已最新 %zu / 服务键 %zu / CDD 键 %zu / INF 包 %zu）\n",
        result.copied,
        result.unchanged,
        result.servicesWritten,
        result.cddWritten,
        result.packagesAdded
    );
    if (plan.useSrs64)
    {
        std::printf(
            "        srs64：%zu 个文件按原布局铺到 %s；CDD 写 %zu 条（跳过已有 %zu、Class 过滤器 %zu）\n",
            plan.srs64FileCount,
            plan.systemRoot.c_str(),
            plan.srs64CddKeys,
            plan.srs64CddSkipped,
            plan.srs64ClassSkipped
        );
    }
    return 0;
}

} // namespace osp::host

namespace osp::host {

// --device-inventory：工序 2 的取证入口。只读，不改任何东西。
// 输出「设备 → 第三方驱动包」的对应关系，正是 SC 第 2 步日志里 Read Hwid / ID / Count 那三行。
int runDeviceInventory(int argc, char** argv)
{
    std::string jsonPath;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--device-inventory")
        {
            continue;
        }
        if (arg == "--json")
        {
            if (i + 1 >= argc)
            {
                std::printf("--json 需要路径\n");
                return 2;
            }
            jsonPath = argv[++i];
            continue;
        }
        std::printf("unknown option: %s\n", arg.c_str());
        return 2;
    }

    const osp::drvinv::Inventory inv = osp::drvinv::inventory();
    if (!inv.ok)
    {
        std::printf("%s\n", inv.error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }

    std::fputs(osp::drvinv::textReport(inv).c_str(), stdout);

    // 包表单独列一遍：inventory 只覆盖「有设备在用」的包，装着但没设备的不在里面。
    // 工序 2 真正动手删的是包表，所以这里也按包表报（设备数并进去）。
    const std::vector<osp::drvinv::InfPackage> packages =
        osp::drvinv::mergeWithInventory(osp::drvinv::scanInfPackages(), inv);
    std::printf("驱动包（%%SystemRoot%%\\INF\\oem*.inf）：%zu 个\n", packages.size());
    for (const osp::drvinv::InfPackage& package : packages)
    {
        std::printf(
            "  %-12s [%s] %s  设备 %zu 个%s\n",
            package.publishedName.c_str(),
            package.className.c_str(),
            package.provider.c_str(),
            package.deviceCount,
            package.bootStart ? "  boot-start" : ""
        );
    }

    if (!jsonPath.empty())
    {
        std::string error;
        if (!writeReportFile(jsonPath, osp::drvinv::toJson(inv)))
        {
            std::printf("写报告失败: %s\n", jsonPath.c_str());
            return 1;
        }
        std::printf("report: %s\n", jsonPath.c_str());
    }

    std::printf("RESULT: OK  （%zu 个设备，%zu 个第三方驱动包）\n", inv.presentDevices, inv.packages.size());
    return 0;
}

} // namespace osp::host
