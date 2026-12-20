// M6：sysprep 编排的单元测试

#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "core/sysprep.hpp"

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

// 只带 PE 头的最小内核文件，够读 MajorOperatingSystemVersion
void craftKernel(const std::filesystem::path& path, std::uint16_t major, std::uint16_t minor)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);

    std::vector<unsigned char> data(0x200, 0);
    data[0] = 'M';
    data[1] = 'Z';
    data[0x3C] = 0x80;
    data[0x80] = 'P';
    data[0x81] = 'E';
    const std::size_t opt = 0x80 + 24;
    data[opt] = 0x0B;
    data[opt + 1] = 0x02; // PE32+
    data[opt + 40] = static_cast<unsigned char>(major & 0xFF);
    data[opt + 41] = static_cast<unsigned char>(major >> 8);
    data[opt + 42] = static_cast<unsigned char>(minor & 0xFF);
    data[opt + 43] = static_cast<unsigned char>(minor >> 8);

    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

} // namespace

TEST_CASE("命令行按微软文档的语法行拼装")
{
    sysprep::Options options;
    options.afterAction = "shutdown";
    options.unattendPath = "D:\\out\\unattend.xml";

    const std::string line =
        sysprep::buildCommandLine(options, "C:\\Windows\\System32\\Sysprep\\sysprep.exe");

    CHECK(line.find("\"C:\\Windows\\System32\\Sysprep\\sysprep.exe\"") == 0);
    CHECK(line.find("/generalize") != std::string::npos);
    CHECK(line.find("/oobe") != std::string::npos);
    // 不管 afterAction 填什么，sysprep 一律 /quit：收尾（报告、退出码）写完后
    // 由本工具自己关机/重启，不让 sysprep 直接 /shutdown 把进程掐断。
    CHECK(line.find("/quit") != std::string::npos);
    CHECK(line.find("/shutdown") == std::string::npos);
    CHECK(line.find("/reboot") == std::string::npos);
    CHECK(line.find("/quiet") != std::string::npos);
    CHECK(line.find("/unattend:\"D:\\out\\unattend.xml\"") != std::string::npos);
    // 顺序：generalize -> oobe -> /quit -> quiet -> unattend
    CHECK(line.find("/generalize") < line.find("/oobe"));
    CHECK(line.find("/oobe") < line.find("/quit"));
    CHECK(line.find("/quit") < line.find("/quiet"));
    CHECK(line.find("/quiet") < line.find("/unattend:"));
}

TEST_CASE("三种封装后动作都固定 /quit，不再交给 sysprep 关机或重启")
{
    const std::string program = "sysprep.exe";

    sysprep::Options reboot;
    reboot.afterAction = "reboot";
    const std::string rebootLine = sysprep::buildCommandLine(reboot, program);
    CHECK(rebootLine.find("/quit") != std::string::npos);
    CHECK(rebootLine.find("/reboot") == std::string::npos);

    sysprep::Options quit;
    quit.afterAction = "quit";
    CHECK(sysprep::buildCommandLine(quit, program).find("/quit") != std::string::npos);

    sysprep::Options shutdown;
    shutdown.afterAction = "shutdown";
    const std::string shutdownLine = sysprep::buildCommandLine(shutdown, program);
    CHECK(shutdownLine.find("/quit") != std::string::npos);
    CHECK(shutdownLine.find("/shutdown") == std::string::npos);

    // 审计模式用 /audit，与 /oobe 互斥
    sysprep::Options audit;
    audit.oobe = false;
    const std::string auditLine = sysprep::buildCommandLine(audit, program);
    CHECK(auditLine.find("/audit") != std::string::npos);
    CHECK(auditLine.find("/oobe") == std::string::npos);
}

TEST_CASE("命令行与步骤必须基于同一份默认值，不能自相矛盾")
{
    // 不给 afterAction 时默认是关机；步骤文案必须说关机，而不是「停留在当前界面」
    const sysprep::Options options;
    const sysprep::Report report = sysprep::plan(options);

    CHECK(report.error.empty());
    CHECK(report.commandLine.find("/quit") != std::string::npos);

    bool sawShutdownStep = false;
    bool sawQuitStep = false;
    for (const std::string& step : report.steps)
    {
        if (step.find("关机") != std::string::npos)
        {
            sawShutdownStep = true;
        }
        if (step.find("停留在当前界面") != std::string::npos)
        {
            sawQuitStep = true;
        }
    }
    CHECK(sawShutdownStep);
    CHECK_FALSE(sawQuitStep);
}

TEST_CASE("参数逐条列出，便于与文档核对")
{
    sysprep::Options options;
    options.afterAction = "reboot";
    const sysprep::Report report = sysprep::plan(options);

    REQUIRE(report.parameters.size() >= 5);
    CHECK(report.parameters[0].front() == '"'); // 程序路径带引号
    CHECK(
        std::find(report.parameters.begin(), report.parameters.end(), "/generalize") !=
        report.parameters.end()
    );
    CHECK(std::find(report.parameters.begin(), report.parameters.end(), "/oobe") != report.parameters.end());
    CHECK(std::find(report.parameters.begin(), report.parameters.end(), "/quit") != report.parameters.end());
}

TEST_CASE("封装后动作只认 shutdown / reboot 才动电源")
{
    std::string error;
    // quit / stay / 空 不得触发任何电源动作（真跑会关机，所以只能验“不动作”这几支）
    CHECK(sysprep::performAfterAction("quit", error));
    CHECK(sysprep::performAfterAction("stay", error));
    CHECK(sysprep::performAfterAction("", error));
}

TEST_CASE("没有 --image 时不判定 SHA-2 支持，而不是笼统说「否」")
{
    const sysprep::Sha2Check sha2 = sysprep::checkSha2Support("");

    CHECK_FALSE(sha2.checked);
    CHECK_FALSE(sha2.ok);
    CHECK(sha2.note.find("KB4474419") != std::string::npos);
}

TEST_CASE("离线读到 6.1 且存在 KB4474419 时判定为具备 SHA-2 支持")
{
    const std::filesystem::path root = makeTempDir("osp-sysprep-win7");
    craftKernel(root / "Windows" / "System32" / "ntoskrnl.exe", 6, 1);

    std::error_code ec;
    std::filesystem::create_directories(root / "Windows" / "servicing" / "Packages", ec);
    std::ofstream(
        root / "Windows" / "servicing" / "Packages" /
        "Package_for_KB4474419~31bf3856ad364e35~amd64~~6.1.1.2.mum"
    ) << "stub";

    const sysprep::Sha2Check sha2 = sysprep::checkSha2Support(pathUtf8(root));

    CHECK(sha2.checked);
    CHECK(sha2.targetIsWindows7);
    CHECK(sha2.targetOsVersion == "6.1");
    CHECK(sha2.packageFound);
    CHECK(sha2.ok);
}

TEST_CASE("离线读到 6.1 但缺 KB4474419 时判定为不具备，并给出原因")
{
    const std::filesystem::path root = makeTempDir("osp-sysprep-win7-nopatch");
    craftKernel(root / "Windows" / "System32" / "ntoskrnl.exe", 6, 1);
    std::error_code ec;
    std::filesystem::create_directories(root / "Windows" / "servicing" / "Packages", ec);

    const sysprep::Sha2Check sha2 = sysprep::checkSha2Support(pathUtf8(root));

    CHECK(sha2.checked);
    CHECK(sha2.targetIsWindows7);
    CHECK_FALSE(sha2.packageFound);
    CHECK_FALSE(sha2.ok);
    CHECK(sha2.note.find("KB4474419") != std::string::npos);
}

TEST_CASE("目标不是 Win7 系时不需要 KB4474419")
{
    const std::filesystem::path root = makeTempDir("osp-sysprep-win10");
    craftKernel(root / "Windows" / "System32" / "ntoskrnl.exe", 10, 0);
    std::error_code ec;
    std::filesystem::create_directories(root / "Windows" / "servicing" / "Packages", ec);

    const sysprep::Sha2Check sha2 = sysprep::checkSha2Support(pathUtf8(root));

    CHECK(sha2.checked);
    CHECK_FALSE(sha2.targetIsWindows7);
    CHECK(sha2.targetOsVersion == "10.0");
    CHECK(sha2.ok); // 自带 SHA-2 支持
    CHECK(sha2.note.find("不需要") != std::string::npos);
}

TEST_CASE("映像未挂载时不瞎猜")
{
    const std::filesystem::path root = makeTempDir("osp-sysprep-nomount");

    const sysprep::Sha2Check sha2 = sysprep::checkSha2Support(pathUtf8(root));

    CHECK_FALSE(sha2.checked);
    CHECK_FALSE(sha2.ok);
    CHECK(sha2.note.find("找不到") != std::string::npos);
}

TEST_CASE("sysprep: critical checkup items become blockers")
{
    osp::sysprep::Options options;
    options.afterAction = "quit";

    osp::sysinfo::Check pending;
    pending.id = "pendingServicing";
    pending.severity = "critical";
    pending.detected = true;
    pending.title = "待处理的服务操作";
    pending.message = "系统里有挂起的更新";
    pending.resolution = "先重启";

    osp::sysinfo::Check clean;
    clean.id = "bitlocker";
    clean.severity = "critical";
    clean.detected = false;
    clean.title = "BitLocker 加密状态";

    osp::sysinfo::Check warning;
    warning.id = "domainJoin";
    warning.severity = "warning";
    warning.detected = true;
    warning.title = "已加入域";

    const auto report = osp::sysprep::plan(options, {pending, clean, warning});
    REQUIRE(report.blockers.size() == 1);
    CHECK(report.blockers.front().find("待处理的服务操作") != std::string::npos);
    CHECK(report.blockers.front().find("先重启") != std::string::npos);
    CHECK(report.checks.size() == 3);

    // 干净机器上没有 critical 命中，就不该有阻塞项
    const auto cleanReport = osp::sysprep::plan(options, {clean, warning});
    CHECK(cleanReport.blockers.empty());
}

TEST_CASE("sysprep: dry-run report prints blockers when present")
{
    osp::sysprep::Options options;
    options.afterAction = "quit";

    osp::sysinfo::Check pending;
    pending.id = "pendingServicing";
    pending.severity = "critical";
    pending.detected = true;
    pending.title = "待处理的服务操作";
    pending.message = "系统里有挂起的更新";
    pending.resolution = "先重启";

    const auto report = osp::sysprep::plan(options, {pending});
    const std::string text = osp::sysprep::dryRunReport(report);
    CHECK(text.find("阻塞项（真实执行前必须先解决）") != std::string::npos);
    CHECK(text.find("待处理的服务操作") != std::string::npos);

    const std::string json = osp::sysprep::toJson(report);
    CHECK(json.find("\"checks\"") != std::string::npos);
    CHECK(json.find("pendingServicing") != std::string::npos);
}

// ---- 工序 8：真实执行通道（结果判定以文件证据为准） ----

TEST_CASE("sysprep: success tag and setuperr paths follow SC's layout")
{
    const std::string tag = osp::sysprep::successTagPath("D:\\Win");
    CHECK(tag == "D:\\Win\\System32\\Sysprep\\Sysprep_succeeded.tag");

    // 尾部反斜杠不能变成双写
    const std::string err = osp::sysprep::setupErrLogPath("D:\\Win\\");
    CHECK(err == "D:\\Win\\System32\\Sysprep\\panther\\setuperr.log");
}

TEST_CASE("sysprep: readTail keeps only the last N lines")
{
    const std::filesystem::path dir = makeTempDir("ospt-sysprep-tail");
    const std::filesystem::path log = dir / "setuperr.log";
    {
        std::ofstream out(log, std::ios::binary);
        for (int i = 1; i <= 50; ++i)
        {
            out << "line-" << i << "\r\n";
        }
    }

    const auto tail = osp::sysprep::readTail(pathUtf8(log), 5);
    REQUIRE(tail.size() == 5);
    CHECK(tail.front() == "line-46");
    CHECK(tail.back() == "line-50");

    // 文件不存在 -> 空，不抛
    CHECK(osp::sysprep::readTail(pathUtf8(dir / "nope.log"), 5).empty());
    CHECK(osp::sysprep::readTail(pathUtf8(log), 0).empty());
}

TEST_CASE("sysprep: run refuses to start when the plan has blockers")
{
    osp::sysinfo::Check pending;
    pending.id = "pendingServicing";
    pending.severity = "critical";
    pending.detected = true;
    pending.title = "待处理的服务操作";
    pending.message = "系统里有挂起的更新";

    osp::sysprep::Options options;
    options.afterAction = "quit";
    const auto report = osp::sysprep::plan(options, {pending});
    REQUIRE(!report.blockers.empty());

    const auto outcome = osp::sysprep::run(report, options, /*force=*/false);
    CHECK(outcome.blocked);
    CHECK_FALSE(outcome.attempted);
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.error.find("阻塞") != std::string::npos);
}

TEST_CASE("sysprep: run refuses a plan that never became valid")
{
    osp::sysprep::Report report;
    report.ok = false;
    report.error = "找不到 sysprep.exe";

    osp::sysprep::Options options;
    const auto outcome = osp::sysprep::run(report, options);
    CHECK(outcome.blocked);
    CHECK_FALSE(outcome.attempted);
    CHECK_FALSE(outcome.ok);
}

// ---- 工序序列：13 步，与 docs/SC行为对照.md 第一节逐行对齐 ----

TEST_CASE("sysprep: sequence has the 13 SC steps in SC's order")
{
    const auto steps = osp::sysprep::sequence();
    REQUIRE(steps.size() == 13);

    // 序号必须 1..13 连续，顺序表才可信
    for (std::size_t i = 0; i < steps.size(); ++i)
    {
        CHECK(steps[i].index == static_cast<int>(i + 1));
    }

    CHECK(steps.front().id == "changeHdc");
    CHECK(steps.back().id == "clearJunkFiles");

    // 工序 8 必须是 sysprep 本身
    CHECK(steps[7].id == "runSysprep");
    CHECK(steps[7].scWord == "RunSysprep");
    CHECK(steps[7].status == "done");

    // 1/3/9 现在是「等价实现 + 与 SC 的差异说明」：说明必须留在表里，
    // 否则下一个人会以为我们真的照 SC 去改了 IDE 模式或删了 HAL 键。
    CHECK(!steps[0].gate.empty()); // changeHdc
    CHECK(!steps[2].gate.empty()); // changeStandardPc
    CHECK(!steps[8].gate.empty()); // setHal
    CHECK(steps[8].status == "done");
    // 等价实现的关键词必须在说明里：CDD 兜底、不删键
    const bool cddNamed = steps[0].gate.find("CriticalDeviceDatabase") != std::string::npos ||
        steps[0].gate.find("临界设备库") != std::string::npos;
    CHECK(cddNamed);
    CHECK(steps[8].gate.find("不删") != std::string::npos);
}

TEST_CASE("sysprep: sequence report lists every step with its SC word")
{
    const std::string text = osp::sysprep::sequenceReport();
    CHECK(text.find("13 步") != std::string::npos);
    CHECK(text.find("HdcChangeing") != std::string::npos);
    CHECK(text.find("RunSysprep") != std::string::npos);
    CHECK(text.find("ClearJunkfiles") != std::string::npos);
}

// 虚拟机实测（Win10 19045 审核模式，sysprep 跑过一轮后）抓到的问题：
// ImageState=IMAGE_STATE_UNDEPLOYABLE 时，界面显示「封装支持：支持」，
// plan() 也一条阻塞项都不报 —— 用户会照着按下去，白等一轮重启。
TEST_CASE("sysprep: UNDEPLOYABLE 是阻塞项，不是提示")
{
    osp::sysinfo::SysprepInfo info;
    info.available = true;
    info.imageState = "IMAGE_STATE_UNDEPLOYABLE";
    info.phase = "undeployable";
    info.sysprepPending = false;
    info.auditMode = false;

    osp::sysprep::Report report;
    osp::sysprep::appendSetupStateChecks(info, report);
    // 阻塞项由体检的 setup-state critical 项产出（core/sysinfo 的 setupStateCheck），
    // 这里只补一句说明 —— 两处都放会让 plan() 的 blockers 出现重复条目。
    CHECK(report.blockers.empty());
    REQUIRE(report.warnings.size() == 1);
    CHECK(report.warnings[0].find("不可部署") != std::string::npos);
    CHECK(report.warnings[0].find("UNDEPLOYABLE") != std::string::npos);
}

TEST_CASE("sysprep: 审核模式给提示但不拦，待 OOBE 也只给提示")
{
    {
        osp::sysinfo::SysprepInfo info;
        info.available = true;
        info.imageState = "IMAGE_STATE_SPECIALIZE_RESEAL_TO_AUDIT";
        info.phase = "auditMode";
        info.auditMode = true;

        osp::sysprep::Report report;
        osp::sysprep::appendSetupStateChecks(info, report);
        CHECK(report.blockers.empty()); // 审核模式正是该封装的时候
        CHECK(report.warnings.size() == 1);
        CHECK(report.warnings[0].find("审核模式") != std::string::npos);
    }
    {
        osp::sysinfo::SysprepInfo info;
        info.available = true;
        info.imageState = "IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE";
        info.phase = "pendingOobe";
        info.sysprepPending = true;

        osp::sysprep::Report report;
        osp::sysprep::appendSetupStateChecks(info, report);
        CHECK(report.blockers.empty());
        CHECK(report.warnings.size() == 1);
        CHECK(report.warnings[0].find("OOBE") != std::string::npos);
    }
}

// ---- 工序 8：run() 真的把进程调起来，判定只看「退出码 + tag」 ----
//
// 这些用例跑的是 CMake 另建的 tests/unit/fake_sysprep.cpp，它只读环境变量、
// 只在指定路径写字，不会碰到本机的 Sysprep 目录，所以能在任何 CI 上跑。

namespace {

// 环境变量是进程级的，改完必须还原，否则会串到后面的用例。
class EnvironmentScope
{
public:
    EnvironmentScope(const wchar_t* name, const std::wstring& value) : name_(name)
    {
        wchar_t buffer[2048] = {};
        const DWORD length = GetEnvironmentVariableW(name, buffer, 2048);
        if (length > 0 && length < 2048)
        {
            had_ = true;
            previous_.assign(buffer, length);
        }
        SetEnvironmentVariableW(name, value.empty() ? nullptr : value.c_str());
    }

    ~EnvironmentScope()
    {
        SetEnvironmentVariableW(name_.c_str(), had_ ? previous_.c_str() : nullptr);
    }

    EnvironmentScope(const EnvironmentScope&) = delete;
    EnvironmentScope& operator=(const EnvironmentScope&) = delete;

private:
    std::wstring name_;
    std::wstring previous_;
    bool had_ = false;
};

std::string fakeSysprep()
{
    return std::string(OSP_FAKE_SYSPREP);
}

// run() 开头的闸门读 ok 与 blockers，所以这里给一份「计划成立、无阻塞」的最小 Report
sysprep::Report readyReport()
{
    sysprep::Report report;
    report.ok = true;
    report.program = fakeSysprep();
    report.programExists = true;
    report.commandLine = "\"" + report.program + "\" /generalize /oobe /quit /quiet";
    return report;
}

sysprep::Options readyOptions()
{
    sysprep::Options options;
    options.afterAction = "quit";
    return options;
}

bool hasNote(const sysprep::RunResult& result, const std::string& needle)
{
    for (const std::string& note : result.notes)
    {
        if (note.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("sysprep: run 只有在退出码为 0 且成功标记存在时才报成功")
{
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-ok");
    const std::filesystem::path tag = root / "System32" / "Sysprep" / "Sysprep_succeeded.tag";
    std::filesystem::create_directories(tag.parent_path());

    EnvironmentScope exitScope(L"OSP_FAKE_EXIT", L"0");
    EnvironmentScope tagScope(L"OSP_FAKE_TAG", tag.wstring());
    EnvironmentScope logScope(L"OSP_FAKE_LOG", L"");

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CHECK(outcome.attempted);
    CHECK(outcome.ok);
    CHECK(outcome.exitCode == 0);
    CHECK(outcome.successTagExists);
    CHECK_FALSE(outcome.staleTagRemoved);
    CHECK(outcome.elapsedMs >= 0);
    CHECK(outcome.commandLine.find(fakeSysprep()) != std::string::npos);
}

TEST_CASE("sysprep: run 退出码 0 但没有 tag 时按失败处理")
{
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-notag");
    std::filesystem::create_directories(root / "System32" / "Sysprep");

    EnvironmentScope exitScope(L"OSP_FAKE_EXIT", L"0");
    EnvironmentScope tagScope(L"OSP_FAKE_TAG", L"");
    EnvironmentScope logScope(L"OSP_FAKE_LOG", L"");

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CHECK(outcome.attempted);
    CHECK_FALSE(outcome.ok);
    CHECK_FALSE(outcome.successTagExists);
    CHECK(hasNote(outcome, "未生成成功标记"));
}

TEST_CASE("sysprep: 已有 sysprep.exe 在跑时拒绝再起一个")
{
    // 审核模式常驻的 sysprep 界面占着单实例锁：再起一个只会弹
    // 「此应用程序的其他副本已经在运行」并卡住（19045 实测）。
    // 这里造一个没有窗口的 sysprep.exe（真正在跑的封装就是这样），必须被拦下。
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-busy");
    const std::filesystem::path squatter = root / "sysprep.exe";

    wchar_t systemDir[MAX_PATH] = {};
    REQUIRE(GetSystemDirectoryW(systemDir, MAX_PATH) > 0);
    const std::filesystem::path cmd = std::filesystem::path(systemDir) / "cmd.exe";
    std::error_code copyError;
    std::filesystem::copy_file(cmd, squatter, std::filesystem::copy_options::overwrite_existing, copyError);
    REQUIRE_FALSE(copyError);

    std::wstring commandLine = L"\"" + squatter.wstring() + L"\" /c ping -n 30 127.0.0.1 > nul";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    REQUIRE(CreateProcessW(
        nullptr,
        commandLine.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &startup,
        &process
    ));
    struct Reaper
    {
        HANDLE handle = nullptr;
        ~Reaper()
        {
            if (handle != nullptr)
            {
                TerminateProcess(handle, 1);
                WaitForSingleObject(handle, 5000);
                CloseHandle(handle);
            }
        }
    } reaper{process.hProcess};
    CloseHandle(process.hThread);

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CHECK(outcome.blocked);
    CHECK_FALSE(outcome.attempted);
    CHECK(outcome.error.find("已有") != std::string::npos);
}

TEST_CASE("sysprep: run 启动前先清掉上一轮遗留的成功标记")
{
    // 这是最容易把失败读成成功的地方：tag 是判定依据，而上一轮留下的 tag
    // 在本次 sysprep 根本没成功时也还在。不清掉，报告会说 ok=true。
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-stale");
    const std::filesystem::path tag = root / "System32" / "Sysprep" / "Sysprep_succeeded.tag";
    std::filesystem::create_directories(tag.parent_path());
    {
        std::ofstream out(tag, std::ios::binary);
        out << "stale";
    }
    REQUIRE(std::filesystem::exists(tag));

    // 假程序这次失败（退出码 1）且不写 tag
    EnvironmentScope exitScope(L"OSP_FAKE_EXIT", L"1");
    EnvironmentScope tagScope(L"OSP_FAKE_TAG", L"");
    EnvironmentScope logScope(L"OSP_FAKE_LOG", L"");

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CHECK(outcome.staleTagRemoved);
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.exitCode == 1);
    CHECK_FALSE(std::filesystem::exists(tag));
    CHECK(hasNote(outcome, "已删除上一轮遗留的成功标记"));
}

TEST_CASE("sysprep: run 退出码非 0 时即使 tag 在也报失败")
{
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-exitcode");
    const std::filesystem::path tag = root / "System32" / "Sysprep" / "Sysprep_succeeded.tag";
    std::filesystem::create_directories(tag.parent_path());

    EnvironmentScope exitScope(L"OSP_FAKE_EXIT", L"3");
    EnvironmentScope tagScope(L"OSP_FAKE_TAG", tag.wstring());
    EnvironmentScope logScope(L"OSP_FAKE_LOG", L"");

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CHECK(outcome.attempted);
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.exitCode == 3);
    CHECK(outcome.successTagExists);
    CHECK(hasNote(outcome, "退出码非 0"));
}

TEST_CASE("sysprep: run 采集 setupact.log 末尾，setuperr 为空时指向它")
{
    // 失败时 setuperr.log 常常是空的或不存在，真正说明卡在哪的是 setupact.log
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-actlog");
    const std::filesystem::path panther = root / "System32" / "Sysprep" / "panther";
    std::filesystem::create_directories(panther);

    EnvironmentScope exitScope(L"OSP_FAKE_EXIT", L"1");
    EnvironmentScope tagScope(L"OSP_FAKE_TAG", L"");
    EnvironmentScope logScope(L"OSP_FAKE_LOG", (panther / "setupact.log").wstring());

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CHECK_FALSE(outcome.ok);
    REQUIRE(outcome.setupactTail.size() == 1);
    CHECK(outcome.setupactTail.front().find("fake sysprep pass") != std::string::npos);
    CHECK(outcome.setuperrTail.empty());
    CHECK(hasNote(outcome, "setupact.log"));

    // JSON 里也要带出来，否则 guest 里只能看 stdout
    const std::string json = sysprep::runResultJson(outcome);
    CHECK(json.find("\"elapsedMs\"") != std::string::npos);
    CHECK(json.find("\"staleTagRemoved\"") != std::string::npos);
    CHECK(json.find("\"setupactTail\"") != std::string::npos);
}

TEST_CASE("sysprep: 遗留 tag 删不掉时拒绝执行，不给假成功")
{
    const std::filesystem::path root = makeTempDir("ospt-sysprep-run-locked");
    const std::filesystem::path tag = root / "System32" / "Sysprep" / "Sysprep_succeeded.tag";
    std::filesystem::create_directories(tag.parent_path());
    {
        std::ofstream out(tag, std::ios::binary);
        out << "stale";
    }

    // 用只读句柄占住文件：Windows 上 delete 会失败
    const HANDLE holder =
        CreateFileW(tag.wstring().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(holder != INVALID_HANDLE_VALUE);

    EnvironmentScope exitScope(L"OSP_FAKE_EXIT", L"0");
    EnvironmentScope tagScope(L"OSP_FAKE_TAG", L"");
    EnvironmentScope logScope(L"OSP_FAKE_LOG", L"");

    const sysprep::RunResult outcome =
        sysprep::run(readyReport(), readyOptions(), false, fakeSysprep(), pathUtf8(root));

    CloseHandle(holder);

    CHECK_FALSE(outcome.attempted);
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.error.find("拒绝执行") != std::string::npos);
}

TEST_CASE("sysprep: NT5 命令行按 SC 模板（-quiet -mini [-nosidgen] -reseal -noreboot）")
{
    sysprep::Options options;
    options.nt5 = true;
    options.createNewSid = true;

    const std::string withSid =
        sysprep::buildCommandLine(options, "C:\\Windows\\System32\\Sysprep\\sysprep.exe");
    CHECK(withSid == "\"C:\\Windows\\System32\\Sysprep\\sysprep.exe\" -quiet -mini -reseal -noreboot");

    options.createNewSid = false;
    const std::string withoutSid =
        sysprep::buildCommandLine(options, "C:\\Windows\\System32\\Sysprep\\sysprep.exe");
    CHECK(
        withoutSid ==
        "\"C:\\Windows\\System32\\Sysprep\\sysprep.exe\" -quiet -mini -nosidgen -reseal -noreboot"
    );

    // NT6 仍走 /generalize /oobe /quit
    sysprep::Options nt6;
    const std::string normal = sysprep::buildCommandLine(nt6, "C:\\Windows\\System32\\Sysprep\\sysprep.exe");
    CHECK(normal.find(" /generalize") != std::string::npos);
    CHECK(normal.find(" /oobe") != std::string::npos);
    CHECK(normal.find(" /quit") != std::string::npos);
}
