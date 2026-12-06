#include "core/tweaks.hpp"

#include <algorithm>

namespace osp::tweaks {
namespace {

const char* const kSessionManager = "SYSTEM\\CurrentControlSet\\Control\\Session Manager";
const char* const kMemoryManagement =
    "SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
const char* const kDesktop = "Control Panel\\Desktop";
const char* const kExplorerPolicy = "Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer";
const char* const kExplorer = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer";
const char* const kWinlogon = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
const char* const kTcpip = "SYSTEM\\CurrentControlSet\\services\\Tcpip\\Parameters";
const char* const kVisualEffects = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects";
const char* const kReliability = "Software\\Policies\\Microsoft\\Windows NT\\Reliability";

ValueEntry dword(Hive hive, const char* path, const char* name, const char* value)
{
    ValueEntry entry;
    entry.hive = hive;
    entry.path = path;
    entry.name = name;
    entry.type = ValueType::Integer;
    entry.value = value;
    return entry;
}

ValueEntry text(Hive hive, const char* path, const char* name, const char* value)
{
    ValueEntry entry;
    entry.hive = hive;
    entry.path = path;
    entry.name = name;
    entry.type = ValueType::String;
    entry.value = value;
    return entry;
}

ValueEntry binary(Hive hive, const char* path, const char* name, const char* value)
{
    ValueEntry entry;
    entry.hive = hive;
    entry.path = path;
    entry.name = name;
    entry.type = ValueType::Binary;
    entry.value = value;
    return entry;
}

Tweak make(
    const char* id,
    const char* scLabel,
    const char* title,
    bool requiresReboot,
    std::vector<ValueEntry> values
)
{
    Tweak tweak;
    tweak.id = id;
    tweak.scLabel = scLabel;
    tweak.title = title;
    tweak.requiresReboot = requiresReboot;
    tweak.values = std::move(values);
    return tweak;
}

std::vector<Tweak> build()
{
    std::vector<Tweak> list;

    // 顺序与 SC 记录表的顺序一致；行尾注释是记录在原表里的序号（§11.23）。
    list.push_back(make(
        "tweak.diskTimeout",
        "optimize_diskouttime",
        "优化磁盘访问超时时间",
        true,
        {dword(Hive::LocalMachine, kSessionManager, "AutoChkTimeOut", "5")} // #3
    ));
    list.push_back(make(
        "tweak.noLowDiskSpaceChecks",
        "optimize_diskrw",
        "关闭磁盘空间不足的检查与提示",
        false,
        {dword(Hive::CurrentUser, kExplorerPolicy, "NoLowDiskSpaceChecks", "1")} // #4
    ));
    list.push_back(make(
        "tweak.ioPageLockLimit",
        "optimize_Memory",
        "优化内存配置，加速软件运行",
        true,
        {dword(Hive::LocalMachine, kMemoryManagement, "IoPageLockLimit", "134217728")} // #5
    ));
    list.push_back(make(
        "tweak.autoEndTasks",
        "optimize_Closetool",
        "自动关闭无响应的程序",
        false,
        {text(Hive::CurrentUser, kDesktop, "AutoEndTasks", "1")} // #6
    ));
    list.push_back(make(
        "tweak.desktopProcess",
        "optimize_Process",
        "为桌面与任务栏使用独立进程",
        true,
        {dword(Hive::CurrentUser, kExplorer, "DesktopProcess", "1")} // #7
    ));
    list.push_back(make(
        "tweak.autoRestartShell",
        "optimize_AutoRefresh",
        "资源管理器崩溃后自动重启外壳",
        true,
        {dword(Hive::LocalMachine, kWinlogon, "AutoRestartShell", "1")} // #8
    ));
    list.push_back(make(
        "tweak.hungAppTimeout",
        "optimize_Toolwtime",
        "缩短无响应等待时间",
        false,
        {text(Hive::CurrentUser, kDesktop, "HungAppTimeout", "3000")} // #9
    ));
    list.push_back(make(
        "tweak.waitToKillAppTimeout",
        "optimize_Toolwkilltime",
        "缩短结束无响应程序的等待时间",
        false,
        {text(Hive::CurrentUser, kDesktop, "WaitToKillAppTimeout", "10000")} // #10
    ));
    list.push_back(make(
        "tweak.win32PriorityControl",
        "optimize_Pro",
        "优化处理器资源分配",
        true,
        {dword(
            Hive::LocalMachine,
            "SYSTEM\\CurrentControlSet\\Control\\PriorityControl",
            "Win32PriorityControl",
            "38"
        )} // #11
    ));
    list.push_back(make(
        "tweak.bsodNoReboot",
        "optimize_BsReboot",
        "禁止系统在蓝屏时自动重启",
        false,
        {dword(Hive::LocalMachine, "SYSTEM\\CurrentControlSet\\Control\\CrashControl", "AutoReboot", "0")}
        // #12
    ));
    list.push_back(make(
        "tweak.remoteRegAccess",
        "optimize_EditReg",
        "禁止远程修改注册表",
        true,
        {dword(
            Hive::LocalMachine,
            "SYSTEM\\CurrentControlSet\\Control\\SecurePipeServers\\winreg",
            "remoteregaccess",
            "1"
        )} // #13
    ));
    list.push_back(make(
        "tweak.aeDebugAuto",
        "optimize_AeDebug",
        "关闭系统自动调试",
        false,
        {text(Hive::LocalMachine, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AeDebug", "Auto", "0")}
        // #14
    ));
    // #15 reg|DoReport —— 命名记录，两个值一起写
    list.push_back(make(
        "tweak.errorReport",
        "optimize_DoReport",
        "关闭系统自动生成错误报告",
        false,
        {dword(Hive::LocalMachine, "SOFTWARE\\Microsoft\\PCHealth\\ErrorReporting", "DoReport", "0"),
         dword(Hive::LocalMachine, "SOFTWARE\\Microsoft\\PCHealth\\ErrorReporting", "ShowUI", "0")}
    ));
    list.push_back(make(
        "tweak.ntfsDisableLastAccess",
        "optimize_NTFS",
        "优化文件系统（NTFS）的访问时间记录",
        false,
        {dword(
            Hive::LocalMachine,
            "SYSTEM\\CurrentControlSet\\Control\\FileSystem",
            "NtfsDisableLastAccessUpdate",
            "1"
        )} // #16
    ));
    list.push_back(make(
        "tweak.optimalLayout",
        "optimize_Datasave",
        "自动优化数据储存布局",
        false,
        {dword(
            Hive::LocalMachine,
            "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\OptimalLayout",
            "EnableAutoLayout",
            "1"
        )} // #17
    ));
    list.push_back(make(
        "tweak.maxCachedIcons",
        "optimize_MaxCached",
        "加大系统图标缓冲",
        true,
        {text(Hive::LocalMachine, kExplorer, "Max Cached Icons", "2000")} // #18
    ));
    list.push_back(make(
        "tweak.ieMaxConnections",
        "optimize_IEConnect",
        "增加 IE 并发连接数",
        false,
        {dword(
            Hive::CurrentUser,
            "Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
            "MaxConnectionsPer1_0Server",
            "10"
        )} // #19
    ));
    list.push_back(make(
        "tweak.driverSigning",
        "optimize_Drvcat",
        "允许安装未签名的驱动",
        false,
        {dword(
            Hive::CurrentUser,
            "Software\\Policies\\Microsoft\\Windows NT\\Driver Signing",
            "BehaviorOnFailedVerify",
            "0"
        )} // #20
    ));
    list.push_back(make(
        "tweak.usbStorAutoRun",
        "optimize_USBauto",
        "关闭 USB 存储设备自动播放",
        true,
        {dword(Hive::LocalMachine, "SYSTEM\\CurrentControlSet\\Services\\USBSTOR", "AutoRun", "1")} // #21
    ));
    list.push_back(make(
        "tweak.winsQueryTimeout",
        "optimize_Winstime",
        "优化网络 WINS 名查询时间",
        true,
        {dword(
            Hive::LocalMachine,
            "SYSTEM\\CurrentControlSet\\services\\NetBT\\Parameters",
            "NameSrvQueryTimeout",
            "3000"
        )} // #22
    ));
    // #23 reg|Netfast —— 命名记录
    list.push_back(make(
        "tweak.tcpFastPath",
        "optimize_Netfast",
        "优化网络快速转发机制（SACK 与重复确认）",
        false,
        {dword(Hive::LocalMachine, kTcpip, "SackOpts", "1"),
         dword(Hive::LocalMachine, kTcpip, "TcpMaxDupAcks", "2")}
    ));
    list.push_back(make(
        "tweak.defaultTtl",
        "optimize_NetTTL",
        "优化默认报文寿命（TTL）",
        true,
        {dword(Hive::LocalMachine, kTcpip, "DefaultTTL", "64")} // #24
    ));
    // #25 reg|PMTU —— 命名记录
    list.push_back(make(
        "tweak.pmtuDiscover",
        "optimize_NetPMTU",
        "启用最大传输单元自动探测与黑洞路由器探测",
        false,
        {dword(Hive::LocalMachine, kTcpip, "EnablePMTUDiscovery", "1"),
         dword(Hive::LocalMachine, kTcpip, "EnablePMTUBHDetect", "1")}
    ));
    list.push_back(make(
        "tweak.tcp1323Opts",
        "optimize_NetOpts",
        "启用传输单元缓冲区自动调整",
        true,
        {dword(Hive::LocalMachine, kTcpip, "Tcp1323Opts", "1")} // #26
    ));
    // #27 reg|Netcmd —— 命名记录
    list.push_back(make(
        "tweak.netCommand",
        "optimize_NetCmd",
        "加大网络文件共享的工作站线程与命令缓冲",
        false,
        {dword(
             Hive::LocalMachine,
             "SYSTEM\\CurrentControlSet\\services\\LanmanWorkstation\\Parameters",
             "MaxThreads",
             "30"
         ),
         dword(
             Hive::LocalMachine,
             "SYSTEM\\CurrentControlSet\\services\\LanmanWorkstation\\Parameters",
             "MaxCollectionCount",
             "32"
         ),
         dword(
             Hive::LocalMachine,
             "SYSTEM\\CurrentControlSet\\services\\LanmanWorkstation\\Parameters",
             "MaxCmds",
             "30"
         )}
    ));
    list.push_back(make(
        "tweak.shortcutSuffix",
        "optimize_Dellnk",
        "删除快捷方式角标字样",
        true,
        {binary(Hive::CurrentUser, kExplorer, "Link", "00000000")} // #28
    ));
    list.push_back(make(
        "tweak.mouseHoverTime",
        "optimize_Mousetime",
        "加快任务栏窗口预览显示速度",
        false,
        {text(Hive::CurrentUser, "Control Panel\\Mouse", "mousehovertime", "100")} // #29
    ));
    list.push_back(make(
        "tweak.menuShowDelay",
        "optimize_MenuShow",
        "优化开始菜单显示速度",
        false,
        {text(Hive::CurrentUser, "Control Panel\\desktop", "MenuShowDelay", "0")} // #30
    ));
    // #31 reg|aero —— 命名记录：六个开关 + 一项总开关
    list.push_back(make(
        "tweak.aeroEffects",
        "optimize_Aero",
        "优化窗口菜单与列表的视觉效果",
        false,
        {dword(
             Hive::CurrentUser,
             "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
             "ListviewAlphaSelect",
             "0"
         ),
         dword(
             Hive::CurrentUser,
             "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
             "TaskbarAnimations",
             "0"
         ),
         dword(
             Hive::CurrentUser,
             "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects\\CursorShadow",
             "DefaultApplied",
             "0"
         ),
         dword(
             Hive::CurrentUser,
             "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects\\DropShadow",
             "DefaultApplied",
             "0"
         ),
         dword(
             Hive::CurrentUser,
             "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects\\MenuAnimation",
             "DefaultApplied",
             "0"
         ),
         dword(
             Hive::CurrentUser,
             "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects\\TaskbarAnimations",
             "DefaultApplied",
             "0"
         ),
         dword(Hive::CurrentUser, kVisualEffects, "VisualFXSetting", "2")}
    ));
    // #32 记录写的是 reg|3 = HKLM（SC 自己的体检代码也用 HKLM 读，别照直觉写成 HKCU）
    list.push_back(make(
        "tweak.disableCad",
        "optimize_Cmsgsd",
        "允许程序直接操作（取消 Ctrl+Alt+Del 前置要求）",
        false,
        {dword(
            Hive::LocalMachine,
            "Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\system",
            "disablecad",
            "1"
        )}
    ));
    // #33 reg|sdmsg —— 命名记录
    list.push_back(make(
        "tweak.shutdownReason",
        "optimize_Sdmsg",
        "禁止关机时提示选择关机原因",
        false,
        {dword(Hive::LocalMachine, kReliability, "ShutdownReasonUI", "0"),
         dword(Hive::LocalMachine, kReliability, "ShutdownReasonOn", "0")}
    ));

    // 下面两条只出现在 SC 的第二份记录副本里（那份副本又缺上面几条，
    // 两份合起来才是全表）。见 §11.23 的两份副本对照。
    list.push_back(make(
        "tweak.bootOptimize",
        "optimize_Boot",
        "自动优化启动分区（启动时碎片整理）",
        false,
        {text(Hive::LocalMachine, "SOFTWARE\\Microsoft\\Dfrg\\BootOptimizeFunction", "Enable", "Y")}
    ));
    list.push_back(make(
        "tweak.noSimpleNetIdList",
        "optimize_RefreshFile",
        "优化 Windows 文件列表刷新策略",
        false,
        {dword(Hive::CurrentUser, kExplorerPolicy, "NoSimpleNetIDList", "1")}
    ));

    return list;
}

} // namespace

const std::vector<Tweak>& all()
{
    static const std::vector<Tweak> kList = build();
    return kList;
}

const Tweak* find(const std::string& id)
{
    const std::vector<Tweak>& list = all();
    const auto it = std::find_if(list.begin(), list.end(), [&id](const Tweak& t) {
        return t.id == id;
    });
    return it == list.end() ? nullptr : &*it;
}

std::size_t valueCount()
{
    std::size_t total = 0;
    for (const Tweak& tweak : all())
    {
        total += tweak.values.size();
    }
    return total;
}

const std::vector<std::string>& unresolvedLabels()
{
    // 空：34 个 optimize_* 语言键全部能对上记录。
    // 早先这里列过 optimize_Aero / optimize_Process / optimize_AutoRefresh / optimize_Cmsgsd
    // 等六个，原因是当时只认「寄存器号」形式的记录，把命名记录（`reg|aero` 这种）
    // 当成了「二进制里没有对应记录」。反汇编 SC 的写入函数后确认它们都有记录，
    // 只是记录的第二段是名字而不是数字（见 §11.23）。
    static const std::vector<std::string> kLabels{};
    return kLabels;
}

} // namespace osp::tweaks
