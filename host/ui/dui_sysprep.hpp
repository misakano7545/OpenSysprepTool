#pragma once

// duilib 原型（宪章 §1 UI 迁移的起点）：把「系统封装」一页用 duilib 的
// CDialogBuilder / 控件树重排一遍，验证 DFM 坐标 + skin.cpp 的自绘画法
// 能在 duilib 的框架里复现。其它 6 页与三个对话框仍是原来的原生控件窗口。

#include <string>

namespace osp::ui {

// 离屏渲染原型页，写一张 800x540 的 24 位 BMP（WM_PRINTCLIENT）。
int captureDuiSysprepPrototype(const std::string& bmpPath);

// 交互式打开原型窗口（--ui-dui），关窗后返回。
int runDuiSysprepPrototype();

} // namespace osp::ui
