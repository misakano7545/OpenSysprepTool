#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <windows.h>
#include <shellapi.h>

#include "core/config.hpp"
#include "core/dism.hpp"
#include "core/log.hpp"
#include "core/md5.hpp"
#include "core/runplan.hpp"
#include "core/srsinject.hpp"
#include "core/sysinfo.hpp"
#include "core/sysprep.hpp"
#include "core/unattend.hpp"
#include "core/version.hpp"
#include "core/win7.hpp"

#include "ui/deploy_runner.hpp"
#include "core/deploy_progress.hpp"
#include "core/stepprobe.hpp"
#include "ui/tmffun.hpp"
#include "ui/ui.hpp"

namespace osp::host {

// 定义在 cli_prepare.cpp（M9）
int runPrepareCommandLine(int argc, char** argv);
int runOemDetect(int argc, char** argv);
int runImportOem(int argc, char** argv);
int runImportSc(int argc, char** argv);
int runHotfix(int argc, char** argv);
int runRepair(int argc, char** argv);
int runRollbackCommandLine(int argc, char** argv);
// 定义在 cli_pack.cpp（封装全流程编排）
int runPackCommandLine(int argc, char** argv);
// 定义在 cli_drv.cpp（工序 11 的独立入口）
int runAdjustDriversCommandLine(int argc, char** argv);
// 定义在 cli_drv.cpp（工序 2 的取证入口：按 HWID 枚举设备 → 驱动包）
int runDeviceInventory(int argc, char** argv);
// 定义在 cli_stages.cpp（工序 1/3/5/6/9 等价实现的独立入口）
int runStageCheck(int argc, char** argv);
int runOemLogo(int argc, char** argv);
int runOemPreview(int argc, char** argv);
int runPrepareSelfTest();

} // namespace osp::host

namespace {

constexpr const char* kRepoUrl = "https://github.com/misakano7545/OpenSysprepTool";

// 当前进程是否已提权（管理员令牌）。
static bool isElevated()
{
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
    {
        return false;
    }
    TOKEN_ELEVATION elevation = {};
    DWORD returned = 0;
    const BOOL ok = ::GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &returned);
    ::CloseHandle(token);
    return ok != 0 && elevation.TokenIsElevated != 0;
}

// 提权重启时把每个参数都包成引号：既满足子进程 CRT 的参数解析（尾随反斜杠
// 要成对），也满足 cmd /c 的引号规则。要经过 cmd 的场合直接拒绝内嵌引号、
// 换行与 %（cmd 在双引号内仍会展开 %VAR%，没法可靠转义）。
static bool quoteElevationArg(const std::wstring& arg, bool cmdSafe, std::wstring& out)
{
    if (arg.find_first_of(L"\r\n") != std::wstring::npos)
    {
        return false;
    }
    if (cmdSafe && arg.find_first_of(L"\"%") != std::wstring::npos)
    {
        return false;
    }
    out = L"\"";
    for (std::size_t i = 0; i < arg.size();)
    {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\')
        {
            ++backslashes;
            ++i;
        }
        if (i == arg.size())
        {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"')
        {
            out.append(backslashes * 2, L'\\');
            out += L"\\\"";
            ++i;
        }
        else
        {
            out.append(backslashes, L'\\');
            out += arg[i];
            ++i;
        }
    }
    out += L"\"";
    return true;
}

static bool isCmdSafeLiteral(const std::wstring& text)
{
    return text.find_first_of(L"\"\r\n%") == std::wstring::npos;
}

// 未提权时用 runas 重新启动自己，等待退出并返回真实退出码。
// CLI 的 stdout/stderr 由提权子进程重定向到临时文件，父进程读回自己的输出流。
// 返回 -1 表示已提权；>=0 表示提权副本的退出码；-2 表示提权失败。
static int relaunchElevatedAndWait(int argc, char** argv)
{
    if (isElevated())
    {
        return -1;
    }

    const bool wantsUi = argc < 2 || std::strcmp(argv[1], "--ui") == 0 ||
        (argc >= 3 && std::strcmp(argv[1], "--console") == 0 && std::strcmp(argv[2], "--ui") == 0);
    std::wstring args;
    for (int i = 1; i < argc; ++i)
    {
        if (i > 1)
        {
            args += L" ";
        }
        const char* a = argv[i];
        const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, a, -1, nullptr, 0);
        if (wlen <= 0)
        {
            std::fprintf(stderr, "提权失败：参数编码无法转换为 UTF-16\n");
            return -2;
        }
        std::wstring wa(static_cast<size_t>(wlen - 1), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, a, -1, wa.data(), wlen);
        std::wstring quoted;
        if (!quoteElevationArg(wa, !wantsUi, quoted))
        {
            std::fprintf(stderr, "提权失败：参数含无法安全传递的字符（引号/换行/%%）\n");
            return -2;
        }
        args += quoted;
    }

    wchar_t exePath[MAX_PATH] = {};
    if (::GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0)
    {
        std::fprintf(stderr, "提权失败：无法取得自身程序路径\n");
        return -2;
    }

    // UI 只开窗口；CLI 要回传输出。临时文件只用于这一次提权调用，读完即删。
    wchar_t tempDir[MAX_PATH] = {};
    wchar_t logPath[MAX_PATH] = {};
    if (::GetTempPathW(MAX_PATH, tempDir) == 0 || ::GetTempFileNameW(tempDir, L"osp", 0, logPath) == 0)
    {
        std::fprintf(stderr, "提权失败：无法创建临时输出文件\n");
        return -2;
    }

    std::wstring command;
    if (wantsUi)
    {
        command = L"\"" + std::wstring(exePath) + L"\" " + args;
    }
    else
    {
        // 先 cd /d 到当前目录再跑：runas 启动的进程默认 CWD 是 System32，
        // 而 ShellExecuteEx 的 lpDirectory 在 runas 路径上并不可靠（实测被忽略），
        // 于是 `--prepare build\x.json --execute` 这类相对路径会被解析到
        // C:\Windows\System32\build\x.json。在命令行里显式 cd 是唯一稳的办法。
        wchar_t currentDir[MAX_PATH] = {};
        const std::wstring cwd =
            (::GetCurrentDirectoryW(MAX_PATH, currentDir) != 0) ? std::wstring(currentDir) : std::wstring();
        if (!isCmdSafeLiteral(cwd) || !isCmdSafeLiteral(exePath) || !isCmdSafeLiteral(logPath))
        {
            ::DeleteFileW(logPath);
            std::fprintf(stderr, "提权失败：当前目录/程序路径/日志路径含 cmd 无法安全传递的字符\n");
            return -2;
        }
        const std::wstring cdPrefix = !cwd.empty() ? (L"cd /d \"" + cwd + L"\" && ") : std::wstring();
        const std::wstring inner = cdPrefix + L"\"" + std::wstring(exePath) + L"\" " + args + L" > \"" +
            std::wstring(logPath) + L"\" 2>&1";
        command = L"/d /s /v:off /c \"" + inner + L"\"";
    }

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = wantsUi ? exePath : L"cmd.exe";
    sei.lpParameters = wantsUi ? args.c_str() : command.c_str();
    sei.nShow = wantsUi ? SW_SHOWNORMAL : SW_HIDE;

    // 必须显式传工作目录：runas 启动的进程默认 CWD 是 System32，
    // 于是 `--prepare build\x.json --execute` 这类相对路径会被解析到
    // C:\Windows\System32\build\x.json，报「打不开配置文件」。这个坑在提权后极难自己看出来，
    // 所以这里尽量带上工作目录（runas 路径下不保证生效，命令行里的 cd 才是可靠的）。
    wchar_t currentDir[MAX_PATH] = {};
    if (::GetCurrentDirectoryW(MAX_PATH, currentDir) != 0)
    {
        sei.lpDirectory = currentDir;
    }

    if (::ShellExecuteExW(&sei) == 0 || sei.hProcess == nullptr)
    {
        ::DeleteFileW(logPath);
        return -2;
    }

    DWORD exitCode = 1;
    ::WaitForSingleObject(sei.hProcess, INFINITE);
    ::GetExitCodeProcess(sei.hProcess, &exitCode);
    ::CloseHandle(sei.hProcess);

    if (!wantsUi)
    {
        std::ifstream log(logPath, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
        if (!bytes.empty())
        {
            std::fwrite(bytes.data(), 1, bytes.size(), stdout);
            std::fflush(stdout);
        }
        log.close();
    }
    ::DeleteFileW(logPath);
    return static_cast<int>(exitCode);
}

// ospt.exe 现在是 GUI 子系统：正常启动不再出现命令行窗口（宪章 §10 记的「M7 若改 GUI
// 子系统要按 target 区分」）。代价是它不再自动获得控制台 —— 命令行开关的输出在
// cmd.exe 这种「有控制台但没把句柄交下来」的场景会整段消失。
//
// 只在 **stdout 不可用** 的时候才回落到父控制台。反过来无条件 attach 会把调用方给的
// 重定向流劫走：脚本与 CI 抓到的就是空字符串（实测踩过）。
void attachParentConsoleIfNeeded(bool allocateIfMissing)
{
    // --console 是显式调试入口：即使 stdout 已被重定向，也创建/保留一个可见控制台；
    // 普通 CLI 则只在 stdout 不可用时挂回父控制台，绝不劫走重定向流。
    if (allocateIfMissing && ::GetConsoleWindow() == nullptr)
    {
        if (::AllocConsole() == 0)
        {
            return;
        }
    }
    else
    {
        const HANDLE out = ::GetStdHandle(STD_OUTPUT_HANDLE);
        const bool usable =
            out != nullptr && out != INVALID_HANDLE_VALUE && ::GetFileType(out) != FILE_TYPE_UNKNOWN;
        if (usable)
        {
            return; // 管道 / 文件 / 已挂上控制台，一律不动
        }

        if (::AttachConsole(ATTACH_PARENT_PROCESS) == 0)
        {
            return; // 双击启动且不是 --console：输出丢弃，不弹黑框
        }
    }

    FILE* stream = nullptr;
    freopen_s(&stream, "CONOUT$", "w", stdout);
    freopen_s(&stream, "CONOUT$", "w", stderr);
    freopen_s(&stream, "CONIN$", "r", stdin);
}

// GPL-3.0 要求分发二进制时提供源码获取方式
void printVersion()
{
    std::printf("ospt %s\n", osp::versionString());
    std::printf("source: %s\n", kRepoUrl);
    std::printf("license: GPL-3.0\n");
}

void printUsage()
{
    std::printf("ospt %s\n\n", osp::versionString());
    std::printf("usage:\n");
    std::printf("  ospt                                             打开配置界面（等同 --ui）\n");
    std::printf("  ospt --ui [--config <cfg.json>]                  打开配置界面，可带一个初始配置\n");
    std::printf("  ospt --console                                         打开命令行窗口并显示用法\n");
    std::printf("  ospt --console --ui                                    命令行窗口 + 配置界面（调试用）\n");
    std::printf("  ospt --selftest    配置 JSON 往返自检\n");
    std::printf("  ospt --checkup [--json <path>] [--no-elevate]  系统体检（默认自动提权，"
                "ACL 受限的项才算得出来）\n");
    std::printf("  ospt --oem-detect [--skin <品牌目录>] [--lang CHS|EN] [--json <path>]  OEM 识别\n");
    std::printf("  ospt --import-oem <nt6.ini> [--lang CHS|EN] [--into <cfg.json>] [--out <path>]\n");
    std::printf("                                                    导入 SC 的 OEM 档案\n");
    std::printf("  ospt --import-sc <Scset.ini|Scdata.sc> [--out <cfg.json>] [--print]\n");
    std::printf("                                                    导入 SC 配置（设置段 / .sc 归档）\n");
    std::printf("  ospt --hotfix <目录> [--image <挂载点>] [--dry-run|--execute] [--restart]\n");
    std::printf("                                                    补丁安装：扫描 .msu/.cab/.exe → DISM "
                "/add-package\n");
    std::printf("  ospt --repair [--dry-run|--execute] [--journal <json>]  一键修复（等同 SC 的一键修复）\n");
    std::printf("  ospt --gen-unattend <cfg.json> --out <unattend.xml>  生成应答文件\n");
    std::printf("  ospt --gen-runplan <plan.json> --out <run/> [--drives <drives.json>]  生成运行计划\n");
    std::printf("  ospt --inject-drivers --image <挂载点> --driver <目录> --dry-run  模式 A 标准驱动包\n");
    std::printf("  ospt --inject-drivers --image <挂载点> --srs <目录> --dry-run     模式 B SRS 注册表绑定\n"
    );
    std::printf("  ospt --sysprep --dry-run [--image <挂载点>] [--unattend <xml>]     封装编排\n");
    std::printf("  ospt --sysprep --execute [--force] [--after quit|reboot|shutdown]\n");
    std::printf(
        "                                                    真的执行封装并核对 Sysprep_succeeded.tag\n"
    );
    std::printf("  ospt --sysprep --sequence                          打印对标 SC 的 13 步工序与缺口\n");
    std::printf(
        "  ospt --oem-logo <图.bmp> [--root <目录>] [--os-major N] [--os-minor N]\n"
        "                                                    厂商图片落到哪（默认只铺文件，不写注册表）\n"
    );
    std::printf(
        "  ospt --stage-check [--execute] [--allow-risky-steps]  工序 1/3/5/6/9 的等价实现（默认只读）\n"
    );
    std::printf("  ospt --sysprep --execute [--no-generalize] [--mirror <目录>]\n");
    std::printf("                                                    结果镜像到宿主可读目录（共享文件夹）\n");
    std::printf("  ospt --pack <cfg.json> [--dry-run|--execute] [--after quit|reboot|shutdown]\n");
    std::printf(
        "                                                    全流程封装：体检 → 设置 → 应答文件 → sysprep\n"
    );
    std::printf(
        "  ospt --pack <cfg.json> --driver-pack <目录>        工序 11 注入 OpenSysprepDriver 的驱动包\n"
    );
    std::printf(
        "  ospt --device-inventory [--json <path>]            按 HWID 枚举设备 → 第三方驱动包（只读）\n"
    );
    std::printf("  ospt --adjust-drivers --pack <目录> [--dry-run|--execute] [--report <json>]\n");
    std::printf(
        "                                                    --set srs|system|all  按工序 10/11/全部注入\n"
    );
    std::printf("  ospt --prepare <cfg.json> [--dry-run|--execute] [--report <json>] [--journal <json>]\n");
    std::printf("                                                    封装前设置：预览 / 执行 / 回滚日志\n");
    std::printf("  ospt --rollback <journal.json> [--dry-run|--execute]  回滚封装前设置\n");
    std::printf("  ospt --prepare-selftest                          封装前设置自检（只写 HKCU）\n");
    std::printf(
        "  ospt --ui-tmffun-shot <bmp> [页签序号]                    TMFFUN 窗体抓图（看得见的那扇）\n"
    );
    std::printf("  ospt --ui-smoke-test [--visible] [--report <json>]        界面冒烟测试\n");
    std::printf(
        "  ospt --ui-shot <前缀>                                     各页签离屏截图（WM_PRINT，无主题）\n"
    );
    std::printf("  ospt --ui-shot-theme <前缀>                               各页签真屏截图（带主题样式）\n");
    std::printf(
        "  ospt --deploy-smoke-test --plan <run/>                    拉起 osptd 跑一次部署（进度通道验收）\n"
    );
    std::printf("  ospt --version     版本与源码地址\n");
    std::printf("  ospt --help        本说明\n");
}

osp::config::Config makeSampleConfig()
{
    osp::config::Config cfg;
    cfg.schemaVersion = osp::config::kSchemaVersion;

    cfg.systemInfo.registeredName = "OpenSysprep";
    cfg.systemInfo.registeredOrg = "misakano7545";
    cfg.systemInfo.serialNumber = "00000-00000-00000-00000";
    cfg.systemInfo.computerName = "PC-";
    cfg.systemInfo.computerNameMode = "prefixRandom";
    cfg.systemInfo.bootMenuTimeoutSec = 5;

    cfg.firstLogon.runDeviceManager = true;
    cfg.firstLogon.rebootAfterRun = false;
    cfg.firstLogon.resolutionX = 1920;
    cfg.firstLogon.resolutionY = 1080;
    cfg.firstLogon.refreshRate = 60;
    cfg.firstLogon.colorDepth = 32;
    cfg.firstLogon.syncIeHomepage = false;
    cfg.firstLogon.syncIeFavorites = false;

    cfg.optimization.pinTaskbarItems = true;
    cfg.optimization.closeNumLock = true;
    cfg.optimization.enableHibernate = false;
    cfg.optimization.closeRebootDialog = true;
    cfg.optimization.myDocumentsTarget = "";
    cfg.optimization.pageFileTarget = "D:\\";
    cfg.optimization.autoSetIp = false;
    cfg.optimization.ipMode = "fixed";
    cfg.optimization.networkLocation = "work";

    osp::config::RunPlanTask t1;
    t1.phase = "desktop";
    t1.type = "run";
    t1.target = "C:\\Windows\\System32\\notepad.exe";
    t1.windowStyle = "normal";
    t1.waitMode = "noWait";
    t1.cleanup = "keep";
    t1.searchScope = "systemPath";

    osp::config::RunPlanTask t2;
    t2.phase = "postinstall";
    t2.type = "reg";
    t2.target = "C:\\drivers\\oem.reg";
    t2.windowStyle = "hidden";
    t2.waitMode = "wait";
    t2.waitSeconds = 30;
    t2.cleanup = "deleteFile";
    t2.searchScope = "allDrives";

    cfg.runPlan.push_back(t1);
    cfg.runPlan.push_back(t2);

    cfg.deploy.module = "colorBar";
    cfg.deploy.background = "systemDefault";
    cfg.deploy.titleText = "正在部署系统，请稍候…";
    cfg.deploy.skipOobe = true;
    cfg.deploy.autoCreateUser = true;
    cfg.deploy.userName = "User";
    cfg.deploy.userGroup = "Administrators";
    cfg.deploy.blockVirtualMachine = false;

    cfg.sysprep.mode = "classic";
    cfg.sysprep.generateNewSid = true;
    cfg.sysprep.uninstallDrivers = true;
    cfg.sysprep.loadSrsDrivers = false;
    cfg.sysprep.transferDesktopFiles = false;
    cfg.sysprep.cleanTemp = true;
    cfg.sysprep.cleanDllCache = true;
    cfg.sysprep.autoLogon = true;
    cfg.sysprep.autoLogonCount = 1;
    cfg.sysprep.workgroup = "WORKGROUP";
    cfg.sysprep.domain = "";
    cfg.sysprep.domainUser = "";
    cfg.sysprep.afterAction = "reboot";

    return cfg;
}

std::string toUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

// 按 Windows 命令行（CommandLineToArgvW / CRT）规则给单个参数加引号：
// 反斜杠只有紧挨着双引号之前或位于参数末尾时才需要成对，其余原样保留。
// CreateProcess 直接拉起 curl.exe（不经过 cmd），这样传 URL 与临时载荷路径
// 不会被空格、& 或其他字符拆成第二个参数。
std::string quoteCrtArg(const std::string& arg)
{
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (unsigned char ch : arg)
    {
        if (ch == '\\')
        {
            ++backslashes;
            continue;
        }
        if (ch == '"')
        {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
            continue;
        }
        out.append(backslashes, '\\');
        backslashes = 0;
        out.push_back(static_cast<char>(ch));
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

bool writeTextFile(const std::string& utf8Path, const std::string& text, std::string& error)
{
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    // 父目录不存在时先建出来：--report build/m6/x.json 这类调用很常见，
    // 让调用方自己 mkdir 是没必要的摩擦。
    if (path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "cannot open for writing: " + utf8Path;
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out)
    {
        error = "write failed: " + utf8Path;
        return false;
    }
    return true;
}

int runSelftest()
{
    const std::filesystem::path logPath = std::filesystem::temp_directory_path() / "ospt-selftest.log";

    if (!osp::log::openFile(toUtf8(logPath)))
    {
        std::printf("selftest FAILED: cannot open log file: %s\n", osp::log::lastError().c_str());
        return 1;
    }
    osp::log::info("selftest started");

    const osp::config::Config original = makeSampleConfig();
    const std::string first = osp::config::toJson(original);
    osp::log::info("config serialized, " + std::to_string(first.size()) + " bytes");

    const osp::config::ParseResult parsed = osp::config::fromJson(first);
    if (!parsed.ok)
    {
        osp::log::error("parse failed: " + parsed.error);
        std::printf("selftest FAILED: %s\n", parsed.error.c_str());
        osp::log::close();
        return 1;
    }

    const std::string second = osp::config::toJson(parsed.config);
    if (first != second)
    {
        osp::log::error("roundtrip mismatch");
        std::printf("selftest FAILED: roundtrip mismatch\n");
        osp::log::close();
        return 1;
    }

    if (parsed.config.runPlan.size() != original.runPlan.size())
    {
        std::printf("selftest FAILED: runPlan size mismatch\n");
        osp::log::close();
        return 1;
    }

    if (parsed.config.systemInfo.registeredName != original.systemInfo.registeredName ||
        parsed.config.sysprep.afterAction != original.sysprep.afterAction ||
        parsed.config.deploy.titleText != original.deploy.titleText)
    {
        std::printf("selftest FAILED: field mismatch after roundtrip\n");
        osp::log::close();
        return 1;
    }

    osp::log::info("selftest finished, roundtrip verified");
    osp::log::close();

    std::printf("log: %s\n", toUtf8(logPath).c_str());
    std::printf("config roundtrip OK\n");
    return 0;
}

// M2：系统体检。--json <path> 时额外落盘 JSON，退出码恒为 0（失败项写进 warnings）。
int runCheckup(int argc, char** argv)
{
    const char* jsonPath = nullptr;

    for (int i = 2; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--json") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--json requires an output path\n");
                return 2;
            }
            jsonPath = argv[++i];
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    osp::sysinfo::CheckupReport report = osp::sysinfo::collect();
    // 没提权时说清「哪些项为什么没值」，别让人以为体检漏了项。
    if (!osp::win7::isElevated())
    {
        int unevaluated = 0;
        for (const osp::sysinfo::Check& check : report.checks)
        {
            if (!check.evaluated)
            {
                ++unevaluated;
            }
        }
        if (unevaluated > 0)
        {
            report.warnings.push_back(
                "本次以普通权限运行：" + std::to_string(unevaluated) +
                " 项需要管理员（计划任务库 / SecurePipeServers\\winreg / 卷脏位），"
                "已如实标为「无法判定」；要完整体检请用管理员身份运行，"
                "或确认命令没有带 --no-elevate"
            );
        }
    }

    if (jsonPath != nullptr)
    {
        const std::string text = osp::sysinfo::toJson(report);
        std::ofstream out(osp::win7::pathFromUtf8(jsonPath), std::ios::binary | std::ios::trunc);
        if (!out)
        {
            std::printf("cannot open for writing: %s\n", jsonPath);
            return 1;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.put('\n');
        out.close();
        if (!out)
        {
            std::printf("write failed: %s\n", jsonPath);
            return 1;
        }
        std::printf("checkup json: %s\n", jsonPath);
    }

    std::printf("%s", osp::sysinfo::toSummaryText(report).c_str());
    return 0;
}

// M3：生成 unattend.xml
// 用法: ospt --gen-unattend <cfg.json> --out <unattend.xml>
int runGenUnattend(int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf("--gen-unattend requires a config path\n\n");
        printUsage();
        return 2;
    }

    const char* configPath = argv[2];
    const char* outPath = nullptr;

    for (int i = 3; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--out") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--out requires a path\n");
                return 2;
            }
            outPath = argv[++i];
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    if (outPath == nullptr)
    {
        std::printf("--gen-unattend requires --out <unattend.xml>\n\n");
        printUsage();
        return 2;
    }

    std::ifstream in(osp::win7::pathFromUtf8(configPath), std::ios::binary);
    if (!in)
    {
        std::printf("cannot open config: %s\n", configPath);
        return 1;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    const osp::config::ParseResult parsed = osp::config::fromJson(text);
    if (!parsed.ok)
    {
        std::printf("config parse failed: %s\n", parsed.error.c_str());
        return 1;
    }

    // 时区：配置里没写就用本机的。SC 在这里写死 "China Standard Time"，
    // 我们跟随本机 —— 写死厂商所在地的时区，对不在那个时区的用户就是错的。
    osp::config::Config cfg = parsed.config;
    if (cfg.systemInfo.timeZone.empty())
    {
        cfg.systemInfo.timeZone = osp::sysinfo::localTimeZoneId();
    }

    const osp::unattend::GenResult generated = osp::unattend::generate(cfg);
    if (!generated.ok)
    {
        std::printf("unattend generation failed: %s\n", generated.error.c_str());
        return 1;
    }

    std::string error;
    if (!osp::unattend::writeToFile(outPath, generated.xml, error))
    {
        std::printf("%s\n", error.c_str());
        return 1;
    }

    std::printf("unattend: %s (%zu bytes)\n", outPath, generated.xml.size());
    return 0;
}

// M4：生成运行计划目录
// 用法: ospt --gen-runplan <plan.json> --out <run/> [--drives <drives.json>]
// 产物: <out>/runplan.json + 每阶段一个 .cmd
int runGenRunplan(int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf("--gen-runplan requires a plan path\n\n");
        printUsage();
        return 2;
    }

    const char* planPath = argv[2];
    const char* outDir = nullptr;
    const char* drivesPath = nullptr;

    for (int i = 3; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--out") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--out requires a path\n");
                return 2;
            }
            outDir = argv[++i];
        }
        else if (std::strcmp(argv[i], "--drives") == 0)
        {
            if (i + 1 >= argc)
            {
                std::printf("--drives requires a path\n");
                return 2;
            }
            drivesPath = argv[++i];
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    if (outDir == nullptr)
    {
        std::printf("--gen-runplan requires --out <run/>\n\n");
        printUsage();
        return 2;
    }

    std::ifstream in(osp::win7::pathFromUtf8(planPath), std::ios::binary);
    if (!in)
    {
        std::printf("cannot open plan: %s\n", planPath);
        return 1;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    const osp::config::ParseResult parsed = osp::config::fromJson(text);
    if (!parsed.ok)
    {
        std::printf("plan parse failed: %s\n", parsed.error.c_str());
        return 1;
    }

    osp::runplan::DriveTable drives;
    if (drivesPath != nullptr)
    {
        std::ifstream drivesIn(osp::win7::pathFromUtf8(drivesPath), std::ios::binary);
        if (!drivesIn)
        {
            std::printf("cannot open drives table: %s\n", drivesPath);
            return 1;
        }
        std::string drivesText((std::istreambuf_iterator<char>(drivesIn)), std::istreambuf_iterator<char>());
        drivesIn.close();

        std::string error;
        if (!osp::runplan::parseDriveTable(drivesText, drives, error))
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
    }
    else
    {
        std::string error;
        if (osp::runplan::driveTableFromPlan(text, drives, error))
        {
            std::printf("drives: 取自计划文件内嵌的驱动器表（%zu 个盘符）\n", drives.drives.size());
        }
        else if (!error.empty())
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        else
        {
            // 既没给 --drives 也没内嵌：枚举本机驱动器。
            // 来源会写进 runplan.json，验收脚本据此判断路径解析是否依赖本机。
            drives = osp::runplan::enumerateLocalDrives();
            std::printf("drives: 未提供模拟表，使用本机枚举（%zu 个盘符）\n", drives.drives.size());
        }
    }

    osp::runplan::PlanResult plan = osp::runplan::build(parsed.config, drives);
    if (!plan.ok)
    {
        std::printf("runplan generation failed: %s\n", plan.error.c_str());
        return 1;
    }

    std::error_code ec;
    const std::filesystem::path directory = osp::win7::pathFromUtf8(outDir);
    std::filesystem::create_directories(directory, ec);
    if (ec)
    {
        std::printf("cannot create output directory %s: %s\n", outDir, ec.message().c_str());
        return 1;
    }

    // 记下部署主控（osptd.exe）的摘要：部署端拿自身摘要比对，判断主程序是否被替换。
    // 找不到 osptd.exe 不阻断生成，只告警 —— 生成计划与部署可能不在同一台机器上。
    if (plan.checks.controllerMd5.empty())
    {
        // 发布包里的产物叫 ospt-x64.exe / osptd-x64.exe，不能写死找 osptd.exe：
        // 按主程序文件名推同目录的部署主控名，推出来的不在再退回 osptd.exe。
        const std::filesystem::path self = std::filesystem::path(argv[0]);
        const std::string derivedName = osp::runplan::controllerFileNameFor(toUtf8(self.filename()));
        const std::string candidates[2] = {derivedName, std::string("osptd.exe")};
        std::string md5Error;
        for (const std::string& name : candidates)
        {
            const std::filesystem::path candidate = self.parent_path() / osp::win7::pathFromUtf8(name);
            plan.checks.controllerMd5 = osp::crypto::md5File(osp::win7::toUtf8Path(candidate), md5Error);
            if (!plan.checks.controllerMd5.empty())
            {
                break;
            }
        }
        if (plan.checks.controllerMd5.empty())
        {
            std::printf("warning: 算不出 osptd.exe 的摘要（%s），部署端将跳过主控校验\n", md5Error.c_str());
        }
    }

    std::string error;
    const std::string planJson = osp::runplan::toJson(plan);
    if (!writeTextFile(toUtf8(directory / "runplan.json"), planJson, error))
    {
        std::printf("%s\n", error.c_str());
        return 1;
    }

    std::size_t totalTasks = 0;
    int written = 0;
    for (const osp::runplan::PhasePlan& phase : plan.phases)
    {
        const std::string script = osp::runplan::phaseScript(plan, phase);
        if (!writeTextFile(toUtf8(directory / phase.scriptName), script, error))
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        ++written;
        totalTasks += phase.tasks.size();
        std::printf("  %-16s %zu 个任务\n", phase.scriptName.c_str(), phase.tasks.size());
    }

    for (const std::string& warning : plan.warnings)
    {
        std::printf("warning: %s\n", warning.c_str());
    }

    std::printf("runplan: %s\n", outDir);
    std::printf("  runplan.json + %d 个阶段脚本，共 %zu 个任务\n", written, totalTasks);
    return 0;
}

// ---------------------------------------------------------------- M6：驱动注入

int runInjectDrivers(int argc, char** argv)
{
    const char* image = nullptr;
    const char* driverDir = nullptr;
    const char* srsDir = nullptr;
    const char* mountKey = nullptr;
    const char* reportPath = nullptr;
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

        if (arg == "--inject-drivers")
        {
            continue;
        }
        if (arg == "--image")
        {
            image = value("--image");
        }
        else if (arg == "--driver")
        {
            driverDir = value("--driver");
        }
        else if (arg == "--srs")
        {
            srsDir = value("--srs");
        }
        else if (arg == "--mount-key")
        {
            mountKey = value("--mount-key");
        }
        else if (arg == "--report")
        {
            reportPath = value("--report");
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
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    if (image == nullptr)
    {
        std::printf("--image <挂载点> 是必需的\n\n");
        printUsage();
        return 2;
    }
    if (driverDir == nullptr && srsDir == nullptr)
    {
        std::printf("需要 --driver <目录>（模式 A 标准驱动包）或 --srs <目录>（模式 B SRS 包）\n");
        return 2;
    }
    if (driverDir != nullptr && srsDir != nullptr)
    {
        std::printf("--driver 与 --srs 是两种不同的注入模式，一次只能给一个\n");
        return 2;
    }

    if (driverDir != nullptr)
    {
        const osp::dism::Plan plan = osp::dism::plan(image, driverDir);
        if (!plan.ok)
        {
            std::printf("%s\n", plan.error.c_str());
            return 1;
        }

        // 执行模式下不打印「预览」页脚：--execute 时下一条就真调 dism
        if (!execute)
        {
            std::fputs(osp::dism::dryRunReport(plan).c_str(), stdout);
        }

        if (reportPath != nullptr)
        {
            std::string error;
            if (!writeTextFile(reportPath, osp::dism::toJson(plan), error))
            {
                std::printf("%s\n", error.c_str());
                return 1;
            }
        }

        if (dryRun)
        {
            std::printf("RESULT: DRY-RUN OK  （模式 A，%zu 条 dism 命令）\n", plan.commands.size());
            return 0;
        }
        if (!execute)
        {
            std::printf("\n真实执行会调用 dism 改动挂载点，需要显式加 --execute；"
                        "只想看将做什么请加 --dry-run\n");
            return 2;
        }

        for (const osp::dism::Command& command : plan.commands)
        {
            std::printf("执行: %s\n", command.commandLine.c_str());
            std::uint32_t code = 0;
            std::string error;
            if (!osp::dism::runCommand(command.commandLine, code, error))
            {
                std::printf("%s\n", error.c_str());
                std::printf("RESULT: FAILED\n");
                return 1;
            }
            std::printf("  退出码 %u\n", code);
            if (code != 0)
            {
                std::printf("RESULT: FAILED\n");
                return 1;
            }
        }
        std::printf("RESULT: OK\n");
        return 0;
    }

    const osp::srsinject::Plan plan =
        osp::srsinject::plan(image, srsDir, mountKey != nullptr ? std::string(mountKey) : std::string());
    if (!plan.ok)
    {
        std::printf("%s\n", plan.error.c_str());
        return 1;
    }

    if (!execute)
    {
        std::fputs(osp::srsinject::dryRunReport(plan).c_str(), stdout);
    }

    if (reportPath != nullptr)
    {
        std::string error;
        if (!writeTextFile(reportPath, osp::srsinject::toJson(plan), error))
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
    }

    if (dryRun)
    {
        std::printf(
            "RESULT: DRY-RUN OK  （模式 B，%zu 个 .sys / %zu 个注册表项）\n",
            plan.sysFileCount,
            plan.registryOpCount
        );
        return 0;
    }
    if (!execute)
    {
        std::printf("\n真实执行会挂载并改写目标 SYSTEM hive，需要管理员权限，"
                    "必须显式加 --execute；只想看将做什么请加 --dry-run\n");
        return 2;
    }

    std::vector<std::string> log;
    std::string error;
    const bool done = osp::srsinject::execute(plan, log, error);
    for (const std::string& line : log)
    {
        std::printf("  %s\n", line.c_str());
    }
    if (!done)
    {
        std::printf("%s\n", error.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: OK\n");
    return 0;
}

// ---------------------------------------------------------------- M6：sysprep

int runSysprep(int argc, char** argv)
{
    osp::sysprep::Options options;
    std::string reportPath;
    std::string mirrorPath;
    std::string notifyUrl;
    bool dryRun = false;
    bool execute = false;
    bool force = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        const auto value = [&i, argc, argv](const char* name) -> std::string {
            if (i + 1 >= argc)
            {
                std::printf("%s 需要一个值\n", name);
                return std::string();
            }
            return std::string(argv[++i]);
        };

        if (arg == "--sysprep")
        {
            continue;
        }
        if (arg == "--sequence")
        {
            std::fputs(osp::sysprep::sequenceReport().c_str(), stdout);
            return 0;
        }
        if (arg == "--image")
        {
            options.image = value("--image");
        }
        else if (arg == "--unattend")
        {
            options.unattendPath = value("--unattend");
        }
        else if (arg == "--after")
        {
            options.afterAction = value("--after");
        }
        else if (arg == "--mode")
        {
            options.mode = value("--mode");
        }
        else if (arg == "--report")
        {
            reportPath = value("--report");
        }
        else if (arg == "--dry-run")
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
        else if (arg == "--no-generalize")
        {
            // SC 的「通用(G)」复选框就是这一项：勾上 = /generalize
            options.generalize = false;
        }
        else if (arg == "--mirror")
        {
            // 封装一旦成功，客户机就再也登不进去了（guest ops 失效），
            // 所以结果要能写到宿主可直接读到的地方：VMware 共享文件夹。
            mirrorPath = value("--mirror");
        }
        else if (arg == "--notify")
        {
            // 共享文件夹在部分 guest 上不可写，再给一条 TCP 通道：
            // 把结果 POST 到指定 URL（宿主上起个监听即可）。
            notifyUrl = value("--notify");
            std::string notifyError;
            if (!osp::sysprep::validateNotifyUrl(notifyUrl, notifyError))
            {
                std::printf("%s\n", notifyError.c_str());
                return 2;
            }
        }
        else if (arg == "--audit")
        {
            // /audit 而不是 /oobe：进审核模式，Administrator 仍可登录，
            // 便于封装后回到 guest 里核对 Sysprep_succeeded.tag 与 setuperr.log。
            options.oobe = false;
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    if (!options.afterAction.empty() && options.afterAction != "quit" && options.afterAction != "reboot" &&
        options.afterAction != "shutdown")
    {
        std::printf("--after 只接受 quit / reboot / shutdown，收到 %s\n", options.afterAction.c_str());
        return 2;
    }

    const osp::sysprep::Report report = osp::sysprep::plan(options);
    if (!report.error.empty())
    {
        std::printf("%s\n", report.error.c_str());
        return 1;
    }

    if (!execute)
    {
        std::fputs(osp::sysprep::dryRunReport(report).c_str(), stdout);
    }

    if (!reportPath.empty())
    {
        std::string writeError;
        if (!writeTextFile(reportPath, osp::sysprep::toJson(report), writeError))
        {
            std::printf("%s\n", writeError.c_str());
            return 1;
        }
    }

    // 镜像写出：dry-run 也写，这样可以在真正封装前先证明通道可用
    // （封装成功后客户机无法登录，共享文件夹是唯一能带出证据的路）
    const auto writeMirror = [&mirrorPath](const std::string& text) {
        if (mirrorPath.empty())
        {
            return;
        }
        std::string dir = mirrorPath;
        while (dir.size() > 1 && (dir.back() == '\\' || dir.back() == '/'))
        {
            dir.pop_back();
        }
        const std::string path = dir + "\\ospt_sysprep_result.json";
        std::string writeError;
        if (!writeTextFile(path, text, writeError))
        {
            std::printf("镜像失败（%s）：%s\n", path.c_str(), writeError.c_str());
        }
        else
        {
            std::printf("结果已镜像到 %s\n", path.c_str());
        }
    };

    if (dryRun)
    {
        writeMirror(osp::sysprep::toJson(report));
        std::printf("RESULT: DRY-RUN OK  （命令行 %zu 个参数）\n", report.parameters.size());
        return 0;
    }
    if (!execute)
    {
        std::printf("\n真实执行会立即封装本机（不可逆）并关机/重启，必须显式加 --execute；"
                    "只想看将做什么请加 --dry-run\n");
        return 2;
    }
    if (!report.programExists)
    {
        std::printf("找不到 sysprep.exe: %s，无法执行\n", report.program.c_str());
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    if (!report.blockers.empty())
    {
        std::printf("存在阻塞项，拒绝执行：\n");
        for (const std::string& blocker : report.blockers)
        {
            std::printf("  - %s\n", blocker.c_str());
        }
        std::printf("RESULT: FAILED\n");
        return 1;
    }

    std::printf("执行: %s\n", report.commandLine.c_str());
    const osp::sysprep::RunResult outcome = osp::sysprep::run(report, options, force);
    if (!outcome.error.empty())
    {
        std::printf("%s\n", outcome.error.c_str());
    }
    for (const std::string& note : outcome.notes)
    {
        std::printf("  %s\n", note.c_str());
    }
    if (outcome.attempted)
    {
        std::printf("退出码 %lu，耗时 %lld 秒\n", outcome.exitCode, outcome.elapsedMs / 1000);
        std::printf(
            "成功标记 %s: %s\n", outcome.successTag.c_str(), outcome.successTagExists ? "存在" : "不存在"
        );
        if (!outcome.setuperrTail.empty())
        {
            std::printf("setuperr.log 末 %zu 行:\n", outcome.setuperrTail.size());
            for (const std::string& line : outcome.setuperrTail)
            {
                std::printf("  | %s\n", line.c_str());
            }
        }
        else if (!outcome.setupactTail.empty())
        {
            std::printf("setuperr.log 为空，setupact.log 末 %zu 行:\n", outcome.setupactTail.size());
            for (const std::string& line : outcome.setupactTail)
            {
                std::printf("  | %s\n", line.c_str());
            }
        }
    }
    std::printf("RESULT: %s\n", outcome.ok ? "OK" : "FAILED");

    // 没有 shell 的 guest 里 stdout 抓不到，所以结果也要能落盘
    if (!reportPath.empty())
    {
        std::string writeError;
        const std::string path = reportPath + ".run.json";
        if (!writeTextFile(path, osp::sysprep::runResultJson(outcome), writeError))
        {
            std::printf("%s\n", writeError.c_str());
        }
    }

    // 镜像到宿主能读到的地方（通常是 VMware 共享文件夹）。
    // sysprep 成功后客户机无法再登录，这是唯一能带出的证据通道。
    writeMirror(osp::sysprep::runResultJson(outcome));

    // TCP 通道：封装成功后就地 POST 出去，宿主侧起个监听即可收到。
    // 用系统自带 curl.exe，避免自己实现 HTTP。
    if (!notifyUrl.empty())
    {
        // 载荷先落到 %TEMP% 下由系统生成的唯一文件（GetTempFileName 原子占位，
        // 避免固定文件名被预置/符号链接抢跑，并把带凭据信息的结果留在固定位置）；
        // curl 用 --data-binary @file 读。无论写盘或发送成败，退出前都删掉这个临时文件。
        std::wstring tempDir(MAX_PATH + 1, L'\0');
        const DWORD tempLength = ::GetTempPathW(static_cast<DWORD>(tempDir.size()), tempDir.data());
        std::wstring tempFile(MAX_PATH + 1, L'\0');
        const DWORD tempFileLength = tempLength == 0 || tempLength >= tempDir.size()
            ? 0
            : ::GetTempFileNameW(tempDir.c_str(), L"osp", 0, tempFile.data());
        if (tempFileLength == 0)
        {
            std::printf("notify 临时载荷文件创建失败：GetLastError=%lu\n", ::GetLastError());
        }
        else
        {
            tempFile.resize(tempFileLength);
            const std::string payloadPath = toUtf8(std::filesystem::path(tempFile));
            std::string writeError;
            if (!writeTextFile(payloadPath, osp::sysprep::runResultJson(outcome), writeError))
            {
                std::printf("notify 载荷写盘失败：%s\n", writeError.c_str());
            }
            else
            {
                // --disable 忽略用户目录里的 .curlrc（防止被注入默认参数），
                // --globoff 关掉 URL 的 []/{} 通配，-- 明确终止选项，URL 只能当位置参数。
                const std::string curl = quoteCrtArg("C:\\Windows\\System32\\curl.exe") +
                    " --disable --silent --show-error --globoff --max-time 20"
                    " --output NUL --request POST --header " +
                    quoteCrtArg("Content-Type: application/json") + " --data-binary " +
                    quoteCrtArg("@" + payloadPath) + " -- " + quoteCrtArg(notifyUrl);
                std::uint32_t code = 0;
                std::string runError;
                if (!osp::dism::runCommand(curl, code, runError))
                {
                    std::printf("notify 失败：%s\n", runError.c_str());
                }
                else
                {
                    std::printf("notify 已发送（curl 退出码 %u）\n", code);
                }
            }
            if (::DeleteFileW(tempFile.c_str()) == 0)
            {
                std::printf("notify 临时载荷清理失败：GetLastError=%lu\n", ::GetLastError());
            }
        }
    }

    if (outcome.ok)
    {
        // sysprep 固定 /quit 返回（结果已打印，报告与镜像也落盘），现在按 --after
        // 自己关机/重启；不给 --after 时默认 shutdown，与 sysprep::plan 的默认一致。
        const std::string after = options.afterAction.empty() ? "shutdown" : options.afterAction;
        if (after == "shutdown" || after == "reboot")
        {
            std::printf("封装完成，按配置执行%s\n", after == "reboot" ? "重启" : "关机");
            std::fflush(stdout);
            std::string powerError;
            if (!osp::sysprep::performAfterAction(after, powerError))
            {
                std::printf("电源动作失败：%s\n", powerError.c_str());
                std::fflush(stdout);
            }
        }
    }
    return outcome.ok ? 0 : 1;
}

// ---------------------------------------------------------------- M7a：UI 冒烟测试

int runUi(int argc, char** argv)
{
    // 不声明 DPI 感知时系统会把整个窗口按位图拉伸，高分屏上文字发虚。
    // Vista/Win7 起就有这个 API，且必须在创建任何窗口之前调。
    ::SetProcessDPIAware();

    std::string configPath;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--ui")
        {
            continue;
        }
        if (arg == "--config")
        {
            if (i + 1 >= argc)
            {
                std::printf("--config 需要一个值\n");
                return 2;
            }
            configPath = argv[++i];
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    std::printf("OpenSysprepTool %s 配置界面\n", osp::versionString());
    if (!configPath.empty())
    {
        std::printf("启动时载入：%s\n", configPath.c_str());
    }
    std::printf("关掉窗口即退出。\n");
    return osp::ui::runApplication(configPath);
}

// --deploy-smoke-test <planDir>
//
// 端到端把「界面拉起 osptd 并读回进度」这条路走一遍（不依赖点界面上任何按钮）：
// 用真正的 DeployRunner 起真正的 osptd，统计收到多少条进度事件、最终结论是什么。
// 这是运行页那条链路的唯一可自动化验收方式 —— 界面本身在 CI 里点不了。
int runDeploySmokeTest(int argc, char** argv)
{
    const char* planDir = nullptr;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--deploy-smoke-test")
        {
            continue;
        }
        if (arg == "--plan" && i + 1 < argc)
        {
            planDir = argv[++i];
            continue;
        }
    }
    if (planDir == nullptr)
    {
        std::printf("--deploy-smoke-test requires --plan <run/>\n\n");
        return 2;
    }

    // osptd 与本程序同目录（发布包布局）
    wchar_t self[MAX_PATH] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        std::printf("FAIL 取不到自身路径\n");
        return 1;
    }
    std::wstring selfPath(self, length);
    const std::size_t slash = selfPath.find_last_of(L"\\/");
    const std::wstring osptdPath =
        (slash == std::wstring::npos ? std::wstring() : selfPath.substr(0, slash + 1)) + L"osptd.exe";

    osp::ui::DeployRunner runner;
    int progressEvents = 0;
    int taskStarts = 0;
    int taskFinishes = 0;
    int resultEvents = 0;
    bool sawFinalResult = false;

    runner.setProgressCallback([&](const osp::deploy::ProgressEvent& event) {
        ++progressEvents;
        if (event.event == "taskStart")
        {
            ++taskStarts;
        }
        else if (event.event == "taskFinish")
        {
            ++taskFinishes;
        }
        else if (event.event == "result")
        {
            ++resultEvents;
            sawFinalResult = true;
        }
    });

    osp::ui::DeployRunSummary summary;
    bool finished = false;
    runner.setFinishCallback([&](const osp::ui::DeployRunSummary& value) {
        summary = value;
        finished = true;
    });

    std::string error;
    if (!runner.start(osp::win7::toUtf8Path(osptdPath), planDir, error))
    {
        std::printf("FAIL 启动 osptd 失败：%s\n", error.c_str());
        return 1;
    }
    runner.wait(120000);

    const bool started = summary.started;
    std::printf(
        "  started=%d exitCode=%d ok=%d events=%d\n",
        started ? 1 : 0,
        summary.exitCode,
        summary.ok ? 1 : 0,
        progressEvents
    );
    std::printf(
        "  taskStart=%d taskFinish=%d result=%d 完成回调=%d\n",
        taskStarts,
        taskFinishes,
        resultEvents,
        finished ? 1 : 0
    );

    const bool pass = started && finished && sawFinalResult && taskStarts > 0 && taskFinishes == taskStarts &&
        summary.ok && summary.exitCode == 0;
    if (!pass)
    {
        std::printf("  失败原因：%s\n", summary.error.c_str());
        if (!summary.tail.empty())
        {
            std::printf("  osptd 输出尾部：\n%s", summary.tail.c_str());
        }
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: SMOKE-OK（%d 个任务全部完成，%d 条进度事件）\n", summary.executed, progressEvents);
    return 0;
}

int runUiSmokeTest(int argc, char** argv)
{
    bool visible = false;
    const char* reportPath = nullptr;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--ui-smoke-test")
        {
            continue;
        }
        if (arg == "--visible")
        {
            visible = true;
        }
        else if (arg == "--report")
        {
            if (i + 1 >= argc)
            {
                std::printf("--report 需要一个值\n");
                return 2;
            }
            reportPath = argv[++i];
        }
        else
        {
            std::printf("unknown option: %s\n\n", argv[i]);
            printUsage();
            return 2;
        }
    }

    const osp::ui::SmokeResult result = osp::ui::runSmokeTest(visible);
    std::fputs(osp::ui::smokeReport(result).c_str(), stdout);

    if (reportPath != nullptr)
    {
        std::string error;
        if (!writeTextFile(reportPath, osp::ui::smokeJson(result), error))
        {
            std::printf("%s\n", error.c_str());
            return 1;
        }
    }

    // 无头环境显式跳过：不算失败，但必须把原因印出来（宪章 §9.7 M7）
    if (result.skipped)
    {
        std::printf("跳过的原因：%s\n", result.skipReason.c_str());
        return 0;
    }
    return result.ok ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    // Windows 的 argv 是 ANSI 编码：中文路径在非中文代码页的系统上会变成 '?'。
    // 换成从 GetCommandLineW 取的 UTF-8 版本，后面所有逻辑（含提权重启时的参数重建）
    // 都按 UTF-8 处理。
    std::vector<std::string> utf8Args = osp::win7::utf8CommandLineArguments();
    std::vector<char*> utf8Argv;
    utf8Argv.reserve(utf8Args.size());
    for (std::string& item : utf8Args)
    {
        utf8Argv.push_back(item.data());
    }
    if (!utf8Argv.empty())
    {
        argc = static_cast<int>(utf8Argv.size());
        argv = utf8Argv.data();
    }

    // 无参数 / --ui：只显示界面；--console：显式要求保留命令行窗口。
    const bool wantsConsole = argc >= 2 && std::strcmp(argv[1], "--console") == 0;
    const bool wantsUi = argc < 2 || std::strcmp(argv[1], "--ui") == 0 ||
        (wantsConsole && argc >= 3 && std::strcmp(argv[2], "--ui") == 0);

    // 界面与需要管理员的操作在 main 开头自动提权；dry-run 与明确的只读开关不提权。
    bool dryRun = false;
    bool noElevate = false;
    for (int i = 2; i < argc; ++i)
    {
        dryRun = dryRun || std::strcmp(argv[i], "--dry-run") == 0;
        noElevate = noElevate || std::strcmp(argv[i], "--no-elevate") == 0;
    }
    const bool operation = argc >= 2 &&
        (std::strcmp(argv[1], "--inject-drivers") == 0 || std::strcmp(argv[1], "--sysprep") == 0 ||
         std::strcmp(argv[1], "--pack") == 0 || std::strcmp(argv[1], "--adjust-drivers") == 0 ||
         std::strcmp(argv[1], "--hotfix") == 0 || std::strcmp(argv[1], "--execute") == 0);
    const bool prepareOperation = argc >= 2 &&
        (std::strcmp(argv[1], "--prepare") == 0 || std::strcmp(argv[1], "--rollback") == 0 ||
         std::strcmp(argv[1], "--repair") == 0);
    bool wantsExecute = false;
    for (int i = 2; i < argc; ++i)
    {
        wantsExecute = wantsExecute || std::strcmp(argv[i], "--execute") == 0;
    }
    // 体检（--checkup）与工序取证的 --execute 也走提权：它们读的是 ACL 只给 SYSTEM 的东西
    // （计划任务库、SecurePipeServers\winreg、卷脏位），不提权就只能报「无法判定」。
    // 实测（Win10 19045 客机）：不提权时 3 项未检查，SYSTEM 下三项全部判定得出。
    // --ui-shot / --ui-smoke-test 刻意不在这一档：它们要在 CI 的非提权步骤里跑，
    // 而且冒烟本身要覆盖「读不到就如实报」那条路。
    const bool readOnlyWantsAdmin = argc >= 2 &&
        (std::strcmp(argv[1], "--checkup") == 0 ||
         (std::strcmp(argv[1], "--stage-check") == 0 && wantsExecute));

    // --prepare / --rollback 只有 --execute 才需要管理员；--dry-run 与只打印计划不提权。
    const bool needsAdmin = !noElevate &&
        (wantsUi || (operation && !dryRun) || (prepareOperation && wantsExecute && !dryRun) ||
         readOnlyWantsAdmin);

    if (needsAdmin)
    {
        const int elevatedExit = relaunchElevatedAndWait(argc, argv);
        if (elevatedExit == -2)
        {
            // 只读命令提不上去就降级继续跑，而不是整条命令失败：
            // 体检报告里能判定的项照样有值，判不了的会逐条标「未检查」并带一句警告。
            // 界面与真正改系统的操作没有这个降级 —— 它们不提权就做不了事，硬失败才诚实。
            if (!readOnlyWantsAdmin || wantsUi)
            {
                std::fprintf(stderr, "需要管理员权限：用户拒绝了 UAC 提权，或系统不允许提权\n");
                return 1;
            }
            std::fprintf(
                stderr,
                "提权失败（UAC 被拒或在非交互会话里）：本次以普通权限继续，"
                "ACL 受限的体检项会如实标注为「无法判定」\n"
            );
        }
        else if (elevatedExit >= 0)
        {
            return elevatedExit;
        }
    }

    // --no-elevate 只对 main 有意义，摘掉再往下发，否则每个子命令的解析器都要认识它。
    if (noElevate && argc > 1)
    {
        int write = 1;
        for (int i = 1; i < argc; ++i)
        {
            if (std::strcmp(argv[i], "--no-elevate") != 0)
            {
                argv[write++] = argv[i];
            }
        }
        argc = write;
    }

    // ospt.exe 是 GUI 子系统：正常启动不会新建命令行窗口。
    // CLI 开关若 stdout 已被管道/文件接住则直接写；否则挂回父控制台。
    // 双击启动时没有父控制台，输出自然丢弃，不会弹出黑框。
    attachParentConsoleIfNeeded(wantsConsole);

    if (wantsConsole && argc >= 3 && std::strcmp(argv[2], "--ui") == 0)
    {
        return runUi(argc - 1, argv + 1);
    }

    if (wantsConsole && argc >= 3)
    {
        return main(argc - 1, argv + 1);
    }

    if (wantsConsole)
    {
        printUsage();
        std::printf("\n--console：按回车关闭命令行窗口\n");
        (void)std::getchar();
        return 0;
    }

    // 不带参数 = 打开配置界面（双击 exe 就能用）
    if (argc < 2)
    {
        return runUi(argc, argv);
    }

    const char* arg = argv[1];

    if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0 || std::strcmp(arg, "/?") == 0)
    {
        printUsage();
        return 0;
    }

    if (std::strcmp(arg, "--ui") == 0)
    {
        return runUi(argc, argv);
    }

    if (std::strcmp(arg, "--selftest") == 0)
    {
        return runSelftest();
    }

    if (std::strcmp(arg, "--checkup") == 0)
    {
        return runCheckup(argc, argv);
    }

    if (std::strcmp(arg, "--oem-detect") == 0)
    {
        return osp::host::runOemDetect(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--import-oem") == 0)
    {
        return osp::host::runImportOem(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--import-sc") == 0)
    {
        return osp::host::runImportSc(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--hotfix") == 0)
    {
        return osp::host::runHotfix(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--repair") == 0)
    {
        return osp::host::runRepair(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--gen-unattend") == 0)
    {
        return runGenUnattend(argc, argv);
    }

    if (std::strcmp(arg, "--gen-runplan") == 0)
    {
        return runGenRunplan(argc, argv);
    }

    if (std::strcmp(arg, "--inject-drivers") == 0)
    {
        return runInjectDrivers(argc, argv);
    }

    if (std::strcmp(arg, "--sysprep") == 0)
    {
        return runSysprep(argc, argv);
    }

    if (std::strcmp(arg, "--pack") == 0)
    {
        return osp::host::runPackCommandLine(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--adjust-drivers") == 0)
    {
        return osp::host::runAdjustDriversCommandLine(argc, argv);
    }

    if (std::strcmp(arg, "--device-inventory") == 0)
    {
        return osp::host::runDeviceInventory(argc, argv);
    }

    if (std::strcmp(arg, "--gates") == 0)
    {
        // 闸门工序（1/3/6/9）的现场取证：SC 那几个 XP 时代动作在现代系统上还成不成立
        std::fputs(osp::stepprobe::gateReport().c_str(), stdout);
        return 0;
    }

    if (std::strcmp(arg, "--oem-preview") == 0)
    {
        // OEM 页「预览」的正文：弹窗点不动，命令行里看同一份文本
        return osp::host::runOemPreview(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--oem-logo") == 0)
    {
        // 厂商图片落到哪：按目标系统代次算，直接跑就能看到结果（默认不写注册表）
        return osp::host::runOemLogo(argc, argv);
    }

    if (std::strcmp(arg, "--stage-check") == 0)
    {
        // 工序 1/3/5/6/9 的等价实现：默认只读预览，--execute 才真写
        return osp::host::runStageCheck(argc, argv);
    }

    if (std::strcmp(arg, "--prepare") == 0)
    {
        return osp::host::runPrepareCommandLine(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--rollback") == 0)
    {
        return osp::host::runRollbackCommandLine(argc - 1, argv + 1);
    }

    if (std::strcmp(arg, "--prepare-selftest") == 0)
    {
        return osp::host::runPrepareSelfTest();
    }

    if (std::strcmp(arg, "--deploy-smoke-test") == 0)
    {
        return runDeploySmokeTest(argc, argv);
    }

    if (std::strcmp(arg, "--ui-shot-theme") == 0)
    {
        if (argc < 3)
        {
            std::fprintf(stderr, "--ui-shot-theme 需要一个路径前缀，例如 build/ui/page\n");
            return 2;
        }
        ::SetProcessDPIAware();
        return osp::ui::capturePagesToFiles(argv[2], true);
    }

    if (std::strcmp(arg, "--ui-shot") == 0)
    {
        if (argc < 3)
        {
            std::fprintf(stderr, "--ui-shot 需要一个路径前缀，例如 build/ui/page\n");
            return 2;
        }
        ::SetProcessDPIAware();
        return osp::ui::capturePagesToFiles(argv[2], false);
    }

    if (std::strcmp(arg, "--ui-tmffun-shot") == 0)
    {
        if (argc < 3)
        {
            std::fprintf(stderr, "--ui-tmffun-shot 需要 BMP 路径\n");
            return 2;
        }
        ::SetProcessDPIAware();
        return osp::ui::captureTmffunShot(argv[2], argc > 3 ? std::atoi(argv[3]) : 0);
    }

    if (std::strcmp(arg, "--ui-smoke-test") == 0)
    {
        return runUiSmokeTest(argc, argv);
    }

    if (std::strcmp(arg, "--version") == 0)
    {
        printVersion();
        return 0;
    }

    std::printf("unknown option: %s\n\n", arg);
    printUsage();
    return 2;
}
