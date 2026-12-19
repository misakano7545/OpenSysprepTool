#include "core/config.hpp"
#include "core/runplan.hpp"
#include "core/pipeline.hpp"
#include "core/stepprobe.hpp"
#include "core/win7.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

// --pack —— 一条命令跑完 SC 那套「点开始封装」的流程。
//
// 存在的理由：工序 8 单独跑只会「调一次 sysprep.exe」，而 SC 的形态是
// 体检 → 封装前设置 → 应答文件 → sysprep → 关机 一气呵成。
// 这个入口就是那条链，界面的「开始封装」调的是同一份 core/pipeline。

namespace osp::host {
namespace {

bool readText(const std::string& path, std::string& text, std::string& error)
{
    std::ifstream in(osp::win7::pathFromUtf8(path), std::ios::binary);
    if (!in)
    {
        error = "打不开文件：" + path;
        return false;
    }
    text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty())
    {
        error = "文件是空的：" + path;
        return false;
    }
    return true;
}

bool writeText(const std::string& path, const std::string& text, std::string& error)
{
    const std::filesystem::path target(path);
    if (target.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(target.parent_path(), ec);
    }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "打不开写入目标：" + path;
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out)
    {
        error = "写入失败：" + path;
        return false;
    }
    return true;
}

} // namespace

int runPackCommandLine(int argc, char** argv)
{
    std::string configPath;
    std::string reportPath;
    std::string journalPath;
    std::string unattendOverride;
    std::string after;
    std::string image;
    std::string drivesPath;
    std::string driverPack;
    bool dryRun = false;
    bool execute = false;
    bool force = false;
    bool audit = false;
    bool allowRisky = false;
    bool showGates = false;

    const auto value = [&argc, argv](int index, const char* name) -> const char* {
        if (index + 1 >= argc)
        {
            std::printf("%s 需要一个值\n", name);
            return nullptr;
        }
        return argv[index + 1];
    };

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--pack")
        {
            continue;
        }
        if (arg == "--json")
        {
            continue; // 由 --report 承载，保留以兼容统一写法
        }
        if (arg == "--dry-run")
        {
            dryRun = true;
        }
        else if (arg == "--execute")
        {
            execute = true;
        }
        else if (arg == "--force")
        {
            force = true;
        }
        else if (arg == "--audit")
        {
            audit = true;
        }
        else if (arg == "--allow-risky-steps")
        {
            allowRisky = true;
        }
        else if (arg == "--gates")
        {
            showGates = true;
        }
        else if (arg == "--config")
        {
            const char* v = value(i, "--config");
            if (v == nullptr)
            {
                return 2;
            }
            configPath = v;
            ++i;
        }
        else if (arg == "--report")
        {
            const char* v = value(i, "--report");
            if (v == nullptr)
            {
                return 2;
            }
            reportPath = v;
            ++i;
        }
        else if (arg == "--journal")
        {
            const char* v = value(i, "--journal");
            if (v == nullptr)
            {
                return 2;
            }
            journalPath = v;
            ++i;
        }
        else if (arg == "--unattend")
        {
            const char* v = value(i, "--unattend");
            if (v == nullptr)
            {
                return 2;
            }
            unattendOverride = v;
            ++i;
        }
        else if (arg == "--after")
        {
            const char* v = value(i, "--after");
            if (v == nullptr)
            {
                return 2;
            }
            after = v;
            ++i;
        }
        else if (arg == "--drives")
        {
            const char* v = value(i, "--drives");
            if (v == nullptr)
            {
                return 2;
            }
            drivesPath = v;
            ++i;
        }
        else if (arg == "--image")
        {
            const char* v = value(i, "--image");
            if (v == nullptr)
            {
                return 2;
            }
            image = v;
            ++i;
        }
        else if (arg == "--driver-pack")
        {
            const char* v = value(i, "--driver-pack");
            if (v == nullptr)
            {
                return 2;
            }
            driverPack = v;
            ++i;
        }
        else if (arg.size() > 2 && arg[0] == '-' && arg[1] == '-')
        {
            std::printf("unknown option: %s\n", arg.c_str());
            return 2;
        }
        else if (configPath.empty())
        {
            // 位置参数当配置路径，写成 `ospt --pack cfg.json --execute` 更顺手
            configPath = arg;
        }
        else
        {
            std::printf("多余的参数: %s\n", arg.c_str());
            return 2;
        }
    }

    if (configPath.empty())
    {
        if (showGates)
        {
            // 不需要配置也能看：这几项的判定只看本机状态
            std::fputs(osp::stepprobe::gateReport().c_str(), stdout);
            return 0;
        }
        std::printf("--pack 需要配置文件：ospt --pack <cfg.json> [--dry-run|--execute]\n");
        return 2;
    }
    if (!after.empty() && after != "quit" && after != "reboot" && after != "shutdown")
    {
        std::printf("--after 只接受 quit / reboot / shutdown，收到 %s\n", after.c_str());
        return 2;
    }

    std::string text;
    std::string error;
    if (!readText(configPath, text, error))
    {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    const osp::config::ParseResult parsed = osp::config::fromJson(text);
    if (!parsed.ok)
    {
        std::printf("配置解析失败：%s\n", parsed.error.c_str());
        return 1;
    }

    osp::pipeline::Options options;
    options.cfg = parsed.config;
    if (!driverPack.empty())
    {
        // 命令行覆盖配置文件：--driver-pack 优先
        options.cfg.sysprep.driverPackPath = driverPack;
    }
    options.force = force;
    options.oobe = !audit;
    options.allowRiskySteps = allowRisky;
    if (!drivesPath.empty())
    {
        // 部署发生在另一台机器上：盘符表必须是目标机的，不能用本机枚举
        std::ifstream drivesIn(osp::win7::pathFromUtf8(drivesPath), std::ios::binary);
        if (!drivesIn)
        {
            std::printf("打不开盘符表: %s\n", drivesPath.c_str());
            return 1;
        }
        std::string drivesText((std::istreambuf_iterator<char>(drivesIn)), std::istreambuf_iterator<char>());
        drivesIn.close();
        std::string drivesError;
        if (!osp::runplan::parseDriveTable(drivesText, options.injectedDrives, drivesError))
        {
            std::printf("盘符表解析失败: %s\n", drivesError.c_str());
            return 1;
        }
        options.hasInjectedDrives = true;
    }
    options.image = image;
    options.unattendPath = unattendOverride;
    options.journalPath = journalPath;
    options.afterAction = after;
    // 真执行时把结果也写一份给 core 层：封装会立刻关机，进程可能来不及返回
    options.reportPath = execute ? reportPath : std::string();

    if (dryRun || !execute)
    {
        const osp::pipeline::Report preview = osp::pipeline::plan(options);
        std::fputs(osp::pipeline::textReport(preview).c_str(), stdout);
        if (!reportPath.empty())
        {
            if (!writeText(reportPath, osp::pipeline::toJson(preview), error))
            {
                std::printf("%s\n", error.c_str());
                return 1;
            }
            std::printf("report: %s\n", reportPath.c_str());
        }
        if (preview.blocked)
        {
            std::printf("RESULT: BLOCKED  （%zu 项阻塞）\n", preview.blockers.size());
            return 3;
        }
        if (!execute)
        {
            std::printf("\n真实执行会封装本机（不可逆）并关机/重启，必须显式加 --execute；"
                        "只想看将做什么请加 --dry-run\n");
            return 2;
        }
        std::printf("RESULT: DRY-RUN OK\n");
        return 0;
    }

    const osp::pipeline::Report result = osp::pipeline::run(options);
    std::fputs(osp::pipeline::textReport(result).c_str(), stdout);

    if (!reportPath.empty())
    {
        if (!writeText(reportPath, osp::pipeline::toJson(result), error))
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        std::printf("report: %s\n", reportPath.c_str());
    }

    if (result.blocked)
    {
        std::printf("RESULT: BLOCKED  （%zu 项阻塞）\n", result.blockers.size());
        return 3;
    }
    if (!result.ok)
    {
        std::printf("RESULT: FAILED  %s\n", result.error.c_str());
        return 1;
    }
    std::printf("RESULT: OK  （%s）\n", result.sysprep.successTag.c_str());

    // sysprep 用 /quit 返回；结果已写完，现在按封装后动作自己关机/重启。
    // 先冲 stdout：关机把进程带走时，重定向到文件的输出不能丢。
    if (result.afterAction == "shutdown" || result.afterAction == "reboot")
    {
        const bool reboot = result.afterAction == "reboot";
        std::printf("封装完成，按配置执行%s\n", reboot ? "重启" : "关机");
        std::fflush(stdout);
        std::string powerError;
        if (!osp::sysprep::performAfterAction(result.afterAction, powerError))
        {
            std::printf("电源动作失败：%s\n", powerError.c_str());
            std::fflush(stdout);
        }
    }
    return 0;
}

} // namespace osp::host
