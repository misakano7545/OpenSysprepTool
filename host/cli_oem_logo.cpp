// --oem-logo：厂商图片（SC 的 Lab_OemLogo）落点的独立入口
//
// 为什么要有这个入口：这张图「落到哪」取决于目标系统代次，而且写错位置的表现是
// 「什么都没发生」—— 最难查。把落点算成一条可以直接跑、可以直接看结果的命令，
// 客机上验一次就知道哪一代该写哪个路径，不用整台机器跑一遍封装。
//
// 用法：
//   ospt --oem-logo <图.bmp> [--root <映像根>] [--os-major N] [--os-minor N]
//        [--write-registry] [--registry-key <HKLM 下的路径>]
//
// 默认不写注册表：改的是跑命令的这台机器的「系统属性」。真封装时由流程自己写。

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/oem.hpp"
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

int runOemLogo(int argc, char** argv)
{
    std::string source;
    std::string root;
    std::string registryKey;
    bool writeRegistry = false;
    win7::OsVersion os = win7::osVersion();
    bool osGiven = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--oem-logo")
        {
            if (i + 1 >= argc)
            {
                std::printf("--oem-logo 需要一个 .bmp 路径\n");
                return 2;
            }
            source = argv[++i];
        }
        else if (arg == "--root")
        {
            if (i + 1 >= argc)
            {
                std::printf("--root 需要一个目录\n");
                return 2;
            }
            root = argv[++i];
        }
        else if (arg == "--os-major")
        {
            if (i + 1 >= argc)
            {
                std::printf("--os-major 需要一个数字\n");
                return 2;
            }
            os.major = static_cast<std::uint32_t>(std::atoi(argv[++i]));
            osGiven = true;
        }
        else if (arg == "--os-minor")
        {
            if (i + 1 >= argc)
            {
                std::printf("--os-minor 需要一个数字\n");
                return 2;
            }
            os.minor = static_cast<std::uint32_t>(std::atoi(argv[++i]));
            osGiven = true;
        }
        else if (arg == "--write-registry")
        {
            writeRegistry = true;
        }
        else if (arg == "--registry-key")
        {
            if (i + 1 >= argc)
            {
                std::printf("--registry-key 需要一个路径\n");
                return 2;
            }
            registryKey = argv[++i];
        }
        else
        {
            std::printf("unknown option: %s\n", arg.c_str());
            return 2;
        }
    }

    if (source.empty())
    {
        std::printf("用法: ospt --oem-logo <图.bmp> [--root <映像根>] [--os-major N] [--os-minor N]\n");
        return 2;
    }

    if (osGiven)
    {
        os.queriedFromNt = true;
    }

    std::printf("目标系统：%u.%u（%s）\n", os.major, os.minor, osGiven ? "命令行指定" : "本机");
    const oem::LogoPlan plan = oem::planLogo(root, os);
    if (plan.applicable)
    {
        std::printf(
            "落点：%s%s\n",
            plan.imagePath.c_str(),
            plan.nt5 ? "（并写 oeminfo.ini）" : "（并写 OEMInformation\\Logo）"
        );
    }
    else
    {
        std::printf("落点：不适用 —— %s\n", plan.reason.c_str());
    }

    oem::LogoDeployOptions options;
    options.sourcePath = source;
    options.systemRoot = root;
    options.os = os;
    options.manufacturer = "OpenSysprepTool";
    options.model = "OEM Logo Test";
    options.supportLines = {"服务电话：000-0000000"};
    options.applyRegistry = writeRegistry;
    options.registryKey = registryKey;

    const oem::LogoDeployResult result = oem::deployLogo(options);
    printLines(result.log);
    printLines(result.warnings);
    if (!result.ok)
    {
        std::printf("RESULT: FAILED（%s）\n", result.reason.c_str());
        return 1;
    }
    if (result.skipped)
    {
        std::printf("RESULT: SKIPPED\n");
        return 0;
    }
    std::printf(
        "RESULT: OK（%dx%d，%d 位 → %s）\n",
        result.width,
        result.height,
        result.bitCount,
        result.deployedPath.c_str()
    );
    return 0;
}

} // namespace osp::host
