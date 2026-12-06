// 工序 2 的取证层：设备 → 驱动包归并（纯函数部分，不需要管理员，也不碰注册表）

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "core/drvinv.hpp"

using namespace osp;

namespace {

drvinv::Device
makeDevice(std::string instanceId, std::string className, std::string infPath, std::vector<std::string> hwids)
{
    drvinv::Device device;
    device.instanceId = std::move(instanceId);
    device.className = std::move(className);
    device.infPath = std::move(infPath);
    device.hardwareIds = std::move(hwids);
    device.driverDesc = "设备 " + device.instanceId;
    return device;
}

} // namespace

TEST_CASE("归包：同包多设备合成一条，in-box 设备不进包表")
{
    const std::vector<drvinv::Device> devices = {
        makeDevice("PCI\\A1", "Net", "oem3.inf", {"PCI\\VEN_1111&DEV_0001", "PCI\\VEN_1111"}),
        makeDevice("PCI\\A2", "Net", "oem3.inf", {"PCI\\VEN_1111&DEV_0002"}),
        makeDevice("PCI\\B1", "Display", "", {"PCI\\VEN_2222"}), // in-box
        makeDevice("PCI\\C1", "System", "oem7.inf", {"PCI\\VEN_3333"}),
    };

    const drvinv::Inventory inv = drvinv::groupOnly(devices);
    REQUIRE(inv.ok);
    CHECK(inv.presentDevices == 4);
    REQUIRE(inv.packages.size() == 2);

    const drvinv::DriverPackage& net = inv.packages[0];
    CHECK(net.publishedName == "oem3.inf");
    CHECK(net.className == "Net");
    CHECK(net.deviceCount == 2);
    // HWID 去重后是 3 条（A1 两条 + A2 一条）
    CHECK(net.hardwareIds.size() == 3);

    CHECK(inv.packages[1].publishedName == "oem7.inf");
    CHECK(inv.packages[1].deviceCount == 1);
}

TEST_CASE("归包：包名大小写混用时也归到一起（注册表里的 InfPath 大小写不定）")
{
    const std::vector<drvinv::Device> devices = {
        makeDevice("PCI\\A1", "Net", "OEM3.INF", {"PCI\\VEN_1111"}),
        makeDevice("PCI\\A2", "Net", "oem3.inf", {"PCI\\VEN_2222"}),
    };
    const drvinv::Inventory inv = drvinv::groupOnly(devices);
    REQUIRE(inv.packages.size() == 1);
    CHECK(inv.packages[0].deviceCount == 2);
    CHECK(inv.packages[0].hardwareIds.size() == 2);
}

TEST_CASE("归包：in-box 的 InfPath（input.inf / machine.inf）不算第三方包")
{
    // 实测踩过：in-box 驱动也会写 InfPath，值是系统自带 INF 名。
    // 当成包的话，报告里会冒出 41 条 input.inf / machine.inf 这种假包。
    const std::vector<drvinv::Device> devices = {
        makeDevice("HID\\VID_0E0F", "HIDClass", "input.inf", {"HID\\VID_0E0F&PID_0007"}),
        makeDevice("ACPI\\PNP0C02", "System", "machine.inf", {"ACPI\\PNP0C02"}),
        makeDevice("PCI\\VEN_15AD", "Display", "oem6.inf", {"PCI\\VEN_15AD&DEV_0405"}),
    };
    const drvinv::Inventory inv = drvinv::groupOnly(devices);
    REQUIRE(inv.packages.size() == 1);
    CHECK(inv.packages[0].publishedName == "oem6.inf");
    CHECK(inv.presentDevices == 3);
}

TEST_CASE("归包：没有第三方包的机器给空包表，不是错误")
{
    const std::vector<drvinv::Device> devices = {
        makeDevice("ACPI\\X1", "System", "", {"ACPI\\PNP0A08"}),
        makeDevice("ROOT\\X2", "Volume", "", {"STORAGE\\Volume"}),
    };
    const drvinv::Inventory inv = drvinv::groupOnly(devices);
    CHECK(inv.ok);
    CHECK(inv.packages.empty());
    CHECK(inv.presentDevices == 2);
}

TEST_CASE("报告：JSON 与文本都把 HWID 列出来，boot-start 单独标")
{
    const std::vector<drvinv::Device> devices = {
        makeDevice("PCI\\A1", "SCSIAdapter", "oem9.inf", {"PCI\\VEN_8086&DEV_9D03"}),
    };
    drvinv::Inventory inv = drvinv::groupOnly(devices);
    inv.packages[0].bootStart = true;
    inv.packages[0].services = "iaStorA";

    const std::string json = drvinv::toJson(inv);
    CHECK(json.find("\"publishedName\": \"oem9.inf\"") != std::string::npos);
    CHECK(json.find("PCI\\\\VEN_8086&DEV_9D03") != std::string::npos);
    CHECK(json.find("\"bootStart\": true") != std::string::npos);

    const std::string text = drvinv::textReport(inv);
    CHECK(text.find("oem9.inf") != std::string::npos);
    CHECK(text.find("boot-start") != std::string::npos);
    CHECK(text.find("VEN_8086") != std::string::npos);
}
