# Changelog

本文件记录每个发布版本的变化。格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，
版本号遵循 `0.MINOR.PATCH`（接口稳定后进 1.0.0）。

## [Unreleased]

### Added

- **冒烟测试补真实输入路径**（不走 dui 门面）：真鼠标消息弹出下拉弹层（ComboWnd）并
  点选第 2 项回写模型、点编辑框建出原生 EditWnd 后 `WM_CHAR` 输入中英文并回写模型且
  光标在末尾、`SetCursorPos` 悬停出 tooltip。
- **TMFFUN 高级设置总窗体迁到 duilib**（740×400，19 个页签、235 个图纸控件）：
  外层仍是带标题栏的原生对话框，客户区换成 `DuiXmlHost` 的 duilib 控件树 ——
  页签头是新增的 `ScTab` 自绘控件（按文字宽度自动换行排两行），页内控件全部是
  `Sc*`（标签/组框/编辑框/复选框/`ScRadio` 手动单选/下拉/`ScList` 列表/只读换行标签）；
  点击、勾选、下拉、编辑、列表右键菜单都经 `DuiPageEvents` 回传，保存/加载/联动逻辑
  原样保留（控件令牌换成 `DuiCtl`，读写换 `dui*` 门面）。新增门面：`duiSetChecked` /
  `duiSetVisible` / `duiComboReset` / `duiComboFind` / `duiListSetData` /
  `duiTranslateMessage`（Esc/Enter/Tab 预翻译）。
  - 修 `DuiXmlHost` 对话框根节点写 `float="true"` 导致 `m_rcItem` 停在 0 的 bug：
    对话框（TSBOX / TAPPMSGFORM / TTLMF / TMFFUN）客户区曾经一片黑、什么都不画；
    改成与页面同样的非 float 根容器
  - 组内控件补上分组框标题带 15px 偏移（与主窗页面同一语义）；`gen_tmffun.py`
    摊平第三级嵌套组（Gb_DM3_Basic → Gb_Hotkeyinfo）时补两层标题带，重新生成
    `tmffun_table.inc`；页内内容起点从 7 改 2，补丁清单最右 4px 不再被裁
  - 新增 `--ui-tmffun-shot <bmp> [页签序号]` 抓图口（置顶显示后截屏），用来肉眼核对
    渲染；冒烟同步断言页签头是 duilib 自绘 `ScTab`、控件是 `Sc*`、隐藏页控件不可见
- **TSBOX / TAPPMSGFORM / TTLMF 对话框内容区迁到 duilib**：新增 `DuiXmlHost`（对话框
  内容子窗口宿主）与 `DuiMarkup`（拼 `<ScDialog>` XML）；外层仍是带标题栏的原生对话框
  （拖动/关闭/模态循环照旧），客户区里两个单选 + 确定 / 两按钮提示框 / 任务表单（标签、
  下拉、阶段按钮、编辑框、状态行）全部换成 `Sc*` 自绘控件，画法复用 `skin.cpp`。
  弹窗冒烟测试（尺寸、按钮坐标、空路径校验、选择结果）同步改走 `duiClick`/`duiSetText`。
  对话框内点确定不再在 duilib 通知栈里同步 `DestroyWindow`（改为延后关窗）。
- **外壳也迁到 duilib**：主窗不再有原生导航按钮 / 窗口按钮 / 页脚 static ——
  外壳宿主窗口铺满 800x540，控件树是 `ScShell`（底色：蓝顶栏 + 过渡带 + 页脚线 +
  品牌区 + 页脚蓝圆徽）+ 5 个 `ScNav` 导航项 + 4 个 `ScNav` 窗口按钮 + `ScLabel`
  版本/版权行，画法全部复用 `skin.cpp`（`paintShellBackground` / `paintNavItem`）。
  外壳与页面两个 duilib 宿主窗口重叠时，`--ui-shot` 按 Z 序从底往上 BitBlt（原先按
  顶到底会把页面盖掉）。外壳像素与迁移前逐页比对 0.000%（`--ui-shot`）。
- **UI 换肤框架改用 duilib（MIT，静态编入）**：按用户 2026-12-24 拍板，宪章 §1 的
  UI 决策从「Win32 + WTL 原生控件」改为 duilib；第三方登记见 `third_party/LICENSES.md`，
  上游源码以 GBK 原样入库（`third_party/duilib/`，`-text -eol` 逐字节保留 + MANIFEST sha256），
  `third_party/duilib/CMakeLists.txt` 单独用 `/source-charset:.936` + C++14 编译（顶层
  `/W4 /WX /utf-8` 不适用）。
  - **七个页面（含运行 / 完成）全部迁到 duilib**：`host/ui/dui_page.cpp` 是唯一的页面
    渲染路径 —— 按 `Page` 模型（DFM 坐标）生成 XML + `Sc*` 自绘控件（DoPaint 复用
    `skin.cpp` 的画法），编辑/复选/单选/下拉/列表/按钮的点选经 `DuiPageEvents` 写回模型
    再走原来的动作与联动；`PagePanel` 只剩「当前页 + 模型绑定」的壳，原生控件那一套
    （CStatic/CEdit/CComboBox/CListView/CProgressBarCtrl 的创建、OnCtlColor、OnDrawItem）
    整块删掉。`--ui-shot` 七张图与迁移前逐页比：差异 0.13%–2.67%（列表表头/字体渲染口径），
    像素验收 37 项与冒烟 403 项全绿。外壳与 TSBOX/TAPPMSGFORM/TTLMF 对话框已另行
    迁到 duilib（见上三条）；所有对话框内容区已是 duilib 自绘，只剩外层标题栏是系统画的
- **SC 配置导入（设置段 + `.sc` 归档）**：`ospt --import-sc <Scset.ini|Scdata.sc> [--out cfg.json]`
  - 新增 `core/scimport`：按 12 月重构源码（`D:\dev\scpt\reconstructed`）的键表把
    `[System]` / `[Deploy]` / `[Sysprep]` / 模块节 / `Tasklist1..5` / `UserList` /
    `TamperingList` / `Locktaskbarlist` 映射到 `osp::config::Config`；GBK/UTF-8 自动解码；
    Delphi 颜色 `$00BBGGRR`/`clWhite` → `#RRGGBB`；`PcnameType` 0/1/2 → random/prefixRandom/fixed。
  - `.sc` 是 Abbrevia `TAbZipper` 带口令 PKZIP（ZipCrypto，口令常量取自 RVA 0x54403c）：
    自己实现 ZipCrypto 解密与中央目录解析，raw DEFLATE 用新引入的 miniz 3.0.2（MIT，
    已登记 `third_party/LICENSES.md`，只编译 `miniz.c` + `miniz_tinfl.c`，关闭压缩部分）。
  - `[VKPBIZBE]`、`Driveinstall`/`Mboxinstall`、`TrueTrans.exe` 属红线/私有负载，导入时丢弃并告警。
- **补丁安装**：`ospt --hotfix <目录> [--image <挂载点>] [--dry-run|--execute] [--restart]`
  - 新增 `core/hotfix`：扫描目录顶层 `.msu`/`.cab`/`.exe`（按名排序），拼
    `dism /online /add-package /packagepath:"…"` 或 `dism /image:"…" /add-package /packagepath:"…"`；
    退出码 0/3010/1641 记为成功，执行后按 SC 文案提示重启（`--restart` 走 `shutdown /r /t 0`）。
  - 默认 dry-run 只打印命令行；`--execute` 自动提权。高级设置「补丁安装」页签接上清单（补丁/大小/状态）、
    浏览目录与「安装(&R)」按钮。
- **任务动态盘符命令 `%SCU%` / `%SCCD%` / `%SCALL%`**：导入时映射成 `usbDrive` / `cdRom` /
  `allDrives`；`runplan` 也直接识别这三种前缀并按驱动器表展开；`systemPath` 下 Run 类型允许
  裸可执行名（如 `cmd /c …`）按 PATH 查找。
- **垃圾清理落点补齐**：`sysprep.cleanTemp`（`Cb_Cleanjunkfiles`）除 Temp 外再清 Recent、
  Office Recent、用户/ProgramData WER、INetCache、终端服务缓存与 NT5 Temporary Internet Files
  （来自 `scpt/modules/cleanup.py` 的字符串表路径）。
- **NT5 `Sysprep.inf` 与命令行补齐**：`buildSysprepInf` 增加 `[UserData]` / `[RegionalSettings]` /
  `[Networking]` / `[Identification]` / 自动登录/时区字段（工序 5 从配置填值）；NT5 上 sysprep
  改用 SC 模板 `-quiet -mini [-nosidgen] -reseal -noreboot`。

### Changed

- **主窗体外观按 SC 实拍对齐**（`host/ui/skin.cpp`、`ui_frame.cpp`、`ui_pages.cpp`）：
  补 `WM_ERASEBKGND` 让真窗口也有蓝顶栏与页脚徽标（此前只有离屏截图有）；
  「系统封装」页的 `高级设置`/`封装后处理`/`开始封装` 改为页面级控件按 DFM 坐标摆
  （之前塞进图纸没有的分组框，落到页面外）；正文/标签统一 `(89,89,89)`，
  复选框/单选框改成灰白细框 + 深灰勾/点，编辑框浅蓝灰边与灰白底，主按钮纯蓝
  （高级设置 4px 圆角），顶栏品牌区与页脚圆徽自绘，快捷键 `&` 不再原样显示。
- **导入补齐（按 12 月重构第 24–28 轮）**：`[VKPBIZBE]` 9 个键经第 27/28 轮溯源全部属 SC 的
  联盟账户/授权材料（`FCTJPTNN` 是绑定联盟账户开关、`IOHKZBPQ` 是联盟计费 ID 的 XOR 串），
  整节逐键告警丢弃；防篡改只认 `[Deploy] Tampering` + `TamperingList`；任务行列语义坐实
  （列 0 四型不再告警「推断」，列 4=`1` 映射 `cleanup=deleteFile`，列 7 为筛选参数）；
  `.sc` 导入覆盖实机 `orig.sc` 的 flag `0x000f` + data descriptor 布局（新增 fixture 钉住）。
- `ospt --help` / `README.md` 命令行表补 `--import-sc` 与 `--hotfix`；`docs/SC功能对照.md`
  新增 §八 记录 12 月重构源码核对结果与剩余缺口；新增验收脚本
  `tests/integration/verify_scimport_hotfix.py` 并接入 CI。

- **部署模块的「量帧 → 出规格 → 验收」流水线**（把人工看图变成可重复的三段）：

  - `tools/sc_frame_measure.py`：输入任意分辨率的 SC 部署帧，输出规格 JSON ——
    进度条位置/厚度/两端颜色、每个文字块的墨迹框、块内「大数字 / 标题 / 副标题」、
    当前段高亮、下划线、中央状态字、右上计时、底色。三个坑写在代码注释里：
    亮蓝渐变背景下不能用「亮 = 有字」、进度条不能按固定 y 找、数字与副标题在 y 上重叠
    所以必须先横切再纵切
  - `docs/sc_specs/grid.json`：模块 1 的实测规格（只存归一化后的数字，不存截图）
  - `tools/verify_deploy_spec.py`：渲染我们的页面，用**同一个算法**量一遍，与规格逐项比比例；
    没有规格的模块显式 SKIPPED，不假装验过。已进 CI
  - `tools/sc_probe_deploy.py` + `tools/sc_guest_driver.ps1`：真机驱动（取证用，不进 CI）。
    已固化：回滚快照/等 guest 就绪/按模块改写 scset.ini/guest 内点击切页签/
    页面内容坐标 = DFM 坐标 + 页控件偏移 107/必须补 `LANGS_SCCHS.bin`/
    确认框 `{ENTER}` 等于取消。带 `--manual-pack` 兜底：人手点「开始封装 + 确定」，
    其余全自动
- **探测前先关掉 guest 的睡眠**（`keep_guest_awake`）：封装要跑一两分钟，等 sysprep 的
  间隙里 guest 会按电源计划自己进 S1，宿主侧的表现是「卡死」——`copyFileFromHostToGuest`
  与 `runProgramInGuest` 全部静默失败（返回码 0 但 guest 里没有文件）。快照还原不带这个
  设置，所以每次探测都在 guest 就绪后重设一遍，并回读交流电源待机超时确认是 0

### Removed

- **删掉模块2（`trueTrans` / Aero 风格）**：它是 SC 的第四格，本质是 2011 年的 32 位钩子
  程序（`TrueTransparency.exe` + `TrueTransparencyHook.dll`），给部署期间别人的窗体套
  Win7 Aero 边框。在 Win10 上钩子 DLL 进不了任何进程——会话 0 直跑、会话 1 用 UserInit
  拉起、钩子后再新建 `cabinetwclass`/Notepad 三种方式都实测过，三个目标进程的模块列表里
  始终没有那个 DLL，标题栏一直是系统原生样式。活体证据取不到，只剩 SC 设置页里一张
  654×295 的缩放预览图，逐像素复刻的代价与收益不成比例。
  连带删除：`module_true_trans.cpp`、生成头 `tt_skin.hpp`、量图工具
  `sc_measure_true_trans.py`、规格 `trueTrans.json`，以及
  `usesGlassFrame` / `wantsFramedWindow` / `windowRect` / `onWindowCreated` 四个只为它存在的
  接口（部署页恢复成固定的全屏窗口）。配置里写 `trueTrans` 现在得到一条明确的拒绝，
  而不是静默回落（`runplan.cpp`）

### Changed

- **补上 SC 部署页那层蓝渐变底（ScDeployBG 的位置），并让模块3/4 与真机逐像素对齐**。
  之前页面铺的是纯 `RGB(24,32,44)`，四个模块又都不调 `background->paint()` —— 没配背景图
  时渲染出来是全黑，这是「不像 SC」的主因。现在页面先铺底再交给模块；底本身不猜径向公式，
  而是从真机帧上量一张 9×9 格点表做双线性插值
- **模块4 的底栏/圆点改成半透明**：解出 alpha≈62.5%，源色见 `docs/sc_specs/image.json`；
  已填段与未填段改为两块互不重叠的区域各自叠一次（否则二次合成会暗一档）；
  填充右端改成跟「阶段」而不是百分比（实测第 3 段 73.1%）
- **模块4 的标签字号按墨高对齐**（8~9px，之前 14pt 画出来 17px，比真机粗一倍）
- **新增 `tools/sc_frame_diff.py`**：真机帧 vs 同分辨率同进度的渲染，逐像素比并出并排图/差分图
- `verify_deploy_spec.py` 的底色断言从「四角同色」改成「四角与实测渐变一致 ±10」，
  并给各模块钉住验收用的进度（47% / 71% / 60%）


- **模块2（Aero 风格 / TrueTrans）按真机证据重做：它不是一个全屏部署页，而是一个有边框的 Aero 玻璃小窗**。
  资源 `FUNZ` 解开是 `TrueTransparency.exe` + hook dll + `skin\Win7_Aero`，`config.ini` 里
  `Skin=Win7_Aero / AeroShake=Yes / AeroSnap=Yes / BlurUpdateInterval=100`；真跑时 `ScDeploy`
  日志写的是 `[Deploy.Modular] C:\Windows\ScData\TrueTrans.exe`，`ScData` 里没有另外三格的 exe。
  实现改成：`wantsFramedWindow()` + 居中 640×420 小窗、`DwmExtendFrameIntoClientArea` +
  `DwmEnableBlurBehindWindow`、自己画 1px 钢青外框与 26px 渐变标题栏、右上三个 26×18 按钮、
  浅玻璃正文里放圆角细进度条与状态文字。皮肤位图一张都没用，数值全部取自 `skin.ini` 与 png 头
- **模块4 的文案按下一段圆点裁剪**：用户把四段文案改长时，文字用 `DT_END_ELLIPSIS`
  截在下一个圆点左侧，不再压到下一段的圆上


- **模块4（图片控件）按 SC 真机部署帧重画**：底部一条满宽圆角带（顶 90.31%、高 3.05%），
  带里四个阶段 = 28px 圆点 + 一句中英双语单行文案（初始化 / 安装 Windows /
  安装应用程序 / 完成安装），三种状态（已完成深蓝+白勾、当前白圆+蓝箭头、未开始灰圆+白箭头）。
  旧实现那套「整屏铺背景图 + 下半压暗 + 标题/阶段/统计三行 + 6px 细条」全部删掉
- **四段步骤文案不再跨模块串味**：`progress_ui` 原来对四个模块都回落到模块1 的
  「开始信息/安装系统/注册组件/完成安装」，实测比图时模块4 的带子里就出现了这四个词 ——
  改成只有 `grid` 回落，模块4 用自己的双语文案


- **模块3（多彩进度条）按 SC 真机部署帧重画**：满宽 1.42% 屏高的细条（上下各 1px
  `#5B5B5B` 描边、轨道 `#5D5D5D`），填充是压在「已填段」里的横向彩虹
  `(254,0,88)→(10,246,138)`，条内带提亮/压暗的竖向装饰；中央「准备就绪」+ 条下两行
  右对齐小字（快捷键提示 / 系统时间+已用时间）。旧实现那套深色底 + 居中粗条 +
  「总进度 x%」+ 统计行全部删掉，模块也不再铺任何底色
- **时间行改成 SC 的样子**：`系统时间:yyyy/M/d hh:mm:ss  已用时间:mm:ss`（带日期、
  系统时间在前、标签后跟冒号）。旧实现只印 `hh:mm:ss` 且顺序相反
- **快捷键提示行不再重复按键名**：`Hotkey1tip` 里本来就带「F1:」前缀，
  旧实现再拼一次会画成「F1:F1任务管理器」


- **模块1（四格进度部署模块）按 SC 真机实测帧重画**：以前是照名字猜的「四格方块逐个填色 +
  `① 部署前` + 右侧大号百分比 + 左下角统计行」，真机完全不是那样。这次在虚拟机里跑完整个
  SC 封装流程（开始封装 → 13 步 → 重启 → 进部署阶段），连帧抓屏后逐像素量出来：

  - 进度条是**一条满宽细条**（顶 92.05%、高 1.74%、无圆角无分格），填充 `#1295F1`、轨道 `#EAEAEA`
    —— 两个值就是 scset.ini 的 `ProBarPositionColor` / `ProBarBackgroundColor`，逐字节一致
  - 「四格」指的是**底部四段文字块**（大数字 + 标题 + 副标题，按 W/4 等距，块左 8.09%W）
  - 当前段靠**整段变高亮色 `#EC6026` + 下方一条 2px 高、8.9% 宽的横线**标记，线会随阶段移动
  - 屏中央有一行状态字（SC 是「准备就绪」），右上角是 mm:ss 计时
  - **模块自身不再铺任何底色**（SC 的渐变底是 ScDeployBG 画的）；没配背景图时这一页就是透明的
  - 删掉旧实现自加的右侧百分比与「完成 x/y 失败 n」统计行 —— SC 的模块1 里没有这两样

  `Scene` 新增 `stageTitles[4]` / `stageTexts[4]` / `curStage` / `centerText`（四段必须全传，
  一屏就画四段）；新增 `tools/verify_grid_module.py` 20 项像素验收（已进 CI）。

### Fixed

- **工序 1「改 IDE 控制器」两处硬伤**（表格里标 ⬜，实际上 §11.19 已写成 ✅ 的等价物有安静失效的路径）：

  - **服务名写死成 Win8+ 那一套**：旧代码只有 `0106→storahci`、`0108→stornvme` 两条。
    但 Win7 的 AHCI 是 `msahci`，没装 NVMe 热修的 Win7 压根没有 `stornvme.sys` ——
    写一条指向不存在服务的 CDD，引导期照样 0x7B，还把原因藏了起来。而最常踩的
    **厂商 RAID（0104）** 旧代码根本没补。现在按映像里真实存在的 `.sys` 生成：
    `0101→pciide`、`0104/0106→storahci|msahci`、`0108→stornvme`；
    `0107/0180` 明确不补并说明依据不足。三种「目标不成立」分开报（无法判断 / 真没有 / 缺一类）
  - **`applyStorageStandard(root)` 的 root 参数被忽略**：算了 `root` 却只用写死本机的
    `cddRoot()`，于是「对离线映像做工序 1」实际写的是跑命令这台机器，映像里一个字没动，
    还报告成功。现在先判目标（本机 / 离线），离线时 `RegLoadKey` 挂 SYSTEM hive，
    按 `Select\Current` 定位真正的 `ControlSet00N`（离线 hive 里 `CurrentControlSet`
    是 REG_LINK，挂载后不解析），写完卸载；**挂不上就失败，绝不回退写本机**
  - `regio::LoadedHive` 加 `loadAt()`：SYSTEM hive 必须挂到 HKLM，原来只会挂 HKU
  - `ospt --stage-check` 新增 `--root <映像 Windows 目录>`，工序 1/3/5/6/9 现在都按它走
    （以前全部被忽略）；工序 1 输出加「目标：写本机 / 写离线映像」一行
  - 新增 `tools/verify_stage1_storage.py`（已进 CI）25 项：Win8+ / Win7 / 只有 NVMe /
    不是系统目录 / 本机五种情形；单测 +3 例

- **OEM 页三个按钮
### Added

- **OEM 页三个按钮：预设品牌标识 / 清除 OEM / 预览**（SC 的 `Lab_OemManufacturerlist` /
  `Cb_OemManufacturerlist` / `Btn_OemClear` / `Btn_OemPreview`）。这一行原来标
  「✅ 预设品牌、⬜ 清除与预览」，逐个查下来三条都不成立：

  - **清除等于空操作**：上一版先 `cfg->oem = {}` 再调 `saveTab`，而 saveTab 会照着还留着
    旧文字的编辑框把值写回去 —— 清完立刻被填回来。改成「清配置 → `loadTabInto` 重装控件」，
    档案目录（工具设置）保留。冒烟改成**真点按钮**再断言配置与控件都空了
  - **预设品牌标识下拉根本没建**（一直在 `excludeControls` 里）。现在读**用户自己的**档案目录
    （`oem.profileDir`，留空则程序目录下的 `Scoem`，与 SC 布局一致）：每子目录一份 nt6.ini/nt5.ini，
    下拉第 0 项「（不预设）」+ 按名排序列出品牌，选中即套用（`CBN_SELCHANGE`）。
    只覆盖档案里有的那几张表，厂商图片/IE/开始菜单不被冲掉；选回「（不预设）」只清记忆键
  - **预览**正文从 `tmffun.cpp` 搬到 `core/oem::buildPreviewText`，界面弹窗与命令行共用一份，
    逐项写出落点（IE 标题→`Main\Window Title`、IE 底部→`Zones\3` 的 `DisplayName`、
    开始菜单五项→CLSID 四处、注册姓名单位→`Windows NT\CurrentVersion`），
    缺菜单名称或动作时提前提示「目标机上这一项不会出现」
  - 新增 `ospt --oem-preview --config <cfg.json>`：弹窗是模态的、脚本点不动，这是它的可验证替身
  - 新增 `tools/verify_oem_panel.py`（已进 CI）24 项；单测 3 例；冒烟加「真点清除」「品牌下拉套用」
    两组断言

- **OEM 页剩下两组：注册姓名/单位、IE 标题与底部、开始菜单五项**（SC 的 `Gb_Sysattribute`
  底部四格 + `Gb_Startmenuattribute` 五格 + `Gb_Supportinfo` 只读框）。三件原来标 ⬜ 的事
  这一轮都查实了：

  - **IE 底部** = `HKCU\...\Internet Settings\Zones\3` 的 `DisplayName` —— IE 状态栏右下角
    那个「Internet」就是它（Scpt `0x8e2fa8` 读）
  - **技术支持信息** = `oeminfo.ini` 的 `[Support Information]` `Line1..N` 的只读展示
    （Scpt `0x8e2e06–0x8e2e48` 那段 TStrings 循环）
  - **开始菜单组**不是快捷方式，是 XP 那个 OEM 链接 CLSID `{2559a1f6-21d7-11d4-bdaf-00c04f60b9f0}`
    （联想 Access ThinkPad / 戴尔 Solution Center 用的同一个机制）：菜单名称→默认值、
    链接说明→`InfoTip`、链接动作→`Instance\InitPropertyBag\Command`、
    右键说明→同处 `Param1`、菜单图标→`%SystemRoot%\system32\OemLink.ico` + `DefaultIcon`。
    证据是 Scpt 的读取（`0x8e2fde–0x8e3081`）与 ScTasks 的写入（`FUNN.exe 0x69b99c`，
    64 位走 `0xF013F` = `KEY_ALL_ACCESS|KEY_WOW64_64KEY`）
  - 注册姓名/单位写 `HKLM\...\Windows NT\CurrentVersion` 的 `RegisteredOwner` /
    `RegisteredOrganization`；与应答文件同源（OEM 页与系统信息页共用一份配置）
  - `MM_Supportinfo` 改成只读多行框：内容由「技术支持/服务电话/服务时间/网址」现算，
    永远是「真的会被写进 oeminfo.ini」的那一份
  - 菜单图标浏览框只列 `*.ico`；预览逐条写出五项各落哪个键
  - `excludeControls` 里四条「不做」的理由全部删除（其中「§7 投放推广入口」这条不成立：
    §7 禁的是静默预置的渠道入口，这里是用户自撰的一条链接，不预置任何 URL）
  - 单测 4 例、verify_prepare 10 项、冒烟 9 个输入框 + 只读框断言

- **厂商图片（SC 的 `Lab_OemLogo` / `Ed_OemLogo`）：做 Win10 以下的支持，控件保留**。
  这一行原来标 ⬜「Win10+ 已弃用 Logo，需先确认落点」—— 落点确实要确认，但不是 Win10 的事：
  Win7/8/8.1 与 XP/2003 上这块图是真显示的。反汇编 Scpt（`0x8bcf40`–`0x8bd078`）确认：

  - **NT6（Vista/7/8/8.1）**：`ForceDirectories(%windir%\Web)` → `CopyFile(用户图 →
    %windir%\Web\Oemlogo.bmp)` → 写 `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\
    OEMInformation` 的 `Logo`（REG_SZ）。「系统属性」读的就是这个值
  - **NT5（XP/2003）**：`%windir%\system32\Oemlogo.bmp` + `%windir%\system32\oeminfo.ini`
    （`[General]` Manufacturer/Model + `[Support Information]` Line1..N）
  - **Win10+**：「设置 → 关于」不显示这块图，SC 写了也不显示 → 明确跳过并说明
  - 之前 `<Logo>` 写的是用户本机路径，到了目标机就是一条指向空处的路 —— 不报错、永远不显示
  - 新增 `oem::planLogo()`（纯计算落点）/ `oem::deployLogo()`（建目录 + 复制 + 读回核对大小 +
    写注册表或 oeminfo.ini）；`pipeline` 在生成应答文件**之前**先铺图，`<Logo>` 用映像内路径，
    铺不成就不写，绝不留悬空路径
  - 注册表显式走 `KEY_WOW64_64KEY`：32 位进程在 64 位系统上会被重定向到 WOW6432Node，
    而系统属性读的是 64 位那份
  - 界面：浏览框只列 `*.bmp`；预览里多三行（落到哪 / 尺寸 / 这一代认不认）
  - 新增 `ospt --oem-logo <图> [--root <目录>] [--os-major N] [--os-minor N] [--write-registry]
    [--registry-key <键>]`：直接看落点，不必整台机器跑一遍封装
  - 新增 `tools/verify_oem_logo.py`（已进 CI）32 项：6.1/6.2/6.3、5.1、10.0、非 BMP、超大图
  - 单测新增 5 例（含真 BMP 铺到位并读回、`oeminfo.ini` 逐节、计划里的 `<Logo>` 不会是本机路径）

- **服务器授权模式（每设备或每用户 / 每服务器 + 同时连接数，SC 的 `Rb_EveryOne` /
  `Rb_EverySer` / `Se_Serconut`）**：之前标 ⬜ 是因为 `prepare.cpp` 里写着「unattend 生成器
  尚未写 Licensing 组件」——方向本身是错的，授权模式从来不在 unattend.xml 里。反汇编
  Scpt 的 Sysprep.inf 生成函数（`0x8ae7ca`–`0x8ae8dd`）确认了真实落点：

  - 它写的是 **Sysprep.inf 的 `[LicenseFilePrintData]`**：`AutoMode=PerServer` +
    `AutoUsers=<同时连接数>`，或 `AutoMode=PerSeat`
  - 只有 **ProductName 含 `2003` 或 `Server`** 时才写这一节（SC 的两条 `Pos`）；XP/7/10 上
    没有「每服务器授权」这回事，SC 也不写
  - `EverySer` 配置值等于 `"1"` 走每服务器，否则每设备或每用户；同时连接数只进 `AutoUsers`
  - 所以它是 **NT5 分支**的事：`[LicenseFilePrintData]` 只有 XP/2003 的 sysprep 认，
    Server 2008+ 要在装好后用 `liccpa.cpl` 改，封装替不了
  - 实现：`sysprep_files::LicenseInfo` + `isServerProductName()` + `buildSysprepInf(hal, license)`；
    工序 5 从配置与 ProductName 取值；写没写、写成什么都会进日志（不许静默跳过）
  - `prepare.cpp` 不再把它列成推迟项，改成一句「由工序 5 写进 Sysprep.inf」或
    「本机不是服务器系统，SC 也不写」
  - 界面：选「每设备或每用户」时「同时连接数」置灰。SC 只给 `Rb_EverySer` 挂了 OnClick，
    点「每设备」时框还亮着；我们两个单选都挂
  - `--stage-check` 新增 `--license-per-seat` / `--license-count N`，并打印本机会不会写这一节
  - 新增单测 3 例（含真写文件再读回）、冒烟 3 项（置灰/可用/再置灰）

- **模块附加开关：安装计时 / 已用时间 / 系统时间 / 快捷键启动（SC 的 `Cb_DM1_Timer` /
  `Cb_DM2usetime` / `Cb_DM2systime` / `Cb_Openhotkey`）**：上一轮标 ⬜ 的理由是「部署页还没画时钟」，
  那句在模块拆开之后就过期了。反汇编 `ScProcessBar`（`FUNP.exe`）与 `Scpicm`（`PUBCF.exe`）后确认：

  - 三个时间开关是**三个互不相干的键**（`InstallTimer` / `OpenUseTime` / `OpenSysTime`），
    两个组件各有一个 `Lab_Time_Text` + `Timer_Timing`，计数逻辑是「秒++，过 59 进位到分」
  - `Cb_DM1_Timer` 显示**裸 `mm:ss`**（模块1页本来就没有前缀），`Cb_DM2usetime` 带 `已用时间`，
    `Cb_DM2systime` 带 `系统时间` + `TimeToStr(Now)`；两个都开时 SC 把它们拼在同一行
  - `Cb_Openhotkey` 后面是 `Gb_Hotkeyinfo` 三格（文字说明 / 快捷键 / 程序），
    快捷键下拉就是 **F1..F12、无修饰键**，部署页顶上画成 `F1:任务管理器 F2:设备管理器 F3:命令提示符`
  - 配置 `deploy.showInstallTimer` / `showSystemTime` / `enableHotkeys` + `hotkeys[3]{tip,key,tool}`，
    一路带到 `runplan.json` 的 `presentation.*` 与部署端 `Plan`
  - 页面：`composeTimeLine()` 一处拼文本（四个模块只负责画）；`Scene.timeLine` / `Scene.hotkeyHint`
    并进底部状态行；快捷键 `RegisterHotKey(…, 0, VK_F1..F12)` → `WM_HOTKEY` → `ShellExecuteW`
    （设备管理器是 `.msc`，`CreateProcess` 拉不起来）
  - 界面：模块2页补齐 39 个控件（快捷键三格 + 已用/系统时间 + 模块2的字体颜色），
    不勾「开启快捷键启动程序功能」时整组是灰的（SC 的 `Cb_OpenhotkeyClick` 就是这个）
  - 新增 `tools/verify_time_and_hotkeys.py`（已进 CI）：比像素证明时间栏真的画出来，
    并且用 `--fire-hotkey` 真触发一次，确认被拉起的程序**真的跑起来了**（标记文件出现）
  - 裸 F 键是全系统独占的，被占用时 `RegisterHotKey` 会失败 —— 不硬抢，也不静默：
    状态行写「F1 未注册（已被其他程序占用）」，预览输出把每格结论打出来

- **四套模块各自的配色与文字设置（SC 的 `Gb_DM1_Fontset` / `Gb_DM1_Probarset` / `Text1~4_DM1_*` /
  `Pbtype_*` / `Pictype*`）**：以前整页标着「不做」，理由是「部署端是命令行没有外壳」——
  那句话在四个呈现模块真拆开之后就过期了。现在每套模块可以有自己的一组颜色与四段文案：

  - 配置 `deploy.moduleStyles[grid|trueTrans|colorBar|image]`：`fontColor` / `fontHotColor` /
    `barColor` / `barHotColor` / `picType` + `stageTitles[4]` / `stageTexts[4]`
    （四段 = 部署前/部署中/注册组件/部署后，SC 的 Text1~4）
  - 计划文件带 `presentation.moduleStyles`，部署端按当前模块取自己那条；
    颜色非法（非 `#RRGGBB`）在生成计划时就拒绝，而不是部署时静默忽略
  - `Pbtype`：`deploy.progressBarStyle` = straight（直角）/ fillet（圆角，真的切角）/
    diy（自定义：`progressBarBgImage` + `progressBarFillImage` 两张图，页面用 GDI+ 解码后交给模块）
  - `Pictype`：`Pictype1_*`（四格图片 5 色）/ `Pictype2_*`（流星进度 5 色）映射成同一组的主色 ——
    SC 是换位图，我们没有那批素材也不从 SC 抠图（§5），所以文案与 id 照抄、实现是矢量色
  - 界面：模块1页 38 个控件（4 组颜色 + 4×2 段文字 + 保存 + 计时）、模块2页 12 个控件
    （进度条样式 + 两张图 + 保存），坐标全部来自 DFM；取色按钮弹 `ChooseColorW` 回填 `#RRGGBB`
  - 新增 `tools/verify_module_styles.py`（已进 CI）：`--preview-presentation` 出 BMP 后**比像素**，
    证明换色/换样式/换文案真的改画面。第一版它是红的 —— 多彩模块填充色写死走彩虹环，
    根本没读 `colors.fill`，这条断言就是为抓这个写的

### Fixed
- **虚拟内存大小（倍数 / 固定值）补齐 SC 的三件事**：之前倍数额是 `int`，`1.5` 会被
  `stoi` 静默截成 `1`；`PagingFiles` 只写一条；也不检查目标分区放不放得下。
  反汇编 `ScDeploy`（`unpack/FUNM.exe` 的 `DiyPageFiles`，0x68656c）后确认：

  - 倍数额走 **StrToFloat**（0x684faf），「物理内存的 1.5 倍」是合法输入 → 配置改成 `double`，
    UI 用 `stod` 解析、回填去掉多余零
  - `lo/hi = Round(物理内存MB × 倍数)`，Delphi 的 Round 是四舍六入五成双 → 用 `std::nearbyint`
    对齐（3071 × 1.5 = 4606.5 → 4606，客机实测就是这个数）
  - `PagingFiles` 写**两条**：系统盘 `C:\pagefile.sys 2 2` 存根 + 目标盘条目。
    存根不是装饰 —— 引导卷上没有 pagefile 会让「系统属性」报「没有分页文件」，崩溃转储也无处可写。
    目标盘就是系统盘时只写一条（同一个文件两条是无效配置）
  - 算出来的最大值大于目标分区剩余空间时**告警并跳过**（SC 会静默回退智能选盘；
    用户明确指定的盘被悄悄换掉比报错更糟，所以这里只告警）。`Options::pageFileFreeMb` 可注入，
    单测断言与机器剩余空间无关

  客机（Win10 22H2，3071 MB）：倍数 1.5/3 → `C:\pagefile.sys 4606 9213`；固定 2048/4096 → 对应值；
  固定 10240/30720 → 不写并输出「剩余 16041 MB，而最大值要 30720 MB」。
  单测 353 例 / 30,062 断言；TMFFUN 页签冒烟新增「打 1.5 必须存成 1.5」。

- **「同步封装前 IE 主页」不再降级为告警 —— 那条「Win10+ 拒绝写入 ACL」的结论是误判**：
  实测 Win10 22H2 与 Win11 上，`HKLM\SOFTWARE\Microsoft\Internet Explorer\Main`、
  已登录用户的 `HKCU\...\Internet Explorer\Main`、以及 `Default\NTUSER.DAT` 里的同一键，
  **都没有**拒绝写入的 ACE（Administrators 与 SYSTEM 都是 FullControl）。
  `reg add` 三个位置全部返回「操作成功完成」，读回来也对得上。
  所以上一版写在这里的「写不进只告警」被当成正常结果接受，其实是把误判固化进了验收脚本。

  真正会失败的是另一件事：`--prepare` 常以 SYSTEM 身份跑，那时 `HKCU` 是 SYSTEM 的 hive，
  里面没有 IE 的 `Main` 键，于是旧代码报「读不到当前用户的主页」直接跳过整项。
  现在主页来源按 `optimization.ieHomePage` → 当前 HKCU → **HKLM 机器默认**三级取，
  并把「来源」写进动作说明。

  落点同时从 1 个补到 3 个：默认用户配置单元 + `HKLM` 的 `Start Page` +
  `HKLM` 的 `Default_Page_URL`。后两个在 `--prepare --execute` 里就落地，
  即使离线 hive 被占用也不影响主页同步（`tolerateFailure` 现在只为这个情形留着）。
  `tests/tools/verify_hive.ps1` 的判定从「写入成功**或**告警」改成「三个落点都要真的写、
  HKLM 读回来是配置的网址、跑完把本机 HKLM 原样还原」，客机 11 项全 PASS。

### Changed

- **`--checkup` 默认自动提权，提不上去就降级并说明**：体检里有三项读的是 ACL 只给
  SYSTEM 的东西（计划任务库 → 启动项_计划任务、`SecurePipeServers\\winreg` → 禁止远程
  修改注册表、卷脏位 → 系统卷脏位）。不提权时它们一律「无法判定」，等于三分之一没查。
  实测：非提权 3 项未判定 → 提权后 3 项全部有结论（宿主与 Win10 客机都验过）。
  提不上去（UAC 被拒 / 非交互会话）不再整条命令失败，改为降级继续并在报告末尾写
  「本次以普通权限运行：N 项需要管理员……」；新增 `--no-elevate` 只跳过重启提权。
  界面（无参数 / `--ui`）本来就自动提权，这一条只补齐只读入口的缺口。

  CI 与验收脚本里的 `--checkup` 统一加 `--no-elevate`：提权进程写出的 JSON 属主是管理员，
  非提权脚本读它会 PermissionError（本轮在 verify_tweaks 上实测踩到，修了三处调用）。
  `verify_elevation.py` 增加「体检默认提权」一节（未提权要如实报 + 提权后三项全判定）。

- **执行顺序按 SC 反汇编钉死：工序 2 在 sysprep 之后，9 在 10/11 之后**：
  以前编排器按工序号 1..13 跑，文档也写着「按工序号顺序、实测可跑通」。
  现在从 `Scpt_unpacked.exe` 里把 `[Sysprep.*]` 各节的唯一引用点按地址排出来
  （全在 0x8b3c10 起的同一函数体，只有向前跳转与统一错误出口），得到真实顺序：
  `1 → 3 → 4 → 5 → 6 → 7 → 8 → 2 → 10 → 11 → 9 → 12 → 13`。
  新增 `pipeline::executionOrder()`，`run()` 按它推进；工序表仍按 1..13 显示，
  文本报告多一行「执行顺序」，JSON 多 `executionOrder`。

- **工序 11 改成 MS SRS（修正上一版把 `-ms` 算进工序 10 的错误）**：实际 `-ms` 的调用点
  读的配置键是 `LoadmsDrivers`，那正是工序 11 的词；工序 10 的开关是 `LoadsrsDrivers`，
  传的是 `-winxpx86`。现在工序 10 只装厂商 SRS，工序 11 先 `Set::MsSrs`（srs/MS）
  再 `Set::SystemDrivers`（vmd/ 的 INF，本工具额外加的）。新增单测两条：
  `executionOrder()` 恰好是那一串且 13 个 id 一个不少；工序 10 的说明不许出现 `MS SRS`。
  附带一条没做成的动态验证：本想先在 guest 里写测试 CDD 再 `/generalize`，看它会不会被清掉；
  实测 `sysprep /generalize /oobe /quiet /quit` 11 秒退出、退出码 0、无 tag，
  `GeneralizationState=0x7`（已封装过）——这台母盘本身就不能再封，实验需要一张未封装的安装。

- **srs/ 按 SC 的做法拆成「厂商 SRS」与「MS SRS」两个包**：以前 `srs/` 是一棵整树，
  工序 10 会把 `srs/MS` 一起带上（文档里也写着这是「一处如实的差异」）。
  SC 的 `ScSRS.exe`（资源 `FUNK`）里其实是**两套内嵌数据**：`SRS` 与 `MS SRS`，
  靠 `/ms` 开关分开解；`Scpt_unpacked.exe` 又把它打在 `[Sysprep.LoadsrsDrivers] -ms|`
  这行日志里 —— 说明 MS 那一趟就在工序 10。
  现在：`Set` 多一档 `MsSrs`，`srsinject::plan` 支持跳过子目录，工序 10 跑两趟
  （厂商 → MS）各自出结论与计数；工序 11 不再补 `srs/MS`，只装 `vmd/`；
  `ospt --adjust-drivers --set` 增加 `ms`。
  MS 那套 18 个 `.sys` 实测全是 i386（逐个读 PE 头），x64 目标标「不装」而不是失败。
  实机（真实驱动包，`--dry-run` / x86）：厂商 15 包 / 33 sys / 34 服务 / 848 CDD；
  MS 1 包 / 18 sys / 47 服务 / 647 CDD；`--set system` 的 srs 计数归零。

- **静默重启改为强制关闭挡路的程序**（ScClosebox 的机制等价）：原来一律传
  `bForceAppsClosed=FALSE`，一个「是否保存」的对话框就能把无人值守的部署卡在重启前。
  现在静默模式传 `TRUE`，倒计时模式仍传 `FALSE`（那是留给用户取消的机会）。
  同时查清 ScRestart / ScClosebox / ScSkipWLAN 三个小件的身份、调用契约与机制：
  ScRestart 已由 `state.json` 续跑覆盖；ScSkipWLAN 实测只做「关窗口/杀进程」，
  我们已有 `<HideWirelessSetupInOOBE>true>` 这条声明式做法，不补侵入式工具。
  依据见 docs/SC行为对照.md §11.18。

- **ScDeployBG 的等价实现：背景改成页面级图层 + 按 OEM 品牌选部署图**：
  原来只有 image 模块铺背景，grid/trueTrans/colorBar 三条直接忽略 —— 选了图也没人看。
  现在 `paint()` 先铺背景再交给模块，模块按 `scene.hasBackground` 跳过自己的全屏实底；
  多图模式先找 `<目录>\<品牌>\` 再退回目录本身，品牌判定照搬 ScDeployBG 里那张
  48 条 OEM 串表（`core/oem::classifyBrand`）。压暗改用 1×N 的 32 位 DIB + `AlphaBlend`
  （msimg32，Win2000 起自带）：`FillRect` 没有 alpha，实心暗带会把图整片盖成纯色。
  实机：`vmware\green.bmp` 被挑中（品牌输出 vmware），三个原本忽略背景的模块顶部像素
  都变成了图片色；新增 5 例单测。

- **四个部署呈现模块真的拆开（对标 ScProcessBar / ScColourPb / Scpicm / TrueTrans）**：
  之前 `presentation.module` 的四取值共用一套布局、只换进度条画法，等于一个模块。
  现在 `core/presentation/` 下是接口 + 四个实现，各自决定版面（进度区 110px/20px/56px/6px、
  落点 40%/52%/44%/86%）、配色、窗口样式（只有 TrueTrans 用 DWM 玻璃）。
  新增 8 例单测：版面矩形两两不同 + 离屏逐像素断言（四格 0/2/4 格、多彩色相走向、
  Aero 高光、图片模块有无图的两种情况）。实机四个模块各出一张 1718x918 截图，
  6 对画面全不同；顺手修掉看截图才发现的「总进度被右缘裁掉」与「标题重影」。

- **对标 ScDeploy 主程序：部署三段文案、部署分辨率、部署后重启**：
  配置新增 `stage*` 六段文字、`showElapsed`、`rebootAfterDeploy/rebootSilent/rebootSeconds`，
  随 `runplan.json` 的 `presentation.stages` 下发；部署页按阶段显示对应文案。
  `deploy::applyResolution()` 真的改显示模式并回读校验（失败只告警，Session 0 里必失败但要继续跑），
  另加 `osptd --probe-display [WxH]` 做诊断，实测 1718x918 → 1280x720 → 复原。
  部署成功后按计划静默或倒计时重启（`shutdown /a` 可取消，实测 ABORT=0）。

- **部署入口登记与断点续跑（SC 的 `ScTasks.exe /Reg` 与 `ScRestart.exe` 的等价物）**：
  `osptd --register` 在 specialize 阶段登记「登录时以 SYSTEM 运行」的计划任务（建完
  立刻 `/query` 核实），`--unregister` 在部署跑完后自动撤销；`<计划目录>\state.json`
  按任务粒度记账，`--resume` 跳过已完成的任务，阶段标记 `restartAfter` 时 `--allow-reboot`
  真重启、重启后从下一阶段继续。账本坏了直接报错停下，不猜「做到哪了」；
  `Global\OpenSysprepDeployRun` 互斥量保证两个入口同时被拉起时只有一个真的跑。
  实机实测（Win10 22H2）：登记 → 阶段间重启 → 登录后自动续跑 → 自动撤销，四步全通。
  同时查清 `Dcinst.exe` / `Mbinst.exe` 是「驱动总裁 / 软件魔盒」的捆绑在线安装器，
  按宪章 §7 不实现（依据是两者的 `VS_VERSION_INFO`）。

- **工序 8 执行通道补证据与防伪判定**：`core/sysprep::run()` 本来就调得动 sysprep.exe，
  这次补的是「结论能不能被信任」。判定只有一条 —— 退出码 0 **且**
  `Sysprep_succeeded.tag` 存在。启动前先删上一轮遗留的 tag（留着它，本轮失败也会被
  读成成功，那是伪造结果），删不掉就拒绝执行；新增 `elapsedMs`（SC 实测 113 秒，本机
  105 秒）、`setupact.log` 末 30 行（`setuperr.log` 多数失败里是空的）、`run()` 的
  `systemRoot` 覆盖参数。单测新增 `tests/unit/fake_sysprep.cpp`（CMake 单独产出，
  只读环境变量）与 6 例判定用例——这条判定以前只能靠真封一次机来验。

- **`3010`（成功但需重启）被当成失败，让工序 2 半途而废**：`pnputil /delete-driver` 在
  设备还在用时返回 3010，包其实已经删掉，但按「非 0 即失败」处理会让整份计划停在这里，
  后面的驱动包一个都不删（实测：6 个包里只删了 5 个就 RESULT: FAILED）。
  现在 3010 / 1641 记成「成功，但需要重启」，其余非 0 仍然失败
- **报告把 in-box 的 `InfPath` 当成第三方包**：`input.inf` / `machine.inf` / `disk.inf`
  被列成「第三方驱动包」，一台干净机器刷出 41 条假包。现在只有 `oem*.inf` 算包
- **工序 11 第一版把 32 位驱动塞进 64 位系统，直接把母盘封成起不来**：`srs/` 下 51 个
  `.sys` 的 PE 头 Machine 全是 `0x014c`（i386），复制进 `System32\drivers` 并注册成
  boot-start 服务后，重启停在 `0xc0000359`（`STATUS_INVALID_IMAGE_WIN_32`），
  屏幕点名 `\Windows\system32\drivers\nvgts.sys`。现在按 PE 头过滤架构（不符的不复制、
  不注册、连它的服务键与 CDD 一并跳过），并且**不再覆盖已存在的服务键**
  （ACPI / isapnp / pciide 这些 in-box 服务被换成 XP 时代参数是另一条封坏路径），
  指向不存在服务的悬空 CDD 也一并丢弃
- **「开启 Administrator」原来在封装前执行，等于白做**：实测
  `net user Administrator /active:yes` 确实能启用账户（`帐户启用 No → Yes`），
  但 `sysprep /generalize` 跑完又变回 **No** —— 通用化会把它禁回去。
  原来这一步挂在「封装前设置」里，报告显示退出码 0、实际结果被抹掉。
  现在改由应答文件 `specialize` 的 `RunSynchronous` 下发（通用化之后、
  OOBE 之前、每台目标机各跑一次），封装前设置那边改为 `deferred` 并写明原因。
  机制本身确认过：就是改 SAM 里 `...-500` 那个内置账户的禁用位，不新建账户

### Added

- **系统优化项补到 SC 全表的 33 条 —— 六条「命名记录」的值从写入函数里读出来**：
  上一版把表写成「27 条普通记录 + 6 条只有文案没记录」。后半句是误判：SC 的记录除了
  `reg|2|` / `reg|3|` 这种第二段是寄存器号的，还有六条第二段是**名字**的命名记录
  （`reg|aero` / `reg|DoReport` / `reg|Netfast` / `reg|PMTU` / `reg|Netcmd` / `reg|sdmsg`），
  一条记录写多个值，值在写入函数里以立即数形式给出（`push 2` 就是 `VisualFXSetting=2`）。
  33 条记录展开成 **45 个注册表值**；`Tweak` 因此从「一个值」改成 `std::vector<ValueEntry>`，
  `--prepare` 展开成多条动作（id 带 `[i]` 后缀，回滚账本才分得清）。
  体检判据按 SC 的检查代码：一条记录的所有值都对齐才算「已优化」。

  为什么以前读不出来：主程序是易语言编译的，字符串引用是 `mov edx, 0x92xxxx`
  （32 位立即数）而不是 `lea rcx,[rip+disp]`，按 `lea` 扫一律扫空，看起来就像没引用。

  顺带修掉两处：

  - **`disablecad` 改到 HKLM**。记录是 `reg|3`，SC 的体检函数也用 `0x80000002`（HKLM）。
    以前按直觉写成 HKCU，体检与修复会一起错 —— 两边同时错就永远看不出问题。
  - **语言键按 SC 代码里的配对，不按语义**：`disablecad→optimize_Cmsgsd`、
    `NoSimpleNetIDList→optimize_RefreshFile`、`NoLowDiskSpaceChecks→optimize_diskrw`、
    `DesktopProcess→optimize_Process`、`AutoRestartShell→optimize_AutoRefresh`、
    `WaitToKillAppTimeout→optimize_Toolwkilltime`。标题仍写这条记录实际做了什么。

  另外补上只出现在 SC 第二份记录副本里的 `optimize_Boot`、`optimize_RefreshFile` 两条
  （漏掉体检会少报两项）。现在 34 个 `optimize_*` 语言键全部能对上记录，
  `tweaks::unresolvedLabels()` 返回空。新增 `tests/unit/test_tweaks.cpp`（9 例）。

- **「同步封装前 IE 收藏夹数据」补上真正的数据搬运**：以前只往默认用户 hive 写一个新的
  `Favorites` 路径，新用户进桌面是个**空收藏夹** —— 位置变了、内容没跟过去。
  现在多一条 `optimization.moveFavorites.data`（`CopyTree`，同名文件不覆盖），
  把封装前的收藏夹树复制到新位置；新增配置 `optimization.favoritesSource` 指定来源
  （空则取 `<USERPROFILE>\Favorites`）—— 以 SYSTEM 跑时 `%USERPROFILE%` 是
  `systemprofile`、没有收藏夹，必须能显式指定来源。源目录不存在时只改路径并如实告警。

- **`C:\Users\Public\Favorites` 这条落点排除，并改成明确告警**：实测 Win10 22H2 上
  这个目录**默认不存在**，`HKLM\...\Shell Folders` / `User Shell Folders` 都没有
  `CommonFavorites` 值，`SHGetFolderPathW(CSIDL_COMMON_FAVORITES)` 返回
  `ERROR_FILE_NOT_FOUND`；微软 2009 年的 Old New Thing 说明公共收藏夹「从来没接上」。
  也就是说写进去能成功、但 IE 一条都不显示 —— 比报错更坑。现在配到这个位置会出
  「公共/所有用户位置」告警（见 §11.25）。

- **启动项_文件（SC 的 `Osstartrun_Path`）补成真正的体检项**：以前只把条目收进
  `startupItems`，报告里没有对应的 Check —— 界面上看不到这一行，等于 SC 的三栏只做了两栏。
  现在扫全 SC 的落点：`Run` / `RunOnce` / `Policies\Explorer\Run(Once)` 四个键 × 两个 hive
  × 两个 WOW64 视图，加两个启动文件夹（`Shell Folders` 的 `Startup` 与 `Common Startup`，
  旧实现只读了当前用户那个、并把 `%ProgramData%` 路径硬拼进来）。
  结论 `启动项_文件：N 项（注册表 M 项、启动文件夹 K 个，其中 D 项已禁用）`。

  - 已禁用（任务管理器关闭、条目仍在 Run 键里）单独数；`StartupApproved` 首字节 `0x03` 才算禁用，
    认不出的取值按启用处理 —— 把真在跑的东西报成「已禁用」更糟
  - 路径定不下来（SYSTEM 身份没有自己的 `Shell Folders`）记成注，不把整项判成「无法判定」；
    只有权限问题才 `evaluated=false`（客机上 SYSTEM 计划任务实测踩过这条）
  - 冒烟新增三条读控件文本的断言：结果表必须出现三栏启动项

- **界面上的「一键修复」与「立即处理」（SC 的 Btn_OsRepair / Btn_Execute）**：
  母盘系统页的封装体检补成 SC 的四态面板（初始 / 正在扫描 / 扫描结果 / 修复完成），
  几何与文案逐条照 DFM 与 `[Scandata]`：`Lab_Scanning`「正在扫描,请稍候...」、
  `Lab_ScanResults` 三条（共发现N个问题需修复 / 各项指标正常 / 部分需手动修复）、
  `Lab_Repairend`「优化完成，已修复N个问题」、`Btn_OsRepair` 110x36 @ 459,3。
  `Btn_Execute` 在 DFM 里没有坐标（SC 是每行动态创建的按钮），改成列表「处理」列，
  三态文字就是 `立即处理` / `执行中...` / `执行完成`。

- **`core/repair`：一键修复的判定与执行从 CLI 提到核心层**，`--repair` 与界面共用
  一份实现（`build` / `buildOne` / `execute`）。命令行仍只跑优化项（宪章 §13），
  界面按整份体检结果修，所以「休眠占用」这类 `cmd:` 动作也会被修。
  顺带修掉一个静默漏修：`cmd:powercfg /hibernate off` 此前被当成优化项 id 塞进
  `sysTweaks`，`prepare` 认不出就跳过，等于这项从来没修过。

- 单测 8 例（`test_repair` 6 + `test_ui` 2，共 333 例 / 29,527 断言）；冒烟新增 3 条
  真实窗口断言（结果面板切换、Btn_OsRepair 接线、列表处理列 NM_CLICK），
  397 项检查全过。客机实机 26 项修复 + 26 条回滚 + 十张截图。

- **工序 1/3/6/9 的等价实现（`core/gates`）+ 工序 5 的封装文件就位（`core/sysprep_files`）**：
  这五步以前只有「跳过 + 一句理由」，看不出工具替 SC 承担了什么。现在各自有真动作、
  读回与一句话结论，并用 `ospt --stage-check` 能单独取证（不执行 sysprep 也能看）。
  - 工序 1：不改当前存储控制器（NVMe/AHCI 没有 IDE 模式可切，硬切丢盘），改成给临界
    设备库补 `pci#cc_0106`→`storahci`、`pci#cc_0108`→`stornvme` 两条兜底。
  - 工序 3：补 `acpi#*pnp0a03`→`acpi`；NT5 另给 `Sysprep.inf` 写 `UpdateHAL` / `UpdateUPHAL`。
  - 工序 5：核对 `System32\sysprep` 的组件（NT6 只要 `sysprep.exe`），把应答文件随映像
    落一份并读回大小；NT5 分支补写 `Sysprep.inf`。缺组件在这一步就判失败。
  - 工序 6：目录真存在且开了 `--allow-risky-steps` 才清；不存在就报组件存储的账，不动 WinSxS。
  - 工序 9：一个 HAL 键都不删，改成封装后核对「HAL 仍是 ACPI + 设备树问题码没增加」。
  - 三条硬规矩：只增不覆盖（避免 0x7B）、写一个读回一个、不删注册表键。
  - 工序 2 补判定层：删前给设备树拍照（在用设备数 + `CM_PROB_*` 问题码），删后两个方向
    核对 —— 包要真的少、问题码不许变多；变多就判失败（`pnputil` 退出码 0 不代表没删坏）。
  - 实机（Win10 22H2 客机）：三条 CDD 条目写入并读回一致，重启后正常引导，再跑一遍
    显示「已就位 2 条 / 1 条」且不动。新增 15 例单测（321 例 / 29,351 断言）。

- **工序 2「正在卸载驱动」补齐「按 HWID 枚举并卸载」工艺**（`core/drvinv` + 新的 prepare 逻辑）：
  用 SetupAPI 枚举在册设备，从驱动键 `InfPath` 拿到它实际使用的 `oemNN.inf`，与
  `%SystemRoot%\INF\oem*.inf` 的包表合并 —— 单看包表不知道「有没有设备在用」，
  单看设备表会漏掉「装着但当下没设备的包」。三条安全规则：Microsoft 包不卸、
  存储/引导类不卸、boot-start 包不卸。pnputil 语法按系统分代（Win8+ `/delete-driver`，
  Win7 `-f -d`，原来无条件写前者在 Win7 上必失败）。新增只读入口
  `ospt --device-inventory [--json <path>]`
- **工序 10「正在加载磁盘控制器扩展驱动」补齐等价实现**：与工序 11 共用同一套注入引擎，
  由 `drvpack::Set` 区分「装哪一批」—— 工序 10 是厂商存储控制器驱动（`srs/` 或 `srs64/`），
  工序 11 是系统驱动（`vmd/` 标准 INF；x86 再加 `srs/MS` 的 in-box 集合），两套不重叠。
  选包按目标架构与 NT 版本：x64 → `srs64/`；x86（含 NT5）→ `srs/`；x64 无 `srs64/` 时
  退回 `srs/` 并逐个读 PE 头只留 amd64；两个都没有则标 `No Support` 跳过（对应 SC 日志里的
  `No Support |`，不算失败）。`ospt --adjust-drivers --set srs|system|all` 可单独跑任一档。
  实测（干净母盘）：工序 10 铺 srs64 55 文件 / 980 CDD / 29 个 INF，工序 11 只装 vmd 的
  2 个 INF；工序 8/10/11/12/13 全 ok，`ok=true`
- **工序 11 补上 64 位目标的另一半（`srs64`）**：SC 给 x64 准备的 `FUND` 包已解出
  （口令在 `ScSRS.exe` 代码区 `0x204d0a`，38 字符），入库为 `OpenSysprepDriver/srs64/`
  （201 文件 / 20.6 MB：`win7x64srs.reg` + 27 个 DriverStore 包 + 65 个 amd64 驱动）。
  目标 x64 时 `drvpack` 改走这条：包交给 `pnputil /add-driver /install`（`FileRepository`
  的 ACL 只给 SYSTEM，直接拷会被拒），`.sys`/`.dll` 按原布局拷贝，注册表只导 980 条 CDD。
  `Control\Class` 的 2 条 `LowerFilters` 默认不写 —— 过滤驱动要等 PnP 装包后才存在
- **工序 11「正在调整系统驱动」补齐等价实现**（`core/drvpack` + `host/cli_drv.cpp`）：
  把驱动包（OpenSysprepDriver 的 `srs/` 与 `vmd/`）**在线注入运行中的系统** ——
  复制 `.sys`、写 `Services` 与 `CriticalDeviceDatabase`、标准 INF 包走 pnputil，
  写完逐个键读回校验。`sysprep.driverPackPath` 配置或 `--driver-pack <目录>` 指定包；
  也可以单独跑 `ospt --adjust-drivers --pack <目录> --dry-run|--execute`。
  已实测在同一台干净母盘上跑通完整封装（`ok=true`、tag 已生成、工序 12 拉起 osptd 0.1.2）
- **工序 12「正在加载部署组件」补齐等价实现**（`core/runtime/deploy_install.cpp`）：
  SC 铺的是它自家十几个 exe（`ScDeploy.exe` / `ScTasks.exe` / 进度条 / 语言包），
  我们的等价物是 `osptd.exe` + 运行计划 + 一个启动器，铺到
  `C:\Windows\System32\osp\`：
  ```
  osptd.exe            部署运行时
  osp-deploy.cmd       启动器（缺文件时静默 exit 0）
  run\runplan.json     运行计划 + 五个阶段脚本
  ```
  应答文件里加一条 `FirstLogonCommands` 钩子（与 SC 的 `ScTasks.exe /Logon` 同位置），
  指向启动器而不是 osptd 本体 —— 钩子在工序 4 就写进应答文件，组件却是工序 12 才铺；
  封装中途失败时启动器会静默跳过，不会让目标机首次登录弹「找不到文件」
  - **「加载」不等于「拷贝」**：铺完真的跑一次装好的 `osptd.exe --version`，
    退出码非 0 就把工序 12 判失败。只拷文件不算数
  - 新增配置 `deploy.installRuntime`（默认 true，与 SC 一致）；
    关掉它等于封装出没有部署能力的母盘，工序 12 会写明是配置关闭的
  - `ospt --pack --drives <json>` 可注入目标机的盘符表：部署发生在**另一台机器**上，
    用本机枚举的盘符去解析路径，到了目标机可能根本没有那个盘
- **干净母盘上跑通完整封装（工序 4/7/8/12 全部完成）**：`--pack --execute` 一轮里
  sysprep 退出码 0、写出 `Sysprep_succeeded.tag`，随后铺 8 个文件 / 574 KB 到
  `C:\Windows\System32\osp`，拉起校验实测输出 `osptd 0.1.2`。
  报告 `ok=true`，交付的 `Panther\unattend.xml` 里钩子在场

- **闸门工序（1/3/6/9）从「不执行」改成「有依据的判定」**（`core/sysprep/stepprobe.cpp`）：
  这四步以前在工序表里只写一句「高风险改写，默认不执行」，既不说明为什么，
  也不说明这台机器需不需要。现在运行时取证（`ospt --gates`）逐条给结论：
  - **工序 1 改 IDE 控制器**：启动盘是 NVMe（`stornvme`）→ 没有 IDE 模式可切，不适用；
    走 AHCI 时那已是微软标准控制器，改回 legacy IDE 会丢盘
  - **工序 3 改电源模式**：`dtecthal.inf` 只在 XP/2003 存在，Vista 起 HAL 统一为 ACPI，
    没有 Standard PC 模式可切
  - **工序 6 清 DllCache**：`%SystemRoot%\System32\dllcache` 在 Vista+ 不存在（由 WinSxS 取代）；
    目录真存在时（老系统）`--allow-risky-steps` 会真清
  - **工序 9 清 HAL**：管理员身份 `RegDeleteTree` 直接 **GetLastError=5 拒绝访问**；
    改用 SYSTEM 计划任务能删掉，重启后系统照常启动、PnP 自己重建，但 **72 个设备变 Unknown**
    （`ACPI\PNP0xxx` 与 PCI 根端口一片）。两条路都不该走 —— 只取证不执行
  - 新增 `ospt --gates`（只读，命令行与界面共用）与 `--pack --allow-risky-steps`
- **同一套安装第二次 `sysprep /generalize` 必失败（`0x80073cf2`）已复现并定性**：
  第一次通用化会清掉 per-user Appx 状态，第二次就过不了 `RemoveAllApps` 校验。
  「封装过的机器不能再封」是 generalize 的固有行为，不是机器坏了 ——
  `D:\vmhost\Win10\` 那台被封过三次的机器永远修不好就是这个原因。母盘要反复用必须回退快照
- **封装全流程编排：点一次「开始封装」，从体检跑到关机**（`core/pipeline`）：
  SC 的形态是点一下之后 13 道工序自己跑完并关机；在这之前我们只有「调一次
  `sysprep.exe`」，体检、封装前设置、应答文件、结果取证是四件互不相干的事，
  得人工按顺序敲四条命令。新增的一层把这条链串起来，闸门只有三道且都不可绕过：
  体检 critical 项非空 / 封装前设置 blockers 非空 / 应答文件生成失败。
  - **工序 8 之前先把进度写盘**：通用化成功会立刻关机或重启，进程可能没机会返回，
    那一刻的 JSON 就是唯一证据（`--report` 同时用作这一步的落盘位置）
  - **13 步各挂执行器**：2 卸载驱动 / 4 写应答文件 / 7 系统配置 / 8 sysprep /
    13 清理临时文件。改 IDE、改电源模式、清 DllCache、清 HAL 四步属高风险改写，
    即便配置里勾了也一律跳过并写明理由；5/10/11/12 本版本没有等价实现，逐条给出原因
    （不是含糊的「跳过」）
  - **应答文件自动交付**：先写 `%TEMP%\OsptSysprep.xml`（这一份交给 `/unattend:`），
    再复制到 `%Windows%\Panther\unattend.xml`，与 SC 的落盘顺序一致。此前
    `--sysprep` 只在显式传 `--unattend` 时才拼这个参数
  - **界面「开始封装」接真执行**：先跑一遍体检并把阻塞项摊开，再弹二次确认，
    确认后在工作线程里跑（`host/ui/pack_runner.cpp`），状态栏逐步刷「工序 N/13」，
    失败落完成页。冒烟态只记录意图 —— 封装不可逆，绝不能让冒烟点一下就把系统封了
  - **`ospt --pack <cfg.json> [--dry-run|--execute]`**：同一条链的命令行入口
- **VM 里真封成功，带 `/generalize`**（干净母盘实测，2026-12-04 22:41）：
  `ospt --pack ... --execute` 在全新无人值守装的 Win10 Education 22H2 上跑完
  4/7/8/13 四步，命令行与 SC 实测逐项一致
  （`/generalize /oobe /quit /quiet /unattend:"..."`），退出码 0、写出
  `Sysprep_succeeded.tag`、`ImageState=IMAGE_STATE_GENERALIZE_RESEAL_TO_OOBE`、
  `setuperr.log` 为 0 字节、报告 `ok=true`。
  另有一条 `/audit`（不 generalize）的变体在旧 VM 上同样跑通过
- **旧 VM 上 `/generalize` 必失败的原因已查清，与本程序无关**：那台 guest 被 SC 封过三次，
  Administrator 的 per-user Appx 状态目录整块缺失（`%LOCALAPPDATA%\Microsoft\Windows\AppRepository`
  与 `Application Data` 都不存在），`Get-AppxPackage` 报 `0x80070002`，
  sysprep 的 RemoveAllApps 无从下手 → `0x80073cf2`。同一份代码在干净母盘上 `ok=true`。
  顺带纠正一处错判：`AppxAllUserStore\ProvisionedPackages` 这个键在健康系统上同样不存在，
  不能拿它当「预置库空了」的证据（实测 `Get-AppxProvisionedPackage -Online` 报 41 个包）
- **取证通道：sysprep 封印后靠客户机自己 POST 出来**：sysprep 一成功 `vmrun` 的 guest
  操作就全废，`reset hard` 抢救会让 NTFS 回滚掉刚写的证据（实测丢过一次）。
  改成 job 里在 sysprep 之后用 `curl.exe -X POST` 把报告、tag 列表、ImageState、
  交付的应答文件发到宿主接收端，封印不影响这条通道
- **主界面按 SC 活体实测 1:1 还原**：界面参数全部来自虚拟机里
  `EnumChildWindows` 抓到的控件树与逐像素取色，不再照任何参考图发挥。
  实测数据与取证方法落在 `docs/SC行为对照.md` §十，是后续改界面的唯一基准：
  - **顶栏**：y 0..100 平涂 `(26,142,255)`（不是渐变），y 101..129 共 29 行由
    `(202,228,254)` 渐白到纯白 —— 29 行色值逐行照抄成常量表，线性插值会在起点差
    3~5 个色阶。页面容器与分组框都按行取同一份背景，否则那条过渡会被刷成一道白
  - **分组框不是闭合边框**：SC 的 `TMlSkinGroupBox` 只有「左上角灰标题 + 标题右侧一条
    渐隐细线」（1px，框顶 +6，起点 `(86,168,208)` 线性淡出）。此前按标准 fieldset
    画了一圈灰边、标题还高出 9px
  - **导航**：五个 100×78 块，图标 27px 自块顶 +16 起、文字字形落在 +55..+67；
    选中态是竖向渐变（上半截与顶栏同色，y 50 起加亮到 `(85,169,250)`），不是平涂
  - **主按钮**：纯色 `(27,142,255)` 胶囊、无描边无阴影；`Btn_Scan` 纳入主色名单
  - **体检示意图**：换成显示器 + 屏内闪电，按 84×66 设计空间等比缩放
    （此前用 `min(宽,高)` 取方形，把 84×66 挤成 66×66，形状整个变形）
  - **字体回宋体 9pt**：SC 是 Delphi 程序。「系统名称:」在宋体下墨迹 49px、正好装进
    57px 的标签列，微软雅黑下 57px+ 被截成「系统名…」。此前为迁就字体把标签列
    57→74、值列 109→184 加宽，现在坐标全部回到 DFM 原值，
    `verify_ui_layout.py` 的偏离表因此清空
- **应答文件补上 `TimeZone`，跟随本机而不是写死**：SC 在这一项写死
  `China Standard Time`（实测产物逐字如此）。我们改成读本机 `TimeZoneKeyName`
  填进去，配置里给了就按配置写，读不到就整项不写 —— 写死一个厂商所在地的时区，
  对不在那个时区的用户就是错的，而这一项不影响封装能否成功
- **「计划任务」页补齐 SC 上真实存在的九个控件**：8 个独立标签（任务类型:/运行计划:/
  运行方式:/运行等待:/等待时间:/善后处理:/执行路径: + 单位「S」）与「浏览」按钮，
  坐标逐条取自 `TSCMF.json` 的 `MlSkinTabSheet3`。五个阶段按钮也回到 SC 的位置
  （组内 278/377/476/575/675 @ y=267，即容器 `Pl_RunPlan` 的子控件坐标）。
  任务表从 4 列改成 SC 的 7 列（运行计划/任务类型/运行方式/运行等待/善后处理/
  执行路径/参数），`Gb_Tasklist` 的标题按 DFM 置空。此前这九个控件一个都没建，
  页面看着比 SC 空一大截 —— 冒烟测不出这种缺失：它只核对「模型里有的控件摆没摆对」
- **封装态进了体检表**：`sysinfo::setupStateCheck()` 把 ImageState 分档成一条体检项
  （UNDEPLOYABLE → critical / 待 OOBE → warning / 审核模式 → info）。此前它只写在
  `SysprepInfo::note` 里，于是同一台机器上 `--prepare` 拦下了、`--checkup` 却说没阻塞
- **`verify_ui.py` 支持显式 SKIP**：未提权会话下「无参数启动开出主窗口」这条记 SKIP
  并打印原因，不再计失败 —— 根因是 `main()` 的 runas 自我重启让窗口属于另一个进程，
  UIPI 拒绝本脚本发 `WM_CLOSE`，属脚本环境限制，不是产品缺陷

- **独立 AI 验收（第三双眼睛）**：`.github/workflows/review.yml` 在每个 PR 上跑
  `tools/independent_review.py`，判决由一个与实现模型不同族的模型给出，输入是
  `tools/collect_ci_evidence.py` 从 actions API 拉回来的**真实日志原文**，不是自述。
  `Independent Review` 已成为 main 的 required check；判决三档 —— pass 合入 /
  reject 退回 / uncertain 交给人
- **界面补上两处真实入口，并让「点了没反应」的按钮说话**：
  - 「部署过程」页原本只有「部署设置」，下半截整片空白，「开始部署」只存在于
    `工具(T)` 菜单里 —— 普通用户翻完七个页签也找不到怎么开始部署。现在恢复图纸上
    本就存在的 `Gb_DeployModular` 分组，按钮与一行说明（进度落在「运行」「完成」页）就位
  - 「计划任务」页只有「添加」没有删除，加错一行就只能手改 `cfg.json`；而那一行的
    善后处理可以是**删除文件 / 删除目录**，部署时真的会执行。新增 `Btn_DelTask`：
    未选中行时不删任何任务，选中则只删该行
  - 「开始封装」原本只是 `++计数器`，界面毫无反应。现在当场跑一遍 `sysprep::plan()`
    （只读，不启动进程），把阻塞项、提示、完整命令行一起弹出来，命令行自动进剪贴板
  - 「执行」（驱动注入）同样改为回显当前选择（驱动来源 + 目标分区）与可粘贴的
    `--inject-drivers` 命令
- **全页控件悬停提示**：`Field::note` 里写了上百条「这个开关为什么这样做 / 这个按钮
  只暂存意图」的解释，用户此前一个字都看不到。现在每个控件都挂上 tooltip：只读值给
  全文（值列 184px 装不下 `Windows 10 Pro for Workstations`），其余给取值依据。
  文本用 `std::deque` 承载，避免 `TOOLINFO` 存的指针被 `vector` 扩容失效
- **冒烟新增 4 条**：每页「悬停提示已挂载」（读 `TTM_GETTOOLCOUNT` 而不是「代码里
  调过 `TTM_ADDTOOL`」）、「找到『删除选中』按钮」、「未选中行时不删任何任务」、
  「选中最后一行后删掉的正是那一行」。306 项全绿
- **界面几何回归闸门**：`tests/integration/verify_ui_layout.py` 拿上游 DFM 的绝对坐标
  复算坐标表（相对坐标 = 绝对坐标 − 分组框原点、Visible 位、不重不漏、组内不溢出、
  可见控件互不重叠），42 项；`verify_ui_layout_negative.py` 用四个已知事故形状做反例。
  这一条防的正是 2026-10-28 那次「冒烟 266 项全绿但界面整体错乱」
- **矩阵记录改读真实执行证据**：`acceptance-matrix-*` 不再由常量拼出，逐格显示
  「未执行（无真机记录）」；`docs/acceptance/` 下放真机记录与 CI 证据


- **TMFFUN 高级设置总窗体**（`host/ui/tmffun.cpp`，740×400，18 个页签）：SC 的
  「高级设置(&A)」与「OEM设置」两个按钮都开这个窗体
  - 已排七个页签：**转移文档 / 转移收藏夹 / 转移虚拟内存 / 预置IP / 文件锁定 / OEM / 封装高级设置**，坐标来自
    `docs/sc_layout/TMFFUN.json`，由 `tools/gen_tmffun.py` 生成，不手抄
  - **预置IP**：SC 的随机 IP = 三段基址（`Ed_ips`）+ 末段范围（`Ed_Startip`/`Ed_Endip`），
    只换末段；新增对应的三个配置项。早先只能在本机当前 /24 里随机，那是我们的取舍
  - **文件锁定**：防篡改清单（文件 + MD5 + 说明）。添加时真算 MD5，读不到就不加；
    重复添加被拦住；清单非空即打开 `verifyIntegrity`。说明会随计划带到部署端，
    校验失败时先摆说明再附路径与两个摘要
  - 图纸里这一页套着 `Page_Tn` 三层子页，生成器现在只把直接挂在 `Mfpage` 下的当顶层页签
  - **OEM**（24 控件）：厂商名称/型号/网址/服务时间/电话/厂商图片 + 注册姓名/单位 + IE 标题。
    `oem.logo` 写进 unattend 的 `<OEMInformation><Logo>`；`oem.ieTitle` 由 `--prepare`
    写进默认用户配置单元的 IE `Window Title`；预览按钮把将要写入的内容逐条列出来，
    清除按钮只清 OEM 段、不动注册姓名/单位
  - OEM 页有 7 个控件不做并写明原因：「开始菜单信息」整组（往开始菜单拉自定义入口、
    链接动作可指向任意 URL，正是 SC 投推广的位置）、预设品牌下拉（SC 的品牌数据，§5）、
    加载上一次使用的 OEM、IE 底部、技术支持信息多行框（后两项查不到写到哪里，不猜）
  - **封装高级设置**（16 控件）：自动登录开关/密码/次数；部署被劫持「继续/终止」与
    提示开关、提示文案；OEM 智能识别（用 SMBIOS 读到的厂商/型号补空字段，不需要品牌库）
  - 新增 `deploy.hijackShowTip`：关掉时只记录不弹窗，中止原因照给。
    「遇品牌电脑则换壁纸/换部署图」两个开关不做 —— 按品牌换图要先有全套品牌素材（§5）
  - **防篡改清单可删**：右键 →「删除 / 删除所有」，清单清空时 `verifyIntegrity` 自动关掉
    （否则部署端会以「要求校验但列表为空」拒绝执行，等于把自己锁死）
  - **虚拟内存大小可回到系统管理**：再点一次已选中的单选即取消，两个都不选 = 系统管理；
    底部状态行写明当前是哪种。图纸没有第三个单选，这样不加控件也到得了这个状态
  - 「图片部署」页明确不做：它是 SC 图形化部署外壳的皮肤设置，我们的部署端是命令行 +
    进度通道，没有那个外壳，做出来就是存了不生效的设置
  - 其余 12 个页签仍列在页签条上，点进去写明未做的原因（不悄悄抹掉）
  - **「登录」页整页不做**：查清后发现它不是自动登录，而是「登录系统总裁装机联盟」+
    VIP 特权（计费ID、生成授权文件、退出当前用户），属宪章 §7 禁止的联盟账户体系
  - 每页底部「保存(&S)」只提交当前页签，「退出(&E)」关窗；保存前先校验，
    半途失败不会把配置改成「一半新一半旧」
  - **虚拟内存大小**：`pageFileSizeMode` = `system`（`0 0`，系统管理）/
    `multiplier`（物理内存 × 倍数）/ `fixed`（固定 MB）。语言文件证明 SC 确实设大小，
    早先「只搬位置不设大小」的判断是错的，已在代码注释与 `docs/SC窗体对照.md` 里纠正
  - 大小关系反了（最小>最大）、倍数没填、物理内存取不到时不猜值，如实报出并跳过
- **TAPPMSGFORM 提示框**（`showMessageDialog`，480×242）：SC 的所有提示都走这个自绘框，
  而不是系统 MessageBox
  - `Info` 模式：整条宽度一个「确定(&K)」；`Confirm` 模式：「取消(&E)」+「确定(&K)」各占一半
  - 载入/保存失败、无法开始部署、关机重启失败改用它；打开其它配置的「丢弃修改」用双选
  - 标题行 `Lab_little` 在 SC 里是它的品牌名，这里换成 `OpenSysprepTool`（宪章 §5 不搬品牌）
  - 退出时的「是/否/取消」三选保留系统对话框：图纸只有两个按钮，做不出第三键，注释里写明
- **TTLMF 任务对话框**（`host/ui/task_dialog.cpp`，740×400）：SC 的任务不是在「计划任务」页
  上直接填的，而是在这个对话框里编辑
  - 任务类型 / 五个阶段按钮（部署前·部署中·部署后·登录时·桌面后）/ 运行方式 / 运行等待 /
    等待秒数 / 执行路径（下拉+编辑+浏览）/ 执行参数 / 善后处理，坐标逐条来自 DFM
  - 「添 加(&T)」前校验执行路径；失败时把原因写在图纸的 `Lab_run` 状态行，不弹二级对话框
  - 计划任务页的「添加」按钮打开它，页面上那排字段作为对话框初值
  - 图纸里 `Ed_Temp1..4` 与跑到 (5440,371) 的 `Ed_temp` 是 SC 存中间值的隐藏框，不做
- **TSBOX 确认弹窗**（`host/ui/popups.cpp`）：SC 的 300×136 小确认框，两个模式
  - 重启方式：完成页「重启(&R)」先问「静默重启[无界面] / 倒计时重启[有界面]」，
    静默直接 `ExitWindowsEx`，倒计时复用完成页的 10 秒倒数（图纸 `Lab_Countdown` 文案）
  - 宽带创建方式：目标系统页「询问创建宽带连接」勾上后问「静默创建 / 倒计时创建」，
    结果落到 `firstLogon.connectionMode`
  - **文案取自语言文件而非 DFM**：DFM 里宽带页签写成「静默重启」是 SC 的复制粘贴错误，
    运行时被语言文件覆盖成「静默创建」
  - 新增 `sysprep.restartSilent` 记录重启方式；冒烟里强制 dry-run，绝不弹模态框
- **运行页接上真实进度**：`ospt` 现在真的拉起 `osptd` 跑部署，两条进度条与说明文字
  跟着走，结束后自动切到完成页
  - `osptd --progress-json`：一行一个 JSON 事件（phaseStart / taskStart / taskFinish /
    phaseFinish / result），与给人看的控制台输出并行、互不影响
  - `core/deploy_progress`：进度行解析（坏行跳过并计数，不能让界面崩）
  - `host/ui/deploy_runner`：`CreateProcess` + 管道 + 后台线程按行读，回调 PostMessage
    回界面线程再碰控件（Win32 控件不是线程安全的）
  - 完成页按结果二选一显示成功图/成功文案或失败图/失败文案（图纸上它们占同一矩形），
    成功时起 10 秒倒计时
  - **`关机(&T)` / `重启(&R)` 真的生效**：启用 `SE_SHUTDOWN_NAME` 后调 `ExitWindowsEx`；
    失败把 Win32 错误码显示出来，不静默什么都不发生
- `ospt --deploy-smoke-test --plan <run/>`：不点界面也能验整条进度链路（用的是同一份
  `DeployRunner`），CI 里跑 `verify_deploy_progress.py` 21 项
- `docs/SC窗体对照.md`：7 个 DFM 窗体逐项审计 —— 主窗体 11 个页签、5 个弹窗
  （`TSBOX` 静默重启/宽带、`TTLMF` 任务对话框、`TAPPMSGFORM` 提示框、`TSCUBOX`、`TMFFUN`）
  的状态与偏差，明确哪些还没按图纸做

### Fixed

- **`ospt.exe` 在 guest 里根本起不来（「应用程序的并行配置不正确」）**：
  Ninja 生成器下 `/MANIFESTDEPENDENCY` 那串转义字符串的内层引号被原样交给 link.exe，
  生成出 `<assemblyIdentity "type='win32' .../>` 这种非法 XML（`type` 属性名被吃掉、
  前面多一个引号），进程加载时直接被 SxS 拒掉，连 `main` 都进不去。改成清单文件
  `host/ospt.manifest` + `/MANIFESTINPUT`。主机构建下这个坑一直潜伏着，因为 CI 只编译
  不运行产物
- **冒烟测试「控件按图纸坐标摆放」误报 104 项**：核对时只加了分组框原点、漏了标题带
  那 15px，而 `layout()` 是加了的。核对与摆放现在用同一套算法
- **`drawText` 传 `nullptr` 字体时字号不受控**：`SelectObject(nullptr)` 只是返回旧字体，
  DC 上留着的还是 `WM_SETFONT` 那支。标签绘制现在自己兜底用 `uiFont()`
- **组框标题右侧细线画不出来**：用 `MoveToEx`+`LineTo` 画 1px 时起点终点相同，
  GDI 一根线都不画，整条线凭空消失。改成 1×1 实心块
- **`test_ui_layout.cpp` 的 fixture 查找写死「上三级」**：MSBuild 下 ctest 工作目录是
  `build/tests/unit`（对上），Ninja 下是 `build`（对不上），两份 DFM 用例直接 FATAL。
  改为逐级上溯
- **`verify_ui.py` 只认 `build/bin/Release/`**：Ninja 产物在 `build/bin/`，整份脚本
  一上来就红在「ospt.exe 存在」。两种布局都认
- **`verify_ui.py` 的「主窗口可见」偶发红**：拿到 HWND 就立刻问 `IsWindowVisible`，
  而窗口是「先 CreateWindow 再 ShowWindow」，枚举在 CreateWindow 那一刻就命中了。
  改成最多等 5 秒
- **`--sysprep` 的 blockers 与体检重复**：UNDEPLOYABLE 时两处各塞一条，`plan()` 的
  blockers 出现同一个问题两遍。阻塞项收归体检的 `setup-state` 一项，
  `appendSetupStateChecks` 只留说明性提示

- **评审器修掉两处让它误判的毛病**：PR #3 上它明明给出了 `reject` 判决，却因为
  `max_tokens=1200` 把 JSON 截断而落成「输出不可解析」→ uncertain，判决再对也读不出来；
  另外它只看得到 diff，看不到「这些能力是之前哪个提交落地的」，于是把只改文档的 PR
  判成「声称完成却拿不出证据」。现在：`max_tokens` 提到 3000 并在提示里限定条目长度；
  `--context` 收下 base 侧最近 30 个提交；改规则书本身不再硬拦（硬拦会让规则书永远
  改不动），改为在提示里要求逐个判断「加严还是松绑」
- **规则书里的松绑改成机械判定**：硬拦换成能证的规则 —— 规则书文件里**删掉一条
  `check(`/`REQUIRE(`/`assert`、或删掉一个工作流步骤**，一律 reject；其余改动照常
  交给模型。这一条是 PR #5 上评审模型指出「你放宽了闸门」之后补的，
  比原来那句「一律交给人」更严，而且它是可执行的、不是一句态度
- **`tests/integration/verify_review_tooling.py`**：改闸门必须有配套验收（宪章 §9.8），
  这个脚本用 31 条断言覆盖确定性闸门的判决边界、规则书标注、被截断 JSON 的解析行为
  与工作流接线；已接进 CI「评审器自检」步骤
- **评审模型改成跨池候选**：`OSPT_REVIEW_MODEL` 支持逗号分隔，按顺序试，谁活着用谁。
  起因是上游中继 `tw-intl` 池子整段冷却（`HTTP 503 all accounts unavailable
  (cooling/disabled) ... exceeded the quota`），那一次 PR 被卡成 uncertain ——
  判定本身没错（不瞎猜），但一个上游抖动不该让所有 PR 都进不去。全部候选阵亡才判
  uncertain 交给人，且两条负例（单池挂→降级、全挂→exit 2）都在自检里


- **13 条 C4xxx 编译警告清零，并打开 `/WX`**：宪章 M8 矩阵里那句「构建 0 error 0 warning」
  在此之前只是声明 —— CI 日志里实际躺着 13 条（`C4305`/`C4309` 截断、`C4456` 变量遮蔽、
  `C4100` 未引用形参、`C4129` 非法转义），因为工程只有 `/W4` 没有 `/WX`，全绿照发
  - `core/config/ini.cpp` 想查的是 U+FFFD，却写成字符字面量 `'\uFFFD'` → 截断成单字节
    0xFD，语义本身就是空的；改为按 UTF-8 三字节 `EF BF BD` 查
  - `core/prepare/prepare.cpp` 壁纸动作的 `defaultHive` 遮蔽了同函数前面的同名变量，
    改名 `wallpaperHive`；`host/ui/ui_frame.cpp` 的 `RECT rect` 同理改 `controlRect`
  - `deploy/main.cpp` 与 `host/ui/tmffun.cpp` 的未引用形参加 `[[maybe_unused]]`；
    `host/cli_oem.cpp` 的 `profileToJsonText` 删掉从未被用过的 `indent` 形参
  - `tests/unit/test_prepare.cpp` 六处 `"D:\Docs"` 这类单反斜杠路径改为 `"D:\\Docs"`
    （`\D` 是非法转义，值实际被吃成 `DDocs`；两侧用同一个字面量所以测试一直没暴露）
  - 新开关 `OSP_WERROR`（默认 ON）→ `add_compile_options(/WX)`：从此想留一条警告，
    只能显式传 `-DOSP_WERROR=OFF`，这一步会进 diff、会被 review
- **体检验收脚本进流水线**：`tests/integration/verify_checkup.py` 一直在仓库里，但
  `ci.yml` 里 0 次命中 —— M2 的验收只在作者本机跑过一次。CI 新增「系统体检验收」步骤，
  真跑 `ospt --checkup --json` 再用脚本拿 `cmd /c ver` 与 `shutil.disk_usage` 独立对照
- **界面没有视觉样式**（看着「粗糙」的主因）：exe 的 manifest 里没有
  `Microsoft.Windows.Common-Controls` v6 依赖，`InitCommonControlsEx` 只加载到 v5，
  按钮/复选框/页签全是 Win95 立体灰。补依赖后 comctl32 从 WinSxS 加载，并加冒烟断言
  盯住这条退化（坐标断言看不出样式退化）
- **状态栏**：`STATUSCLASSNAME` 不响应 `WM_PRINT`，离屏截图里整条消失；改成
  分隔线 + 左段消息 + 右段当前页三个 Static，两段式
- **标签文字后面有灰底块**：`WM_CTLCOLORSTATIC` 原本返回实色画刷，白底面板上每个标签
  后面压一条灰块；改为透明背景 + `NULL_BRUSH`
- **自绘图片占位是灰方块**：占位底色用了 `COLOR_BTNFACE`，页面是白底；改 `COLOR_WINDOW`
- **控件从没设过字体**：钉死 9pt（微软雅黑 UI → 雅黑 → Segoe UI → 宋体 依次回退，
  按 DPI 折算字号），页签与状态条套同一字体；`runUi` 补 `SetProcessDPIAware`，
  不再被系统按位图拉伸
- **空输入框看不出该填什么**：图纸这些 `Ed_*` 没有配套 `Lab_*`，用提示文字
  （`EM_SETCUEBANNER`）显示字段名，不动任何坐标
- **`Cb_Tampering` 文字被裁切**：我们自己把 Caption 加长成「校验文件防篡改（用户态）」，
  图纸宽 116px 装不下；改回图纸原文，括注移到 `note`
- **母盘系统页补齐图纸控件**：9 组说明标签、`Pic_Scan`、两行说明、`Pan_Line1` 分隔线
  （坐标表 16 → 27 条，合计 123 条）
- **主窗口按客户区 800×540 反推窗口尺寸**（`AdjustWindowRectEx`）：原先直接把 800×540
  当窗口尺寸，客户区只有 784×481，整页被缩到 0.98 倍
- **新增 `--ui-shot <前缀>`**：逐页把窗口画到内存 DIB 存 BMP。桌面常年有置顶窗口挡着
  屏幕截图（实测三种抓屏方式都拿不到本程序画面），自渲染是唯一可靠的版面核对途径。
  它走 `WM_PRINT`，主题样式画不出来 —— 只能核版面/坐标，不能核外观

- **`--gen-unattend` 缺 `generalize` 段**：补 `Microsoft-Windows-PnpSysprep` 的
  `DoNotCleanUpNonPresentDevices=true`；`deploy.skipOobe` 同时写 `SkipMachineOOBE` /
  `SkipUserOOBE`，不再只是遮住 OOBE 页面。`PersistAllDeviceInstalls` 的 SC 映射未确认，暂不写
- **七个页签全部按 SC 的 DFM 坐标摆放**：目标系统、母盘系统、计划任务、部署过程、
  封装过程、运行、完成，共 111 个控件逐控件核对（`GetWindowRect` 与图纸坐标差 ≤2px）
  - 坐标由 `tools/gen_ui_coords.py` 从 `docs/sc_layout/TSCMF.json` 生成成表
    （`host/ui/ui_dfm_coords.inc`），按「页面 / 分组框 / 控件」组织；分组框用绝对矩形，
    组内控件相对分组框（DFM 的语义就是如此）。生成表随仓库提交，构建不依赖 SC 产物
  - 母盘系统页的 5 个替换面板（扫描结果 / 一键修复 / 帮助 / 导入 SRS）在 DFM 里是
    `Visible = False`，现在按图纸默认隐藏——它们占同一矩形，全显示会叠在一起
  - 我方比 SC 多的字段排到图纸下方「扩展区」，页面高度自动加长
- **修掉一个偶发段错误（约每 15~20 次冒烟崩 1 次，与本次改动无关，早已存在）**：
  冒烟测试里 `BM_CLICK` 同步触发按钮动作 → `rebuildPages()` → 把**正在派发消息的
  那个按钮自己** `DestroyWindow` 掉，其窗口过程随后在已释放内存上继续跑。改成
  `PostMessage(WM_APP+13)` 延后重建
  - 另一处同类问题：`const Page& page = frame.pages[i]` 是指向 vector 的引用，
    重建会整体重赋值 → 引用悬空；改为取副本
  - 运行页动画定时器原先每帧遍历 `owner->pages`，同样会踩悬空；改为只认缓存的
    控件句柄，并在面板销毁时清掉定时器
- **运行页 / 完成页改为按 SC 的 DFM 逐控件摆放**：这两页此前用通用的「分组框 + 一行一个
  字段」自动排列，形状与 SC 完全不符 —— SC 是「居中大图 + 居中说明 + 底部双进度条」与
  「居中结果图 + 居中说明 + 完成度条 + 倒计时 + 三个按钮」的固定版面
  - 新增 `tools/dfm_layout.py`：把 SC 的 DFM 解析成 `docs/sc_layout/*.json`（控件名 / 类 /
    Caption / 坐标 / 尺寸），随仓库提交；`test_ui_layout` 逐控件比对，漂了会红
  - 运行页 5 个控件、完成页 8 个控件全部按 DFM 坐标摆放（DPI 无关，按图纸宽度 800 等比缩放）；
    实测矩形与图中坐标误差 ≤ 2px
  - 补上图纸里有而我们缺的：`Pic_RunGif`（自绘转圈）、`PIC_Success` / `PIC_Error`
    （自绘对勾与叉，同一矩形互斥）、`Lab_Countdown` 改用图纸原文（含中文引号）、
    按钮 Caption 补回快捷键标记 `关机(&T)` / `重启(&R)`
  - `Btn_Bugs` 是完成页唯一有意缺项：错误报告要把信息发到 SC 的服务器，宪章 §7 不做
- **主窗口客户区改为 SC 的 DFM 尺寸 800×540**（原 900×640）：取 900 会把图纸绝对坐标的
  页面整体放大 12%，版面比例与 SC 对不上


- **界面整体错乱**（用户报「UI 都乱了」），根因两处，都在生成链上：
  - `tools/dfm_layout.py` 从未解析 DFM 的 `Visible = False`，于是 SC 那些「点按钮才
    切换出来」的堆叠面板（封装体检/扫描结果/一键修复/帮助/导入SRS）五块 572×352
    全部同时显示，叠在同一矩形上
  - `tools/gen_ui_coords.py` 累加父容器偏移时**漏了控件自身的 Left/Top**，组框内的
    控件全部被摆到 (0,0)，所以每组里一堆文字挤在左上角
  两处修好后重新生成 `docs/sc_layout/*.json` 与 `ui_dfm_coords.inc`，控件回到图纸位置
  （例：`Lab_Osnamev` 从 0,0 回到 80,10）
- **分组框的 `Visible` 之前完全没被使用**：现在隐藏分组会连同子控件一起隐藏
- **定宽标签折行压到下一行**：`Lab_*` 是 109px 的定宽标签，长文本（如
  `Windows 10 Enterprise`、`119.8 GB / 150.0 GB`）会折行叠到下一个字段上。
  加 `SS_ENDELLIPSIS` 后超长显示省略号
- **我方扩展字段被推到页面右侧并互相重叠**：它们原本留在各自分组里，布局会再加一次
  组框原点。改为统一放进页面级扩展分组（原点为 0）
- **冒烟会去点隐藏面板里的按钮**：「SRS 执行」这类按钮藏在 `Visible=False` 的面板后面，
  真去点会触发注入流程并把冒烟卡死。现在按模型跳过隐藏控件
- **TMFFUN 的键盘焦点会跳到隐藏页上**：只有单选与清单带 `WS_TABSTOP`，且隐藏页签的
  控件照样是 Tab 停点——按 Tab 焦点走进看不见的控件，等于消失。现在编辑框/下拉/按钮/
  勾选都吃 Tab，切页签时同步摘掉隐藏页的 `WS_TABSTOP`
- **防篡改清单没选中就点「删除」时没有任何反馈**：现在状态行提示「先在清单里选一条再删除」
- **TMFFUN 里所有按钮点了都没反应**（自查发现）：控件都挂在页签内的 STATIC 容器上，
  而按钮/勾选框/单选的 `WM_COMMAND` 只会发给父窗口，消息到容器就被丢掉。
  改为全部挂在对话框上，坐标把页签内容区偏移算进去。冒烟新增一条「真点保存按钮，
  值必须落到配置」，修之前必然失败
- **TMFFUN 页签切换会丢未保存的输入**：`showTab` 每次都从配置重读控件，正在编辑但没点
  「保存」的内容一切页签就没了。改为只在第一次显示时装载，保存过的页签算已装载
- **`check` 类型控件完全没生效**（本次自查发现）：工厂把复选框建成 `STATIC`，
  `BM_GETCHECK` 永远返回 0，勾了等于没勾。改走 `BS_AUTOCHECKBOX`，载入与保存两条分支补齐
- **IE 窗口标题的动作缺闸门**：兄弟动作（文档/收藏夹/壁纸）都先探默认用户配置单元是否存在，
  只有这一处漏了，结果会是「计划里有、执行时才报读不到」。补上探测与告警
- **指定了虚拟内存盘符但仍是「智能转移」时静默忽略**：现在会告警说清为什么没用你选的盘符，
  以及要改哪个开关
- 「智能转移找不到可用分区」的提示原本写「改为系统盘由系统管理大小」，但设了大小模式时
  大小并不是系统管理 —— 改成只说「改为系统盘」

## [0.1.2] - 2026-10-26

### Added

- **M10 OEM 壁纸与部署图片**（`oem.wallpaper` / `oem.deployImage`）：补齐 `SA_Lab_oembgpic`
  「遇品牌电脑则设置相应品牌桌面壁纸」与 `SA_Lab_oemDeploy`「改变部署图片」
  - 壁纸：复制进 `%SystemRoot%\Web\Wallpaper`，再离线写默认用户的
    `Control Panel\Desktop`（`Wallpaper` / `WallpaperStyle=10` / `TileWallpaper=0`），
    新用户登录即生效；沿用 B3 的 `HiveSet` + 写后回读
  - 部署图片：`deploy.backgroundImage` 为空时回落到 `oem.deployImage`；显式指定优先，
    免得品牌图悄悄覆盖用户自己的背景
  - **本仓库不含任何品牌素材**（宪章 §5 / §7）：两个字段都必须由用户给出自己有权使用的图
- **M10 宽带连接**（`Cb_CreateConnection`）：两个模式都按 SC 的语义做
  - 静默创建（`Rb_Silence_nc`）：新建 `ActionKind::PppoeCreate`，把 PPPoE 条目写进
    **默认用户**的电话簿，新用户登录即有该连接、全程无界面
  - 展示创建（`Rb_Show_nc`）：在 unattend 的 `FirstLogonCommands` 里加
    `rasphone.exe -a "<连接名>"`，首次进桌面弹创建向导询问用户
  - **不自己拼 `.pbk` 文本**：rasphone.pbk 的段与键没有公开完整规范，手写「看起来对」
    的文件写错了不报错、只是用户点进去连不上。这里由 `RasSetEntryProperties` 指向临时
    文件生成，再复制到目标位置——格式永远由 Windows 保证
  - 三处实测踩到的坑：`RASDEVINFOW.dwSize` 必须逐个预填，否则报「不正确的结构大小」；
    RAS 自己的 `ERROR_BUFFER_TOO_SMALL` 是 603，被 winerror.h 的同名宏 122 遮蔽，
    改成只认返回的缓冲区大小；`RasSetCredentials` 会返回 0 却没把账号写进指定的 pbk，
    所以写完再读回核对，没落进去就如实告警而不是假装存好了
- **M10 任务栏固定 / 取消固定**（`optimization.lockTaskbarFiles` / `unlockTaskbarFiles`）：新增
  `ActionKind::FileCopy` / `FileDelete`，把用户列出的快捷方式写进**默认用户**的
  `User Pinned\TaskBar`，新用户建配置目录时由系统带过去；取消固定只删同名项
  - **只做机制，不做推广**：SC 用这两个开关推自家快捷方式，属宪章 §7 红线。本实现不预置
    任何条目，清单为空就等于什么都不做，测试里专门钉住「清单只有一个文件 → 计划里也只有一个动作」
- **M10 卸载本机设备驱动**（`sysprep.uninstallDrivers`）：解析 `%SystemRoot%\INF\oem*.inf`
  的 `[Version]` 段找第三方驱动包，生成 `pnputil /delete-driver <inf> /uninstall /force`
  - 为什么不解析 `pnputil /enum-drivers`：那个输出是本地化的（中文「发布名称:」/英文
    "Published Name:"），CI 是 1252 英文系统，靠标签匹配必然在某一侧失灵；`oemNN.inf`
    文件名与 INF 内容语言无关
  - INF 里 `Provider=%ManufacturerName%` 会经 `[Strings]` 展开，否则微软自带包也显示成
    `%ManufacturerName%`，靠它过滤 Microsoft 会失灵
  - **存储类（SCSIAdapter / HDC / Volume / DiskDrive / CDROM / FloppyDisk）强制跳过并告警**：
    删掉之后目标机 0x7B 蓝屏起不来，不能为了「干净」把引导搭进去
  - 驱动包删除标记为不可回滚（删了回不来）
- **M10 部署前闸门**（`core/deploy/preflight.cpp` + `core/crypto/md5.cpp`）：把 SC 部署设置里
  三项「部署时才生效」的开关落到 `osptd`，且一律在**执行任何任务之前**判定
  - 校验文件防篡改（`Cb_Tampering`）：运行计划里带锁定文件清单 + MD5，部署时逐个比对；
    不一致则提示并中止，一个任务都不跑。MD5 按 RFC 1321 自己实现（SC 语言文件写的就是
    「校验被锁定文件的 MD5 值」），并用附录 A.5 的官方向量 + certutil 交叉验证
  - 禁止在虚拟机里部署（`Btn_DisableVmrun`）：CPUID `0x40000000` 叶读 hypervisor 厂商串
    （VMware / VBox / KVM / Microsoft Hv / Xen / Parallels / QEMU），不依赖 WMI
  - 部署主控被劫持（`SA_Rb_hijack_type1/2`）：生成计划时记下 `osptd.exe` 的 MD5，部署时
    比对自身；`terminate` 弹提示并中止，`continue` 只告警（对齐「防流氓封装方式可反劫持」）
  - 干跑只报告不拦截，真实执行才停；「读不到文件」与「被篡改」是两种不同的原因，分别报出
- **M10 自动设置 IP**（`core/netcfg` + `--prepare`）：对齐 SC 的 `Cb_AutoSetip` 三种模式
  —— 固定 IP（`Rb_Setip`）、随机 IP（`Rb_SetRandomip`）、IP 段（`Lab_ips` 起止地址），
  加掩码 / 网关 / 首选与备用 DNS。全部翻成 `netsh interface ipv4` 命令，dry-run 逐字可打印
  - 网卡自动探测：取「已连接且有默认网关」的适配器（`GetAdaptersAddresses`，注意必须带
    `GAA_FLAG_INCLUDE_GATEWAYS`，否则网关字段恒为空）
  - 随机模式没有给网段时，在本机当前地址的同一 /24 里取址（跳过 .0/.255），
    保证网关仍可达；SC 的原始随机算法在产物中看不到，这个取舍已写进注释与对照表
  - **网关与地址不在同一子网时告警**：随机/网段模式很容易撞到，执行完会直接断网
  - 非法 IP、非法掩码、未知模式一律只告警不生成动作，不猜
- **M10 离线 hive：我的文档 / IE 收藏夹转移、IE 主页同步**（``core/regio`` 的
  `LoadedHive` + `ActionKind::HiveSet`）：三项都要写进所有新用户的默认配置
  （`<系统盘>\Users\Default\NTUSER.DAT`），必须 `RegLoadKey` 离线挂载后写、写完卸载
  - 载入前显式启用 `SeRestorePrivilege` / `SeBackupPrivilege` —— 管理员令牌里这两项
    默认是禁用的，不启用会直接 `ERROR_PRIVILEGE_NOT_HELD(1314)`
  - 写入后**回读校验**：`Internet Explorer\Main` 在 Win10/11 上带拒绝写入的 ACL，
    会出现「API 返回成功但值没进去」的静默失败（`reg.exe` 也如此），不校验就等于假装做成了
  - 智能/指定两种目标对齐 SC 的 `Rb_SmartMoveDocuments` / `Rb_DiyMoveDocuments`：
    智能选剩余最大的固定磁盘，条件不成立则不转移
- **M10 系统优化项（SC 优化表 27 条）**（`core/tweaks`）：SC 把优化项存成
  `序号|类型|路径|键名|值` 的记录，这 27 条是从主程序字符串转储里**逐字提取**的，
  不是自己编的。`optimization.sysTweaks` 里填 id 即可由 `--prepare` 落成注册表动作
  （可 dry-run、可回滚）。SC 写死的 `ControlSet001` 统一改成 `CurrentControlSet`，
  否则设置会写进一份没被使用的控制集
- **M10 一键修复**（`ospt --repair`，对应 SC 的 `Btn_OsRepair`）：体检逐条比对优化表 →
  只修体检标了 `autoFix` 的项 → 输出 SC 的文案「优化完成，已修复 N 个问题」→ 写回滚日志。
  需要人工处理的项（杀软、克隆版、BitLocker…）一律不碰；读不到的项（如
  `SecurePipeServers\winreg` 的 ACL 只给 SYSTEM）如实报「无法判定」，不当成已修好
- **M10 OEM 信息识别与 SC 档案导入**（`core/oem`、`core/config/ini.cpp`）：
  `ospt --oem-detect [--skin <品牌目录>] [--lang CHS|EN] [--json <path>]` 读
  `HKLM\HARDWARE\DESCRIPTION\System\BIOS` 的厂商/型号，给了品牌目录就按 SC 的
  `Scoem\<品牌>\nt6.ini` 布局匹配档案；`ospt --import-oem <ini> [--into <cfg.json>]`
  把档案并进配置的 `oem` 段
- 生成的 `unattend.xml` 增加 `<OEMInformation>`（`Manufacturer` / `Model` /
  `SupportHours` / `SupportPhone` / `SupportProvider` / `SupportURL`），落在 `LogonCommands`
  之后、`OOBE` 之前；老字段给 Win7，`SupportProvider` 给 Win10+，一个字段都没有时整段不生成
- `core/config/ini.cpp`：极简 INI 解析器。编码判定顺序 UTF-8 BOM → UTF-16 BOM →
  合法 UTF-8 → ANSI（CP_ACP），**SC 那些 GBK 的 `.ini` 靠这一步才读得对**
- `tests/integration/verify_oem.py`（42 项）、`verify_tweaks.py`（22 项）
- `docs/SC功能对照.md`：以 SC 自己的语言文件为唯一依据的功能对照表，
  本仓库不再收录 SC 没有的功能
- **M10 图形部署页**（`deploy/progress_ui.cpp`）：`osptd` 执行计划时画全屏图形进度页，
  四种模块对齐 SC —— `grid`（四格 + 百分比）、`trueTrans`（Aero 条）、`colorBar`
  （按进度换色的渐变条）、`image`（背景图 + 细进度线）
- 呈现设置由 `--gen-runplan` 写进 `runplan.json` 的 `presentation` 段（模块、背景、标题、
  背景图、切换秒数、分辨率、文字颜色），`osptd` 只读这一份事实来源；非法值（未知模块/
  背景、非 `#RRGGBB`、只给一半分辨率）在生成阶段就拒绝，不静默退回默认
- 全屏分辨率切换（`ChangeDisplaySettings`，退出还原）+ **Ctrl+F11 黑屏急救**
- 图片解码走运行时 `LoadLibrary("gdiplus.dll")`，**不链接 gdiplus**（导入表实测无 gdiplus），
  取不到就退回纯色背景；BMP 还能走 `LoadImage` 兜底
- `osptd --preview-presentation [--plan <run/>] [--seconds <n>] [--screenshot <bmp>]`：
  只画页不执行任务，并把画面存成 24 位 BMP
- `tests/integration/verify_presentation.py`（24 项）：四种模块各画一遍并**读像素**
  断言画面不是单色、异常配置（缺图/坏颜色）不崩、参数校验；无桌面会话显式 SKIP
- `--prepare` 的 deferred 段逐条列出暂不执行的 12 项配置及原因（我的文档转移、IE 主页、
  自动 IP、清理 SRS、卸载驱动、文件防篡改、禁止虚拟机部署等），不静默略过
- **M9 封装前设置**：`core/regio`（注册表 RAII，HKLM / HKCU / HKU\\.DEFAULT，六种值类型，
  HKLM 固定 64 位视图）+ `core/prepare`（配置 → 动作计划 → 执行 → journal → 回滚）
- `ospt --prepare <cfg.json> --dry-run|--execute [--report <json>] [--journal <json>]`：
  把配置里以前只存不做的字段落成 11 个显式动作 —— 关闭小键盘、开启休眠、关闭关机事件
  跟踪（`ShutdownReasonOn` / `ShutdownReasonUI`）、虚拟内存换盘（`PagingFiles` 写成
  `<盘>:\pagefile.sys 0 0`）、同步 IE 收藏夹到默认用户、启用 Administrator、转移桌面
  文件到公共桌面、清空用户/Windows 临时目录、`sfc /purgecache`
- `ospt --rollback <journal.json> --dry-run|--execute`：逆序还原注册表旧值、移回文件、
  删除复制/新建的目录；临时目录清理与 `sfc /purgecache` 标记为不可回滚
- `ospt --prepare-selftest`：只写 `HKCU\Software\OpenSysprepTool\SelfTest`，写入三种
  值类型后回滚并核对，不需要管理员
- `--prepare` 的 deferred 段逐条列出暂不执行的 12 项配置及原因（我的文档转移、IE 主页、
  自动 IP、清理 SRS、卸载驱动、文件防篡改、禁止虚拟机部署等），不静默略过
- `tests/integration/verify_prepare.py`（46 项）：dry-run 零副作用、动作与配置逐条对应、
  推迟项都有原因、坏配置/坏日志退出码、自检、提权会话里真实执行 `closeNumLock` 再用
  `--rollback` 还原
- `tests/unit/test_regio.cpp` / `test_prepare.cpp`（12 个用例 / 136 条断言）
- CI 增加「封装前设置验收」步骤
- `tests/integration/verify_elevation.py`：自动提权闸门 —— 断言两个产品的嵌入清单声明
  `asInvoker`（启动时自检 + runas 重启提权）、`ospt.exe` 是 WINDOWS 子系统、
  `osptd.exe` 是 CONSOLE，子系统版本仍为 6.1；**未提权时产物正常退出（启动了提权副本）**，
  已提权时直接跑通并自述 `elevated=true`
- `tests/tools/run_acceptance_elevated.ps1`：本机验收统一入口，自己拉一个提权会话把全部闸门
  跑一遍（未提权时用 runas 自我重启，只需提权一次）
- `tests/integration/peinfo.py`：闸门共用的极小 PE 读取工具（机器类型、子系统类型与版本、
  嵌入清单里的 `requestedExecutionLevel`、当前会话是否提权），不依赖 Windows SDK 的 mt.exe

### Changed

- `--prepare` / `--rollback` 只有带 `--execute` 才自动提权；`--dry-run`、只打印计划与
  `--prepare-selftest` 都不提权（CI 与非管理员会话可直接跑）
- **`ospt.exe` 改成 GUI 子系统**（`/SUBSYSTEM:WINDOWS,6.01` + `/ENTRY:mainCRTStartup`）：
  正常启动只出现配置界面，不再附带命令行窗口。**`--console` 显式保留/新建命令行窗口**；
  CLI 与冒烟测试的输出在 stdout 不可用时才回落到父控制台，重定向与管道场景不劫流。
  提权后的 CLI 输出通过临时文件回传，调用方能拿到文本与真实退出码。
- CI 中 GUI exe 的直接 `&` 调用改为管道等待，并移除 runas 包装器残段；
  PowerShell 对 GUI exe 裸 `&` 不等待的问题不再影响 Runplan/Version 等步骤。
- **`ospt.exe` 与 `osptd.exe` 启动时自动提权**：清单保持 `asInvoker`，`main()` 开头自检
  是否提权，未提权时用 `ShellExecuteEx` + `runas` 重新启动自己（带原参数），新进程以管理员
  运行，原进程**等待其退出并返回其退出码**（CI 需要真实结果）。清单不能写
  `requireAdministrator`，否则 `CreateProcess` 在未提权时直接拒绝（740），自动提权逻辑没机会跑。
  **只读开关不自动提权**（`--version` / `--help` / `--selftest` / `--checkup` /
  `--gen-unattend` / `--gen-runplan` / `--ui-smoke-test` / `--win7-compat` / `--dry-run`），
  只有界面（无参数 / `--ui`）和真正需要管理员的操作（`--inject-drivers` / `--sysprep` /
  `--execute` / `--plan` 不带 `--dry-run`）才提权。
- `verify_win7_compat.py` 增加了子系统**类型**断言（此前只看版本 6.1，改成 GUI 子系统不会被发现）
- `verify_ui.py` 的无参数 UI 验收按 `OSPTMainFrame` 找提权子进程窗口，断言不附带
  `ConsoleWindowClass`，并从提权会话发送 `WM_CLOSE`（未提权进程会被 UIPI 拒绝）。
- `verify_drivers.py` / `verify_deploy_exec.py` 的 dry-run 验收在未提权会话也可运行。
- `osptd --win7-compat` 的自述增加 `elevated` 字段（同时用于 CI 记录 runner 的令牌状态）

## [0.1.1] - 2026-10-25

M7 收尾：把配置界面接成能日常使用的程序（可启动、可常驻、配置能读写）。

### Added

- `ospt` **不带参数**或 `ospt --ui [--config <cfg.json>]` 打开配置界面，窗口**常驻到关闭**
  才退出；补 `--help` 打印用法（此前不带参数只打用法就退，界面只能靠冒烟测试间接看到）
- 主菜单（系统标准菜单）：**文件 → 打开配置… / 另存为配置… / 退出**（带 `Ctrl+O` / `Ctrl+S`
  提示）、**工具 → 立即封装体检**（等同 `--checkup`）
- 配置文件读写走的就是 `--gen-unattend` / `--gen-runplan` 那份 `cfg.json` 模型：
  打开即重建全部页面，另存为即把界面上的编辑合并成配置；标题栏显示文件名，
  有未保存修改时带 `*`，关窗时询问是否先保存
- `host/ui` 新增 `runApplication()`（常驻消息循环）、`configFromPages()`、
  `loadConfigFile()` / `saveConfigFile()`；载入失败（非法 JSON / 空文件 / schemaVersion
  不符 / 打不开）都给出可读原因，不崩、也不用默认值顶替
- `--ui-smoke-test` 增加菜单与配置读写的检查：菜单项与文字、菜单命令走真实 `WM_COMMAND`、
  未保存标记、配置存盘再读回逐字一致、非法 JSON 被拒绝 —— 共 127 项
- `verify_ui.py` 增加交互式检查：启动 `--ui`、等窗口出现、确认 2 秒后进程仍在运行、
  发 `WM_CLOSE` 核对退出码 0；并核对 `--help` 里列出的入口
- `tests/unit/test_ui.cpp` 增加配置合并、文件读写与全部错误路径、系统名称不重复拼接

### Fixed

- **「系统名称」重复拼接**：Windows 11 上 `ProductName` 报 `Windows 10 Enterprise`、
  `EditionID` 又是 `Enterprise`，直接拼接会显示成「Windows 10 Enterprise Enterprise」；
  改为先判包含再决定要不要补（活窗口实测发现）
- **选中「工作组」时域输入被静默丢弃**：改选工作组现在会同时清空域名 / 域用户 / 域密码
  三个输入框，做到所见即所存（单测发现）
- 界面按钮仍然**只改配置不执行**：装驱动 / sysprep / 关机依旧只能由命令行 `--execute` 触发

## [0.1.0] - 2026-10-25

M1–M8：工程骨架、系统体检、unattend.xml 生成、运行计划调度器、部署运行时与
Windows 7 SP1 兼容、驱动注入与 sysprep 编排、主程序配置界面、集成测试矩阵与发版。

### Added

**M1 —— 工程骨架与核心库**

- CMake 3.25+ / MSVC 2022 工程，C++20，静态运行库 `/MT`，产物 `ospt.exe` 与 `osptd.exe`
- `core/config`：配置模型（系统信息、首次进桌面、系统优化、运行计划、部署设置、封装设置）
  与 JSON 往返序列化，缺字段取默认值，解析失败返回错误而不抛异常
- `core/log`：带时间戳与级别前缀的文件日志
- `ospt --selftest`：JSON 往返自检，通过时打印 `config roundtrip OK`
- `ospt --version`：版本号与源码地址（GPL-3.0 要求）
- 单元测试（doctest v2.4.11），含配置往返与错误路径用例
- `.github/workflows/ci.yml`：`windows-2022` 上 configure → build → ctest → selftest，
  并上传 `ospt-x64` artifact

**M2 —— 系统体检**

- `core/sysinfo`：系统版本与位宽（`RtlGetVersion`）、sysprep 可用性与待部署状态、
  分区容量、必备文件、克隆版检测、杀软状态（WMI `root\SecurityCenter2`）、启动项
- `ospt --checkup [--json <path>]`：人类可读摘要 + JSON 报告；单项采集失败写入
  `warnings` 而不中断，退出码恒为 0
- 克隆版判定用 `ImageState` + `OOBEInProgress`。`GeneralizationState == 7` 是所有
  正常系统的默认值，`CleanupState` 取值语义跨版本不一致，两者都不作判据
- `tests/integration/verify_checkup.py`：81 项断言，含「OS 版本与 `cmd /c ver` 一致」
  「sysprep.exe 真实存在」「分区容量与 `shutil.disk_usage` 偏差 ≤1%」三条硬证据
- `tests/unit/test_sysinfo.cpp`：结构完整性、版本格式、分区自洽、JSON 键完整性

**M3 —— unattend.xml 生成**

- `core/unattend`：用 pugixml 生成应答文件，覆盖 23 个叶子配置项
  - `specialize`：Shell-Setup（ComputerName / ProductKey / RegisteredOwner /
    RegisteredOrganization）、Deployment（RunSynchronous，取 `postinstall` 阶段）、
    UnattendedJoin（JoinWorkgroup 与 JoinDomain 互斥，域优先）
  - `oobeSystem`：Shell-Setup（AutoLogon / Display / FirstLogonCommands / OOBE /
    UserAccounts）
- `ospt --gen-unattend <cfg.json> --out <unattend.xml>`
- 元素顺序取 ADK 离线参考 `Unattend.chm` 各组件页的 `Child Elements` 列表；
  ADK 已不再随包分发静态 `unattend.xsd`
- Win7 兼容：只生成 Win7–Win10 共同元素，不生成 Win8 起废弃的
  `SkipMachineOOBE` / `SkipUserOOBE`
- `prefixRandom` 的后缀由配置内容哈希导出，同样输入同样输出
- `tests/integration/verify_unattend.py`：116 项断言，覆盖命名空间、元素顺序、
  父子嵌套、pass 合法性、计算机名规则、AutoLogon 次数、FirstLogonCommands 条数
- `tests/unit/test_unattend.cpp`：根元素与命名空间、component 属性、顺序表比对、
  计算机名校验（超长 / 禁用字符 / 纯数字）、工作组与域互斥

**M4 —— 运行计划调度器**

- `core/runplan`：把 `RunPlanTask` 解析成可执行计划，
  5 阶段 × 4 任务类型 × 4 运行方式 × 3 等待策略 × 4 路径类型 = 960 种组合
- 等待策略按宪章 §8 M4 的两列表映射：不等待 → `CREATE_NEW_PROCESS_GROUP` +
  立即 `CloseHandle`；等待完成 → flags=0 + `WaitForSingleObject(INFINITE)`；
  自定义秒数 → flags=0 + `WaitForSingleObject(timeoutMs)`
- 运行方式 → `STARTUPINFO.wShowWindow`；任务类型 → 命令行形态
  （run 直执 / `reg.exe import` / `cmd /c del /f /q` / `cmd /c rd /s /q`）
- 路径解析不依赖本机盘符：驱动器表可由 `--drives` 传入，或内嵌在计划文件顶层的
  `drives` 数组里，两者都没有才枚举本机。U 盘 / 光盘先按卷标匹配，卷标为空
  退回按驱动器类型
- `allDrives` 展开为每个候选盘符一条命令；善后处理 = 删除文件 时在执行后追加一条
  隐藏 + 等待完成的删除命令
- `ospt --gen-runplan <plan.json> --out <run/> [--drives <drives.json>]`；
  产物为 `run/runplan.json` + 每阶段一个 `.cmd`
- `core/config` 的 `RunPlanTask` 新增 `expectedVolumeLabel` 与 `timeoutAction`
- `tests/unit/test_runplan.cpp`：遍历全部 960 种组合断言映射表，另覆盖路径解析、
  善后处理、驱动器表解析与全部错误分支
- `tests/integration/verify_runplan.py`：274 项断言，独立重算一遍解析结果再与产物比对

**M5 —— 部署运行时与 Windows 7 SP1 兼容**

- `core/deploy`：读 `runplan.json` 并用 `CreateProcess` 逐条执行，三种等待策略
  （等待完成 / 不等待 / 自定义秒数），超时后按 `timeoutAction` 终止进程或继续；
  中止时写回滚记录；产物 JSON 与可读报告
- `osptd --plan <runplan.json> [--dry-run] [--continue-on-error]`
- `deploy/progress`：单页控制台进度（Win32 控制台读写重绘，**不用 ANSI/VT**，
  因为 Win7 的 conhost 不支持）；输出被重定向时自动退化为逐行打印
- Win7 SP1 三道闸：`WINVER`/`_WIN32_WINNT`/`NTDDI_VERSION` = `0x0601`
  （让 SDK 头文件直接拒绝 Win8+ API）、`/SUBSYSTEM:CONSOLE,6.01`、
  `verify_win7_compat.py` 读 PE 断言无 Win8+ 导入、无动态 VC 运行库、无 `api-ms-win-*`
- `core/win7`：`OsVersion`/`osVersion()`（`RtlGetVersion`）、动态 API 白名单与
  `resolve()`；`GetSystemTimePreciseAsFileTime` 不在 Win7 上，按白名单动态解析并回退
- WOW64 文件系统重定向的 RAII 包装 + `probeFileNative()`：32 位进程探测
  `System32` 下的 64 位工具时必须先关重定向，否则会被重定向到 `SysWOW64`
- CI 矩阵加 x86；产物断言与 artifact 覆盖 `ospt.exe` 与 `osptd.exe` 两个架构
- `tests/integration/verify_deploy_exec.py`（48 项）：真跑一遍计划，逐条验证
  `exited`/`not-waited`/`timeout-killed`/`timeout-continued`、中止与回滚、文件系统确实变化
- `tests/integration/verify_win7_compat_negative.py`：4 组等长字节篡改，证明闸门不是空判

**M6 —— 驱动注入与 sysprep 编排**

- `core/dism`：模式 A 用 `CreateProcess` 调 `%SystemRoot%\System32\Dism.exe`
  `/image /add-driver /recurse`（**不链接 `DismApi.dll`**）；32 位进程先关重定向，
  否则会看到 `SysWOW64` 下那个管不了 64 位映像的 32 位 dism
- `core/srsinject`：模式 B 离线 hive 五步——`RegLoadKey` → 复制 `.sys` →
  写 `Services`（Type/Start/ImagePath）→ 写 `CriticalDeviceDatabase`（ClassGUID/Service）→
  `RegUnLoadKey`。`.reg` 解析支持 UTF-16LE/BE/UTF-8 自动识别与
  `REG_SZ`/`REG_EXPAND_SZ`(`hex(2)`)/`REG_DWORD`/`REG_QWORD`/`REG_MULTI_SZ`/`REG_BINARY`；
  `HKLM\SYSTEM` 与 `HK_USERS\DCSRS` 都映射到临时挂载键，外来 hive 显式列出并跳过；
  写注册表统一带 `KEY_WOW64_64KEY`
- `core/sysprep`：`/generalize /oobe /<quit|reboot|shutdown> /quiet [/unattend:<file>]`；
  KB4474419 离线判定（读 `<image>\Windows\System32\ntoskrnl.exe` 的 PE 版本判 Win7 家族，
  再找 `Package_for_KB4474419*`），缺补丁时记为阻塞项并**拒绝 `--execute`**
- `ospt --inject-drivers --image <挂载点> [--driver <目录>|--srs <目录>] --dry-run|--execute`
- `ospt --sysprep [--image <挂载点>] [--unattend <xml>] [--after <quit|reboot|shutdown>] --dry-run|--execute`
- 不内嵌任何驱动二进制：仓库里只有代码与夹具，驱动集在独立仓库 `OpenSysprepDriver`
- `tests/integration/verify_drivers.py`（62 项）：断言仓库里没有真实驱动二进制、
  导入表里没有 `dismapi.dll`、dry-run 前后目标 hive 字节完全一致（零副作用）
- `tests/unit/test_dism.cpp` / `test_srsinject.cpp` / `test_sysprep.cpp`

**M7 —— 主程序配置界面（M7a 框架 + M7b 其余配置页）**

- `host/ui`：原生 Win32 标准控件 + WTL 10 薄封装，数据驱动的渲染器
  （只读行 / 复选框 / 编辑框 / 数字框 / 下拉框 / 单选 / 按钮 / 进度条 / 列表共 9 类）；
  视觉完全自研，不做 SC 那种换肤，也没有引入任何图片或字体资源
- 交付 7 个配置页，页签标题与 DFM 的 `Caption` 逐字一致：
  母盘系统（`MlSkinTabSheet1`，字段来自 M2 体检）、目标系统（`MlSkinTabSheet2`）、
  计划任务（`MlSkinTabSheet3`）、部署过程（`MlSkinTabSheet4`）、
  封装过程（`MlSkinTabSheet5`）、运行（`MlSkinTabSheet6`）、完成（`MlSkinTabSheet7`）
- 页面与字段名一律沿用 DFM 控件名，走查时可与图纸一对一核对；每个字段的
  `binding` 指出落到 `core/config` 的哪个字段，`note` 记下取值依据
- `ospt --ui-smoke-test [--visible] [--report <json>]`：创建真实窗口、用真实页签控件
  逐页切换、用真实消息（`BM_CLICK` / `EN_CHANGE` / `CBN_SELCHANGE` / `BM_GETCHECK` /
  `PBM_*` / `LVM_GETITEMCOUNT`）驱动每一个控件、校验模型回写、销毁窗口
- 无头环境（没有窗口站）时**显式打印 `SMOKE-SKIP` 与原因**并返回 0，绝不静默略过
- `ospt.exe` 保持 `/SUBSYSTEM:CONSOLE,6.01`，窗口在运行期创建：既避开宪章 §10 记的
  「GUI 子系统与 6.01 冲突」，也保住 M5 的子系统版本闸门，冒烟输出还能打到 stdout
- 界面按钮只改配置或计数，**不执行**关机、重启、sysprep 与 dism；真正执行仍须
  `--execute`
- 宪章 §7 红线涉及的全部控件（系统总裁产品整组、装机联盟账户与计费 ID、
  同步封装前 IE 主页/收藏夹、固定任务栏文件、联盟/会员封装方式）与图纸/宪章都
  查不到语义的字段（一键修复、黑屏急救、部署模块列表、OEM 设置子对话框、
  错误报告、更新页）**一律不出现在界面上**，并登记在
  `ui::excludedControlIds()` 供验收脚本断言
- WTL 10（build 10320，MS-PL）按官方归档 vendor 到 `third_party/WTL/`：
  `Include/` 全部 20 个头文件 + 许可正文 + `MANIFEST.json`（逐文件 sha256）；
  根 `.gitattributes` 加 `third_party/WTL/** -text -eol` 保证签入内容与归档逐字节一致
- `tests/integration/verify_ui.py`（63 项）：逐页核对打开情况与字段/控件数、
  统计六类控件响应证据、断言冒烟记录里没有任何红线控件名、复核 Win7 闸门
- `tests/unit/test_ui.cpp`：页签清单与 DFM 页对象一一对应、走查名单、红线字段不出现、
  下拉取值来自 `core/runplan` 的四个维度、配置→页面→配置往返逐字一致

**M8 —— 集成测试矩阵与发版**

- `.github/workflows/release.yml`：tag（`v*`）触发。第一步就是**版本一致性硬校验**：
  tag 去掉前缀 `v` 后必须与 `core/include/core/version.hpp` 的三段版本号完全一致，
  不一致时整条流水线失败、**绝不产出 Release**
- 双架构构建（x64 与 x86）后按发布资产名收口四份二进制：
  `ospt-x64.exe`、`osptd-x64.exe`、`ospt-x86.exe`、`osptd-x86.exe`，
  并核对机器码（0x8664 / 0x14C）与子系统版本 6.1。
  每个架构的构建 job 只收口自己那两份（手里也只有那两份），四份齐全由发版 job 统一核对
- 源码包：`git archive <tag>` 生成 `OpenSysprepTool-<tag>-src.zip`，并核对包内含
  `LICENSE`、`third_party/LICENSES.md`、`third_party/WTL/MS-PL.txt` 与 `version.hpp`。
  GPL-3.0 要求二进制与源码同时提供，所以 Release 说明里写明三种源码获取方式
  （附带的源码包、仓库地址、`git clone` 与 `git checkout <tag>` 命令），不只挂 exe
- Release 说明 = CHANGELOG 摘要 + 产物清单 + GPL 源码声明 + 集成测试矩阵 + 人工验证清单；
  创建 Release 后**回读 assets** 逐个核对，缺一即失败
- `tests/integration/verify_release.py`：tag 一致性（`--check-tag`）、发版契约
  （`--check-workflow`）、四产物架构与子系统（`--check-artifacts`）、
  矩阵记录（`--emit-matrix`）、发布说明（`--emit-notes`）
- 集成测试矩阵 3 系统 × 2 架构 = 6 格（Win7 SP1 / Win10 22H2 / Win11 23H2 × x64/x86），
  每格分开「CI 已证（代码层）」与「需人工真机验证」两部分；托管 runner 上只有
  Windows Server 2022，没有这三套真机，流水线里逐格用 `::notice::` **显式打印跳过原因**
  并列出人工清单，不静默略过
- Win7 真机验证的前置补丁写进 README、CHANGELOG 与 Release 说明：**必须已装 SP1**；
  用 `--inject-drivers` 装驱动前**必须先装 KB4474419**（SHA-2 代码签名支持）

### Changed

- CI 的 Test 步骤在失败时把 ctest 输出里的断言行打成 `::error::` annotation，
  匿名访问仓库即可定位失败项（Actions 日志本身需要登录）
- CI 增加 `concurrency` 组，同分支新推送取消旧运行
- CI 增加 Unattend 校验步骤（M3 增量，宪章 §9.7）
- CI 增加 Runplan 校验步骤（M4 增量，宪章 §9.7），覆盖计划内嵌驱动器表与
  `--drives` 两条路径
- CI 增加部署运行时验收与 Win7 兼容闸门步骤（M5 增量，宪章 §9.7），
  后者同时跑 4 组篡改负例
- CI 增加 M6 驱动注入验收步骤（M6 增量，宪章 §9.7）
- CI 增加 UI 冒烟测试步骤（M7 增量，宪章 §9.7）；无头跳过时用 `::warning::`
  把 `SMOKE-SKIP` 的原因浮到日志里，不当失败处理
- 新增 `release.yml` 工作流（M8 增量，宪章 §9.7）：tag 触发，版本一致性校验不通过
  即整条失败；三个工作流都带 `concurrency` 组
- 所有验收脚本统一强制 UTF-8 stdout：GitHub `windows-*` runner 的 Python stdout
  是 cp1252，打印中文会在任何断言之前抛 `UnicodeEncodeError`
- CI 步骤统一「合并所有流」的写法（`Continue` +
  `$PSNativeCommandUseErrorActionPreference = $false` + `*>&1 | Tee-Object`），
  失败时若日志里没有 `FAIL/RESULT/Traceback` 行则补打尾部输出

### Notes

- 第三方依赖登记在 `third_party/LICENSES.md`：doctest v2.4.11（BSL-1.0）、
  nlohmann/json v3.11.3（MIT）、pugixml v1.14（MIT）
- 宪章 §10 原记「unattend.xml 元素顺序错会被 sysprep 静默忽略」，实测仅在
  `Microsoft-Windows-TCPIP | Interfaces | Interface` 一处成立；本工具不生成该组件
