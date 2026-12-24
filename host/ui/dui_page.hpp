#pragma once

// duilib 页面宿主：把 Page 模型渲染成 duilib 控件树（全部页面共用这一条渲染路径）。
//
// 分工：ui_pages.cpp 仍是唯一的版面数据源（DFM 坐标 + 字段表）；本模块只负责
// "Page → duilib 控件树" 的映射与交互回传；skin.cpp 仍负责所有画法。
// 主窗体的外壳（5 个导航按钮 / 页脚 / 顶栏）不在这里 —— 它只有几个按钮和标签。

#include <windows.h>

#include <string>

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
};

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

private:
    struct Impl;
    Impl* impl_ = nullptr;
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
int duiComboCount(DuiCtl control);
void duiComboSelect(DuiCtl control, int index);
// 程序性改选中项（不触发 onCombo，联动同步用；index < 0 = 清空选中）
void duiComboSetIndex(DuiCtl control, int index);
int duiProgress(DuiCtl control);
void duiSetProgress(DuiCtl control, int percent);
int duiListCount(DuiCtl control);
std::wstring duiListText(DuiCtl control, int row, int column);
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

} // namespace osp::ui
