# SC 3.0.0.178 行为对照（逆向基线）

> 本文件的每一条 SC 行为都标注了**逆向出处**。出处只有三类：
>
> | 标记 | 来源 | 可信度 |
> |---|---|---|
> | `[S]` | 脱壳后 `.text` / `.data` 的明文字符串（`Scpt_unpacked.exe`） | 直接证据 |
> | `[L]` | 厂商自带语言文件 `LANGS_SCCHS`（28,796 B，UTF-16LE，`[Word]/[Tip]/[Scandata]` 节） | 直接证据 |
> | `[D]` | 动态取证（Win10 19045 Procmon，2026-12-02 那一轮） | 直接证据 |
> | `[C]` | 由前两类推导的工艺顺序（进度文案顺序 + 日志命名） | 推断，需实跑确认 |
>
> 反编译产物只读、不抄。本文件的实现侧一律指向 OpenSysprep 自己的模块，
> 不引用原软件代码结构。

状态图例：`✅ 一致` ｜ `🟡 部分` ｜ `⬜ 缺失` ｜ `⛔ 禁止（宪章 §7）`

---

## 一、SC 的封装工序（13 步）

这是 SC 封装的骨架。顺序取自 `[L] [Word]` 节的进度文案排列（SC 用这些文案驱动
主界面的"总进度"），并被他自己的日志节名交叉印证：

| # | 工序 | SC 进度文案 `[L]` | 行为细节 `[S]` |
|---|---|---|---|
| 1 | 改 IDE 控制器 | `HdcChangeing=正在更改IDE控制器为标准模式` | `\inf\Schdc.inf`、`mshdc.inf`；日志 `[Sysprep.ChangeHdc] Begin/End`、`Error:File extraction failed!` |
| 2 | 卸载本机驱动 | `RemoveDrivers=正在卸载驱动` | `[Sysprep.RemoveDriver]`、`Read Hwid Fail!`、`[Sysprep.Enum] Delolddrives Fail` |
| 3 | 改电源模式 | `StandardPCChangeing=正在更改电源模式` | `\inf\dtecthal.inf`；`[Sysprep.ChangeStandardPC] The device has been changed!` |
| 4 | 写应答文件 | `WriteUnattend=正在写入无人值守文件` | **[M] 已实测**：先生成到 `%LOCALAPPDATA%\Temp\ScSysprep.xml`（sysprep 日志里的写法是 `C:\Users\ADMINI~1\AppData\Local\Temp\ScSysprep.xml`，8.3 短名），再复制到 `%windir%\Panther\unattend.xml`；三段 pass = `generalize`/`specialize`/`oobeSystem`，全文见 §九 |
| 5 | 写封装文件 | `Decodesysprep=正在写入封装文件` | `[Sysprep.Decodesysprep] Begin/End/Error`、`TSyspreping` |
| 6 | 清 DllCache | `ClearDllcache=正在清理DllCache目录` | `[Sysprep.ClearDllcache] Begin/End`、`Cb_Dllcache` 对应 `清理DLLcache目录并在部署时还原` |
| 7 | 系统配置 | `Systemsettings=正在进行系统配置` | 见第三节（注册表/网络/GPO/AppAssociations/StartLayout 等 10 个子块） |
| 8 | 执行 sysprep | `RunSysprep=正在系统封装` | **[M] 已实测**：NT6 命令行选项经 `SYSPRP ParseCommands` 逐项确认 = `GENERALIZE` / `OOBE` / `QUIET` / `QUIT` / `UNATTEND`（**没有** `/reboot`）；`/unattend:` 指向 `%LOCALAPPDATA%\Temp\ScSysprep.xml`<br>NT5：`sysprep.exe -quiet -mini -nosidgen -reseal -noreboot`（有 SID 则省 `-nosidgen`）<br>结果判定：`\System32\sysprep\Sysprep_succeeded.tag`（实测生成）、`\System32\sysprep\panther\setuperr.log` |
| 9 | 处理 HAL | `Setpchal=正在处理硬件抽象层` | `SYSTEM\ControlSet00x\Enum\{ACPI_HAL,PCI_HAL,Root\ACPI_HAL,Root\PCI_HAL}` + `reg delete ... /f` 清 4 组 × 4 控制集；`[Sysprep.Shal] Set HAL Fail` |
| 10 | 加载 SRS | `LoadsrsDrivers=正在加载磁盘控制器扩展驱动` | `[Sysprep.LoadsrsDrivers]`、`-ms|`、`OS Win7|OS Win8|OS Win8.1|OS Win10|` 分版、`No Support |`、`OsDrive` 选目标盘 |
| 11 | 调整系统驱动 | `LoadmsDrivers=正在调整系统驱动` | `[Sysprep.Systemsettings] Driver` / `Driver Path` |
| 12 | 加载部署组件 | `AddDeployfiles=正在加载部署组件` | 见第二节的部署件清单 |
| 13 | 清理临时文件 | `ClearJunkfiles=正在清理系统临时文件` | `[Sysprep.ClearJunkfiles] Begin/End`、`del /f /q %windir%\uptmp.txt` |

> `[C]` 1–13 的**严格**先后需要一次带全量日志的实跑才能钉死。
> 现在能确定的是：1–3 属"改硬件抽象层族"，4–6 属"写盘族"，7 在 8 之前（配置必须先落盘），
> 9 在 8 之后（要等 sysprep 改完 Enum 再清 HAL 键），12 在 8 之后（部署件在封装后铺）。

---

## 二、部署阶段（封装后的运行时）

SC 在封装完成前把一批组件铺到目标盘，重启后由它们接管部署界面。

| SC 组件 `[S]` | 作用（由日志/文案推定） | `[C]` 置信度 |
|---|---|---|
| `ScDeploy.exe` | 部署主程序 | 高 |
| `ScTasks.exe` | 部署阶段任务执行器 | 高 |
| `ScProcessBar.exe` | 四格进度条界面（`Items_Line11/Line12`） | 高 |
| `ScColourPb.exe` | 多彩进度条界面（`Items_Line31/Line32`） | 高 |
| `Scpicm.exe` | 图片控件界面（`Items_Line41/Line42`） | 高 |
| `ScDeployBG.exe` | 部署背景图 | 高 |
| `ScDeployWorker.exe` | 部署工作线程 | 中 |
| `ScRestart.exe` | 重启处理 | 中 |
| `ScClosebox.exe` | 关闭系统弹框（`Cb_CloseRestartbox`） | 中 |
| `ScSkipWLAN.exe` | 跳过无线设置（对应 `<HideWirelessSetupInOOBE>`） | 中 |
| `SccNet.exe` | 宽带连接创建（`Cb_CreateConnection`） | 中 |
| `TrueTrans.exe` | Aero 风格控件模块（`Items_Line21`） | 中 |
| 语言包 / 皮肤 | `[Sysprep.AddDeployfiles] Langs`、`Skin` 目录 | 高 |

另有 `[Sysprep.AddDeployfiles]` 逐个打印的开关：`Driveinstall`、`Mboxinstall`、
`ResolutionSos`（黑屏急救，`[Sysprep.ResolutionSoS.exe]` + `.Lnk`）、
`SynchroFavorites`、`SynchroIEhomepage`、`Scdata Compress`。

**NT5 特例**：SC 会改 `NTLDR` 来接管部署引导——
`[Sysprep.Run] NTLDR file missing`、`NTLDR has been corrupted`、`NTLDR_SC already exists!`、
`Rename failed`、`The Boot file has been written`、`Error:BootFile extraction failed!`。
这是 NT5 没有 unattend 机制时的注入手段。

---

## 三、封装前设置（工序 7 的展开）

| 子块 | SC 行为 | 出处 |
|---|---|---|
| 系统优化 33 项 | `reg\|2\|integer\|...` / `reg\|3\|...` 形式的数据表 | 已逐条落地在 `docs/SC功能对照.md` |
| 网络位置 | `Cb_SetNetWork` + `SetNetWorktype`，`netsh` 类调用 | `[L]`/`[S]` |
| IP 设置 | `Cb_AutoSetip`、IP 段随机（`Startip/Endip/SubntMask/DefaultGateway/DNS`） | `[L]` |
| GPO 刷新 | `[Sysprep.Systemsettings] GPedit Begin/End` | `[S]` |
| 默认应用关联 | `Get-DefaultAppAssociations`、`Get-DefaultAppAssociations Fail` | `[S]` |
| 开始菜单布局 | `Get-StartLayout`、`Get-StartLayout Fail`（Win10 专用） | `[S]` |
| 输入法同步 | `Saveinput` | `[S]` |
| 系统设置落盘 | `Savesysset`、`ClearReg` | `[S]` |
| 桌面文件转移 | `[Sysprep.DesktoptoAll] True`（`Cb_Cutdesktopfile`） | `[S]`/`[L]` |
| HKCU 导出/重载 | `reg export HKEY_CURRENT_USER`、`reg.exe LOAD HKU\SCRUNTEMP` / `UNLOAD` | `[S]` |
| 时区/语言 | `SYSTEM\CurrentControlSet\Control\TimeZoneInformation`、`Control\Nls\*`、`Control\MUI\*` | `[S]` |
| 安全精简 | `BitLocker`、`FVE`、`wscsvc`、`srservice`、`USBSTOR`、`intelppm` 键的处理 | `[S]` |
| Office/其他兼容 | `Software\MlSkin`、`WinRAR\DialogEditHistory\ExtrPath` 等 | `[S]` |

---

## 四、SC 的对外通信与账号

| 端点 `[S]` | 用途 | 处置 |
|---|---|---|
| `lm.sysceo.cn/apps/getaid?name=` | 渠道号/推广 ID | ⛔ 宪章 §7 第 8 项 |
| `lm.sysceo.cn/apps/getScauth?scid=` | 特权授权校验 | ⛔ 联盟分成 |
| `api.sysceo.cn/apps?us=` | 推广软件清单 | ⛔ |
| `con.sysceo.cn/sc/version.html?` | 版本检查 | ⛔ 非封装功能 |
| `www.sysceo.cn/scauth?id=` / `User/forgetpwd.html` | 账号 | ⛔ |
| `www.sysceo.com/Software-softwarei-id-127.html` | 软件推荐位 | ⛔ |
| `tools.2345.com/rili.htm` / `www.114time.com` / `www.gygy.cn/rili/` / `www.timedate.cn` | 取网络时间（校时） | ⬜ 可保留能力，换成本地或标准 NTP |

`[D]` 实测：启动即连 `220.200.120.188:80`（拿到 970+912 字节后断开）与
`147.5.47.59:8312`（4 次重连全失败），日志落 `[Server] Connection server failed`。

---

## 五、逐项对照

### 5.1 封装工序

| # | SC 工序 | OpenSysprep 落点 | 状态 |
|---|---|---|---|
| 1 | 改 IDE 控制器 | `core/gates`（`applyStorageStandard`：临界设备库按映像里真实存在的驱动补 0101/0104/0106/0108 四条；离线映像写它自己的 SYSTEM hive） | ✅ 机制等价：不改当前控制器，只给目标机留标准控制器兜底（见 §11.19 / §11.33） |
| 2 | 卸载本机驱动 | `core/drvinv`（SetupAPI 枚举 + 驱动键 InfPath + 问题码）+ `core/prepare` | ✅ 按 HWID 归包，三条安全规则，Win7/Win8+ 两种语法；删前记账、删后两个方向核对（见 §11.19） |
| 3 | 改电源模式 | `core/gates`（`applyAcpiStandard`：补 `acpi#*pnp0a03`→acpi；NT5 写 `UpdateHAL`/`UpdateUPHAL`） | ✅ 机制等价：NT6 的 HAL 由 ACPI 提供，只保证它在引导期加载（见 §11.19） |
| 4 | 写应答文件 | `core/unattend`（712 行）、`ospt --gen-unattend` | ✅ |
| 5 | 写封装文件 | `core/sysprep_files`（组件核对 + 应答文件随映像落 `System32\sysprep` + NT5 `Sysprep.inf`） | ✅ 文件落盘并读回；缺组件在这一步就失败（见 §11.19） |
| 6 | 清 DllCache | `core/gates`（`clearDllCache`：存在且开 `--allow-risky-steps` 才清，否则报组件存储的账） | ✅ 见 §11.19 |
| 7 | 系统配置 | `core/prepare`（3379 行，registry/command/move/copy/createDir）+ `core/tweaks` | ✅ |
| 8 | 执行 sysprep | `core/sysprep`（`run()` 调 sysprep.exe，按 `Sysprep_succeeded.tag` 判成败；遗留 tag 先删、耗时与 setupact.log 一并取证，见 §11.12） | ✅ 2026-12-06 实测 generalize：退出码 0、105 秒、tag 生成 |
| 9 | 处理 HAL | `core/gates`（`auditHal`：封装后核对 HAL 与设备树，一个键都不删） | ✅ 机制等价：删键实测伤系统，改成核对（见 §11.19） |
| 10 | 加载 SRS | `core/srsinject`（1399 行，模式 A/B）、`ospt --inject-drivers` | ✅ |
| 11 | 调整系统驱动 | `core/drvpack`（在线注入）+ `core/srsinject` 的解析 | ✅ |
| 12 | 加载部署组件 | `core/runtime/deploy_install`（铺 osptd + 计划 + 启动器）+ `deploy_register`（登录登记）+ `core/deploy`（跑 runplan） | ✅ 8 文件铺设 + 真跑校验 + 登录登记；SC 那套组件逐件对照见 §11.13 |
| 13 | 清理临时文件 | `core/prepare` 的"封装清理"组 | ✅ |

### 5.2 部署运行时

| SC 组件 | OpenSysprep | 状态 |
|---|---|---|
| ScDeploy（主程序） | `osptd.exe` + `core/deploy` + `deploy/progress_ui.cpp`；三段文案 / 分辨率 / 重启策略见 §11.15 | ✅ |
| ScTasks（任务执行） | `core/runplan`（1041 行）+ 5 阶段脚本 + `osptd --register` | ✅ |
| ScProcessBar / ScColourPb / Scpicm / TrueTrans | `core/presentation/` 四模块：版面、配色、窗口样式各自决定（§11.16） | ✅ 同一 exe 四种渲染，不拆成 4 个进程 |
| ScDeployBG | 页面级背景图层（所有模块共用）+ 按 `oem::classifyBrand` 选品牌子目录（§11.17） | ✅ |
| ScRestart | `state.json` 账本 + `--resume` + `--allow-reboot` | ✅ 实测重启后续跑（§11.14） |
| ScClosebox | 静默重启时 `bForceAppsClosed=TRUE`，让系统关掉挡路的程序（§11.18） | ✅ 机制等价；之前判「把用户挡在系统外」是读错了 |
| ScSkipWLAN | 应答文件 `<HideWirelessSetupInOOBE>true`；不做「关窗口/杀进程」那套（§11.18） | ✅ |
| Dcinst / Mbinst | — | ⛔ 捆绑的在线安装器（驱动总裁 / 软件魔盒），§11.13 有版本资源证据 |
| SccNet（宽带连接） | `core/netcfg/pppoe.cpp`（224 行） | ✅ |
| NTLDR 接管（NT5） | — | ⬜ 且需评估是否值得做 |
| 语言包/皮肤铺设 | — | ⬜ |

### 5.3 功能面（UI 键 → 实现）

`docs/SC功能对照.md` 已按 205 个资源里的 `[Controls]` 全表逐键标注，本节不重复。
需要指出的三处与本次逆向的新发现：

| 项 | 现状 | 新证据 |
|---|---|---|
| `Cb_Skipoobe`（跳过 OOBE） | `core/unattend` 有 `<SkipMachineOOBE>` | `[S]` 确认 SC 同时写 `<SkipUserOOBE>` 和 `<HideWirelessSetupInOOBE>` |
| `Cb_Dllcache` | `core/gates` 的工序 6（目录不存在时报组件存储的账，见 §11.19） | `[S]` `[Sysprep.ClearDllcache]` 是独立工序 6，不是优化项 |
| `Cb_ResolutionSos`（黑屏急救） | ✅ | `[S]` 实现为 `ScRestart` 之外的一个独立 exe + 桌面 `.lnk`，热键 `CTRL+F11`；本工具部署页常驻 `Ctrl+F11` 热键（配置项无独立开关） |

---

## 六、禁止项：不实现，也不留接口

宪章 §7 的 8 项，逐条给出**逆向识别锚点**，供后续任何实现自查（出现即拒收）：

| 禁止行为 | SC 的逆向锚点 `[S]` | OpenSysprep 的处置 |
|---|---|---|
| 静默装浏览器扩展 | `bener.exe`、`SOFTWARE\Microsoft\Internet Explorer\Extensions` | ⛔ 不建该键、不投 bener |
| 改主页/默认搜索 | `bcfgs`、`Software\Microsoft\Internet Explorer\Main`、`HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Internet Explorer\MAIN[8]` | ⛔ `prepare` 里 `Saveiehomepage` 只做**同步用户原有主页**，不写死目标 |
| 破 Edge Secure Preferences | `EdgeCipher` | ⛔ |
| 预置收藏夹 | `DATA_133`、`\Favorites\` 铺设 | ⛔ |
| 静默装推广软件 | `PUBCE`（软件魔盒 3.0.0.15）、`FUNR`、`FUNS`、`SoftInst\inst.vbs` | ⛔ 且 `prepare` 主动清理 `SoftInst` |
| 检测/规避安全软件 | `ExistSafeSoft`（体检项） | 🟡 只做**告知性检测**，不做规避；`tweaks` 里不得有杀软相关写操作 |
| 内核驱动防删 | `ScProtect.sys`、`Scufd.sys`、`[Sysprep.SafeModule] Driver install failed` | ⛔ 用用户态 MD5 校验替代（`Page_Tampering`） |
| 联盟分成/渠道号 | `lm.sysceo.cn/apps/getaid?name=`、`Scset.ini [VKPBIZBE]` 的 `OYUEOHOY=BaOHV8iE+BkvlBoJRL9jlg==` / `IOHKZBPQ=EB65DCEC` | ⛔ 配置文件里不设任何 ID 字段 |

`Scset.ini [VKPBIZBE]` 那组混淆键（`FCTJPTNN`/`OYUEOHOY`/`IOHKZBPQ`）是一组
凯撒位移命名 + 16 字节 base64 + 8 位十六进制的授权材料；OpenSysprep 的配置模型里
**不设**对应字段，导入 SC `.ini` 时直接丢弃该节。

---

## 七、差距清单（按开发顺序）

1. ~~工序 8 从 plan 变成 execute~~ —— **已做完**（§11.12）：`run()` 调 sysprep.exe、
   按 tag 判成败、抓 setupact/setuperr；单测用假 sysprep 覆盖四种判定，实机 generalize 实测通过。
2. **工序 5 + 4 合流** —— 把 `core/unattend` 产出的 xml 落到
   `%SystemDrive%\sysprep\` 与 `\Panther\unattend.xml`，并补 NT5 的 `Sysprep.inf` 分支。
3. **工序 9 处理 HAL** —— 清 4×4 组 `Enum\{ACPI,PCI}_HAL` 键；需在 sysprep 之后、关机之前。
4. **工序 1/3 改 IDE/电源模式** —— 依赖 `Schdc.inf`/`dtecthal.inf` 的离线注入，
   与 `core/srsinject` 的离线 hive 能力同源，可以复用。
5. **工序 2 按 HWID 卸载驱动** —— 先枚举 `Enum` 下非本机 HWID，再 `pnputil /delete-driver`。
6. **工序 6 清 DllCache** —— `Cb_Dllcache` 的"清理并在部署时还原"要两边都做，否则目标机缺文件。
7. ~~工序 12 部署件铺设~~ —— **已做完**（§11.6 / §11.13）：铺 8 个文件、铺完真跑一次校验、
   specialize 里登记登录任务；NT5 的 NTLDR 接管仍未评估。
8. **部署界面模块收敛** —— SC 有 4 套界面 exe，OpenSysprep 现在是一套 `progress_ui`；
   若要 1:1，建议做成同一 exe 的 4 种渲染模式，而不是 4 个进程。
9. ~~组件级收尾~~ —— `ScRestart` 已由账本 + 续跑等价实现（§11.13.2）；
   `ScSkipWLAN` 由 OOBE 选项覆盖；`ScClosebox` 明知是「挡住用户」而不做。

---

## 八、还需要实测才能定稿的部分

| 待验 | 怎么验 | 状态 |
|---|---|---|
| 工序 1–13 的严格顺序 | 在快照里点"开始封装"，抓 `Process Create` + 文件写入时序 | ✅ 已实跑，见 §九；时序粒度到秒，工序内部顺序仍需 Procmon（这次 trace 942MB 没拷出来） |
| 工序 4 的 unattend.xml 全文 | 跑一次封装，取回逐字段比对 | ✅ **已取回**，`C:\Windows\Panther\unattend.xml`，全文见 §9.3 |
| 工序 9 的删除范围 | 抓 sysprep 结束后的 `reg delete` 命令行 | ⬜ 未验（需 Procmon 的注册表事件） |
| `Scset.ini` 里 60 余个字段的真实语义 | 逐项开关试验 | ⬜ 未验。本次运行压根没生成 `Scset.ini`，说明它不是必经产物 |
| `Dcinst.exe` / `Mbinst.exe` 的角色 | 从 `ScDeploy.exe` 的调用点或资源里追 | ✅ 已定案（§11.13）：两者的 `VS_VERSION_INFO` 写着「驱动总裁在线安装程序 1.7.0.0」「软件魔盒在线安装程序 2.0.0.0」，是捆绑的在线安装器，不实现 |

> 上一次动态验证（`[D]`）只跑到主界面，没有点"开始封装"。**2026-12-03 已经补上**
> （见 §九）：完整封装跑通，unattend 全文、sysprep 命令行、落地文件都拿到了。
> 现在剩下的缺口只有工序内部的注册表级细节（Procmon 事件），不再有"没跑过"这件事。

---

## 九、完整封装实测记录（2026-12-03）`[M]`

这一节全部是跑出来的，不是推的。环境：VMware Win10 Enterprise 22H2 x64，
`ImageState=*_RESEAL_TO_AUDIT`（审核模式），快照 `clean-before-scpt`，
SC 为 `Scpt.exe` 3.0.0.178，界面全部取默认值，只点「开始封装」→ 确认框「确定」。

### 9.1 时间线

| 时刻 | 事件 | 证据 |
|---|---|---|
| 12:08:55 | 点「开始封装(&R)」 | 驱动器日志 `attempt 0 (mouse_event): start=0x9005C` |
| 12:08:56 | 弹出 `AppMsgForm` 确认框，点「确定」 | `modal candidate: hwnd=0x200AE title=AppMsgForm` |
| 12:09:04 | 出现 `#32770: Sysprep 正在工作 ...` | 窗口枚举快照 |
| 12:09:06 | sysprep 开始解析命令行 | `SPRP ParseCommands` |
| 12:09:07 | generalize pass 完成 `hr=0x0` | `RunUnattendGeneralizePass ... exits` |
| 12:10:59 | `sysprep.exe` 退出 | 进程快照里消失 |
| 12:11 | 铺部署组件（`Dcinst.exe`/`Mbinst.exe`） | 文件落地时间戳 |

整个过程约 3 分 5 秒，与 SC 界面上的进度文案节奏一致。

### 9.2 sysprep 命令行（逐选项确认）

`C:\Windows\System32\sysprep\Panther\setupact.log`：

```
SYSPRP ParseCommands:Found supported command line option 'GENERALIZE'
SYSPRP ParseCommands:Found supported command line option 'OOBE'
SYSPRP ParseCommands:Found supported command line option 'QUIET'
SYSPRP ParseCommands:Found supported command line option 'QUIT'
SYSPRP ParseCommands:Found supported command line option 'UNATTEND'
```

**没有 `/reboot`。** 之前 `[S]` 抓到的字符串里有 `/reboot` 变体，但默认配置走的是
`/quit`（不重启，交给自己控制的收尾）。同一天更早的几次运行里出现过 `'REBOOT'`，
那是人工在 sysprep 界面上点的，不是 SC 传的。

应答文件路径，同日志：

```
UnattendFindAnswerFile: Looking at explicitly provided unattend file
  [C:\Users\ADMINI~1\AppData\Local\Temp\ScSysprep.xml]...
SysprepSearchForUnattend: Using unattend file at [...ScSysprep.xml].
Sysprep is running a generalize pass with the following unattend file:
  [%windir%\panther\unattend.xml]
```

即：**先在 `%LOCALAPPDATA%\Temp\` 生成 `ScSysprep.xml`，用 `/unattend:` 传进去，
同时复制一份到 `%windir%\Panther\unattend.xml`。** 前者用完即删，后者留存。

### 9.3 SC 生成的 unattend.xml 全文（2,769 B）

取自 `C:\Windows\Panther\unattend.xml`，原文照录：

```xml
<unattend xmlns="urn:schemas-microsoft-com:unattend">
<settings pass="generalize" wasPassProcessed="true">
  <component name="Microsoft-Windows-PnpSysprep" ...>
    <DoNotCleanUpNonPresentDevices>true</DoNotCleanUpNonPresentDevices>
    <PersistAllDeviceInstalls>true</PersistAllDeviceInstalls>
  </component>
</settings>
<settings pass="specialize">
  <component name="Microsoft-Windows-Deployment" ...>
    <RunSynchronous><RunSynchronousCommand wcm:action="add">
      <Order>1</Order>
      <Path>%WinDir%\System32\ScTasks.exe /Reg</Path>
      <Description>InDeploy</Description>
    </RunSynchronousCommand></RunSynchronous>
  </component>
  <component name="Microsoft-Windows-Shell-Setup" ...>
    <CopyProfile>true</CopyProfile>
    <TimeZone>China Standard Time</TimeZone>
    <ComputerName>*</ComputerName>
  </component>
  <component name="Microsoft-Windows-UnattendedJoin" ...>
    <Identification><JoinWorkgroup>WorkGroup</JoinWorkgroup></Identification>
  </component>
</settings>
<settings pass="oobeSystem">
  <component name="Microsoft-Windows-Shell-Setup" ...>
    <FirstLogonCommands><SynchronousCommand wcm:action="add">
      <Order>1</Order>
      <CommandLine>%WinDir%\System32\ScTasks.exe /Logon</CommandLine>
      <Description>FirstLogon</Description>
    </SynchronousCommand></FirstLogonCommands>
    <OOBE>
      <ProtectYourPC>3</ProtectYourPC>
      <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>
      <NetworkLocation>Work</NetworkLocation>
      <SkipMachineOOBE>true</SkipMachineOOBE>
      <SkipUserOOBE>true</SkipUserOOBE>
    </OOBE>
    <RegisteredOrganization>SysCeo.com</RegisteredOrganization>
    <RegisteredOwner>Microsoft</RegisteredOwner>
  </component>
</settings>
</unattend>
```

**三根钩子撑起整个部署链**：`ScTasks.exe /Reg`（specialize，注册部署期任务）、
`ScTasks.exe /Logon`（oobeSystem，首次登录执行）、`CopyProfile`（把当前用户配置
复制成默认用户模板）。除此之外 SC 没往 unattend 里塞别的私货 —— 这比预想的干净。

### 9.4 落地文件（前后目录 diff，只列新增）

| 路径 | 大小 | 时刻 | 用途 |
|---|---:|---|---|
| `C:\Windows\AppPatch\Scchs.sc` | 28,796 | 12:08 | 中文界面语言包（与 `rsrc2\LANGS_SCCHS.bin` 逐字节相同） |
| `C:\Windows\AppPatch\AppAssociations.dll` | 12,073 | 12:08 | 文件关联重置 |
| `C:\Windows\AppPatch\AppStartLayout.dll` | 1,041 | 12:09 | 开始菜单布局重置 |
| `C:\Windows\AppPatch\Dcinst.exe` | 1,233,704 | 12:11 | 部署组件（新发现） |
| `C:\Windows\AppPatch\Mbinst.exe` | 1,212,016 | 12:11 | 部署组件（新发现） |
| `C:\Windows\System32\ScTasks.exe` | — | — | unattend 两处钩子调的就是它 |
| `C:\Windows\System32\ScDeploy.exe` | — | — | 部署期主程序 |
| `C:\Windows\System32\sysprep\Sysprep_succeeded.tag` | 0 | 12:10 | 成功判据 |
| `C:\Windows\Panther\unattend.xml` | 2,769 | 12:09 | 见 9.3 |

**这次没有生成**：`C:\Windows\Temp\~ScLog\`（日志目录）、`C:\Scset.ini`。
两者在 2026-12-02 那次「只看界面不点封装」的运行里出现过，说明它们是
**按需要才写**（比如切换了某些配置、或走了失败分支），不是必经路径。
`~ScLog` 目录与 `Scset.ini` 都**不是**封装的必经产物 —— 别再把它们当作「一定会写」。

### 9.5 与 `core/unattend` 产出的结构对照

拿 `ospt --gen-unattend` 生成一份同配置的应答文件，与 9.3 逐组件比：

| pass | component | SC | 我们 | 结论 |
|---|---|---|---|---|
| generalize | PnpSysprep | `DoNotCleanUpNonPresentDevices`, `PersistAllDeviceInstalls` | 同左 | **完全一致** |
| specialize | UnattendedJoin | `Identification` | `Identification` | **完全一致** |
| specialize | Shell-Setup | `CopyProfile`, `TimeZone`, `ComputerName` | `ComputerName`, `CopyProfile`, `RegisteredOrganization`, `RegisteredOwner` | `CopyProfile` 已补齐；其余见下 |
| specialize | Deployment | `RunSynchronous`（ScTasks.exe /Reg） | 无（本次没配计划任务） | 空组件已改为不输出 |
| oobeSystem | Shell-Setup | `FirstLogonCommands`, `OOBE`, `RegisteredOrganization`, `RegisteredOwner` | `Display`, `OOBE` | 见下 |

**三处有意偏离，都已定案：**

1. **`RegisteredOrganization` / `RegisteredOwner`**：SC 写死 `SysCeo.com` / `Microsoft`
   并放在 oobeSystem 段；我们取用户在「目标系统 → 注册信息」里填的值，放在 specialize 段，
   空则不写。原因是不能把别人的厂商名带给用户（宪章 §5）。
2. **`TimeZone`**：SC 写死 `China Standard Time`。我们目前完全不写。
   **待决**：写死不合用于非中文环境；更稳的做法是读本机 `TimeZoneKeyName`
   原样带给目标机（保持源机时区），但这是新增功能，未征得同意前不动。
3. **`ScTasks.exe` 两处钩子**：那是 SC 自带的部署件，我们没有等价物；
   我们走 `runPlan` 里 `phase=postinstall` 的任务生成 `RunSynchronous`，没有任务就不写这一整段。

### 9.6 复现方法

```
vmrun revertToSnapshot <vmx> clean-before-scpt
# 关 UAC / 设自动登录 / 关 Defender / 关息屏（见 docs 里的 scboot 脚本）
vmrun start <vmx>
# 通过 HKLM\...\RunOnce 拉起 C:\sc\scboot10.bat：
#   scinv3.bat 前后状态清单 → 起 Scpt.exe → scpack.exe 点开始封装并全程截图
vmrun copyFileFromGuestToHost ... C:\sc\pack\pack.txt
vmrun copyFileFromGuestToHost ... C:\Windows\Panther\unattend.xml
vmrun copyFileFromGuestToHost ... C:\Windows\System32\sysprep\Panther\setupact.log
```

驱动器 `scpack.cpp` 的两个关键点（踩过的坑）：
① 皮肤控件不吃 `BM_CLICK`，也不吃 `PostMessage` 的鼠标消息，必须 `SetCursorPos`+`mouse_event`；
② 自己的控制台窗口会盖住 SC，点击得先把控制台最小化、再把 SC 切到前台，
否则 4 次点击全打在控制台上。

---

## 十、主窗体实测几何（界面的唯一基准）

这一节是**界面复刻的基准数据**，全部从虚拟机里的活体窗口量与取色得到，不含任何推断。

取证方式：`probe4/scprobe2.cpp` 在 guest 内 `EnumChildWindows` 拿到每个 `TMlSkin*`
控件的类名、控件 ID、`GetWindowRect` 屏幕坐标与 `GetWindowText` 标题，
写到 `probe4/tree.txt`（804 行 / 753 个控件）；同时整屏 `BitBlt` 存成
`probe4/nav{0..4}_win.png`（800×540，逐页一张）。颜色一律 Python/Pillow 逐像素取样。

### 10.1 外壳（`TScmf`，800×540，整窗自绘，没有系统标题栏）

| 元素 | 实测几何 |
|---|---|
| 主窗体 | `TScmf` 800×540，客户区 = 整窗（`WS_POPUP` 形态，加 `WS_CAPTION` 会撑到 816×579） |
| 顶栏平涂 | y 0..100 全为 `(26,142,255)`，**是平涂不是渐变**（该色占整块区域 77%） |
| 蓝→白过渡 | y 101..129 共 **29 行**，从 `(202,228,254)` 逐行渐白到 `(254,255,255)`；y 130 起纯白 |
| 导航块 | `TMlSkinButton` 100×78，y=23，x = 16 / 122 / 228 / 334 / 440（Caption 全空，纯图标） |
| 导航图标 | 27×27，自块顶 +16 起（白色像素 y 39..65） |
| 导航文字 | 字形落在块顶 +55..+67（块 y 23..100、字 y 78..90） |
| 导航选中态 | 不是平涂一块亮蓝，而是**竖向渐变**：y 23..49 与顶栏同色 `(26,142,255)`，y 50 起加速加亮，y 100 到 `(85,169,250)` |
| 窗口按钮 | `TMlSkinButton` 32×26，y=0，x = 669 / 702 / 735 / 768（用户 / 菜单 / 最小化 / 关闭，**没有最大化**） |
| 页容器 | `TMlSkinPageControl` 800×398 @ y=107 |
| 页脚分隔线 | y=506 通宽 1px，色 `(227,227,227)` |
| 页脚左段 | 482×16 @ (36,516)，文案 `版本:3.0.0.178 [Windows 10 x64 桌面环境]`，墨迹 y 519..531，色 `(89,89,89)` |
| 页脚右段 | 268×16 @ (524,516)，文案 `Copyright © SysCeo.com All Rights Reserved.` |
| 页脚左侧小件 | `TMlSkinPanel` 14×14 @ (16,517) |

### 10.2 分组框：没有边框，只有「标题 + 一条渐隐细线」

容易被参考图带偏的一处。SC 的 `TMlSkinGroupBox` **不画闭合边框、不填底色**：

| 元素 | 实测 |
|---|---|
| 标题文字 | 色 `(89,89,89)`，字形占框顶 +2..+13（`Gb_Osbasicinfo` 顶在 y=9，墨迹 y 118..129） |
| 标题右侧细线 | 1px，位于框顶 +6，从「标题右缘 +3」起，起点色 `(86,168,208)`，沿 x 线性淡出到看不见（右组框 640→790 单调变亮） |
| 标题带高度 | 15px —— 组内控件的 DFM `Top` 是相对分组框**客户区**的，客户区从标题带下沿开始 |

> 这一条决定了布局算法：组内控件摆放要 `分组框 y + 15 + DFM Top`。
> 早期漏了这 15px，整组控件比 SC 高 15px；冒烟测试的「控件按图纸坐标摆放」
> 也是因为核对时没加这 15px 而误报 104 项。

### 10.3 主按钮：纯色胶囊

`封装体检(&S)` 实测（DFM 244,375 140×42）：

- 填充 **纯色 `(27,142,255)`**，不是渐变（4 倍放大看没有任何层次）
- 圆角 = 半高（胶囊形），**没有描边、没有阴影**
- 文字白色、常规字重

### 10.4 体检区示意图 `Pic_Scan`（DFM 84×66）

逐像素量出来的形状，全部在 84×66 设计空间里：

```
显示器外框   (1,1)-(82,52)   圆角 2
屏内一圈     (4,3)-(79,49)
颈部         (36,53)-(47,58)
底座         (28,59)-(55,63)
屏内闪电     6 点多边形，跨 (17,12)-(67,40)
线色         (103,103,103)
```

> 早前按「一张纸 + 放大镜」画是错的；而且用 `min(宽,高)` 取方形把 84×66 挤成 66×66，
> 形状整个变形。必须按设计空间等比缩放。

### 10.5 字体：宋体 9pt，不是微软雅黑

SC 是 Delphi 程序，皮肤字体是宋体。实测证据：`系统名称:` 五个字在
**宋体 9pt** 下墨迹宽 49px（正好装进 57px 的标签列），
**微软雅黑 9pt** 下是 57px+（装不下，直接被省略号截成「系统名…」）。

> 早期为了装下文字把标签列 57→74、值列 109→184 加宽，属于用版面迁就字体；
> 换回宋体后所有坐标都能回到 DFM 原值（`verify_ui_layout.py` 的 `DEVIATIONS` 表因此清空）。
> 「立即体检，检测系统封装环境」是唯一的例外档位：**20pt**，实测字形高 26px。

### 10.6 五页导航文案（活体 Caption，与 DFM 的 sheet 名不同）

| # | 导航文案 | DFM sheet |
|---|---|---|
| 1 | 当前系统 | `MlSkinTabSheet1`（图纸叫「母盘系统」） |
| 2 | 目标系统 | `MlSkinTabSheet2` |
| 3 | 计划任务 | `MlSkinTabSheet3` |
| 4 | 部署过程 | `MlSkinTabSheet4` |
| 5 | 系统封装 | `MlSkinTabSheet5`（图纸叫「封装过程」） |

### 10.7 有意不复刻的两处

1. **「功能大全」`Gb_Tools`（DFM 600,274 192×104）整块不建**。
   里面是 `Usm_PE` / `驱动总裁` / `软件魔盒` / `更多...`，全是 SC 自家的产品推广入口，
   宪章 §7 明令不做，`excludedControlIds()` 里也列着这个名字。
   **留空框或改成一句说明都不行** —— 那等于在界面上给推广位留了位置。
2. **体检结果表 `Lv_ScanOut` 默认不显示**。SC 进页面时 `Pan_Scan` 里只有
   图标 + 两行说明 + 按钮，点过「封装体检」才铺结果。我们照做，点完才有内容。

### 10.8 应答文件：`TimeZone` 跟随本机（与 SC 有意不同）

SC 的 `unattend.xml` 在 `Microsoft-Windows-Shell-Setup@specialize` 里写死
`<TimeZone>China Standard Time</TimeZone>`（§9.3 是逐字抓下来的产物）。

我们不照抄，改为**跟随本机时区**：

- 配置项 `systemInfo.timeZone` 为空时，`ospt --gen-unattend` 在生成前读
  `HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation\TimeZoneKeyName`
  填进去；读不到就整项不写，绝不猜一个
- 配置里显式给了就按配置写，方便做批量分发

理由：写死一个厂商所在地的时区，对不在那个时区的用户就是错的，而这一项没有任何
「必须与 SC 一致」的功能理由 —— 它不影响封装能否成功，只影响目标机装好后的时钟。

> 同类的另两处偏离在 §9.5 里（`RegisteredOrganization` 取用户值而不是写死
> `SysCeo.com`；`CopyProfile` 照 SC 恒为 true）。

---

## 十一、全流程编排：一条命令从体检跑到结束

SC 的操作形态是「点一次 `开始封装(&R)`，13 道工序自己跑完，然后关机」。
在补齐这一层之前，本工具只有零散的四个入口（体检 / 封装前设置 / 生成应答文件 /
调 sysprep），要人工按顺序敲。现在 `core/pipeline` 把这条链串成一条，
界面上的「开始封装」与 `ospt --pack` 走的是**同一份代码**。

### 11.1 闸门（三道，`--force` 只能跳过第一条）

| # | 闸门 | 判据 | 不通过时 |
|---|---|---|---|
| 1 | 系统体检 | `sysinfo::blockingChecks()` 非空（critical 且命中） | 列出每条阻塞与处理建议，一步都不执行 |
| 2 | 封装前设置 | `prepare::Plan::blockers` 非空 | 同上 |
| 3 | 应答文件 | `unattend::generate()` 失败（如计算机名为空） | 同上 |

> 体检那条**不再**由 `sysprep::plan()` 另算一遍：`ImageState=UNDEPLOYABLE` 这类判定
> 只在一个地方产生，否则同一件事会在阻塞项里出现两遍（§10 里踩过这个坑）。

### 11.2 13 步挂执行器

| 工序 | 执行器 | 说明 |
|---:|---|---|
| 1 改 IDE 控制器 | 跳过 | 高风险改写，改存储控制器失败会留下无法引导的系统 |
| 2 卸载驱动 | `core/drvinv`（SetupAPI 按 HWID 枚举）+ `prepare` 的 `sysprep.uninstallDriver.*` | 包表与设备表合并后按三条安全规则（Microsoft / 存储引导类 / boot-start）出动作；pnputil 语法按系统分代 |
| 3 改电源模式 | 跳过 | 同上（HAL/ACPI） |
| 4 写应答文件 | 本模块直接写 | 先 `%TEMP%\OsptSysprep.xml`，再复制到 `%Windows%\Panther\unattend.xml` |
| 5 写封装文件 | 跳过 | SC 往系统里铺的是它自己的语言包与 AppPatch 组件，属私货，不提供等价物 |
| 6 清 DllCache | 跳过 | 高风险：清了必须在部署阶段还原，否则目标机缺文件 |
| 7 系统配置 | `prepare` 的五个组 | 系统信息 / 系统优化 / 首次进桌面 / 部署设置 / OEM |
| 8 执行 sysprep | `sysprep::run()` | 判定只看 `Sysprep_succeeded.tag`，退出码 0 但没 tag 算失败 |
| 9 清 HAL | 跳过 | 删 `Enum\*_HAL` 键属破坏性改写 |
| 10 加载 SRS | `core/drvpack`（`Set::VendorSrs`） | 厂商 SRS：x64 → `srs64/`，x86 → `srs/` 里除 MS 以外的厂商目录，x64 无 `srs64/` 时退回 `srs/` 并逐个过滤架构；没有包 → `No Support`（跳过，不报失败）。对应 SC 的 `ScSRS.exe -winxpx86`（§11.20） |
| 11 调整系统驱动 | `core/drvpack`（`Set::MsSrs` + `Set::SystemDrivers`） | MS SRS（`srs/MS`，对应 SC 的 `ScSRS.exe -ms`）+ 标准 INF 包 `vmd/`（我们额外加的）。两块都可缺，缺了不算失败 |
| 12 加载部署组件 | 跳过 | 部署件由 `--deploy-smoke-test` / 部署流程铺设 |
| 13 清理临时文件 | `prepare` 的 `封装前清理` 与 `sysprep.cleanTemp.*` | 配置未开启则跳过 |

**每条跳过的都带具体理由**，不是「跳过」两个字 —— `test_pipeline.cpp` 专门断言
`detail` 不能等于兜底文案。工序列仍然只有 `sysprep::sequence()` 一份，
序号 / 文案 / SC 键名与 §一 逐行对齐，防止出现「两张表各说各话」。

### 11.3 工序 8 之前必须先落盘

通用化成功后系统立刻关机或重启，本进程可能根本没机会返回。所以调 sysprep 之前
先把「到这一步为止」的完整报告写到 `--report` 指定的位置；界面里同时把回滚日志
（`%TEMP%\ospt-journal.json`）写出去 —— 万一封装失败，工序 7 改过的注册表还能退。

**2026-12-19 更正（Win7 实测）**：以前 `afterAction=shutdown/reboot` 时命令行直接写
`/shutdown` `/reboot`，sysprep 在返回前就开始关机，进程被打断，stdout、`--report`
与镜像全拿不到（`--after shutdown` 的 `pack3.txt` 实测 0 字节）。现改为 sysprep
一律 `/quit`（与 SC 实测一致，§9.2），结果写完、报告落盘后再由本工具按
`afterAction` 自己调 `ExitWindowsEx` 关机/重启（`--after shutdown` 复测：stdout
5,117 字节、`rc=0`、报告 13,196 字节、`RESULT: OK` 后再关机）。§11.4.1 与
§9.2 里旧的 `/shutdown` 实测记录保留作历史，现行行为以本条为准。

### 11.4 实测记录

#### 11.4.1 干净母盘上跑通完整封装（2026-12-04 22:41，Win10 Education 22H2）

用 `D:\sys\zh-cn_windows_10_business_editions_version_22h2_*.iso` 无人值守装了一台全新母盘
（`D:\vmhost\Win10Fresh\`，答案盘 `answer.iso` 含 `Autounattend.xml` + VMware Tools + 本程序），
装完直接跑：

```
ospt --pack pack_fresh.json --execute --report C:\osp\r.json --journal C:\osp\j.json
```

| 证据 | 值 |
|---|---|
| 命令行 | `"sysprep.exe" /generalize /oobe /quit /quiet /unattend:"C:\Users\dev\AppData\Local\Temp\OsptSysprep.xml"` —— 与 SC 的实测命令行**逐项一致** |
| 退出码 | 0 |
| 成功标记 | `C:\Windows\System32\Sysprep\Sysprep_succeeded.tag` 0 字节，22:41 生成 |
| ImageState | `IMAGE_STATE_GENERALIZE_RESEAL_TO_OOBE`（这就是「通用化完成、等待 OOBE」） |
| 报告 | `ok=true`，工序 4/7/8/13 = ok，其余 9 步带理由跳过 |
| 交付的应答文件 | `C:\Windows\Panther\unattend.xml` 1,766 B，`<settings pass="generalize" wasPassProcessed="true">` —— sysprep 确实消费了它 |
| `setuperr.log` | **0 字节**（无任何错误） |
| 回滚日志 | 2 条（`bcdedit timeout 30` + `InitialKeyboardIndicators` 原值） |

结论：一条命令从体检跑到「通用化完成」，与 SC 的形态一致。

#### 11.4.2 取证通道：封印之后怎么拿证据

sysprep 一成功，`vmrun` 的 guest 操作全部失效（`Error: 未知错误`），读文件、截屏都不行。
**不要用 `reset hard` 抢救** —— 上一轮这么做，NTFS 把刚写的报告与输出文件回滚了，
`pack-fresh-result.json` 与 `out-*.txt` 直接消失，等于白跑一次；而且硬断电可能打断 sysprep。

可行的做法是让**客户机自己把证据 POST 出来**：宿主起一个接收端，job 里在 sysprep 之后
用 `curl.exe -X POST --data-binary "@C:\osp\r.json" http://192.168.132.1:8099/upload?name=...`
上传报告、tag 列表、ImageState、交付的应答文件。guest 内部的 wscript 派发链在封印后
照常运行，HTTP 通道不受影响。

#### 11.4.3 旧 VM 上为什么永远失败（已查清，与被测程序无关）

`D:\vmhost\Win10\` 那台被 SC 封过三次，`/generalize` 必报 `0x80073cf2`。根因是
**Administrator 这个用户的 per-user Appx 状态目录整块缺失**
（`%LOCALAPPDATA%\Microsoft\Windows\AppRepository` 与 `Application Data` 都不存在），
于是 `Get-AppxPackage` 报 `0x80070002`、sysprep 的 `RemoveAllApps` 无从下手。
预置库本身是好的（`Get-AppxProvisionedPackage -Online` 报 41 个包）。

同一台机器上用干净母盘跑，同样的代码、同样的命令行，`ok=true`、`setuperr.log` 为空。
**所以那不是代码缺陷，是那台 guest 的 Windows 自己的毛病。**

> 注：`HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Appx\AppxAllUserStore\ProvisionedPackages`
> 这个键在新装的健康系统上**同样不存在**（实测），不能拿它当作「预置库空了」的证据。
> 预置数据在 `StateRepository-*.srd` 里。

### 11.5 闸门工序（1/3/6/9）逐条实测：SC 那四步在 Win10 上还成不成立

> 这一节只回答「需不需要」。**那我们做了什么**、动作与实机读回在哪，见 §11.19。

SC 的工序 1/3/6/9 全部是 XP/2003 时代的动作。以前我们在工序表里只写
「高风险改写，默认不执行」—— 既没说为什么，也没说这台机器到底需不需要。
现在改成运行时取证（`ospt --gates`，只读），逐条给结论。

| 工序 | SC 的动作 | 在 Win10 22H2 上实测 | 结论 |
|---:|---|---|---|
| 1 改 IDE 控制器 | 写 `Schdc.inf` / `mshdc.inf`，把 IDE 控制器在厂商模式与标准双通道间切换 | 启动盘是 `SCSI\Disk&Ven_NVMe&Prod_VMware_Virtual_N`，驱动 `stornvme`；`mshdc.inf` 存在、`Schdc.inf` 不存在 | **不适用**：NVMe 没有 IDE 模式可切。若启动盘走 AHCI（storahci），那已是微软标准控制器，改回 legacy IDE 会丢盘 |
| 3 改电源模式 | 用 `dtecthal.inf` 把 HAL 换成 Standard PC | `dtecthal.inf` **不存在**（只有 XP/2003 带）；`Enum\ACPI_HAL` 与 `Root\ACPI_HAL` 都在，HAL = `ACPI x64-based PC` | **不适用**：Vista 起 HAL 统一为 ACPI，没有 Standard PC 模式可切 |
| 6 清 DllCache | 清空 `%SystemRoot%\System32\dllcache` | 该目录 **不存在**；`WinSxS` 存在 | **无事可做**：Vista 起由 WinSxS 组件存储取代。目录真存在时（老系统）`--allow-risky-steps` 会真清 |
| 9 清 HAL | `reg delete Enum\{ACPI_HAL,PCI_HAL,Root\ACPI_HAL,Root\PCI_HAL} /f` | 管理员身份 `RegDeleteTree` → **GetLastError=5 拒绝访问**；改用 `schtasks /ru SYSTEM` 能删掉，重启后 **系统照常启动**、PnP 自己重建 `Enum\ACPI_HAL`、HAL 仍是 `hal.inf`，但 **72 个设备变 Unknown**（`ACPI\PNP0xxx` 系统设备与 PCI 根端口一片） | **不做**：管理员删不动，SYSTEM 能删但把设备树打花。两条路都不该走，只取证不执行，也不提供 SYSTEM 变体 |

> 工序 9 的这个结果解释了一件事：SC 在 Win10 上跑这一步，要么静默失败（管理员权限不够），
> 要么把映像的设备树弄成一片 Unknown。它没有向用户报告过这件事。

另外，踩坑记录：**同一套安装第二次 `sysprep /generalize` 必然失败**（`0x80073cf2`）。
第一次通用化会把 per-user Appx 状态清掉，第二次就过不了 `RemoveAllApps` 校验。
所以「封装过的机器不能再封」不是机器坏了，是 generalize 的固有行为 ——
`D:\vmhost\Win10\` 那台被封过三次的机器永远修不好，就是这个原因。
母盘要反复用，必须每次回退快照或重装。

### 11.6 工序 12「正在加载部署组件」的等价实现

SC 在这一步把十几个 exe（`ScDeploy.exe`、`ScTasks.exe`、进度条、语言包…）铺到
目标机的 System32 与 AppPatch 下，再靠应答文件里的两个钩子（`ScTasks.exe /Reg`、
`/Logon`）把它们拉起来。本工具没有那一堆 exe，等价物只有两个：

| 我们的组件 | 对应 SC 的什么 |
|---|---|
| `osptd.exe` | `ScDeploy.exe` + `ScDeployWorker.exe`（部署主程序） |
| `run\runplan.json` + 五个阶段脚本 | `ScTasks.exe` 消费的任务表 |
| `osp-deploy.cmd` | `ScTasks.exe /Logon`（登录时的自启动入口） |

铺设位置与内容（`core/runtime/deploy_install.cpp`）：

```
C:\Windows\System32\osp\
    osptd.exe            部署运行时（从 ospt.exe 同目录拷来）
    osp-deploy.cmd       启动器（缺文件时静默 exit 0）
    run\runplan.json     运行计划
    run\{preinstall,install,postinstall,desktop,logon}.cmd
```

应答文件里挂的钩子（`oobeSystem` → `FirstLogonCommands`，与 SC 的 `/Logon` 同位置）：

```xml
<SynchronousCommand wcm:action="add">
  <CommandLine>cmd /c "if exist %SystemRoot%\System32\osp\osp-deploy.cmd call %SystemRoot%\System32\osp\osp-deploy.cmd"</CommandLine>
  <Description>启动部署运行时</Description>
  <Order>1</Order>
</SynchronousCommand>
```

**为什么不直接调 osptd**：钩子在工序 4 就写进应答文件了，组件却是工序 12 才铺的。
一旦封装在工序 8 之后失败（比如 generalize 报 `0x80073cf2`），盘上就没有这些文件，
而钩子还在。指向启动器 + `if exist` 保护，目标机首次登录时才会**静默跳过**而不是弹
「找不到文件」。这条由 `verify_unattend.py` 的四条检查守着。

**「加载」不等于「拷贝」**：铺完会**真的跑一次**装好的 `osptd.exe --version`，
退出码非 0 就把整个工序 12 判失败。只拷文件不算数。

配置开关：`deploy.installRuntime`（默认 true，与 SC 一致）。关掉它等于
「封装出一个没有部署能力的母盘」，`--pack` 会在工序 12 写明是配置关闭的。

#### 实测（2026-12-05，干净母盘 Win10 Education 22H2）

```
工序 12 [完成] 已铺 8 个文件 / 574 KB 到 C:\Windows\System32\osp
  osptd:   C:\Windows\System32\osp\osptd.exe
  运行计划: C:\Windows\System32\osp\run
  启动器:  C:\Windows\System32\osp\osp-deploy.cmd
  拉起校验通过（osptd --version）：
    osptd 0.1.2
    source: https://github.com/misakano7545/OpenSysprepTool
    license: GPL-3.0
```

同一轮里工序 4/7/8 也都是完成（sysprep 退出码 0、写出 `Sysprep_succeeded.tag`），
所以这是一个**完整封装**：四条流水线全部落地，产物里既有通用化完成的系统，
也有部署能力和拉起钩子。

> 一处刻意的策略：工序 12 失败会让整次封装报 `ok=false`，即使 sysprep 已经成功。
> 理由是这样封出来的是「通用化了但不会部署」的半成品，报成功等于骗人。

### 11.7 「开启 Administrator」的时序：封装前做会被通用化抹掉

SC 把这个复选框（`Cb_Admin`「开启Administrator」）放在**部署过程**页
（`MlSkinTabSheet4`），不是封装页。实测下来这个位置是对的。

#### 机制本身：确实是「把禁用改成启用」

`net user Administrator /active:yes` 就是改 SAM 里 `\SAM\Domains\Account\Users\000001F4`
的 `F` 值中的账户控制位（`ACCOUNTDISABLED = 0x0002`），不新建账户 —— 内置账户
SID `...-500` 在装机时就有。这一点在母盘上连续验证过：

```
封装前   net user Administrator  →  帐户启用 No     Get-LocalUser.Enabled = False
执行     net user Administrator /active:yes        （退出码 0）
之后     net user Administrator  →  帐户启用 Yes    Get-LocalUser.Enabled = True
```

同一次查询里还能看到：内置 Administrator 已经在 `Administrators` 组里、
`PasswordLastSet` 为空（**没有密码**）、`LimitBlankPasswordUse = 0x1`。
最后这一条很重要 —— 空密码账户只能**本机控制台**登录，走网络（含 `vmrun`、
RDP）会被拒。这不是本工具的缺陷，是 Windows 的默认策略。

#### 但「封装前启用」是无效的

实测（2026-12-05，干净母盘 Win10 Education 22H2），第一次是把这步放在
「封装前设置」里跑的，报告里明确记着：

```
工序 7 [完成] 执行 2 条动作
  执行  C:\Windows\System32\net.exe user Administrator /active:yes  → 退出码 0
工序 8 [完成] 退出码 0 且已生成 Sysprep_succeeded.tag
```

通用化成功之后再去查：

```
帐户启用    No
ImageState  IMAGE_STATE_GENERALIZE_RESEAL_TO_OOBE
```

**sysprep /generalize 会把启用的 Administrator 又禁回去。** 第二次单独做对照
（先启用→确认 Yes，再只跑 sysprep /generalize）结果相同：跑完变回 No。

#### 修法：挪到 specialize

`specialize` 在通用化之后、OOBE 之前、**每台目标机各跑一次**，时序才对。
所以改成由应答文件下发：

```xml
<settings pass="specialize">
  <component name="Microsoft-Windows-Deployment">
    <RunSynchronous>
      <RunSynchronousCommand wcm:action="add">
        <Order>1</Order>
        <Path>net user Administrator /active:yes</Path>
      </RunSynchronousCommand>
    </RunSynchronous>
  </component>
</settings>
```

封装前设置那边同步改成 `deferred`，写明「封装前启用会被 generalize 抹掉，
改由应答文件在目标机上执行」，不给用户一个做了等于没做的动作。

已核对到的最远处：封装产出盘的 `C:\Windows\Panther\unattend.xml` 里
`<Path>net user Administrator /active:yes</Path>` 确实在 specialize 段。
**「OOBE 走完之后账户到底是什么状态」这一环还没实机读到** ——
通用化之后客户机被封印，vmrun 客户机操作全部失效，离线挂载 SAM 读 `F` 值
又被 SAM 的保护挡住。这一环靠的是「命令在 specialize 里、而 specialize 之后
没有别的步骤会再禁用它」这个推理，不是实测。

### 11.8 工序 11「调整系统驱动」的等价实现（含一次真的把母盘封坏）

之前这一步标的是「跳过：SC 调的是它自己驱动包里的驱动，我们没有驱动包」。驱动包
2026-10-24 就已经入库（`https://github.com/misakano7545/OpenSysprepDriver`，
93 文件 / 12.7 MB），这条理由不再成立，所以补了实现。

#### SC 那边能确定到什么程度

| 证据 | 内容 |
|---|---|
| 语言文件 | 工序 11 文案 `LoadmsDrivers=正在调整系统驱动`（工序 10 是「…扩展驱动」） |
| 动态日志 | `[Sysprep.Systemsettings] Driver`、`[Sysprep.Systemsettings] Driver Path` |
| 静态字符串 | `UpdateDriverForPlugAndPlayDevicesW`、`devcon.pdb`（devcon 式 SetupAPI 调用） |
| 驱动包结构 | `srs/` 10 家厂商 + `MS/`（in-box 集合，679 条 CDD / 119 条 Services）+ `vmd/`（Intel RST VMD 标准 INF 包） |

能确定的只到这里：SC 在这一步确实在碰驱动，且它有 devcon 式安装 PnP 驱动的能力。
「哪一批驱动、写哪些键」没能逐条还原（Delphi 方法表 + 96 MB 映像，成本高于收益），
所以下面的映射是**推定**，不是实测：

- 工序 10 文案点名「扩展驱动」→ 厂商 SRS 包（`srs/<厂商>/<序号>`）
- 工序 11 文案只说「系统驱动」→ 标准 INF 包（`vmd/`）

> **2026-12-07 修正**：上面的推定里「`srs/MS` 归工序 11」是错的。`ScSRS.exe` 里有
> 两套独立数据（`SRS` 与 `MS SRS`）和 `/ms` 开关，而 `Scpt_unpacked.exe` 打的是
> `[Sysprep.LoadsrsDrivers] -ms|` —— MS 那一趟就发生在**工序 10**。所以现在工序 10 跑
> 两趟（厂商 → MS），工序 11 只装 `vmd/`。证据与拆分实现在 §11.10。

#### 机制：在线注入，不挂 hive

`srsinject` 面向离线映像，第一步是 RegLoadKey 挂 `<映像>\Windows\System32\config\SYSTEM`。
在线封装时系统正在跑，目标 hive 就是 `HKLM\SYSTEM`，既挂不上也不需要挂，所以执行路径另写
（`core/drvpack`）：

1. 复制 `<包>\drivers\*.sys` → `%SystemRoot%\System32\drivers\`（内容一致则跳过；32 位进程要关掉 WOW64 重定向）
2. 写 `HKLM\SYSTEM\ControlSet00x\Services\<name>`（Type / Start / ImagePath…）
3. 写 `HKLM\SYSTEM\ControlSet00x\Control\CriticalDeviceDatabase\<硬件ID>`
4. 标准 INF 包走 pnputil（Win8+ `/add-driver … /install`，Win7 `-i -a`）
5. 读回校验：逐个键 RegOpenKeyEx、逐个文件探测

对现场存在的**每一个** `ControlSet00x` 都写一遍：Drv.reg 只声明 001，而当前控制集
可能是 001 也可能是别的，写多不会坏事、漏写会。

#### 第一次跑就把母盘封坏了（实测，2026-12-05）

第一版是「整包照写」：50 个 `.sys` 全拷、62 条服务键、797 条 CDD、2 个 INF。
执行本身全部成功：

```
RESULT: OK （复制 50 / 已最新 0 / 服务键 62 / CDD 键 797 / INF 包 2）
读回校验: 服务键 91/91 可读、CDD 键 1552/1552 可读、.sys 50/50 就位
```

重启之后这台 Win10 直接进恢复环境：

```
恢复
你的电脑/设备需要修复
无法加载操作系统，原因是关键系统驱动程序丢失或包含错误。
文件：\Windows\system32\drivers\nvgts.sys
错误代码：0xc0000359
```

`0xc0000359` = `STATUS_INVALID_IMAGE_WIN_32`。查驱动包的 PE 头：

```
D:\dev\OpenSysprepDriver\srs\**\*.sys   51 个，Machine 字段全部 0x014c（IMAGE_FILE_MACHINE_I386）
```

**SC 的 `srs/` 整包都是 32 位 XP/2003 时代的驱动。** 在 64 位系统上把它们当
`Start=0` 的 boot-start 服务注册，内核引导时真的去装载这些 32 位镜像，第一个撞上的
`nvgts.sys` 就把引导打断了。SC 自己对 64 位目标是另一套（`FUNK.exe` 里的 `FUND`
就是 x64 的 in-box 切片，本仓库按「in-box 驱动目标机本来就有」的理由没有收）。

#### 修法三条

1. **按架构过滤**：读 `.sys` 的 PE 头 Machine，与目标架构不符的不复制、不注册；
   它的服务键与指向它的 CDD 条目一并跳过。目标架构取 `GetNativeSystemInfo`
   （`--arch auto|x86|x64|arm64` 可覆盖）。
2. **不覆盖已有服务键**：ACPI / isapnp / pciide 这些 in-box 服务被换成 XP 时代的
   `Start` / `Group` / `ImagePath` 是另一条明确的封坏路径（计划里 14 条会命中）。
   本工具只补「本机没有的」，本机已有的一律不动，并在报告里写明跳过多少条。
3. **丢掉悬空的 CDD**：硬件 ID 指向的服务在本机既不存在、本包也不提供时，这条 CDD
   不写 —— 悬空的设备→服务映射会把目标机设备绑到不存在的服务上（本次丢掉 783 条）。

#### 修复后的实测

同样的母盘、同样的驱动包，64 位目标：

```
"arch": "x64",
"foreignSysFiles": 50,        // 50 个 .sys 全是 i386，全部跳过
"existingServicesSkipped": 14, // ACPI / isapnp / pciide / SiSRaid2 … 不覆盖
"danglingCddDropped": 783,
"sysFileCount": 0, "serviceKeys": 48, "cddKeys": 769, "infPackageCount": 2
```

执行与读回：

```
RESULT: OK （复制 0 / 已最新 0 / 服务键 48 / CDD 键 769 / INF 包 2）
读回校验: 服务键 48/48 可读、CDD 键 769/769 可读、.sys 0/0 就位
```

重启后系统正常进入锁屏（VMware Tools 正常，49 个进程），`LastBootUpTime` 就是重启时刻；
`ControlSet001\Control\CriticalDeviceDatabase` 实数 734 个键（769 条写入里有 35 条是
大小写不同的同一个键，注册表大小写不敏感），`ACPI` / `isapnp` / `pciide` 的服务键保持原样。

完整封装流程里跑一次（`ospt --pack … --execute --driver-pack <包>`）：

```
工序 11 [ok]   注入 0 个 .sys、48 条服务键、769 条 CDD 键、2 个 INF 包；读回全对
工序 8  [ok]   退出码 0 且已生成 Sysprep_succeeded.tag
工序 12 [ok]   已铺 8 个文件 / 573 KB 到 C:\Windows\System32\osp（osptd --version 通过）
工序 13 [ok]   执行 2 条动作
ok=true
```

#### 结论与边界

- 64 位目标上，这批驱动**什么都不注入**（0 个 .sys、0 条自有服务），只补 CDD 与 INF。
  这是如实的：包里没有 64 位厂商驱动，硬塞进去就是上面那个 0xc0000359。
- 32 位目标（XP/2003/Win7 x86）才是这批驱动的用武之地，架构过滤在那种机器上会放行。
  该场景本轮**没有实测**（手边没有 32 位母盘）。
- 驱动包里没有 `.inf`/`.cat` 的裸 `.sys` 永远走不了 DISM，只能注册表绑定注入；
  `vmd/` 的两个 Intel RST VMD 版本是标准 INF 包，走 pnputil。

### 11.9 64 位目标的那一半：`srs64`（Win7 x64 SRS）

§11.8 结尾写着「64 位目标上这批驱动什么都不注入」，因为 `srs/` 整包是 i386。当时说
SC 对 64 位另有 `FUND`，而那份被「目标机本来就有」的理由排除了。**这个排除是错的**：
`FUND` 不只是驱动仓库切片，它还带 `win7x64srs.reg` —— 980 条 CDD 绑定。有它，
这批文件就是一套完整的 x64 SRS 包。

驱动包现在已解出并入库（`OpenSysprepDriver` 的 `srs64/`），口令与结构见
`docs/驱动集说明.md` 第 10 节。

#### 注入方式：包走 pnputil，文件走拷贝

第一版按 SC 的布局把 `System32/DriverStore/FileRepository/<pkg>` 整个目录拷过去，实测：

```
建目录失败：C:\Windows\System32\DriverStore\FileRepository\3ware10k.inf_amd64_neutral_9713bf310c80715a
（Access is denied.）
```

`FileRepository` 的 ACL 只给 `NT AUTHORITY\SYSTEM`，提到管理员也是拒绝访问
（同一台机器上 `System32\drivers` 与 `System32` 都是可写的，只有 DriverStore 不行）。

改成：

1. `System32/DriverStore/FileRepository/<pkg>/*.inf` → `pnputil /add-driver <inf> /install`
   （Windows 自己把包装进 DriverStore 并登记，`DriverPackageId` 才对得上）
2. `System32/drivers/*.sys`、`System32/*.dll`、`wdcfg.exe` → 按原布局拷到 `System32`
3. `win7x64srs.reg` 的 CDD 条目 → 写到现场每个 `ControlSet00x`

`win7x64srs.reg` 里还有 2 条 `Control\Class` 的 `LowerFilters`（把 `iaStorF` / `IaNVMe`
挂到 CDROM 与 DiskDrive 类上）。**这两条默认不写**：过滤驱动要等 PnP 装包后才存在，
先挂一个不存在的过滤器会让整类设备起不来 —— 和 §11.8 那次 0xc0000359 是同一类错误。
报告里会写明跳过了几条。

#### 实测（2026-12-06，干净母盘 Win10 Education 22H2 x64）

```
srs64 铺设：55 个文件 / 8516 KB → C:\Windows\System32
srs64 驱动包：33 个 INF 交给 pnputil
srs64 CDD：写 980 条（目标已有、跳过 0 条；Class 过滤器跳过 2 条）
标准 INF 包：35 个（33 个 srs64 + 2 个 vmd）
读回校验: 服务键 0/0 可读、CDD 键 980/980 可读、.sys 55/55 就位
RESULT: OK （铺文件 55 / 已最新 0 / 服务键 0 / CDD 键 980 / INF 包 31）
```

重启后：

```
BOOT=03:20:31 NOW=03:21:31        ← 重启后一分钟，系统正常起来了
CDD-COUNT   980
*NVRAID20 → nvrd64
FILEREPO    703 个目录（含 nvrd64.inf_amd64_47389fb7dbed30ad、nvstor64、nvraid、iastor、jraid_i、mvs94xx）
pnputil /enum-drivers 能看到 iastor.inf / iastorac.inf / iastorvd.inf×2 / jraid_i.inf / mvs94xx.inf / nvrd64.inf
System32\drivers 下 nvrd64.sys / iaStorA.sys / jraid.sys / mv91cons.sys 都在
```

**引导没被破坏**，这一点是这次改动里最要紧的验收项 —— §11.8 那次就是在这台机器上
把母盘封成起不来的。

#### 完整封装流程里跑一遍（2026-12-06 04:02，干净母盘 `clean-mother`）

```
ospt --pack C:\osp\pack_fresh.json --execute --driver-pack C:\osp\drvpack --after quit
```

```
工序 4  [ok]  已交付 C:\Users\dev\AppData\Local\Temp\OsptSysprep.xml
工序 7  [ok]  执行 2 条动作
工序 8  [ok]  退出码 0 且已生成 Sysprep_succeeded.tag        setuperrTail 为空
工序 11 [ok]  铺设 srs64：55 个文件、CDD 980 条、31 个 INF 包
              服务键 0/0 可读、CDD 键 980/980 可读、.sys 55/55 就位
工序 12 [ok]  已铺 8 个文件 / 573 KB 到 C:\Windows\System32\osp
工序 13 [ok]  执行 2 条动作
ok=true
```

`Sysprep_succeeded.tag` 0 字节，`2026/12/06 04:02`。**工序 11 与工序 8/12/13 在
同一次封装里全部 ok** —— 注入 27 个驱动包不会让通用化失败。

> 取证方式：通用化成功即封印，`vmrun` 客户机操作全部失效（`Error: 未知错误`，
> 而 `checkToolsState` 仍报 `running` 不可信）。所以报告是客机自己 `curl -X POST`
> 到宿主 `:8099` 传出来的，不是事后读盘 —— 见 `hypervisor-vm-automation` 技能。

#### 踩到的两个环境坑（与代码无关，但会让人误判）

1. `mother-clean` 快照**不是**通用化之前的状态。在它上面跑封装，工序 8 必失败
   `0x80073cf2`（`Microsoft.BingSearch ... not provisioned for all users`），
   查 `Get-AppxPackage` 报 `0x80070002` —— 正是「这套安装已经通用化过」的特征。
   换 `clean-mother` 快照（`Get-AppxPackage` 返回 1、`setuperr.log` 0 行）之后一次通过。
2. `System32\DriverStore\FileRepository` 的 ACL 只给 `NT AUTHORITY\SYSTEM`，
   提权到管理员 `mkdir` 仍报「拒绝访问」；同一台机器上 `System32\drivers` 与
   `System32` 都可写。这就是第 1 步必须走 pnputil 的直接原因。

#### 一个要记住的边界

`Services` 键**不会**在这一步出现（实测 `SERVICES` 查询为空）。这不是漏做：
CDD 只负责「这个硬件 ID 该用哪个包」，服务要等 PnP 真的枚举到对应设备、
从 `DriverStore` 装包时才由 INF 建出来。SC 也是这个行为 —— 它的 `win7x64srs.reg`
里一条 `Services` 都没有。

所以验证方式不能是「查服务键存不存在」，只能查三件事：包进没进 DriverStore、
CDD 键在不在、`.sys` 落没落地。

### 11.10 工序 10「正在加载磁盘控制器扩展驱动」：按 OS 版本选包

§11.8 与 §11.9 解决的是「同一批驱动装到哪种架构」。这一步解决的是另一半 ——
**同一台机器该装哪一批**。

#### SC 那边能确定到什么程度

| 证据 | 内容 |
|---|---|
| 语言文件 | `LoadsrsDrivers=正在加载磁盘控制器扩展驱动`（工序 11 是「正在调整系统驱动」） |
| 动态日志 | `[Sysprep.LoadsrsDrivers] Begin/End`、`Cmdline Nil \|`、`-ms\|` |
| **分版** | `OS Win7 \|`、`OS Win8 \|`、`OS Win8.1 \|`、`OS Win10 \|` |
| **不支持** | `No Support \|`、`not support OS>>` |

`OS …` 那一串是它自己打的「这次按哪个版本选包」，`No Support` / `not support OS>>` 是
「这个版本没有对应的包」。`-ms|` 是它传给内部驱动解包器的开关 —— 我们早前直接跑
`ScSRS.exe -ms` 观察过，它带 UI 且会立刻退出（`start ""` 之后再查进程已经没了），
拿不到可用的输出，所以这一步是照「看得到的证据 + 同一套注入机制」重建的，
不是逐行翻译。

#### 我们的映射

| 目标 | 选哪个包 | 理由 |
|---|---|---|
| x64（NT6.1 起） | `srs64/` | 全部 67 个 `.sys` 都是 amd64，带 980 条 CDD 绑定 |
| x64 但没有 `srs64/` | `srs/`，逐个读 PE 头只留 amd64 | 退而求其次；i386 一律跳过（否则 `0xc0000359`） |
| x86（含 NT5 / XP / 2003） | `srs/` | XP/2003 时代那批 i386 驱动 |
| 两个都没有 | 不装，标 `No Support` | 对应 SC 的 `No Support \|`，是跳过而不是失败 |

`No Support` 这一档特意**不算失败**：SC 在同一位置也只是打日志继续跑。把它当失败会让
「没配驱动包」或「包不全」的机器整次封装红掉，那是误伤。

#### 与工序 11 的分工

两步是同一套注入引擎，靠 `Set` 区分装哪一批：

```
工序 10  Set::VendorSrs      厂商 SRS：srs/ 里除 MS 以外的厂商目录，或 srs64/
工序 11  Set::MsSrs          MS SRS：srs/MS 这一套（全是 i386）
工序 11  Set::SystemDrivers  标准 INF 包：vmd/（本工具额外加的，SC 那套在驱动总裁里，§7 不做）
```

> **2026-12-07 修正**：上一版把 `-ms` 那一趟算成「工序 10 的第二趟」是错的。
> 反汇编看到 `-ms` 的调用点在 `0x8b4bb5`，它读的配置键是 **`LoadmsDrivers`** ——
> 那正是工序 11 的词（`LoadmsDrivers=正在调整系统驱动`）。工序 10 的开关是
> `LoadsrsDrivers`，传给 `ScSRS.exe` 的是 `-winxpx86`（见 §11.20 的地址表）。

`Set::All` 是 `ospt --adjust-drivers` 的默认档（一次装全，用来单独取证）。

#### 「厂商 / MS 拆成两个包」是照着 SC 拆的

这一条以前是本仓库自己承认的差异（原文：「我们的 `srs/` 没有按『厂商 / MS』
拆成两个包（SC 是拆的）」）。现在拆掉了，依据是 SC 自己的字符串与开关：

| 证据 `[S]` | 在哪 | 说明 |
|---|---|---|
| `SRS` / `SRS Data does not exist` / `SRS Decode Fail!` | `ScSRS.exe`（资源 `FUNK`） | 第一套数据：厂商 SRS |
| `MS SRS` / `MS SRS Data does not exist` / `MS Decode Fail` / `MS Fail\|` | 同一个 exe | **第二套数据**：MS SRS，独立一块内嵌数据 |
| `/ms` 与 `-ms` | 同一个 exe 的开关表，紧挨着上面那串 | 带 `/ms` 解第二套，不带解第一套 |
| `[Sysprep.LoadsrsDrivers] -ms\|` | `Scpt_unpacked.exe` | `-ms` 那趟失败时打的日志；它的调用点读 `LoadmsDrivers` 配置键 → 属工序 11 |
| `[Sysprep.LoadsrsDrivers] Cmdline Nil \|` | 同上 | 厂商那趟没命令行时打的 |

也就是说 SC 用同一个 `ScSRS.exe` 解两套数据，但**分属两道工序**：
工序 10 带 `-winxpx86`/`-win7x64` 解厂商那套，工序 11 带 `-ms` 解 MS 那套。

拆完必须连带修的两处：

1. **工序 11 装 MS SRS，不再是「x86 上补 srs/MS」这种补丁式写法**：`Set::MsSrs`
   成了工序 11 的第一块，`vmd/` 的标准 INF 包是第二块（我们额外加的）。
   工序 10 只装厂商那一批，`infRoot` 只在 `SystemDrivers`/`All` 时设置。
2. **MS 只在 x86 目标装**。真实包里 `srs/MS` 的 18 个 `.sys` 全是 `0x14c`（i386）——
   实测逐个读 PE 头确认。x64 目标上这一趟直接标「不装」，不是失败，理由写进 warning。
   这也与「给 x64 目标有 `srs64/`（67 个 amd64）」的分工一致。

`test_drvpack` 的「两套不重叠」用例按新分工重写：x86 上 `VendorSrs` 只出 `demoSata`
（`msIncluded == false`）、`MsSrs` 只出 `msInbox`、`SystemDrivers` 一条注册表项都没有；
另加两条：x64 上 `MsSrs` 标 `msUnsupported` 且不算失败、`Set::All` 两个根各扫一次。

#### 实机（2026-12-07，dev 机，`--adjust-drivers --dry-run`，真实驱动包）

```
--set srs  --arch x86   srs/ 包 / 文件 / 服务 / CDD：15 / 33 / 34 / 848    ← 不含 MS
--set ms   --arch x86   srs/ 包 / 文件 / 服务 / CDD： 1 / 18 / 47 / 647    ← 只有 srs\MS
--set system --arch x86 srs/ 包 / 文件 / 服务 / CDD： 0 /  0 /  0 /   0；标准 INF 包 2 个
--set all  --arch x86   srs/ 包 / 文件 / 服务 / CDD：16 / 50 / 79 / 1495   ← 15+1 两套合起来
--set srs  --arch x64   srs64 铺设 55 个文件 / CDD 980 条；srs/ 计数为 0
--set ms   --arch x64   警告「MS SRS 那一套全是 i386，目标 x64 不装」，RESULT: DRY-RUN OK
```

拆之前 `--set srs` 在 x86 上会把 MS 一起带上（16 个包）；现在两档各管各的。

#### 顺序：钉死了 —— 10/11 在 sysprep 之后（见 §11.20）

反汇编把这件事定下来了：`[Sysprep.LoadsrsDrivers] Begin` 的唯一引用点在 `0x8b4a72`，
而 `[Sysprep.Run] End` 在 `0x8b4919`，中间只夹着工序 2 的删除块。同一函数体内
地址顺序 = 执行顺序，所以**工序 10/11 都在 sysprep 之后**，工序 9 又排在 10/11 之后。

我们的编排器也据此改成了 SC 的真实顺序（`pipeline::executionOrder()`）：

```
1 → 3 → 4 → 5 → 6 → 7 → 8 → 2 → 10 → 11 → 9 → 12 → 13
```

工序表仍按 1..13 显示（与 SC 的进度文案同序），报告里多一行「执行顺序」把两者分开写。

#### 完整封装实测（2026-12-06 07:38，干净母盘 `clean-mother`，Win10 Education 22H2 x64）

```
工序 8  [ok]  退出码 0 且已生成 Sysprep_succeeded.tag        setuperrTail 为空
工序 10 [ok]  铺设 srs64：55 个文件、CDD 980 条、29 个 INF 包
工序 11 [ok]  0 个 .sys、0 条服务键、0 条 CDD 键、2 个 INF 包   ← 只有 vmd/，与 10 不重叠
工序 12 [ok]  8 个文件 / 573 KB → C:\Windows\System32\osp
工序 13 [ok]  执行 2 条动作
ok=true   Sysprep_succeeded.tag 0 字节，2026/12/06 07:37
```

两套的 JSON 分开记，互不覆盖：

```json
"srsDrivers": {"set":"vendorSrs","srsChoice":"srs64","os":"Win10","useSrs64":true,
               "copied":55,"cddWritten":980,"infPackageCount":33,"packagesAdded":29,"packagesFailed":4}
"driverPack": {"set":"systemDrivers","srsChoice":"","os":"Win10","useSrs64":false,
               "copied":0,"cddWritten":0,"infPackageCount":2,"packagesAdded":2,"packagesFailed":0}
```

`srsDrivers` 那 4 个装不上的 INF 是 `lsi_sas3` / `lsinodrv` / `mvsata` / `nvumi`
（pnputil 返回 3758096962 = `SPAPI_E_NO_SUITABLE_DRIVER`：虚拟机里没有对应设备）。
这不算失败：包已经进 DriverStore，等真机 PnP 枚举到设备时才会绑服务。

### 11.11 工序 2「正在卸载驱动」：按 HWID 枚举设备，再删对应的驱动包

之前这里是「有动作能力，无按 HWID 枚举并卸载的工艺」——`prepare` 只扫
`%SystemRoot%\INF\oem*.inf` 拿到「本机装了哪些第三方包」，回答不了「这些包有没有设备在用」。
SC 的第 2 步日志给的正是设备侧线索：

```
[Sysprep.RemoveDriver] Begin---------------- / End------------------
[Sysprep.RemoveDriver] Read Hwid Fail!
[Sysprep.RemoveDriver.ID]        ← 每条硬件 ID 打一行
[Sysprep.RemoveDriver.Count]     ← 一共多少条
[Sysprep.Enum] Delolddrives Fail,Error Code:
```

`Delolddrives` 对应配置里的 `UninstallDrivers=1`。

#### 两张表缺一不可

| 表 | 来源 | 回答什么 | 单用它会漏什么 |
|---|---|---|---|
| 包表 | `%SystemRoot%\INF\oem*.inf` 的 `[Version]` | 本机装了哪些第三方包、属于哪个类 | 「这个包还有没有设备在用」 |
| 设备表 | SetupAPI `DIGCF_PRESENT\|DIGCF_ALLCLASSES` → 驱动键 `InfPath` | 哪些设备在用哪个 `oemNN.inf`、HWID 是什么 | 「装着但当下没设备的包」（刚 `pnputil /add-driver` 装进去、或设备已拔） |

所以两张表都取，再合并（`drvinv::mergeWithInventory`）：同名（大小写不敏感）就在一起，
设备数 / HWID / boot-start 全部填上；包装着但没设备在用时 `deviceCount` 记 0 —— 那是事实。

设备 → 包的映射不靠猜：`SetupDiOpenDevRegKey(DIREG_DRV)` 的 `InfPath` 值就是这次安装
用的 INF 文件名，注册表自己给的。

#### 三条安全规则（都是踩出来的）

1. **微软 in-box 包不卸**：`Provider` 含 `Microsoft` 直接跳过。
2. **存储/引导类不卸**：`SCSIAdapter` `HDC` `Volume` `DiskDrive` `CDROM` `FloppyDisk`
   `StorageVolume` `USBSTOR` —— 删掉目标机 `0x7B` 蓝屏。
3. **boot-start 包不卸**：包里 `AddService=` 声明的任一服务 `Start=0` 就跳过。
   这类包被别的设备在目标机上装载时是引导期加载的，删掉可能起不来。
   （`drvinv::bootStartOfInf` 对「没设备在用」的包也判一次。）

每条跳过都写进 warnings，写明是哪个包、哪个类、哪条服务。

#### pnputil 语法分两代（Win7 必须走旧语法）

| 系统 | 命令 |
|---|---|
| Win8 / 8.1 / 10 / 11 | `pnputil /delete-driver oemNN.inf /uninstall /force` |
| Win7 / 2008 R2 | `pnputil -f -d oemNN.inf`（只有删包，没有 /uninstall） |

原来无条件写 `/delete-driver`，在 Win7 上会直接 exit 1 —— 而 Win7 SP1 是我们的
tier-1 目标。现在按 `RtlGetVersion` 选，单测用 `pnputilSyntax=1/2` 覆盖两个分支。

#### 一次实测里连挖两个真 bug

在干净母盘（Win10 Education 22H2 x64）上跑 `--prepare cfg.json --execute`，第一遍就红了：

```
执行  pnputil /delete-driver oem2.inf /uninstall /force  → 退出码 0
执行  pnputil /delete-driver oem3.inf /uninstall /force  → 退出码 0
执行  pnputil /delete-driver oem4.inf /uninstall /force  → 退出码 0
执行  pnputil /delete-driver oem6.inf /uninstall /force  → 退出码 0
执行  pnputil /delete-driver oem7.inf /uninstall /force  → 退出码 3010
失败  sysprep.uninstallDriver.oem7.inf：命令退出码非 0（3010）
RESULT: FAILED
```

- `3010` = `ERROR_SUCCESS_REBOOT_REQUIRED`。**包确实删掉了**，`pnputil /enum-drivers` 里
  oem7 已经不见，但按「非 0 即失败」处理，整份计划停在它这里，后面的 oem8 一个都没删。
  现在 3010 / 1641 统一记成「成功，但需要重启」，其余非 0 仍然失败（单测用 `cmd /c exit 3010`
  与 `cmd /c exit 2` 把两侧都钉住）。
- 报告里把 in-box 的 `InfPath` 当成了包名：`input.inf` `machine.inf` `disk.inf` 全被列成
  「第三方驱动包」，一台干净机器刷出 41 条毫无意义的条目。现在只有 `oem*.inf` 才算包
  （in-box 设备仍计入设备数）。

#### 修复后的实测（2026-12-06，干净母盘 `clean-mother`）

```
--device-inventory（删除前）
  设备 173 个；带第三方驱动包的 4 个包
    oem6.inf  [Mouse]  1 个设备    HID\VID_0E0F&PID_0003&REV_0102&MI_00 …
    oem2.inf  [System] 2 个设备    PCI\VEN_15AD&DEV_0740&SUBSYS_074015AD&REV_10 …
    oem8.inf  [Display] 1 个设备   PCI\VEN_15AD&DEV_0405&SUBSYS_040515AD&REV_00 …
    oem7.inf  [Mouse]  1 个设备    ACPI\VEN_VMW&DEV_0003 …
  驱动包（%SystemRoot%\INF\oem*.inf）：9 个
    oem0.inf [Printer] Microsoft        0 个设备
    oem1.inf [Printer] Microsoft        0 个设备
    oem2.inf []                         2 个设备
    oem3.inf [Firmware] Broadcom Inc.   0 个设备
    oem4.inf []                         0 个设备
    oem5.inf [SCSIAdapter] Broadcom     0 个设备     ← 存储类，必须留
    oem6.inf [Mouse] Broadcom           1 个设备
    oem7.inf [Mouse] Broadcom           1 个设备
    oem8.inf [Display] Broadcom         1 个设备

--prepare --dry-run
  将删除 6 个第三方驱动包（其中 5 个设备在用）
  跳过 oem5.inf（SCSIAdapter，存储/引导类，卸载会导致目标机无法启动）

--prepare --execute
  oem2 / oem3 / oem4 / oem6 / oem7 / oem8  pnputil → 退出码 0,0,0,0,3010,0
  oem7 的 3010 标注「成功，但需要重启」
  RESULT: OK （7 个动作已执行）

--pnputil /enum-drivers（删除后）
  oem5.inf    ← 存储类，按规则留
  oem1.inf / oem0.inf   ← Microsoft，按规则留

--device-inventory（删除后）
  设备 173 个；带第三方驱动包的 0 个包
  驱动包剩 3 个：oem0/oem1（Microsoft）+ oem5（SCSIAdapter）
```

**这就是要的结果**：6 个该删的真删了（含 3010 那个）、3 个该留的一个没动、
删完的读回与 `pnputil` 自己的列表一致。

#### 一个操作上的提醒

在虚拟机里跑这一步会把 VMware 的显示/鼠标驱动（`oem8`/`oem6`/`oem7`）当成第三方包删掉 ——
规则上没错（它们确实只属于这台参考机），但之后虚拟机的显示会回落到 Basic Display。
母盘要反复用就回滚快照，别在原地继续。

### 11.12 工序 8「正在系统封装」：执行通道与判定（含实机 generalize 记录）

`run()` 早就不只是「拼命令行」：它 `CreateProcess` 调 sysprep.exe、等进程退出、
再按文件证据判成败。这次补齐的是「结论能不能被信任」这一层。

#### 判定规则只有一条

**退出码 0 且 `%SystemRoot%\System32\Sysprep\Sysprep_succeeded.tag` 存在 = 成功。**
退出码 0 但没有 tag 是失败；tag 在但退出码非 0 也是失败。
不按「进程没报错就算过」判，因为 sysprep 有大量失败是以 0 退出、只在日志里留错。

#### 四个补上的洞（都是自己踩的）

| 洞 | 后果 | 现在的做法 |
|---|---|---|
| 上一轮遗留的 tag 没清 | 本轮失败也会被读成成功 —— 伪造结果 | 启动前先删；删不掉就**拒绝执行**并说明原因 |
| 没有耗时 | 「秒回」的假成功看不出来 | 记 `elapsedMs`，日志与 JSON 都带（SC 实测 113 秒） |
| 只抓 `setuperr.log` | 多数失败里它是空的，看不到卡在哪 | 同时抓 `setupact.log` 末 30 行；setuperr 空时直接指向它 |
| 判定没法测 | 要验一次判定就得真封一次机，不可逆也进不了 CI | `tests/unit/fake_sysprep.cpp`（CMake 单独产出）+ 6 例单测 |

`run()` 新增 `systemRoot` 参数（默认本机），成功标记与日志的读取位置可覆盖 ——
既让单测能验判定，也让离线（挂载盘）取证不必伪造路径。

#### 单测：假 sysprep.exe

`fake_sysprep.cpp` 只读三个环境变量（`OSP_FAKE_EXIT` / `OSP_FAKE_TAG` / `OSP_FAKE_LOG`），
只在给定路径写字，不碰系统状态。六例覆盖：

1. 退出码 0 + tag 生成 → `ok=true`
2. 退出码 0、无 tag → `ok=false`，notes 指出「未生成成功标记」
3. 预置遗留 tag + 本轮退出码 1 → `staleTagRemoved=true`、tag 被删、`ok=false`
4. 退出码 3 + tag 生成 → `ok=false`
5. `setupact.log` 末行被收进 `setupactTail`，setuperr 为空时 notes 指向它
6. 遗留 tag 被独占句柄占住删不掉 → **`attempted=false`**，错误里写「拒绝执行」

#### 实机：干净母盘上真的 generalize 了一次（2026-12-06 15:39）

环境：`Win10Fresh` 回退到 `clean-mother` 快照，Win10 Education 22H2 x64，
被测程序是 CI 产物（guest 内 `certutil -hashfile` = `7547a516…64af7b4ca`，与宿主下载的
artifact 一致），用户 `dev`，`Mandatory Label\High`（提权会话）。

```
执行: "C:\Windows\System32\Sysprep\sysprep.exe" /generalize /oobe /shutdown /quiet
  sysprep 耗时 105 秒
退出码 0，耗时 105 秒
成功标记 C:\Windows\System32\Sysprep\Sysprep_succeeded.tag: 存在
setuperr.log 为空，setupact.log 末 30 行:
  | SYSPRP FCreateTagFile:Successfully created tag file C:\Windows\System32\Sysprep\Sysprep_succeeded.tag
  | SYSPRP ProcessShutdown:Successfully called InitiateSystemShutdownEx to shutdown the computer
RESULT: OK
```

`sp9.run.json`：`attempted=true`、`ok=true`、`exitCode=0`、`elapsedMs=105021`、
`successTagExists=true`、`setupactTail` 30 行、`setuperrTail` 0 行。

对照 SC：它那次 generalize 用了 113 秒（§9.1，12:09:07 → 12:10:59），同一量级。

#### 一条给后来人的教训

**`/generalize` 跑完之后，VMware Tools 的 guest 操作会失效**（文件读写、进程启动全部
`未知错误`，直到系统重新 OOBE 起来、工具重新枚举设备）。所以：

- 结果不能只靠「跑完再读盘」，要么在关机前 POST 出去，要么等 OOBE 完成后再读；
- 这次 `notify` 的 `curl` 退出码是 **7**（连接失败）—— 关机抢在了 HTTP 请求之前，
  真正的证据是落在盘上的 `sp9-run.txt` 与 `sp9.run.json`。
- 探针别用 `vmrun ... cmd.exe /c "exit 7"` 这种拆开的写法：`vmrun` 会把参数拆错，
  一律把 `/c <整条命令>` 包成一个参数。

### 11.13 工序 12 逐件对照：SC 铺的是整套组件，我们要铺的是哪几件

§11.6 做的是「铺下去、跑得起来」。这一节把 SC 那套组件逐个摆开，交代每一件的去向：
等价实现、被 OOBE 选项覆盖、还是**明知是捆绑件而不做**。

#### SC 的部署组件全集（证据来自落地文件 diff 与资源清单）

| SC 组件 | 落地位置 | 干什么 | 我们 |
|---|---|---|---|
| `ScDeploy.exe` | `System32` | 部署主程序（界面 + 流程） | `osptd.exe` + `deploy/progress_ui.cpp` |
| `ScDeployWorker.exe` | `System32` | 部署工作线程 | 并入 `osptd`（单进程，sink 汇报进度） |
| `ScTasks.exe` | `System32` | 阶段任务执行 + `/Reg` `/Logon` 两处钩子 | `runplan.json` + `osptd --register` + `osp-deploy.cmd` |
| `ScProcessBar.exe` / `ScColourPb.exe` / `Scpicm.exe` | `System32` | 四种进度条皮肤 | `presentation.module` 四选一（grid/trueTrans/colorBar/image），同一 exe 内切换 |
| `ScDeployBG.exe` | `System32` | 部署背景图 | `presentation.background` + `backgroundImage` |
| `ScRestart.exe` | `System32` | 阶段间重启，重启后继续 | `state.json` 账本 + `--resume` + `--allow-reboot`（§11.13.2） |
| `ScClosebox.exe` | `System32` | 部署时压掉「关闭系统」弹框 | **不做**：那是把用户挡在系统外面，属防卸载类体验，宪章 §7 不收 |
| `ScSkipWLAN.exe` | `System32` | 跳过无线设置页 | 已由应答文件覆盖（`<HideWirelessSetupInOOBE>true`） |
| `Scchs.sc` | `AppPatch` | 中文界面语言包 | 界面字符串编译进 exe（`host/ui`），不铺外部语言包 |
| `AppAssociations.dll` | `AppPatch` | 把文件关联重置成厂商预设 | **不做**：改用户的默认程序属流氓行为（宪章 §7） |
| `AppStartLayout.dll` | `AppPatch` | 把开始菜单布局重置成厂商预设 | **不做**：同上，且会带捆绑磁贴 |
| `Dcinst.exe` | `AppPatch` | 见下 | **不做** |
| `Mbinst.exe` | `AppPatch` | 见下 | **不做** |

#### `Dcinst.exe` / `Mbinst.exe` 是什么（之前一直标「未逆向」）

两者都是 UPX 压过的 32 位 GUI 程序、带 Authenticode 签名、89–90 个资源（位图/图标/光标/
对话框），导入表只有 UPX 桩的四个函数。真正的身份在 `VS_VERSION_INFO` 里：

```
Dcinst.exe（1,233,704 B，sha256 f5947a30…a6a1f8e）
  CompanyName      SysCeo.com
  FileDescription  驱动总裁在线安装程序
  FileVersion      1.7.0.0
  LegalCopyright   Copyright © 江门市易云网络有限公司 All Rights Reserved.

Mbinst.exe（1,212,016 B，sha256 c76dd0bc…715f7b23）
  CompanyName      SysCeo.com
  FileDescription  软件魔盒在线安装程序
  FileVersion      2.0.0.0
  LegalCopyright   Copyright (C) 2012-2022 Jiangmen Eyun Network Co.,Ltd.
```

**它们是捆绑的在线安装器**，不是部署运行时的一部分：`Dcinst` 装「驱动总裁」、`Mbinst` 装
「软件魔盒」。SC 把这两个挂在 AppPatch 下、由部署链在目标机上拉起来，本质就是静默装软件。

结论：按宪章 §7 第 2 项（静默装软件/扩展）**不实现**，也不留接口。工序 12 的产物里
不该出现任何「在线安装器」这种东西 —— 这也是我们的 8 个文件里没有它们的直接原因。

#### 11.13.1 `ScTasks.exe /Reg` 的等价物：登录时登记

SC 在 specialize 阶段调 `ScTasks.exe /Reg`，把部署期任务登记进系统；我们的等价物是
unattend 里多出来的这一条（`if exist` 保护，盘上没有组件时静默跳过）：

```xml
<Path>cmd /c if exist "%SystemRoot%\System32\osp\osptd.exe" "%SystemRoot%\System32\osp\osptd.exe" --register</Path>
```

`osptd --register` 做的事：

```
schtasks /create /tn "OpenSysprepDeploy" /tr "...\System32\osp\osp-deploy.cmd"
                    /sc onlogon /ru SYSTEM /rl HIGHEST /f
schtasks /query  /tn "OpenSysprepDeploy" /fo LIST     ← 建完立刻核实
```

- **为什么是 SYSTEM**：specialize 阶段没有任何用户会话，登记不了「当前用户」的任务。
  代价是 SYSTEM 没有交互桌面，所以这条路径只跑任务、不画进度页；有界面的那条走
  `FirstLogonCommands`（首次登录，用户在、桌面也在）。两个入口共用同一个启动器。
- **为什么要核实**：计划任务建完可能被策略立刻清掉，只看 `/create` 的退出码看不出来。
- **为什么跑完要撤**（`--unregister`）：只在「全部完成」（退出码 0）时删任务；
  要求重启（3）与失败（1）都留着，下次登录再试。

#### 11.13.2 `ScRestart.exe` 的等价物：账本 + 续跑

账本落在 `<计划目录>\state.json`，任务粒度，只记「已完成」：

```json
{ "version": 1, "status": "running", "updatedAt": "2026-12-06 16:20:11",
  "rebootPending": true, "completed": ["preinstall#1", "preinstall#2", "install#3"] }
```

- 每跑成一个任务就落一次账（先写 `.tmp` 再改名：断电时宁可丢一次进度，也不留半截 JSON）
- 阶段在计划里标了 `restartAfter` 就走「排重启」分支：账本置 `rebootPending`，退出码 3
- 重启后的那次登录由计划任务拉起启动器，`--resume` 跳过账本里已有的任务，从下一阶段继续
- 全部完成时账本置 `done`，启动器随后 `--unregister`，登录任务删除
- 账本读不出来（坏 JSON）**直接报错停下**：猜不出「做到哪了」时继续跑，比停下来更危险
- 互斥量 `Global\OpenSysprepDeployRun`：两个入口同时被拉起时，后来的那个直接退出 0

单测覆盖（`tests/unit/test_deploy_resume.cpp`，7 例）：账本往返、重复标记不翻倍、
坏账本报错、跑完再跑全跳过、手工造「做了一半」的账本续跑、restartAfter 排重启 +
续跑清 `rebootPending`、重启失败不报成功、`persistState=false` 时完全不碰 state.json。

> 实机验证记录见 §11.14。

### 11.14 实机验证：登记 → 阶段间重启 → 续跑 → 自动撤销（2026-12-06 17:34）

环境：`Win10Fresh` 从 `clean-mother` 起，Win10 Education 22H2 x64，用户 `dev`（管理员，
`Mandatory Label\High`），被测程序是 CI 产物（`osptd 0.1.2`）。
运行计划 3 阶段：`preinstall` 1 个任务、`install` 1 个任务且 `restartAfter: true`、
`postinstall` 1 个任务，每个任务往 `C:\osp\e2e-marks.txt` 追一行。

**1）登记**（`osptd --register --plan C:\Windows\System32\osp\run`）：

```
计划目录: C:\Windows\System32\osp\run
计划任务: OpenSysprepDeploy
  $ cmd.exe /c if not exist "C:\Windows\System32\osp\run" mkdir "..."
  $ "schtasks.exe" /create /tn "OpenSysprepDeploy" /tr ""C:\Windows\System32\osp\osp-deploy.cmd""
                   /sc onlogon /ru SYSTEM /rl HIGHEST /f
  $ "schtasks.exe" /query /tn "OpenSysprepDeploy" /fo LIST
  已登记登录任务 OpenSysprepDeploy -> C:\Windows\System32\osp\osp-deploy.cmd
RESULT: OK
```

`schtasks /query /v` 读回：`Task To Run: C:\Windows\System32\osp\osp-deploy.cmd`、
`Run As User: SYSTEM`、`Schedule Type: At logon time`、`Status: Ready`。

**2）第一次跑**（`osp-deploy.cmd`，等价于首次登录那条钩子）：

```
17:34:36.395  阶段 1/3 开始：部署前（preinstall），1 个任务
17:34:36.490  [preinstall #1] 运行程序 cmd.exe /c echo pre>> ... -> exited（0，8ms）
17:34:36.499  阶段 2/3 开始：部署中（install），1 个任务
17:34:36.552  [install #1] ... -> exited（0，7ms）
17:34:36.557  阶段 install 标记了 restartAfter：安排重启，重启后从断点继续
17:34:36.582  osptd 结束：成功 2 个，失败 0 个，耗时 297ms
```

`state.json` 此时：`completed = [preinstall#1, install#1]`、`rebootPending = true`、
`status = running`。5 秒后机器重启（`net statistics` 显示统计起点 17:35:08）。

**3）重启后**（`dev` 自动登录 → 计划任务在登录时被拉起）：

```
17:35:25.137  osptd 开始执行运行计划：...\runplan.json
17:35:25.151  读到状态账本：...\state.json，已完成 2 个任务，状态 running
17:35:25.151  阶段 1/3 ... preinstall      ← 任务被跳过
17:35:25.153  阶段 2/3 ... install         ← 任务被跳过，且没有再排一次重启
17:35:25.154  阶段 3/3 开始：部署后（postinstall），1 个任务
17:35:25.190  [postinstall #1] ... -> exited（0，2ms）
17:35:25.226  osptd 结束：成功 1 个，失败 0 个，耗时 62ms
```

**4）收尾**：`e2e-marks.txt` = `pre / install / post` 三行；`state.json` 的
`status` 变 `done`、`rebootPending` 变 `false`；启动器随后 `--unregister`，
`schtasks /query /tn OpenSysprepDeploy` 报 `ERROR: The system cannot find the file specified.`
—— 登录任务已被删掉，不会每次登录都空跑。

> 这一轮踩到并修掉的自己的 bug：第一版把「要求重启」当成失败打印
> （`执行失败：阶段  #0 出错`，退出码 1），因为 `rebootRequested` 让 `ok=false`，
> 而失败分支排在它前面。现在「要求重启」先判、返回退出码 3，启动器才不会误删登录任务。

### 11.15 对标 ScDeploy 主程序：三段文案、部署分辨率、部署后重启

工序 12 把组件铺下去、认得出 SC 的每一个 exe，但「部署时屏幕上写什么、要不要改分辨率、
跑完怎么重启」这三件事，之前一直是骨架。这轮把 ScDeploy.exe 从样本里抠出来读了
（FUNM/FUNMX64，UPX 4.2.4 解包后 4.1 MB），依据是它的日志分节与 SC 的语言文件
`LANGS_SCCHS.bin`（= 落地到 `AppPatch\Scchs.sc` 的那份）。

#### ScDeploy 自己按什么节拍跑（日志分节顺序）

从解包后的字符串表提取出来的分节，就是它的主流程：

```
[Deploy.Initialization]       初始化
[Deploy.CheckLockFile]        锁文件：同一时刻只允许一个部署实例
[Deploy.Judge_Hijack]         部署主控被劫持判定
[Deploy.DisableVmrun]         禁止在虚拟机里部署
[Deploy.Modular]              选部署模块（四格 / 多彩 / 图片 / Aero）
[Deploy.Before.Task]          部署前任务
[Deploy.Before.UAC]           部署前 UAC
[Deploy.Before.DeployResolution]  部署前改分辨率
[Delpoy.Before.User] → [Delpoy.After.User]
[Delpoy.After.Systemset]      部署后系统设置
[Delpoy.After.Tasklist2/3/4]  部署后任务清单
[Delpoy.After.UAC]
[Delpoy.ReductionBoot]        还原启动项
```

对照下来，`osptd` 已有的部分是：锁（互斥量）、劫持判定、虚拟机判定、模块选择、
部署前/中/后任务、防篡改。**缺的是三件**，这轮补上：

| ScDeploy 的行为 | 语言文件里的键 | osptd 现在 |
|---|---|---|
| 三段文案（部署前/中/后 的标题与正文） | `Text1_DM1_Tilte` / `Text1_DM1_Text` / `Text2_*` / `Text4_*` | 配置 → `runplan.json` 的 `presentation.stages` → 图形页按阶段显示（`preinstall→before`、`install→during`、其余→`after`） |
| 部署分辨率 | `Lab_DeployResolution` / `DeployResolution_0..3` | `deploy::applyResolution()` 真的改显示模式并**回读校验**；失败只告警不中断；另有 `osptd --probe-display` 诊断入口 |
| 部署后重启 | `Cb_Reboot` + `Rb_Silence` / `Rb_Show` | `presentation.rebootAfterDeploy/rebootSilent/rebootSeconds`；静默走 0 秒，倒计时给秒数，`shutdown /a` 可取消 |
| 已用时间 | `Cb_DM1_Timer` / `Cb_DM2usetime` | `presentation.showElapsed` 控制进度页那一行 |

配置字段（`deploy.*`）：`stageTitleBefore/stageTextBefore`、`stageTitleDuring/stageTextDuring`、
`stageTitleAfter/stageTextAfter`、`showElapsed`、`rebootAfterDeploy`、`rebootSilent`、
`rebootSeconds`，与 `deployResolutionX/Y` 一起写进 `runplan.json` 的 `presentation` 段。

#### 实测（2026-12-06 18:44–19:05，Win10 Education 22H2 x64 客机）

**1）分辨率是真的能改**（`osptd --probe-display 1280x720`，在 `dev` 的交互会话里跑）：

```
当前分辨率：1718x918
切换到 1280x720 ...
切换后回读：1280x720（原 1718x918）
已恢复：1718x918
RESULT: OK
```

**2）同一条命令在 Session 0 里必失败**——这不是 bug，是会话差异：

```
当前分辨率：1024x768
[告警] 设置部署分辨率失败：设置 1280x720 失败：显示驱动拒绝该模式（DISP_CHANGE_FAILED）（继续部署）
```

Session 0 的虚拟显示固定 1024x768，改任何别的模式都会被驱动拒绝。部署程序在有桌面
的会话里（OOBE / 首次登录）才改得动；所以这条路径**失败只告警、不中断部署**，
否则会在没有桌面的机器上把整次部署卡死。

**3）三段文案与重启策略端到端**（计划里 1280x720 + 倒计时 60 秒）：

```
== before ==   1718 / 918
部署分辨率：1280x720（原 1280x720）
执行完成：3 个任务全部成功（耗时 360ms）
部署完成后重启：倒计时（60 秒，可用 shutdown /a 取消）
RESULT: OK
EXIT=0
== marks ==   pre / during / after
== abort shutdown ==   ABORT=0        ← shutdown /a 成功，说明倒计时真的挂上了
```

`ABORT=0` 是关键证据：`shutdown /a` 只有在**确实存在待执行的关机**时才返回 0，
说明 `InitiateSystemShutdownExW` 那次调用真的排上了倒计时，而且能被撤销。

#### 明知不做

- `[Delpoy.After.IEset]`、`[DeskTop.SynchroFavorites]`、`[DeskTop.SynchroIEhomepage]`
  —— 改主页 / 同步收藏夹，宪章 §7 第 1、4 项，不实现。
- `[DeskTop.DrvCeo]` —— 拉起驱动总裁在线安装器（就是 `Dcinst.exe`），§7 第 2 项。
- `[ScProtect.nt5]` —— NT5 的注册表保护逻辑，我们不做内核级防护（§7 第 6 项）。

### 11.16 四个呈现模块真的拆开（ScProcessBar / ScColourPb / Scpicm / TrueTrans）

这一行之前一直是 🟡「三选一的皮肤模块未拆」：`presentation.module` 有四个取值，
但四个分支共用同一套布局，只有进度条那一条画法不同 —— 名字有四个，模块只有一个。

SC 那边是**四个独立的 exe**（`ScProcessBar.exe` / `ScColourPb.exe` / `Scpicm.exe` /
TrueTrans 控件），语言文件的描述也各说各的：

| SC 组件 | 语言文件 | 它的本质 |
|---|---|---|
| ScProcessBar | `Items_Line11/12` 四格进度部署模块 | 四个步骤带进度的**步骤条** |
| ScColourPb | `Items_Line31/32` 多彩进度条部署模块 | 一条**会换色的粗进度条** |
| Scpicm | `Items_Line41/42` 图片控件部署模块 | **加载图片**的图形化界面 |
| TrueTrans | `Items_Line22` | 让部署窗体拥有 **Aero 风格**的控件 |

宪章不允许拆成四个进程（§七 第 8 条：同一 exe 的四种渲染模式）。所以拆的是**模块边界**：
`core/presentation/` 下一个接口 + 四个实现，每个实现自己决定**版面、配色、窗口样式**：

| 模块 | 版面特征（1280x720） | 窗口 | 画法 |
|---|---|---|---|
| grid | 进度区 110px 高、位于 40%，标题在 10% | 置顶无边框 | 四格按 25% 递进填充，每格带顶部高光与步骤名 |
| trueTrans | 进度区 20px、位于 52%，整体靠下 | **DWM 玻璃**（`DwmExtendFrameIntoClientArea`） | 纵向渐变玻璃底 + 单色填充 + 上半段高光 |
| colorBar | 进度区 56px、位于 44%，四周留白多 | 置顶无边框 | 逐列色相循环（红→橙→黄→绿→青→蓝→紫），上方右对齐「总进度 NN%」 |
| image | 进度区 6px、位于 86%，标题压到 68% | 置顶无边框 | 铺背景图 + 下 1/3 渐变暗带；无图时老实用深色底 |

接口见 `core/include/core/presentation.hpp`：`Scene`（状态快照）/ `Layout`（版面矩形）/
`BackgroundSource`（页面把「有没有图、怎么铺」交给模块）/ `PresentationModule`。

#### 单测（`tests/unit/test_presentation.cpp`，8 例）

- 四个 id 与 SC 语言文件里的模块名一一对应，未知 id 回落 grid
- 只有 TrueTrans 声明 `usesGlassFrame()`
- 六个版面矩形两两不同（不是一套布局换四个名字）
- 离屏渲染到 32 位 DIB 后逐像素断言：
  - 四格在 0/50/100% 时填的格子数分别是 0/2/4
  - 多彩条左端 R>B、右端 B>R（色相确实在走）
  - Aero 填充段上半截比下半截亮（高光在）
  - 图片模块有图时铺图、无图时是深色底
  - 同一份状态在四个模块里采样到的像素两两不同

#### 实机四张截图（2026-12-06 20:23，Win10 Education 22H2 x64）

在 `dev` 的交互会话里用计划任务拉起（Session 0 拿不到可见窗口站）：

```
EXIT grid=0        shot-grid.bmp      1718x918  sha256 2a17126242…
EXIT trueTrans=0   shot-trueTrans.bmp 1718x918  sha256 987533cfb4…
EXIT colorBar=0    shot-colorBar.bmp  1718x918  sha256 5aae95e0a0…
EXIT image=0       shot-image.bmp     1718x918  sha256 c03ad6b9d0…
四张两两不同（6 对全不同）
```

肉眼核过四张：四格是「① 部署前 / ② 部署中 / ③ 部署后 / ④ 完成」四格条 + 每格步骤名；
Aero 是带高光的细条、文字压在中部；多彩是红橙渐变的粗条 + 右上「总进度 20%」；
图片模块文字压在下 1/3、6px 细线。

#### 截图抓出来的两个自己的 bug（都已修）

1. **多彩的「总进度」被屏幕右缘裁掉**：标签放在 `progress.right + 16`，而进度条本身
   已经铺到 `width - 80`，等于把标签画到了屏幕外。改成条上方右对齐。
2. **图片模块标题与文案重叠出重影**：标题框 72%~+52px 与文案框 76% 叠了 15px。
   改成标题 68%、文案 78%，中间留 10% 空档。

两处都只有**看真截图**才发现 —— 单测当时是绿的，因为它只断言「有内容、颜色够多」。

#### 验收脚本

`verify_presentation.py` 新增两段：四张画面两两不同（行签名比较）、
模块版面落点差得开（四格 vs 图片、多彩 vs Aero）。这里刻意只用 `abs(差) > 0.05`
而不断言谁高谁低：最花的那一行会随屏幕尺寸漂，方向性断言在换分辨率时会变成假失败
（1024x768 与 1718x918 实测出现过翻转）。

### 11.17 ScDeployBG：背景是独立的图层，不是某个模块的私产

之前这一行是 🟡「host/ui 部署背景」：配置里有 `background` / `backgroundImage`，
但**只有 image 模块会铺**，grid / trueTrans / colorBar 三个模块开头就写着
`(void)background;` —— 选了背景图也没人看。而 SC 那边 `ScDeployBG.exe` 是
**独立的一个进程**，在所有进度界面底下铺背景，和用哪个进度模块无关。

拿 FUNO.exe（= ScDeployBG，Delphi/VCL，`TWICImage` + `uSMBIOS` + `Timer`）对了一遍，
它的三件事：读 SMBIOS 判品牌、按品牌选图、多图按 Timer 轮换。

#### 品牌串表（硬编码在 ScDeployBG 里，48 条，逐条抄下来）

```
Unknown / HUAWEI / Timi / Apple / Apple Inc. / Microsoft Corporation / surface /
Microsoft / Alienware / LENOVO / LEGEND / Lenovo / Acer / HASEE / HASEE Computer /
Hasee Computer Co.,Ltd. / Hasee / Terrans Force / Haier / Sony / thtf / Thtf /
VmWare / VMware, Inc. / innotek GmbH / VirtualBox / Asus / ASUSTeK COMPUTER INC. /
Dell Inc. / Dell / HP / Hewlett-Packard / BenQ / Gigabyte /
Gigabyte Technology Co., Ltd. / MSI / Micro-Star International Co., Ltd. / Foxconn /
INTEL / SAMSUNG / SAMSUNG ELECTRONICS CO., LTD. / Samsung / Onda /
Onda Technology Corporation / TOSHIBA / Toshiba / Gateway / eMachines
```

`core/oem` 现在把这张表原样搬成 `brandRules()`（36 条规则、48 条串，同一品牌的
多个别名归到同一个键），`classifyBrand(bios)` 先看 Manufacturer，认不出再退到
ProductName / Version —— 有些机器 Manufacturer 是 `To Be Filled By O.E.M.`，
品牌只出现在型号里。

#### 两个改法

| 问题 | 改法 |
|---|---|
| 背景只有 image 模块铺 | 背景改成**页面级图层**：`paint()` 先铺背景，再把 `scene.hasBackground 交给模块；模块据此跳过自己的全屏实底 |
| 多图模式不认品牌 | `loadImages()` 多图时先找 `<目录>\<品牌>\`，没有该目录再退回目录本身；命中的品牌打进 `--preview-presentation` 的输出 |

压暗也不能用 `FillRect`：GDI 没有 alpha，一块实心暗带会把图整片盖成纯色，观感上和
「没有背景」一样。改成造一张 1×N 的 32 位 DIB、逐行写 alpha，再用 `AlphaBlend`
（msimg32，Win2000 起系统自带）横拉到整幅 —— 上半屏原图可见，越往下越暗。

#### 实测（2026-12-06 21:3x，Win10 22H2 x64 客机）

素材：`C:\osp\bg\red.bmp`（红）、`blue.bmp`（蓝）、`C:\osp\bg\vmware\green.bmp`（绿）。
客机 BIOS 厂商是 `VMware, Inc.` —— 正好落在表里。

```
grid + multi（目录 C:\osp\bg）   背景品牌：vmware     顶部像素 (40,180,80) ← 绿图
grid + single（red.bmp）         背景品牌：unknown    顶部像素 (200,40,40) ← 红图
trueTrans + single（red.bmp）    背景品牌：unknown    顶部像素 (200,40,40)
colorBar + single（red.bmp）     背景品牌：unknown    顶部像素 (200,40,40)
```

第一行是关键：目录里同时有红、蓝和 `vmware\green.bmp`，程序挑了绿的那张，
并把品牌打进输出 —— 品牌子目录真的生效。后三行证明三个原本完全忽略背景的模块
现在都铺上了图。

同一张图的纵向取样（grid + multi，x=860）：

```
y=20 (40,180,80)  y=300 (40,180,80)  y=700 (41,128,78)  y=850 (26,62,49)
```

上沿是原图，越往下越暗 —— AlphaBlend 的渐变遮罩按预期工作，不是一块实心暗带。

#### 单测（`tests/unit/test_deploy_background.cpp`，5 例）

- 48 条串一条不少、brand 键全小写
- 同一品牌的多个别名归到同一个键（LENOVO/LEGEND/Lenovo → lenovo；VMware, Inc./VmWare → vmware）
- 认不出的厂商回 `unknown`，大小写不影响判定
- 厂商认不出时退到型号/版本（`To Be Filled By O.E.M.` + `LENOVO ThinkCentre` → lenovo）
- 有背景时模块不许再铺满屏实底：上半屏必须还是背景色、下半屏必须已经压暗

### 11.18 ScRestart / ScClosebox / ScSkipWLAN：三个小件到底是什么

这三行一直是 ⬜，之前只知道名字。这一轮把它们的**身份、调用契约、机制**都取证到位了。

#### 身份：三个资源 id

| SC 组件 | 资源 id | 解包后 | 判定依据 |
|---|---|---|---|
| ScRestart | `PUBG`/`PUBCG` | 594,432 B，Delphi VCL | `VS_VERSION_INFO` 的 InternalName = `ScRestart`；窗体类 `ScRestart`；字符串 `S Will Restart the computer`、`RestartMa` |
| ScClosebox | `FUNT` | 480,688 B，Delphi VCL | 窗体类 `ScClosemsbox`；只有它一个 PE 含这个名字 |
| ScSkipWLAN | `FUNX` | 3,683,760 B，Delphi VCL + GR32 皮肤 | 单元名 `TSWLAN`、窗体类 `Scskipwlan`、导出名 `Scskipwlan.exe` |

#### 调用契约（从 ScTasks 的字符串表逐条读出）

```
\AppPatch\ScClosebox.exe              ← 无参：关「是否重启」框
\AppPatch\ScClosebox.exe /Net         ← 关「网络设置」框
\System32\ScSkipWLAN.exe              ← 无参
\AppPatch\ScRestart.exe               ← 无参
\AppPatch\ScRestart.exe /r            ← 重启
```

配套日志与配置键：`[DeskTop.CloseBox] True`（对应复选框 `Cb_CloseRestartbox=关闭系统弹出的重启对话框`）、
`CloseNetSetBox` / `/Net` 模式、`[DeskTop.Rebootsys] True | Show` 与 `True | Silence`
（对应单选 `Rb_Show=倒计时重启[有界面]` / `Rb_Silence=静默重启[无界面]`）。
ScTasks 里还有一条兜底：`cmd /c syteminfo & syteminfo & shutdown /r /t 0`
（`syteminfo` 是 SC 自己的拼写错误，命令必然失败 —— 这条兜底其实不生效）。

#### 机制：三个都是「窗口/进程操作器」

它们都没有走服务、驱动或注册表大规模改写，导入表与代码里出现的是同一组 API：

| 组件 | 代码里出现的 API | 说明 |
|---|---|---|
| ScClosebox | `EnumWindows` `FindWindowA` `GetClassNameA` `GetWindowTextA` `PostMessageA` `SendMessageA` `ShowWindow` `DestroyWindow` `IsWindowVisible` | 轮询找对话框（`#32770`），发关闭/确定 |
| ScRestart | 同上 + `WinExec` + `CreateEventA`／`WaitForSingleObject` | 先清挡路的框，再起 `shutdown` |
| ScSkipWLAN | `EnumWindows` `EnumChildWindows` `FindWindowW` `PostMessageW` + `OpenProcess`／`TerminateProcess` | 关窗口，关不掉就杀持有它的进程 |

#### 实机取证（2026-12-06 23:0x，Win10 22H2 x64 客机，`clean-mother` 快照）

**ScSkipWLAN**：跑完 `EXIT=0`，但注册表**一个字节都没动**：

```
[运行前] wlansvc  STATE=STOPPED(1077)   Start=0x3
[运行后] wlansvc  STATE=STOPPED(1077)   Start=0x3
HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\OOBE 导出文件：前后完全相同
```

结论：它**不是**靠停服务/改注册表来跳无线页的，而是靠上面那套「关窗口 / 杀进程」。
我们这台客机没有无线网卡（wlansvc 本就是 STOPPED 1077），所以它无事可做、直接退出 0 ——
这也说明它在「没有 WLAN」的机器上是完全无害的空转。

**ScClosebox**：`EXIT` 不返回 —— 它是个**常驻看门狗**：

```
[无参]   6 秒后仍在：ScClosebox.exe  PID 4828  Session 0  6,844 K  MainWindowTitle 为空
[/Net]   6 秒后仍在：ScClosebox.exe  PID 5920  Session 0  6,452 K
```

它自己不开窗、不退出，靠定时器反复扫窗口。这也解释了为什么必须在**交互会话**里跑：
`EnumWindows` 只看得到调用者所在会话的窗口。

**ScRestart `/r`**：在 Session 0 里跑完就退出，**没有触发重启**（`LastBootUpTime` 前后都是 23:01:19，
进程也没留下）。理由同上：它是 VCL GUI 程序，要在有桌面的会话里显示倒计时窗；Session 0 里
它既开不了窗也找不到目标，于是什么都不做就退出。

#### 我们怎么办

| SC 组件 | 我们的处置 |
|---|---|
| ScRestart | **已被等价覆盖**：`state.json` 断点 + `--resume` + `--allow-reboot`（§11.13.2 / §11.14 实机走通了「排重启 → 重启 → 登录续跑 → 自动撤销任务」） |
| ScClosebox | **改成机制等价**：不写常驻看门狗去点别人的对话框，而是在静默重启时直接 `InitiateSystemShutdownExW(..., bForceAppsClosed=TRUE, ...)` 让系统自己关掉挡路的程序。倒计时模式仍传 `FALSE`（那是留给用户取消的机会，不该替他强杀） |
| ScSkipWLAN | **不做**：应答文件里已有 `<HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>`（§9.5 已核对），这是干净的声明式做法；而 ScSkipWLAN 的实现是关窗口／杀进程，属于对目标机的侵入式操作，且实测在无 WLAN 机器上空转。有了 OOBE 选项，再补一个「杀进程」的工具没有收益 |

> 顺带一条对「不做」的修正：之前把 ScClosebox 归到「把用户挡在系统外面」是**读错了**。
> 它的真实作用是「部署/重启时把系统弹出的对话框关掉」，SC 自己也是用一个复选框
> `Cb_CloseRestartbox` 让用户选的。所以它该做，只是该以「强制关闭」这种更干净的形式做。

### 11.19 工序 1/3/5/6/9 的等价实现：把「判定」变成「动作 + 读回」

`§11.5` 回答的是「SC 那四步在这台机器上还成不成立」，结论是 1/3 不适用、6 无事可做、
9 不该做。但判定只说明**为什么不做**，说明不了**那我们做了什么**——工序表里这五格
（含 5「写封装文件」）长期只有「跳过」两个字，用户看不出工具替 SC 承担了哪部分。

这一轮把五步各自的**目的**翻成 NT6 的做法，每步都有真动作、读回与一句话结论。
落点是新模块 `core/gates`（1/3/6/9）与 `core/sysprep_files`（5），
外加一个能单独跑的取证入口 `ospt --stage-check`。

#### 五步的对应关系

| 工序 | SC 的原动作 | 目的 | 我们的等价物 | 落点 |
|---:|---|---|---|---|
| 1 | 用 `Schdc.inf` / `mshdc.inf` 把 IDE 控制器切到标准双通道 | 映像换台机器还能起来 | 给临界设备库补标准存储控制器兜底：`pci#cc_0106`→`storahci`、`pci#cc_0108`→`stornvme` | `gates::applyStorageStandard` |
| 3 | 用 `dtecthal.inf` 把 HAL 换成 Standard PC | 目标机重新识别电源/HAL | 补 `acpi#*pnp0a03`→`acpi` 的引导期兜底；NT5 另给 `Sysprep.inf` 写 `UpdateHAL` / `UpdateUPHAL` | `gates::applyAcpiStandard` |
| 5 | 解内嵌的 sysprep 组件写进 `System32\sysprep`（失败打 `Error:File extraction failed!`） | 封装文件就位 | 核对系统自带的组件（NT6 只要 `sysprep.exe`，NT5 要 `setupcl.exe`），把应答文件随映像落一份，NT5 补写 `Sysprep.inf` | `sysprep_files::stage` |
| 6 | 清空 `System32\dllcache` | 让部署阶段重新落文件 | 目录真存在（XP/2003）且开了 `--allow-risky-steps` 才清；不存在就报组件存储的账（`WinSxS\Backup` / `servicing\Packages` / `DriverStore`），**不动 WinSxS** | `gates::clearDllCache` |
| 9 | `reg delete Enum\{ACPI,PCI}_HAL /f` 四组 × 四控制集 | 让目标机重建硬件抽象层 | 一个键都不删；改成封装**之后**核对：HAL 仍由 ACPI 提供、`Enum\*_HAL` 在、设备树的问题码没有增加 | `gates::auditHal` |

三条硬规矩，全是踩出来的：

1. **只增不覆盖**。CDD 条目已存在但 `Service` 不同，一律不动并记一条冲突。
   覆盖它等于把当前这台机器在下次引导时换成一个没装的驱动 —— 正是 `0x7B`。
2. **写一个、读回一个**。注册表写成功不等于生效（32 位进程还会被 WOW64 重定向），
   读回不一致就记失败，不记「已写入」。
3. **不删注册表键**。工序 9 只核对。删除路径在模块里根本不存在，
   免得以后有人「顺手补上」。

#### 工序 2 补的是判定层，不是动作层

动作（按 HWID 归包 → `pnputil` 删包）在 §11.11 就有了。缺的是**删完怎么知道没删坏**：

- 删之前先给设备树拍一张照：在用设备数 + 带问题码（`CM_PROB_*`）的设备数。
- 删之后再拍一次，两个方向一起核对：包必须真的少了（原来的读回），
  设备树的问题码**不许变多**（新加的）。后者一多就判这一步失败 ——
  目标机上一台设备变「黄色感叹号」，封出来的映像就是坏的，
  而 `pnputil` 的退出码可能是 0。

`drvinv::Device` 因此多了一个 `problem` 字段，由 `CM_Get_DevNode_Status` 填。

#### 单测：15 例，都不需要管理员

| 用例 | 钉住什么 |
|---|---|
| CDD 计划三态 | 缺失 → 建；一致 → 不动；服务不同 → 冲突且不写 |
| 标准存储条目 | 必须正好 AHCI + NVMe 两条，ID 前缀 `pci#cc_`、GUID 带花括号 |
| ACPI 条目 | `acpi#*pnp0a03` → `acpi` |
| NT5 两行 | `UpdateHAL=*` 与 `UpdateUPHAL=…` 的键名逐字 |
| 问题设备计数 | 只数 `problem!=0`，样本最多 10 条；全正常时返回 0 |
| dllcache 不存在 | `existed=false`，结论里必须出现 WinSxS 的账 |
| dllcache 存在但没开开关 | 文件一个不动 |
| dllcache 真清 | 删 2 个文件、10 字节、目录保留 |
| `Sysprep.inf` 正文 | 四个节名 + `BuildMassStorageSection=Yes` + HAL 行 + CRLF |
| 工序 5 就位 | 应答文件落盘且读回大小一致；NT6 不许写 `Sysprep.inf` |
| 工序 5 缺组件 | 缺 `sysprep.exe` 就失败，不等工序 8 才炸 |
| NT5 缺 `setupcl.exe` | 说明「本工具不分发微软文件」 |
| NT5 齐 | 写 `Sysprep.inf` 且带 `UpdateHAL=*` |
| HAL 审计 | ACPI 键在、`ok == 键在`、结论里写明「不删」 |

写 HKLM 的那两条（`applyStorageStandard` / `applyAcpiStandard`）在单测里走
`gates::memoryCddStore()`：临界设备库抽成 `CddStore`（一个 `existing`、一个 `write`），
产品传真注册表，测试传内存表。不这么抽，测试目标就得提权往 `HKLM\SYSTEM` 写东西 ——
而 `tests/unit/CMakeLists.txt` 明确钉了 asInvoker，CI 的非提权步骤会直接红。

同理，工序 5 在单测里跑在 `options.equivalentSystemRoot` 指向的临时目录，
不会往真实的 `System32\sysprep` 落文件。

#### 实机记录（2026-12-07，Win10 Education 22H2 x64 客机，`clean-mother`）

只读预览（`ospt --stage-check`，dev 账号，不提权）：

```
[1] 工序 1 改 IDE 控制器 → 标准存储控制器兜底
  需新建 2 条 / 已就位 0 条 / 冲突 0 条
  待建 pci#cc_0106 → storahci
  待建 pci#cc_0108 → stornvme
[2] 工序 3 改电源模式 → ACPI 引导期兜底
  需新建 1 条 / 已就位 0 条 / 冲突 0 条
[3] 工序 5 写封装文件 → 组件核对 + 应答文件随映像
  系统版本：10.0 build 19045 (SP 0) Windows 10 Education，NT6分支
  必需组件：sysprep.exe / 可选组件：setuppcl.exe
[4] 工序 6 清 DllCache → 存在才清，否则报组件存储的账
  本机没有 dllcache 目录（Vista 起由组件存储承担）；WinSxS\Backup 2122 个文件、
  servicing\Packages 2520 个包、DriverStore 672 个仓库，未改动
[5] 工序 9 处理硬件抽象层 → 只核对，不删键
  HAL 完好：@hal.inf,%acpi_amd64.devicedesc%;ACPI x64-based PC；带问题码设备 0 个
  设备树：174 个在用设备，其中带问题码 0 个
RESULT: OK
```

真写（SYSTEM 计划任务跑 `--stage-check --execute`）：

```
[1] 存储控制器兜底：新建 2 条、已有 0 条、冲突未动 0 条
  启动盘设备实例: SCSI\Disk&Ven_NVMe&Prod_VMware_Virtual_N\5&25a13950&0&000000
  控制器驱动: stornvme / Standard NVM Express Controller
  当前启动盘存储控制器：stornvme（已是微软标准驱动）
  写入 pci#cc_0106 → storahci（读回一致）
  写入 pci#cc_0108 → stornvme（读回一致）
[2] ACPI 引导期兜底：新建 1 条、已有 0 条、冲突未动 0 条
  写入 acpi#*pnp0a03 → acpi（读回一致）
[5] HAL 完好：… 带问题码设备 0 个（不删任何 HAL 键）
RESULT: OK
```

`reg query` 读回（三个键都在，值正确）：

```
CriticalDeviceDatabase\pci#cc_0106     Service=storahci   ClassName=HDC
CriticalDeviceDatabase\pci#cc_0108     Service=stornvme   ClassName=SCSIAdapter
CriticalDeviceDatabase\acpi#*pnp0a03   Service=acpi       ClassName=System
```

**重启之后**（`LastBootUpTime = 2026-12-07 00:33:16`）：

```
[1] 需新建 0 条 / 已就位 2 条 / 冲突 0 条
[2] 需新建 0 条 / 已就位 1 条 / 冲突 0 条
--execute 再跑一遍：条目已存在且指向同一个服务，不动
```

三件事同时被证实：条目落盘了、**带这三条条目能正常引导**、再跑一遍是幂等的。
`--stage-check` 传 `--unattend <文件>` 时工序 5 会把应答文件写进
`System32\sysprep\OsptSysprep.xml` 并读回大小；不传就只核对组件。

#### 一处仍然要说清的边界

工序 1 的等价物**不是**「把当前控制器换成标准模式」。NVMe / AHCI 上的启动盘
已经由微软标准驱动接管，硬切只会丢盘（§11.5 第一行）。我们做的是给**目标机**
留后路：缺哪条兜底就补哪条。所以这台机器上它报「已是标准驱动」却不因此跳过 ——
补条目这件事本来就与当前驱动无关。

> 顺带一条 UI 之外的收获：`--stage-check` 让这五步可以在**不执行 sysprep**的前提下
> 单独取证。以前每次验证都要把母盘封掉、重启、回滚（一次 105 秒 + 一轮重启），
> 现在一两秒就能看到结论。

### 11.20 SC 的真实执行顺序：从反汇编里钉死（工序 2 在 sysprep 之后）

这一步回答的是 §11.10 留下的最后一个悬案：工序 10/11 到底在 `RunSysprep` 前后？
SC 那次实跑没留下带全序的日志，光看日志永远定不了。于是改成看代码。

#### 方法

`Scpt_unpacked.exe` 的 `[Sysprep.*]` 日志标签是**内联在 `.text` 里的 UTF-16 字符串**。
每个标签都只被引用一次（Delphi 的 `mov eax, <串地址>` + `call <AddLog>`），
所以「引用点的地址顺序」就是「执行顺序」——只要它们落在同一个函数体里。

验证：所有 13 步的标签引用点都在 `0x8b3c10`（函数起点）到 `0x8b501c`（统一出口）之间；
用 Capstone 从每个标签点线性反汇编，可见它们之间只有**向前的条件跳转**（配置关掉时整块跳过）
和**跳到 `0x8b501c` 的错误出口**，没有向后跳转 —— 顺序是直的。

#### 地址表（即可执行顺序）

| 顺序 | 标签 | 引用点 | 顺带读到的配置键 / 开关 |
|---:|---|---|---|
| 1 | `[Sysprep.ChangeHdc] Begin` | `0x8b3d20` | |
| 2 | `[Sysprep.ChangeStandardPC] Begin` | `0x8b3d8a` | |
| 3 | `[Sysprep.WriteUnattend] Begin` | `0x8b3e57` | |
| 4 | `[Sysprep.Decodesysprep] Begin` | `0x8b3ec8` | |
| 5 | `[Sysprep.ClearDllcache] Begin` | `0x8b418f` | |
| 6 | `[Sysprep.Systemsettings] Begin` | `0x8b4250` | |
| 7 | `[Sysprep.Run] Begin(Sid)` | `0x8b4300` | NT5 走 `sysprep.exe -quiet -mini -reseal -noreboot`（`0x8b4376`），NT6 走另一条 |
| 8 | `[Sysprep.Run] End` | `0x8b4919` | |
| 9 | `[Sysprep.RemoveDriver] Begin` | `0x8b49b9` | `UninstallDrivers`（`0x8b492d`）、`RemoveDrivers`（`0x8b496b`） |
| 10 | `[Sysprep.LoadsrsDrivers] Begin` | `0x8b4a72` | `LoadsrsDrivers`（`0x8b4a86`）→ `ScSRS.exe -winxpx86`（`0x8b4b17`） |
| 11 | `[Sysprep.LoadsrsDrivers]` + `LoadmsDrivers` | `0x8b4b5b`/`0x8b4be4` | `LoadmsDrivers`（`0x8b4b62`）→ `ScSRS.exe -ms`（`0x8b4bb5`） |
| 12 | `[Sysprep.Shal] Begin` | `0x8b4c49` | |
| 13 | `[Sysprep.AddDeployfiles] Begin` | `0x8b4cf9` | |
| 14 | `[Sysprep.ClearJunkfiles] Begin` | `0x8b4f48` | |

按工序号读这张表：**1 → 3 → 4 → 5 → 6 → 7 → 8 → 2 → 10 → 11 → 9 → 12 → 13**。

三个结论：

1. **10/11 在 sysprep 之后**（悬案解决，答案与我们之前「按工序号跑」落点一致，但理由换了）。
2. **工序 2 也在 sysprep 之后** —— 这一条我们之前做错了（编排器把 2 排在 8 前面）。
3. **工序 9 排在 10/11 之后** —— 我们之前是 9 紧跟 8。

#### 结构上的旁证

工序 1/3 的块里能读到一个共同的收尾跳转 `jmp 0x8b501c`（错误出口），
而 9/10/11 的块里都有 `call 0x7e3f0c; test al,al; jne <跳过整块>`：
**配置关掉时整块跳过，不会重排**。这与「地址顺序 = 执行顺序」互相印证。

顺带钉住两件之前靠猜的事：

- 工序 10 传给 `ScSRS.exe` 的是 `-winxpx86`（NT5 分支上），不是 `-ms`；
- 工序 11 的配置键就叫 `LoadmsDrivers`，对应 `-ms` —— 所以 **MS SRS 属工序 11**，
  不是上一版写的「工序 10 的第二趟」。§11.10 已改。

#### 代码这边跟着改了什么

- `pipeline::executionOrder()`：把上面那串顺序写死成一份表，`run()` 按它推进；
  工序表仍按 1..13 显示，`textReport` 多一行「执行顺序」。
- 工序 11 的执行器改名 `MsDrivers`：先 `Set::MsSrs`（srs/MS），再 `Set::SystemDrivers`（vmd/）。
- 单测两条：`executionOrder()` 必须恰好是那一串、且 13 个 id 一个不少；
  工序 10 的说明里不许出现 `MS SRS`、工序 11 必须点名它。

#### 一条没做成的动态验证（如实记）

想再补一个动态证据：先在 guest 里写一条测试 CDD + 一个服务键，再跑 `/generalize`，
看它们会不会被清掉（若会被清，就说明「注入必须在 sysprep 之后」是硬约束）。
两轮都没跑成：

```
sysprep.exe /generalize /oobe /quiet /quit
  → 11 秒退出、退出码 0、没有生成 Sysprep_succeeded.tag
  → HKLM\SYSTEM\Setup\Status\SysprepStatus  GeneralizationState = 0x7
```

`GeneralizationState=7` 是「已经 generalize 过」。也就是说这台 guest 的母盘本身就是
一张已封装的映像（不是审核模式），sysprep 直接拒绝再封，连 setuperr 都没写。
这解释了那 11 秒：**不是我们的参数问题，是这台机器不能再封**。

要把这个实验补上，需要一张**未经 generalize** 的安装（重装或找回封前的快照）。
这一轮没有，所以「generalize 会不会清 CDD」仍是空白 —— 不写成已知。

> 关于 `-ms` 的语义还有一点没钉死：`ScSRS.exe -ms` 解出来的数据是 `MS SRS`，
> 我们按「微软随系统分发的驱动集合」理解（18 个 i386 `.sys`，厂商是 LSI/Adaptec/QLogic 等）。
> 它也可能是别的缩写。但我们**只用它来划边界**（哪一套不进厂商标），
> 不依赖这个解释的正确性 —— 就算理解偏了，落盘的仍是 SC 自己那套文件。

### 11.21 一键修复与「立即处理」：SC 的四态面板 + 每行一个按钮

§11.5 起一直在写工序，这一节回到界面侧：母盘系统页的「封装体检」在 SC 里是四个互斥面板，
以及为什么「立即处理」在我们的模型里落在列表的一列上。

#### SC 的结构（DFM 原样）

| 块 | 矩形 | 内容 | 何时可见 |
|---|---|---|---|
| `Gb_Osallinfo`「封装体检」 | 16,9 572x352 | `Pan_Scan`（Pic_Scan 33,53 84x66 + Btn_ScanTip1/2 + `Btn_Scan` 208,234 140x42） | 进页面时 |
| 同上，`Pan_Scanning` | 20,11 533x310 | `Pic_Scanning` 225,119 84x66 + `Lab_Scanning` 0,191 533x21「正在扫描,请稍候...」 | 点过体检、还没扫完 |
| `Gb_ScanOutList` | 16,9 572x352 | `Lab_ScanResults` 3,7 365x20 + `Lab_Rescanf` 374,12 79x21 + `Btn_OsRepair` 459,3 110x36 + `Mb_ScanOutList` 3,45 566x296 + `ScanBar1` | 扫完之后 |
| `Gb_Repairend` | 16,9 572x352 | `Lab_Repairend` 3,99 566x46 + `Lab_Rescan` 255,175 57x21 + `Btn_Repairend` 228,211 110x36 | 一键修完之后 |

`Gb_ScanOutList` / `Gb_Repairend` 在 DFM 里 `Visible=False`，靠页面函数按状态打开 ——
我们的模型也是这么做的（`ScanView::stage` 四态），只是**坐标表带着 DFM 的设计期
`Visible`**，套完坐标必须把运行期的可见性再盖回去一次（漏了这一步，扫完点开来是空白）。

#### 文案（`[Scandata]`，逐字）

```
ScanResultsA=扫描完成，共发现      ScanResultsB=个问题需修复
ScanResultsC=恭喜你，体检各项指标正常
ScanResultsD=扫描完成，部分问题需手动修复，请根据提示处理
Normaltip=,各项指标状态正常!
Btn_Execute=立即处理   executing=执行中...   Execution=执行完成
```

`Normaltip` 开头那个逗号是 SC 自己的拼接胶水（项名 + `,各项指标状态正常!`），
我们落成「项目」「状态」两列，状态列写「各项指标状态正常!」。

#### `Btn_Execute` 为什么没有坐标

DFM 里查不到 `Btn_Execute`，它属于 `[Scandata]` 那一节 —— **每一条命中行运行时创建一个按钮**，
画在 `Mb_ScanOutList` 里。我们的页面模型没有「动态控件」这一层（一个 `Field` 一个 HWND），
所以同一件事落在列表的最后一列「处理」上：

| 行状态 | 单元格文字 | 可点 |
|---|---|---|
| 命中且能自动修 | `立即处理` | 是（点该列触发这一项） |
| 正在修 | `执行中...` | 否 |
| 修完 | `执行完成` | 否 |
| 只能人工 | `需手动` | 否 |
| 正常 / 未检查 | 空 | 否 |

这是**有据的偏离**（记在 `excludedControlIds()` 的注释里：`Btn_Execute` 是动态控件，
我们用列表列表达），不是漏做。

#### 判定与执行放在 core/repair

`--repair` 原来自己写了一套「体检 → 可修项 → prepare 动作 → 执行 → journal」。
界面要复用就不可能抄一份，所以提到 `core/repair`：`build()` / `buildOne()` / `execute()`。
命令行与界面共用同一个执行器，差别只在**输入范围**：

- `--repair`：只跑 `checkTweaks`（优化项）。宪章 §13 与 verify_tweaks.py 钉着
  「只碰优化项，不许顺手改 BCD」，这条不能因为界面要修更多而放宽。
- 界面一键修复 / 立即处理：按整份体检结果修，所以 `cmd:powercfg /hibernate off`
  （休眠占用）这类项也会被修 —— 与 SC 一样，SC 的扫描列表里本来就有休眠那条。

顺带修掉一个一直没被消费的动作前缀：`envcheck` 给「休眠占用」标的是
`cmd:powercfg /hibernate off`，而 `--repair` 把它当成优化项 id 塞进 `sysTweaks`，
`prepare` 认不出就「未知优化项，已跳过」—— 也就是说**这个洞一直在静默漏修**。
现在 `cmd:` 由 `repair::execute` 用 `cmd.exe /c` 跑，退出码 0 记一条修复。

#### 单测与实机

单测新增 8 例（`test_repair.cpp` 6 例 + `test_ui.cpp` 2 例，共 333 例 / 29,527 断言）：
四类切分、单项过滤、`cmd:` 只在真带前缀时切、只能人工的项报错不静默、已正常的项是空计划；
界面侧压四态面板互斥、三条 ScanResults 文案、处理列的三种文字与「需人工/正常不给按钮」。

冒烟测试新增 3 条真实窗口断言：体检后落在结果态且 `Gb_ScanOutList` 可见（初始面板让位）、
`Btn_OsRepair` 接到动作、列表「处理」列发 `NM_CLICK` 能触发「立即处理」。
这三条第一次跑时全是红的 —— 原因不是接线错，而是**前面的走查已经切到别的页**，
`panel->controlAt()` 取的是当前页的控件，跨页拿到的是别人的句柄；先切回第 1 页才对。

客机（Win10 19045，SYSTEM 计划任务）：

```
--repair --execute  → 26 条 RegSetValueEx，journal 26 条回滚记录
                     「优化完成，已修复 26 个问题」  RESULT: OK
--rollback … --execute → 26 条已回滚
--ui-smoke-test     → 397 项检查 0 失败，132 个控件
--ui-shot           → 10 张（含 scanning / results / repaired），
                      首张结果屏内容区墨量 9.35%（与宿主 9.9% 同量级）
```

**一条如实记的坑**：客机里连续第二次、第三次 `--ui-shot` 截出来是空白（内容区墨量 0.26%），
而同一台机器上的 `--ui-smoke-test` 397 项全过、窗口照常创建。宿主上连跑多次都正常。
判为 Session 0 里反复做离屏 `WM_PRINT` 的捕获问题，不是产品渲染问题 —— 但没有定位到根因，
所以只写在这里，不写成「已解决」。要复核就重启 VM 后再截第一张。

#### 一个必须提醒的限制

以 SYSTEM 身份跑 `--repair --execute` 时，`HKCU` 那批优化项写的是 **SYSTEM 的 hive**，
不是登录用户的。SC 的一键修复只从界面走（登录用户会话），所以它的 HKCU 是对的。
我们的界面路径同样如此；**命令行请勿用 SYSTEM 跑**，要提权就用管理员账户在当前会话里跑。

### 11.22 启动项_文件（Osstartrun_Path）：把 SC 的落点扫全，并分开数已禁用的

以前这一栏只有「收集」没有「体检」：`startupItems` 里能查到条目，可报告里根本没有
`启动项_文件` 这一行 —— 于是它在界面上不出现，等于 SC 的三栏只做了两栏。

#### 落点从哪来

全部取自 SC 自己的字符串（`Scpt_unpacked.exe` 的 `.text`，UTF-16 内联常量）：

| SC 的字符串 | 含义 |
|---|---|
| `Software\Microsoft\Windows\CurrentVersion\Run` | 自启动（两个 hive 都用这一条） |
| `Software\Microsoft\Windows\CurrentVersion\RunOnce` | 一次性自启动 |
| `Software\Microsoft\Windows\CurrentVersion\Policies\Explorer\Run` / `RunOnce` | 组策略那条自启动路径 |
| `Software\...\Explorer\Shell Folders` + 值名 `Startup` | 当前用户的启动文件夹 |
| `Common Startup`（同一个 Shell Folders 键，HKLM 侧） | **所有用户**的启动文件夹 |

反汇编里能直接看到这两次取值：`RegOpenKeyEx(HKLM, '...\Explorer\Shell Folders')` 之后
取 `'Common Startup'`，再枚举该目录的文件。旧实现只读了 HKCU 那个目录，并把
`%ProgramData%\...\StartUp` 硬拼进来 —— 路径一旦被用户改过就跟不上，而 SC 读的是
注册表里登记的位置。

#### 现在扫的是什么

八个注册表落点（四个键 × 两个 hive × 两个 WOW64 视图，HKCU 无重定向只读一次）
加两个启动文件夹：

```
HKLM\Run                       HKCU\Run
HKLM\RunOnce                    HKCU\RunOnce
HKLM\Policies\Explorer\Run    HKCU\Policies\Explorer\Run
HKLM\Policies\Explorer\RunOnce HKCU\Policies\Explorer\RunOnce
HKLM\Wow6432Node\*（同四个键，32 位视图）
StartupFolder:user   ← HKCU Shell Folders 的 'Startup'
StartupFolder:common ← HKLM Shell Folders 的 'Common Startup'
```

结论写成一行，含分项与禁用数：

```
启动项_文件：17 项（注册表 17 项、启动文件夹 0 个，其中 6 项已禁用）
依据: HKLM\Run、HKLM\RunOnce、…、StartupFolder:user、StartupFolder:common
```

#### 两处刻意的判断

1. **已禁用单独数**。任务管理器「禁用」只是把条目写进
   `Explorer\StartupApproved\Run|Run32|StartupFolder|StartupFolder32`（REG_BINARY，
   首字节 `0x03` = 禁用，`0x02`/`0x06` = 启用），条目本身还留在 Run 键里。
   把它们算进「开机要跑的东西」会让人以为开机背着几十个程序，所以拆开写。
   认不出的取值按**启用**算 —— 把真在跑的东西报成已禁用更糟。
2. **路径定不下来不是故障**。以 SYSTEM 身份跑（部署时的计划任务就是这样）时，
   SYSTEM 的 hive 里没有 `Explorer\Shell Folders`，此时退到
   `%USERPROFILE%\AppData\Roaming\...\Startup`；那个目录通常也不存在。
   这两种情况记成 **note**（写进「依据」），不把整项判成「无法判定」——
   实测踩过：客机上用 SYSTEM 计划任务跑，本来读到 1 个所有用户启动项，
   却因为「用户启动文件夹路径取不到」被整项判成无法判定。

   只有**权限**问题（键打不开、目录有但枚举被拒）才置 `evaluated=false`，
   结论写「无法判定」并带上 GetLastError。

#### 实机

宿主（Win11，非提权）：

```
启动项_文件：17 项（注册表 17 项、启动文件夹 0 个，其中 6 项已禁用）
```

Win10 客机（SYSTEM 计划任务，先在两个启动文件夹各放一个 `OSPT-*.lnk`）：

```
启动项_文件：3 项（注册表 2 项、启动文件夹 1 个）
依据: …、StartupFolder:common；注：StartupFolder:user 目录不存在（没有启动项）
```

冒烟测试新增三条**读控件文本**的断言（不是读模型）：结果表里必须出现
`启动项_文件` / `启动项_服务名` / `启动项_计划任务` 三行。只查模型不够 ——
模型有、控件里丢了的情况在本仓库真实发生过。

### 11.23 系统优化项补到 33 条：六条「命名记录」的值是从写入函数里读出来的

上一版把优化表写成「27 条普通记录 + 6 条只有文案没有记录」。后半句是错的，
原因也简单：只认 `reg|2|...` / `reg|3|...` 这种第二段是寄存器号的记录，
而 SC 的表里还有 **六条第二段是名字**的记录。

#### 记录表长什么样

整串记录是带长度前缀的 UTF-16 串，`reg|` / `cmd|` 开头：

```
reg|3|integer|SYSTEM\ControlSet001\Control\Session Manager|AutoChkTimeOut|5
reg|2|string|Control Panel\Desktop|AutoEndTasks|1
reg|2|binary|Software\...\Explorer|Link|00000000
cmd|powercfg /hibernate off

reg|aero        reg|DoReport     reg|Netfast
reg|PMTU        reg|Netcmd       reg|sdmsg
```

**为什么以前扫 xref 扫不到**：这个主程序是易语言编译的，字符串常量的引用不是
`lea rcx,[rip+disp]`，而是 **`mov edx, 0x92xxxx`（32 位立即数）** —— 镜像基址
0x400000，地址装得进 32 位。按 `lea` 扫一律扫空，看起来就像「代码里没有引用」。
改成扫 `B8+r + imm32` 之后，95 个字符串引用全部现形（§11.23 的地址表就是这么来的）。

表在镜像里有两份副本，内容不完全一样：

| 副本 | 位置（文件偏移） | 记录数 | 独有 |
|---|---|---|---|
| A（主用） | `0x523788`–`0x526584` | 33 | 大部分 |
| B | `0x52e550`–`0x52ffd8` | 17 | `reg\|Boot`（`optimize_Boot`）、`reg\|NoSimpleNetIDList`（`optimize_RefreshFile`） |

两份合起来 35 条，其中普通记录 25 条、命名记录 6 条、命令记录 2 条 —— 与
`core/tweaks` 里的 33 条（A 的 33 条 + B 独有的 2 条）对应。B 副本里的 `Boot`
与 `NoSimpleNetIDList` 如果漏掉，体检就会少报两项。

#### 六条命名记录：值在写入函数里

写入函数在 `0x93f0a0`–`0x93f5f0`（B 副本的孪生在 `0x948d40` 起），结构是
「读记录的第二个字段 → 比较名字 → 一连串固定写值」。每个写值调用长这样：

```
push 2                  ; 值（整数）
push 0
push 0f003f             ; samDesired
mov  ecx, <值名>        ; 0x93fd3c = "VisualFXSetting"
mov  edx, <键路径>      ; 0x93fd68 = "Software\...\Explorer\VisualEffects"
mov  eax, 80000001      ; hive：80000001=HKCU, 80000002=HKLM
call 0x7df3a8           ; RegCreateKeyEx + RegSetValueEx 的包装
```

对应的分支（地址 → 名字）：

| 地址 | 记录名 | 写什么 |
|---|---|---|
| `0x93f173` | `aero` | 见下表 |
| `0x93f26b` | `DoReport` | `DoReport=0`、`ShowUI=0`（HKLM） |
| `0x93f2ce` | `Netfast` | `SackOpts=1`、`TcpMaxDupAcks=2`（HKLM） |
| `0x93f331` | `PMTU` | `EnablePMTUDiscovery=1`、`EnablePMTUBHDetect=1`（HKLM） |
| `0x93f394` | `Netcmd` | `MaxThreads=0x1e(30)`、`MaxCollectionCount=0x20(32)`、`MaxCmds=0x1e(30)`（HKLM） |
| `0x93f414` | `sdmsg` | `ShutdownReasonUI=0`、`ShutdownReasonOn=0`（HKLM） |

`aero` 的七个值（`0x93f183`–`0x93f24e`，全部 HKCU）：

| 键 | 值名 | 值 |
|---|---|---|
| `...\Explorer\Advanced` | `ListviewAlphaSelect` | 0 |
| `...\Explorer\Advanced` | `TaskbarAnimations` | 0 |
| `...\Explorer\VisualEffects\CursorShadow` | `DefaultApplied` | 0 |
| `...\Explorer\VisualEffects\DropShadow` | `DefaultApplied` | 0 |
| `...\Explorer\VisualEffects\MenuAnimation` | `DefaultApplied` | 0 |
| `...\Explorer\VisualEffects\TaskbarAnimations` | `DefaultApplied` | 0 |
| `...\Explorer\VisualEffects` | `VisualFXSetting` | 2 |

旁证是同一套值得**体检**函数：`0x91fc30`–`0x9200xx` 先读 `ListviewAlphaSelect`、
再逐个读四个子键的 `DefaultApplied`、最后 `cmp eax, 2` 判 `VisualFXSetting` ——
六项全为 0、总开关为 2 才算「已优化」。这与写入函数一侧完全对上，不是从文案猜的。

#### 语言键与记录的配对：按代码顺序，不按语义

每个检查块的结构是「引用 `reg|XXX` → 引用 `optimize_YYY` → 写结论」，所以
按地址顺序配对就是权威映射。由此发现 SC 自己的文案与记录语义**常常错位**：

| 记录 | SC 配的语言键 | 文案说的是 |
|---|---|---|
| `reg\|NoLowDiskSpaceChecks` | `optimize_diskrw` | 优化磁盘性能 |
| `reg\|DesktopProcess` | `optimize_Process` | 优化程序进程 |
| `reg\|AutoRestartShell` | `optimize_AutoRefresh` | 异常后自动刷新 |
| `reg\|WaitToKillAppTimeout` | `optimize_Toolwkilltime` | 优化程序反应时间 |
| `reg\|NoSimpleNetIDList` | `optimize_RefreshFile` | 文件列表刷新策略 |
| `reg\|disablecad` | `optimize_Cmsgsd` | 禁止非法关机的关机原因提示 |

照抄配对（`scLabel`）便于和 SC 界面对照；标题仍写这条记录**实际做了什么**，
不然用户会看到「优化磁盘性能」却只是关了空间不足提示。

#### 两处必须修正的地方

1. **`disablecad` 是 HKLM，不是 HKCU。** 记录是 `reg|3|integer|Software\...\Policies\system|disablecad|1`，
   体检函数 `0x920070` 用的也是 `mov eax, 0x80000002`（HKLM）。上一版按直觉写成
   HKCU，体检与修复会一起错 —— 两边同时错就永远看不出问题。本轮改成 HKLM。
2. **六条命名记录必须展开成多值**，一条记录写 7 个值（aero）。`Tweak` 因此从
   「一个值」变成 `std::vector<ValueEntry>`；`--prepare` 展开成多条动作，
   id 带 `[i]` 后缀，否则回滚账本分不清是哪一条值。

`ControlSet001` → `CurrentControlSet` 的改写照旧（唯一刻意偏离数据的地方）。

#### 实机与验收

宿主（Win11，`--repair --execute` 真实写入后回滚）：

```
体检：33 条优化项
aero evidence = Advanced\ListviewAlphaSelect = 1；Advanced\TaskbarAnimations = 1；
                VisualEffects\CursorShadow\DefaultApplied = 1；…（七条全列出）
修复：写入 45 个注册表值 → 复查全部转为「已优化」→ --rollback 全部还原
```

```
单测   345 例 / 30,017 断言（新增 test_tweaks.cpp 9 例：
       33 条 / 45 值、id 与语言键唯一、aero 七值、Netcmd 30/32/30、
       Netfast 2 而非 3、disablecad 在 HKLM、无 ControlSet001、配对关系）
冒烟   400 项 0 失败
verify_tweaks 29 项（新增六条命名记录「值都落到了」的断言，evidence 逐条核对）
verify_prepare 211 项（新增 aero 展开 7 个动作、disableCad 落 HKLM）
x64 / x86 两架构 0 warning（/WX）
```

#### 一个操作教训

`clang-format -i` 不能喂 `CMakeLists.txt`：它会把 CMake 当 C++ 重排
（`add_executable(...#单元测试` 开头被当成宏，整段被打散）。本轮踩到了，
`git checkout` 回来重新加一行了事。格式检查只喂 `.cpp/.hpp`。

### 11.24 「同步 IE 主页」：所谓「Win10+ 拒绝写入的 ACL」并不存在，补上机器默认两个落点

上一版在这一栏写的是「Win10+ 的 IE Main 键带拒绝写入 ACL，写不进时降级为告警」。
这条结论是错的，而且代价不小：读者会以为这个功能在 Win10/11 上本来就不可能成，
于是「告警」被当成正常结果接受下来。

#### 三个 ACL 都是实测出来的，没有一处「拒绝写入」

| 位置 | 主体 | 权限 |
|---|---|---|
| Win10 22H2 `HKLM\SOFTWARE\Microsoft\Internet Explorer\Main` | Users | ReadKey |
| | Administrators / SYSTEM | **FullControl** |
| | CREATOR OWNER | FullControl |
| Win11 28000 同一键 | 同上 | 同上 |
| Win10 22H2 已登录用户的 `HKCU\...\Internet Explorer\Main` | 该用户 / SYSTEM / Administrators | **FullControl** |
| Win10 22H2 `Default\NTUSER.DAT` 里同一键 | Users | ReadKey |
| | Administrators / SYSTEM / CREATOR OWNER | **FullControl** |

对应的写入实测（Win10 22H2 客机，SYSTEM 与 High 完整性会话各一次）：

```
reg add "HKLM\SOFTWARE\Microsoft\Internet Explorer\Main" /v "Start Page" ... /f   → 操作成功完成
reg add "HKLM\...\Main" /v "Default_Page_URL" ... /f                             → 操作成功完成
reg load HKU\OSPDEF C:\Users\Default\NTUSER.DAT
reg add "HKU\OSPDEF\Software\Microsoft\Internet Explorer\Main" /v "Start Page"    → 操作成功完成
```

读回来也对得上：HKLM 两个值都变成写入的网址，离线 hive 卸载后重新挂载仍读得到。
**所以上一版说的「写不进」既不是 ACL，也不是这条路径的常态。**

#### 真正会失败的是另一件事：主页的来源

`--prepare` 在封装/部署脚本里通常以 SYSTEM 起（这是产品自己的建议用法），
此时 `HKCU` 是 **SYSTEM 的** hive —— 那个 hive 里根本没有 `Internet Explorer\Main`。
旧代码只看 HKCU，于是「读不到当前用户的 IE 主页，跳过」，整项消失。
这不是 ACL 问题，是「谁的主页」这个问题没想清楚。

现在按优先级取三个来源，并把来源写进动作说明里：

| 顺序 | 来源 | 说明 |
|---|---|---|
| 1 | `optimization.ieHomePage` | 配置里显式给的最优先 |
| 2 | 当前进程的 HKCU | 交互式跑（封装前的那个用户）走这条 |
| 3 | HKLM 的 `Start Page` | SYSTEM 跑时的兜底；实测 Win10/11 出厂值都是 `http://go.microsoft.com/fwlink/p/?LinkId=255141` |

三处都空才跳过，并且告警文案改成如实说明「三处都读不到」。

#### 落点从 1 个变成 3 个

| 落点 | 为什么 |
|---|---|
| `Default\NTUSER.DAT` 的 `Main\Start Page` | 新用户建配置时直接继承，连「第一次运行 IE」都不用等 |
| `HKLM\...\Main\Start Page` | IE 首次运行时把它复制进用户 HKCU；也正是微软 unattend 的 `Microsoft-Windows-IE-InternetExplorer\Home_Page` 写的地方 |
| `HKLM\...\Main\Default_Page_URL` | IE 的「还原默认」读这个值；漏了会出现「主页是新的、点还原又变回 MSN」 |

机器默认那两个动作在 `--prepare --execute` 里就直接落地（不需要等部署），
所以即使离线 hive 被占用、写不进去，主页也照样同步得到 ——
`tolerateFailure` 现在只为「hive 文件被别的进程占着」留余地，不再是因为假设的 ACL。

注意这里只搬**已经存在的**主页（用户自己设的那个），从不注入厂商网址 ——
§7 禁止的是劫持主页，不是继承主页。

#### 验收

客机（Win10 22H2，`--prepare --execute`，`C:\osp\iew2`）：

```
RegSetValueEx  HKLM\SOFTWARE\Microsoft\Internet Explorer\Main  "Start Page" (sz) = http://osp.example/home
RegSetValueEx  HKLM\SOFTWARE\Microsoft\Internet Explorer\Main  "Default_Page_URL" (sz) = http://osp.example/home
HiveSet  C:\osp\iew2\ntuser.dat  [Software\Microsoft\Internet Explorer\Main] "Start Page" = http://osp.example/home
RESULT: OK（4 个动作已执行）
→ HKLM 读回两值都对；离线 hive 卸载/重挂后 Start Page 仍在
```

SYSTEM 身份、HKCU 里没有 IE 键时（把 HKLM 设成 `http://machine-marker.test/` 做记号）：

```
RegSetValueEx  ... "Start Page" (sz) = http://machine-marker.test/
说明：来源：机器默认的 HKLM；起始页 = http://machine-marker.test/
```

验收脚本 `tests/tools/verify_hive.ps1` 也跟着改了判定标准：
以前是「写入成功**或**降级为告警」，现在是「默认用户 hive 真的写了、两个机器默认值都写了、
HKLM 读回来就是配置的网址、跑完把本机 HKLM 原样还原」。客机上 11 项全 PASS。

#### 两个操作坑（本轮踩到）

- **`runProgramInGuest` 的长参数会被打散**：`schtasks /create ... /tr "powershell ... -File ..."` 直接
  传给 vmrun 会报 `文件名或扩展名太长` / `无效参数`。把整串写进一个 `.bat`（CRLF！）再从客人机里跑。
- **PowerShell 5.1 读无 BOM 的 UTF-8 会把中文读成 ANSI**，脚本里一有中文就可能报
  `表达式或语句中包含意外的标记`。仓库里的 `.ps1` 必须存成 **UTF-8 with BOM**；
  用 Python 改写这类文件时用 `encoding='utf-8-sig'`，并且 `newline=''` + 手工换行会写出 `\r\r\n`，
  要先按通用换行读进来再以 `newline='\r\n'` 写。

### 11.25 收藏夹：Public\Favorites 写了也没用；真正的缺口是「只改路径，没搬数据」

问题：能不能把收藏夹写进 Public（所有用户）？

答：能写，但一条都不会显示 —— 而且 Win10 上这个文件夹**默认根本不存在**。
所以这一项按「每个用户自己的收藏夹」来做，不做 Public 落点。

#### 三条实测（Win10 22H2 客机，SYSTEM 身份）

| 检查 | 结果 |
|---|---|
| `dir C:\Users\Public` | 只有 `Documents` / `Downloads` / `Music` / `Pictures` / `Videos`，**没有 Favorites** |
| `reg query HKLM\...\Explorer\Shell Folders /v CommonFavorites` | 找不到该值 |
| `reg query HKLM\...\Explorer\User Shell Folders /v CommonFavorites` | 找不到该值（同键里 `Common Desktop` = `%PUBLIC%\Desktop` 是有的） |
| `SHGetFolderPathW(CSIDL_COMMON_FAVORITES)` | 返回 `0x80070002`（ERROR_FILE_NOT_FOUND），路径为空 |
| `icacls C:\Users\Public\Favorites` / 往里写 `.url` | 路径不存在，写不进去（要先自建目录） |

微软自己的说明（The Old New Thing，2009-03-10「Why don't the favorites I copy into the
common Favorites directory show up in the Favorites menu of all users?」）讲得很直白：
公共收藏夹是「从来没接上、连残迹都没清干净」的遗留物 —— 桌面和开始菜单是逐个特例接的，
收藏夹没接。所以它不是权限问题，是**功能不存在**。

结论：`C:\Users\Public\Favorites` 这条落点直接排除。配上不报错、但用户看不到任何东西，
比「报错」更坑，所以代码里改成**明确告警**（`looksLikeSharedFavorites()`），
允许你配（有人可能只是想集中放文件），但不许它悄悄过去。

#### 那 SC 是怎么「同步」的

反汇编 `Scpt_unpacked.exe` 的 `SaveieFavorites` 分支（`0x89ccf4`–`0x89ce47`，孪生副本 `0x8a2484`）：

```
0x89cd97  mov ecx, 0x89fd80 "Favorites"
0x89cd9c  mov edx, 0x89fda0 "Software\...\Explorer\Shell Folders"
0x89cda1  mov eax, 0x80000001        ; HKCU
0x89cda6  call 0x7ded14              ; 读「收藏夹路径」

0x89cdca  push "mstauxo.dll"
0x89cdc5  push "\System32\"
0x89cdbf  push <系统目录>
0x89cdda  call 0x40b3a8              ; 拼成 C:\Windows\System32\mstauxo.dll
0x89cde5  mov ecx, 0x89fe54 "noime562628018s"   ; 口令
0x89cdea  mov edx, [收藏夹路径]                  ; 目的地
0x89cded  call 0x88dc40
0x89ce2a  call 0x427020
0x89ce3d  失败则记 "[Sysprep.AddDeployfiles] SynchroFavorites Fail!"
```

两点值得注意：

1. 它读的只是收藏夹**路径**，没有任何「枚举封装前收藏夹目录 / 复制文件树」的代码 ——
   也就是说它并不搬运用户自己的收藏。
2. 它拿 `System32\mstauxo.dll` 配口令 `noime562628018s` 往那个路径里写东西
   （`noime` 是作者标识，跟 `ScSRS` 那个 7z 口令同一风格）。

合起来就是「往用户收藏夹里注入自带的一包内容」—— 按宪章 §7「捆绑收藏夹」不做。
（包里具体是什么没解，标为推定；但「读的只是路径、没有源目录遍历」这一点是代码事实。）

#### 我们自己的缺口：以前只改路径，没搬数据

`optimization.moveFavorites` 以前只往默认用户的 `User Shell Folders\Favorites` 写一个新路径。
新用户进桌面看到的是**空目录** —— 收藏夹位置变了，收藏夹内容没跟过去。
这一栏叫「同步封装前 IE 收藏夹数据」，数据才是主体。

现在补上一条动作 `optimization.moveFavorites.data`（`CopyTree`，同名文件不覆盖）：

- 源：`optimization.favoritesSource`（新配置项）；空则取当前用户的
  `<USERPROFILE>\Favorites`
- 目标：`optimization.favoritesTarget`（或智能选盘算出来的那个目录）
- 源和目标同一个目录时不生成动作；源目录不存在时**只改路径并告警**，
  不假装同步过

为什么需要 `favoritesSource`：`--prepare` 常以 SYSTEM 跑，那时
`%USERPROFILE%` 是 `systemprofile`，没有 `Favorites` —— 和 §11.24 里 IE 主页那个坑同源。
显式给来源还能把别的机器的收藏夹带进来。

#### 客机实测（Win10 22H2，SYSTEM）

```
源   C:\osp\fav\src  →  A.url、Sub\B.url
执行 [系统优化] optimization.moveFavorites      HiveSet  ...\User Shell Folders "Favorites" = C:\osp\fav\dst
     [系统优化] optimization.moveFavorites.data 复制目录（2 个文件）
RESULT: OK（3 个动作已执行）
实测 C:\osp\fav\dst：A.url、Sub\B.url 都在（True/True）
离线 hive 卸载后重挂读回：Favorites = C:\osp\fav\dst (REG_EXPAND_SZ)
重跑第二次：warning「目标已存在，跳过」两条，RESULT: OK（幂等，不覆盖）

目标改成 C:\Users\Public\Favorites 的 dry-run：
[警告] 收藏夹目标是公共/所有用户位置：Win10 起这个文件夹默认不存在，
       IE 也只读每个用户自己的收藏夹，写进去不会显示在 IE 里
```

```
单测   349 例 / 30,046 断言（新增 3 例：数据动作生成、源缺失时只改路径并告警、
       公共位置告警）
```

### 11.26 虚拟内存大小：倍数额是浮点、PagingFiles 是两条、放不下要拦住

这一栏（`Rb_PageFilevarValue` / `Rb_PageFileconstValue` + 四个数值框）之前标着 ⬜。
代码里其实已经有倍数/固定值两条路，但和 SC 比缺三件事，而且缺的每一件都会让人「以为设了」。

#### 三件事从哪看出来的

反汇编 `ScDeploy` 主程序（`unpack/FUNM.exe`，因为真正落盘的是部署端，不是 sysprep 主程序）：

```
0x68be19  mov ecx, "MovePageFile_Type"      ; 读配置
0x68be2e  mov edx, "2"                      ; 2 = 固定值 → 读 CMax / CLow
0x68bedd  mov edx, "1"                      ; 1 = 倍数  → 读 VMax / VLow
0x68bf6b  ...                               ; 都不是 → "PageFile_osauto"
0x68bf61  call 0x68656c                     ; 交给 DiyPageFiles(drive, low, high, isFixed)
```

`0x68656c` 里依次是：

```
0x6865ca  log "[DiyPageFiles] Begin"
0x6865dd  RegGetValue(HKLM, "...Memory Management", "PagingFiles")   ← 先读旧值
0x6866c0  log "[DiyPageFiles] Cmdline Error!"                        ← 三个参数有空的就退出
0x6867a0  call 0x684ddc                                              ← 算两个大小
0x68684a  "SystemDrive" + "\pagefile.sys 2 2"  → list.Add(...)       ← 系统盘存根
0x686868  list.Add(目标盘条目)
0x6868c6  RegSetValueEx(HKLM, "...Memory Management", "PagingFiles", <列表>)  ← 写回
```

`0x684ddc`（算大小）的关键指令：

```
0x684faf  StrToFloat(high)            ; ← 浮点！不是 StrToInt
0x684fbd  × 物理内存MB                 ; 0x6849d4 = GlobalMemoryStatus 总内存 /1024/1024
0x684fe0  Round(...)                   ; 取整（Delphi Round = 四舍六入五成双）
0x684f48  剩余空间 < 100 MB  → "The partition capacity is too small"
0x684f86  物理内存  < 100 MB  → "Memory is too small | GOTO SmartPageFiles"
0x684fff  最大值 >= 剩余空间 → "Less than maximum | <剩余> | <最大值>"，回退智能选盘
```

所以三件事是：

1. **倍数额是浮点**（`StrToFloat`）。「物理内存的 1.5 倍」是 SC 支持的正常写法。
2. **PagingFiles 写两条**：系统盘留 `C:\pagefile.sys 2 2` 的存根，第二条才是目标盘。
   存根不是装饰：Windows 要求引导卷上有 pagefile，全搬走会让「系统属性→高级」报
   「没有分页文件」，崩溃转储也无处可写。
3. **放不下就不写**：算出来的最大值大于目标分区剩余空间时 SC 回退智能选盘。

#### 我们改了什么

| 项 | 之前 | 现在 |
|---|---|---|
| 倍数额类型 | `int`（1.5 被 `stoi` 截成 1，**静默**） | `double`，UI 用 `stod` 解析，回填去掉多余零（`2.0`→`2`、`1.50`→`1.5`） |
| 取整 | 整数乘法（没有取整问题） | `std::nearbyint` —— 默认舍入模式 `FE_TONEAREST` 就是四舍六入五成双，与 Delphi `Round` 同语义 |
| PagingFiles | 一条 | 两条（系统盘 2 MB 存根 + 目标盘）；**目标盘就是系统盘时只写一条**（同一个文件写两条是无效配置） |
| 空间检查 | 没有 | 最大值 > 目标剩余 → 告警并跳过 |
| 空间不够时 | —— | **不自动换盘**（SC 会静默回退智能选盘）。用户明确指定的盘被悄悄换掉比报错更糟，所以如实告警，要换就改配置 |

`Options::pageFileFreeMb` 是为这条检查加的可注入值（-1 = 现场查 `GetDiskFreeSpaceExW`），
和 `physicalMemoryMb`、`pagefileCandidates` 一样：断言不能依赖跑测试那台机器剩多少空间。

#### 客机实测（Win10 22H2，3,071 MB 物理内存，只有 C: 是固定盘）

```
倍数 1.5 / 3   → PagingFiles = C:\pagefile.sys 4606 9213
                 3071 × 1.5 = 4606.5 → 4606（五成双，偶数侧）；3071 × 3 = 9213
固定值 2048 / 4096 → PagingFiles = C:\pagefile.sys 2048 4096
固定值 10240 / 30720 → 不写，PagingFiles 保持上一条，输出：
  [警告] 虚拟内存放不下：C:\ 剩余 16041 MB，而最大值要 30720 MB。已跳过（不自动换盘）
还原 → PagingFiles = ?:\pagefile.sys（系统管理，原样）
```

同一台机器上「目标盘 = 系统盘」走的是单条分支，所以这里没有 2 MB 存根 ——
双条分支由单测覆盖（`C:\pagefile.sys 2 2` + `D:\pagefile.sys 4096 8192`）。

```
单测   353 例 / 30,062 断言（新增：小数倍数 1.5/2.5、0.5 下限、五成双取整两例、
       同盘不加存根、放不下跳过、放得下写两条）
冒烟   400 项 0 失败 —— TMFFUN 页签冒烟里加了一条：往倍数框打 "1.5" 保存，
       配置里必须是 1.5（用 toInt 会存成 1，这种「看着存了、其实少一半」最难查）
verify_prepare 216 项（PagingFiles 断言改成两条）
```

### 11.27 四套模块各自的配色与文字：一套配置，四条独立样式

这一栏（`Gb_DM1_Fontset` / `Gb_DM1_Probarset` / `Text1~4_DM1_*` / `Pbtype_*` / `Pictype*`）
以前整页标着「本轮不做」。理由是「我们的部署端是命令行 + 结构化进度通道，没有那个外壳」——
那句话在阶段 42 把四个呈现模块真拆开之后就过期了：现在部署页是真的画窗口。

#### 控件树（DFM 逐字，坐标来自 docs/sc_layout/TMFFUN.json）

**模块1设置（MlSkinTabSheet1）**——四格进度模块的颜色与四段文字：

| 组 | 控件 | 说明 |
|---|---|---|
| `Gb_DM1_Fontset` 7,3 725×62 | `Lab_DM1_FontColor` / `Ed_DM1_FontColor` / `Btn_DM1_FontColorSet`（取色(&C)） | 文字常态色 |
| | `Lab_DM1_FontHotColor` / `Ed_*` / `Btn_DM1_FontHotColorSet`（取色(&D)） | 文字高亮色 |
| `Gb_DM1_Probarset` 7,71 725×74 | `Lab_DM1_ProBarColor` / `Ed_*` / `Btn_DM1_ProBarColor` | 进度条底部色 |
| | `Lab_DM1_ProBarHotColor` / `Ed_*` / `Btn_*` | 进度条高亮色 |
| | `ProBar_Demo` 3,45 719×12 | 预览条 |
| `Gb_DM1_Textset` 7,151 725×146 | `Text1~4_DM1_Tilte` + `Text1~4Ed_DM1_Tilte` | 部署前/部署中/注册组件/部署后 的标题 |
| | `Text1~4_DM1_Text` + `Text1~4Ed_DM1_Text` | 四段的正文 |
| 页脚 | `Btn_DM1_Save` 640,303 / `Cb_DM1_Timer` 10,311 | 保存 / 开启安装计时 |

**模块2设置（MlSkinTabSheet2）**——进度条样式（`Gb_DM3_Pbset` 7,11 725×78）：

```
Lab_Pbtype "进度条样式 :"   Cb_Pbtypes (85,3 108×26)
Lab_PbtypeDiybg "背景图:"   Ed_PbtypeDiybg + Btn_PbtypeDiybg (浏览(&B))
Lab_PbtypeDiypro "进度图:"  Ed_PbtypeDiypro + Btn_PbtypeDiypro (浏览(&K))
Pb_Demo 3,37 719×17
```

三项文案取自语言文件：`Pbtype_Default=直角彩色`、`Pbtype_FilletColor=圆角彩色`、
`Pbtype_Diy=自定义样式`。

**Pictype**（`Pictype1_*` / `Pictype2_*`）是两组配色，各五项，同样逐字来自语言文件：

```
Pictype1_Default=四格图片[灰]  Pictype1_blue=四格图片[蓝]  Pictype1_Red=四格图片[红]
Pictype1_green=四格图片[绿]    Pictype1_Orange=四格图片[橙]
Pictype2_blue=流星进度[蓝]     Pictype2_Orange=流星进度[橙]  Pictype2_green=流星进度[绿]
Pictype2_Red=流星进度[红]      Pictype2_purple=流星进度[紫]
```

DFM 里**没有**叫 Pictype 的控件：这两组只在语言文件里出现，说明 SC 是运行时把它们填进
某个下拉的（`Cb_DM4type` 在「图片部署」页，`Cb_Pbtypes` 在模块2页）。

#### 我们怎么做

| 层 | 做法 |
|---|---|
| 配置 | `deploy.moduleStyles[模块id] = {fontColor, fontHotColor, barColor, barHotColor, picType, stageTitles[4], stageTexts[4]}`；`deploy.progressBarStyle` = straight / fillet / diy；`deploy.progressBarBgImage` / `progressBarFillImage` |
| 计划 | 写进 `runplan.json` 的 `presentation.moduleStyles`（数组），部署端按 `module` 取自己那条 |
| 画面 | `Scene` 带 `hasFontHotColor/hasBarColor/hasBarHotColor/barStyle/barBackground/barFill`；`resolveColors()` 把用户配的叠到模块默认色上 |
| 界面 | 模块1页 38 个控件、模块2页 12 个控件，全部按 DFM 坐标；取色按钮弹 `ChooseColorW` 回填 `#RRGGBB`；浏览按钮选图 |

三处「刻意不照抄」：

1. **Pictype 换成主色**。SC 是换位图（四格图片/流星进度各 5 套位图），我们没有那批素材，
   也绝不从 SC 里抠图（宪章 §5）。所以选 Pictype 得到的是**同一组的主色**：
   选「蓝」得到蓝色进度条，选「橙」得到橙色。文案与 id 一字不改，视觉等价但实现是矢量。
2. **彩虹仍是默认**。多彩进度条模块默认按色相环走彩虹（那是它的招牌外观）；
   只有用户**填了**高亮色才改成「底槽色 → 高亮色」的渐变。没填就不该动它。
3. **色块预览框（`Pan_DM1_*`）不建**。SC 用 `TMlSkinPanel` 直接填纯色当色块；
   我们的编辑框里就是 `#RRGGBB`，取色后立刻可见，色块只是装饰。
   `ProBar_Demo` / `Pb_Demo` 同理不建 —— `--preview-presentation` 能看真效果。

`Cb_DM2systime`（显示系统当前时间）也暂不建：部署页目前只画已用时间，
系统时间那一格还没画，绑定上去就是「存了不生效」。

#### 验收（`tools/verify_module_styles.py`，已进 CI）

用 `--preview-presentation --screenshot` 出 BMP，再**比像素**——
只断言「配置里有字段」等于没验：

```
== 同一模块换进度条颜色，画面必须变
  PASS  默认配色退出码 0 / 指定红色退出码 0
  PASS  换 barHotColor 后像素不同
== 进度条圆角样式与直角样式必须不同
  PASS  圆角样式像素不同
== 模块自己的四段文案要被用上
  PASS  模块四段文案真的画上去了
== 非法颜色要被拒绝，而不是静默忽略
  PASS  非法颜色不崩溃 / 有 RESULT 行
RESULT: ALL PASSED（10 项检查）
```

第一版这个脚本是红的：`barHotColor` 改了像素却一模一样 —— 因为多彩模块的填充色写死走
`hueAt()` 彩虹环，根本没读 `colors.fill`。这条断言就是为抓这个而写的。

```
单测   356 例 / 30,086 断言（新增：resolveColors 覆盖/不覆盖两条路径、Pictype 两组各五色且不撞色、
       三种进度条样式画出的像素不同）
冒烟   400 项（模块1页 38 个控件、模块2页 12 个控件按 DFM 建出来）
x64 + x86 两架构 0 warning（/WX）
```

### 11.28 模块附加开关：三个时间各自独立，快捷键三格是「裸 F 键 + ShellExecute」

清单里这一行是「模块附加开关（安装计时 / 已用时间 / 系统时间 / 快捷键启动）」，
控件是 `Cb_DM1_Timer` / `Cb_DM2usetime` / `Cb_DM2systime` / `Cb_Openhotkey`。
上一轮把它标 ⬜ 的理由是「部署页还没画时钟」——那个理由在模块拆开之后就过期了。

#### 控件树（DFM 逐字）

| 页 | 控件 | 坐标 | 说明 |
|---|---|---|---|
| 模块1设置 | `Cb_DM1_Timer` | 10,311 163×17 | 开启安装计时 |
| 模块2设置 / `Gb_DM3_Basic` | `Cb_Openhotkey` | 3,43 163×17 | 开启快捷键启动程序功能 |
| 同上 | `Gb_Hotkeyinfo` | 3,60 726×117 | 三格：文字说明 / 快捷键 / 程序 |
| 同上 | `Cb_DM2usetime` | 211,43 | 开启安装已用时间 |
| 同上 | `Cb_DM2systime` | 363,43 | 显示系统当前时间 |

`Gb_Hotkeyinfo` 里每格三个控件：`Ed_HotkeyNtip`（72,3/37/71，198×26）、
`Cb_HotkeyNkey`（325,3/37/71，52×26）、`Ed_HotkeyNTool` + `Btn_HotkeyNTool`（浏览）。

`Cb_HotkeyNkey` 的 `Items.Strings` 就是 **F1..F12 十二项**，`Style=csDropDownList`——
**没有 Ctrl/Alt/Shift 修饰键**。

#### 三个开关落在部署组件上是谁的键

| 开关 | 部署组件 | ini 键 |
|---|---|---|
| 安装计时 | `ScProcessBar`（`FUNP.exe`，模块1） | `InstallTimer` |
| 已用时间 | `Scpicm`（`PUBCF.exe`，模块2） | `OpenUseTime` |
| 系统时间 | 同上 | `OpenSysTime` |
| 快捷键 | 同上 | `Openhotkey` + `Hotkey1..3tip/key/Tool` |

`FUNP.exe` 的键表在 `0x35a5xx`（`FontColor`/`FontHotColor`/`Procedure1..4Tilte/Text`/
`ProBarBackgroundColor`/`ProBarPositionColor`/**`InstallTimer`**/`Lab_line1..4`），
`PUBCF.exe` 的在 `0x33a6xx`（`OpenUseTime`/`OpenSysTime`/`Openhotkey`/`Hotkey1..3tip`…）。

#### 时间栏怎么算（两处 `Timer_Timing` 的实测）

两个组件都有 `Lab_Time_Text`（设计期 Caption 就是 `00:00`）和一个 `TTimer`
（`FUNP` 的 `Timer_TimingTimer` 在 `0x75ca84`，`PUBCF` 的在 `0x73b7f8`）。
两边是同一套写法：

```
inc 秒计数;  if 秒计数 > 0x3B(59) then begin inc 分计数; 秒计数 := 0 end
秒字符串 := IntToStr(秒);  if Length = 1 then 前补 '0'
```

`PUBCF` 那份多两个开关判断（`[0x783420]` = OpenUseTime、`[0x783421]` = OpenSysTime）：

- 只有 `OpenUseTime` → 拼 `分:秒` + `已用时间`（本地化表里 CN 是 `已用时间:`、
  TCN `已用時間:`、EN `UseTime:`）
- 只有 `OpenSysTime` → `系统时间` + `TimeToStr(Now)`
- 两个都开 → 一次 `Format` 把 `分:秒`、两个前缀与时钟全拼进同一行
- `FUNP` 那份**没有开关判断**：计时一直在跑，是否显示由标签的 `Visible` 决定

`Lab_HotKeyinfo` 的设计期 Caption 是 `F1:任务管理器 F2:设备管理器 F3:命令提示符`，
刷新它的是另一个 100ms 的 `TTimer`（`Time_HotKey`）。

#### 我们怎么落地

| 层 | 内容 |
|---|---|
| 配置 | `deploy.showInstallTimer` / `showElapsed` / `showSystemTime` / `enableHotkeys` + `hotkeys[3]{tip,key,tool}` |
| 链路 | config → `runplan.json` 的 `presentation.*` → deploy `Plan` → `Presentation` → `Scene.timeLine` / `Scene.hotkeyHint` |
| 文本 | `composeTimeLine()` 一处拼，四个模块只负责画（各拼一遍迟早拼出四种样子） |
| 快捷键 | `RegisterHotKey(hwnd, 0x0F21+i, 0, VK_F1..F12)`；`WM_HOTKEY` → `ShellExecuteW` |

三处刻意不照抄：

1. **计时与已用时间不重复印同一个数字**。SC 把它俩分在模块1和模块2 两页，各画各的；
   我们只有一页，两个都勾时只留带标签的那条（`已用时间 01:05    系统时间 12:34:56`），
   而不是 `01:05    已用时间 01:05`。
2. **快捷键提示走 stats 行**。SC 是页顶一个独立 `Lab_HotKeyinfo` 标签；我们的四个模块
   版面各不相同，塞一个绝对定位标签会在窄模块里压到进度条上，所以并进底部状态行。
3. **注册失败要说话**。裸 F 键是全系统独占的，被浏览器之类占着时 `RegisterHotKey` 直接失败。
   SC 的做法是静默不生效；我们在状态行写一句「F1 未注册（已被其他程序占用）」，
   `--preview-presentation` 也会把每格的结论打出来。

#### 验收（`tools/verify_time_and_hotkeys.py`，已进 CI）

```
== 三个时间开关各自独立
  PASS  三个都关时时间栏为空 / 安装计时是裸 mm:ss / 已用时间带前缀 / 系统时间 hh:mm:ss
  PASS  开安装计时后像素不同 / 已用时间与安装计时的画面不同 / 开系统时间后像素不同
== 三个都开：同一个计数器不重复印两遍
  PASS  已用时间只出现一次且带系统时间
== 快捷键启动程序（Cb_Openhotkey + 三格）
  PASS  三格都给出了明确结论 / 至少一格注册成功 / 摘要里写清键与程序
  PASS  快捷键提示行真的画上去了
== 按下快捷键真的把程序拉起来（不是只注册个空壳）
  PASS  被拉起的程序真的跑起来了（标记文件出现）
== 键名不认时不注册，也不假装注册上
  PASS  非法键名报「未注册：键名不认」
== 关掉开关时三格一律不注册
  PASS  关掉后摘要就是「关」
RESULT: ALL PASSED（25 项检查）
```

「至少一格注册成功」而不是「三格全成功」：裸 F1/F3 在开发机上被别的程序占着，
这不是代码问题；真正不能接受的是**悄悄不生效**，所以断言改成「每格都有明确结论」。

```
单测   359 例 / 30,119 断言（新增：composeTimeLine 六种组合、composeHotkeyHint 四例、
       vkFromKeyName 边界、配置→runplan→deploy 三跳往返、dry-run 报告三行）
冒烟   400 项（模块2页 39 个控件按 DFM 建出来；勾选框能开关整组、三格各存各的）
x64 + x86 两架构 0 warning（/WX）
```

### 11.29 服务器授权模式：不是注册表动作，是 Sysprep.inf 的 [LicenseFilePrintData]

清单里这一行是「每设备或每用户 / 每服务器（同时连接数）」，控件 `Rb_EveryOne` /
`Rb_EverySer` / `Se_Serconut`，在**主窗体**「封装过程」页的 `Gb_Sysprep_Ser`（服务器类）
里，不是 TMFFUN。之前一直标 ⬜，理由是 `prepare.cpp` 里那句「unattend 生成器尚未写
Licensing 组件」—— 那个方向本身就是错的：**授权模式从来不在 unattend.xml 里**。

#### 控件（TSCMF 的 DFM 逐字）

| 控件 | 坐标（相对 Gb_Sysprep_Ser） | Caption |
|---|---|---|
| `Rb_EveryOne` | 3,12 118×17 | 每设备或每用户 |
| `Rb_EverySer` | 138,12 150×17 | 每服务器,同时连接数： |
| `Se_Serconut` | 294,3 83×26 | （SpinEdit，Value=10，Text=5） |

分组框 `Gb_Sysprep_Ser` 在 40,256 725×53；它上面依次是「封装方式 / 设备类 / 系统类 /
网络类」四个 53 高的分组框（20 / 79 / 138 / 197），间距 59 —— 也就是说这一组是
「封装过程」页的最后一行。

#### 真实落点：Sysprep.inf 的 [LicenseFilePrintData]

`Scpt_unpacked.exe` 的 Sysprep.inf 生成函数（`0x8ae148` 起，授权那段在 `0x8ae7ca`–
`0x8ae8dd`）是这么写的：

```
0x8ae7d8  mov eax, "2003"        ; Pos(OSName, 2003)
0x8ae7f4  mov eax, "Server"      ; Pos(OSName, Server)
0x8ae806  ...                    ; 命中任意一条才继续
          WriteLn("[LicenseFilePrintData]")
0x8ae825  IniReadString("Sysprep","EverySer", ...)
0x8ae863  cmp 读到的值, "1"
0x8ae868  jne → PerSeat 分支
0x8ae86a  WriteLn("AutoMode=PerServer")
0x8ae889  IniReadString("Sysprep","Serconut", ...)
0x8ae8a4  WriteLn("AutoUsers=" + 值)
0x8ae8c7  PerSeat: WriteLn("AutoMode=PerSeat")
```

三条结论：

1. **只有服务器系统才写这一节** —— 判据是 ProductName 里含 `2003` 或 `Server`（大小写不敏感）。
   XP / Win7 / Win10 上根本没有「每服务器授权」这回事，SC 也不写。
2. **`EverySer` 配置值等于 `"1"` 走每服务器**，其余一律每设备或每用户。
3. **同时连接数只进 `AutoUsers`**，每设备分支一个字都不写。

这也是为什么它属于 **NT5 分支**：`[LicenseFilePrintData]` 是 XP/2003 的 sysprep.inf 认的节，
NT6 的 sysprep 读的是 unattend.xml，里面没有对应组件。Server 2008 之后要改授权模式，
只能在装好系统后用 `liccpa.cpl` 改 —— 那不是封装能替用户做的事。

#### 我们怎么落地

| 层 | 内容 |
|---|---|
| 配置 | `sysprep.perServerLicensing` / `sysprep.maxConnections`（已有，之前只是被 defer 掉） |
| 判据 | `sysprep_files::isServerProductName(ProductName)`，照 SC 的两条 Pos |
| 落盘 | `buildSysprepInf(halLines, license)`：`AutoMode=PerServer` + `AutoUsers=N`，或 `AutoMode=PerSeat` |
| 日志 | 写了哪一条要打出来；不写时说明「目标不是服务器系统」——不许静默跳过 |
| 界面 | 选「每设备或每用户」时「同时连接数」置灰（SC 的 `Rb_EverySerClick` 就是 `Enabled := Checked`） |

两处刻意不照抄：

1. **两个单选都挂**。SC 只给 `Rb_EverySer` 挂了 `OnClick`，所以点「每设备」时
   `Se_Serconut` 还亮着（能填、填了不生效）。我们两个都挂，置灰跟着实际选择走。
2. **封装前不再列成「推迟项」**。`prepare.cpp` 现在给一句明确说明：服务器系统上
   「由工序 5 写进 Sysprep.inf」，客户端系统上「本机不是服务器系统，SC 也不写」。

#### 验收

```
单测  sysprep_files: 服务器授权模式写进 Sysprep.inf 的 [LicenseFilePrintData]
      （PerServer+AutoUsers=12 / PerSeat 无 AutoUsers / applicable=false 一节不写且别的节不丢）
      sysprep_files: 服务器判据照 SC 的两条 Pos（Server 2003/2008 R2/2019/Storage Server 命中；
      XP/7/10 空串不命中）
      sysprep_files: NT5 组件齐了就写 Sysprep.inf —— 真写文件再读回，含 AutoUsers=8 与日志
冒烟  选「每设备或每用户」时同时连接数置灰 / 选「每服务器」时可用 / 切回来又置灰
CLI   ospt --stage-check → 「服务器授权模式：不适用（本机不是服务器系统…）（ProductName=Windows 10 Pro for Workstations）」
```

**未验证的部分**：手头没有 2003/Server 的虚拟机，所以「真在 2003 上跑 sysprep 并确认
授权模式生效」这一步没做 —— 与「NT5 分支未实机验证」是同一个缺口，不假装做了。

### 11.30 厂商图片：落点是 `%windir%\Web\Oemlogo.bmp` + `OEMInformation\Logo`

清单里这一行一直标 ⬜，理由是「Win10+ 已弃用 Logo，需先确认落点」。落点确实要确认，
但**不是 Win10 的事**：Win7/8/8.1 与 XP/2003 上这块图是真显示的，只有 Win10 起才没了。
按你的要求，做 Win10 以下的支持，控件保留。

#### SC 的两条路（Scpt_unpacked.exe 实测）

**NT6（Vista / 7 / 8 / 8.1）** —— `0x8bcf40`–`0x8bd078`：

```
0x8bcf47  RegWriteStr(HKLM, "...\OEMInformation", "Manufacturer", ...)
0x8bcf66  ... "SupportHours" / 0x8bcf85 "SupportPhone" / 0x8bcf47 "SupportURL"
0x8bcfae  Dir := GetEnvironmentVariable("windir") + "\Web"
0x8bcfc8  ForceDirectories(Dir)                      ; 先建目录
0x8bcfe4  CopyFile(用户图, windir + "\Web\Oemlogo.bmp")
0x8bd000  if 复制成功 then
0x8bd02e      RegWriteStr(..., "Logo", windir + "\Web\Oemlogo.bmp")
0x8bd069  else RegWriteStr(..., "Logo", ...)          ; 同样写，值不变
```

**NT5（XP / 2003）** —— 同一函数体前半段与 `0x4bd9xx` 的常量区：

```
windir + "\system32\oeminfo.ini"     ; [General] Manufacturer= / Model=
windir + "\system32\Oemlogo.bmp"     ; 180x114 的图
windir + "\system32\OemLinkIcon.ico" ; 「技术支持」链接图标
windir + "\system32\OemLink.ico"
```

也就是说：**NT6 走「文件 + 注册表」，NT5 走「文件 + oeminfo.ini」**，两代完全不是一条路。
之前把 `<Logo>` 直接写用户本机路径（`unattend.cpp` 早就这么干了），在目标机上是一条
指向空处的路径 —— 不报错，只是永远不显示。

#### 我们怎么落地

| 层 | 内容 |
|---|---|
| 落点计算 | `oem::planLogo(root, os)`：6.x → `<root>\Web\Oemlogo.bmp` + `registryValue`；5.x → `<root>\system32\Oemlogo.bmp` + `oeminfo.ini`；10+ → 不适用 + 原因 |
| 铺文件 | `oem::deployLogo()`：建目录（`%windir%\Web` 在精简映像里可能没有）→ `CopyFileW` → **读回核对大小** |
| 注册表 | `RegCreateKeyExW(HKLM, ...\OEMInformation, KEY_WOW64_64KEY)` + `RegSetValueExW(Logo, REG_SZ)`。32 位进程在 64 位系统上默认会被重定向到 WOW6432Node，而系统属性读的是 64 位那份 |
| 应答文件 | `pipeline` 在生成 unattend **之前**先铺图，`<Logo>` 用映像内路径；铺不成或系统不显示时把 `<Logo>` 去掉，绝不留悬空路径 |
| 界面 | 浏览框只列 `*.bmp`（系统属性只认 BMP）；预览里多三行：落到哪、尺寸、这一代认不认 |
| 自检 | `ospt --oem-logo <图> [--root <目录>] [--os-major N] [--os-minor N]` 直接看落点 |

三处刻意不照抄：

1. **不是 BMP 就拒绝**。SC 直接 `CopyFile`，拷个 jpg 进去「看起来做了」但系统不认。
   我们读 BMP 头校验，并说清「系统属性只认 .bmp」。
2. **Win10+ 明确跳过**。SC 照样写（写进 `%windir%\Web` 与注册表），但 Win10 的
   「设置 → 关于」不显示这块图 —— 写了等于没写。我们跳过并说明原因。
3. **注册表写失败算硬失败**。文件铺好了、`Logo` 值没写上，图就是不显示。
   SC 那边两条分支都写同一个值，没区分；我们把它当失败报出来。

#### 验收

```
ospt --oem-logo logo120.bmp --root <tmp> --os-major 6 --os-minor 1
  厂商图片：logo120.bmp（120x120，24 位）
  写入 <tmp>\Web\Oemlogo.bmp（读回大小一致）
  （未写注册表：调用方要求只铺文件）
RESULT: OK

ospt --oem-logo logo120.bmp --root <tmp> --os-major 5 --os-minor 1
  写入 <tmp>\system32\Oemlogo.bmp（读回大小一致）
  写入 <tmp>\system32\oeminfo.ini（263 字节）
RESULT: OK

ospt --oem-logo logo120.bmp --root <tmp> --os-major 10 --os-minor 0
  落点：不适用 —— Win10 起系统属性不再显示厂商图片（设置→关于 里没有这块图），SC 写了也不显示
RESULT: SKIPPED
```

注册表那条路在**无提权的宿主**上只能验到「拒绝访问（需要管理员权限）」这一半，
所以另加了一个 `--registry-key` 自检口，用 `HKCU\Software\OsptSelfTest\OEMInformation`
跑通 `RegCreateKeyExW` + `RegSetValueExW` 并读回：

```
  注册表 OEMInformation\Logo = ...\Web\Oemlogo.bmp
HKEY_CURRENT_USER\Software\OsptSelfTest\OEMInformation
    Logo    REG_SZ    ...\Web\Oemlogo.bmp
```

```
单测   366 例 / 30,195 断言（新增：落点三路、真 BMP 铺到位并读回、非 BMP 拒绝、
       NT5 的 oeminfo.ini 逐节、Win10 一个字节不写、计划里的 <Logo> 不会是本机路径）
验收   tools/verify_oem_logo.py 32 项（6.1/6.2/6.3、5.1、10.0、非 BMP、超大图）
冒烟   403 项；x64 + x86 0 warning
```

**未验证的部分**：没有在真 Win7 上打开「系统属性」看那块图真的显示出来。
Win7 虚拟机在，但 VMware Tools 的 guest 操作在这台机器上返回空输出（`listDirectoryInGuest`
/ `copyFileFromGuestToHost` 都拿不到结果），没能在客机里跑完「铺图 → 开系统属性 → 截图」
这一串。落点本身有两重依据（SC 的反汇编 + 微软对 `<Logo>` 的说明），但没有像素级证据，
这里如实记下。

### 11.31 OEM 页剩下两组：注册姓名/单位、IE 标题与底部、开始菜单五项

清单里这两行一直标 ⬜，理由分别是「开始菜单组不做（§7）」「IE 底部查不到落点」
「技术支持信息查不到写哪」。这一轮把三件事都查实了：

- **IE 底部** = `HKCU\...\Internet Settings\Zones\3` 的 `DisplayName`
  （IE 状态栏右下角那个「Internet」就是这个值），Scpt `0x8e2fa8` 读它。
- **技术支持信息**（`MM_Supportinfo`）= `oeminfo.ini` 的 `[Support Information]` `Line1..N` 的只读展示，
  Scpt `0x8e2e06–0x8e2e48` 就是那段 TStrings 循环。
- **开始菜单组** 不是「拉一个快捷方式」，而是写 XP 那个 OEM 链接的 CLSID
  —— 微软自己的 OEM 定制机制（联想「Access ThinkPad」、戴尔 Solution Center 都用它）。

#### 落点表（Scpt 读取侧 + ScTasks 写入侧双证据）

| 控件 | 落点 | 证据 |
|---|---|---|
| `Ed_OemRegname` 注册姓名 | `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion` `RegisteredOwner` | Scpt `0x8e2f1e` 读 |
| `Ed_OemRegunit` 注册单位 | 同键 `RegisteredOrganization` | Scpt `0x8e2f4c` 读 |
| `Ed_Oemietitle` IE 标题栏 | `HKCU\Software\Microsoft\Internet Explorer\Main` `Window Title` | Scpt `0x8e2f7a` 读 |
| `Ed_Oemiebottom` IE 底部 | `HKCU\...\Internet Settings\Zones\3` `DisplayName` | Scpt `0x8e2fa8` 读 |
| `Ed_Oemmenu` 菜单名称 | `HKLM\SOFTWARE\Classes\CLSID\{2559a1f6-21d7-11d4-bdaf-00c04f60b9f0}` **默认值** | Scpt `0x8e2fec` / FUNN `0x69ba10` |
| `Ed_Oemmenutip` 链接说明 | 同键 `InfoTip` | Scpt `0x8e301a` / FUNN `0x69ba37` |
| `Ed_Oemmenurun` 链接动作 | `...\Instance\InitPropertyBag` `Command` | Scpt `0x8e3048` / FUNN `0x69ba56` |
| `Ed_Oemmenurk` 右键说明 | `...\Instance\InitPropertyBag` `Param1` | Scpt `0x8e3076` / FUNN `0x69ba75` |
| `Ed_Oemmenupic` 菜单图标 | `%SystemRoot%\system32\OemLink.ico`（+`OemLinkIcon.ico`）+ `...\DefaultIcon` | FUNN `0x69bbd0` / `0x69bcde` |

ScTasks 那段写入函数是 `FUNN.exe 0x69b99c`，两个分支只差访问掩码：`0xF013F`
（`KEY_ALL_ACCESS | KEY_WOW64_64KEY`）给 64 位系统，`0xF003F` 给 32 位。
也就是说**这套东西 SC 自己在 64 位系统上也走 64 位视图** —— 与我们上一轮给厂商图片
做的处理一致。

#### 两个必须说清的事

**1）「开始菜单信息」与宪章 §7 的边界。** §7 禁的是「静默投放推广入口」：内置渠道号、
预置网址、捆绑收藏夹。这里是**用户自己填一行名字、一条动作、一个图标**，
SC 的内置品牌库里没有预置任何 URL（`sysdm.cpl` 只是 ntsd 兜底字符串），我们更不会。
所以按「用户自撰的一条 OEM 链接」实现，不预置任何目标 —— 与厂商图片、OEM 壁纸同一类。
唯一**不照抄**的是 SC 把 `DefaultIcon` 写成裸文件名 `OemLink.ico`：那要靠 PATH 解析，
我们写成 `%SystemRoot%\system32\OemLink.ico`（expandSz）。

**2）`Command` 与 `Param1` 谁对「链接动作」。** Scpt 的加载器按
「默认值 → InfoTip → Command → Param1」的顺序填四格，界面上这四格是
「菜单名称 → 链接说明 → 右键说明 → 链接动作」。我们按**语义**取：`Command` 收「链接动作」、
`Param1` 收「右键说明」，因为 `Command` 字面就是「点下去执行什么」。
这一对的具体语义由微软那个 shell 扩展决定，手头没有 XP 实机，**没有验证过**；
代码里就是相邻两行（`core/prepare/prepare.cpp` 的 `oem.menuAction` / `oem.menuRightClick`），
要换过来只改两处。

#### 我们怎么落地

| 层 | 内容 |
|---|---|
| 配置 | `oem.ieBottom` / `oem.menuName` / `menuTip` / `menuRightClick` / `menuAction` / `menuIcon`；注册姓名单位沿用 `systemInfo.registeredName` / `registeredOrg`（OEM 页与系统信息页是同一份） |
| 落盘 | 工序 7「首次进桌面」新增 9 条动作：2 条 `RegistrySet`（注册姓名/单位）+ 2 条 `HiveSet`（IE 标题/底部，写默认用户 `NTUSER.DAT`）+ 4 条 `RegistrySet`（CLSID 四处）+ 2 条 `FileCopy`（两个 .ico）+ 1 条 `DefaultIcon` |
| `oeminfo.ini` | NT5 分支多写一个 `[Link]` 段（`Info` / `InfoTip`）—— SC 的加载器读的就是这两个键 |
| 界面 | `MM_Supportinfo` 用只读多行框，内容由「技术支持/服务电话/服务时间/网址」现算，永远是「真的会被写进去的」那一份；菜单图标浏览框只列 `*.ico` |
| 预览 | 五项逐条写出「落到哪个键」，缺菜单名称或链接动作时直接提示「目标机上不会出现」 |

#### 验收

```
单测   370 例 / 30,249 断言（新增 4 例：注册姓名单位与 IE 标题底部落点、
       开始菜单五项各落其位 + 图标两个文件 + DefaultIcon 用 %SystemRoot%、
       缺名称或动作时告警、oeminfo.ini 的 [Link] 段）
验收   verify_prepare 229 项（新增 10 项：逐条核对动作的 key / valueName / value）
冒烟   403 项：OEM 页 39 个控件按 DFM 建出来，九个输入框保存后回写配置，
       只读框重新装载后能拼出「服务电话：…」且带 ES_READONLY
构建   x64 + x86 0 warning（/WX）
```

**未验证的部分**：开始菜单这一项只在 XP 上才有意义，手头没有 XP 实机（Win7 起系统
不再读这个 CLSID），所以「真在 XP 上看到那一项出现」没有做。落点有两重依据
（Scpt 读 + ScTasks 写），但没跑过实机。

### 11.32 OEM 页三个按钮：预设品牌标识 / 清除 / 预览

这一行原来标「✅ 预设品牌、⬜ 清除与预览」。逐个查下来，三条都不成立：

| 项 | 原状态 | 实际情况 |
|---|---|---|
| 预设品牌标识 | 标 ✅ | 下拉根本没建（`Cb_OemManufacturerlist` 在 `excludeControls` 里），只有 CLI `--oem-detect --skin` 能按 BIOS 匹配品牌 |
| 清除 OEM | 标 ⬜ | 有按钮，但**清不掉** |
| 预览 | 标 ⬜ | 有弹窗，但从来没验过；正文里也没有这一轮新加的 IE 底部 / 开始菜单五项 |

#### 清除：为什么清了等于没清

上一版是这么写的：

```cpp
state->cfg->oem = OemSettings{};      // 先清配置
if (!saveTab(*state, state->current, clearError)) ...   // 再「保存」
```

`saveTab` 的做法是「遍历本页所有绑定控件，把控件里的文字写回配置」——
编辑框里还留着旧文字，于是刚清掉的字段又被原样写回去了。**清除等于空操作**，
而且状态行还写着「已清除 OEM 信息」。

正确顺序是「清配置 → 按配置重装控件」，不经过 `saveTab`：

```cpp
const std::string profileDir = cfg->oem.profileDir;  // 档案目录是工具设置，保留
cfg->oem = OemSettings{};
cfg->oem.profileDir = profileDir;
loadTabInto(*state, state->current);                  // 控件跟着清空
```

冒烟里改成**真点按钮**（`BM_CLICK` on `Btn_OemClear`）再断言两件事：
配置里 `manufacturer/model/supportPhone/logo/ieTitle/menuName` 全空，**且**
`Ed_OemManufacturer` 里也真的没字了。原来那条断言是直接 `cfg.oem = {}` 再 `loadTabInto`，
根本没走按钮，所以从来没抓到这个问题。

这条断言验证过它真的能抓到：把清除改回旧实现（`cfg->oem = {}` 后调 `saveTab`）重编，
冒烟立刻报 `FAIL  点「清除OEM」后配置里还留着：品牌甲/`；换回新实现才 `SMOKE-OK`。

#### 预设品牌标识：读用户自己的档案目录

SC 的下拉列的是它自带 `Scoem\<品牌>\` 目录。本仓库不分发任何品牌素材（宪章 §5），
所以改成**读用户自己的档案目录**，布局与 SC 一致：

```
<档案目录>\<品牌>\nt6.ini      ; 没有就看 nt5.ini
    [Support]      Url= Tel= Stime= Provider=
    [General_CHS]  Manufacturer= Model=
```

档案目录取 `oem.profileDir`（配置里可写），留空则用**程序目录下的 `Scoem`**
（`GetModuleFileNameW` 取 exe 所在目录再拼 `Scoem`）—— 用户把自己那份放进去即可。

- 下拉第 0 项固定是「（不预设）」；后面按目录名排序列品牌，有 Manufacturer 时显示成
  `BrandA（品牌甲）`，和 SC 的观感一致
- 选中即套用（`CBN_SELCHANGE` → `loadIni` → `applyProfileToOem` → `loadTabInto`），
  不要求先点保存 —— SC 的 `Cb_OemManufacturerlist` 也是 OnChange 立刻生效
- **只覆盖档案里有的那几张表**（厂商/型号/支持信息）。厂商图片、IE 标题与底部、
  开始菜单五项是用户自己的东西，换品牌不冲掉；档案里没写的字段保持原值
- 选回「（不预设）」只清掉记住的品牌键 `oem.presetBrand`，各格内容保持原样
  （它只是个「我上次选了谁」的记忆，真正落地的是那几格文本）

#### 预览：正文抽到 core，三处共用

`buildPreviewText()` 从 `tmffun.cpp` 搬到 `core/oem`，界面弹窗、`--oem-preview`
命令行、单测用的是同一份。这样「预览里写的落点」与「真跑时的落点」不可能走岔。
新增的命令行入口：

```
ospt --oem-preview --config <cfg.json>
```

它除了打正文，还会列出档案目录里的品牌（界面下拉就是照这份表填的）——
弹窗是模态的，验收脚本点不动，这条命令行就是它的可验证替身。

正文里现在逐项写出落点：IE 标题栏 → `Main\Window Title`、IE 底部 → `Zones\3` 的
`DisplayName`、开始菜单五项 → CLSID 四处 + `OemLink.ico`、注册姓名/单位 →
`Windows NT\CurrentVersion` 的 `RegisteredOwner`/`RegisteredOrganization`；
缺菜单名称或链接动作时提前写「目标机上这一项不会出现」。

#### 验收

```
单测   373 例 / 30,278 断言（新增 3 例：列品牌目录含「没有 ini 的子目录不算」与空/缺失目录、
       applyProfileToOem 不冲掉图片与开始菜单、预览正文逐项落点与全空提示）
冒烟   403 项：造两个品牌目录 → 下拉 3 项 → 选中套用 → 编辑框真的换了 → 选回（不预设）不清内容
       → 真点「清除OEM」→ 配置全空且编辑框也空、注册姓名保留
验收   tools/verify_oem_panel.py 24 项（已进 CI）
构建   x64 + x86 0 warning（/WX）
```

**未验证的部分**：没有把 SC 真正的 `Scoem` 品牌库放进目录试一遍（那是别人的素材，§5），
只用自造的两份 ini 验了格式与流程。XP 实机上「开始菜单里真出现那一项」仍未验（见 §11.31）。

### 11.33 工序 1 的两处硬伤：条目写死了驱动名、root 参数被忽略

§11.19 把工序 1 写成「机制等价」并给了 ✅。这一轮复查发现，那个等价物有两处会
**安静地失效**，合并起来就是「报告说补了兜底，映像里其实没有，或者补的是一条
指向不存在驱动的条目」。两处都改了。

#### 硬伤一：服务名写死成 Win8+ 的那一套

旧代码只有两条：

```cpp
{"pci#cc_0106", "storahci", "HDC",       ...},   // AHCI
{"pci#cc_0108", "stornvme", "SCSIAdapter", ...}, // NVMe
```

三条事实叠在一起，这么写就是错的：

1. **Win7 的 AHCI 是 `msahci`，不是 `storahci`**（storahci 是 Win8 起才有的）。
2. **Win7 默认没有 `stornvme.sys`**（NVMe 支持要装 KB2990941/KB3087873 才有）。
   写一条 `Service=stornvme` 的 CDD，在那种映像上引导期只会找不到服务，
   和没写的结果一样（0x7B），却把「为什么还是起不来」藏了起来。
3. **厂商 RAID（0104）才是最常踩的那一下**，旧代码压根没补 —— 0104 在 Win8+
   同样由 storahci 接管、Win7 由 msahci 接管，正是「RAID 机器封的映像搬到普通机器」的断点。

现在按**映像里真实存在的 .sys** 生成（`detectStorageDrivers`）：

| 类代码 | 含义 | 服务取哪个 |
|---|---|---|
| `pci#cc_0101` | IDE | `pciide`（有 pciide.sys 才写） |
| `pci#cc_0104` | RAID | AHCI 那个驱动（storahci / msahci） |
| `pci#cc_0106` | AHCI | 优先 storahci，没有则 msahci |
| `pci#cc_0108` | NVMe | `stornvme`（有 stornvme.sys 才写） |

`0107`（SAS）与 `0180`（其它大容量）**不补**：微软 in-box 没有通用的 SAS 功能驱动，
猜一个服务名只会让目标机带着一条假兜底。输出里会明说这一句，而不是默默少两条。

三种「目标不成立」的情形分开报，不再一律算成功：

| 情形 | 结论 |
|---|---|
| 根目录里连 `System32\drivers` 都没有（临时目录、没挂载的映像） | 「无法判断」，`ok=true`、`changed=false` |
| 是真系统目录，但三个 .sys 一个都没有 | `ok=false` —— 这台机器本来就起不来，不许报成功 |
| 有驱动但某类缺（如没有 stornvme） | 少补那一条，并在 warnings 里点名 |

#### 硬伤二：`applyStorageStandard(root)` 根本不看 root

函数签名叫 `applyStorageStandard(const std::string& systemRoot, ...)`，开头也算了
`const std::string root = systemRootOf(systemRoot);`，然后就再也没用它 ——
`cddRoot()` 是写死本机的 `HKLM\SYSTEM\CurrentControlSet\Control\CriticalDeviceDatabase`，
`systemCddStore()` 也只会写本机。

后果：`ospt --stage-check --execute --root D:\mnt\image` 这种用法（对**离线映像**做工序 1），
实际写的是跑命令这台机器的临界设备库，映像里一个字都没动，而输出报告成功。

现在先判目标（`storageTargetFor`）：

```
<root>\System32\config\SYSTEM 不存在 → 写本机
                          存在且与本机那份 equivalent() → 写本机
                          存在但不是本机那份 → 离线：RegLoadKey 挂 HKLM\OSP_CDD_SYSTEM
```

离线这条有两个必须踩对的细节：

1. **`CurrentControlSet` 在离线 hive 里是 REG_LINK，挂载后不解析**。必须读
   `Select\Current` 拿到真正的 `ControlSet00N`，再写
   `OSP_CDD_SYSTEM\ControlSet003\Control\CriticalDeviceDatabase`。
   照抄在线路径（写 `CurrentControlSet`）只会在 hive 里多出一个没人读的字面键 ——
   又是一个「报告成功、实际无效」。
2. **挂不上就不写**，绝不回退去写本机：没提权（缺 SeBackup/SeRestore）或 hive 正被
   占用时报失败并说明原因。把别人的机器配置写到这台机器上，比失败更难查。

`regio::LoadedHive` 原来只会往 `HKEY_USERS` 挂（那是给 NTUSER.DAT 用的），
SYSTEM hive 必须挂到 `HKLM`，所以加了 `loadAt(void* hiveRoot, ...)`，
并让卸载记住加载时的根键。

#### 顺手修的两个同源问题

- `--stage-check` 新增 `--root <映像里的 Windows 目录>`，工序 1/3/5/6/9 现在**都**按它走
  （以前这五处的 root 参数全部被忽略，只有 5 读到了 `options.systemRoot` 但没设）。
- 工序 1 的输出加了「目标：写本机 / 写离线映像…」一行。以前同一句
  「需新建 2 条」既可能是写本机也可能是写映像，而代码永远写本机 —— 从输出里看不出来。

#### 验收

```
ospt --stage-check                      本机（pciide + storahci + stornvme）
  目标：写本机 HKLM\SYSTEM（目标目录里没有 System32\config\SYSTEM）
  目标映像的标准存储驱动：IDE=pciide AHCI=storahci NVMe=stornvme
  需新建 4 条 / 已就位 0 条 / 冲突 0 条
  待建 pci#cc_0101 → pciide
  待建 pci#cc_0104 → storahci
  待建 pci#cc_0106 → storahci
  待建 pci#cc_0108 → stornvme
  不补 pci#cc_0107 / pci#cc_0180：微软 in-box 没有通用 SAS 功能驱动，依据不足不猜

ospt --stage-check --root <假Win7映像>   只有 msahci.sys + pciide.sys，带 SYSTEM hive
  目标：写离线映像的 SYSTEM hive：…\System32\config\SYSTEM
  目标映像的标准存储驱动：IDE=pciide AHCI=msahci NVMe=-
  需新建 3 条
  待建 pci#cc_0101 → pciide
  待建 pci#cc_0104 → msahci
  待建 pci#cc_0106 → msahci
```

```
单测   376 例 / 30,306 断言（新增 3 例：Win7 的 msahci 与「两个都有时取 storahci」、
       「不是系统目录只报无法判断、不写也不失败」、本机/离线/临时目录三路的 storageTargetFor）
验收   tools/verify_stage1_storage.py 25 项（已进 CI）：Win8+ / Win7 / 只有 NVMe /
       不是系统目录 / 本机，五种情形逐条核对目标、驱动、待建条目
构建   x64 + x86 0 warning（/WX）
```

**未验证的部分**：离线那条路的 `RegLoadKey` 需要管理员，宿主没提权，所以「真挂一份
映像的 SYSTEM hive 写进去再卸载」没有实跑过；`storageTargetFor` 的判定（本机 / 离线 /
无法判断）与「挂不上就失败、不回退写本机」的代码路径由单测与假映像覆盖，
真机上只在 §11.19 那条 `--stage-check --execute` 的在线路径上有过记录。

### 11.34 模块1（四格进度部署模块）：在虚拟机里真跑一遍 SC，按实测帧重画

这一格以前是照着「四格进度部署模块」这个名字猜出来的：四个方块逐个填色、
`① 部署前 ② 部署中 ③ 部署后 ④ 完成`、右侧一个大号百分比、底下一条「完成 12/40 失败 0」。
**猜错了。** 真机跑出来的样子跟这四个特征都不沾边。

#### 怎么拿到的一手证据

反编译出来的窗体定义和 scset.ini 只能告诉我们「有哪些模块、开关叫什么」，
说不出「屏幕上到底长什么样」。所以这次是**在 Win10Fresh 里走完整的 SC 流程**：

1. `C:\sd\Scpt.exe`（3.0.0.178）跑起来，「部署过程」页确认「部署模块」表四行、
   第 1 行（四格进度部署模块）被勾上 —— 依赖 `scset.ini` 的 `[ScProcessBar.exe] show=1`，
   同一时刻只能勾一个；
2. 「系统封装」页点「开始封装(R)」→ SC 走完 13 步（`Sysprep 正在工作 …`
   → `恭喜你，封装成功`）→ 点「重启(R)」；
3. 重启后 sysprep 进入 OOBE/部署阶段，**部署界面出现**，此时每 2 秒抓一张 MKS 截图，
   连抓 140 帧，全程只有这一帧阶段在跳动（`46.9% → 52% → 71% → 100%`）。

基准帧：`D:/ScRework/work/dep/dep2/f109.png`（1718×918）。

#### 量出来的版面（比例值是唯一权威，像素值只是 1718×918 下的结果）

| 元素 | 实测（1718×918） | 比例 |
|---|---|---|
| 背景 | 径向渐变，中心 `RGB(11,163,249)` → 边角 `RGB(1,28,55)` | **模块不画**（这是 ScDeployBG 的活） |
| 中央状态字 | 「准备就绪」白色，字高 35px，水平居中，y 773..810 | 顶 84.2%，底 88.3% |
| 右上计时 | 「00:26」白色，右对齐到 x=1710，字高 19px | 右边距 8px，y 顶 88.6% |
| 进度条 | 满宽 0..1717，y 845..860，**16px 高，无圆角、不分格** | 顶 92.05%，高 1.74% |
| 条填充色 | `RGB(18,149,241)` = scset.ini 的 `$00F19512` | — |
| 条轨道色 | `RGB(234,234,234)` = scset.ini 的 `$00EAEAEA` | — |
| 四段文字块 | 4 等分列，pitch = 429.5 = W/4；块左 = 139 | 块左 8.09%W |
| 段内排版 | 大数字 + 标题（副标题与标题左对齐，缩进 25~33px） | 缩进 1.65%W |
| 字号 | 数字 33px / 标题 16px / 副标题 12px（字高） | 34 / 14 / 11 pt |
| 当前段标记 | 该段**整体**变 `RGB(236,96,38)` = `$002660EC` | — |
| 当前段下划线 | 2px 高、153px 宽，贴屏底 y 916..917 | 高 0.22%，宽 8.9%W，顶 99.78% |

下划线会跟着阶段走，这一点是**连帧验的**，不是推测：46.9% 时线在第 2 段（x 566..718）、
71% 时移到第 3 段（997..1149）、100% 时到第 4 段（1430..1582）。

#### 我们怎么实现

| 层 | 做法 |
|---|---|
| 状态 | `Scene` 新增 `stageTitles[4]` / `stageTexts[4]` / `curStage` / `centerText`。四段必须全传进来 —— 一屏就画四段，只传当前那段的话另外三条没字 |
| 数据来源 | `deploy/progress_ui.cpp` 装配：模块页填了用模块页（`moduleStageTitles/Texts`），没填用 SC 的设计期文案（开始信息 / 安装系统 / 注册组件 / 完成安装 + 四句副标题，与 DFM 的 `Text1~4_DM1_*` 逐字一致） |
| 版面 | `core/presentation/module_grid.cpp` 全部按上表的比例算，`layout()` 给出中央字/标题行/副标题行/计时四块，`paint()` 只画条和字 |
| 当前段 | `curStage` 优先取相位序号，没进相位就按百分比推（`percent*4/100`） |

三处刻意不照抄：

1. **不铺底**。SC 那块渐变底是 `ScDeployBG` 画的，模块只管自己的条和字；跟着做之后，
   没配背景图时这一页就是透明的（底色归页面），也才符合「模块1 的图要留给背景模块」。
   旧实现里那条「上半屏提亮 + 下半屏渐变压暗」整套动作删掉。
2. **不印百分比、不印统计行**。旧实现右侧挂一个大号 `46%`、左下角写「完成 3/10 失败 0」，
   SC 的模块1 里这两样都不存在 —— 那是我们自己加的，1:1 复刻就得拿掉。
   运行细节进日志，不上屏。
3. **中央那行不显示命令行**。原来的中央文字取的是 `taskText_`（`任务 2/2 cmd.exe /c …`），
   屏幕上摆一条命令行既不像 SC 也不像给人看的；改成「状态行优先，否则当前阶段名」。

#### 验收

```
tools/verify_grid_module.py（已进 CI）20 项：
  渲染成功 / 条顶 92.05% / 条高 1.74% / 条左右贴边 / 填充与轨道两个色值逐字节对
  / 条上下沿之外不是条色（薄条不是一整块） / 四段各有字 / 四段按 W/4 等距
  / 恰有一段高亮 / 高亮的是当前段 / 当前段有下划线 / 线宽 8.9%W / 别段没有下划线
  / 中央有状态字 / 右上有计时 / 模块自身不铺底（四角保持窗口底色）
单测   377 例 / 30,326 断言（新增/改写 3 例：条按百分比连续填充、四段配色与当前段下划线
       跟着 curStage 走、四段文案每段都真画上去；另有「四格不许铺实底 / 无背景时保持透底」两条）
冒烟   403 项 0 失败
```

**还没做的**：模块 2/3/4（TrueTrans、多彩进度条、图片控件）要各自再封装一遍才能看到
真机样子 —— SC 的 `show=` 同一时刻只能开一个，所以每次都得重跑「开始封装 → 重启 → 抓部署帧」。
这一轮只把模块 1 做到与实测帧对齐。

### 11.35 把「量 SC 真机帧 → 出规格 → 验收」做成可重复的流水线

模块 1 那次是人工看图：裁一段、放大、数像素、抄进代码。四个模块照这么干既慢又会漂，
所以这一步把「看图」拆成两段可自动化的东西，并把「量出来的规格」变成仓库里的数据。

#### 三段流水线

| 段 | 文件 | 做什么 | 状态 |
|---|---|---|---|
| 量 | `tools/sc_frame_measure.py` | 输入任意分辨率的部署帧，输出规格 JSON：条的位置/厚度/两端颜色、每个文字块的墨迹框、块内的「大数字 / 标题 / 副标题」三段、当前段高亮、下划线、中央状态字、右上计时、底色样本 | ✅ 已在真机帧上验证 |
| 存 | `docs/sc_specs/<module>.json` | 规格归一化成万分比后提交进仓库（只存数字，不存截图） | ✅ `grid.json` |
| 验 | `tools/verify_deploy_spec.py` | 渲染我们的页面 → **用同一个算法**量一遍 → 与规格逐项比比例 | ✅ 进 CI |

为什么强调「同一个算法」：两边都用同一套量法，误差来源就只有实现本身，
不会出现「测试量法自己就偏了」的假红/假绿。

#### 量法里几个必须踩对的点

1. **背景是亮蓝渐变，不能用「亮 = 有字」判**。三处背景色的红通道都在 1..15，
   于是判据取「红通道 ≥ 90」——白字、橙字都满足，纯背景和条填充色（红 18）都不满足。
2. **进度条不能按固定 y 找**。换成「下半屏里单色连续段 ≥ 40% 屏宽」，
   并且加两条排除：颜色不能等于页面底色（否则「模块不透底时的空屏」会被认成一条巨厚的条）、
   条带高度不能超过屏高 12%。
3. **文字块要先横向切、再纵向切**。数字和副标题在 y 上是重叠的，光按行切不开；
   先按列空隙分出「数字 / 文字」两块，再把右边那块按行分成标题与副标题。
4. **下划线要上下都数**。取「最宽的那一行」时它可能是线的中间行，只往上数会少一层。

实测复现精度（对模块 1 的基准帧 1718×918）：条 845/16px、`#1295F1`/`#EAEAEA`、
四块左边界 139/568/1000/1432、数字 33px / 标题 16px / 副标题 12px、下划线 916 起 2px 高 153 宽 `#EC6026`
—— 与当初人工量的数字逐项一致。

#### 真机驱动：`tools/sc_probe_deploy.py` + `tools/sc_guest_driver.ps1`

目标是一条命令跑完「回滚快照 → 写模块开关 → 启动 SC → 开始封装 → 等重启 → 抓部署帧 → 出规格」。
已经跑通并固化的部分：

- 回滚/启动/等 guest 就绪（`vmrun start` 会挂住，所以不等它，以 guest 能否应答为准）；
- 按模块改写 `scset.ini` 的 `show=` 并推进去（GBK 编码）；
- **guest 内的 `mouse_event` 点击是有效的** —— 宿主 MKS 只能发键，而 SC 的页签是自绘按钮，
  键盘摸不到；实测用 guest 内点击把页签从「当前系统」切到了「系统封装」；
- 页面内容的坐标 = DFM 坐标 + 页控件偏移 107：`开始封装`(DFM 655,342) → 客户区 (710,467)；
- **必须补 `LANGS_SCCHS.bin`**，否则点「开始封装」会弹「Error: Missing language pack!」；
- 点「开始封装」后会弹自绘确认框「封装不可逆，确定立即封装吗？」，
  `{ENTER}` 走的是**取消**，必须点「确定」。

还没自动化到位的两点（如实记下，不假装通了）：

1. 确认框里「确定(K)」的客户区坐标还没定准（试过 (520,385)，结果是取消）；
2. 「点开始封装」这一下偶发不灵（自绘按钮热点比可见矩形小，差几像素就点不动）。

因此脚本带 `--manual-pack`：人手点一下「开始封装 → 确定」，其余（等 sysprep 起/退、
等重启、抓帧、量参数、写规格）全部自动。这条路子与用户的实际偏好一致 ——
GUI 坐标试错的成本高于人手点一下。

#### 验收

```
tools/verify_deploy_spec.py --module grid（进 CI）
  条顶/条厚/填充色/轨道色/直角、段数、每段左边界与三段字高、每段文字缩进、
  下划线位置/厚度/宽度/颜色、恰有一段高亮、中央字位置与居中、计时右边距、
  模块自身不铺底、关掉安装计时后右上无字
没有规格的模块（trueTrans/colorBar/image）显式 SKIPPED —— 不许假装验过
```

### 11.36 模块3（多彩进度条部署模块）：同样是真跑一遍才敢动手

模块1 那一格是「照着名字猜」猜错的，模块3 一样 —— 旧实现是深色底 + 居中 56px 粗条 +
「总进度 46%」+ 标题 + 阶段行 + 左下统计行，真机上一件都不存在。

#### 拿到证据的过程（这次卡了三处，都记下来）

| 卡点 | 表现 | 根因 / 结论 |
|---|---|---|
| 一直弹 `Error: Missing language pack!` | 封装能跑完，但屏幕上每句话都变成这句错误 | 部署用的语言包是 **`%windir%\ScData\Langs\ScL.ini`**（`ScColourPb.exe` 的字符串里就写着 `Langs` + `Langs\ScL.ini`），不是 `C:\sd` 里放个 `LANGS_SCCHS.bin` 就完事。资源里那份是 UTF-16LE，要转成 **GBK** 再放，并且 `ScData\Langs\` 目录要在封装前就备好 |
| 等不到 sysprep | 探针的「等 sysprep.exe 起来/退出」判据一次都没命中 | generalize 之后 **guest 工具一定废掉**（连 `tasklist` 都答不上来），所以这条判据根本不成立。改成纯屏幕截图判进度（MKS 与 guest 工具无关） |
| 抓不到部署帧 | 屏幕停在「关机/重启」页不动 | 那一页在**等人点按钮**，而按钮是自绘的、guest 工具又废了。由宿主 `stop hard` + `start` 直接重启最可靠 |

顺带把「点不动」也解决了：DUMP 出控件树以后发现「开始封装(&R)」「确定(&K)」「取消(&E)」「重启(R)」
**都是真实子窗口**（`TMlSkinButton`，各自带文字），按文字找窗口、点它矩形的中心就行 ——
之前那套「猜客户区坐标」全部删掉。确认框是 `TAppMsgForm`（标题永远叫 `AppMsgForm`，
跟消息内容无关），所以要按**类名**等它出现。

#### 量出来的版面（1718×918 实测）

| 元素 | 实测 | 比例 |
|---|---|---|
| 进度条 | 满宽 0..1717，y 847..859，**13px 高** | 顶 92.27%，高 1.42% |
| 条描边 | 上下各 1px `RGB(91,91,91)`，**整行**（轨道那一侧也有） | — |
| 条轨道 | 一整段纯灰 `RGB(93,93,93)` | — |
| 条填充 | 横向彩虹：`(254,0,88)` → `(254,189,0)` → `(10,246,138)` | 17 个采样点存进规格 |
| 彩虹范围 | **整条彩虹压在「已填」那一段里**：43.9%/46.9%/70.9%/72.9% 四个帧的色序完全一致 | 不是「只露出前面一截」 |
| 条内立体感 | 第 2 行饱和度降到 0.77（提亮），下半 5 行按 0.767→0.965 压暗 | — |
| 中央状态字 | 「准备就绪」白色，ink 27px，水平居中，y 773..799 | 顶 84.20%（与模块1 同一位置） |
| 右下第一行 | 快捷键提示「F1:任务管理器 F2:设备管理器 F3:命令提示符」，ink 12px | 顶 94.55%，右边距 4px |
| 右下第二行 | 「系统时间:2026/12/8 18:54:12  已用时间:00:51」，ink 12px | 顶 97.71%，右边距 5px |
| 底色 | 蓝径向渐变（中心 `(11,163,249)`） | **模块不画**（ScDeployBG 的活） |

#### 三个「不自己想」的结论

1. **条的颜色不可配**。`scset.ini` 的 `[ScColourPb.exe]` 只有 `PBType` 与 `FontColor`，
   没有 `ProBarPositionColor` 之类 —— 彩虹是写死的。所以验收里「换 barHotColor 画面要变」
   那一条从模块3 挪到了模块1（只有 `[ScProcessBar.exe]` 有那两个颜色键）。
2. **提示行不补按键名**。`Hotkey1tip` 本身存的就带前缀（实测 ini：`F1:任务管理器`），
   模块只 join。旧实现 `key + ":" + tip` 画出来是「F1:F1任务管理器」。
3. **时间行带日期、顺序是系统时间在前**。旧实现只印 `hh:mm:ss`，而且把已用时间排前面；
   实测是「系统时间:yyyy/M/d hh:mm:ss  已用时间:mm:ss」。

#### 验收

```
tools/verify_deploy_spec.py --module colorBar（进 CI）16 项：
  条顶/条厚/满宽/描边色/轨道色/渐变起点·中点·终点、
  中央字位置与居中、条下方两行各有且位置对、右边距对、模块自身不铺底
tools/verify_module_styles.py 10 项、verify_time_and_hotkeys.py 25 项
单测 377 例 / 30,329 断言（x64 与 x86 均 0 warning）
```

### 11.37 模块4（图片控件部署模块）：底部一条四阶段带，不是「细进度条」

第二次真跑 SC（这次只开 `Scpicm.exe`），`ScDeploy` 的日志确认了确实是它：

```
[Deploy.Modular] C:\Windows\ScData\Scpicm.exe
[Scpicm.exe] Run
[Scpicm.exe] LangsPath:C:\Windows\ScData\Langs\ScL.ini
```

#### 量出来的版面（1718×918）

| 元素 | 实测 | 比例 |
|---|---|---|
| 底部带 | 满宽圆角带，y 829..856（**28px 高**），圆角 = 半个带高 | 顶 90.31%，高 3.05% |
| 带「未完成」段 | 灰蓝 `RGB(33,59,83)` | — |
| 带「已完成」段 | 亮蓝 `RGB(2,105,195)`；f040 里到 73.2%，f064 里到 99.9% | — |
| 四个圆点 | 直径 = 带高（28px），圆心 y 843，水平锚点 30.5 / 428.5 / 853.5 / 1292.5 | 178 / 2494 / 4968 / 7527（万分比） |
| 圆点状态 | 已完成：深蓝圆 `(1,94,177)` + 白勾；当前：**白圆** + 蓝双箭头 `(0,120,215)`；未开始：灰圆 `(99,121,139)` + 白双箭头 | — |
| 四段文案 | 单行，ink 12px，左边界 105 / 504 / 919 / 1368 | 611 / 2934 / 5349 / 7963 |
| 文案内容 | 初始化 (Initialization settings) / 安装 Windows (Install windows) / 安装应用程序 (Install the application) / 完成安装 (Complete the installation) | — |
| 中央状态字 | 「准备就绪」「正在重新启动」，白，居中，y 774..798 | 顶 84.20%（与模块1/3 同位置） |
| 底色 | 蓝径向渐变 | **模块不画** |

#### 我们怎么实现

- `module_image.cpp` 整体重写：圆角带（`RoundRect`，半径 = 半个带高）+ 已完成段用同一个圆角区裁剪，
  四个锚点按万分比固定（SC 用的是设计期坐标，不随文字长短浮动，我们也固定 —— 换文案不跑位）；
  圆点用 `Ellipse` + 折线画对勾/双箭头；文案用微软雅黑 14pt 单行居中。
- 两处刻意不照抄：
  1. **不铺背景**。旧实现在这里整屏铺图 + 下半压暗 + 三行文字 + 6px 细条，真机一件都没有。
  2. **不再让模块1 的四段文案漏进来**。`progress_ui` 原来对四个模块都回落到
     「开始信息/安装系统/注册组件/完成安装」，实测比图时模块4 的带子里就出现了这四个词；
     改成只有 `grid` 才回落，模块4 用自己那套中英双语文案。

#### 验收

```
tools/verify_deploy_spec.py --module image（进 CI）21 项：
  带顶/带厚/未完成段色/已完成段色、四个圆点的状态色、四个圆点的水平锚点、
  四段文案锚点右侧有墨、中央字位置、模块自身不铺底
单测：新增「圆点跟着 curStage 变状态」一例（三种颜色逐点对），
     并把「图片模块铺图」的旧用例改成「自己不铺底 + 画出那条带」
```

### 11.38 模块2（TrueTrans）：它不是部署页，是「给窗体套 Aero 边框」

> **本版不实现（2026-12-09）**。这一格的结论留档，但 `trueTrans` 不再是可选的部署模块：
> 它在 Win10 上钩子 DLL 进不了任何进程（会话 0 / 会话 1 UserInit / 钩子后新建窗口
> 三种方式都实测过，三个目标进程的模块列表里都没有 `TrueTransparencyHook.dll`），
> 抓不到它套壳的活体窗；唯一能看到的只有 SC 设置页里嵌的那张 654×295 预览图。
> 只凭一张缩放过的旧截图去逐像素复刻，代价远大于收益。配置里写 `trueTrans`
> 现在会得到一条明确的拒绝（`runplan.cpp`），而不是静默回落。

这一格跟前三格完全不是一类东西。前三次真跑都把注意力放在「部署页长什么样」上，
这一格一开始也照着「Aero 风格部署页」去猜（深色玻璃底 + 细条 + 三行字）。
真跑一遍才发现方向就错了。

#### 证据链

1. **资源构成**：`.rsrc` 里的 `FUNZ` 是 RAR 自解压包，解开是
   `TrueTrans\TrueTransparency.exe` + `TrueTransparencyHook.dll` +
   `skin\Win7_Aero\{Normal,Maximized}\*.png` + `lang\{CHS,CHT,ENG}.lng`
   + `config.ini` + `include.dat` / `exclude.dat`。
2. **它的配置**（`config.ini`，逐字）：
   ```
   [General]
   Lang=CHS.lng
   Skin=Win7_Aero
   Systray=Yes
   AeroShake=Yes
   AeroSnap=Yes
   BlurUpdateInterval=100
   Winroll=No
   ```
   也就是：换皮、托盘图标、Aero 窗口拖拽（Snap/Shake）、玻璃刷新 100ms。
3. **「怎么启用」也拿到了**：`scset.ini` 里它和另外三格一样有自己的 `show=` 键。
   反汇编里那段键名表就是 `Show` / `ScProcessBar.exe` / `TrueTrans.exe` /
   `ScColourPb.exe` / `Scpicm.exe`（与 `[Sysprep.AddDeployfiles] TrueTrans` → `Funz` 对应）。
4. **真跑验证**：把 `scset.ini` 改成只 `[TrueTrans.exe] show=1`、其余三格 show=0，
   走完整封装流程。部署阶段 `ScDeploy` 的日志写的是
   ```
   [Deploy.Modular] C:\Windows\ScData\TrueTrans.exe
   ```
   并且 `C:\Windows\ScData` 里只有 `Scdata.sc / ScDeployBG.exe / TrueTrans.exe / Langs`
   —— **没有** ScProcessBar / ScColourPb / Scpicm。也就是说这一格是「单开一个窗口」，
   而不是「画一屏页面」。
5. **皮肤度量**（`skin.ini` 与 png 头里的数字，只取数值不取图）：
   三态按钮图 `close 61×210` / `max 46×216` / `min 48×216`（每态高约 70），
   `MIN/MAX/CLOSE` 的 `PosX` 为 `85 / 60 / 18`、`PosY` 都是 `4`；
   `CAPTION` 字号 `9`、底部对齐、白字带发光 `GlowColor=255,255,255,250`。

#### 实现

`module_true_trans.cpp` 整体重写成一个**有边框的 Aero 玻璃小窗**：

| 元素 | 做法 |
|---|---|
| 窗口 | `wantsFramedWindow()` 返回 true，`windowRect()` 给出居中的 640×420；`deploy/progress_ui.cpp` 按它建窗（不再是满屏 WS_POPUP） |
| 玻璃 | `DwmExtendFrameIntoClientArea` + `DwmEnableBlurBehindWindow`（后者只给有边框的窗开，客户区没画到的像素透出桌面） |
| 外框 | 四周 1px `RGB(110,140,168)` 钢青 |
| 标题栏 | 26px，上浅下深渐变 `(214,226,240) → (168,190,214)`，底部 1px 分隔线；标题白字先画一层深色偏移当发光边 |
| 三个按钮 | 26×18、距顶 4、自右向左 关闭/最大化/最小化、间距 28 |
| 正文 | 浅玻璃白 `RGB(246,249,252)`；圆角细进度条（填充上半截提亮）+ 阶段名 + 明细 + 底部计数/时间/快捷键 |

**没有抄皮肤位图**（§5）：`skin\Win7_Aero\*.png` 一张都没用，全部按上面的数值画矢量。

#### 诚实交代：取样失败的那一步

本来还想在客机里直接跑 `TrueTransparency.exe` 抓一张真窗口的边框来对表，试了三次
都没成：`runProgramInGuest` 不加 `-interactive` 会落进 Session 0（窗口在桌面外，
枚举窗口时看不到），加了又要求「用户已交互登录」；等拿到交互会话、窗口真的起来了
（`WindowsForms10.Window... | TrueTrans Sample | 539,239 640x400`），屏幕上的标题栏
仍是 Win10 原生那条——它在 Win10 上没接管（这工具本职是给「没有 DWM 合成」的窗体
补 Aero 外观）。所以最终数值全部取自它自己的 `skin.ini` / png 头，而不是我编的。

#### 验收

```
tools/verify_deploy_spec.py --module trueTrans（进 CI）10 项：
  是小窗不是全屏页（640x420）/ 四周 1px 外框 / 标题栏上浅下深且两端对 / 正文浅玻璃白
  / 三个按钮都在右上且比标题栏深一档 / 正文有进度条且位置与填充色对 / 正文有文字
单测：新增「Aero 模块是个有边框的小窗」一例（windowRect 居中且小于屏幕、标题栏/正文色向、
      三个按钮、外框）；「有背景时不许铺满屏实底」那一组把 trueTrans 移出（它是窗不是页），
      改成 grid/colorBar/image 三个页级模块一起验
```

### 11.39 「1:1」到底差在哪：拿真机帧逐像素比出来的三处

模块3/4 上一版是按锚点验收的 —— 位置对了就算过。用户说「没有 1:1」，
于是补了一层**逐像素比**（`tools/sc_frame_diff.py`），把真机帧和我们同分辨率、
同进度的渲染叠起来算平均通道差。第一次比出来 **142.8**（满屏黑底），
现在 **3.5 / 3.8**。差的三处根因都不是「某个像素没对齐」：

#### 1. 页面根本没有 SC 那层渐变底（占误差的绝大部分）

`paintBackground()` 原来铺的是一块 `RGB(24,32,44)`，而 SC 部署页底下是
`ScDeployBG` 画的**蓝径向渐变**（中心 `(12,163,245)` → 四角 `(0,43,83)`）。
模块3/4 的量值全是在这层渐变上量出来的，底不对，颜色当然不像。

而且架构上还有个洞：**四个模块都不调 `background->paint()`**，
所以「没有背景图」时页面什么都不铺 —— 渲染出来是全黑（这也是第一版 diff 均值 142 的原因）。
现在 `GraphProgressPage::paint()` 先 `paintBackground()` 再交给模块。

渐变实现方式：不猜径向公式（我按径向拟合过一版，底部行偏暗 10~20），
而是**在真机帧上量一张 9×9 格点表**，中间双线性插值。误差立刻从 13.6 降到 3.5。

#### 2. 模块4 的底栏与圆点是半透明的（alpha 62.5%）

同一块底色的颜色随 x 变化：`(2,96,180)` → `(2,105,195)`。这是叠在渐变上的表现。
用两点联立 `F = a*C + (1-a)*B` 解出 `a ≈ 0.625`，源色：

| 元素 | 源色 | 叠出来的实测值 |
|---|---|---|
| 已完成段 | `(3,119,224)` | `(1,104,193)` |
| 未完成段 | `(52,61,70)` | `(32,57,80)` |
| 已完成圆 | `(1,91,173)` | `(1,94,177)` |
| 未开始圆 | `(138,158,172)` | `(99,121,139)` |
| 当前圆 | 纯白（不透明，255 叠不出来） | `(255,255,255)` |

实现上加了 `blendRectColor` / `blendCircleColor`（DIB + 手算混合，不引 gmsimg32）。
**一处必须踩对的细节**：已填段与未填段是**互不重叠**的两块区域，各自只叠一次背景。
先叠整条再拿填充盖上去会二次合成 —— 那样填出来是 `(14,100,177)`，真机是 `(2,105,195)`。

#### 3. 模块4 的填充跟的是「阶段」，不是百分比

实测第 3 段时填到 73.1%（= 下一圆点 1293 − 半径 14 − 23），第 4 段满宽。
按 `percent` 线性推进的话，60% 时填 60%，比真机短一截。

#### 还剩下的差异（诚实说）

| 差异 | 量级 | 说明 |
|---|---|---|
| 圆点前后各 ~5px 的竖向缝隙 | 6px×13px×4 处 | SC 的皮肤在这些位置留了缝，我们没做（视觉上几乎看不出） |
| 字体抗锯齿 | 单像素级 | 我们用的是微软雅黑，SC 用它自己的字体；墨高已经按真机对齐（标签 8~9px、右侧两行 12px、中央字 25~26px） |
| 中央状态文案 | — | 我们显示当前阶段名（「部署前」），SC 那一刻是「准备就绪」；文案来自运行期状态，不是模块画错 |

#### 验收

```
tools/sc_frame_diff.py（本地，不进 CI —— 帧不在仓库里）
  colorBar vs dep_10.png  平均最大通道差 3.5（初版 142.8）
  image    vs f040.png    平均最大通道差 3.8
  grid     vs f109.png    平均最大通道差 4.2
tools/verify_deploy_spec.py 四个模块全 ALL PASSED（底色断言改成「四角与实测渐变一致 ±10」）
单测 381 例 / 30,375 断言；冒烟 403 项 0 失败
```
