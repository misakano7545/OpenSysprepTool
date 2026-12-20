#include "core/scimport.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "core/config.hpp"
#include "core/win7.hpp"

namespace osp::host {
namespace {

void printImportScUsage()
{
    std::printf("  ospt --import-sc <Scset.ini|Scdata.sc> [--out <cfg.json>] [--print]\n");
    std::printf("       导入 SC 封装工具配置（.sc 是带口令的 ZIP 归档）；.ini 按 GBK/UTF-8 自动解码\n");
    std::printf("\n");
}

bool writeTextFile(const std::string& utf8Path, const std::string& text, std::string& error)
{
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    if (path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "打不开写入目标：" + utf8Path;
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out)
    {
        error = "写入失败：" + utf8Path;
        return false;
    }
    return true;
}

} // namespace

int runImportSc(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("--import-sc 需要一个 .ini 或 .sc 路径\n\n");
        printImportScUsage();
        return 2;
    }

    const std::string sourcePath = argv[1];
    std::string outPath;
    bool printJson = false;
    for (int i = 2; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--out")
        {
            if (i + 1 >= argc)
            {
                std::printf("--out 需要一个配置文件路径\n");
                return 2;
            }
            outPath = argv[++i];
        }
        else if (arg == "--print")
        {
            printJson = true;
        }
        else
        {
            std::printf("unknown option: %s\n\n", arg.c_str());
            printImportScUsage();
            return 2;
        }
    }

    const osp::scimport::ImportResult imported = osp::scimport::importScConfigFile(sourcePath);
    for (const std::string& warning : imported.warnings)
    {
        std::printf("warning: %s\n", warning.c_str());
    }
    if (!imported.ok)
    {
        std::printf("%s\n", imported.error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }

    const osp::config::Config& cfg = imported.config;
    std::printf("=== 导入 SC 配置：%s ===\n", sourcePath.c_str());
    std::printf("  格式：%s\n", imported.format == "sc" ? "sc（ZipCrypto 归档）" : "ini");
    std::printf(
        "  系统信息：注册名=%s 单位=%s 计算机名=%s(%s) 启动菜单=%d 秒\n",
        cfg.systemInfo.registeredName.c_str(),
        cfg.systemInfo.registeredOrg.c_str(),
        cfg.systemInfo.computerName.c_str(),
        cfg.systemInfo.computerNameMode.empty() ? "未设置" : cfg.systemInfo.computerNameMode.c_str(),
        cfg.systemInfo.bootMenuTimeoutSec
    );
    std::printf(
        "  部署模块：%s；自动建用户=%s；跳过 OOBE=%s；禁虚拟机=%s\n",
        cfg.deploy.module.c_str(),
        cfg.deploy.autoCreateUser ? "是" : "否",
        cfg.deploy.skipOobe ? "是" : "否",
        cfg.deploy.blockVirtualMachine ? "是" : "否"
    );
    std::printf(
        "  封装方式：%s；新 SID=%s；清理垃圾=%s；DllCache=%s；自动登录=%s\n",
        cfg.sysprep.mode.empty() ? "未设置" : cfg.sysprep.mode.c_str(),
        cfg.sysprep.generateNewSid ? "是" : "否",
        cfg.sysprep.cleanTemp ? "是" : "否",
        cfg.sysprep.cleanDllCache ? "是" : "否",
        cfg.sysprep.autoLogon ? "是" : "否"
    );
    std::printf("  任务：%zu 条\n", cfg.runPlan.size());

    if (!outPath.empty())
    {
        std::string error;
        if (!writeTextFile(outPath, osp::config::toJson(cfg), error))
        {
            std::printf("%s\n", error.c_str());
            std::printf("RESULT: FAILED\n");
            return 1;
        }
        std::printf("已写入 %s\n", outPath.c_str());
    }
    if (printJson || outPath.empty())
    {
        std::printf("%s", osp::config::toJson(cfg).c_str());
    }
    std::printf("RESULT: OK\n");
    return 0;
}

} // namespace osp::host
