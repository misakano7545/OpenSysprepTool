#include <doctest/doctest.h>

#include <pugixml.hpp>

#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/unattend.hpp"

namespace {

osp::config::Config sampleConfig()
{
    osp::config::Config cfg;
    cfg.schemaVersion = osp::config::kSchemaVersion;

    cfg.systemInfo.registeredName = "OpenSysprep";
    cfg.systemInfo.registeredOrg = "misakano7545";
    cfg.systemInfo.serialNumber = "00000-00000-00000-00000";
    cfg.systemInfo.computerName = "PC-";
    cfg.systemInfo.computerNameMode = "prefixRandom";

    cfg.firstLogon.runDeviceManager = true;
    cfg.firstLogon.resolutionX = 1920;
    cfg.firstLogon.resolutionY = 1080;
    cfg.firstLogon.refreshRate = 60;
    cfg.firstLogon.colorDepth = 32;

    cfg.optimization.networkLocation = "work";

    osp::config::RunPlanTask desktop;
    desktop.phase = "desktop";
    desktop.target = "C:\\Windows\\System32\\notepad.exe";

    osp::config::RunPlanTask postInstall;
    postInstall.phase = "postinstall";
    postInstall.target = "C:\\drivers\\setup.exe";
    postInstall.arguments = "/quiet";

    cfg.runPlan.push_back(desktop);
    cfg.runPlan.push_back(postInstall);

    cfg.deploy.skipOobe = true;
    cfg.deploy.autoCreateUser = true;
    cfg.deploy.userName = "User";
    cfg.deploy.userGroup = "Administrators";

    cfg.sysprep.autoLogon = true;
    cfg.sysprep.autoLogonCount = 3;
    // 有密码时走 <AutoLogon><Password>，不注入 Winlogon 注册表命令，
    // 这样「RunSynchronous 只有 postinstall 一条」的老断言仍然成立
    cfg.sysprep.autoLogonPassword = "Test123";
    cfg.sysprep.workgroup = "WORKGROUP";

    return cfg;
}
pugi::xml_document parseOk(const std::string& xml)
{
    pugi::xml_document doc;
    const pugi::xml_parse_result result = doc.load_string(xml.c_str());
    REQUIRE(result);
    return doc;
}

pugi::xml_node settingsFor(pugi::xml_node root, const char* pass, const char* component)
{
    for (pugi::xml_node settings : root.children("settings"))
    {
        if (std::string(settings.attribute("pass").value()) != pass)
        {
            continue;
        }
        for (pugi::xml_node node : settings.children("component"))
        {
            if (std::string(node.attribute("name").value()) == component)
            {
                return node;
            }
        }
    }
    return pugi::xml_node();
}

std::vector<std::string> childNames(pugi::xml_node parent)
{
    std::vector<std::string> names;
    for (pugi::xml_node child : parent.children())
    {
        names.emplace_back(child.name());
    }
    return names;
}

// 检查 actual 是 expected 的子序列（顺序一致，允许缺省）
void checkOrderedSubset(const std::vector<std::string>& actual, const std::vector<const char*>& expected)
{
    std::size_t cursor = 0;
    for (const std::string& name : actual)
    {
        bool found = false;
        while (cursor < expected.size())
        {
            if (name == expected[cursor])
            {
                found = true;
                ++cursor;
                break;
            }
            ++cursor;
        }
        INFO("element out of documented order: " << name);
        CHECK(found);
        if (!found)
        {
            return;
        }
    }
}

} // namespace

TEST_CASE("unattend root declares the microsoft namespace and wcm")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);

    pugi::xml_document doc = parseOk(generated.xml);
    pugi::xml_node root = doc.child("unattend");
    REQUIRE(root);

    CHECK(std::string(root.attribute("xmlns").value()) == osp::unattend::kNamespace);
    CHECK(std::string(root.attribute("xmlns:wcm").value()) == osp::unattend::kWcmNamespace);
    CHECK(std::string(osp::unattend::kNamespace) == "urn:schemas-microsoft-com:unattend");
}

TEST_CASE("unattend components carry the required attributes")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    int components = 0;
    for (pugi::xml_node settings : doc.child("unattend").children("settings"))
    {
        for (pugi::xml_node component : settings.children("component"))
        {
            ++components;
            CHECK(std::string(component.attribute("name").value()).rfind("Microsoft-Windows-", 0) == 0);
            CHECK(std::string(component.attribute("processorArchitecture").value()) == "amd64");
            CHECK(std::string(component.attribute("publicKeyToken").value()) == "31bf3856ad364e35");
            CHECK(std::string(component.attribute("language").value()) == "neutral");
            CHECK(std::string(component.attribute("versionScope").value()) == "nonSxS");
        }
    }
    CHECK(components >= 3);
}

TEST_CASE("shell-setup oobeSystem children follow the documented order")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    const std::vector<std::string> names = childNames(component);
    checkOrderedSubset(names, osp::unattend::shellSetupOobeSystemOrder());
    CHECK(names.size() == 6); // AutoLogon, Display, FirstLogonCommands, LogonCommands, OOBE, UserAccounts
}

TEST_CASE("unattend: generalize pass keeps non-present devices")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);
    pugi::xml_node root = doc.child("unattend");

    std::vector<std::string> passes;
    for (pugi::xml_node settings : root.children("settings"))
    {
        passes.emplace_back(settings.attribute("pass").value());
    }
    REQUIRE(passes.size() == 3);
    CHECK(passes[0] == "generalize");
    CHECK(passes[1] == "specialize");
    CHECK(passes[2] == "oobeSystem");

    pugi::xml_node component = settingsFor(root, "generalize", "Microsoft-Windows-PnpSysprep");
    REQUIRE(component);
    CHECK(std::string(component.child("DoNotCleanUpNonPresentDevices").text().get()) == "true");
    // 2026-12-03 虚拟机实测：SC 真产物里这一项和 DoNotCleanUpNonPresentDevices 并存
    CHECK(std::string(component.child("PersistAllDeviceInstalls").text().get()) == "true");
}

// CopyProfile 是 SC 写死的（实测 C:\Windows\Panther\unattend.xml 逐字如此），
// 与界面上任何复选框无关。这里钉住两点：默认配置下必须为 true，
// 且不能因为「转移桌面文件到所有用户」没勾就消失。
// 时区：SC 写死 "China Standard Time"（实测产物逐字如此），我们跟随本机 ——
// 配置里给了就按配置写，没给就整项不写（由 host 层在生成前填本机时区）。
// 写死厂商所在地的时区，对不在那个时区的用户就是错的。
TEST_CASE("unattend: TimeZone 取配置值，没配就不写死一个厂商地名")
{
    SUBCASE("配置里给了时区，按配置写")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.timeZone = "Tokyo Standard Time";
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK(std::string(component.child("TimeZone").text().get()) == "Tokyo Standard Time");
    }

    SUBCASE("没配时区就不写，也不冒充 SC 的 China Standard Time")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.timeZone.clear();
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK_FALSE(component.child("TimeZone"));
        CHECK(generated.xml.find("China Standard Time") == std::string::npos);
    }
}

TEST_CASE("unattend: CopyProfile 恒为 true，与勾选框无关")
{
    SUBCASE("默认配置")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.sysprep.transferDesktopFiles = false;
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK(std::string(component.child("CopyProfile").text().get()) == "true");
    }

    SUBCASE("勾了转移桌面文件也还是 true，不会写两遍")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.sysprep.transferDesktopFiles = true;
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        int count = 0;
        for (pugi::xml_node child = component.first_child(); child; child = child.next_sibling())
        {
            if (std::string(child.name()) == "CopyProfile")
            {
                ++count;
            }
        }
        CHECK(count == 1);
        CHECK(std::string(component.child("CopyProfile").text().get()) == "true");
    }
}

// SC 把自己的注册单位写死成 SysCeo.com；我们不能继承这条（宪章 §5）。
// 用户没填就不写，填了才按用户的值写。
TEST_CASE("unattend: RegisteredOrganization 取用户值，不写死厂商名")
{
    SUBCASE("用户填了")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.registeredOrg = "某某网络科技有限公司";
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK(std::string(component.child("RegisteredOrganization").text().get()) == "某某网络科技有限公司");
    }

    SUBCASE("用户没填就整项不出现")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.registeredOrg.clear();
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK_FALSE(component.child("RegisteredOrganization"));
        // 整份 XML 里都不该出现 SC 的厂商名
        CHECK(generated.xml.find("SysCeo") == std::string::npos);
    }
}

TEST_CASE("unattend: 占位序列号不写成 ProductKey，真密钥照写")
{
    SUBCASE("全零占位键整项不出现")
    {
        osp::config::Config cfg = sampleConfig();
        REQUIRE(cfg.systemInfo.serialNumber == "00000-00000-00000-00000");
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK_FALSE(component.child("ProductKey"));
    }

    SUBCASE("真密钥照写")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.serialNumber = "AAAAA-BBBBB-CCCCC-DDDDD-EEEEE";
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        pugi::xml_node productKey = component.child("ProductKey");
        REQUIRE(productKey);
        CHECK(std::string(productKey.child_value("Key")) == "AAAAA-BBBBB-CCCCC-DDDDD-EEEEE");
    }
}

TEST_CASE("unattend: skipOobe writes SkipMachineOOBE and SkipUserOOBE")
{
    SUBCASE("skipOobe enabled")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.deploy.skipOobe = true;
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);

        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        pugi::xml_node oobe = component.child("OOBE");
        REQUIRE(oobe);
        CHECK(std::string(oobe.child("SkipMachineOOBE").text().get()) == "true");
        CHECK(std::string(oobe.child("SkipUserOOBE").text().get()) == "true");
    }

    SUBCASE("skipOobe disabled")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.deploy.skipOobe = false;
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);

        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        pugi::xml_node oobe = component.child("OOBE");
        REQUIRE(oobe); // networkLocation 仍在，OOBE 应该存在
        CHECK_FALSE(oobe.child("SkipMachineOOBE"));
        CHECK_FALSE(oobe.child("SkipUserOOBE"));
    }
}

TEST_CASE("unattend: HideOnlineAccountScreens only on Win8+")
{
    // Win7 的 Shell-Setup 清单没有这个元素，写了 OOBE 会整份拒收（Win7 实测）
    osp::config::Config cfg = sampleConfig();
    cfg.deploy.skipOobe = true;

    osp::win7::OsVersion win7;
    win7.major = 6;
    win7.minor = 1;
    const auto on7 = osp::unattend::generate(cfg, win7);
    REQUIRE(on7.ok);
    CHECK(on7.xml.find("HideOnlineAccountScreens") == std::string::npos);
    CHECK(on7.xml.find("<HideEULAPage>true</HideEULAPage>") != std::string::npos);

    osp::win7::OsVersion win10;
    win10.major = 10;
    const auto on10 = osp::unattend::generate(cfg, win10);
    REQUIRE(on10.ok);
    CHECK(on10.xml.find("<HideOnlineAccountScreens>true</HideOnlineAccountScreens>") != std::string::npos);
}

TEST_CASE("unattend: local account password is written when configured")
{
    osp::config::Config cfg = sampleConfig();
    cfg.deploy.autoCreateUser = true;
    cfg.deploy.userName = "User";
    cfg.deploy.userPassword = "Aa112233";
    const auto generated = osp::unattend::generate(cfg);
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);
    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    pugi::xml_node account = component.child("UserAccounts").child("LocalAccounts").child("LocalAccount");
    REQUIRE(account);
    CHECK(
        std::string(account.child("Password").child("Value").text().get()) ==
        "QQBhADEAMQAyADIAMwAzAFAAYQBzAHMAdwBvAHIAZAA="
    );
    CHECK(std::string(account.child("Password").child("PlainText").text().get()) == "false");
}

TEST_CASE("unattend: blank local account password is written explicitly")
{
    // 省略 <Password> 时 Win7 会要求首次登录改密码；空密码也必须显式写出来
    osp::config::Config cfg = sampleConfig();
    cfg.deploy.autoCreateUser = true;
    cfg.deploy.userName = "User";
    cfg.deploy.userPassword.clear();
    const auto generated = osp::unattend::generate(cfg);
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);
    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    pugi::xml_node account = component.child("UserAccounts").child("LocalAccounts").child("LocalAccount");
    REQUIRE(account);
    REQUIRE(account.child("Password"));
    CHECK(std::string(account.child("Password").child("Value").text().get()) == "UABhAHMAcwB3AG8AcgBkAA==");
    CHECK(std::string(account.child("Password").child("PlainText").text().get()) == "false");
}

TEST_CASE("OEM 信息：有内容才生成 <OEMInformation>，且子元素按文档顺序")
{
    // 默认配置的 oem 段全空：不能凭空生成一个空的 OEM 段
    {
        osp::config::Config cfg = sampleConfig();
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK_FALSE(component.child("OEMInformation"));
    }

    osp::config::Config cfg = sampleConfig();
    cfg.oem.manufacturer = "ACER（宏碁）";
    cfg.oem.model = "宏碁系列电脑";
    cfg.oem.supportHours = "7*24";
    cfg.oem.supportPhone = "400-700-1000";
    cfg.oem.supportProvider = "ACER";
    cfg.oem.supportUrl = "http://www.acer.com.cn";

    const auto generated = osp::unattend::generate(cfg);
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);
    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    pugi::xml_node oem = component.child("OEMInformation");
    REQUIRE(oem);
    checkOrderedSubset(childNames(oem), osp::unattend::oemInformationChildOrder());
    CHECK(std::string(oem.child("Manufacturer").text().get()) == "ACER（宏碁）");
    CHECK(std::string(oem.child("Model").text().get()) == "宏碁系列电脑");
    CHECK(std::string(oem.child("SupportHours").text().get()) == "7*24");
    CHECK(std::string(oem.child("SupportPhone").text().get()) == "400-700-1000");
    CHECK(std::string(oem.child("SupportProvider").text().get()) == "ACER");
    CHECK(std::string(oem.child("SupportURL").text().get()) == "http://www.acer.com.cn");

    // OEMInformation 在 oobeSystem 里必须落在 LogonCommands 与 OOBE 之间（文档字母序）
    const std::vector<std::string> names = childNames(component);
    const auto position = [&names](const std::string& name) {
        return static_cast<long>(std::find(names.begin(), names.end(), name) - names.begin());
    };
    CHECK(position("OEMInformation") > position("Display"));
    CHECK(position("OEMInformation") < position("OOBE"));
}

TEST_CASE("nested element order matches the reference child lists")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    checkOrderedSubset(childNames(component.child("OOBE")), osp::unattend::oobeChildOrder());
    checkOrderedSubset(childNames(component.child("AutoLogon")), osp::unattend::autoLogonChildOrder());
    checkOrderedSubset(childNames(component.child("Display")), osp::unattend::displayChildOrder());

    pugi::xml_node command = component.child("FirstLogonCommands").child("SynchronousCommand");
    REQUIRE(command);
    checkOrderedSubset(childNames(command), osp::unattend::synchronousCommandChildOrder());

    pugi::xml_node async = component.child("LogonCommands").child("AsynchronousCommand");
    REQUIRE(async);
    checkOrderedSubset(childNames(async), osp::unattend::asynchronousCommandChildOrder());

    pugi::xml_node account = component.child("UserAccounts").child("LocalAccounts").child("LocalAccount");
    REQUIRE(account);
    checkOrderedSubset(childNames(account), osp::unattend::localAccountChildOrder());
}

TEST_CASE("computer name honours the configured mode")
{
    SUBCASE("fixed")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.computerNameMode = "fixed";
        cfg.systemInfo.computerName = "OSPT-PC";

        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);

        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK(std::string(component.child("ComputerName").text().get()) == "OSPT-PC");
    }

    SUBCASE("random uses the documented asterisk")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.systemInfo.computerNameMode = "random";

        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);

        pugi::xml_document doc = parseOk(generated.xml);
        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Shell-Setup");
        REQUIRE(component);
        CHECK(std::string(component.child("ComputerName").text().get()) == "*");
    }

    SUBCASE("prefixRandom keeps the prefix and is deterministic")
    {
        osp::config::Config cfg = sampleConfig();

        std::string first;
        std::string second;
        std::string error;
        REQUIRE(osp::unattend::resolveComputerName(cfg.systemInfo, first, error));
        REQUIRE(osp::unattend::resolveComputerName(cfg.systemInfo, second, error));

        CHECK(first == second);
        CHECK(first.rfind("PC-", 0) == 0);
        CHECK(first.size() <= 15);
    }
}

TEST_CASE("invalid computer names are rejected")
{
    std::string out;
    std::string error;

    SUBCASE("too long")
    {
        osp::config::SystemInfo info;
        info.computerNameMode = "fixed";
        info.computerName = "THIS-NAME-IS-TOO-LONG";
        CHECK_FALSE(osp::unattend::resolveComputerName(info, out, error));
        CHECK(error.find("15 bytes") != std::string::npos);
    }

    SUBCASE("forbidden character")
    {
        osp::config::SystemInfo info;
        info.computerNameMode = "fixed";
        info.computerName = "PC@HOME";
        CHECK_FALSE(osp::unattend::resolveComputerName(info, out, error));
        CHECK(error.find("forbidden") != std::string::npos);
    }

    SUBCASE("digits only")
    {
        osp::config::SystemInfo info;
        info.computerNameMode = "fixed";
        info.computerName = "12345";
        CHECK_FALSE(osp::unattend::resolveComputerName(info, out, error));
        CHECK(error.find("digits") != std::string::npos);
    }
}

TEST_CASE("autologon carries the configured logon count")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    pugi::xml_node autoLogon = component.child("AutoLogon");
    REQUIRE(autoLogon);
    CHECK(std::string(autoLogon.child("LogonCount").text().as_string()) == "3");
    CHECK(std::string(autoLogon.child("Enabled").text().as_string()) == "true");
    CHECK(std::string(autoLogon.child("Username").text().as_string()) == "User");
}

TEST_CASE("phase landing matches the documented logon semantics")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    // 登录时 -> FirstLogonCommands：设备管理器 1 条 + 部署运行时钩子 1 条 +
    // runPlan 中 logon 阶段 0 条 = 2。钩子默认开启（SC 的工序 12 本来就会铺组件）。
    int firstLogonCount = 0;
    int expectedOrder = 1;
    for (pugi::xml_node command : component.child("FirstLogonCommands").children("SynchronousCommand"))
    {
        ++firstLogonCount;
        CHECK(command.child("Order").text().as_int() == expectedOrder);
        ++expectedOrder;
    }
    CHECK(firstLogonCount == 2);

    // 进桌面 -> LogonCommands：runPlan 中 desktop 阶段 1 条
    int logonCount = 0;
    expectedOrder = 1;
    for (pugi::xml_node command : component.child("LogonCommands").children("AsynchronousCommand"))
    {
        ++logonCount;
        CHECK(command.child("Order").text().as_int() == expectedOrder);
        ++expectedOrder;
    }
    CHECK(logonCount == 1);

    // desktop 的命令不能出现在 FirstLogonCommands 里，反之亦然
    const std::string firstLogonLine = component.child("FirstLogonCommands")
                                           .child("SynchronousCommand")
                                           .child("CommandLine")
                                           .text()
                                           .as_string();
    CHECK(firstLogonLine == "devmgmt.msc");

    const std::string logonLine =
        component.child("LogonCommands").child("AsynchronousCommand").child("CommandLine").text().as_string();
    CHECK(logonLine == "C:\\Windows\\System32\\notepad.exe");

    // AsynchronousCommand 不使用 RequiresUserInput（参考标注 "This setting is not used."）
    pugi::xml_node async = component.child("LogonCommands").child("AsynchronousCommand");
    CHECK_FALSE(async.child("RequiresUserInput"));
}

TEST_CASE("logon phase tasks land in FirstLogonCommands, not LogonCommands")
{
    osp::config::Config cfg = sampleConfig();

    osp::config::RunPlanTask logonTask;
    logonTask.phase = "logon";
    logonTask.target = "C:\\tools\\at-logon.exe";
    cfg.runPlan.push_back(logonTask);

    const auto generated = osp::unattend::generate(cfg);
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    int firstLogon = 0;
    for (pugi::xml_node command : component.child("FirstLogonCommands").children("SynchronousCommand"))
    {
        ++firstLogon;
        (void)command;
    }
    CHECK(firstLogon == 3); // devmgmt.msc + 部署运行时钩子 + at-logon.exe

    int logonCommands = 0;
    for (pugi::xml_node command : component.child("LogonCommands").children("AsynchronousCommand"))
    {
        ++logonCommands;
        (void)command;
    }
    CHECK(logonCommands == 1); // 只有 desktop 那条
}

TEST_CASE("run synchronous commands cover postinstall tasks and the deploy registration")
{
    // specialize 里现在是两类：postinstall 任务 + 部署入口登记（ScTasks.exe /Reg 的等价物）。
    // 登记这一条是给「部署中途重启」用的：目标机重启后靠它把部署接上。
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Deployment");
    REQUIRE(component);

    std::vector<std::string> paths;
    for (pugi::xml_node command : component.child("RunSynchronous").children("RunSynchronousCommand"))
    {
        paths.emplace_back(command.child("Path").text().as_string());
    }
    REQUIRE(paths.size() == 2);
    CHECK(paths[0].find("osptd.exe") != std::string::npos);
    CHECK(paths[0].find("--register") != std::string::npos);
    // 条件表达式保护：盘上没有组件时静默跳过，不在 OOBE 里弹「找不到文件」
    CHECK(paths[0].find("if exist") != std::string::npos);
    CHECK(paths[1] == "C:\\drivers\\setup.exe /quiet");

    // 关掉 installRuntime 时这条必须消失
    osp::config::Config off = sampleConfig();
    off.deploy.installRuntime = false;
    const auto offGenerated = osp::unattend::generate(off);
    REQUIRE(offGenerated.ok);
    pugi::xml_document offDoc = parseOk(offGenerated.xml);
    pugi::xml_node offComponent =
        settingsFor(offDoc.child("unattend"), "specialize", "Microsoft-Windows-Deployment");
    REQUIRE(offComponent);
    for (pugi::xml_node command : offComponent.child("RunSynchronous").children("RunSynchronousCommand"))
    {
        CHECK(std::string(command.child("Path").text().as_string()).find("--register") == std::string::npos);
    }
}

TEST_CASE("启用内置 Administrator 落在 specialize RunSynchronous，而不是封装前")
{
    // 为什么必须是 specialize：实测（2026-12-05，Win10 22H2）封装前执行
    // net user Administrator /active:yes 确实启用了账户，但 sysprep /generalize
    // 跑完又变回「帐户启用 No」。specialize 在通用化之后、OOBE 之前、每台目标机各一次。
    osp::config::Config cfg = sampleConfig();
    cfg.deploy.enableAdministrator = true;

    const auto generated = osp::unattend::generate(cfg);
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-Deployment");
    REQUIRE(component);

    std::vector<std::string> paths;
    for (pugi::xml_node command : component.child("RunSynchronous").children("RunSynchronousCommand"))
    {
        paths.emplace_back(command.child("Path").text().as_string());
    }
    REQUIRE(paths.size() == 3); // Administrator 指令 + 部署登记 + postinstall 那条
    // 先启用账户，再登记部署入口，最后跑部署任务（Order 从 1 递增）
    CHECK(paths[0] == "net user Administrator /active:yes");
    CHECK(paths[1].find("--register") != std::string::npos);
    CHECK(paths[2] == "C:\\drivers\\setup.exe /quiet");

    // 反过来：不勾选时一条都不能有
    osp::config::Config off = sampleConfig();
    off.deploy.enableAdministrator = false;
    const auto offGenerated = osp::unattend::generate(off);
    REQUIRE(offGenerated.ok);
    pugi::xml_document offDoc = parseOk(offGenerated.xml);
    pugi::xml_node offComponent =
        settingsFor(offDoc.child("unattend"), "specialize", "Microsoft-Windows-Deployment");
    REQUIRE(offComponent);
    for (pugi::xml_node command : offComponent.child("RunSynchronous").children("RunSynchronousCommand"))
    {
        CHECK(std::string(command.child("Path").text().as_string()) != "net user Administrator /active:yes");
    }
}

TEST_CASE("network location maps to the documented values")
{
    const auto generated = osp::unattend::generate(sampleConfig());
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);

    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);

    pugi::xml_node oobe = component.child("OOBE");
    REQUIRE(oobe);

    const std::string location = oobe.child("NetworkLocation").text().as_string();
    CHECK(location == "Work");
}

TEST_CASE("workgroup and domain are mutually exclusive")
{
    SUBCASE("workgroup only")
    {
        osp::config::Config cfg = sampleConfig();
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);

        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-UnattendedJoin");
        REQUIRE(component);
        pugi::xml_node identification = component.child("Identification");
        CHECK(identification.child("JoinWorkgroup"));
        CHECK_FALSE(identification.child("JoinDomain"));
    }

    SUBCASE("domain wins when both are set")
    {
        osp::config::Config cfg = sampleConfig();
        cfg.sysprep.domain = "corp.example.com";
        const auto generated = osp::unattend::generate(cfg);
        REQUIRE(generated.ok);
        pugi::xml_document doc = parseOk(generated.xml);

        pugi::xml_node component =
            settingsFor(doc.child("unattend"), "specialize", "Microsoft-Windows-UnattendedJoin");
        REQUIRE(component);
        pugi::xml_node identification = component.child("Identification");
        CHECK(identification.child("JoinDomain"));
        CHECK_FALSE(identification.child("JoinWorkgroup"));
    }
}

TEST_CASE("unattend: AutoLogon carries a base64 Password when a password is set")
{
    osp::config::Config cfg = sampleConfig();
    cfg.sysprep.autoLogon = true;
    cfg.sysprep.autoLogonCount = 3;
    cfg.sysprep.autoLogonPassword = "abc";
    cfg.deploy.userName = "User";

    const std::string xml = osp::unattend::generate(cfg).xml;
    CHECK(xml.find("<AutoLogon>") != std::string::npos);
    CHECK(xml.find("<Password>") != std::string::npos);
    // base64(UTF-16LE("abc" + "Password"))
    CHECK(xml.find("YQBiAGMAUABhAHMAcwB3AG8AcgBkAA==") != std::string::npos);
    CHECK(xml.find("<PlainText>false</PlainText>") != std::string::npos);
}

TEST_CASE("unattend: blank AutoLogon password falls back to the Winlogon registry")
{
    osp::config::Config cfg = sampleConfig();
    cfg.sysprep.autoLogon = true;
    cfg.sysprep.autoLogonCount = 1;
    cfg.sysprep.autoLogonPassword.clear();
    cfg.deploy.userName = "User";

    const auto generated = osp::unattend::generate(cfg);
    REQUIRE(generated.ok);
    pugi::xml_document doc = parseOk(generated.xml);
    pugi::xml_node component =
        settingsFor(doc.child("unattend"), "oobeSystem", "Microsoft-Windows-Shell-Setup");
    REQUIRE(component);
    // 空密码时 <AutoLogon> 里不写 <Password>，改在 specialize 的 RunSynchronous 里写注册表
    pugi::xml_node autoLogon = component.child("AutoLogon");
    REQUIRE(autoLogon);
    CHECK_FALSE(autoLogon.child("Password"));
    const std::string xml = generated.xml;
    CHECK(xml.find("AutoAdminLogon") != std::string::npos);
    CHECK(xml.find("DefaultUserName") != std::string::npos);
    CHECK(xml.find("DefaultPassword") != std::string::npos);
    CHECK(xml.find("AutoLogonCount") != std::string::npos);
}
