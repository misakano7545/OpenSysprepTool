// 系统优化表的单测 —— 这张表是「数据」，错的不是逻辑而是抄错一个字符。
//
// 这里钉住三件事：
//   1. 表的规模（33 条记录 / 45 个值）与 id 唯一 —— 少一条或多一条都要人看见
//   2. 六条命名记录（aero / DoReport / Netfast / PMTU / Netcmd / sdmsg）展开后的
//      每个值与 SC 反汇编里的一致（见 docs/SC行为对照.md §11.23）
//   3. 两个「看直觉会写错」的地方：disablecad 是 HKLM 不是 HKCU；
//      记录里的 ControlSet001 必须一律换成 CurrentControlSet

#include <set>
#include <string>
#include <vector>

#include "core/tweaks.hpp"
#include <doctest/doctest.h>

using osp::tweaks::Hive;
using osp::tweaks::Tweak;
using osp::tweaks::ValueEntry;
using osp::tweaks::ValueType;

namespace {

const Tweak* require(const std::string& id)
{
    const Tweak* tweak = osp::tweaks::find(id);
    REQUIRE(tweak != nullptr);
    return tweak;
}

// 语言文件（LANGS_SCCHS.bin）里 34 个 optimize_* 键，去掉 optimize_Dllcache
// （那条是 cmd|sfc /purgecache，属工序 6 的 ClearDllcache，不在注册表优化表里）
const std::vector<std::string>& recordLabels()
{
    static const std::vector<std::string> kLabels{
        "optimize_Boot",      "optimize_RefreshFile",   "optimize_diskouttime", "optimize_diskrw",
        "optimize_Memory",    "optimize_Closetool",     "optimize_Process",     "optimize_AutoRefresh",
        "optimize_Toolwtime", "optimize_Toolwkilltime", "optimize_Pro",         "optimize_BsReboot",
        "optimize_EditReg",   "optimize_AeDebug",       "optimize_DoReport",    "optimize_NTFS",
        "optimize_Datasave",  "optimize_MaxCached",     "optimize_IEConnect",   "optimize_Drvcat",
        "optimize_USBauto",   "optimize_Winstime",      "optimize_Netfast",     "optimize_NetTTL",
        "optimize_NetPMTU",   "optimize_NetOpts",       "optimize_NetCmd",      "optimize_Dellnk",
        "optimize_Mousetime", "optimize_MenuShow",      "optimize_Aero",        "optimize_Cmsgsd",
        "optimize_Sdmsg",
    };
    return kLabels;
}

} // namespace

TEST_CASE("优化表：33 条记录 / 45 个值，id 与语言键都不重复")
{
    const std::vector<Tweak>& list = osp::tweaks::all();
    CHECK(list.size() == 33);
    CHECK(osp::tweaks::valueCount() == 45);

    std::set<std::string> ids;
    std::set<std::string> labels;
    for (const Tweak& tweak : list)
    {
        CHECK(ids.insert(tweak.id).second);
        CHECK(labels.insert(tweak.scLabel).second);
        CHECK(!tweak.values.empty());
        CHECK(!tweak.title.empty());
    }
    CHECK(ids.size() == 33);
    CHECK(labels.size() == 33);

    // 语言键必须全覆盖：少一个说明有条记录的标签没对上，界面上会少一行说明
    std::set<std::string> wanted(recordLabels().begin(), recordLabels().end());
    CHECK(labels == wanted);
}

TEST_CASE("优化表：每条值都完整，控制集不用 ControlSet001")
{
    for (const Tweak& tweak : osp::tweaks::all())
    {
        for (const ValueEntry& entry : tweak.values)
        {
            INFO(tweak.id);
            CHECK(!entry.path.empty());
            CHECK(!entry.name.empty());
            CHECK(!entry.value.empty());
            // SC 写死 ControlSet001；照抄会把值写进一份没被使用的控制集
            CHECK(entry.path.find("ControlSet001") == std::string::npos);
        }
    }
}

TEST_CASE("命名记录 aero：七个值，VisualFXSetting 是 2")
{
    const Tweak* tweak = require("tweak.aeroEffects");
    REQUIRE(tweak->values.size() == 7);
    CHECK(tweak->scLabel == "optimize_Aero");

    // 前两条在 Explorer\Advanced，中间四条是 VisualEffects 四个子键的 DefaultApplied，
    // 最后一条是总开关
    CHECK(tweak->values[0].name == "ListviewAlphaSelect");
    CHECK(tweak->values[0].path == "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced");
    CHECK(tweak->values[0].value == "0");
    CHECK(tweak->values[1].name == "TaskbarAnimations");
    CHECK(tweak->values[1].value == "0");

    const char* const subkeys[] = {"CursorShadow", "DropShadow", "MenuAnimation", "TaskbarAnimations"};
    for (std::size_t i = 0; i < 4; ++i)
    {
        const ValueEntry& entry = tweak->values[2 + i];
        CHECK(entry.name == "DefaultApplied");
        CHECK(entry.value == "0");
        CHECK(entry.path.find(subkeys[i]) != std::string::npos);
    }

    const ValueEntry& total = tweak->values[6];
    CHECK(total.name == "VisualFXSetting");
    CHECK(total.value == "2");
    CHECK(total.path == "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects");

    // SC 全部写 HKCU
    for (const ValueEntry& entry : tweak->values)
    {
        CHECK(entry.hive == Hive::CurrentUser);
    }
}

TEST_CASE("命名记录 Netcmd：30 / 32 / 30，全在 LanmanWorkstation")
{
    const Tweak* tweak = require("tweak.netCommand");
    REQUIRE(tweak->values.size() == 3);
    CHECK(tweak->values[0].name == "MaxThreads");
    CHECK(tweak->values[0].value == "30");
    CHECK(tweak->values[1].name == "MaxCollectionCount");
    CHECK(tweak->values[1].value == "32");
    CHECK(tweak->values[2].name == "MaxCmds");
    CHECK(tweak->values[2].value == "30");
    for (const ValueEntry& entry : tweak->values)
    {
        CHECK(entry.hive == Hive::LocalMachine);
        CHECK(entry.path == "SYSTEM\\CurrentControlSet\\services\\LanmanWorkstation\\Parameters");
    }
}

TEST_CASE("命名记录 Netfast / PMTU / sdmsg / DoReport 的值")
{
    const Tweak* fast = require("tweak.tcpFastPath");
    REQUIRE(fast->values.size() == 2);
    CHECK(fast->values[0].name == "SackOpts");
    CHECK(fast->values[0].value == "1");
    // 不是 3：SC 写的是 push 2
    CHECK(fast->values[1].name == "TcpMaxDupAcks");
    CHECK(fast->values[1].value == "2");

    const Tweak* pmtu = require("tweak.pmtuDiscover");
    REQUIRE(pmtu->values.size() == 2);
    CHECK(pmtu->values[0].name == "EnablePMTUDiscovery");
    CHECK(pmtu->values[0].value == "1");
    CHECK(pmtu->values[1].name == "EnablePMTUBHDetect");
    CHECK(pmtu->values[1].value == "1");

    const Tweak* sdmsg = require("tweak.shutdownReason");
    REQUIRE(sdmsg->values.size() == 2);
    CHECK(sdmsg->values[0].name == "ShutdownReasonUI");
    CHECK(sdmsg->values[1].name == "ShutdownReasonOn");
    for (const ValueEntry& entry : sdmsg->values)
    {
        CHECK(entry.value == "0");
        CHECK(entry.hive == Hive::LocalMachine);
        CHECK(entry.path == "Software\\Policies\\Microsoft\\Windows NT\\Reliability");
    }

    const Tweak* report = require("tweak.errorReport");
    REQUIRE(report->values.size() == 2);
    CHECK(report->values[0].name == "DoReport");
    CHECK(report->values[1].name == "ShowUI");
    for (const ValueEntry& entry : report->values)
    {
        CHECK(entry.value == "0");
        CHECK(entry.hive == Hive::LocalMachine);
        CHECK(entry.path == "SOFTWARE\\Microsoft\\PCHealth\\ErrorReporting");
    }
}

TEST_CASE("disablecad 在 HKLM —— SC 的记录是 reg|3，不是 HKCU")
{
    const Tweak* tweak = require("tweak.disableCad");
    REQUIRE(tweak->values.size() == 1);
    CHECK(tweak->values[0].hive == Hive::LocalMachine);
    CHECK(tweak->values[0].path == "Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\system");
    CHECK(tweak->values[0].name == "disablecad");
    CHECK(tweak->values[0].value == "1");
}

TEST_CASE("语言键与记录的配对按 SC 代码里的顺序，不是按语义猜")
{
    // 这几条是 SC 自己配的，语义上看不出来：
    // 体检代码里 `reg|NoLowDiskSpaceChecks` 后面紧跟的是 optimize_diskrw
    CHECK(require("tweak.noLowDiskSpaceChecks")->scLabel == "optimize_diskrw");
    CHECK(require("tweak.desktopProcess")->scLabel == "optimize_Process");
    CHECK(require("tweak.autoRestartShell")->scLabel == "optimize_AutoRefresh");
    CHECK(require("tweak.waitToKillAppTimeout")->scLabel == "optimize_Toolwkilltime");
    CHECK(require("tweak.noSimpleNetIdList")->scLabel == "optimize_RefreshFile");
    CHECK(require("tweak.disableCad")->scLabel == "optimize_Cmsgsd");
}

TEST_CASE("没有「缺原始数据」的语言键了")
{
    CHECK(osp::tweaks::unresolvedLabels().empty());
}

TEST_CASE("find() 对未知 id 返回 nullptr")
{
    CHECK(osp::tweaks::find("tweak.no-such-tweak") == nullptr);
    CHECK(osp::tweaks::find("tweak.diskTimeout") != nullptr);
}
