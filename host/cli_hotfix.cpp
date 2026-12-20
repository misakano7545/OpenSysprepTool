#include "core/hotfix.hpp"

#include <cstdio>
#include <string>

#include "core/dism.hpp"

namespace osp::host {
namespace {

void printHotfixUsage()
{
    std::printf("  ospt --hotfix <补丁目录> [--image <挂载点>] [--dry-run|--execute] [--restart]\n");
    std::printf("       扫描 .msu / .cab / .exe；不给 --image 走 dism /online，给了走 /image:<挂载点>\n");
    std::printf("       默认 --dry-run：只打印将要执行的 dism 命令；--execute 才真装\n");
    std::printf("\n");
}

} // namespace

int runHotfix(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("--hotfix 需要一个补丁目录\n\n");
        printHotfixUsage();
        return 2;
    }
    const std::string directory = argv[1];
    std::string imageRoot;
    bool dryRun = true;
    bool restart = false;

    for (int i = 2; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--image")
        {
            if (i + 1 >= argc)
            {
                std::printf("--image 需要一个挂载点路径\n");
                return 2;
            }
            imageRoot = argv[++i];
        }
        else if (arg == "--dry-run")
        {
            dryRun = true;
        }
        else if (arg == "--execute")
        {
            dryRun = false;
        }
        else if (arg == "--restart")
        {
            restart = true;
        }
        else if (arg == "--hotfix")
        {
            continue;
        }
        else
        {
            std::printf("unknown option: %s\n\n", arg.c_str());
            printHotfixUsage();
            return 2;
        }
    }

    const osp::hotfix::Plan plan = osp::hotfix::build(directory, imageRoot);
    for (const std::string& warning : plan.warnings)
    {
        std::printf("warning: %s\n", warning.c_str());
    }
    if (!plan.ok)
    {
        std::printf("%s\n", plan.error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }

    std::printf("%s", osp::hotfix::dryRunReport(plan).c_str());
    if (dryRun)
    {
        std::printf("RESULT: DRY-RUN OK\n");
        return 0;
    }

    const osp::hotfix::RunResult result = osp::hotfix::install(plan);
    for (const std::string& line : result.log)
    {
        std::printf("  %s\n", line.c_str());
    }
    if (!result.ok)
    {
        std::printf("RESULT: FAILED（成功 %d，失败 %d）\n", result.installed, result.failed);
        return 1;
    }
    std::printf("%d 个补丁已安装完成,请重启计算机!\n", result.installed);
    if (restart && result.installed > 0)
    {
        const std::vector<std::string> restarts = osp::hotfix::restartCommandLines();
        std::uint32_t exitCode = 0;
        std::string error;
        if (!osp::dism::runCommand(restarts.front(), exitCode, error))
        {
            std::printf("重启命令启动失败：%s\n", error.c_str());
            std::printf("RESULT: FAILED\n");
            return 1;
        }
        std::printf("已发出重启命令（退出码 %u）\n", exitCode);
    }
    std::printf("RESULT: OK\n");
    return 0;
}

} // namespace osp::host
