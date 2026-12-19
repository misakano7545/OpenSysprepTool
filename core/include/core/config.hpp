#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>

namespace osp::config {

// 配置模型的 schema 版本，结构不兼容变更时递增
inline constexpr int kSchemaVersion = 1;

struct SystemInfo
{
    std::string registeredName;   // 注册名称
    std::string registeredOrg;    // 注册单位
    std::string serialNumber;     // 序列号（需含 '-'）
    std::string computerName;     // 计算机名
    std::string computerNameMode; // fixed / random / prefixRandom
    int bootMenuTimeoutSec = 30;  // 启动菜单时间
    // 目标机时区（Windows 时区键名，如 "China Standard Time"）。
    // 空 = 用本机时区：生成应答文件前由 host 层从
    // HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation\TimeZoneKeyName 读出来填上。
    // SC 是把 "China Standard Time" 写死的（实测产物逐字如此），我们改成跟随本机 ——
    // 写死一个厂商所在地的时区，对不在那个时区的用户就是错的。见 docs/SC行为对照.md §十。
    std::string timeZone;
};

struct FirstLogon
{
    bool runDeviceManager = false;
    bool rebootAfterRun = false;
    int resolutionX = 1024;
    int resolutionY = 768;
    int refreshRate = 60;
    int colorDepth = 32;
    bool syncIeHomepage = false;
    bool syncIeFavorites = false;
    // 宽带（PPPoE）连接（SC 的 Cb_CreateConnection）：
    //   connectionMode = silent -> Rb_Silence_nc「静默创建[无界面]」
    //   connectionMode = show   -> Rb_Show_nc「倒计时创建[有界面]」
    bool createConnection = false;
    std::string connectionMode = "show";
    std::string connectionName = "宽带连接";
    std::string connectionUser;
    std::string connectionPassword;
    int connectionCountdownSec = 10;
};

struct Optimization
{
    bool pinTaskbarItems = false;
    bool closeNumLock = false;
    bool enableHibernate = false;
    bool closeRebootDialog = false;
    // 我的文档 / IE 收藏夹转移（SC 的 Cb_MoveDocuments / Cb_MoveFavorites）：
    //   smart=true  -> Rb_SmartMove*：自动选剩余最大的分区，条件不成立则不转移
    //   smart=false -> Rb_DiyMove*：转移到指定目录，条件不成立则退回智能转移
    bool moveDocuments = false;
    bool documentsSmart = true;
    std::string myDocumentsTarget; // 指定转移目录（documentsSmart=false 时用）
    bool moveFavorites = false;
    bool favoritesSmart = true;
    std::string favoritesTarget;
    // 「封装前收藏夹」的源目录。空 = 当前用户的 <USERPROFILE>\Favorites。
    // 显式给出来有实际用途：想把别的机器的收藏夹带进来，或在部署脚本里以 SYSTEM 跑时
    // （那时 %USERPROFILE% 是 systemprofile，没有 Favorites）指明真正的来源。
    std::string favoritesSource;
    // 任务栏固定 / 取消固定（SC 的 Cb_Locktaskbar / Cb_Unlocktaskbar）。
    // 只接受用户自己填的文件清单 —— SC 用这两个开关推自家推广快捷方式，
    // 那是宪章 §7 明令禁止的，我们不预置任何条目。
    std::vector<std::string> lockTaskbarFiles;
    std::vector<std::string> unlockTaskbarFiles;
    // 同步封装前 IE 主页（SC 的 Cb_Saveiehp）；ieHomePage 空则取当前用户的主页
    bool saveIeHomePage = false;
    std::string ieHomePage;
    // 默认用户配置单元（NTUSER.DAT）的路径。空 = <系统盘>\Users\Default\NTUSER.DAT。
    // 显式给出来是为了两种真实场景：封装备份盘上目录不在系统盘，以及测试时指向副本。
    std::string defaultUserHive;
    std::string pageFileTarget; // 空表示不转移
    // 智能转移虚拟内存（对齐 SC 的 Rb_SmartMovePageFile：自动选剩余空间最大的分区）。
    bool autoPagefileDrive = false;
    // --- TMFFUN「转移虚拟内存」页的细节（SC 的四个单选 + 两个盘符/四组数值框）---
    // 先纠正一处早先的错误判断：曾经按 15_spec 的简述写成「SC 的 MovePageFile 只搬位置，
    // 大小仍交给系统管理（0 0）」。查语言文件后发现这是错的 —— SC 明确给了两个单选
    // 「指定虚拟内存值为物理内存的倍数」与「指定虚拟内存固定值」，各带最小/最大值：
    //   Rb_PageFilevarValue   + Ed_PageFileVMinisize / Ed_PageFileVMaxsize
    //   Rb_PageFileconstValue + Ed_PageFileCMinisize / Ed_PageFileCMaxsize
    // 所以大小是要设的。不选任何单选时仍按 `0 0`（系统管理），与 SC 的默认一致。
    bool pageFileSmart = true;    // Rb_SmartMovePageFile / Rb_DiyMovePageFile
    std::string pageFileDrive;    // Cb_MovePageFileDrive，形如 "D:"
    std::string pageFileSizeMode; // system（默认）/ multiplier / fixed
    // 倍数额允许小数：SC 的 Ed_PageFileVMinisize / VMaxsize 是**浮点**输入
    // （反汇编里对它们调 StrToFloat 再乘物理内存取整），「物理内存的 1.5 倍」在 SC 上成立，
    // 所以这里也用 double。固定值那两个框走 StrToInt，保持 int。
    double pageFileMinMultiplier = 0.0; // Ed_PageFileVMinisize：物理内存的倍数
    double pageFileMaxMultiplier = 0.0; // Ed_PageFileVMaxsize
    int pageFileMinFixedMb = 0;         // Ed_PageFileCMinisize：固定值（MB）
    int pageFileMaxFixedMb = 0;         // Ed_PageFileCMaxsize
    // SC 的系统优化项（33 条里的 27 条有原始数据，见 docs/SC功能对照.md）。
    // 空 = 一项都不做；里面是 tweaks::Tweak::id。
    std::vector<std::string> sysTweaks;
    // 自动设置 IP（SC 的 Cb_AutoSetip + Rb_Setip / Rb_SetRandomip / Lab_ips）
    bool autoSetIp = false;
    std::string ipMode;       // fixed / random / range
    std::string ipAddress;    // fixed：指定 IP
    std::string ipRangeStart; // range：起始 IP（Lab_Startip）
    std::string ipRangeEnd;   // range：结束 IP（Lab_Endip）
    std::string subnetMask;   // 子网掩码（Lab_SubntMask）
    std::string gateway;      // 默认网关（Lab_DefaultGateway）
    std::string dnsPreferred; // 首选 DNS（Lab_PreferredDNS）
    std::string dnsAlternate; // 备用 DNS（Lab_AltenateDNS）
    // TMFFUN「预置IP」页的随机模式：SC 的 Ed_ips 是三段基址（如 192.168.1），
    // Ed_Startip / Ed_Endip 是末段范围（如 2 / 254），随机时只换末段。
    // 早先的实现没有这三项，只能在本机当前 /24 里随机 —— 那是猜的，这里补上。
    std::string ipRandomBase;   // Ed_ips
    int ipRandomOctetStart = 0; // Ed_Startip
    int ipRandomOctetEnd = 0;   // Ed_Endip
    // SC 的 Cb_SetNetWork 只有一个勾选框「自动设置网络位置」，勾了就设为工作网络。
    // networkLocation 保留给命令行/高级用法（home / work / public）。
    bool autoNetworkLocation = false;
    std::string networkLocation; // home / work / public
    // M7b 新增（可选，默认值不变）：对位 DFM 里没有宿主的两个字段
    bool clearSrsDrivers = false; // 清理多余的 SRS 驱动（Cb_ClearSrs）
    bool setResolution = false;   // 智能设置分辨率（Cb_SetResolution）
};

// 运行计划：5 个阶段 × 4 种任务类型
struct RunPlanTask
{
    std::string phase; // preinstall / install / postinstall / logon / desktop
    std::string type;  // run / reg / deleteFile / deleteDir
    std::string target;
    std::string arguments;
    std::string windowStyle; // normal / hidden / minimized / maximized
    std::string waitMode;    // wait / noWait / custom
    int waitSeconds = 0;
    std::string cleanup;     // keep / deleteFile
    std::string searchScope; // systemPath / usbDrive / cdRom / allDrives
    // U 盘 / 光盘按卷标匹配；留空则退回按驱动器类型匹配（见 core/runplan）
    std::string expectedVolumeLabel;
    // 等待超时后的动作：kill 终止该进程 / continue 继续执行后续命令；默认 continue
    std::string timeoutAction;
};

struct DeploySettings
{
    std::string module;     // grid / colorBar / image
    std::string background; // single / multi / systemDefault
    std::string titleText;
    // 部署画面顶部标题的开关（DFM 的 Cb_DeployTitle）。titleText 非空不等于要显示：
    // SC 是「勾上开关 + 填内容」两件事，所以单独存一个布尔。
    bool titleEnabled = false;
    bool skipOobe = false;
    bool autoCreateUser = false;
    std::string userName;
    std::string userPassword; // 自动创建用户的密码；空 = 空密码（仍显式写 <Password>，避免首次登录强制改密）
    std::string userGroup;
    bool blockVirtualMachine = false;
    // M7b 新增（可选，默认值不变）：部署过程页的「部署设置」组。
    // 只承载配置，图形化部署画面按宪章「Direct2D 自绘与换肤后置」不做。
    std::string backgroundImage;  // 部署背景图路径（Ed_PicPath）
    int imageSwitchSeconds = 10;  // 多图切换速度，秒（Ed_PicSpeed，图纸默认 10）
    int deployResolutionX = 0;    // 部署分辨率宽，0 = 不设置（Ed_DeployResolution_Width）
    int deployResolutionY = 0;    // 部署分辨率高，0 = 不设置（Ed_DeployResolution_Height）
    std::string fontColor;        // 部署文字颜色（Ed_DeployFontcolour）
    bool verifyIntegrity = false; // 校验文件防篡改，用户态校验（Cb_Tampering）
    // 防篡改清单（SC 的 Items_Tampering / Items_FileMd5）：部署时逐个校验 MD5。
    // MD5 在生成运行计划时算好写进去，部署端只比对，不再信任现场文件。
    struct TamperEntry
    {
        std::string path; // 绝对路径或相对计划目录
        std::string md5;  // 32 位小写十六进制
        // 校验失败时给用户看的说明（SC 的 Ed_TamperingTip「Tamper hints:」）。
        // 空则退回只报路径与期望值。
        std::string tip;
    };
    std::vector<TamperEntry> tamperFiles;
    // 被劫持策略（SC 的 SA_Rb_hijack_type1/type2）：continue / terminate
    std::string hijackMode = "terminate";
    std::string hijackTip;            // 被劫持时弹给用户的提示（SA_Lab_ShowTip）
    bool hijackShowTip = true;        // SA_Swb_Showbox：被劫持时是否弹提示（关 = 只记录不弹窗）
    bool enableAdministrator = false; // 开启 administrator（Cb_Admin）
    // 封装时把部署组件（osptd.exe + 运行计划）铺到目标机的 System32\osp 下，
    // 并在应答文件里挂一条登录钩子把它们拉起来。SC 的工序 12 就是这个动作，
    // 所以默认开启；关掉它等于「封装出一个没有部署能力的母盘」。
    bool installRuntime = true;
    // ---- 部署画面与收尾（SC 部署模块的 Text1/2/4、Cb_DM*usetime、Cb_Reboot） ----
    // 三段文案：部署前 / 部署中 / 部署后。SC 在每种模块里都让用户给这六段填字，
    // 空则用该阶段的名字，所以这里只存"用户填了什么"，回退逻辑在运行时。
    std::string stageTitleBefore;
    std::string stageTextBefore;
    std::string stageTitleDuring;
    std::string stageTextDuring;
    std::string stageTitleAfter;
    std::string stageTextAfter;

    // ---- 四套模块各自的配色与文字（SC 的 MlSkinTabSheet1「模块1设置」、
    // Sheet2「模块2设置」、Sheet14「图片部署」里的 Gb_DM*_Fontset / Gb_DM*_Probarset /
    // Gb_DM*_Textset）----
    //
    // SC 让用户给**每套模块**分别填一组颜色和四段文字：
    //   文字常态色（Lab_DM1_FontColor）、文字高亮色（Lab_DM1_FontHotColor）、
    //   进度条底部色（Lab_DM1_ProBarColor）、进度条高亮色（Lab_DM1_ProBarHotColor）、
    //   部署前/部署中/注册组件/部署后 四组标题+内容（Text1~4_DM1_Tilte/Text）。
    // 上面那六个 stageTitle*/stageText* 是三段的老字段，保留做「所有模块共用」的回退。
    struct ModuleStyle
    {
        std::string fontColor;    // #RRGGBB，空 = 模块默认色
        std::string fontHotColor; // 高亮/强调文字
        std::string barColor;     // 进度条底槽
        std::string barHotColor;  // 进度条填充（高亮）
        // Pictype1_* / Pictype2_*：四格图片与流星进度的配色组。
        // SC 用位图换色，我们画的是矢量色块，所以这里选的是**主色**，
        // 见 docs/SC行为对照.md §11.27。
        std::string picType;
        // 四段文案，下标 0..3 = 部署前 / 部署中 / 注册组件 / 部署后
        std::array<std::string, 4> stageTitles;
        std::array<std::string, 4> stageTexts;
    };
    // key = 模块 id（grid / colorBar / image）。缺项时用上面的全局字段与模块默认色。
    std::map<std::string, ModuleStyle> moduleStyles;
    // 进度条样式（SC 的 Pbtype_*，在「模块2设置」页）：straight 直角彩色 /
    // fillet 圆角彩色 / diy 自定义（用下面两张图）。空 = straight。
    std::string progressBarStyle;
    std::string progressBarBgImage;   // Ed_PbtypeDiybg
    std::string progressBarFillImage; // Ed_PbtypeDiypro
    // ---- 模块附加开关（SC 的 Cb_DM1_Timer / Cb_DM2usetime / Cb_DM2systime /
    // Cb_Openhotkey）。三个开关各自独立：SC 的模块1页只给「安装计时」，模块2/4页给
    // 「已用时间 + 系统时间 + 快捷键」，落到部署组件是三个互不相干的 ini 键
    // （FUNP 的 InstallTimer、PUBCF 的 OpenUseTime / OpenSysTime / Openhotkey）。
    bool showInstallTimer = false; // Cb_DM1_Timer 开启安装计时（裸 mm:ss，无前缀）
    bool showElapsed = true;       // Cb_DM2usetime 开启安装已用时间
    bool showSystemTime = false;   // Cb_DM2systime 显示系统当前时间
    // 快捷键启动程序（Cb_Openhotkey + Gb_Hotkeyinfo 三格）：
    // SC 让用户填「文字说明 / 快捷键 / 程序」，部署页顶上画成
    // 「F1:任务管理器 F2:设备管理器 F3:命令提示符」，按下就用 ShellExecute 拉起程序。
    struct HotkeySpec
    {
        std::string tip;  // Ed_HotkeyNtip：提示文字
        std::string key;  // Cb_HotkeyNkey：F1..F12（无修饰键）
        std::string tool; // Ed_HotkeyNTool：要拉起的程序
    };
    bool enableHotkeys = false;
    std::array<HotkeySpec, 3> hotkeys;
    bool rebootAfterDeploy = false; // Cb_Reboot：部署完成后重启计算机
    bool rebootSilent = true;       // Rb_Silence=静默重启 / Rb_Show=倒计时重启
    int rebootSeconds = 10;         // 倒计时秒数（SC「程序将在(N)秒后重启计算机」）
};

struct SysprepSettings
{
    std::string mode; // classic
    bool generateNewSid = true;
    bool uninstallDrivers = false;
    bool loadSrsDrivers = false;
    // 工序 11「调整系统驱动」用的驱动包根（OpenSysprepDriver 克隆目录，含 srs/ 与 vmd/）。
    // 留空 = 没有驱动包，工序 11 会明确跳过并写清原因，而不是假装做过。
    std::string driverPackPath;
    bool transferDesktopFiles = false;
    bool cleanTemp = false;
    bool cleanDllCache = false;
    bool autoLogon = false;
    int autoLogonCount = 1;
    // 自动登录密码。空密码时 unattend 的 <AutoLogon> 会被 Winlogon 静默忽略，
    // 必须同时写 Winlogon 注册表（AutoAdminLogon + 空 DefaultPassword）才生效。
    std::string autoLogonPassword;
    std::string workgroup;
    std::string domain;
    std::string domainUser;
    // 重启方式（SC 的 TSBOX 页签 1：Rb_Silence / Rb_Show）
    //   true  = 静默重启[无界面]，直接 ExitWindowsEx
    //   false = 倒计时重启[有界面]，完成页按图纸文案倒数 10 秒
    bool restartSilent = false;
    std::string afterAction; // stay / reboot / shutdown
    // M7b 新增（可选，默认值不变）
    std::string domainPassword;      // 域用户密码（Ed_Domain_pw）
    bool perServerLicensing = false; // 每服务器授权（Rb_EverySer）
    int maxConnections = 5;          // 同时连接数（Se_Serconut，图纸默认 5）
};

struct OemSettings
{
    // 一个字段都不填时整段不生成，所以默认全空
    std::string manufacturer;    // -> <Manufacturer>（Win7 显示；Win10+ 已弃用但仍读取）
    std::string model;           // -> <Model>
    std::string supportHours;    // -> <SupportHours>（Win7）
    std::string supportPhone;    // -> <SupportPhone>（Win7）
    std::string supportProvider; // -> <SupportProvider>（Win10+ 显示名）
    std::string supportUrl;      // -> <SupportURL>
    // TMFFUN「OEM」页里图纸有、但写进 oeminfo 之外的几项：
    std::string
        logo; // Ed_OemLogo：厂商图片，复制进 %SystemRoot%\System32\oobe\info\backgrounds 类位置前先用用户自己的图
    std::string ieTitle; // Ed_Oemietitle：IE 窗口标题（不是主页，主页是 §7 红线）
    // Ed_Oemiebottom「IE底部」：写的是 IE 状态栏右下角那个区域名 ——
    // HKCU\...\Internet Settings\Zones\3 的 DisplayName（默认值「Internet」）。
    // 依据是 Scpt 的 OEM 页加载函数（0x8e2fa8 读的正是这个值）。
    std::string ieBottom;
    // ---- 开始菜单信息（SC 的 Gb_Startmenuattribute 五格）----
    // 落点是 XP 的「开始菜单右侧 OEM 链接」：CLSID {2559a1f6-21d7-11d4-bdaf-00c04f60b9f0}
    // + Instance\InitPropertyBag，图标落在 %SystemRoot%\system32\OemLink.ico。
    // 依据：Scpt 0x8e2fde–0x8e3081 的读取顺序 + ScTasks（FUNN.exe 0x69b99c）的写入函数。
    std::string menuName;       // 菜单名称 -> CLSID 默认值
    std::string menuTip;        // 链接说明 -> InfoTip
    std::string menuRightClick; // 右键说明 -> Instance\InitPropertyBag\Param1
    std::string menuAction;     // 链接动作 -> Instance\InitPropertyBag\Command
    std::string menuIcon;       // 菜单图标（.ico 路径）
    // SA_Swb_oemlogo「遇品牌电脑则设置相应品牌计算机属性」。
    // SC 自带品牌库；我们没有品牌素材，改为用 SMBIOS 读到的厂商/型号补空字段（同一意图）。
    bool autoBrandInfo = false;
    // SC 的 SA_Lab_oembgpic「遇品牌电脑则设置相应品牌桌面壁纸」：
    // 用户自己的图片，复制进映像后写进默认用户的桌面壁纸设置。
    // 本仓库不含任何品牌素材（宪章 §5 / §7），路径必须由用户提供。
    std::string wallpaper;
    // SC 的 SA_Lab_oemDeploy「遇品牌电脑则改变相应品牌部署图片」：
    // 部署界面的图片。deploy.backgroundImage 为空时用它。
    std::string deployImage;
    // 「预设品牌标识」下拉（SC 的 Cb_OemManufacturerlist）：
    //   profileDir —— 用户自己的 OEM 档案目录（每个子目录一个品牌，内含 nt6.ini/nt5.ini）。
    //                 空 = 程序目录下的 Scoem（SC 的布局）；都没有时下拉里只剩「（不预设）」。
    //   presetBrand —— 当前选中的品牌目录名。只用来记住选择、回显下拉；真正写进映像的
    //                 是上面那几格文本，改文本不会影响它（两者不一致时以文本为准）。
    std::string profileDir;
    std::string presetBrand;
    std::string source; // 来源说明，仅用于报告，不参与生成
};

struct Config
{
    int schemaVersion = kSchemaVersion;
    SystemInfo systemInfo;
    FirstLogon firstLogon;
    Optimization optimization;
    std::vector<RunPlanTask> runPlan;
    DeploySettings deploy;
    SysprepSettings sysprep;
    OemSettings oem;
};

struct ParseResult
{
    bool ok = false;
    Config config{};
    std::string error{};
};

// 序列化为 UTF-8 JSON 文本（2 空格缩进，键序固定）
std::string toJson(const Config& cfg);

// 从 JSON 文本反序列化；缺字段取默认值，类型不符则返回 ok=false
ParseResult fromJson(const std::string& text);

} // namespace osp::config
