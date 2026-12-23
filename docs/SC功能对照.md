# SC 封装工具功能对照表

> 本表的**唯一依据**是 SC 封装工具 3.0.0.178 自己的产物，不引用任何其他工具的功能：
>
> - `04_resources/LANGS_SCCHS_2052.bin` —— 厂商自带简体中文语言文件（28,796 B，UTF-16LE），
>   内含 `[Controls]` / `[VarControl]` / `[Word]` / `[Tip]` / `[Scandata]` 五个节
> - `06_report/strings_all.txt` —— 主程序字符串转储（UTF-16 需按字节交换还原）
> - `15_spec/功能规格.md` —— 由上面两份整理的规格
>
> **判断规矩**：本表里没有的功能，一律不做。SC 有而我们没有的，才补。
> 反编译产物只读，实现独立编写（宪章 §5）。
>
> **行为侧（工序、命令行、注册表、端点）见 [`SC行为对照.md`](SC行为对照.md)**（2026-12-02 逆向基线）。

状态图例：✅ 已实现并验收 ｜ ⬜ 待做 ｜ ⛔ 明确不做

---

## 一、系统体检（`Gb_Osallinfo`）

### 系统信息（`Gb_Osbasicinfo`）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 系统名称 | `Lab_Osname` | ✅ |
| 内核版本 | `Lab_Osntver` | ✅ |
| 系统位宽 | `Lab_OsBit` | ✅ |
| 封装支持 | `Lab_SysprepSupport` / `Supportok` / `Supportno` | ✅ |
| 系统分区 | `Lab_Osdrives` | ✅ |
| 当前用户 | `Lab_OsUser` | ✅ |
| 运行环境 | `Lab_RunEnviron` | ✅ |
| 使用容量 / 相对容量 | `Lab_Osusesize` / `Lab_OsRelativesize` | ✅ |
| **一键修复** | `Btn_OsRepair` + `[Word] RepairendA/B`（"优化完成，已修复 N 个问题"） | ✅ 按钮 + 结果面板；判定与执行在 `core/repair`，与 `--repair` 共用 |
| 立即处理 / 执行中 / 执行完成 | `[Scandata] Btn_Execute` / `executing` / `Execution` | ✅ 三次文案在列表「处理」列上；SC 那是每行动态创建的按钮（见 §11.21） |

### 体检项（`[Scandata]`）

| 分组 | 项 | SC 键名 | 状态 |
|---|---|---|---|
| 封装环境体检 | 缺少必备文件 | `Packageinspect` / `NotExistFile` | ✅ |
| | 克隆版 | `SecondSysprep` | ✅ |
| | 杀软干扰 | `ExistSafeSoft` | ✅ |
| 系统设置体检 | 休眠占用大小 | `Ossetinspect` / `Dormancyon` | ✅ |
| | Dllcache 占用大小 | `optimize_Dllcache` | ✅ |
| 开机启动项体检 | 启动项_文件 | `Osstartrun_Path` | ✅ 四个 Run 类键 × 两个 hive × 两个 WOW64 视图 + 两个启动文件夹（当前用户 / 所有用户）；已禁用的单独计数（见 §11.22） |
| | 启动项_服务名 | `Osstartrun_Sname` | ✅ |
| | 启动项_计划任务 | `Osstartrun_Task` | ✅（ACL 只给 SYSTEM，非提权时如实报无法判定） |
| 系统插件体检 | BHO 插件 | `Osobj_BHO` | ✅ |
| | BE 插件 | `Osobj_BE` | ✅ |
| | ActiveX 插件 | `Osobj_ActiveX` | ✅ |
| 结果文案 | 发现 N 个问题 / 各项正常 / 部分需手动修复 | `ScanResultsA~D`、`Normaltip` | ✅ |

### 系统优化项（33 条，SC 自带数据表）

SC 把优化项存成一条条 `reg|寄存器号|类型|路径|键名|值` 的记录（寄存器号 2 = HKCU、
3 = HKLM），命令类的记录写 `cmd|...`。整张表一共 **33 条**：25 条普通记录 +
6 条「命名记录」+ 2 条命令记录。

先看 25 条普通记录（数据而不是猜测；# 是记录在原表里的序号）：

| # | SC 描述键 | 注册表位置 | 键名 | 值 |
|---|---|---|---|---|
| 3 | `optimize_diskouttime` | `SYSTEM\ControlSet001\Control\Session Manager` | `AutoChkTimeOut` | `5` (int) |
| 4 | `optimize_diskrw` | `Software\...\Policies\Explorer` | `NoLowDiskSpaceChecks` | `1` (int) |
| 5 | `optimize_Memory` | `SYSTEM\ControlSet001\Control\Session Manager\Memory Management` | `IoPageLockLimit` | `134217728` (int) |
| 6 | `optimize_Closetool` | `Control Panel\Desktop` | `AutoEndTasks` | `1` (str) |
| 7 | `optimize_Process` | `Software\Microsoft\Windows\CurrentVersion\Explorer` | `DesktopProcess` | `1` (int) |
| 8 | `optimize_AutoRefresh` | `SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon` | `AutoRestartShell` | `1` (int) |
| 9 | `optimize_Toolwtime` | `Control Panel\Desktop` | `HungAppTimeout` | `3000` (str) |
| 10 | `optimize_Toolwkilltime` | `Control Panel\Desktop` | `WaitToKillAppTimeout` | `10000` (str) |
| 11 | `optimize_Pro` | `SYSTEM\ControlSet001\Control\PriorityControl` | `Win32PriorityControl` | `38` (int) |
| 12 | `optimize_BsReboot` | `SYSTEM\ControlSet001\Control\CrashControl` | `AutoReboot` | `0` (int) |
| 13 | `optimize_EditReg` | `SYSTEM\ControlSet001\Control\SecurePipeServers\winreg` | `remoteregaccess` | `1` (int) |
| 14 | `optimize_AeDebug` | `SOFTWARE\Microsoft\Windows NT\CurrentVersion\AeDebug` | `Auto` | `0` (str) |
| 16 | `optimize_NTFS` | `SYSTEM\ControlSet001\Control\FileSystem` | `NtfsDisableLastAccessUpdate` | `1` (int) |
| 17 | `optimize_Datasave` | `SOFTWARE\Microsoft\Windows\CurrentVersion\OptimalLayout` | `EnableAutoLayout` | `1` (int) |
| 18 | `optimize_MaxCached` | `SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer` | `Max Cached Icons` | `2000` (str) |
| 19 | `optimize_IEConnect` | `Software\Microsoft\Windows\CurrentVersion\Internet Settings` | `MaxConnectionsPer1_0Server` | `10` (int) |
| 20 | `optimize_Drvcat` | `Software\Policies\Microsoft\Windows NT\Driver Signing` | `BehaviorOnFailedVerify` | `0` (int) |
| 21 | `optimize_USBauto` | `SYSTEM\ControlSet001\Services\USBSTOR` | `AutoRun` | `1` (int) |
| 22 | `optimize_Winstime` | `SYSTEM\ControlSet001\services\NetBT\Parameters` | `NameSrvQueryTimeout` | `3000` (int) |
| 24 | `optimize_NetTTL` | `SYSTEM\ControlSet001\services\Tcpip\Parameters` | `DefaultTTL` | `64` (int) |
| 26 | `optimize_NetOpts` | `SYSTEM\ControlSet001\services\Tcpip\Parameters` | `Tcp1323Opts` | `1` (int) |
| 28 | `optimize_Dellnk` | `Software\Microsoft\Windows\CurrentVersion\Explorer` | `Link` | `00000000` (binary) |
| 29 | `optimize_Mousetime` | `Control Panel\Mouse` | `mousehovertime` | `100` (str) |
| 30 | `optimize_MenuShow` | `Control Panel\desktop` | `MenuShowDelay` | `0` (str) |
| 32 | `optimize_Cmsgsd` | **`HKLM`** `Software\Microsoft\Windows\CurrentVersion\Policies\system` | `disablecad` | `1` (int) |

再看 6 条「命名记录」—— 记录的第二段不是数字而是名字，一个记录写多个值，
写什么由 SC 的固定代码决定（反汇编见 §11.23）：

| # | 记录 | 写什么 | 落点 |
|---|---|---|---|
| 15 | `reg\|DoReport` | `DoReport=0`、`ShowUI=0` | `HKLM\SOFTWARE\Microsoft\PCHealth\ErrorReporting` |
| 23 | `reg\|Netfast` | `SackOpts=1`、`TcpMaxDupAcks=2` | `HKLM\SYSTEM\...\services\Tcpip\Parameters` |
| 25 | `reg\|PMTU` | `EnablePMTUDiscovery=1`、`EnablePMTUBHDetect=1` | 同上 |
| 27 | `reg\|Netcmd` | `MaxThreads=30`、`MaxCollectionCount=32`、`MaxCmds=30` | `HKLM\SYSTEM\...\LanmanWorkstation\Parameters` |
| 31 | `reg\|aero` | `ListviewAlphaSelect=0`、`TaskbarAnimations=0`、四个 `VisualEffects\<子键>\DefaultApplied=0`、`VisualFXSetting=2` | `HKCU\Software\...\Explorer\...` |
| 33 | `reg\|sdmsg` | `ShutdownReasonUI=0`、`ShutdownReasonOn=0` | `HKLM\Software\Policies\Microsoft\Windows NT\Reliability` |

两条命令记录：`cmd|powercfg /hibernate off`（休眠项，`envcheck` 的休眠检查消费）、
`cmd|sfc /purgecache`（工序 6 的 ClearDllcache）。

> **上一版这节写错了一句**：说「另有 6 条语言键在二进制里没有记录」——那是只认
> `reg|2|` / `reg|3|` 这种带寄存器号的记录造成的误判。`reg|aero` 这类命名记录一直都在，
> 值也确实存在（在写入函数里，以立即数的形式）。现在 34 个 `optimize_*` 语言键
> **全部**能对上记录，`tweaks::unresolvedLabels()` 返回空。

> 实现约定一：`ControlSet001` 一律改写为 `CurrentControlSet` —— 目标机的当前控制集
> 不一定是 001，照抄会把设置写到一份没被使用的控制集里。这是唯一一处刻意偏离
> SC 数据的地方，原因写在代码注释里。
>
> 实现约定二：`disablecad` 落 **HKLM**。记录写的是 `reg|3`，SC 自己的体检代码也用
> `0x80000002`（HKLM）读；照直觉写成 HKCU 会让体检和修复一起错，两边同时错就看不出来。
>
> 实现约定三：SC 的「语言键 ↔ 记录」配对常有语义错位（`disablecad` 配
> `optimize_Cmsgsd`、`NoSimpleNetIDList` 配 `optimize_RefreshFile`、
> `NoLowDiskSpaceChecks` 配 `optimize_diskrw`）。我们照抄配对，不替厂商纠正文案。

---

## 二、目标系统设置

### 系统信息（`Gb_Targetsys_info`）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 注册名称 / 注册单位 / 序列号（需含 `-`） | `Ed_Owner` / `Ed_Organization` / `Ed_ProductKey` | ✅ |
| 计算机名（系统默认随机 / 前缀随机 / 完全固定） | `Cb_Pcname` + `Pcname_0..2` | ✅ |
| 启动菜单时间 | `Se_Boottime` | ✅ |
| OEM 设置入口 | `Btn_OemSet` | ✅（见「OEM」一节） |

### 首次进桌面（`Gb_Targetsys_Desktop`）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 运行设备管理器 | `Cb_ShowDevmgmt` | ✅ |
| 运行完成后重启 | `Cb_Reboot` | ✅ |
| 设置指定分辨率 / 刷新率 / 颜色质量 | `Cb_SetResolution` / `Ed_Refresh` / `Ed_ColorQuality` | ✅ |
| 黑屏急救 Ctrl+F11 | `Cb_ResolutionSos` | ✅ |
| **同步封装前 IE 主页网址** | `Cb_Saveiehp` | ✅ 三个落点：默认用户配置单元 + `HKLM\...\Internet Explorer\Main` 的 `Start Page` 与 `Default_Page_URL`。实测 Win10 22H2 / Win11 这条键**没有**拒绝写入的 ACL（SYSTEM 就是 FullControl），旧注释里的「写不进只告警」是误判（见 §11.24） |
| **同步封装前 IE 收藏夹数据** | `Cb_SaveieFavorites` | ✅ 改默认用户的 `Favorites` 路径，**并把封装前的收藏夹树复制到新位置**（`optimization.moveFavorites.data`，同名不覆盖）。公共位置（`C:\Users\Public\Favorites`）无效：Win10 默认没这个目录、也没有 `CommonFavorites` 值、微软明确说这功能从来没接上 → 配到那里会明确告警（见 §11.25） |

### 系统优化（`Gb_ScTools` 与相邻控件）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 清理多余的 SRS 驱动 | `Cb_ClearSrs` | ✅ |
| 询问是否创建宽带连接（静默 / 倒计时） | `Cb_CreateConnection` + `Rb_Silence_nc` / `Rb_Show_nc` | ✅（静默=写默认用户电话簿；展示=首登跑 `rasphone -a` 弹向导） |
| 自动设置网络位置 | `Cb_SetNetWork` | ✅ |
| 关闭系统重启对话框 | `Cb_CloseRestartbox` | ✅ |
| **将文件固定到任务栏 / 取消固定**（含文件清单） | `Cb_Locktaskbar` / `Cb_Unlocktaskbar` / `Items_Lockfile` / `Items_UnLockfile` | ✅（只做机制：写默认用户的 `User Pinned\TaskBar`，清单必须由用户填；SC 用它推推广快捷方式，那部分不做） |
| **智能转移我的文档**（智能 / 指定目录） | `Cb_MoveDocuments` + `Rb_SmartMoveDocuments` / `Rb_DiyMoveDocuments` | ✅ |
| **智能转移 IE 收藏夹**（智能 / 指定目录） | `Cb_MoveFavorites` + `Rb_SmartMoveFavorites` / `Rb_DiyMoveFavorites` | ✅ |
| 智能转移虚拟内存（智能 / 指定盘） | `Cb_MovePageFile` + `Rb_SmartMovePageFile` / `Rb_DiyMovePageFile` | ✅ |
| **虚拟内存值（物理内存倍数 / 固定值）** | `Rb_PageFilevarValue` / `Rb_PageFileconstValue` + 四个数值框 | ✅ 倍数额是浮点（SC 用 StrToFloat，1.5 倍合法）；`lo/hi = Round(物理内存MB × 倍数)`；`PagingFiles` 写两条（系统盘 2 MB 存根 + 目标盘，同盘时只写一条）；放不下则告警并跳过（见 §11.26） |
| 关闭笔记本小键盘 / 开启笔记本休眠 | `Cb_CloseKeypad` / `Cb_Dormancy` | ✅ |
| **自动设置 IP**（固定 / 随机 / IP 段 + 掩码 / 网关 / DNS） | `Cb_AutoSetip` + `Rb_Setip` / `Rb_SetRandomip` / `Lab_Startip`… | ✅（随机模式=同 /24 取址；SC 原始算法未见，已在代码注释与本节写明） |
| 联网安装缺失的硬件驱动 | `Cb_Driveinstall` | ⛔ 推广（驱动总裁），宪章 §7 |
| 联网安装总裁软件安装器 | `Cb_Mboxinstall` | ⛔ 推广（软件魔盒），宪章 §7 |

---

## 三、运行计划（`Lab_RunPlan`）

| 维度 | SC 取值 | 状态 |
|---|---|---|
| 5 个阶段 | 部署前 / 部署中 / 部署后 / 登录时 / 进桌面 | ✅ |
| 任务类型 | 运行程序 / 导注册表 / 删除文件 / 删除目录 | ✅ |
| 运行方式 | 正常 / 隐藏 / 最小化 / 最大化 | ✅ |
| 运行等待 | 等待完成 / 不等待 / 自定义秒数 | ✅ |
| 善后处理 | 保持默认 / 删除文件 | ✅ |
| 执行路径 | 系统路径 / 外置U盘 / 外置光盘 / 所有盘符 | ✅ |
| 任务列表编辑（编辑 / 上移 / 下移 / 删除 / 删除所有） | `Tasklist_menu_*` | ✅ |

---

## 四、部署设置（`Gb_DeploySet`）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 四格进度 / TrueTrans / 多彩进度条 / 图片控件 | `Items_Line11~42` | 🟡 模块1/3/4 已按 SC 真机实测帧重画（§11.34/§11.36/§11.37）；**模块2 TrueTrans 本版不做**（§11.38 头部：Win10 上钩子注入不进任何进程，取不到活体证据） |
| 单图 / 多图（切换速度）/ 系统默认 | `BackgroundType_0..2` / `Lab_PicSpeed` | ✅ |
| 顶部文字标题 / 部署分辨率 / 文字颜色 | `Cb_DeployTitle` / `Lab_DeployResolution` / `Lab_DeployFontcolour` | ✅ |
| 跳过 OOBE / 自动新增用户 / 开启 Administrator | `Cb_Skipoobe` / `Cb_AddUser` / `Cb_Admin` | ✅ |
| **禁止在虚拟机里部署** | `Btn_DisableVmrun` | ✅（CPUID hypervisor 位 + 厂商串判定） |
| **校验文件防篡改**（锁定文件 + MD5 + 篡改提示） | `Cb_Tampering` + `Items_Tampering` / `Items_FileMd5` / `Lab_TamperingTip` | ✅（部署前闸门，MD5 用 RFC 1321 实现，与 certutil 交叉验证） |
| **四套模块各自的配色与文字设置** | `Gb_DM1_Fontset` / `Gb_DM1_Probarset` / `Text1~4_DM1_*` / `Pbtype_*` / `Pictype*` | ✅ 每套模块四条颜色 + 四段文案（`deploy.moduleStyles`）；模块1/2 两页按 DFM 坐标建出 50 个控件；Pbtype 三种样式（直角/圆角/自定义图）真的改画法；Pictype 两组各五色（SC 换位图、我们换主色）。见 §11.27 |
| 模块附加开关（安装计时 / 已用时间 / 系统时间 / 快捷键启动） | `Cb_DM1_Timer` / `Cb_DM2usetime` / `Cb_DM2systime` / `Cb_Openhotkey` | ✅（三个时间开关各自独立、快捷键三格裸 F 键 + ShellExecute；见 §11.28） |

---

## 五、封装（`Gb_Sysprep_*`）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 封装方式：传统 / 防流氓 / 大客户高级 | `Rb_Sysprep_Type1..3` | ✅ 传统、✅ 防流氓、⬜ 大客户高级（依赖 SC 的 Vip 授权写入器/ScKey.ks，无独立功能证据，见 §八） |
| 生成新 SID | `Cb_Createnewsid` | ✅ |
| **卸载本机设备驱动** | `Cb_Uninstalldriver` | ✅（解析 `INF\oem*.inf` 找第三方包 → `pnputil /delete-driver`；存储类强制跳过，删了会 0x7B） |
| 加载 SRS 磁盘控制器驱动 | `Cb_LoadSrsDrv` | ✅ |
| 转移桌面文件到所有用户 | `Cb_Cutdesktopfile` | ✅ |
| 封装后清理系统垃圾文件 / 清理 DLLcache | `Cb_Cleanjunkfiles` / `Cb_Dllcache` | ✅ |
| 自动登录 Administrator（密码 / 次数） | `SA_Lab_AdminAutoLogon` / `SA_Lab_Adminpw` / `SA_Lab_Lnum` | ✅ |
| **部署主控被劫持**（继续 / 终止 + 弹提示） | `SA_Gb_hijack` / `SA_Rb_hijack_type1..2` / `SA_Lab_ShowTip` | ✅（比对 osptd 自身 MD5；terminate 弹窗并中止） |
| OEM 智能识别（属性 / 壁纸 / 部署图片） | `SA_Gb_oem` / `SA_Lab_oemlogo` / `SA_Lab_oembgpic` / `SA_Lab_oemDeploy` | ✅ 三项（壁纸/部署图片只做机制，素材必须用户自备，本仓库不含品牌图） |
| 工作组 / 加入域（域用户 + 密码） | `Rb_WorkGroup` / `Rb_Domain` / `Lab_Domain_user` / `Lab_Domain_pw` | ✅ |
| 每设备或每用户 / 每服务器（同时连接数） | `Rb_EveryOne` / `Rb_EverySer` | ✅（写进 NT5 的 Sysprep.inf `[LicenseFilePrintData]`；只有 2003/Server 认这一节，客户端系统明确不写；见 §11.29） |
| 封装后：停留 / 重启 / 关机 | `Items_AfterSysprep1..3` | ✅ |

### OEM 设置（`Btn_OemSet`）细分

| 分组 | 项 | SC 键名 | 状态 |
|---|---|---|---|
| 系统属性信息 | 厂商名称 / 系统型号 / 厂商网址 / 服务时间 / 服务电话 | `Gb_Sysattribute` + `Lab_Oem*` | ✅ |
| | 厂商图片 | `Lab_OemLogo` | ✅ Win7/8/8.1 与 XP/2003（落点已实测：`%windir%\Web\Oemlogo.bmp` + `OEMInformation\Logo`；NT5 走 `system32\Oemlogo.bmp` + `oeminfo.ini`）。Win10+ 系统不再显示这块图，明确跳过并说明；见 §11.30 |
| 开始菜单信息 | 注册姓名 / 注册单位 | `Lab_OemRegname` / `Lab_OemRegunit` | ✅（写 `HKLM\...\Windows NT\CurrentVersion` 的 `RegisteredOwner` / `RegisteredOrganization`；与应答文件的 `<RegisteredOwner>` 同源；见 §11.31） |
| 技术支持信息 | IE 标题栏 / IE 底部 / 菜单名称 / 链接说明 / 右键说明 / 链接动作 / 菜单图标 | `Gb_Supportinfo` / `Lab_Oemietitle` … `Lab_Oemmenupic` | ✅（IE 标题与底部写默认用户 hive；菜单五项落 XP 的 OEM 链接 CLSID + `OemLink.ico`；`MM_Supportinfo` 只读列出要写进 `oeminfo.ini` 的几行；见 §11.31） |
| 预设品牌标识 / 清除 OEM / 预览 | `Lab_OemManufacturerlist` / `Cb_OemManufacturerlist` / `Btn_OemClear` / `Btn_OemPreview` | ✅（下拉读用户自己的 OEM 档案目录，选中即套用；清除与预览都改成走真实路径并验过，见 §11.32） |

---

## 六、其他（`PM_*` / 联盟）

| 项 | SC 键名 | 状态 |
|---|---|---|
| 导入配置文件（`.sc` / `.ini`） | `PM_Loadcon` | ✅ `.ini` 的 OEM 段 + **设置段**（`--import-sc`）；✅ **`.sc` 归档**（ZipCrypto + DEFLATE，见 §八） |
| 导出配置文件（`.sc` / `.ini`） | `PM_Saveconsc` / `PM_Saveconini` | ⬜（宪章只承诺导入） |
| 补丁安装 | `Pm_hotfix` | ✅ 核心 + `ospt --hotfix`（扫描 .msu/.cab/.exe → DISM /add-package）与高级设置页（清单/浏览/安装），见 §八 |
| 检查新版本 / 错误报告 / 论坛 / 官网 / 关于 | `PM_Cver` / `PM_Bug` / `PM_Bbs` / `PM_Url` / `PM_About` | ⛔ 非封装功能，宪章 §8 明确排除 |
| 登录装机联盟 / 特权 / 生成授权文件 | `Lab_UnLogin` … `Btn_Accredit` | ⛔ 联盟分成，宪章 §7 |
| 防止文件删除 / 防止注册表删除（`Page_Nodelfile` / `Page_Nodelreg`） | 需要内核驱动常驻 | ⛔ 宪章 §7 明令禁止内核驱动防删除 |

---

## 七、本仓库**删掉**的非 SC 功能

这些是前期误从其他工具（ES5P / Easy Sysprep）搬来的，SC 里没有，已删除：

| 已删功能 | 原落点 | 为什么删 |
|---|---|---|
| 映像捕获（`DISM /Capture-Image`） | `core/dism/capture.cpp`、`host/cli_capture.cpp` | SC 的字符串表里没有任何 WIM/映像捕获；`功能规格.md` 也无此项 |
| 隐私痕迹清理（地址栏/运行/最近文档/托盘） | `optimization.clearPrivacyTraces` | SC 的清理只有「垃圾文件」与「DLLcache」，没有痕迹清理 |
| Windows 更新缓存清理 | `optimization.clearUpdateCache` | 同上，SC 无 |
| 封装前清理 6 类（进程/卷影/事件日志/回收站/组件库/unattend 残留） | `core/prepare` 的 `clean*` | SC 只有 `Cb_Cleanjunkfiles` 与 `Cb_Dllcache` 两项 |

---

## 八、2026-12 重构源码（`D:\dev\scpt`）核对后的补齐

依据是 12 月那一轮 REA/Ghidra 重构工程 `D:\dev\scpt\reconstructed\`（只读参考、独立实现）。
本次补齐与仍然缺的内容逐条记在这里：

| 项 | SC 证据 | 我们落地 |
|---|---|---|
| **SC 配置 `.ini` 设置段导入** | `scpt/config/model.py`、`keys.py`（`[System]` / `[Deploy]` / `[Sysprep]` / 模块节 / `Tasklist1..5` / `UserList` / `TamperingList` / `Locktaskbarlist`） | `core/scimport` + `ospt --import-sc <Scset.ini> --out cfg.json`。含 Delphi 颜色 `$00BBGGRR`/`clWhite` → `#RRGGBB`、PcnameType 0/1/2、字节任务行 9 列映射、动态盘符命令、红线项丢弃并告警 |
| **`.sc` 配置归档导入** | `scpt/config/archive.py`：Abbrevia `TAbZipper` 带口令 PKZIP（ZipCrypto），口令 RVA `0x54403c` | `core/scimport` 的 ZipCrypto 解密 + 中央目录解析 + miniz raw DEFLATE；`--import-sc Scdata.sc`。只读不写（宪章不做导出） |
| **补丁安装** | `scpt/modules/hotfix.py`：扫描 `.msu`/`.cab`/`.exe`；`dism /online /add-package /packagepath:"…"` 与 `dism /image:"…" /add-package /packagepath:"…"`；重启片段 `shutdown /r /t 0` / `pecmd.exe shut r`；`[HotFix.Install]` 日志 | `core/hotfix` + `ospt --hotfix <目录> [--image] [--dry-run\|--execute] [--restart]`；退出码 0/3010/1641 记为成功（后两者标需要重启）。高级设置「补丁安装」页接上清单（补丁/大小/状态）、浏览目录与「安装(&R)」 |
| **任务动态盘符命令 `%SCU%` / `%SCCD%` / `%SCALL%`** | `scpt/core/win_dynamic.py`：SCU=可移动介质 Z→C 找参数、SCCD=光驱（`GetDriveTypeW==5`）、SCALL=C→Z 找参数 | 导入时映射成 `searchScope = usbDrive / cdRom / allDrives`；`runplan` 也直接识别这三种前缀（会按驱动器表展开）。裸可执行名（如 `cmd /c …`）允许按 PATH 查找 |
| **NT5 `Sysprep.inf` 模板** | `scpt/modules/sysprep_nt5.py` + `0x8ae148`：`[GuiUnattended]` 的 `OEMSkipRegional/AdminPassword/AutoLogonCount/EncryptedAdminPassword/TimeZone`、`[UserData]`、`[RegionalSettings] LanguageGroup`、`[Networking]`、`[Identification]`、`[Unattended] OemPreinstall/UpdateInstalledDrivers` | `sysprep_files::buildSysprepInf(hal, license, info)` 补齐全部节；工序 5 从配置填值（计算机名走 `unattend::resolveComputerName`，时区缺省取本机） |
| **NT5 sysprep 命令行** | `scpt/modules/sysprep_nt5.py`：`sysprep.exe -quiet -mini -nosidgen -reseal -noreboot`（有 SID 则省 `-nosidgen`） | `sysprep::Options.nt5 / createNewSid`；本机为 NT5 时自动切到该模板 |
| **垃圾清理落点** | `scpt/modules/cleanup.py`：Recent（含 Custom/AutomaticDestinations）、Office Recent、WER（用户 + ProgramData）、INetCache、NT5 Temporary Internet Files、Terminal Server Cache `*.bmc` | `prepare` 在 `sysprep.cleanTemp`（`Cb_Cleanjunkfiles`）下补对应 `DeleteTree` 动作；NT5 路径只在 `osMajor<6` 生成 |
| **仍不做（有原因）** | `Driveinstall`/`Mboxinstall`、`TrueTrans.exe` | 导入时丢弃并告警；宪章 §7 红线 / 已删除的会员版钩子 |
| **`[VKPBIZBE]` 9 个键的语义（第 24/27/28 轮）** | §31.2 把 9 个键逐一定了来源：全部是 SC 的「总裁装机联盟」账户/授权数据（`FCTJPTNN` = 绑定联盟账户开关，第 28 轮更正，不是防篡改开关；`IOHKZBPQ` = 联盟计费 ID 的 XOR 串 → ScTasks 调 `Dcinst_<ID>.exe /scfun`）；防篡改开关其实是 `[Deploy] Tampering` + `TamperingList`（`0x94d270 Cb_TamperingClick`） | 整节 9 个键全部丢弃并逐键告警（宪章 §7 第 8 项）；防篡改照旧只认 `[Deploy] Tampering` + `TamperingList` |
| **任务行列语义（第 24 轮）** | §28.2：列 0 = `0` 运行程序 / `1` regedit（`regedit.exe /s`）/ `2` 删文件 / `3` 删目录；列 4 = `'1'` 任务后删除（`cmd /c del /s /q`）；列 5/8 不读；列 7 `'*'` 通配 | 列 0 四型按实义映射（去掉「推断」告警）；列 4=`1` → `cleanup = "deleteFile"`；列 7 非 `*` 仍告警按通配处理 |
| **`.sc` 实机产物对齐（第 24–25 轮）** | `fresh/orig.sc`（Win7 实机 Win GUI 导出）：flag `0x000f` + data descriptor，成员 `Scset.ini` 2130 B，口令常量解出与运行期 Scset.ini 逐字节一致 | 我们的解密/解压（含 data descriptor 布局、modTime 校验字节）对其输出与 `.ini` 导入逐字节一致；新增 `scdata_descriptor.sc` fixture 钉住该布局 |
| **`RunType` 0/1/2 实机（第 26 轮）** | `w7_scset_safe.ini`（1）/`w7_scset_ent.ini`（2）由主窗体单选写盘 | 导入得到 `mode=antiRogue` / `volume`，与现映射一致 |
| **仍缺** | 大客户高级（Vip 写入器依赖 ScKey.ks 授权）、NT5 NTLDR 接管、语言包/皮肤铺设、SC 在线校时 | 第 26 轮实机确认：原程序自身在无联盟授权时 `防流氓/大客户` 两种封装方式在授权校验处就弹窗退出，注入链不可达；保留现状，不伪装已实现 |
| **第 29–33 轮（仅证据，无产品改动）** | §33–§37：主程序/负载 FillGaps、5,694 个残余碎片反编译（余 1,970 片定性与 RTTI 记录/字符串，分支目标落碎片 = 0）、`[VKPBIZBE]` AES-128-ECB（key = UTF-16LE `YUCYBZUW`）Unicorn 验证 | 碎片均非代码；AES 属 `[VKPBIZBE]` 红线材料，仍整节丢弃告警，不补功能 |
