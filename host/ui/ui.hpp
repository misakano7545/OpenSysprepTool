#pragma once

// 主程序 UI（宪章 §8 M7）
//
// 框架：原生 Win32 标准控件 + WTL 薄封装，视觉完全自研，不复刻 SC 的换肤观感。
// 子系统保持 CONSOLE（顶层 CMakeLists 的 /SUBSYSTEM:CONSOLE,6.01），窗口在运行期创建 ——
// 这样既避开宪章 §10 记的「GUI 子系统与 6.01 冲突」，也保住 M5 那条
// 「产物子系统版本必须是 6.1」的闸门，--ui-smoke-test 的输出还能打到 stdout。
//
// 分层：本头文件与 ui_pages.cpp 只有纯数据（不 include 任何 ATL/WTL/windows.h），
// 所以能被单测直接覆盖；dui_page.cpp 是页面层（把 Group/Field 渲染成 duilib 控件树，
// 交互经 DuiPageEvents 回来写回模型）；ui_frame.cpp 是窗口层（外壳 + 交互处理），
// 最终由 applyTo() 落到 core/config 的模型上。
//
// 页面名、分组名、字段名一律沿用 DFM 里的控件名（如 Gb_Targetsys_Desktop、Cb_ShowDevmgmt），
// 这样「手工走查对照图纸」时能一对一核对；页签标题也与 DFM 的 Caption 逐字一致。
//
// 字段的取值来源分三类，都在 Field::note 里写明：
//   1. 图纸直接给出（Caption / Items.Strings 里有的）；
//   2. 我们自己的核心模型给出（如运行方式/运行等待/执行路径来自 core/runplan 的四个维度）；
//   3. 图纸与宪章都定不下来的字段一律不做，并登记到 excludedControlIds()，绝不猜。

#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/sysinfo.hpp"

namespace osp::ui {

// ---------------------------------------------------------------- 页面模型

enum class FieldKind
{
    Info,     // 只读一行（static）
    Check,    // 复选框
    Edit,     // 单行编辑框
    Number,   // 数字编辑框（底层仍是 EDIT）
    Combo,    // 下拉框
    Radio,    // 单选（同组互斥）
    Button,   // 命令按钮
    Progress, // 进度条
    List,     // 列表视图
    Image,    // 图片占位（DFM 里的 TImage）。SC 的原图不能搬，这里按同一矩形自绘
    Memo,     // 多行只读文本（DFM 里的 TMlSkinMemo）。 OEM 页的「技术支持信息」用它
};

const char* fieldKindId(FieldKind kind);

struct Field
{
    // DFM 里的控件名，走查与验收都按这个名字核对
    std::string id;
    // 界面上的中文标签（DFM 的 Caption 去掉快捷键标记）
    std::string label;
    FieldKind kind = FieldKind::Info;

    // 文本值：Info 的显示值、Edit/Number 的内容
    std::string value;
    // 勾选状态（Check / Radio）
    bool checked = false;
    // 控件是否可编辑。默认可用；「同时连接数」这种只在另一个单选选中时才有意义的
    // 输入框会设成 false —— 灰着比「能填但填了不生效」诚实（SC 的 Rb_EverySerClick 同理）。
    bool enabled = true;
    // 数字值：Progress 的百分比
    int progress = 0;

    // Combo 的条目：options 是界面文本，optionIds 是对应的存值（写回 config 用）
    std::vector<std::string> options;
    std::vector<std::string> optionIds;
    int comboIndex = -1;

    // List 的列名与行
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    // 每行对应的动作参数（与 rows 等长，空串 = 这行没有动作）。
    // 为什么不用 optionIds：那个字段是「下拉条目对应的存值」，语义不同；
    // 混用会让后面读代码的人以为列表能写回配置。
    // 用法：体检结果列表的「处理」列被点时，把该行的值当 action 的 controlId 发出去。
    std::vector<std::string> rowActions;

    // 按钮在窗口层触发的动作名（空 = 纯展示按钮）
    std::string action;

    // 落到 config 模型上的字段路径，如 "optimization.autoSetIp"；空表示只读或运行期字段
    std::string binding;
    // 取值依据：图纸 / 核心模型 / 宪章裁决
    std::string note;

    // DFM 绝对布局（来自 docs/sc_layout/*.json，800x540 设计空间）。
    // x < 0 表示这个字段不按图纸摆放，走引擎的纵向自动排列。
    // 运行页与完成页必须按图纸坐标摆：SC 那边是「居中大图 + 居中说明 + 底部双进度条」
    // 这种固定版面，用自动排列摆出来的东西形状完全不对。
    int x = -1;
    int y = 0;
    int width = 0;
    int height = 0;
    // DFM 里的控件名（Label/Panel 这类容器名），用于走查与验收核对
    std::string dfmClass;
    // 是否显示。图纸里 PIC_Success / PIC_Error、Lab_Complete / Lab_CompleteErr 占同一矩形，
    // 靠 Visible 二选一（SC 在 OnShow / 结果回调里切换）。
    bool visible = true;

    // 文本对齐：0 左（默认）/ 1 右（taRightJustify）/ 2 居中（taCenter）。
    // 图纸里 Lab_Total 是右对齐、Lab_Run 是居中，按自动左对齐摆会明显不对。
    int align = 0;

    bool placed() const noexcept
    {
        return x >= 0;
    }
};

struct Group
{
    std::string id;      // DFM 分组框名，如 "Gb_Targetsys_Desktop"
    std::string caption; // 分组标题，与图纸 Caption 一致；空 = 图纸这里是 Pan_* 面板（无边框）
    std::vector<Field> fields;

    // 分组框在图纸上的绝对矩形（800x398 设计空间）。x < 0 = 不按图纸摆，走自动排列。
    // DFM 里 GroupBox 的子控件坐标是**相对分组框**的，所以 Field::x/y 在有矩形时
    // 也是相对值 —— 这一点必须写清楚，否则按绝对坐标理解会整体偏移。
    int x = -1;
    int y = 0;
    int width = 0;
    int height = 0;

    // DFM 的 Visible。母盘系统页里「封装体检 / 扫描结果 / 一键修复 / 帮助 / 导入 SRS」
    // 五个面板占同一矩形，靠按钮切换；默认只显示封装体检那一个。
    bool visible = true;

    bool placed() const noexcept
    {
        return x >= 0;
    }
};

struct Page
{
    std::string id;         // "target"
    std::string title;      // "目标系统"，与 DFM 的 TabSheet.Caption 逐字一致
    std::string dfmSheet;   // DFM 里的页对象名，如 "MlSkinTabSheet2"
    bool configPage = true; // 配置页 / 运行期页面（运行、完成为运行期页面）
    // 整页按 DFM 绝对坐标摆放（运行 / 完成页）。false = 引擎自动纵向排列。
    bool dfmLayout = false;
    // DFM 的设计尺寸（主窗体的 Page_mf 是 800x398，运行/完成页的项目是 794x375）
    int clientWidth = 0;
    int clientHeight = 0;
    std::vector<Group> groups;
};

// 「母盘系统」页：字段来自 M2 的系统体检结果（M7a 已交付，此处并入统一模型）。
// 该页有若干**随时间变动的显示值**（系统分区已用容量、已用比例），
// 所以渲染结果天生不确定。要逐字比较渲染结果（测试、快照）就必须注入一份固定的报告。
Page systemPage();
// 母盘系统页里的「封装体检」是四个互斥的面板，靠按钮切换（SC 的 Pan_Scan /
// Pan_Scanning / Gb_ScanOutList / Gb_Repairend 占同一矩形 16,9 572x352）：
//   Idle      点「封装体检」之前
//   Scanning  正在扫描,请稍候...
//   Results   扫描结果（含每行的「立即处理 / 执行中... / 执行完成」）
//   Repaired  优化完成，已修复 N 个问题
enum class ScanStage
{
    Idle,
    Scanning,
    Results,
    Repaired,
};

struct ScanView
{
    ScanStage stage = ScanStage::Idle;
    std::vector<std::string> fixedIds; // 已经修好的体检项 id（画「执行完成」）
    std::string busyId;                // 正在修的那一项（画「执行中...」）
    int repairedCount = 0;             // 「优化完成，已修复 N 个问题」里的 N
};

Page systemPage(const sysinfo::CheckupReport& report, const ScanView& view = ScanView());

// 运行页 / 完成页（运行期页面，整页按 DFM 绝对坐标摆放）。
// 单独导出是为了让 test_ui_layout 能拿 docs/sc_layout/TSCMF.json 逐控件比对 ——
// 这两页的版面一旦漂移，用户一眼就能看出来。
Page runPage();
Page donePage();

// 按 DFM 的 11 个页签，交付其中 7 个；cfg 提供编辑初值。
// 唯一会读实时系统状态的是「母盘系统」页，默认现场采集；重载可注入固定报告，
// 让渲染结果可复现（也省掉每次渲染都跑一遍体检的开销）。
std::vector<Page> pagesFromConfig(const config::Config& cfg);
std::vector<Page> pagesFromConfig(const config::Config& cfg, const sysinfo::CheckupReport& report);
// 带体检页状态的重载：界面刷新（改配置、切页）时要保住「扫过没扫过」这件事
std::vector<Page>
pagesFromConfig(const config::Config& cfg, const sysinfo::CheckupReport& report, const ScanView& view);

// 把页面上的编辑结果写回配置模型；Info / Progress / List 字段忽略
void applyTo(const Page& page, config::Config& cfg);

// 把全部配置页上的编辑合并成一份配置（逐页 applyTo）
config::Config configFromPages(const std::vector<Page>& pages);

// 配置文件的读写。失败时不抛异常，error 填原因；schemaVersion 不符或 JSON 不合法都算失败。
bool loadConfigFile(const std::string& path, config::Config& out, std::string& error);
bool saveConfigFile(const std::string& path, const config::Config& cfg, std::string& error);

// 计划任务页：把当前草稿行读成一条 runPlan 任务
config::RunPlanTask taskFromPage(const Page& tasksPage);
// 计划任务页：用一条任务刷新草稿行（列表选中项回填编辑器）
void fillTaskPage(Page& tasksPage, const config::RunPlanTask& task);

// 便捷查找
const Page* findPage(const std::vector<Page>& pages, const std::string& id);
Page* findPage(std::vector<Page>& pages, const std::string& id);
const Field* findField(const Page& page, const std::string& id);
Field* findField(Page& page, const std::string& id);
std::size_t fieldCount(const Page& page);
std::size_t editableFieldCount(const Page& page);

std::string toJson(const std::vector<Page>& pages);

// ---------------------------------------------------------------- 分辨率字符串

// "1024*768" / "1024x768" 这类组合串拆成宽高。拆不出来时保持入参不变。
void splitResolution(const std::string& text, int& x, int& y);
// 拼回 DFM 下拉里的写法（用 '*'，与图纸 Items.Strings 一致）
std::string joinResolution(int x, int y);
// 宽松解析非负整数，失败返回 fallback（"12abc" → 12，"abc" → fallback）
int toInt(const std::string& text, int fallback);

// ---------------------------------------------------------------- 走查名单

// 某页按图纸应当出现的控件名（缺项 = 走查失败）
std::vector<std::string> expectedControlIds(const std::string& pageId);
// 全部页面的应出现控件名
std::vector<std::string> allExpectedControlIds();
// 明确不做的控件名：宪章 §7 红线 + 图纸/宪章都查不到语义的字段。
// 验收脚本按这份名单断言「界面上没有它们」。
std::vector<std::string> excludedControlIds();
// 界面上不得出现的 config 绑定（红线字段在我们模型里存在，但不许露到 UI）
std::vector<std::string> forbiddenBindings();

// 打开窗口并常驻，直到用户关闭；返回进程退出码。
// initialConfigPath 非空时启动就载入该 cfg.json；载入失败只报错、不退出。
// 把每个页签各存一张 BMP（--ui-shot），返回进程退出码
// fromScreen=true 时从屏幕抓（带主题样式），否则用 WM_PRINT（只核版面）
int capturePagesToFiles(const std::string& prefix, bool fromScreen);

int runApplication(const std::string& initialConfigPath);

// ---------------------------------------------------------------- 冒烟测试

struct PageSummary
{
    std::string id;
    std::string title;
    std::string dfmSheet;
    int fields = 0;         // 页面模型里的字段数
    bool dfmLayout = false; // 是否按 DFM 绝对坐标摆放
    int controls = 0;       // 窗口层真的建出来的控件数
    bool opened = false;
};

struct SmokeResult
{
    bool ok = false;
    bool skipped = false; // 无头环境：显式跳过，绝不静默略过
    std::string skipReason;
    int checks = 0;
    int failures = 0;
    int pagesOpened = 0;            // 真正打开并驱动过的页面数
    int controlsDriven = 0;         // 用真实消息驱动过的控件数
    std::vector<std::string> lines; // 每条检查的可读记录
    std::vector<std::string> failuresDetail;
    // 走查用的清单：页面一览 + 明确不做的控件名（验收脚本按这两份核对）
    std::vector<PageSummary> pages;
    std::vector<std::string> excludedControls;
    // 完成页「关机/重启」被点击的次数。冒烟测试里必须是 dry-run（只记录不执行），
    // 否则在管理员会话里真会关机 —— CI 上第一次跑就把整条流水线挂死了。
    int powerActionRequests = 0;
    bool powerActionsDryRun = false;
    std::vector<std::string> forbiddenBindings;
};

// 创建窗口、逐页打开、用真实消息驱动每个控件、销毁窗口。
// visible=true 时窗口可见（本地人工走查用）；默认不可见。
SmokeResult runSmokeTest(bool visible);

std::string smokeReport(const SmokeResult& result);
std::string smokeJson(const SmokeResult& result);

// 供验收脚本判断「无头跳过」是否被显式声明
inline constexpr const char* kSkipMarker = "SMOKE-SKIP";

// 供验收脚本核对页面数量（DFM 有 11 个页签，其中 4 个不是配置页）
inline constexpr int kConfigPageCount = 7;

} // namespace osp::ui
