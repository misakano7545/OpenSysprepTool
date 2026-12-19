// 封装全流程编排（core/pipeline）的单元测试
//
// 这里一条都不能真的封本机：工序 8 一律用 sysprepProgram 指到 cmd.exe，
// 让命令行必然失败，从而只验「失败被如实报出来」这条路。

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/pipeline.hpp"
#include "core/stepprobe.hpp"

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

sysinfo::Check makeCheck(const std::string& id, const std::string& severity, bool detected)
{
    sysinfo::Check check;
    check.id = id;
    check.severity = severity;
    check.title = id + " 标题";
    check.message = id + " 命中";
    check.resolution = id + " 的处理办法";
    check.detected = detected;
    return check;
}

// 干净体检：一条 critical 都没有
// 工序 1/3 的临界设备库：单测一律用内存表。
// 不注入的话每跑一次测试都要提权往 HKLM\SYSTEM 写，CI 上直接跑不起来。
const gates::CddStore& cddStoreForTests()
{
    static std::map<std::string, std::string> values;
    static const gates::CddStore store = gates::memoryCddStore(&values);
    values.clear();
    return store;
}

std::string fakeSystemRoot();

pipeline::Options cleanOptions()
{
    pipeline::Options options;
    options.cddStore = &cddStoreForTests();
    options.hasInjectedChecks = true;
    options.injectedChecks.push_back(makeCheck("setup-state", "info", false));
    options.injectedChecks.push_back(makeCheck("disk-space", "warning", false));
    // 默认 Config 的计算机名是空的，应答文件会因「计算机名不能为空」而生成失败 ——
    // 那是正确的拦截，但这里要测的是别的路径，所以给一个合法名字。
    options.cfg.systemInfo.computerName = "OSPT-TEST";
    // 启动菜单超时默认会产出一条 bcdedit 动作，而 bcdedit 要管理员。
    // 测试目标是 asInvoker（见 tests/unit/CMakeLists.txt），非提权会话里跑，
    // 于是工序 7 会有一条「动作失败」把后面的工序全带成「前序失败」。
    // 这里关掉它：工序 7 自己的行为由 test_prepare.cpp 覆盖。
    options.cfg.systemInfo.bootMenuTimeoutSec = 0;
    options.cfg.systemInfo.computerNameMode = "fixed";
    // 工序 12 默认关闭：单测跑在开发机上，不该往真实的 System32\osp 里铺东西。
    // 工序 12 自己的行为由 test_deploy_install.cpp 用临时根目录覆盖。
    options.cfg.deploy.installRuntime = false;
    // 不让工序 8 真的碰 sysprep.exe。
    // 这里给一个**不存在**的程序，而不是 cmd.exe：cmd.exe 收到 /generalize 这类
    // 非法开关时会停在交互提示上读 stdin，测试进程就永远不返回（实测挂住过一次）。
    options.sysprepProgram = "C:\\Windows\\System32\\osp-no-such-program.exe";
    // 工序 2 的设备表注入成空的：否则它会用 SetupAPI 现场枚举开发机的真实设备，
    // 「有没有第三方驱动包可删」就随跑测试那台机器的硬件变化了。
    options.hasInjectedDevices2 = true;
    // 工序 5 会往 <根>\System32\sysprep 落文件。指到临时目录，并先摆一个假的
    // sysprep.exe 进去 —— 否则测试要么去写真实的 System32（没权限就红），
    // 要么因为缺组件把工序 5 判失败，把后面的 8/9/10 全带成「前序失败」。
    const std::string root = fakeSystemRoot();
    options.equivalentSystemRoot = root;
    return options;
}

std::string fakeSystemRoot()
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "osp_pipeline_root";
    const std::filesystem::path dir = root / "System32" / "sysprep";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path exe = dir / "sysprep.exe";
    if (!std::filesystem::exists(exe, ec))
    {
        std::ofstream out(exe, std::ios::binary | std::ios::trunc);
        out << "stub";
    }
    return pathUtf8(root);
}

const pipeline::Stage* stageOf(const pipeline::Report& report, const std::string& id)
{
    for (const pipeline::Stage& stage : report.stages)
    {
        if (stage.id == id)
        {
            return &stage;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("工序表与 sysprep::sequence 一一对应，序号从 1 连续到 13")
{
    const pipeline::Report report = pipeline::plan(cleanOptions());
    const std::vector<sysprep::Step> expected = sysprep::sequence();

    REQUIRE(report.stages.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        CHECK(report.stages[i].index == expected[i].index);
        CHECK(report.stages[i].index == static_cast<int>(i + 1));
        CHECK(report.stages[i].id == expected[i].id);
        CHECK(report.stages[i].title == expected[i].title);
        CHECK(report.stages[i].scWord == expected[i].scWord);
    }
}

TEST_CASE("工序 1/3/9 已经挂上等价实现，不再是「永远跳过」")
{
    pipeline::Options options = cleanOptions();
    const pipeline::Report report = pipeline::plan(options);

    // 这三步现在的动作是「补 CDD 兜底条目 / 核对 HAL」—— 只增不改，默认就该跑。
    for (const char* id : {"changeHdc", "changeStandardPc", "setHal"})
    {
        const pipeline::Stage* stage = stageOf(report, id);
        REQUIRE(stage != nullptr);
        INFO("stage id = " << id << ", state = " << pipeline::stageStateId(stage->state));
        CHECK(stage->state == pipeline::StageState::Pending);
        CHECK(stage->detail.size() > 20);
        CHECK_FALSE(stage->lines.empty());
    }

    // 工序 6 是本机条件下才做：dllcache 存在却没开 --allow-risky-steps 时必须跳过，
    // 不许「报个 OK 假装清过」。存在与否按这台机器的真实状态断言。
    const stepprobe::DllCacheProbe probe = stepprobe::dllCache();
    const pipeline::Stage* dllcache = stageOf(report, "clearDllCache");
    REQUIRE(dllcache != nullptr);
    if (probe.exists)
    {
        CHECK(dllcache->state == pipeline::StageState::Skipped);
    }
    else
    {
        CHECK(dllcache->state == pipeline::StageState::Pending);
    }
    CHECK_FALSE(dllcache->detail.empty());
}

TEST_CASE("执行顺序按 SC 的真实先后：工序 2 在 sysprep 之后，9 在 10/11 之后")
{
    // 依据：解包后的 Scpt 里 `[Sysprep.*]` 各节日志的唯一引用点都落在同一个函数体
    // （0x8b3c10 起），按地址顺序 = 执行顺序。见 docs/SC行为对照.md §11.20。
    const std::vector<std::string> order = pipeline::executionOrder();
    const std::vector<sysprep::Step> steps = sysprep::sequence();
    REQUIRE(order.size() == steps.size());

    // 13 个 id 一个不少、一个不重
    for (const sysprep::Step& step : steps)
    {
        INFO("step id = " << step.id);
        CHECK(std::count(order.begin(), order.end(), step.id) == 1);
    }

    const auto pos = [&order](const char* id) {
        return static_cast<int>(std::find(order.begin(), order.end(), id) - order.begin());
    };
    // 写盘族必须先于 sysprep
    CHECK(pos("writeUnattend") < pos("runSysprep"));
    CHECK(pos("decodeSysprep") < pos("runSysprep"));
    CHECK(pos("clearDllCache") < pos("runSysprep"));
    CHECK(pos("systemSettings") < pos("runSysprep"));
    // 工序 2 / 10 / 11 / 9 都在 sysprep 之后，且 9 排在 10/11 之后
    CHECK(pos("runSysprep") < pos("removeDrivers"));
    CHECK(pos("runSysprep") < pos("loadSrsDrivers"));
    CHECK(pos("removeDrivers") < pos("loadSrsDrivers"));
    CHECK(pos("loadSrsDrivers") < pos("loadMsDrivers"));
    CHECK(pos("loadMsDrivers") < pos("setHal"));
    CHECK(pos("setHal") < pos("addDeployFiles"));
    CHECK(pos("addDeployFiles") < pos("clearJunkFiles"));
}

TEST_CASE("工序 10 只报厂商 SRS，工序 11 报 MS SRS —— 与 SC 的两套数据对齐")
{
    // SC 的 LoadsrsDrivers 带 -winxpx86，LoadmsDrivers 带 -ms；配置键与步骤词同名。
    const std::filesystem::path root = makeTempDir("osp_pipeline_drv");
    const std::filesystem::path vendor = root / "srs" / "AMD" / "0";
    const std::filesystem::path ms = root / "srs" / "MS";
    std::error_code ec;
    std::filesystem::create_directories(vendor / "drivers", ec);
    std::filesystem::create_directories(ms / "drivers", ec);

    // .reg 必须是 UTF-16LE + BOM，否则解析器读不到
    const auto writeUtf16 = [](const std::filesystem::path& path, const std::string& text) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.put(static_cast<char>(0xFF));
        out.put(static_cast<char>(0xFE));
        for (char ch : text)
        {
            out.put(ch);
            out.put(0);
        }
    };
    writeUtf16(
        vendor / "Drv.reg",
        "Windows Registry Editor Version 5.00\r\n\r\n"
        "[HKEY_LOCAL_MACHINE\\SYSTEM\\ControlSet001\\Services\\vendorSata]\r\n"
        "\"Type\"=dword:00000001\r\n\"Start\"=dword:00000000\r\n"
        "\"ImagePath\"=\"system32\\\\drivers\\\\vendorSata.sys\"\r\n"
    );
    writeUtf16(
        ms / "Drv.reg",
        "Windows Registry Editor Version 5.00\r\n\r\n"
        "[HKEY_LOCAL_MACHINE\\SYSTEM\\ControlSet001\\Services\\msSata]\r\n"
        "\"Type\"=dword:00000001\r\n\"Start\"=dword:00000001\r\n"
        "\"ImagePath\"=\"system32\\\\drivers\\\\msSata.sys\"\r\n"
    );
    // 两个 .sys 都写成当前平台的架构，避免被架构过滤掉
    std::ofstream(vendor / "drivers" / "vendorSata.sys", std::ios::binary) << "stub";
    std::ofstream(ms / "drivers" / "msSata.sys", std::ios::binary) << "stub";

    pipeline::Options options = cleanOptions();
    options.cfg.sysprep.driverPackPath = pathUtf8(root);
    const pipeline::Report report = pipeline::plan(options);

    const pipeline::Stage* srs = stageOf(report, "loadSrsDrivers");
    const pipeline::Stage* msStage = stageOf(report, "loadMsDrivers");
    REQUIRE(srs != nullptr);
    REQUIRE(msStage != nullptr);

    INFO("工序 10 detail = " << srs->detail);
    INFO("工序 11 detail = " << msStage->detail);
    // 工序 10 只说厂商那一套，不许把 MS 混进来
    CHECK(srs->detail.find("MS SRS") == std::string::npos);
    const bool namesVendor =
        srs->detail.find("厂商") != std::string::npos || srs->detail.find("srs") != std::string::npos;
    CHECK(namesVendor);
    // 工序 11 必须点名 MS SRS
    CHECK(msStage->detail.find("MS SRS") != std::string::npos);

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("体检出现 critical 项时整条流程被拦下，一次都不许执行")
{
    pipeline::Options options = cleanOptions();
    options.injectedChecks.push_back(makeCheck("setup-state", "critical", true));

    const pipeline::Report planned = pipeline::plan(options);
    CHECK(planned.blocked);
    REQUIRE(planned.blockers.size() == 1);
    CHECK(planned.blockers[0].find("setup-state") != std::string::npos);
    for (const pipeline::Stage& stage : planned.stages)
    {
        CHECK(stage.state == pipeline::StageState::Skipped);
    }

    const pipeline::Report executed = pipeline::run(options);
    CHECK(executed.blocked);
    CHECK_FALSE(executed.ok);
    // 最关键的一条：阻塞时 sysprep 进程根本不该被启动
    CHECK_FALSE(executed.sysprep.attempted);
    const bool tagAbsent = !executed.sysprep.successTagExists;
    CHECK(tagAbsent);
}

TEST_CASE("没有阻塞时按阶段推进，应答文件真的落到指定位置")
{
    const std::filesystem::path dir = makeTempDir("osp_pipeline_unattend");
    const std::string target = pathUtf8(dir / "unattend.xml");

    pipeline::Options options = cleanOptions();
    options.unattendPath = target;

    const pipeline::Report report = pipeline::run(options);

    const pipeline::Stage* stage = stageOf(report, "writeUnattend");
    REQUIRE(stage != nullptr);
    CHECK(stage->state == pipeline::StageState::Ok);
    CHECK(std::filesystem::exists(std::filesystem::path(target)));

    // 交给 /unattend: 的那份总是 %TEMP% 下的临时文件（与 SC 同构：先临时再 Panther）
    CHECK(report.unattendPath.find("OsptSysprep.xml") != std::string::npos);
    CHECK(report.pantherPath == target);
    CHECK(report.commandLine.find("/unattend:") != std::string::npos);
    CHECK(report.commandLine.find("/generalize") != std::string::npos);
    // 配置没写 afterAction → 有效值默认 shutdown；sysprep 命令行仍是 /quit
    CHECK(report.afterAction == "shutdown");
    CHECK(report.commandLine.find("/quit") != std::string::npos);
    CHECK(report.commandLine.find("/shutdown") == std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("sysprep 起不来或没生成成功标记时，工序 8 判失败而不是含糊放过")
{
    pipeline::Options options = cleanOptions();
    // 程序不存在 → CreateProcess 直接失败，绝不会写 Sysprep_succeeded.tag
    const std::filesystem::path dir = makeTempDir("osp_pipeline_fail");
    options.unattendPath = pathUtf8(dir / "unattend.xml");

    const pipeline::Report report = pipeline::run(options);

    const pipeline::Stage* stage = stageOf(report, "runSysprep");
    REQUIRE(stage != nullptr);
    INFO("runSysprep state = " << pipeline::stageStateId(stage->state) << ", detail = " << stage->detail);
    INFO("report.error = " << report.error);
    CHECK(stage->state == pipeline::StageState::Failed);
    CHECK_FALSE(report.ok);
    CHECK_FALSE(report.sysprep.successTagExists);
    CHECK(report.sysprep.attempted);
    CHECK_FALSE(report.error.empty());
    // 后面的工序一步都不许再走
    for (const pipeline::Stage& each : report.stages)
    {
        if (each.index > 8)
        {
            CHECK(each.state != pipeline::StageState::Ok);
        }
    }

    // 执行顺序里排在 sysprep 之后的每一步都不许是 Ok（§11.20）。
    // 为什么不用「工序 2 变成前序失败」来证顺序：if 顺序真的错了，2 会真去跑 pnputil，
    // 在开发机上删驱动包是不可接受的副作用。顺序本身由 executionOrder() 的表用例压住。
    const std::vector<std::string> order = pipeline::executionOrder();
    const auto runPos = std::find(order.begin(), order.end(), "runSysprep") - order.begin();
    for (std::size_t i = static_cast<std::size_t>(runPos) + 1; i < order.size(); ++i)
    {
        const pipeline::Stage* after = stageOf(report, order[i]);
        REQUIRE(after != nullptr);
        INFO("stage " << order[i] << " = " << pipeline::stageStateId(after->state));
        CHECK(after->state != pipeline::StageState::Ok);
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("这几步在本机不可执行时要写明理由，不能只写「跳过」")
{
    // 10/11 是「没配驱动包」；12 是「配置关了」；工序 5 现在有等价实现，
    // 只在缺 sysprep 组件时才会落到失败/跳过。
    // 三种原因都必须是具体的一句话，不许落到兜底文案。
    const pipeline::Report report = pipeline::plan(cleanOptions());
    for (const char* id : {"loadSrsDrivers", "loadMsDrivers", "addDeployFiles"})
    {
        const pipeline::Stage* stage = stageOf(report, id);
        REQUIRE(stage != nullptr);
        INFO("stage id = " << id << ", state = " << pipeline::stageStateId(stage->state));
        CHECK(stage->state == pipeline::StageState::Skipped);
        CHECK(stage->detail.size() > 10); // 有具体理由，不是空话
        CHECK(stage->detail != "本版本没有等价实现");
    }
}

TEST_CASE("工序 7 的动作清单取自 prepare 的五个组，一条都不许漏")
{
    // 编排器的「系统配置」步按 group 从 prepare 的动作集里挑。
    // 这里独立算一遍该挑到多少条，再核对阶段状态与说明文字 ——
    // 防的是「某个 group 被漏在一张硬编码清单外面」这种静默丢失。
    const auto expectedCount = [](const osp::config::Config& cfg) {
        const prepare::Plan plan = prepare::build(cfg, prepare::defaultOptions());
        int count = 0;
        for (const prepare::Action& action : plan.actions)
        {
            if (action.group == "系统信息" || action.group == "系统优化" || action.group == "首次进桌面" ||
                action.group == "部署设置" || action.group == "OEM")
            {
                ++count;
            }
        }
        return count;
    };

    pipeline::Options options = cleanOptions();
    const int baseline = expectedCount(options.cfg);

    const pipeline::Report report = pipeline::plan(options);
    const pipeline::Stage* stage = stageOf(report, "systemSettings");
    REQUIRE(stage != nullptr);

    if (baseline == 0)
    {
        CHECK(stage->state == pipeline::StageState::Skipped);
    }
    else
    {
        CHECK(stage->state == pipeline::StageState::Pending);
        CHECK(stage->detail.find(std::to_string(baseline) + " 条设置动作") != std::string::npos);
    }

    // 勾上一项系统优化，动作必须真的多出来
    pipeline::Options withWork = cleanOptions();
    withWork.cfg.optimization.closeNumLock = true;
    const int after = expectedCount(withWork.cfg);
    CHECK(after > baseline);

    const pipeline::Report planned = pipeline::plan(withWork);
    const pipeline::Stage* second = stageOf(planned, "systemSettings");
    REQUIRE(second != nullptr);
    CHECK(second->state == pipeline::StageState::Pending);
    CHECK(second->detail.find(std::to_string(after) + " 条设置动作") != std::string::npos);
}

TEST_CASE("JSON 输出带齐 13 个阶段，状态取值限定在五个合法值内")
{
    const pipeline::Report report = pipeline::plan(cleanOptions());
    const std::string text = pipeline::toJson(report);

    CHECK(text.find("\"stages\"") != std::string::npos);
    CHECK(text.find("\"commandLine\"") != std::string::npos);
    CHECK(text.find("\"unattendPath\"") != std::string::npos);

    std::size_t count = 0;
    for (std::size_t pos = text.find("\"state\":"); pos != std::string::npos;
         pos = text.find("\"state\":", pos + 1))
    {
        ++count;
        const std::size_t begin = text.find('"', pos + 8) + 1;
        const std::string value = text.substr(begin, text.find('"', begin) - begin);
        const bool legal = value == "pending" || value == "running" || value == "ok" || value == "skipped" ||
            value == "failed";
        CHECK(legal);
    }
    CHECK(count == 13);
}

TEST_CASE("应答文件生成不了就是硬阻塞，不许带着空的计算机名去封装")
{
    pipeline::Options options = cleanOptions();
    options.cfg.systemInfo.computerName.clear();

    const pipeline::Report report = pipeline::plan(options);
    CHECK(report.blocked);
    bool found = false;
    for (const std::string& blocker : report.blockers)
    {
        if (blocker.find("应答文件生成失败") != std::string::npos)
        {
            found = true;
        }
    }
    CHECK(found);
}

TEST_CASE("闸门工序带现场取证：结论必须具体到这台机器，不能是一句空话")
{
    const pipeline::Report report = pipeline::plan(cleanOptions());
    for (const char* id : {"changeHdc", "changeStandardPc", "clearDllCache", "setHal"})
    {
        const pipeline::Stage* stage = stageOf(report, id);
        REQUIRE(stage != nullptr);
        // 结论必须具体到这台机器（提到 NVMe / dtecthal / dllcache / Enum 之类的实测依据），
        // 而且要说清「现代等价物是什么」，不许只写一句「高风险，默认不执行」。
        CHECK(stage->detail.size() > 20);
        CHECK(stage->detail != "高风险改写，默认不执行");
        // 1/3/6 的取证行必须带出来（工序 9 的证据来自 gates::auditHal，执行时才填）
        if (std::string(id) != "setHal")
        {
            CHECK_FALSE(stage->lines.empty());
        }
    }
}

TEST_CASE("闸门取证本身自洽：dllcache 不存在时不能声称有字节数")
{
    const stepprobe::DllCacheProbe probe = stepprobe::dllCache();
    CHECK_FALSE(probe.path.empty());
    if (!probe.exists)
    {
        CHECK(probe.fileCount == 0);
        CHECK(probe.bytes == 0);
    }
    CHECK_FALSE(probe.verdict.empty());

    const stepprobe::StorageProbe storage = stepprobe::storage();
    CHECK_FALSE(storage.verdict.empty());
    // 三种控制器形态互斥：不允许同时判定成 NVMe 与 AHCI
    const bool bothNvmeAndAhci = storage.nvme && storage.ahci;
    CHECK_FALSE(bothNvmeAndAhci);

    const stepprobe::HalProbe hal = stepprobe::hal();
    CHECK_FALSE(hal.verdict.empty());

    const std::string text = stepprobe::gateReport();
    CHECK(text.find("工序 1") != std::string::npos);
    CHECK(text.find("工序 9") != std::string::npos);
    CHECK(text.find("拒绝访问") != std::string::npos);
}

TEST_CASE("阻塞时给界面的摘要必须列出阻塞项，而不是一句「失败」")
{
    pipeline::Options options = cleanOptions();
    options.injectedChecks.push_back(makeCheck("setup-state", "critical", true));

    const pipeline::Report report = pipeline::plan(options);
    const std::string summary = pipeline::toSummaryText(report);
    CHECK(summary.find("阻塞") != std::string::npos);
    CHECK(summary.find("setup-state") != std::string::npos);
    CHECK(summary.find("开始封装") != std::string::npos);
}

TEST_CASE("厂商图片：计划里的 <Logo> 只会指向映像内路径，绝不写用户本机原路径")
{
    // 为什么这条重要：<Logo> 写的是「目标机上要读的文件」。写用户本机的路径，
    // 到了目标机就是一条指向空处的路 —— 不报错，只是永远不显示。
    const std::filesystem::path dir = makeTempDir("osp-pipeline-logo");
    config::Config cfg;
    cfg.oem.manufacturer = "TestBrand";
    cfg.oem.logo = pathUtf8(dir / "user-logo.bmp");
    // 造一张真 BMP，否则这一趟会在「不是 BMP」那一步停下，测不到落点
    {
        const int width = 120;
        const int height = 120;
        const int row = ((width * 3 + 3) / 4) * 4;
        std::string data = "BM";
        auto push32 = [&data](unsigned int value) {
            for (int i = 0; i < 4; ++i)
            {
                data.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
            }
        };
        auto push16 = [&data](unsigned int value) {
            for (int i = 0; i < 2; ++i)
            {
                data.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
            }
        };
        const int pixels = row * height;
        push32(static_cast<unsigned int>(54 + pixels));
        push16(0);
        push16(0);
        push32(54);
        push32(40);
        push32(static_cast<unsigned int>(width));
        push32(static_cast<unsigned int>(height));
        push16(1);
        push16(24);
        push32(0);
        push32(static_cast<unsigned int>(pixels));
        push32(2835);
        push32(2835);
        push32(0);
        push32(0);
        data.append(static_cast<std::size_t>(pixels), '\x40');
        std::ofstream out(dir / "user-logo.bmp", std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    pipeline::Options options;
    options.cfg = cfg;
    options.skipCheckup = true;
    options.equivalentSystemRoot = pathUtf8(dir / "image");
    const pipeline::Report report = pipeline::plan(options);

    // 一定有一句关于厂商图片的说明（铺到哪 / 为什么不生效），不许静默
    bool mentioned = false;
    for (const std::string& warning : report.warnings)
    {
        if (warning.find("厂商图片") != std::string::npos)
        {
            mentioned = true;
        }
    }
    CHECK(mentioned);

    // 应答文件里如果出现 <Logo>，它只能指向映像内的 Web\Oemlogo.bmp
    const std::size_t logo = report.unattendText.find("<Logo>");
    if (logo != std::string::npos)
    {
        const std::size_t end = report.unattendText.find("</Logo>", logo);
        REQUIRE(end != std::string::npos);
        const std::string value = report.unattendText.substr(logo + 6, end - logo - 6);
        CHECK(value.find("user-logo.bmp") == std::string::npos);
        CHECK(value.find("Oemlogo.bmp") != std::string::npos);
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}