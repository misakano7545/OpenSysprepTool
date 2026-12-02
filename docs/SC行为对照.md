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
| 4 | 写应答文件 | `WriteUnattend=正在写入无人值守文件` | `<unattend xmlns="urn:schemas-microsoft-com:unattend">`、`<settings pass="generalize">`、`<settings pass="oobeSystem">`、`Microsoft-Windows-PnpSysprep`、`Microsoft-Windows-UnattendedJoin`、`<SkipMachineOOBE>true`、`<SkipUserOOBE>true`、`<HideWirelessSetupInOOBE>true`、`[GuiUnattended]`、`%SystemDrive%\sysprep\`、`\ScSysprep.xml`、`\Panther\unattend.xml` |
| 5 | 写封装文件 | `Decodesysprep=正在写入封装文件` | `[Sysprep.Decodesysprep] Begin/End/Error`、`TSyspreping` |
| 6 | 清 DllCache | `ClearDllcache=正在清理DllCache目录` | `[Sysprep.ClearDllcache] Begin/End`、`Cb_Dllcache` 对应 `清理DLLcache目录并在部署时还原` |
| 7 | 系统配置 | `Systemsettings=正在进行系统配置` | 见第三节（注册表/网络/GPO/AppAssociations/StartLayout 等 10 个子块） |
| 8 | 执行 sysprep | `RunSysprep=正在系统封装` | NT6：`\System32\sysprep\sysprep.exe /generalize /oobe /quiet /quit /unattend:"`<br>NT5：`sysprep.exe -quiet -mini -nosidgen -reseal -noreboot`（有 SID 则省 `-nosidgen`）<br>结果判定：`\System32\sysprep\Sysprep_succeeded.tag`、`\System32\sysprep\panther\setuperr.log`、`\Panther\unattend.xml` |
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
| 1 | 改 IDE 控制器 | — | ⬜ |
| 2 | 卸载本机驱动 | `core/prepare`（`pnputil` 动作已具备） | 🟡 有动作能力，无"按 HWID 枚举并卸载"工艺 |
| 3 | 改电源模式 | — | ⬜ |
| 4 | 写应答文件 | `core/unattend`（712 行）、`ospt --gen-unattend` | ✅ |
| 5 | 写封装文件 | `core/sysprep` 仅算命令与 4 步计划 | 🟡 未落 sysprep 目录/ScSysprep.xml |
| 6 | 清 DllCache | — | ⬜ |
| 7 | 系统配置 | `core/prepare`（3379 行，registry/command/move/copy/createDir）+ `core/tweaks` | ✅ |
| 8 | 执行 sysprep | `core/sysprep`（557 行，NT6 命令行 + `-reseal` 之类参数由 `buildCommandLine` 拼） | 🟡 只 plan，未 execute |
| 9 | 处理 HAL | — | ⬜ |
| 10 | 加载 SRS | `core/srsinject`（1399 行，模式 A/B）、`ospt --inject-drivers` | ✅ |
| 11 | 调整系统驱动 | `core/dism`（505 行） | 🟡 |
| 12 | 加载部署组件 | `core/deploy`（687 行，跑 runplan）+ `host/ui/deploy_runner` | 🟡 无组件铺设 |
| 13 | 清理临时文件 | `core/prepare` 的"封装清理"组 | ✅ |

### 5.2 部署运行时

| SC 组件 | OpenSysprep | 状态 |
|---|---|---|
| ScDeploy（主程序） | `osptd.exe` + `core/deploy` | 🟡 有骨架 |
| ScTasks（任务执行） | `core/runplan`（1041 行）+ 5 阶段脚本 | ✅ |
| ScProcessBar / ScColourPb / Scpicm / TrueTrans | `host/ui/progress_ui.cpp`、`tmffun.cpp` | 🟡 三选一的皮肤模块未拆 |
| ScDeployBG | `host/ui` 部署背景 | 🟡 |
| ScRestart / ScClosebox / ScSkipWLAN | — | ⬜ |
| SccNet（宽带连接） | `core/netcfg/pppoe.cpp`（224 行） | ✅ |
| NTLDR 接管（NT5） | — | ⬜ 且需评估是否值得做 |
| 语言包/皮肤铺设 | — | ⬜ |

### 5.3 功能面（UI 键 → 实现）

`docs/SC功能对照.md` 已按 205 个资源里的 `[Controls]` 全表逐键标注，本节不重复。
需要指出的三处与本次逆向的新发现：

| 项 | 现状 | 新证据 |
|---|---|---|
| `Cb_Skipoobe`（跳过 OOBE） | `core/unattend` 有 `<SkipMachineOOBE>` | `[S]` 确认 SC 同时写 `<SkipUserOOBE>` 和 `<HideWirelessSetupInOOBE>` |
| `Cb_Dllcache` | ⬜ | `[S]` `[Sysprep.ClearDllcache]` 是独立工序 6，不是优化项 |
| `Cb_ResolutionSos`（黑屏急救） | ⬜ | `[S]` 实现为 `ScRestart` 之外的一个独立 exe + 桌面 `.lnk`，热键 `CTRL+F11` |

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

1. **工序 8 从 plan 变成 execute** —— `core/sysprep` 现在只产命令与计划，
   缺 `CreateProcess` 执行、`Sysprep_succeeded.tag` 结果判定、`setuperr.log` 抓取。
   这是"1:1"里最大的一块，也是唯一会让目标机真的被封装的步骤。
2. **工序 5 + 4 合流** —— 把 `core/unattend` 产出的 xml 落到
   `%SystemDrive%\sysprep\` 与 `\Panther\unattend.xml`，并补 NT5 的 `Sysprep.inf` 分支。
3. **工序 9 处理 HAL** —— 清 4×4 组 `Enum\{ACPI,PCI}_HAL` 键；需在 sysprep 之后、关机之前。
4. **工序 1/3 改 IDE/电源模式** —— 依赖 `Schdc.inf`/`dtecthal.inf` 的离线注入，
   与 `core/srsinject` 的离线 hive 能力同源，可以复用。
5. **工序 2 按 HWID 卸载驱动** —— 先枚举 `Enum` 下非本机 HWID，再 `pnputil /delete-driver`。
6. **工序 6 清 DllCache** —— `Cb_Dllcache` 的"清理并在部署时还原"要两边都做，否则目标机缺文件。
7. **工序 12 部署件铺设** —— `osptd.exe` 铺到目标盘 + 自注册为部署入口（NT6 走 unattend，
   NT5 需评估 NTLDR 接管是否做）。
8. **部署界面模块收敛** —— SC 有 4 套界面 exe，OpenSysprep 现在是一套 `progress_ui`；
   若要 1:1，建议做成同一 exe 的 4 种渲染模式，而不是 4 个进程。
9. **组件级收尾** —— `ScRestart`/`ScClosebox`/`ScSkipWLAN` 三个小件。

---

## 八、还需要实测才能定稿的部分

| 待验 | 怎么验 |
|---|---|
| 工序 1–13 的严格顺序 | 在快照里点"开始封装"，Procmon 抓 `Process Create` + 文件写入时序，与我这份 `[C]` 推断对齐 |
| 工序 4 的 unattend.xml 全文 | 跑一次封装，从 `%SystemDrive%\sysprep\` 取回，逐字段比对 `core/unattend` 的产出 |
| 工序 9 的删除范围 | 抓 sysprep 结束后的 `reg delete` 命令行 |
| `Scset.ini` 里 60 余个字段的真实语义 | 已有全表（`grab.txt`），但 `[VKPBIZBE]` 之外的 `[Deploy]`/`[Sysprep]` 段哪几个真正被读，要逐项开关试验 |

> 上一次动态验证（`[D]`）只跑到主界面，没有点"开始封装"，所以工序 1–13 全未发生。
> 要定稿本文件的第一节，必须再有**一次**带快照的实跑，这是唯一缺口。
