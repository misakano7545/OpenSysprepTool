// 工序 12（铺设部署组件）的单元测试
//
// 所有用例都把 systemRoot 指到临时目录，绝不碰真实的 System32\osp。
// 「装好的 osptd 能不能起来」这一条用 --version 实测：拷来的 osptd.exe
// 必须真的能跑出退出码 0，否则只算「拷了文件」不算「加载了部署组件」。

#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "core/config.hpp"
#include "core/deploy_install.hpp"

using namespace osp;

namespace {

std::filesystem::path makeTempDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string pathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

// 本测试可执行文件所在目录：从那里找 osptd.exe（它和 osp_unit_tests 同在 build/bin）。
std::string moduleDir()
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    const std::filesystem::path self(buffer);
    return pathUtf8(self.parent_path());
}

config::Config minimalConfig()
{
    config::Config cfg;
    cfg.systemInfo.computerName = "OSPT-RT";
    cfg.systemInfo.computerNameMode = "fixed";
    return cfg;
}

} // namespace

TEST_CASE("启动器脚本内容：缺文件时静默退出，不缺时才真跑")
{
    const std::string script = runtime::launcherScript("C:\\Windows\\System32\\osp\\run");

    // 两条护栏：osptd 缺失 / 运行计划缺失，都必须 exit /b 0（不能让目标机首次登录弹错）
    CHECK(script.find("if not exist \"%OSPD%\" exit /b 0") != std::string::npos);
    CHECK(script.find("runplan.json") != std::string::npos);
    CHECK(script.find("--plan") != std::string::npos);
    CHECK(script.find("--report") != std::string::npos);
    // 必须能找到同目录的 osptd：用 %~dp0 而不是写死路径
    CHECK(script.find("%~dp0osptd.exe") != std::string::npos);
}

TEST_CASE("钩子命令行指向启动器而不是 osptd 本体")
{
    const std::string hook = runtime::hookCommandLine();
    CHECK(hook.find("System32\\osp\\osp-deploy.cmd") != std::string::npos);
    CHECK(hook.find("osptd.exe") == std::string::npos);
    // 必须用 %SystemRoot% 展开，不能写死盘符
    CHECK(hook.find("%SystemRoot%") != std::string::npos);
    // if exist 保护：文件没铺上时不要报错
    CHECK(hook.find("if exist") != std::string::npos);

    const std::string custom = runtime::hookCommandLine("osprt");
    CHECK(custom.find("System32\\osprt\\osp-deploy.cmd") != std::string::npos);
}

TEST_CASE("默认落地目录是 System32\\osp")
{
    const std::string dir = runtime::defaultTargetDir();
    REQUIRE_FALSE(dir.empty());
    CHECK(dir.find("System32") != std::string::npos);
    CHECK(dir.size() > 8);
    CHECK(dir.substr(dir.size() - 4) == "\\osp");

    const std::string custom = runtime::defaultTargetDir("osprt");
    CHECK(custom.substr(custom.size() - 6) == "\\osprt");
}

TEST_CASE("找不到 osptd.exe 时给的是明确原因，不是笼统失败")
{
    const std::filesystem::path root = makeTempDir("osp_rt_missing");
    runtime::InstallOptions options;
    options.systemRoot = pathUtf8(root);
    options.osptdPath = pathUtf8(root / "no-such-osptd.exe");

    const runtime::InstallResult result = runtime::install(minimalConfig(), options);
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("找不到部署运行时") != std::string::npos);
    CHECK(result.error.find("osptd.exe") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("运行计划生成失败时拒绝铺设，并保留真实原因")
{
    const std::filesystem::path root = makeTempDir("osp_rt_planfail");
    runtime::InstallOptions options;
    options.systemRoot = pathUtf8(root);
    // 给一个存在但不是 PE 的文件当 osptd，先把这条路走到「计划失败」
    const std::filesystem::path fake = root / "osptd.exe";
    std::ofstream(fake) << "not a real exe";

    config::Config cfg = minimalConfig();
    // 计划里放一条解析不了的任务：阶段名不认识 → runplan::build 返回 ok=false
    config::RunPlanTask task;
    task.phase = "no-such-phase";
    task.target = "C:\\x.exe";
    cfg.runPlan.push_back(task);

    options.osptdPath = pathUtf8(fake);
    const runtime::InstallResult result = runtime::install(cfg, options);
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("运行计划生成失败") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("真铺一次：文件清单、大小、启动器都落到位，并实测拉起")
{
    const std::string source = moduleDir();
    if (source.empty())
    {
        MESSAGE("跳过：当前构建目录里没有 osptd.exe（用 --ui-smoke-test 的产物目录跑本用例）");
        return;
    }

    const std::filesystem::path root = makeTempDir("osp_rt_install");
    runtime::InstallOptions options;
    options.systemRoot = pathUtf8(root);
    options.osptdPath = source + "\\osptd.exe";
    options.verify = true;

    const runtime::InstallResult result = runtime::install(minimalConfig(), options);

    INFO("error = " << result.error);
    REQUIRE(result.ok);
    CHECK(result.verified);
    CHECK(result.verifyOutput.find("osptd") != std::string::npos);

    // 目标目录结构：osptd.exe + run\ + osp-deploy.cmd
    CHECK(std::filesystem::exists(std::filesystem::path(result.osptdPath)));
    CHECK(std::filesystem::exists(std::filesystem::path(result.planDir) / "runplan.json"));
    CHECK(std::filesystem::exists(std::filesystem::path(result.launcherPath)));
    CHECK(result.files.size() >= 3);
    CHECK(result.totalBytes > 0);

    // 清单里每一项都真的存在，且大小对得上
    for (const runtime::InstalledFile& file : result.files)
    {
        const std::filesystem::path path = std::filesystem::path(file.path);
        INFO("file = " << file.path);
        REQUIRE(std::filesystem::exists(path));
        CHECK(static_cast<std::uint64_t>(std::filesystem::file_size(path)) == file.size);
    }

    // 卸载：删掉整个目录
    std::string uninstallError;
    CHECK(runtime::uninstall(result.targetDir, uninstallError));
    CHECK_FALSE(std::filesystem::exists(std::filesystem::path(result.targetDir)));

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("卸载拒绝删 System32 之外的东西")
{
    std::string error;
    const std::filesystem::path root = makeTempDir("osp_rt_unsafe");
    const std::string target = pathUtf8(root / "Windows" / "WinSxS");
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(target), ec);

    CHECK_FALSE(runtime::uninstall(target, error));
    CHECK(error.find("拒绝删除") != std::string::npos);
    // 目录必须还在
    CHECK(std::filesystem::exists(std::filesystem::path(target)));

    std::filesystem::remove_all(root, ec);
}
