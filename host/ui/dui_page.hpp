#pragma once

// duilib 页面宿主：把 Page 模型渲染成 duilib 控件树（全部页面共用这一条渲染路径）。
//
// 分工：ui_pages.cpp 仍是唯一的版面数据源（DFM 坐标 + 字段表）；本模块只负责
// "Page → duilib 控件树" 的映射与交互回传；skin.cpp 仍负责所有画法。
// 外壳（5 个导航项 / 顶栏四枚窗口按钮 / 页脚两行 / 顶栏底色）也由这里渲染：
// setShellMode(true) 后不绑 Page 模型，按 SC 实测几何出外壳控件树。

#include <windows.h>

#include <string>
#include <vector>

#include "ui.hpp"

namespace osp::ui {

// 控件令牌（内部是 duilib 的 CControlUI*）。duilib 控件不是 HWND，
// 主窗体 / 冒烟测试只经下面的门面函数碰控件。
using DuiCtl = void*;

// 交互回传给调用方（主窗体）的事件。模型由调用方持有，回调里按控件名找字段写回。
struct DuiPageEvents
{
    void* ctx = nullptr;
    void (*onAction)(void* ctx, const std::string& controlId) = nullptr;
    void (*onToggle)(void* ctx, const std::string& controlId, bool checked) = nullptr;
    void (*onEdit)(void* ctx, const std::string& controlId, const std::string& text) = nullptr;
    void (*onCombo)(void* ctx, const std::string& controlId, int index) = nullptr;
    void (*onListAction)(void* ctx, const std::string& controlId, const std::string& rowAction) = nullptr;
    // 外壳控件（导航项 nav0..nav4、窗口按钮 winbtn0..winbtn3）的点击
    void (*onShell)(void* ctx, const std::string& id) = nullptr;
    // 列表右键菜单（ScList 收到 WM_CONTEXTMENU）
    void (*onMenu)(void* ctx, const std::string& controlId) = nullptr;
};

// ---------------------------------------------------------------- 外壳几何
//
// 严格照 SC 实测（2026-12-03 活体窗口遍历 Scpt.exe 拿到的子控件矩形）：
//   5 个导航块 100x78 @ y=23，x=16/122/228/334/440
//   顶栏右侧 4 枚窗口按钮 32x26 @ y=0，x=669/702/735/768（无最大化）
//   页脚分隔线 y=506；版本行 482x16 @ 36,516；版权行 268x16 @ 524,516
constexpr int kNavCount = 5;
constexpr int kNavX[kNavCount] = {16, 122, 228, 334, 440};
constexpr int kNavTop = 23;
constexpr int kNavWidth = 100;
constexpr int kNavHeight = 78;
constexpr int kWinBtnCount = 4;
constexpr int kWinBtnX[kWinBtnCount] = {669, 702, 735, 768};
constexpr int kWinBtnTop = 0;
constexpr int kWinBtnWidth = 32;
constexpr int kWinBtnHeight = 26;
constexpr int kFooterRuleY = 506;
constexpr int kFooterTop = 516;
constexpr int kTopBandHeight = 107;    // 顶栏（蓝底 + 导航）占到 y=106
constexpr int kPageDesignWidth = 800;  // 页面容器宽
constexpr int kPageDesignHeight = 398; // 页面容器高
constexpr int kMainWindowWidth = 800;
constexpr int kMainWindowHeight = 540;

class DuiPageHost
{
public:
    DuiPageHost();
    ~DuiPageHost();
    DuiPageHost(const DuiPageHost&) = delete;
    DuiPageHost& operator=(const DuiPageHost&) = delete;

    // 创建挂到 parent 的子窗口（WS_CHILD）。尺寸/位置由调用方 SetWindowPos 决定。
    bool create(HWND parent, DuiPageEvents events);
    void destroy();
    HWND hwnd() const;

    // 绑定当前页模型（调用方持有；宿主只读它，编辑时写回它，不负责释放）
    void setModel(Page* page);
    Page* model() const;
    // 按当前模型 + 当前客户区重建控件树
    void rebuild();

    int controlCount() const;
    DuiCtl controlAt(int flatIndex) const;
    // 悬停提示窗口（没挂上时为 nullptr）
    HWND tooltip() const;

    // 外壳（duilib 自绘的顶栏/导航/窗口按钮/页脚标签）状态：
    // 标题、当前选中导航、页脚状态行与版权行。改了以后下一次 rebuild 生效（窗口已建时
    // 文本类会就地刷新，不重建整棵树）。
    // 切到外壳模式后再 rebuild()：不绑 Page，出 nav0..4 / winbtn0..3 / StatusLeft / Copyright
    void setShellMode(bool on);
    void setNavTitles(const std::vector<std::string>& titles);
    void setActiveNav(int navIndex);
    void setStatusText(const std::wstring& text);
    void setCopyrightText(const std::wstring& text);
    // 按控件名找外壳控件（nav0..、winbtn0..、StatusLeft、Copyright）
    DuiCtl find(const char* name) const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

// ---------------------------------------------------------------- 对话框内容宿主
//
// TSBOX / TAPPMSGFORM / TTLMF 等对话框的外层窗口仍是原生对话框（系统标题栏、
// 拖动、关闭照旧），客户区换成一块 duilib 子窗口承载 Sc* 自绘控件；几何按 DFM
// 客户区坐标。事件回传同 DuiPageEvents（onAction / onToggle / onEdit / onCombo）。
class DuiXmlHost
{
public:
    DuiXmlHost();
    ~DuiXmlHost();
    DuiXmlHost(const DuiXmlHost&) = delete;
    DuiXmlHost& operator=(const DuiXmlHost&) = delete;

    // xml 是整段 <Window><Font …/><ScDialog name="root">…</ScDialog></Window>
    bool create(HWND parent, int width, int height, const std::wstring& xml, DuiPageEvents events);
    void destroy();
    HWND hwnd() const;
    DuiCtl find(const char* name) const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

// 对话框 XML 拼装：控件一律 float 绝对定位，坐标 = DFM 客户区像素。
class DuiMarkup
{
public:
    DuiMarkup(int width, int height);
    // 分组框（ScGroup：标题 + 标题右侧渐隐细线）
    void group(const char* name, int x, int y, int width, int height, const std::wstring& text);
    void label(
        const char* name,
        int x,
        int y,
        int width,
        int height,
        const std::wstring& text,
        int align = 0,
        bool wrap = false
    );
    void radio(
        const char* name,
        int x,
        int y,
        int width,
        int height,
        const std::wstring& text,
        const char* group,
        bool selected = false
    );
    void button(
        const char* name, int x, int y, int width, int height, const std::wstring& text, bool visible = true
    );
    void edit(
        const char* name,
        int x,
        int y,
        int width,
        int height,
        const std::wstring& text,
        bool numberOnly = false
    );
    // 手动单选（ScRadio：点击只发动作，不自动改选中态 —— 图纸里「再点一次取消」那类）
    void manualRadio(
        const char* name, int x, int y, int width, int height, const std::wstring& text, bool selected = false
    );
    // 复选框（ScCheck）。选中态不在 XML 里给：复选框初值由 loadTabInto 按配置写
    void check(const char* name, int x, int y, int width, int height, const std::wstring& text);
    void combo(const char* name, int x, int y, int width, int height);
    // 报表列表（ScList）。列与行在建树后经 duiListSetData 填
    void list(const char* name, int x, int y, int width, int height);
    // 对话框页签头（ScTab）：active = 当前页
    void
    tab(const char* name, int x, int y, int width, int height, const std::wstring& text, bool active = false);
    std::wstring xml() const;

private:
    std::wstring xml_;
};

// ---------------------------------------------------------------- 控件门面

std::wstring duiText(DuiCtl control);
// 程序性改文本：不触发 onEdit（联动同步用）
void duiSetText(DuiCtl control, const std::wstring& text);
// 模拟用户改完文本（触发 onEdit，等价于原生控件 EN_CHANGE）
void duiCommitEdit(DuiCtl control);
// 模拟一次点击：按钮/可点标签发动作，复选/单选切换并通知
bool duiClick(DuiCtl control);
bool duiChecked(DuiCtl control);
// 程序性设选中态，不发通知（等价原生 BM_SETCHECK）
void duiSetChecked(DuiCtl control, bool checked);
// 显示 / 隐藏（隐藏的控件不画、不响应、不参与 Tab 停点）
void duiSetVisible(DuiCtl control, bool visible);
int duiComboCount(DuiCtl control);
// 当前选中项序号（没有选中返回 -1）
int duiComboCurSel(DuiCtl control);
// 给下拉加一项（对话框用：选项在控件建好后按数据填）
void duiComboAdd(DuiCtl control, const std::wstring& text);
// 清空下拉全部条目（并清掉当前选中）
void duiComboReset(DuiCtl control);
// 按文案找条目序号（找不到返回 -1）
int duiComboFind(DuiCtl control, const std::wstring& text);
// 按钮选中态（对话框的阶段按钮这类互斥选择用；画成主色）
void duiButtonSetActive(DuiCtl control, bool active);
void duiComboSelect(DuiCtl control, int index);
// 把键盘焦点给控件（编辑框会因此建出原生 EditWnd）
void duiFocus(DuiCtl control);
// 程序性改选中项（不触发 onCombo，联动同步用；index < 0 = 清空选中）
void duiComboSetIndex(DuiCtl control, int index);
int duiProgress(DuiCtl control);
void duiSetProgress(DuiCtl control, int percent);
int duiListCount(DuiCtl control);
std::wstring duiListText(DuiCtl control, int row, int column);
// 整表重填（列头 + 全部行，单元格是宽字符）：清空旧行并取消选中
void duiListSetData(
    DuiCtl control,
    const std::vector<std::wstring>& columns,
    const std::vector<std::vector<std::wstring>>& rows
);
void duiListSelect(DuiCtl control, int row);
int duiListSelected(DuiCtl control);
// 模拟点某行的「处理」列（走与真实点击相同的 itemclick 通知）
bool duiListClickAction(DuiCtl control, int row);
void duiSetEnabled(DuiCtl control, bool enabled);
bool duiIsEnabled(DuiCtl control);
bool duiIsVisible(DuiCtl control);
// 控件相对页面窗口客户区的矩形
RECT duiRect(DuiCtl control);
// 控件对应的 duilib 类名（诊断/验收用）
const char* duiClass(DuiCtl control);

// 键盘预翻译（Tab 切焦点 / 快捷键）：模态对话框自己跑消息循环时先问它
bool duiTranslateMessage(const MSG* message);

} // namespace osp::ui
