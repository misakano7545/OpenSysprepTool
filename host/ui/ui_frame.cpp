// 主程序 UI 的窗口层（宪章 §8 M7b）
//
// 原生 Win32 标准控件 + WTL 薄封装：Tab 用 WC_TABCONTROL、标签用 static、
// 勾选/单选/下拉/编辑框/进度条/列表都是系统标准类（comctl32 的 PROGRESS_CLASS、
// SysListView32 也算系统标准控件）；没有一个控件是自绘的，也没有引入任何图片或
// 字体资源（视觉完全自研 = 不做 SC 那种换肤）。
//
// 渲染是数据驱动的：PagePanel 按 Page/Group/Field 的 kind 决定用哪个控件类，
// 控件消息再写回 Field，最后由 applyTo() 落到 core/config 的模型上。
// 冒烟测试与窗口层放在同一个 TU：它需要直接按控件 ID 驱动它们。
//
// 按钮的安全性：本文件里所有按钮都不调用 ExitWindowsEx、不启动 sysprep、
// 不执行 dism —— 冒烟测试会点一遍全部按钮，绝不能让机器真的重启或开始封装。
// 例外只有「开始部署」（真的拉起同目录的 osptd.exe）与「关机 / 重启」，
// 两者在冒烟（powerActionsDryRun）下都只记意图、不执行。

#include "deploy_runner.hpp"
#include "pack_runner.hpp"
#include "popups.hpp"
#include "skin.hpp"
#include "tmffun.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include "core/repair.hpp"

#include <windows.h>

#include <commctrl.h>
#include <uxtheme.h>
#include <commdlg.h>

#include <atlbase.h>
#include <atlapp.h>

#include <atlctrls.h>
#include <atltypes.h>
#include <atlwin.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "core/runplan.hpp"
#include "core/win7.hpp"
#include "core/sysinfo.hpp"
#include "core/sysprep.hpp"
#include "core/version.hpp"
#include "core/deploy_progress.hpp"

// WTL 要求全局有一个应用模块对象
CAppModule _Module;

namespace osp::ui {
namespace {

// ---------------------------------------------------------------- 控件 ID

constexpr int kIdcTab = 1000; // 已废弃：外壳改为 5 个自绘导航按钮，保留常量供旧代码引用
constexpr int kIdcPagePanel = 1001;
constexpr int kIdcStatus = 1002;
constexpr int kIdcNavBase = 1200;    // 导航按钮：base + 序号（0..4）
constexpr int kIdcWinBtnBase = 1310; // 顶栏右侧四枚窗口按钮：base + 序号（0..3）

// ---------------------------------------------------------------- 外壳几何
//
// 严格照 SC 实测（不是估计）：2026-12-03 在虚拟机里用 EnumChildWindows 遍历
// Scpt.exe 的活体窗口，拿到主窗体 TScmf 的完整子控件矩形，据此逐条还原：
//
//   TScmf                          800x540（无系统标题栏，整窗自绘）
//   TMlSkinButton  32x26 @ y=0      x=669 / 702 / 735 / 768   ← 用户 / 菜单 / 最小化 / 关闭
//   TMlSkinButton 100x78 @ y=23     x=16 / 122 / 228 / 334 / 440 ← 五个页面导航
//   TMlSkinPageControl 800x398 @ y=107              ← 页面容器
//   TMlSkinLabel 482x16 @ 36,516   「版本:3.0.0.178 [Windows 10 x64 桌面环境]」
//   TMlSkinLabel 268x16 @ 524,516  「Copyright © ...」
//   TMlSkinPanel 14x14  @ 16,517                    ← 版本行前的状态小图标
//
// 这几条是硬约束：挪一个像素就不再是 1:1。之前那版「左侧功能列 + 底栏四按钮」
// 是照另一张参考图（Easy Sysprep）做的，与 SC 无关，已整体回退。
constexpr int kNavCount = 5;
constexpr int kNavX[kNavCount] = {16, 122, 228, 334, 440};
constexpr int kNavTop = 23;
constexpr int kNavWidth = 100;
constexpr int kNavHeight = 78;
constexpr int kTopBandHeight = 107;    // 顶栏（蓝底 + 导航）占到 y=106
constexpr int kPageDesignWidth = 800;  // PageControl 宽
constexpr int kPageDesignHeight = 398; // PageControl 高
constexpr int kFooterRuleY = 506;      // 页脚上沿那条 1px 分隔线
constexpr int kFooterTop = 516;        // 版本 / 版权行的上沿

// 顶栏右侧四枚窗口按钮：SC 是 32x26、贴右缘、y=0，没有最大化
constexpr int kWinBtnCount = 4;
constexpr int kWinBtnX[kWinBtnCount] = {669, 702, 735, 768};
constexpr int kWinBtnTop = 0;
constexpr int kWinBtnWidth = 32;
constexpr int kWinBtnHeight = 26;

constexpr int kMainWindowWidth = 800;
constexpr int kMainWindowHeight = 540;

// 分组框标题带高度：组内控件的 DFM Top 相对分组框**客户区**，
// 而客户区从这条带子下沿才开始。实测值 15（SC 的 TMlSkinGroupBox）。
constexpr int kGroupCaptionBand = 15;
constexpr int kIdcGroupBase = 1500; // 分组框
constexpr int kIdcFieldBase = 2000; // 字段控件：base + 页内扁平序号
constexpr int kIdcLabelBase = 6000; // 字段标签：base + 页内扁平序号
constexpr int kFieldIdLimit = 1000; // 一页最多这么多字段

std::wstring toWide(const std::string& text)
{
    if (text.empty())
    {
        return std::wstring();
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string fromWide(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr
    );
    return out;
}

std::string windowText(HWND wnd)
{
    if (wnd == nullptr)
    {
        return std::string();
    }
    const int length = ::GetWindowTextLengthW(wnd);
    std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
    ::GetWindowTextW(wnd, buffer.data(), static_cast<int>(buffer.size()));
    buffer.resize(static_cast<std::size_t>(length));
    return fromWide(buffer);
}

// 字段在某页里的扁平序号（与 PagePanel 的编号规则一致）
int indexOfField(const Page& page, const std::string& fieldId)
{
    int index = 0;
    for (const Group& group : page.groups)
    {
        for (const Field& field : group.fields)
        {
            if (field.id == fieldId)
            {
                return index;
            }
            ++index;
        }
    }
    return -1;
}

// 阶段英文 id -> 图纸上的中文标签（preinstall / install / postinstall / logon / desktop）
std::string phaseLabelOf(const std::string& phaseId)
{
    if (phaseId == "preinstall")
    {
        return "部署前";
    }
    if (phaseId == "install")
    {
        return "部署中";
    }
    if (phaseId == "postinstall")
    {
        return "部署后";
    }
    if (phaseId == "logon")
    {
        return "登录时";
    }
    if (phaseId == "desktop")
    {
        return "进桌面";
    }
    return phaseId;
}

class PagePanel;

// ---------------------------------------------------------------- 菜单命令 ID

constexpr int kIdcMenuOpenConfig = 9100;
constexpr int kIdcMenuSaveConfigAs = 9101;
constexpr int kIdcMenuExit = 9102;
constexpr int kIdcMenuScanNow = 9103;   // 与母盘系统页的「封装体检」同一个动作
constexpr int kIdcMenuRunDeploy = 9104; // 运行部署（拉起 osptd，进度进「运行」页）
constexpr int kIdcMenuTmffun = 9105;    // 高级设置（SC 的 Btn_Sysprepaset）
constexpr int kIdcMenuTmffunOem = 9106; // 高级设置 → OEM 页（SC 的 Btn_OemSet）

// 部署线程 -> 界面线程的自定义消息（回调里 new 一个对象传过来，界面线程负责 delete）
constexpr UINT kMsgDeployProgress = WM_APP + 11;
constexpr UINT kMsgDeployFinish = WM_APP + 12;
// 重建页面必须**延后**到按钮消息处理完之后：直接同步重建会把正在派发消息的那个
// 按钮自己 DestroyWindow 掉，控件窗口过程随后在已释放的内存上继续跑（偶发段错误）。
constexpr UINT kMsgRebuildPages = WM_APP + 13;
// 封装线程 -> 界面线程（同部署：回调里 new，界面线程 delete）
constexpr UINT kMsgPackProgress = WM_APP + 21;
constexpr UINT kMsgPackFinish = WM_APP + 22;

// 把窗口（含所有层级的子控件）画到 dc。
//
// 这里**不能**用「SetViewportOrgEx 设原点 + WM_PRINT」的老办法：实测在该 DIB DC 上
// 设置视口原点对 FillRect / RoundRect 完全不生效（画到了 (0,0)），于是所有子控件都
// 叠在左上角、后面的又把前面的刷白 —— 表现就是「截图里控件全丢」。
//
// 改成：每个子控件先画进自己的小 DC（原点天然是 0,0，不依赖任何坐标变换），
// 再 BitBlt 到目标位置。BitBlt 的坐标是设备坐标，不受视口影响，必定落点正确。
// 递归时把已累计的绝对偏移传下去，子控件的子控件才能摆对。
void printWindowTree(HWND parent, HDC target, int parentAbsX, int parentAbsY, COLORREF pageBg)
{
    for (HWND child = ::GetWindow(parent, GW_CHILD); child != nullptr;
         child = ::GetWindow(child, GW_HWNDNEXT))
    {
        if (::IsWindowVisible(child) == FALSE)
        {
            continue;
        }

        RECT box = {};
        ::GetWindowRect(child, &box);
        POINT origin = {box.left, box.top};
        ::MapWindowPoints(nullptr, parent, &origin, 1);
        const int absoluteX = parentAbsX + origin.x;
        const int absoluteY = parentAbsY + origin.y;

        const int width = box.right - box.left;
        const int height = box.bottom - box.top;
        if (width <= 0 || height <= 0)
        {
            continue;
        }

        HDC scratch = ::CreateCompatibleDC(target);
        HBITMAP bitmap = ::CreateCompatibleBitmap(target, width, height);
        if (scratch == nullptr || bitmap == nullptr)
        {
            if (bitmap != nullptr)
            {
                ::DeleteObject(bitmap);
            }
            if (scratch != nullptr)
            {
                ::DeleteDC(scratch);
            }
            continue;
        }
        const HGDIOBJ oldBitmap = ::SelectObject(scratch, bitmap);

        // 先把这块铺成页面底色：控件没画到的地方不该是黑的
        RECT local = {0, 0, width, height};
        HBRUSH background = ::CreateSolidBrush(pageBg);
        ::FillRect(scratch, &local, background);
        ::DeleteObject(background);

        ::SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(scratch), PRF_CLIENT | PRF_ERASEBKGND);
        ::GdiFlush();
        ::BitBlt(target, absoluteX, absoluteY, width, height, scratch, 0, 0, SRCCOPY);

        ::SelectObject(scratch, oldBitmap);
        ::DeleteObject(bitmap);
        ::DeleteDC(scratch);

        printWindowTree(child, target, absoluteX, absoluteY, pageBg);
    }
}

// ---------------------------------------------------------------- 主框架

class MainFrame : public CWindowImpl<MainFrame>
{
public:
    DECLARE_WND_CLASS(L"OSPTMainFrame")

    // 外壳：SC 用 5 个 100x78 大按钮而不是页签控件（实测 Btn_sys 等在
    // x=16/122/228/334/440、y=23）。页签控件已移除 —— 自绘外壳与页签条是两种外观，
    // 留着它只会在版面里多出一条 SC 没有的东西。
    CButton navButton[kNavCount];
    int currentNav = 0;
    // 页脚左段的两半：当前页名与状态消息，合成一条显示
    std::string currentPageTitle;
    std::string statusText;

    // 顶栏右侧四枚窗口按钮（实测 32x26 @ y=0, x=669/702/735/768）：
    // 用户 / 菜单 / 最小化 / 关闭。SC 没有最大化钮 —— 窗口是固定尺寸的对话框。
    CButton winButton[kWinBtnCount];

    PagePanel* panel = nullptr; // 由 OnCreate 创建，随窗口销毁
    // 页脚左侧那行（版本 / 状态）。用 STATIC 而不是 STATUSCLASSNAME ——
    // 后者不响应 WM_PRINT，离屏截图（--ui-shot）里会整条消失。
    CStatic statusLeft;
    CStatic statusLine;
    // 页脚右侧版权行（实测 524,516 268x16）
    CStatic footerCopyright;

    // 应用状态：页面表由配置模型构建，按钮动作可能改配置并重建页面
    config::Config cfg;
    std::vector<Page> pages;

    // 交互式运行时的状态
    std::string configPath;   // 当前配置文件名，空 = 未命名
    bool configDirty = false; // 有未保存的编辑
    CMenu mainMenu;

    // 体检页的四个态（SC 的 Pan_Scan / Pan_Scanning / Gb_ScanOutList / Gb_Repairend）
    ScanView scanView;
    sysinfo::CheckupReport scanReport; // 上一次体检的结果；没有就是“还没扫过”
    bool hasScanReport = false;
    int repairRunCount = 0;  // 「一键修复」被点的次数（冒烟用）
    int instantFixCount = 0; // 「立即处理」被点的次数（冒烟用）

    // 按钮动作的落地情况，冒烟测试按这些计数器核对「控件真的响应了」
    int scanCount = 0;
    int srsRunCount = 0;
    int taskAddCount = 0;
    int sysprepRunCount = 0;
    int shutdownIntentCount = 0;
    int restartIntentCount = 0;
    int countdownCancelCount = 0; // 完成页「返回」取消自动重启的次数

    long long messageCount = 0; // 处理过的消息数，供冒烟测试确认消息循环真的在跑

    // 全流程封装（SC 的「开始封装」）：体检 → 设置 → 应答文件 → sysprep
    PackRunner packRunner;
    bool packStarted = false;

    // 部署（运行页 / 完成页）
    DeployRunner deployRunner;
    bool deployStarted = false; // 本次会话是否跑过部署
    bool deploySucceeded = false;
    int deployFinishedTasks = 0;
    int deployTotalTasks = 0;
    std::string deployError;
    int doneCountdown = 0; // 完成页倒计时剩余秒数
    UINT_PTR doneTimer = 0;
    static constexpr UINT_PTR kDoneTimer = 0x52;
    // 冒烟测试用：为 true 时关机/重启只记录不真的执行
    bool powerActionsDryRun = false;
    int powerActionRequests = 0;

    BEGIN_MSG_MAP(MainFrame)
    MESSAGE_HANDLER(WM_CREATE, OnCreate)
    MESSAGE_HANDLER(WM_SIZE, OnSize)
    MESSAGE_HANDLER(WM_NOTIFY, OnNotify)
    MESSAGE_HANDLER(WM_COMMAND, OnCommand)
    MESSAGE_HANDLER(WM_CLOSE, OnClose)
    MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
    MESSAGE_HANDLER(WM_TIMER, OnDoneTimer)
    MESSAGE_HANDLER(kMsgDeployProgress, OnDeployProgress)
    MESSAGE_HANDLER(kMsgDeployFinish, OnDeployFinish)
    MESSAGE_HANDLER(kMsgRebuildPages, OnRebuildPages)
    MESSAGE_HANDLER(kMsgPackProgress, OnPackProgress)
    MESSAGE_HANDLER(kMsgPackFinish, OnPackFinish)
    MESSAGE_HANDLER(WM_PRINTCLIENT, OnPrintClient)
    // 外壳底色（蓝顶栏 / 过渡带 / 页脚徽标）只在 WM_ERASEBKGND 里画：
    // 这一条漏了，--ui-shot 走 WM_PRINTCLIENT 是蓝的，而真窗口是白的 —— 用户看到的
    // 就是「顶栏白底、没有页脚徽标」。WM_PRINTCLIENT 只在离屏截图时被调用。
    MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBackground)
    MESSAGE_HANDLER(WM_CTLCOLORSTATIC, OnCtlColorStatic)
    MESSAGE_HANDLER(WM_NCPAINT, OnNcPaint)
    MESSAGE_HANDLER(WM_NCACTIVATE, OnNcActivate)
    MESSAGE_HANDLER(WM_NCHITTEST, OnNcHitTest)
    END_MSG_MAP()

    LRESULT OnRebuildPages(UINT, WPARAM, LPARAM, BOOL&)
    {
        rebuildPages();
        return 0;
    }

    // 只给 --ui-shot 用：把消息排空几轮，让布局与绘制落地
    void pumpForCapture(int rounds)
    {
        MSG message = {};
        for (int i = 0; i < rounds; ++i)
        {
            while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE)
            {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
            ::Sleep(10);
        }
    }

    // 只给 --ui-shot 用：切到第 index 页并让版面重算
    void selectPageForCapture(int index)
    {
        if (index < 0 || index >= static_cast<int>(pages.size()))
        {
            return;
        }
        selectPageIndex(index);
        pumpForCapture(2);
        // 走真实交互路径（点导航按钮），不直接碰 PagePanel —— 它在 MainFrame 之后才定义
        if (index < kNavCount)
        {
            if (HWND button = navButtonHandle(index))
            {
                ::SendMessageW(button, BM_CLICK, 0, 0);
            }
        }
        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        OnSize(0, 0, MAKELPARAM(client.right, client.bottom), *reinterpret_cast<BOOL*>(&client));
        pumpForCapture(4);
    }

    // 状态条用窗口底色（BCU 那种灰条），内容区是白的
    LRESULT OnCtlColorStatic(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        HDC dc = reinterpret_cast<HDC>(wParam);
        ::SetBkMode(dc, TRANSPARENT);
        ::SetTextColor(dc, skin::palette().text);
        static HBRUSH pageBrush = ::CreateSolidBrush(skin::palette().pageBg);
        return reinterpret_cast<LRESULT>(pageBrush);
    }

    // 外壳背景，逐条照 SC 实测：整窗白底；顶栏 0..106 是蓝底横带；
    // 页脚从 y=516 起。三条边界都不加边框线 —— SC 那里靠色块分界，没有描边。
    static void paintShell(HDC dc, const RECT& client)
    {
        const skin::Palette& p = skin::palette();

        // 底色分三段，全部照 nav0_win.png 逐像素实测：
        //   0..100    顶栏平涂蓝 (26,142,255)，不是渐变
        //   101..129  由 (202,228,254) 一行行渐白到纯白（29 行实测表，见 skin.cpp）
        //   130 起    纯白
        // 这三段一起铺到底，页面容器与分组框再按行取同一份颜色，
        // 否则那条淡蓝过渡会被打成一块生硬的白。
        RECT white = {client.left, skin::kFadeBottom, client.right, client.bottom};
        HBRUSH pageBrush = ::CreateSolidBrush(p.pageBg);
        ::FillRect(dc, &white, pageBrush);
        ::DeleteObject(pageBrush);

        RECT fade = {client.left, skin::kBandHeight, client.right, skin::kFadeBottom};
        skin::fillPageBackground(dc, fade, skin::kBandHeight);

        RECT band = {client.left, client.top, client.right, skin::kBandHeight};
        HBRUSH bandBrush = ::CreateSolidBrush(p.topBand);
        ::FillRect(dc, &band, bandBrush);
        ::DeleteObject(bandBrush);

        // 页脚上沿那条 1px 分隔线：实测 y=506 通宽、色 (227,227,227)
        skin::drawLine(dc, client.left, kFooterRuleY, client.right - 1, kFooterRuleY, RGB(0xE3, 0xE3, 0xE3));

        // 顶栏右侧品牌区：SC 实测占 x 622..786, y 51..88（图形标 + 主标题 + 副标题），
        // 位置照实测，品牌字样用本项目的名字（不搬 SC 的品牌）。
        const RECT brand = {622, 50, 792, 90};
        skin::paintBrand(dc, brand, L"OpenSysprepTool", L"sysprep tool");

        // 页脚左侧蓝色圆徽（SC 实测 14x14 @ (16,517)）
        const RECT badge = {16, 517, 30, 531};
        skin::paintFooterBadge(dc, badge);
    }

    // 离屏截图用（--ui-shot）：同上，只填背景，子控件由 DefWindowProc 遍历
    LRESULT OnPrintClient(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        paintShell(reinterpret_cast<HDC>(wParam), client);
        return 0;
    }

    // 内容区刷白：所有自绘控件都假定自己坐在白色页面上（圆角外面露出来的那一圈）
    LRESULT OnEraseBackground(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        if (wParam == 0)
        {
            return 1;
        }
        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        paintShell(reinterpret_cast<HDC>(wParam), client);
        return 1;
    }

    LRESULT OnDoneTimer(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnDeployProgress(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnDeployFinish(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnPackProgress(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnPackFinish(UINT, WPARAM, LPARAM, BOOL&);

    void rebuildPages();
    void refreshSystemPage();
    void handleAction(const std::string& action, const std::string& controlId);
    void refreshStatus();
    void refreshStatusLabel();

    // 计划任务页：当前选中的行号；没有选中返回 npos
    std::size_t selectedTaskRow() const;
    // 把一段 UTF-8 文本放进剪贴板（「开始封装」给的是可粘贴的命令行）
    void copyTextToClipboard(const std::string& text) const;

    // 运行部署：把当前配置生成运行计划，拉起同目录的 osptd，进度进「运行」页
    bool startDeployment(std::string& error);
    // 开始封装：在工作线程里跑全流程，进度走状态栏
    bool startPacking(std::string& error);
    // 切换页面并刷新（导航按钮与页面面板一起动）
    void showPage(const std::string& pageId);
    // 按页序号切换：0..4 走导航按钮，5/6（运行/完成）直接切面板
    void selectPageIndex(int pageIndex);
    // 同步导航按钮的选中态
    void refreshNavState();
    // 导航按钮句柄（冒烟与 --ui-shot 用真实控件路径切换页面）
    HWND navButtonHandle(int navIndex) const;
    // 外壳排版：导航按钮按 DFM 坐标 + 页面面板铺满 + 页脚贴底
    void layoutShell();
    // 外壳控件的字体：导航按钮、页脚、状态栏统一 9pt
    void applyUiFontToShell();
    // 完成页：按结果显示成功/失败图与文案，并起倒计时
    void enterDonePage(bool success, const std::string& error);
    // 关机 / 重启（真的执行；冒烟测试只记录）
    void requestPowerAction(bool reboot);

    // 交互式运行：菜单命令与配置读写
    void applyAllPages();
    void refreshPagesFromConfig();
    void markDirty();
    void updateTitle();
    bool loadConfigFrom(const std::string& path);
    bool saveConfigTo(const std::string& path);
    bool promptOpenConfig();
    bool promptSaveConfigAs();
    void setStatus(const std::string& text);

    LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnSize(UINT, WPARAM, LPARAM lParam, BOOL&);
    LRESULT OnNotify(UINT, WPARAM, LPARAM lParam, BOOL&);
    LRESULT OnCommand(UINT, WPARAM wParam, LPARAM lParam, BOOL&);
    LRESULT OnNcPaint(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcActivate(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcHitTest(UINT, WPARAM, LPARAM, BOOL&);
    // 自绘顶栏：整窗坐标下的顶栏矩形（高度取真实非客户区上沿到客户区上沿）
    RECT captionBand() const;
    void paintCaptionOverWindow();
    // 顶栏「菜单」按钮（右上角四枚里的第二枚）弹出的下拉（文件 / 工具）
    void showShellMenu();
    void goToNextPage();
    void goToFirstPage();
    void showHelp();
    LRESULT OnClose(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL&);
};

// ---------------------------------------------------------------- 页面面板

// 一个页面 = 若干分组框，每个分组里一行一个字段（标签 + 控件）。
// 布局在 WM_SIZE / WM_VSCROLL 里手算，超出可视区用标准滚动条。
class PagePanel : public CWindowImpl<PagePanel>
{
public:
    DECLARE_WND_CLASS(L"OSPSPagePanel")

    struct ControlRef
    {
        int fieldIndex = -1; // 页内扁平序号
        HWND handle = nullptr;
        FieldKind kind = FieldKind::Info;
    };

    MainFrame* owner = nullptr;
    int currentPage = 0;
    std::vector<ControlRef> controls;
    // 悬停提示：一个 tooltip 挂本页全部控件，文本存放在 deque 里
    // （TOOLINFO 只记指针，deque 的 push_back 不会让已有元素地址失效）
    HWND tooltip = nullptr;
    std::deque<std::wstring> tooltipTexts;
    // 联动同步的重入保护：refreshText 里的 SetWindowTextW 会让 EDIT 向父窗口
    // 发 EN_CHANGE，那条通知又回到 OnCommand 触发第二次同步，两边互相覆盖，
    // 最后下拉被清成 -1。同步期间置位，OnCommand 见到就跳过同步。
    bool syncingLinked = false;
    int offsetY = 0;
    int contentHeight = 0;
    int spinAngle = 0;         // 转圈动画的当前角度，由定时器推进
    HWND spinTarget = nullptr; // 动画目标控件（Pic_RunGif），重建时刷新
    UINT_PTR spinTimer = 0;
    static constexpr UINT_PTR kSpinTimer = 0x51;

    // 从没设过字体时控件用系统默认字体，同一个版面在不同机器上宽度都不一样 ——
    // 109px 的值列在这台机器上连 "10.0.26200.9711" 都放不下。钉死 9pt 并优选
    // 微软雅黑 UI（见 OnCreate），既让坐标表有确定行高，也贴近现代 Windows 工具观感。
    HFONT uiFont = nullptr;

    // 这些控件在 --ui-shot 与真屏截图里都是 Win95 立体灰（GetWindowTheme 返回 0），
    // 说明主题没挂上。SetWindowTheme 显式指定主题类，作用等同于系统自动挂载。
    static void applyTheme(HWND control)
    {
        if (control == nullptr)
        {
            return;
        }
        wchar_t cls[64] = {};
        ::GetClassNameW(control, cls, 64);
        const std::wstring name = cls;
        if (name == L"Button")
        {
            ::SetWindowTheme(control, L"Explorer", nullptr);
        }
        else if (name == L"SysTabControl32")
        {
            ::SetWindowTheme(control, L"Explorer", nullptr);
        }
        else
        {
            ::SetWindowTheme(control, L"", L"");
        }
    }

    void applyUiFont(HWND control)
    {
        if (control != nullptr && uiFont != nullptr)
        {
            ::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), TRUE);
            applyTheme(control);
        }
    }

    // 控件 ID -> DFM 控件名（自绘时需要知道画什么）
    std::string imageIdFor(int controlId)
    {
        const int index = controlId - static_cast<int>(kIdcFieldBase);
        const Field* field = fieldAt(index);
        if (field == nullptr || field->kind != FieldKind::Image)
        {
            return std::string();
        }
        return field->id;
    }

    BEGIN_MSG_MAP(PagePanel)
    MESSAGE_HANDLER(WM_CREATE, OnCreate)
    MESSAGE_HANDLER(WM_SIZE, OnSize)
    MESSAGE_HANDLER(WM_VSCROLL, OnVScroll)
    MESSAGE_HANDLER(WM_COMMAND, OnCommand)
    MESSAGE_HANDLER(WM_NOTIFY, OnNotify)
    MESSAGE_HANDLER(WM_DRAWITEM, OnDrawItem)
    MESSAGE_HANDLER(WM_CTLCOLORSTATIC, OnCtlColorStatic)
    MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnCtlColorEdit)
    MESSAGE_HANDLER(WM_CTLCOLORLISTBOX, OnCtlColorListBox)
    MESSAGE_HANDLER(WM_ERASEBKGND, OnErasePanelBackground)
    MESSAGE_HANDLER(WM_PRINTCLIENT, OnPrintClient)
    MESSAGE_HANDLER(WM_TIMER, OnTimer)
    MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
    END_MSG_MAP()

    // 面板背景：整块铺页面底色。自绘控件的圆角外面会露出父窗口，
    // 这里不刷白就会看到一条条没擦干净的灰边。
    LRESULT OnErasePanelBackground(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        if (wParam == 0)
        {
            return 1;
        }
        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        // 页面容器顶在 y=107，正好压在 101..129 那条淡蓝过渡带上；
        // 整块刷白会在分组框标题那一条上留一道白边。按行取窗口背景色即可。
        skin::fillPageBackground(reinterpret_cast<HDC>(wParam), client, skin::windowYOf(m_hWnd));
        return 1;
    }

    // 列表单元格被列宽截断时，悬停给出完整原文。
    // 体检结果的「说明」列是一整句话，454px 的表格无论如何装不下全部；
    // 光有省略号等于把结论藏起来，所以补这条。
    LRESULT OnNotify(UINT, WPARAM, LPARAM lParam, BOOL&)
    {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        // 体检结果列表的「处理」列：点一下就修这一项（SC 的 Btn_Execute）。
        // 用 NM_CLICK 而不是 NM_DBLCLK —— 双击要选行、还容易误触，单击才像按钮。
        if (header != nullptr && header->code == NM_CLICK && owner != nullptr)
        {
            for (const ControlRef& ref : controls)
            {
                if (ref.handle != header->hwndFrom || ref.kind != FieldKind::List)
                {
                    continue;
                }
                Field* field = fieldAt(ref.fieldIndex);
                if (field == nullptr || field->rowActions.empty())
                {
                    continue;
                }
                auto* item = reinterpret_cast<NMITEMACTIVATE*>(lParam);
                if (item == nullptr || item->iItem < 0)
                {
                    continue;
                }
                const int actionColumn = static_cast<int>(field->columns.size()) - 1;
                if (item->iSubItem != actionColumn)
                {
                    continue; // 只有最后一列（处理）可点，点别的列不该触发修复
                }
                const std::size_t row = static_cast<std::size_t>(item->iItem);
                if (row < field->rowActions.size() && !field->rowActions[row].empty())
                {
                    owner->handleAction("instantFix", field->rowActions[row]);
                }
                return 0;
            }
        }
        if (header != nullptr && header->code == LVN_GETINFOTIP)
        {
            auto* info = reinterpret_cast<NMLVGETINFOTIPW*>(lParam);
            if (info != nullptr && info->pszText != nullptr && info->cchTextMax > 1)
            {
                HWND list = info->hdr.hwndFrom;
                wchar_t buffer[512] = {};
                ListView_GetItemText(
                    list, info->iItem, info->iSubItem, buffer, static_cast<int>(std::size(buffer))
                );
                wcsncpy_s(info->pszText, static_cast<std::size_t>(info->cchTextMax), buffer, _TRUNCATE);
                return 0;
            }
        }
        return 0;
    }

    // 图纸里的 TImage（Pic_RunGif / PIC_Success / PIC_Error）。SC 的位图不能搬，
    // 这里按同一矩形自绘我们自己的图案：运行页是转动的圆弧，成功页是对勾、失败页是叉。
    LRESULT OnDrawItem(UINT, WPARAM, LPARAM lParam, BOOL&)
    {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (item == nullptr || item->CtlType != ODT_STATIC)
        {
            return FALSE;
        }
        const std::string id = imageIdFor(static_cast<int>(item->CtlID));
        if (id.empty())
        {
            return FALSE;
        }

        const int width = item->rcItem.right - item->rcItem.left;
        const int height = item->rcItem.bottom - item->rcItem.top;
        HDC dc = item->hDC;
        RECT area = item->rcItem;

        // 底色与页面一致（页面是白底），否则每个自绘图片后面都是一块灰方块
        HBRUSH background = ::CreateSolidBrush(::GetSysColor(COLOR_WINDOW));
        ::FillRect(dc, &area, background);
        ::DeleteObject(background);

        const int size = (std::min)(width, height);
        const int left = area.left + (width - size) / 2;
        const int top = area.top + (height - size) / 2;
        const int right = left + size;
        const int bottom = top + size;

        if (id == "Pic_RunGif")
        {
            // 转动的圆弧：四段，靠 timer 推进起始角
            HPEN pen = ::CreatePen(PS_SOLID, (std::max)(3, size / 14), RGB(0x2F, 0x6F, 0xD0));
            HGDIOBJ oldPen = ::SelectObject(dc, pen);
            const int inset = size / 8;
            for (int i = 0; i < 4; ++i)
            {
                const int start = (spinAngle + i * 90) % 360;
                ::MoveToEx(dc, 0, 0, nullptr);
                ::AngleArc(
                    dc,
                    (left + right) / 2,
                    (top + bottom) / 2,
                    (size - inset * 2) / 2,
                    static_cast<float>(start),
                    60.0f
                );
            }
            ::SelectObject(dc, oldPen);
            ::DeleteObject(pen);
            return TRUE;
        }

        if (id == "Pic_Scan" || id == "Pic_Scanning")
        {
            // SC 体检区的示意图，逐像素量出来的（nav0_win.png，DFM 框 84x66）：
            //   显示器外框 设计坐标 (1,1)-(82,52)，圆角 2
            //   屏内再一圈 (4,3)-(79,49)
            //   颈部       (36,53)-(47,58)
            //   底座       (28,59)-(55,63)
            //   屏内闪电   轮廓多边形，跨 (17,12)-(67,40)
            //   线色       (103,103,103)，描边不成块
            //
            // 全部在 84x66 的设计空间里画，再等比缩放到实际框 ——
            // 之前用 min(宽,高) 取方形，把 84x66 的版挤成 66x66，形状整个变形。
            const double sx = static_cast<double>(width) / 84.0;
            const double sy = static_cast<double>(height) / 66.0;
            const auto dx = [&](double v) {
                return area.left + static_cast<int>(v * sx + 0.5);
            };
            const auto dy = [&](double v) {
                return area.top + static_cast<int>(v * sy + 0.5);
            };

            const int penWidth = (std::max)(1, static_cast<int>(sx + 0.5));
            HPEN pen = ::CreatePen(PS_SOLID, penWidth, RGB(0x67, 0x67, 0x67));
            HGDIOBJ oldPen = ::SelectObject(dc, pen);
            HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));

            const int radius = (std::max)(2, static_cast<int>(4 * sx + 0.5));
            ::RoundRect(dc, dx(1), dy(1), dx(82), dy(52), radius, radius);
            ::RoundRect(dc, dx(4), dy(3), dx(79), dy(49), radius, radius);
            ::RoundRect(dc, dx(36), dy(53), dx(47), dy(58), radius / 2, radius / 2);
            ::RoundRect(dc, dx(28), dy(59), dx(55), dy(63), radius, radius);

            POINT bolt[6] = {
                {dx(67), dy(12)},
                {dx(34), dy(30)},
                {dx(45), dy(30)},
                {dx(17), dy(40)},
                {dx(50), dy(22)},
                {dx(39), dy(22)},
            };
            ::Polygon(dc, bolt, 6);

            // Pic_Scanning：同一台显示器的「扫描中」态。SC 那一张是逐帧动画，位图不能搬，
            // 这里在屏幕里横一道扫描线表明正在扫 —— 总比落进兜底的红色叉号强：
            // 叉号会被读成「出错了」，与实际状态正好相反。
            if (id == "Pic_Scanning")
            {
                HPEN line = ::CreatePen(PS_SOLID, (std::max)(2, penWidth + 1), RGB(0x2F, 0x6F, 0xD0));
                ::SelectObject(dc, line);
                ::MoveToEx(dc, dx(8), dy(26), nullptr);
                ::LineTo(dc, dx(75), dy(26));
                ::DeleteObject(line);
                ::SelectObject(dc, pen); // 还原给下面的收尾逻辑
            }

            ::SelectObject(dc, oldBrush);
            ::SelectObject(dc, oldPen);
            ::DeleteObject(pen);
            return TRUE;
        }

        // 成功 / 失败：圆 + 对勾或叉
        const bool success = id == "PIC_Success";
        const COLORREF color = success ? RGB(0x2E, 0xA0, 0x43) : RGB(0xC0, 0x3A, 0x2B);
        HBRUSH fill = ::CreateSolidBrush(color);
        HPEN ring = ::CreatePen(PS_SOLID, 2, color);
        HGDIOBJ oldBrush = ::SelectObject(dc, fill);
        HGDIOBJ oldPen = ::SelectObject(dc, ring);
        ::Ellipse(dc, left + 4, top + 4, right - 4, bottom - 4);

        HPEN mark = ::CreatePen(PS_SOLID, (std::max)(3, size / 12), RGB(255, 255, 255));
        ::SelectObject(dc, mark);
        if (success)
        {
            POINT points[3] = {
                {left + size / 4, top + size / 2},
                {left + size / 2 - size / 20, bottom - size / 3},
                {right - size / 4, top + size / 3},
            };
            ::Polyline(dc, points, 3);
        }
        else
        {
            ::MoveToEx(dc, left + size / 4, top + size / 4, nullptr);
            ::LineTo(dc, right - size / 4, bottom - size / 4);
            ::MoveToEx(dc, right - size / 4, top + size / 4, nullptr);
            ::LineTo(dc, left + size / 4, bottom - size / 4);
        }
        ::SelectObject(dc, oldBrush);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(fill);
        ::DeleteObject(ring);
        ::DeleteObject(mark);
        return TRUE;
    }

    // 自绘类没有 WM_PRINTCLIENT 处理时截出来是全空的；这里只填背景，
    // 子控件交给 DefWindowProc 的 PRF_CHILDREN 去画（不要自己再遍历，会画两遍）。
    LRESULT OnPrintClient(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        // 离屏截图（--ui-shot）走 WM_PRINTCLIENT，不进 WM_ERASEBKGND。
        // 这里原先用一块静态白刷子铺满，于是页面最上面那 23 行（正压在
        // 顶栏的淡蓝过渡带上）被刷成白的 —— 截图里看就是蓝白之间一道硬边。
        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        skin::fillPageBackground(reinterpret_cast<HDC>(wParam), client, skin::windowYOf(m_hWnd));
        return 0;
    }

    // 只读文字（Static）默认用父窗口画刷填底，在分组框里会留下一条条灰底块，
    // 看上去就是「文字后面有灰条」。设成透明背景，直接画在父背景上。
    LRESULT OnCtlColorStatic(UINT, WPARAM wParam, LPARAM lParam, BOOL&)
    {
        // 禁用/只读的 EDIT（含只读 Memo）也发 WM_CTLCOLORSTATIC，不能给空画刷：
        // 实测（Win7 真屏与 Win11 --ui-shot 都能复现）拿空画刷的禁用编辑框会把
        // 上一条 cue banner 的文字画进自己框里（「同时连接数」显示成「用户密码:」）。
        // 给实色页面底色 + 禁用灰字即可。
        if (lParam != 0)
        {
            wchar_t cls[32] = {};
            ::GetClassNameW(reinterpret_cast<HWND>(lParam), cls, 32);
            if (std::wstring(cls) == L"Edit")
            {
                HDC editDc = reinterpret_cast<HDC>(wParam);
                static HBRUSH pageBrush = ::CreateSolidBrush(skin::palette().pageBg);
                ::SetBkMode(editDc, OPAQUE);
                ::SetBkColor(editDc, skin::palette().pageBg);
                ::SetTextColor(
                    editDc,
                    ::IsWindowEnabled(reinterpret_cast<HWND>(lParam)) != 0 ? skin::palette().text
                                                                           : ::GetSysColor(COLOR_GRAYTEXT)
                );
                return reinterpret_cast<LRESULT>(pageBrush);
            }
        }
        HDC dc = reinterpret_cast<HDC>(wParam);
        ::SetBkMode(dc, TRANSPARENT);
        ::SetTextColor(dc, skin::palette().text);
        // 返回空画刷 = 不填背景，让文字直接落在父窗口已画好的背景上。
        // 返回实色画刷会在白底面板上留下一条条灰块（正是之前「粗糙」的来源之一）。
        return reinterpret_cast<LRESULT>(::GetStockObject(NULL_BRUSH));
    }

    // 可编辑 EDIT 的底色/文字色（SC 实测：底 (247,248,249)、文字 (89,89,89)）
    LRESULT OnCtlColorEdit(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        HDC dc = reinterpret_cast<HDC>(wParam);
        static HBRUSH editBrush = ::CreateSolidBrush(skin::kEditBackColor);
        ::SetBkMode(dc, OPAQUE);
        ::SetBkColor(dc, skin::kEditBackColor);
        ::SetTextColor(dc, skin::palette().text);
        return reinterpret_cast<LRESULT>(editBrush);
    }

    // 下拉列表（ComboBox 展开的列表框）：SC 实测白底、文字 (89,89,89)
    LRESULT OnCtlColorListBox(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        HDC dc = reinterpret_cast<HDC>(wParam);
        static HBRUSH whiteBrush = ::CreateSolidBrush(skin::palette().controlBg);
        ::SetBkColor(dc, skin::palette().controlBg);
        ::SetTextColor(dc, skin::palette().text);
        return reinterpret_cast<LRESULT>(whiteBrush);
    }

    LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&)
    {
        // 9pt，与 BCU / 现代 Windows 工具一致：雅黑 UI 优先，机器上没有就退雅黑、
        // Segoe UI，最后才回宋体（Win7 无中文语言包时 Segoe UI 也能显示中文）。
        // 字号按屏幕 DPI 折算（9pt）：声明了 DPI 感知之后，写死 -12 在 125%/150%
        // 的屏幕上会比系统其它程序小一号。GetDeviceCaps 在 Win7 上同样可用。
        int dpiY = 96;
        if (HDC screen = ::GetDC(nullptr))
        {
            dpiY = ::GetDeviceCaps(screen, LOGPIXELSY);
            ::ReleaseDC(nullptr, screen);
        }
        const int fontHeight = -::MulDiv(9, dpiY, 72);

        for (const wchar_t* face : {L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"宋体"})
        {
            uiFont = ::CreateFontW(
                fontHeight,
                0,
                0,
                0,
                FW_NORMAL,
                FALSE,
                FALSE,
                FALSE,
                DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE,
                face
            );
            if (uiFont != nullptr)
            {
                break;
            }
        }
        rebuild();
        return 0;
    }

    // 运行页的转圈动画。**只碰缓存的控件句柄，不碰 owner->pages**：
    // 页面模型会在按钮动作里被整体重建（rebuildPages），这里再引用它就悬空 ——
    // 表现为「偶发段错误」，实测约每 20 次冒烟崩 1~3 次（关掉定时器后 20/20 稳定）。
    LRESULT OnTimer(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        if (wParam != kSpinTimer)
        {
            return 0;
        }
        if (spinTarget == nullptr || ::IsWindow(spinTarget) == FALSE)
        {
            ::KillTimer(m_hWnd, kSpinTimer);
            spinTimer = 0;
            spinTarget = nullptr;
            return 0;
        }
        spinAngle = (spinAngle + 24) % 360;
        ::InvalidateRect(spinTarget, nullptr, TRUE);
        return 0;
    }

    // 面板销毁时必须杀掉定时器：窗口没了以后 WM_TIMER 仍会投递到旧 HWND，
    // 处理函数用已经失效的状态，同样是段错误的来源之一。
    LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL&)
    {
        if (spinTimer != 0)
        {
            ::KillTimer(m_hWnd, kSpinTimer);
            spinTimer = 0;
        }
        if (tooltip != nullptr)
        {
            ::DestroyWindow(tooltip);
            tooltip = nullptr;
        }
        if (uiFont != nullptr)
        {
            ::DeleteObject(uiFont);
            uiFont = nullptr;
        }
        spinTarget = nullptr;
        owner = nullptr;
        return 0;
    }

    LRESULT OnSize(UINT, WPARAM, LPARAM lParam, BOOL&)
    {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        layout(width, height, false);
        return 0;
    }

    LRESULT OnVScroll(UINT, WPARAM wParam, LPARAM, BOOL&)
    {
        SCROLLINFO info = {};
        info.cbSize = sizeof(info);
        info.fMask = SIF_ALL;
        GetScrollInfo(SB_VERT, &info);
        int position = info.nPos;
        switch (LOWORD(wParam))
        {
        case SB_LINEUP:
            position -= 20;
            break;
        case SB_LINEDOWN:
            position += 20;
            break;
        case SB_PAGEUP:
            position -= static_cast<int>(info.nPage);
            break;
        case SB_PAGEDOWN:
            position += static_cast<int>(info.nPage);
            break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            position = info.nTrackPos;
            break;
        default:
            break;
        }
        position = (std::max)(0, position);
        if (position != offsetY)
        {
            offsetY = position;
            RECT client = {};
            ::GetClientRect(m_hWnd, &client);
            layout(client.right, client.bottom, false);
        }
        return 0;
    }

    LRESULT OnCommand(UINT, WPARAM wParam, LPARAM lParam, BOOL&)
    {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if (id < kIdcFieldBase || id >= kIdcFieldBase + kFieldIdLimit)
        {
            return 0;
        }
        const int index = id - kIdcFieldBase;
        Field* field = fieldAt(index);
        if (field == nullptr)
        {
            return 0;
        }

        switch (field->kind)
        {
        case FieldKind::Check:
            field->checked =
                (::SendMessageW(reinterpret_cast<HWND>(lParam), BM_GETCHECK, 0, 0) == BST_CHECKED);
            break;
        case FieldKind::Radio: {
            const HWND handle = reinterpret_cast<HWND>(lParam);
            field->checked = (::SendMessageW(handle, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (field->checked)
            {
                // 同组互斥：把同一分组里其它单选取消
                for (ControlRef& ref : controls)
                {
                    if (ref.handle == handle || ref.kind != FieldKind::Radio)
                    {
                        continue;
                    }
                    if (!sameGroup(ref.fieldIndex, index))
                    {
                        continue;
                    }
                    ::SendMessageW(ref.handle, BM_SETCHECK, BST_UNCHECKED, 0);
                    if (Field* other = fieldAt(ref.fieldIndex))
                    {
                        other->checked = false;
                    }
                }

                // 「每服务器」才需要同时连接数：切到「每设备或每用户」时把那个框置灰。
                // 两个单选都挂，而不是像 SC 那样只挂 Rb_EverySer 的 OnClick ——
                // 只挂一边的话，点「每设备」时框还亮着（SC 的实测行为就是这样）。
                if (field->id == "Rb_EveryOne" || field->id == "Rb_EverySer")
                {
                    const bool perServer = field->id == "Rb_EverySer";
                    for (ControlRef& ref : controls)
                    {
                        if (Field* target = fieldAt(ref.fieldIndex))
                        {
                            if (target->id == "Se_Serconut" && ref.handle != nullptr)
                            {
                                target->enabled = perServer;
                                ::EnableWindow(ref.handle, perServer ? TRUE : FALSE);
                            }
                        }
                    }
                }

                // 选中「工作组」就把域输入清掉：所见即所存，不能让保存时静默丢弃用户输入
                if (field->id == "Rb_WorkGroup")
                {
                    for (const char* domainField : {"Ed_Domain_name", "Ed_Domain_user", "Ed_Domain_pw"})
                    {
                        for (ControlRef& ref : controls)
                        {
                            if (Field* target = fieldAt(ref.fieldIndex))
                            {
                                if (target->id == domainField)
                                {
                                    target->value.clear();
                                    if (ref.handle != nullptr)
                                    {
                                        ::SetWindowTextW(ref.handle, L"");
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case FieldKind::Edit:
        case FieldKind::Number:
            field->value = windowText(reinterpret_cast<HWND>(lParam));
            break;
        case FieldKind::Combo: {
            const HWND handle = reinterpret_cast<HWND>(lParam);
            const LRESULT selected = ::SendMessageW(handle, CB_GETCURSEL, 0, 0);
            if (selected >= 0 && selected < static_cast<int>(field->options.size()))
            {
                field->comboIndex = static_cast<int>(selected);
                field->value = field->options[static_cast<std::size_t>(selected)];
            }
            break;
        }
        case FieldKind::Button:
            if (code == BN_CLICKED && owner != nullptr)
            {
                owner->handleAction(field->action, field->id);
            }
            break;
        case FieldKind::Info:
            // 可点标签（SC 的 Lab_Rescan / Lab_Rescanf）：SS_NOTIFY 会把点击变成 STN_CLICKED
            if (code == STN_CLICKED && owner != nullptr && !field->action.empty())
            {
                owner->handleAction(field->action, field->id);
            }
            break;
        default:
            break;
        }

        // 编辑类控件动过就标记「有未保存修改」（按钮只是发动作，不算编辑）
        if (owner != nullptr && field->kind != FieldKind::Button && field->kind != FieldKind::Info &&
            field->kind != FieldKind::Progress && field->kind != FieldKind::List)
        {
            owner->markDirty();
        }

        // 联动字段：改一个，另一个要跟着变。
        // 部署分辨率是三控件表达同一件事（下拉 + 宽 + 高），原来只写进模型、
        // 界面上的另外两个不动，用户看到的和实际存的不一致 —— 这是最容易
        // 让人以为「改了没生效」的那种毛病。
        if (!syncingLinked)
        {
            syncLinkedFields(index);
        }
        return 0;
    }

    // 把「同一件事被拆成多个控件」的那几组同步一下。
    // 只在当前页里找，找不到就什么都不做（页面没有这对控件时不报错）。
    void syncLinkedFields(int changedIndex)
    {
        Field* changed = fieldAt(changedIndex);
        if (changed == nullptr)
        {
            return;
        }
        // 这次同步里所有 SetWindowTextW 引发的 EN_CHANGE 都不再触发二次同步
        syncingLinked = true;
        struct Guard
        {
            bool& flag;
            ~Guard()
            {
                flag = false;
            }
        } guard{syncingLinked};

        const auto refreshText = [this](const std::string& id, const std::string& text) {
            for (ControlRef& ref : controls)
            {
                Field* target = fieldAt(ref.fieldIndex);
                if (target != nullptr && target->id == id)
                {
                    target->value = text;
                    if (ref.handle != nullptr)
                    {
                        ::SetWindowTextW(ref.handle, toWide(text).c_str());
                    }
                    return;
                }
            }
        };

        if (changed->id == "Cb_DeployResolution")
        {
            int width = 0;
            int height = 0;
            splitResolution(changed->value, width, height);
            if (width > 0 && height > 0)
            {
                refreshText("Ed_DeployResolution_Width", std::to_string(width));
                refreshText("Ed_DeployResolution_Height", std::to_string(height));
            }
            return;
        }

        if (changed->id == "Ed_DeployResolution_Width" || changed->id == "Ed_DeployResolution_Height")
        {
            int width = 0;
            int height = 0;
            Field* widthField = nullptr;
            Field* heightField = nullptr;
            for (ControlRef& ref : controls)
            {
                Field* target = fieldAt(ref.fieldIndex);
                if (target == nullptr)
                {
                    continue;
                }
                if (target->id == "Ed_DeployResolution_Width")
                {
                    widthField = target;
                }
                else if (target->id == "Ed_DeployResolution_Height")
                {
                    heightField = target;
                }
            }
            width = widthField == nullptr ? 0 : toInt(widthField->value, 0);
            height = heightField == nullptr ? 0 : toInt(heightField->value, 0);
            if (width <= 0 || height <= 0)
            {
                return; // 用户正打到一半，别拿半截数字去改下拉
            }

            // 下拉里有这一项就选中它；没有就把下拉清空（表示「自定义」）
            const std::string combo = joinResolution(width, height);
            for (ControlRef& ref : controls)
            {
                Field* target = fieldAt(ref.fieldIndex);
                if (target == nullptr || target->id != "Cb_DeployResolution")
                {
                    continue;
                }
                int found = -1;
                for (std::size_t i = 0; i < target->options.size(); ++i)
                {
                    if (target->options[i] == combo)
                    {
                        found = static_cast<int>(i);
                        break;
                    }
                }
                target->comboIndex = found;
                target->value = found >= 0 ? combo : std::string();
                if (ref.handle != nullptr)
                {
                    ::SendMessageW(ref.handle, CB_SETCURSEL, static_cast<WPARAM>(found), 0);
                }
                break;
            }
            return;
        }
    }

    // 用当前页面重建全部子控件
    void rebuild()
    {
        if (owner == nullptr)
        {
            return;
        }
        for (ControlRef& ref : controls)
        {
            if (ref.handle != nullptr)
            {
                ::DestroyWindow(ref.handle);
            }
        }
        for (HWND decoration : decorations)
        {
            if (decoration != nullptr)
            {
                ::DestroyWindow(decoration);
            }
        }
        controls.clear();
        decorations.clear();
        spinTarget = nullptr; // 控件即将销毁，动画目标随之失效
        offsetY = 0;

        if (currentPage < 0 || currentPage >= static_cast<int>(owner->pages.size()))
        {
            return;
        }
        const Page& page = owner->pages[static_cast<std::size_t>(currentPage)];

        int index = 0;
        for (std::size_t g = 0; g < page.groups.size(); ++g)
        {
            const Group& group = page.groups[g];
            // caption 为空 = 图纸这里是 Pan_* 面板（BorderSides = []），没有边框，不画分组框
            if (!group.caption.empty())
            {
                // 分组框也自绘：系统的 BS_GROUPBOX 是 Win95 细线方角，
                // 与 SC 那种圆角浮起的分组观感差得远。
                CStatic groupBox;
                groupBox.Create(
                    m_hWnd,
                    rcDefault,
                    toWide(group.caption).c_str(),
                    WS_CHILD | WS_VISIBLE | SS_LEFT,
                    0,
                    static_cast<UINT>(kIdcGroupBase + g)
                );
                applyUiFont(groupBox.m_hWnd);
                skin::attachPaint(groupBox.m_hWnd, skin::PaintRole::GroupBox);
                decorations.push_back(groupBox.m_hWnd);
            }
            else if (group.id.rfind("Pan_Line", 0) == 0)
            {
                // 图纸里两栏之间的 1px 分隔线（Pan_Line1）。丢了它，左右两栏看着是散的。
                CStatic line;
                line.Create(
                    m_hWnd,
                    rcDefault,
                    L"",
                    WS_CHILD | WS_VISIBLE | SS_LEFT,
                    0,
                    static_cast<UINT>(kIdcGroupBase + g)
                );
                skin::attachPaint(line.m_hWnd, skin::PaintRole::Separator);
                decorations.push_back(line.m_hWnd);
            }

            for (const Field& field : group.fields)
            {
                // 图纸绝对布局的控件自己就是「标签」（Lab_* 在 SC 里是独立控件），
                // 再补一行左侧说明会多出图纸上没有的东西
                if (!field.placed())
                {
                    CStatic label;
                    label.Create(
                        m_hWnd,
                        rcDefault,
                        toWide(field.label).c_str(),
                        WS_CHILD | WS_VISIBLE | SS_LEFT,
                        0,
                        static_cast<UINT>(kIdcLabelBase + index)
                    );
                    applyUiFont(label.m_hWnd);
                    skin::attachPaint(label.m_hWnd, skin::PaintRole::Label, 0);
                    decorations.push_back(label.m_hWnd);
                }

                const UINT controlId = static_cast<UINT>(kIdcFieldBase + index);
                HWND handle = nullptr;
                switch (field.kind)
                {
                case FieldKind::Info: {
                    // 图纸绝对布局的 Lab_* 是纯文本标签：不能带 3D 边框（那是编辑框的样子），
                    // 对齐也照图纸来
                    DWORD style = WS_CHILD | WS_VISIBLE | SS_LEFT;
                    DWORD exStyle = WS_EX_CLIENTEDGE;
                    // 带 action 的标签是可点的（SC 的「重新扫描」就是一枚标签）。
                    // 没有 SS_NOTIFY 的 static 根本不通知父窗口，点了毫无反应。
                    if (!field.action.empty())
                    {
                        style |= SS_NOTIFY;
                    }
                    if (field.placed())
                    {
                        exStyle = 0;
                        // 图纸里的 Lab_* 是定宽单行标签（如 109px）。不加 SS_ENDELLIPSIS 时
                        // STATIC 会把长文本折行，压到下一行字段上 —— 看上去就是「文字重叠」。
                        style |= SS_ENDELLIPSIS;
                        if (field.align == 1)
                        {
                            style = WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_ENDELLIPSIS;
                        }
                        else if (field.align == 2)
                        {
                            style = WS_CHILD | WS_VISIBLE | SS_CENTER;
                        }
                    }
                    CStatic value;
                    value.Create(m_hWnd, rcDefault, toWide(field.value).c_str(), style, exStyle, controlId);
                    handle = value.m_hWnd;
                    if (field.placed())
                    {
                        skin::attachPaint(value.m_hWnd, skin::PaintRole::Label, field.align);
                        // SC 的「立即体检，检测系统封装环境」是 20pt 大字，
                        // 实测字形高 26px、自框顶 +5 起；其余标签都是 9pt / +2。
                        if (field.id == "Btn_ScanTip1")
                        {
                            // 20pt 字在 DT_TOP 下字形还会自框顶再下探 5px，
                            // 所以这里上边距取 0，最终字形落在框顶 +5（实测 199）
                            skin::setLabelStyle(value.m_hWnd, skin::headingFont(), 0);
                        }
                    }
                    break;
                }
                case FieldKind::Check: {
                    CButton button;
                    button.Create(
                        m_hWnd,
                        rcDefault,
                        toWide(field.label).c_str(),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                        0,
                        controlId
                    );
                    button.SetCheck(field.checked ? BST_CHECKED : BST_UNCHECKED);
                    handle = button.m_hWnd;
                    // 勾选状态仍由系统维护（BS_AUTOCHECKBOX），只把画面接过来自己画
                    skin::attachPaint(handle, skin::PaintRole::Check);
                    break;
                }
                case FieldKind::Radio: {
                    CButton button;
                    button.Create(
                        m_hWnd,
                        rcDefault,
                        toWide(field.label).c_str(),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                        0,
                        controlId
                    );
                    button.SetCheck(field.checked ? BST_CHECKED : BST_UNCHECKED);
                    handle = button.m_hWnd;
                    skin::attachPaint(handle, skin::PaintRole::Radio);
                    break;
                }
                case FieldKind::Memo: {
                    // 只读多行：OEM 页的「技术支持信息」就是把要写进 oeminfo.ini 的
                    // 那几行原样摆出来给人看，编辑它没有意义（真正改的是上面几个字段）。
                    CEdit edit;
                    const DWORD style = WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE |
                        ES_READONLY | ES_AUTOVSCROLL;
                    edit.Create(m_hWnd, rcDefault, toWide(field.value).c_str(), style, 0, controlId);
                    handle = edit.m_hWnd;
                    break;
                }
                case FieldKind::Edit:
                case FieldKind::Number: {
                    CEdit edit;
                    DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
                    if (field.kind == FieldKind::Number)
                    {
                        style |= ES_NUMBER;
                    }
                    edit.Create(m_hWnd, rcDefault, toWide(field.value).c_str(), style, 0, controlId);
                    handle = edit.m_hWnd;
                    // SC 实测：编辑框边 (171,189,198)、底 (247,248,249)（底色见 OnCtlColorEdit）
                    skin::attachEditLook(handle);
                    // 图纸里这些 Ed_* 没有配套的 Lab_*，光看空框不知道填什么。
                    // 用提示文字（cue banner）把字段名放进去，不动任何坐标。
                    if (field.placed() && !field.label.empty() && field.value.empty())
                    {
                        ::SendMessageW(
                            handle,
                            EM_SETCUEBANNER,
                            TRUE,
                            reinterpret_cast<LPARAM>(toWide(field.label).c_str())
                        );
                    }
                    break;
                }
                case FieldKind::Combo: {
                    CComboBox combo;
                    combo.Create(
                        m_hWnd,
                        rcDefault,
                        nullptr,
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                        0,
                        controlId
                    );
                    for (const std::string& option : field.options)
                    {
                        combo.AddString(toWide(option).c_str());
                    }
                    if (field.comboIndex >= 0 && field.comboIndex < static_cast<int>(field.options.size()))
                    {
                        combo.SetCurSel(field.comboIndex);
                    }
                    handle = combo.m_hWnd;
                    break;
                }
                case FieldKind::Button: {
                    CButton button;
                    button.Create(
                        m_hWnd,
                        rcDefault,
                        toWide(field.label).c_str(),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                        0,
                        controlId
                    );
                    handle = button.m_hWnd;
                    // 「真正开始干活」的按钮用主色，其余用普通底：
                    // 用户一眼要能分出「这是一步操作」还是「这是个开关」。
                    // Btn_Scan 也在这个名单里 —— SC 的「封装体检」实测就是蓝色胶囊
                    // （nav0_win.png 里那块填充是纯色 (27,142,255)、圆角等于半高）。
                    const bool primary = field.id == "Btn_DeployRun" || field.id == "Btn_Syspreprun" ||
                        field.id == "Btn_Scan" || field.id == "Btn_Sysprepaset";
                    // 「高级设置」在 SC 里是 4px 小圆角的蓝色实心矩形，不是半高胶囊
                    // （实测 bbox 108x34、四角半径 4）；param 传给 paintButton 当圆角。
                    skin::attachPaint(
                        handle,
                        primary ? skin::PaintRole::PrimaryButton : skin::PaintRole::Button,
                        field.id == "Btn_Sysprepaset" ? 4 : 0
                    );
                    break;
                }
                case FieldKind::Progress: {
                    CProgressBarCtrl bar;
                    bar.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, controlId);
                    ::SendMessageW(bar.m_hWnd, PBM_SETRANGE32, 0, 100);
                    ::SendMessageW(bar.m_hWnd, PBM_SETPOS, static_cast<WPARAM>(field.progress), 0);
                    // 原生进度条只改配色，不自绘：PBM_* 的消息语义和动画都由系统管，
                    // 换成自绘反而要自己维护定时器与重绘时机
                    ::SendMessageW(
                        bar.m_hWnd, PBM_SETBARCOLOR, 0, static_cast<LPARAM>(skin::palette().accent)
                    );
                    ::SendMessageW(bar.m_hWnd, PBM_SETBKCOLOR, 0, static_cast<LPARAM>(RGB(0xEE, 0xF1, 0xF5)));
                    handle = bar.m_hWnd;
                    break;
                }
                case FieldKind::Image: {
                    // 图纸里的 TImage，图案我们自绘（SC 的位图不搬）。
                    // SS_OWNERDRAW + 父窗口画：ui_frame 在 WM_DRAWITEM 里按 field.id 选图案。
                    CStatic image;
                    image.Create(m_hWnd, rcDefault, L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, controlId);
                    handle = image.m_hWnd;
                    break;
                }
                case FieldKind::List: {
                    CListViewCtrl list;
                    list.Create(
                        m_hWnd,
                        rcDefault,
                        nullptr,
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL,
                        0,
                        controlId
                    );
                    list.SetExtendedListViewStyle(
                        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER
                    );
                    // 列宽必须按控件实际宽度分配：原来每列固定 140，
                    // 三列共 420 而控件 438，"说明" 那一列永远装不下一句中文，
                    // 全被省略号吃掉。规则：前两列定宽，剩余宽度全给最后一列。
                    {
                        const int count = static_cast<int>(field.columns.size());
                        int total = static_cast<int>(field.width) - 24; // 边框 + 竖向滚动条
                        if (total < 120)
                        {
                            total = 120;
                        }
                        std::vector<int> widths(static_cast<std::size_t>(count), 0);
                        if (count == 1)
                        {
                            widths[0] = total;
                        }
                        else if (count == 2)
                        {
                            widths[0] = total * 3 / 10;
                            widths[1] = total - widths[0];
                        }
                        else
                        {
                            // 第一列按表头文字实测宽度定，别写死 56 ——
                            // 9pt 宋体下「运行计划」四个字就装不下，会被截成「运行…」
                            widths[0] = 56;
                            {
                                HDC dc = ::GetDC(list.m_hWnd);
                                if (dc != nullptr)
                                {
                                    HGDIOBJ previous = ::SelectObject(dc, list.GetFont());
                                    SIZE extent = {};
                                    const std::wstring header = toWide(field.columns[0]);
                                    if (::GetTextExtentPoint32W(
                                            dc, header.c_str(), static_cast<int>(header.size()), &extent
                                        ) != 0)
                                    {
                                        widths[0] = (std::max)(56, static_cast<int>(extent.cx) + 18);
                                    }
                                    ::SelectObject(dc, previous);
                                    ::ReleaseDC(list.m_hWnd, dc);
                                }
                            }
                            widths[1] = 150;
                            const int rest = total - widths[0] - widths[1];
                            const int others = count - 2;
                            for (int c = 2; c < count; ++c)
                            {
                                widths[static_cast<std::size_t>(c)] = rest / others;
                            }
                            widths[static_cast<std::size_t>(count - 1)] += rest - (rest / others) * others;
                        }
                        for (std::size_t c = 0; c < field.columns.size() && c < widths.size(); ++c)
                        {
                            list.InsertColumn(
                                static_cast<int>(c),
                                toWide(field.columns[c]).c_str(),
                                LVCFMT_LEFT,
                                widths[c],
                                static_cast<int>(c)
                            );
                        }
                        // 单元格放不下的长句靠悬停提示补全；行分隔线让三列不至于糊成一段
                        list.SetExtendedListViewStyle(
                            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES | LVS_EX_INFOTIP,
                            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES | LVS_EX_INFOTIP
                        );
                    }
                    for (const std::vector<std::string>& row : field.rows)
                    {
                        const int item = list.GetItemCount();
                        std::wstring first = row.empty() ? std::wstring() : toWide(row[0]);
                        list.InsertItem(item, first.c_str());
                        for (std::size_t c = 1; c < row.size(); ++c)
                        {
                            list.SetItemText(item, static_cast<int>(c), toWide(row[c]).c_str());
                        }
                    }
                    handle = list.m_hWnd;
                    break;
                }
                }

                // 动画定时器只认句柄：页面模型可能被整体重建，句柄在控件销毁时失效
                if (field.id == "Pic_RunGif")
                {
                    spinTarget = handle;
                }

                // 图纸里靠 Visible 二选一的控件（成功/失败图与文案）：初始按模型隐藏；
                // 分组框 Visible=False（SC 那些「点按钮才显示」的堆叠面板）时连子控件一起藏，
                // 否则几块 572x352 的面板会全部叠在同一矩形上。
                if (handle != nullptr && (!field.visible || !group.visible))
                {
                    ::ShowWindow(handle, SW_HIDE);
                }
                // 有意义的输入才可编辑：模型说不可用就置灰，别让用户填了发现不生效
                if (handle != nullptr && !field.enabled)
                {
                    ::EnableWindow(handle, FALSE);
                }

                applyUiFont(handle);
                ControlRef ref;
                ref.fieldIndex = index;
                ref.handle = handle;
                ref.kind = field.kind;
                controls.push_back(ref);
                ++index;
            }
        }

        // 控件建完再统一挂悬停提示：提示文本里既有取值全文（值列 184px 装不下
        // 「Windows 10 Pro for Workstations」这类长值），也有 Field::note——
        // 那些「为什么这个开关不生效 / 这个按钮到底做什么」的解释原本只存在于
        // 代码注释和走查文档里，用户在界面上一个字都看不到。
        refreshTooltips();
    }

    // ---------------------------------------------------------------- 悬停提示

    // 一句提示：能读的控件给「完整取值」，其余给取值依据（Field::note）
    static std::wstring tooltipTextFor(const Field& field)
    {
        std::string text;
        if (field.kind == FieldKind::Info && !field.value.empty())
        {
            text = field.value;
            if (!field.note.empty())
            {
                text += "\n\n" + field.note;
            }
        }
        else
        {
            text = field.note;
        }
        return toWide(text);
    }

    void refreshTooltips()
    {
        if (tooltip != nullptr)
        {
            ::DestroyWindow(tooltip);
            tooltip = nullptr;
        }
        tooltipTexts.clear();
        if (controls.empty())
        {
            return;
        }

        tooltip = ::CreateWindowExW(
            WS_EX_TOPMOST,
            TOOLTIPS_CLASSW,
            nullptr,
            WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            m_hWnd,
            nullptr,
            ::GetModuleHandleW(nullptr),
            nullptr
        );
        if (tooltip == nullptr)
        {
            return;
        }
        // 长串要能折行，否则「Windows 10 Pro for Workstations」+ 说明会拉成一条超宽浮条
        ::SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 420);
        ::SendMessageW(tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 700);

        for (const ControlRef& ref : controls)
        {
            const Field* field = fieldAt(ref.fieldIndex);
            if (field == nullptr || ref.handle == nullptr)
            {
                continue;
            }
            std::wstring text = tooltipTextFor(*field);
            if (text.empty())
            {
                continue;
            }
            // deque 承载文本：push_back 不会让已有元素的地址失效（vector 会，
            // 而 TOOLINFO 只存指针，重新分配就等于让先前注册的提示指向垃圾）
            tooltipTexts.push_back(std::move(text));

            TOOLINFOW info = {};
            info.cbSize = sizeof(info);
            info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            info.hwnd = m_hWnd;
            info.uId = reinterpret_cast<UINT_PTR>(ref.handle);
            info.lpszText = tooltipTexts.back().data();
            ::SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        }
    }

    // 一页的扁平字段序号 -> 字段
    Field* fieldAt(int index)
    {
        if (owner == nullptr || currentPage < 0 || currentPage >= static_cast<int>(owner->pages.size()))
        {
            return nullptr;
        }
        Page& page = owner->pages[static_cast<std::size_t>(currentPage)];
        int cursor = 0;
        for (Group& group : page.groups)
        {
            for (Field& field : group.fields)
            {
                if (cursor == index)
                {
                    return &field;
                }
                ++cursor;
            }
        }
        return nullptr;
    }

    // 两个扁平序号是否属于同一个分组框（单选互斥只在组内生效）
    bool sameGroup(int a, int b) const
    {
        if (owner == nullptr || currentPage < 0 || currentPage >= static_cast<int>(owner->pages.size()))
        {
            return false;
        }
        const Page& page = owner->pages[static_cast<std::size_t>(currentPage)];
        const auto groupOf = [&page](int index) -> int {
            int cursor = 0;
            for (std::size_t g = 0; g < page.groups.size(); ++g)
            {
                for (std::size_t f = 0; f < page.groups[g].fields.size(); ++f)
                {
                    if (cursor == index)
                    {
                        return static_cast<int>(g);
                    }
                    ++cursor;
                }
            }
            return -1;
        };
        return groupOf(a) == groupOf(b);
    }

    HWND controlAt(int index) const
    {
        for (const ControlRef& ref : controls)
        {
            if (ref.fieldIndex == index)
            {
                return ref.handle;
            }
        }
        return nullptr;
    }

    // 手算布局：分组框竖着摞，组内一行一个字段
    void layout(int width, int height, bool strictSize)
    {
        (void)strictSize;
        if (owner == nullptr || currentPage < 0 || currentPage >= static_cast<int>(owner->pages.size()))
        {
            return;
        }
        const Page& page = owner->pages[static_cast<std::size_t>(currentPage)];

        // 图纸绝对布局页：坐标在 800x398 设计空间里，按客户区宽度等比缩放。
        // 这类页不滚动、也不做纵向堆叠（SC 的页签本身就是固定版面）。
        //
        // 两层坐标：分组框用 Group 的绝对矩形；组内控件用 Field 的**相对**坐标
        // （DFM 里 GroupBox 子控件的 Left/Top 就是相对分组框的）。
        if (page.dfmLayout && page.clientWidth > 0 && page.clientHeight > 0)
        {
            const double scale = static_cast<double>(width) / static_cast<double>(page.clientWidth);
            int index = 0;
            for (std::size_t g = 0; g < page.groups.size(); ++g)
            {
                const Group& group = page.groups[g];
                const int groupX = static_cast<int>(group.x * scale);
                const int groupY = static_cast<int>(group.y * scale);

                if (group.placed())
                {
                    if (HWND box = GetDlgItem(static_cast<int>(kIdcGroupBase + g)))
                    {
                        ::SetWindowPos(
                            box,
                            nullptr,
                            groupX,
                            groupY,
                            (std::max)(1, static_cast<int>(group.width * scale)),
                            (std::max)(1, static_cast<int>(group.height * scale)),
                            SWP_NOZORDER | SWP_NOACTIVATE
                        );
                        ::ShowWindow(box, group.visible ? SW_SHOW : SW_HIDE);
                    }
                }

                const int originX = group.placed() ? groupX : 0;
                const int originY = group.placed() ? groupY : 0;
                for (const Field& field : group.fields)
                {
                    HWND control = controlAt(index);
                    if (control != nullptr && field.placed())
                    {
                        // 组内控件的 DFM Top 是相对分组框**客户区**的，而客户区从
                        // 标题带下沿才开始 —— 不补这一段，整组控件会比 SC 高 15px。
                        // 这个 15 是实测出来的：SC 里 Gb_Osbasicinfo 顶在 y=9、
                        // 第一行标签 DFM Top=10，而运行时 GetWindowRect 给出 y=34，
                        // 9 + 15 + 10 = 34。逐行验证 9 行全部吻合（含 24px 那一档）。
                        const int bandOffset = group.placed() ? kGroupCaptionBand : 0;
                        ::SetWindowPos(
                            control,
                            nullptr,
                            originX + static_cast<int>(field.x * scale),
                            originY + bandOffset + static_cast<int>(field.y * scale),
                            (std::max)(1, static_cast<int>(field.width * scale)),
                            (std::max)(1, static_cast<int>(field.height * scale)),
                            SWP_NOZORDER | SWP_NOACTIVATE
                        );
                    }
                    ++index;
                }
            }
            contentHeight = height;
            SCROLLINFO info = {};
            info.cbSize = sizeof(info);
            info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            info.nMin = 0;
            // nMax 是「最大滚动位置」，不是「内容高度」。原来写 nMax=height 而
            // nPage 也是 height，可滚范围就成了 1 像素 —— 面板永远挂着一条竖向
            // 滚动条，17px 宽度被它吃掉，而版面是按面板客户区宽度等比缩放的，
            // 于是整页被缩到 0.979 倍：分组框 352 高变成 344、列表最后一行被裁。
            // 内容装得下时必须是 nMax = height - 1，滚动条才不出现。
            info.nMax = (std::max)(height - 1, 0);
            info.nPage = static_cast<UINT>((std::max)(height, 1));
            info.nPos = 0;
            SetScrollInfo(SB_VERT, &info, TRUE);
            return;
        }

        const int margin = 10;
        const int labelWidth = 170;
        const int rowHeight = 24;
        const int rowGap = 4;
        const int groupHeader = 22;
        const int groupBottom = 10;

        int y = margin - offsetY;
        int index = 0;
        for (std::size_t g = 0; g < page.groups.size(); ++g)
        {
            const Group& group = page.groups[g];
            int groupHeight = groupHeader + groupBottom;
            for (const Field& field : group.fields)
            {
                groupHeight += rowHeight + rowGap;
                if (field.kind == FieldKind::List)
                {
                    groupHeight += 120;
                }
            }

            HWND groupBox = GetDlgItem(static_cast<int>(kIdcGroupBase + g));
            if (groupBox != nullptr)
            {
                ::SetWindowPos(
                    groupBox,
                    nullptr,
                    margin,
                    y,
                    width - margin * 2,
                    groupHeight,
                    SWP_NOZORDER | SWP_NOACTIVATE
                );
            }

            int rowY = y + groupHeader;
            for (const Field& field : group.fields)
            {
                HWND label = GetDlgItem(kIdcLabelBase + index);
                HWND control = controlAt(index);
                const int controlHeight =
                    field.kind == FieldKind::List ? 140 : (field.kind == FieldKind::Progress ? 18 : 22);
                if (label != nullptr)
                {
                    ::SetWindowPos(
                        label,
                        nullptr,
                        margin + 8,
                        rowY + 3,
                        labelWidth - 12,
                        18,
                        SWP_NOZORDER | SWP_NOACTIVATE
                    );
                }
                if (control != nullptr)
                {
                    int controlWidth = width - margin * 2 - labelWidth - 20;
                    if (field.kind == FieldKind::Check || field.kind == FieldKind::Radio)
                    {
                        controlWidth = (std::max)(200, controlWidth);
                    }
                    if (field.kind == FieldKind::Button)
                    {
                        controlWidth = 140;
                    }
                    ::SetWindowPos(
                        control,
                        nullptr,
                        margin + labelWidth,
                        rowY,
                        controlWidth,
                        controlHeight,
                        SWP_NOZORDER | SWP_NOACTIVATE
                    );
                    if (field.kind == FieldKind::Combo)
                    {
                        // 下拉列表拉下来时的高度
                        ::SendMessageW(control, CB_SETDROPPEDWIDTH, (WPARAM)(controlWidth + 60), 0);
                    }
                }
                rowY += rowHeight + rowGap;
                if (field.kind == FieldKind::List)
                {
                    rowY += 120;
                }
                ++index;
            }

            y += groupHeight + 8;
            (void)height;
        }

        contentHeight = y + offsetY + margin;

        SCROLLINFO info = {};
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        // 同 DFM 页：nMax 取 contentHeight - 1，否则内容刚好装得下时也挂着滚动条
        info.nMax = (std::max)(contentHeight - 1, 0);
        info.nPage = static_cast<UINT>((std::max)(height, 1));
        info.nPos = offsetY;
        SetScrollInfo(SB_VERT, &info, TRUE);
    }

    void setPage(int index)
    {
        currentPage = index;
        rebuild();

        // 只有运行页需要动画定时器，切到别的页要停掉，免得白跑
        bool needsSpin = false;
        if (index >= 0 && index < static_cast<int>(owner->pages.size()))
        {
            for (const Group& group : owner->pages[static_cast<std::size_t>(index)].groups)
            {
                for (const Field& field : group.fields)
                {
                    if (field.id == "Pic_RunGif")
                    {
                        needsSpin = true;
                    }
                }
            }
        }
        if (needsSpin && spinTimer == 0)
        {
            spinTimer = ::SetTimer(m_hWnd, kSpinTimer, 80, nullptr);
        }
        else if (!needsSpin && spinTimer != 0)
        {
            ::KillTimer(m_hWnd, kSpinTimer);
            spinTimer = 0;
        }

        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        layout(client.right, client.bottom, false);
    }

private:
    std::vector<HWND> decorations; // 分组框与标签，重建时一并销毁
};

// ---------------------------------------------------------------- 框架实现

void MainFrame::rebuildPages()
{
    // 体检结果缓存起来：每次改个配置就重跑一遍体检，既慢又会让「扫过没扫过」这件事丢掉
    if (!hasScanReport)
    {
        scanReport = osp::sysinfo::collect();
        hasScanReport = true;
    }
    pages = pagesFromConfig(cfg, scanReport, scanView);
    if (panel != nullptr)
    {
        panel->setPage(panel->currentPage);
    }
}

// 只重建母盘系统页并按当前状态重排：体检 / 修复都要走这条，
// 不重建整页表（配置页上的编辑不能被冲掉）
void MainFrame::refreshSystemPage()
{
    if (Page* page = findPage(pages, "system"))
    {
        *page = systemPage(scanReport, scanView);
    }
    if (panel != nullptr && panel->currentPage == 0)
    {
        panel->rebuild();
        RECT client = {};
        ::GetClientRect(panel->m_hWnd, &client);
        panel->layout(client.right, client.bottom, false);
        // 立刻刷一帧：「正在扫描,请稍候...」这种中间态不刷就根本看不到
        ::UpdateWindow(panel->m_hWnd);
    }
}

// ---------------------------------------------------------------- 计划任务：选中行 / 剪贴板

std::size_t MainFrame::selectedTaskRow() const
{
    const Page* tasks = findPage(pages, "tasks");
    if (tasks == nullptr || panel == nullptr)
    {
        return static_cast<std::size_t>(-1);
    }
    const int flat = indexOfField(*tasks, "Lv_Tasklist");
    HWND list = panel->controlAt(flat);
    if (list == nullptr)
    {
        return static_cast<std::size_t>(-1);
    }
    // 多行被选中时只删最上面那一行：删多行会让用户搞不清到底删了什么
    const LRESULT row = ::SendMessageW(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED);
    if (row < 0)
    {
        return static_cast<std::size_t>(-1);
    }
    return static_cast<std::size_t>(row);
}

void MainFrame::copyTextToClipboard(const std::string& text) const
{
    if (text.empty() || !::OpenClipboard(m_hWnd))
    {
        return;
    }
    ::EmptyClipboard();
    const std::wstring wide = toWide(text);
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, bytes))
    {
        if (void* target = ::GlobalLock(memory))
        {
            std::memcpy(target, wide.c_str(), bytes);
            ::GlobalUnlock(memory);
            if (::SetClipboardData(CF_UNICODETEXT, memory) != nullptr)
            {
                memory = nullptr; // 剪贴板接管所有权
            }
        }
        if (memory != nullptr)
        {
            ::GlobalFree(memory);
        }
    }
    ::CloseClipboard();
}

void MainFrame::handleAction(const std::string& action, const std::string& controlId)
{
    if (action == "scan")
    {
        // 重新体检：先切到「正在扫描,请稍候...」并画出来，再真去采集。
        // 顺序不能反 —— 反了用户看到的永远只有结果，中间态一闪都没有，
        // 与 SC 的 Pan_Scanning 不一样。
        ++scanCount;
        scanView = ScanView();
        scanView.stage = ScanStage::Scanning;
        refreshSystemPage();
        scanReport = osp::sysinfo::collect();
        hasScanReport = true;
        scanView.stage = ScanStage::Results;
        refreshSystemPage();
        setStatus("体检完成");
    }
    else if (action == "repair")
    {
        // 一键修复（SC 的 Btn_OsRepair）：把体检里能自动修的项一次修完。
        // 判定与执行都在 core/repair，与 --repair 共用同一份实现。
        ++repairRunCount;
        if (!hasScanReport)
        {
            setStatus("请先做一次封装体检");
            return;
        }
        const repair::Plan plan = repair::build(scanReport.checks);
        if (!plan.ok)
        {
            setStatus("一键修复失败：" + plan.error);
            return;
        }
        if (plan.fixable.empty())
        {
            setStatus("没有可自动修复的项，剩下的需要手动处理");
            return;
        }
        if (powerActionsDryRun)
        {
            // 冒烟里绝不真改注册表：只记意图
            setStatus("（冒烟）已记录一键修复的意图：" + std::to_string(plan.fixable.size()) + " 项");
            return;
        }
        scanView.busyId.clear();
        const repair::Result result = repair::execute(plan);
        if (result.ok)
        {
            scanView.fixedIds.clear();
            for (const repair::Item& item : plan.fixable)
            {
                scanView.fixedIds.push_back(item.checkId);
            }
            scanView.repairedCount = result.fixed;
            scanView.stage = ScanStage::Repaired;
            setStatus("优化完成，已修复 " + std::to_string(result.fixed) + " 个问题");
        }
        else
        {
            setStatus("一键修复失败：" + result.error);
        }
        refreshSystemPage();
        configDirty = false;
    }
    else if (action == "instantFix")
    {
        // 立即处理（SC 的 Btn_Execute）：只修被点的那一项。
        // controlId 是体检项 id，由列表「处理」列的点击带过来。
        ++instantFixCount;
        if (!hasScanReport)
        {
            setStatus("请先做一次封装体检");
            return;
        }
        if (powerActionsDryRun)
        {
            setStatus("（冒烟）已记录立即处理的意图：" + controlId);
            return;
        }
        const repair::Plan plan = repair::buildOne(scanReport.checks, controlId);
        if (!plan.ok)
        {
            setStatus(plan.error);
            return;
        }
        if (plan.fixable.empty())
        {
            setStatus("这一项已经正常，无需处理");
            return;
        }
        // 先把「执行中...」画出来再动手：执行是同步的，不先刷一帧就看不到这个状态
        scanView.busyId = controlId;
        refreshSystemPage();
        const repair::Result result = repair::execute(plan);
        scanView.busyId.clear();
        if (result.ok && result.fixed > 0)
        {
            if (std::find(scanView.fixedIds.begin(), scanView.fixedIds.end(), controlId) ==
                scanView.fixedIds.end())
            {
                scanView.fixedIds.push_back(controlId);
            }
            scanView.repairedCount += result.fixed;
            setStatus("已修复 1 项：" + controlId);
        }
        else
        {
            // 失败要说清楚原因，不能静默停在「立即处理」上让人反复点
            setStatus("处理失败：" + (result.error.empty() ? std::string("这一项没能修好") : result.error));
        }
        refreshSystemPage();
    }
    else if (action == "scanDone")
    {
        // 完成(&E)：回到「封装体检」初始页。结果不留在页面上，下次体检重新铺。
        scanView = ScanView();
        refreshSystemPage();
        setStatus("已返回封装体检");
    }
    else if (action == "advancedSettings")
    {
        // 冒烟必须早早退出：TMFFUN 是模态窗体，一开就卡住冒烟脚本的驱动循环
        // （实测：--ui-smoke-test 挂在第一条命令上不再往下走）。
        // 和 --repair / 部署一样，冒烟下只记意图。
        if (powerActionsDryRun)
        {
            setStatus("（冒烟）已记录打开高级设置的意图");
            return;
        }
        // DFM 里「高级设置(&A)」是 TMlSkinColorButton。SC 点它打开 TMFFUN 总窗体；
        // 我们已经有 tmffun.cpp（18 个页签），这里直接调起来，别让它点了没反应。
        const int initialTab = osp::ui::tmffunTabIndex("MlSkinTabSheet3");
        if (osp::ui::showTmffunDialog(m_hWnd, cfg, initialTab))
        {
            configDirty = true;
            refreshStatus();
        }
    }
    else if (action == "pickDeployImage" || action == "pickFontColor")
    {
        // GetOpenFileNameW 是系统模态对话框，冒烟下一打开就再也回不来。
        if (powerActionsDryRun)
        {
            setStatus("（冒烟）已记录选择文件的意图");
            return;
        }
        const bool isImage = action == "pickDeployImage";
        const wchar_t* filter =
            isImage ? L"图片文件\0*.bmp;*.jpg;*.png\0所有文件\0*.*\0\0" : L"所有文件\0*.*\0\0";
        wchar_t path[MAX_PATH] = {};
        OPENFILENAMEW dialog = {};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = m_hWnd;
        dialog.lpstrFilter = filter;
        dialog.lpstrFile = path;
        dialog.nMaxFile = MAX_PATH;
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (isImage)
        {
            dialog.lpstrTitle = L"选择部署背景图片";
        }
        if (::GetOpenFileNameW(&dialog) != 0)
        {
            // 图片路径直接写回 Ed_PicPath；取色按钮本身要的是颜色值，
            // 选文件没意义，这里只说明现状（颜色输入框仍是手填）。
            if (isImage)
            {
                // 写回模型而不是直接 SetWindowText：模型是唯一真相，
                // 面板重建时会从模型取文字，只改控件会被下次重建冲掉。
                // 这个文件里只有 toWide，没有 toUtf8；路径要存成 UTF-8 才能进 cfg.json
                const int need = ::WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
                std::string utf8(need > 0 ? static_cast<std::size_t>(need - 1) : 0, '\0');
                if (need > 1)
                {
                    ::WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8.data(), need, nullptr, nullptr);
                }
                cfg.deploy.backgroundImage = utf8;
                if (panel != nullptr)
                {
                    panel->rebuild();
                    RECT client = {};
                    ::GetClientRect(panel->m_hWnd, &client);
                    panel->layout(client.right, client.bottom, false);
                }
                configDirty = true;
                setStatus("已选择部署背景图片");
            }
        }
        else if (!isImage)
        {
            osp::ui::showMessageDialog(
                m_hWnd,
                "取色器还没接上系统的 ChooseColor 对话框。\n\n"
                "现在可以：直接在「部署文字颜色」输入框里填 #RRGGBB，或留空用默认色。",
                osp::ui::MessageKind::Info
            );
        }
    }
    else if (action == "srsRun")
    {
        // 只暂存意图：真正执行要由 --inject-drivers --execute 走 M6 的路径。
        // 但「点了什么都不发生」跟坏掉没有区别，所以要把选择结果和下一步当面说清楚。
        ++srsRunCount;
        if (powerActionsDryRun)
        {
            setStatus("（冒烟）已记录驱动注入意图");
            return;
        }

        std::string target = "(本机分区)";
        std::string source;
        bool manual = false;
        if (const Page* system = findPage(pages, "system"))
        {
            if (const Field* byDiy = findField(*system, "RB_Loaddiy"))
            {
                manual = byDiy->checked;
            }
            const Field* drive = findField(*system, "Cb_osDrives");
            if (drive != nullptr && drive->comboIndex >= 0 &&
                static_cast<std::size_t>(drive->comboIndex) < drive->options.size())
            {
                target = drive->options[static_cast<std::size_t>(drive->comboIndex)];
            }
            const Field* dir = findField(*system, "Ed_Loaddiy");
            source = dir == nullptr ? std::string() : dir->value;
        }
        if (source.empty())
        {
            source = manual ? std::string("(未填写驱动目录)") : std::string("(随盘 SRS 驱动)");
        }

        std::string text = "这里只记录意图，不会真的往映像里注入驱动。\n\n";
        text += "当前选择：\n";
        text += "  驱动来源：" + source + "\n";
        text += "  目标分区：" + target + "\n\n";
        text += "真正注入要在命令行里显式执行（需先把目标映像挂到某个盘符）：\n";
        text += "  ospt --inject-drivers --image <挂载点> --";
        text += manual ? "driver <驱动目录>" : "srs <驱动目录>";
        text += " --execute\n";
        osp::ui::showMessageDialog(m_hWnd, text, osp::ui::MessageKind::Info);
        setStatus("已记录驱动注入意图（未执行）");
    }
    else if (action == "addTask")
    {
        // 图纸 TTLMF：任务不是在页面上直接填的，而是在这个 740x400 的对话框里编辑。
        // 页面上那一排字段仍然保留（作为快速草稿），这里用它们当对话框初值。
        const Page* tasks = findPage(pages, "tasks");
        if (tasks == nullptr)
        {
            return;
        }
        config::RunPlanTask draft = taskFromPage(*tasks);
        osp::ui::TaskDraft dialogDraft;
        dialogDraft.phase = draft.phase;
        dialogDraft.type = draft.type;
        dialogDraft.windowStyle = draft.windowStyle;
        dialogDraft.waitMode = draft.waitMode;
        dialogDraft.waitSeconds = draft.waitSeconds;
        dialogDraft.cleanup = draft.cleanup;
        dialogDraft.target = draft.target;
        dialogDraft.arguments = draft.arguments;

        // 冒烟测试里不弹模态框（会死等用户点击）：直接按页面上的草稿添加，
        // 按钮的响应照样能被验收覆盖
        const bool accepted = powerActionsDryRun || osp::ui::showTaskDialog(m_hWnd, dialogDraft);
        if (accepted)
        {
            if (!powerActionsDryRun)
            {
                draft.phase = dialogDraft.phase;
                draft.type = dialogDraft.type;
                draft.windowStyle = dialogDraft.windowStyle;
                draft.waitMode = dialogDraft.waitMode;
                draft.waitSeconds = dialogDraft.waitSeconds;
                draft.cleanup = dialogDraft.cleanup;
                draft.target = dialogDraft.target;
                draft.arguments = dialogDraft.arguments;
            }
            cfg.runPlan.push_back(draft);
            ++taskAddCount;
            ::PostMessageW(m_hWnd, kMsgRebuildPages, 0, 0);
        }
    }
    else if (action == "sysprepRun")
    {
        // 「开始封装」= SC 的 Btn_Syspreprun：点一下就从体检跑到关机。
        // 冒烟会点一遍所有按钮，而封装不可逆，所以冒烟态只记录意图、绝不真跑。
        ++sysprepRunCount;
        if (powerActionsDryRun)
        {
            setStatus("（冒烟）封装意图已记录，未执行封装");
            return;
        }
        if (packRunner.running())
        {
            setStatus("封装正在进行，请等待完成");
            return;
        }

        for (const Page& page : pages)
        {
            if (page.configPage)
            {
                applyTo(page, cfg);
            }
        }

        // 先算一遍再做一次确认。直接点下去就开跑，等于把「不可逆」这件事当没写。
        osp::pipeline::Options options;
        options.cfg = cfg;
        const osp::pipeline::Report preview = osp::pipeline::plan(options);

        if (preview.blocked)
        {
            std::string text =
                "现在有 " + std::to_string(preview.blockers.size()) + " 项阻塞，封装不会开始：\n\n";
            for (const std::string& blocker : preview.blockers)
            {
                text += "  · " + blocker + "\n";
            }
            text += "\n处理完再点「开始封装」。";
            osp::ui::showMessageDialog(m_hWnd, text, osp::ui::MessageKind::Info);
            setStatus("封装前检查未通过，未执行封装");
            return;
        }

        int willRun = 0;
        for (const osp::pipeline::Stage& stage : preview.stages)
        {
            if (stage.state == osp::pipeline::StageState::Pending)
            {
                ++willRun;
            }
        }

        std::string text = "即将开始封装：将执行 " + std::to_string(willRun) +
            " 步，然后调用系统 sysprep 通用化。\n\n命令行：\n  " + preview.commandLine +
            "\n\n封装会重置系统并关机，且不可撤销。确定现在开始吗？";
        if (!osp::ui::showMessageDialog(m_hWnd, text, osp::ui::MessageKind::Confirm).confirmed)
        {
            setStatus("已取消封装");
            return;
        }

        std::string error;
        if (!startPacking(error))
        {
            osp::ui::showMessageDialog(m_hWnd, "封装没能开始：" + error, osp::ui::MessageKind::Info);
            setStatus("封装没能开始");
            return;
        }
        setStatus("正在封装…");
    }
    else if (action == "delTask")
    {
        // 不设 dryRun 闸：删的只是 cfg.runPlan 里的一行，不动系统 —— 和『添加』同级。
        // 冒烟必须能验到「删掉的正是选中那一行」，否则这条路径等于没测。
        const std::size_t row = selectedTaskRow();
        if (row == static_cast<std::size_t>(-1))
        {
            // 冒烟不能弹模态框（会死等用户点击），只走状态栏
            if (powerActionsDryRun)
            {
                setStatus("（冒烟）未选中行，未删除任何任务");
                return;
            }
            osp::ui::showMessageDialog(
                m_hWnd,
                "请先在任务列表里点中要删除的那一行。\n\n"
                "误加的任务不会自己消失——它会在部署时真的执行。",
                osp::ui::MessageKind::Info
            );
            return;
        }
        if (row >= cfg.runPlan.size())
        {
            setStatus("列表已变化，请重新选择要删除的行");
            return;
        }
        cfg.runPlan.erase(cfg.runPlan.begin() + static_cast<std::ptrdiff_t>(row));
        configDirty = true;
        updateTitle();
        ::PostMessageW(m_hWnd, kMsgRebuildPages, 0, 0);
        setStatus(
            "已删除第 " + std::to_string(row + 1) + " 行任务（共 " + std::to_string(cfg.runPlan.size()) +
            " 行）"
        );
    }
    else if (action == "cancelCountdown")
    {
        // 完成页的「返回(&B)」：图纸的倒计时文案写着「如需取消请点“返回”」，
        // 所以这个按钮必须真的能取消自动重启，否则文案就是空头支票。
        if (doneTimer != 0)
        {
            ::KillTimer(m_hWnd, kDoneTimer);
            doneTimer = 0;
        }
        doneCountdown = 0;
        ++countdownCancelCount;

        if (powerActionsDryRun)
        {
            setStatus("（冒烟）已取消自动重启的倒计时");
            return;
        }

        // 文案别再显示「N 秒后重启」—— 已经取消了，那句话现在是假的
        if (Page* done = findPage(pages, "done"))
        {
            for (Group& group : done->groups)
            {
                for (Field& field : group.fields)
                {
                    if (field.id == "Lab_Countdown")
                    {
                        field.value = "已取消自动重启。修正配置后可以重新部署。";
                        field.visible = true;
                        const int flat = indexOfField(*done, field.id);
                        if (flat >= 0)
                        {
                            if (HWND control = panel->controlAt(flat))
                            {
                                ::SetWindowTextW(control, toWide(field.value).c_str());
                            }
                        }
                    }
                }
            }
        }
        // 回到「部署过程」：用户点返回就是为了改配置再试一次
        showPage("deploy");
        setStatus("已取消自动重启，可以修改配置后重新部署");
    }
    else if (action == "afterShutdown")
    {
        // 完成页的「关机(&T)」——图纸上就是立刻关机，不是只记个意图
        requestPowerAction(false);
    }
    else if (action == "afterRestart")
    {
        // 冒烟测试里绝不能弹模态框：它会一直等用户点，CI 上就是死等。
        // dry-run 模式下跳过询问，直接按当前配置记录一次重启请求。
        if (powerActionsDryRun)
        {
            requestPowerAction(true);
            return;
        }

        // 图纸 TSBOX 页签 1：重启前先问「静默重启 / 倒计时重启」。
        // 选倒计时就复用完成页的 10 秒倒计时（图纸 Lab_Countdown 的文案），
        // 选静默则立刻重启。
        const osp::ui::ChoiceResult choice =
            osp::ui::showChoiceDialog(m_hWnd, osp::ui::ChoiceKind::Restart, cfg.sysprep.restartSilent);
        if (choice.confirmed)
        {
            cfg.sysprep.restartSilent = choice.silent;
            if (choice.silent)
            {
                requestPowerAction(true);
            }
            else if (doneCountdown <= 0)
            {
                doneCountdown = 10;
                if (doneTimer == 0)
                {
                    doneTimer = ::SetTimer(m_hWnd, kDoneTimer, 1000, nullptr);
                }
                refreshStatus();
            }
        }
    }
    else if (action == "connectionMode")
    {
        // 图纸 TSBOX 页签 2：勾上「询问创建宽带连接」后问一次「静默创建 / 倒计时创建」，
        // 结果落到 firstLogon.connectionMode（silent / show）。
        const bool silentDefault = cfg.firstLogon.connectionMode == "silent";
        const osp::ui::ChoiceResult choice =
            osp::ui::showChoiceDialog(m_hWnd, osp::ui::ChoiceKind::BroadbandCreate, silentDefault);
        if (choice.confirmed)
        {
            cfg.firstLogon.createConnection = true;
            cfg.firstLogon.connectionMode = choice.silent ? "silent" : "show";
            ::PostMessageW(m_hWnd, kMsgRebuildPages, 0, 0);
        }
    }
    else if (action == "runDeploy")
    {
        // 冒烟测试会点一遍全部按钮，这里绝不能真的拉起 osptd
        if (powerActionsDryRun)
        {
            setStatus("（冒烟）未真的启动部署");
            return;
        }
        std::string error;
        if (!startDeployment(error))
        {
            osp::ui::showMessageDialog(m_hWnd, "无法开始部署：\n" + error, osp::ui::MessageKind::Info);
        }
    }
    (void)controlId;
}

// 进度回调（后台线程 PostMessage 过来）：刷新「运行」页的两条进度条与说明文字
LRESULT MainFrame::OnDeployProgress(UINT, WPARAM, LPARAM lParam, BOOL&)
{
    std::unique_ptr<osp::deploy::ProgressEvent> event(reinterpret_cast<osp::deploy::ProgressEvent*>(lParam));
    if (!event || !event->parsed)
    {
        return 0;
    }

    deployFinishedTasks = event->finished;
    if (event->totalTasks > 0)
    {
        deployTotalTasks = event->totalTasks;
    }

    Page* run = findPage(pages, "run");
    if (run == nullptr)
    {
        return 0;
    }
    const int overall = osp::deploy::overallPercent(event->finished, deployTotalTasks);
    const int taskPercent = osp::deploy::phasePercent(event->taskIndex, event->taskTotal);
    for (Group& group : run->groups)
    {
        for (Field& field : group.fields)
        {
            if (field.id == "Pro_Total")
            {
                field.progress = overall;
                if (HWND control = panel->controlAt(indexOfField(*run, field.id)))
                {
                    ::SendMessageW(control, PBM_SETPOS, static_cast<WPARAM>(overall), 0);
                }
            }
            else if (field.id == "Pro_Task")
            {
                field.progress = taskPercent;
                if (HWND control = panel->controlAt(indexOfField(*run, field.id)))
                {
                    ::SendMessageW(control, PBM_SETPOS, static_cast<WPARAM>(taskPercent), 0);
                }
            }
            else if (field.id == "Lab_Run")
            {
                // SC 的说明文字是「正在执行，请稍候...」；跑起来后换成具体阶段与任务
                std::string text = "正在执行，请稍候...";
                if (!event->phase.empty() && event->event != "result")
                {
                    text = "正在执行：" + phaseLabelOf(event->phase);
                    if (event->taskIndex > 0)
                    {
                        text += "（" + std::to_string(event->taskIndex) + "/" +
                            std::to_string(event->taskTotal) + "）";
                    }
                }
                field.value = text;
                if (HWND control = panel->controlAt(indexOfField(*run, field.id)))
                {
                    ::SetWindowTextW(control, toWide(text).c_str());
                }
            }
        }
    }
    refreshStatus();
    return 0;
}

// 部署结束：切到完成页，按结果显示成功/失败
LRESULT MainFrame::OnDeployFinish(UINT, WPARAM, LPARAM lParam, BOOL&)
{
    std::unique_ptr<DeployRunSummary> summary(reinterpret_cast<DeployRunSummary*>(lParam));
    if (!summary)
    {
        return 0;
    }
    enterDonePage(summary->ok, summary->error);
    return 0;
}

// 完成页倒计时：每秒减一，到 0 执行用户选择的重启（图纸：程序将在 N 秒后重启）
LRESULT MainFrame::OnDoneTimer(UINT, WPARAM wParam, LPARAM, BOOL&)
{
    if (wParam != kDoneTimer || doneCountdown <= 0)
    {
        return 0;
    }
    --doneCountdown;

    Page* done = findPage(pages, "done");
    if (done != nullptr)
    {
        for (Group& group : done->groups)
        {
            for (Field& field : group.fields)
            {
                if (field.id == "Lab_Countdown")
                {
                    const std::string text =
                        "程序将在" + std::to_string(doneCountdown) + "秒后重启计算机，如需取消请点“返回”。";
                    field.value = text;
                    if (HWND control = panel->controlAt(indexOfField(*done, field.id)))
                    {
                        ::SetWindowTextW(control, toWide(text).c_str());
                    }
                }
            }
        }
    }

    if (doneCountdown <= 0)
    {
        ::KillTimer(m_hWnd, kDoneTimer);
        doneTimer = 0;
        requestPowerAction(true);
    }
    return 0;
}

// 状态栏文本：部署中显示进度，否则显示配置状态
void MainFrame::refreshStatus()
{
    if (deployRunner.running())
    {
        setStatus(
            "正在部署：" + std::to_string(deployFinishedTasks) + "/" + std::to_string(deployTotalTasks) +
            " 个任务"
        );
        return;
    }
    if (deployStarted)
    {
        setStatus(
            std::string(deploySucceeded ? "部署完成" : "部署失败") + "（" +
            std::to_string(deployFinishedTasks) + "/" + std::to_string(deployTotalTasks) + "）" +
            (deployError.empty() ? std::string() : "：" + deployError)
        );
        return;
    }
    setStatus(configDirty ? "配置已修改（未保存）" : "就绪");
}

// 自身 exe 所在目录（发布包里 ospt.exe 与 osptd.exe 并排）
std::wstring directoryOfSelf()
{
    wchar_t path[MAX_PATH] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::wstring();
    }
    std::wstring full(path, length);
    const std::size_t slash = full.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : full.substr(0, slash + 1);
}

// ---------------------------------------------------------------- 开始封装

namespace {

// %TEMP% 的 UTF-8 路径（回滚日志落在那里：封装成功它就无关了，失败时要用它退改动）
std::string osptTempDirUtf8()
{
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = ::GetTempPathW(MAX_PATH, buffer);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::string();
    }
    const int size =
        ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
    {
        return std::string();
    }
    std::string text(static_cast<std::size_t>(size), 0);
    ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), text.data(), size, nullptr, nullptr);
    // 92 == '\'：不用反斜杠字面量，省得在不同工具链写文件时被多层转义吃掉
    const char backslash = static_cast<char>(92);
    while (!text.empty() && (text.back() == backslash || text.back() == '/'))
    {
        text.pop_back();
    }
    return text;
}

} // namespace

bool MainFrame::startPacking(std::string& error)
{
    osp::pipeline::Options options;
    options.cfg = cfg;

    const std::string tempDir = osptTempDirUtf8();
    if (!tempDir.empty())
    {
        options.journalPath = tempDir + "/ospt-journal.json";
    }

    // 回调都在工作线程里：这里只 PostMessage，不碰任何控件
    packRunner.setProgressCallback([this](const osp::pipeline::Stage& stage) {
        ::PostMessageW(
            m_hWnd, kMsgPackProgress, 0, reinterpret_cast<LPARAM>(new osp::pipeline::Stage(stage))
        );
    });
    packRunner.setFinishCallback([this](const osp::pipeline::Report& report) {
        ::PostMessageW(
            m_hWnd, kMsgPackFinish, 0, reinterpret_cast<LPARAM>(new osp::pipeline::Report(report))
        );
    });

    if (!packRunner.start(options, error))
    {
        return false;
    }
    packStarted = true;
    return true;
}

// 封装进度：状态栏一行一句话（SC 也是主界面刷这条，不另开窗口）
LRESULT MainFrame::OnPackProgress(UINT, WPARAM, LPARAM lParam, BOOL&)
{
    std::unique_ptr<osp::pipeline::Stage> stage(reinterpret_cast<osp::pipeline::Stage*>(lParam));
    if (!stage)
    {
        return 0;
    }
    // 执行顺序与工序号不同（工序 2 在 sysprep 之后跑），所以把「走到第几步」和
    // 「这是工序几」分开写：进度按执行顺序数，工序号仍报 SC 的编号。
    int step = 0;
    const std::vector<std::string> order = osp::pipeline::executionOrder();
    for (std::size_t i = 0; i < order.size(); ++i)
    {
        if (order[i] == stage->id)
        {
            step = static_cast<int>(i) + 1;
            break;
        }
    }
    std::string text =
        "第 " + std::to_string(step) + "/13 步 · 工序 " + std::to_string(stage->index) + " " + stage->title;
    if (stage->state == osp::pipeline::StageState::Ok)
    {
        text += "  —— 完成";
    }
    else if (stage->state == osp::pipeline::StageState::Skipped)
    {
        text += "  —— 跳过";
    }
    else if (stage->state == osp::pipeline::StageState::Failed)
    {
        text += "  —— 失败";
    }
    setStatus(text);
    return 0;
}

LRESULT MainFrame::OnPackFinish(UINT, WPARAM, LPARAM lParam, BOOL&)
{
    std::unique_ptr<osp::pipeline::Report> report(reinterpret_cast<osp::pipeline::Report*>(lParam));
    if (!report)
    {
        return 0;
    }
    packStarted = false;

    if (report->ok)
    {
        // sysprep 固定 /quit：关机/重启由本工具在结果落盘后执行。
        // 重启沿用完成页的 10 秒倒计时（可点「返回」取消）；关机直接关。
        const std::string after = report->afterAction;
        if (after == "reboot")
        {
            // report->afterAction 在界面路径下就取自 cfg（未传 --after），
            // enterDonePage 自己会按 cfg 起倒计时，不必也不该改内存配置。
            setStatus("封装成功，系统即将重启");
            enterDonePage(true, std::string());
            return 0;
        }
        if (after == "shutdown")
        {
            setStatus("封装成功，系统即将关机");
            enterDonePage(true, std::string());
            requestPowerAction(false);
            return 0;
        }
        setStatus("封装成功");
        enterDonePage(true, std::string());
        return 0;
    }

    std::string reason = report->error;
    if (reason.empty() && report->blocked)
    {
        reason = "存在 " + std::to_string(report->blockers.size()) + " 项阻塞";
    }
    if (reason.empty())
    {
        reason = "sysprep 未生成成功标记";
    }
    setStatus("封装失败：" + reason);
    enterDonePage(false, reason);
    return 0;
}

// ---------------------------------------------------------------- 运行部署

bool MainFrame::startDeployment(std::string& error)
{
    if (deployRunner.running())
    {
        error = "上一次部署还在运行";
        return false;
    }

    // 1) 用当前界面上的配置生成运行计划。页面上的编辑先落回 cfg，避免「界面改了没生效」
    for (const Page& page : pages)
    {
        if (page.configPage)
        {
            applyTo(page, cfg);
        }
    }

    const osp::runplan::PlanResult plan = osp::runplan::build(cfg, osp::runplan::enumerateLocalDrives());
    if (!plan.ok)
    {
        error = plan.error.empty() ? std::string("运行计划生成失败") : plan.error;
        return false;
    }

    // 运行目录放在系统临时目录下的固定名字：部署端要能读到它，路径里不能有中文变量
    wchar_t tempPath[MAX_PATH] = {};
    const DWORD tempLength = ::GetTempPathW(MAX_PATH, tempPath);
    if (tempLength == 0)
    {
        error = "取不到临时目录";
        return false;
    }
    const std::string runDir = osp::win7::toUtf8Path(std::wstring(tempPath) + L"ospt-run");
    if (!osp::runplan::writePlanDirectory(plan, runDir, error))
    {
        return false;
    }

    // 2) 找同目录的 osptd.exe（发布包里两个 exe 并排）
    const std::string osptdPath = osp::win7::toUtf8Path(directoryOfSelf() + L"\\osptd.exe");
    if (!osp::win7::pathFromUtf8(osptdPath).has_filename() ||
        !std::filesystem::exists(osp::win7::pathFromUtf8(osptdPath)))
    {
        error = "找不到 osptd.exe（应与 ospt.exe 同目录）：" + osptdPath;
        return false;
    }

    // 3) 回调都在后台线程里，必须 PostMessage 回界面线程再碰控件
    HWND self = m_hWnd;
    deployRunner.setProgressCallback([self](const osp::deploy::ProgressEvent& event) {
        ::PostMessageW(
            self, kMsgDeployProgress, 0, reinterpret_cast<LPARAM>(new osp::deploy::ProgressEvent(event))
        );
    });
    deployRunner.setFinishCallback([self](const DeployRunSummary& summary) {
        ::PostMessageW(self, kMsgDeployFinish, 0, reinterpret_cast<LPARAM>(new DeployRunSummary(summary)));
    });

    if (!deployRunner.start(osptdPath, runDir, error))
    {
        return false;
    }

    deployStarted = true;
    deploySucceeded = false;
    deployError.clear();
    deployFinishedTasks = 0;
    deployTotalTasks = 0;
    for (const auto& phase : plan.phases)
    {
        deployTotalTasks += static_cast<int>(phase.tasks.size());
    }
    shutdownIntentCount = 0;
    restartIntentCount = 0;

    showPage("run");
    return true;
}

HWND MainFrame::navButtonHandle(int navIndex) const
{
    if (navIndex < 0 || navIndex >= kNavCount)
    {
        return nullptr;
    }
    return const_cast<CButton&>(navButton[navIndex]).m_hWnd;
}

void MainFrame::refreshNavState()
{
    for (int i = 0; i < kNavCount; ++i)
    {
        if (navButton[i].m_hWnd == nullptr)
        {
            continue;
        }
        // 选中态跟着「当前页」走：运行 / 完成页不属于任何导航按钮，
        // 那时 5 个按钮都不高亮，用户能看出「现在不在配置页」
        skin::setNavActive(navButton[i].m_hWnd, i == currentNav);
    }
}

void MainFrame::selectPageIndex(int pageIndex)
{
    if (pageIndex < 0 || pageIndex >= static_cast<int>(pages.size()))
    {
        return;
    }
    currentNav = pageIndex < kNavCount ? pageIndex : -1;
    currentPageTitle = pages[static_cast<std::size_t>(pageIndex)].title;
    if (panel != nullptr)
    {
        panel->setPage(pageIndex);
    }
    refreshNavState();
    refreshStatusLabel();
}

void MainFrame::showPage(const std::string& pageId)
{
    for (std::size_t i = 0; i < pages.size(); ++i)
    {
        if (pages[i].id == pageId)
        {
            selectPageIndex(static_cast<int>(i));
            return;
        }
    }
}

void MainFrame::enterDonePage(bool success, const std::string& error)
{
    deploySucceeded = success;
    deployError = error;

    // 只有用户真的选了「重启」才起倒计时。
    // 原来是无条件 success → 10 秒，于是「封装后处理」选了「停留在当前界面」
    // 或「关机」的用户，部署成功后照样被重启 —— 那是把他的选择当没写。
    const bool rebootWanted = cfg.sysprep.afterAction == "reboot";
    const bool countdownNeeded = success && rebootWanted;

    // 按结果二选一：成功图/成功文案 或 失败图/失败文案（图纸上它们占同一矩形）
    if (const Page* done = findPage(pages, "done"))
    {
        for (Group& group : const_cast<Page*>(done)->groups)
        {
            for (Field& field : group.fields)
            {
                if (field.id == "PIC_Success" || field.id == "Lab_Complete")
                {
                    field.visible = success;
                }
                else if (field.id == "PIC_Error" || field.id == "Lab_CompleteErr")
                {
                    field.visible = !success;
                    if (field.id == "Lab_CompleteErr")
                    {
                        // 图纸原文只有「错误，执行失败！」—— 用户看完仍然不知道该干什么。
                        // 这里把真实原因接在后面（这一行宽 762px，够放一句），
                        // 更长的排查建议放进悬停提示，不额外占版面。
                        if (!success && !error.empty())
                        {
                            field.value = "错误，执行失败！" + error;
                            field.note = "完整原因：" + error +
                                "\n\n排查顺序：\n"
                                "1. 打开日志看第一条报错（完成页下方状态栏也有摘要）\n"
                                "2. 确认待部署的系统分区可写、剩余空间足够\n"
                                "3. 确认 osptd.exe 与 ospt.exe 在同一目录\n"
                                "4. 修正后重新点「开始部署」";
                        }
                        else
                        {
                            field.value = "错误，执行失败！";
                        }
                    }
                }
                else if (field.id == "Lab_Countdown")
                {
                    // 三条都满足才配显示「N 秒后重启」：成功、用户选了重启、正在倒计时。
                    // 失败时它是假的，用户没选重启时它更是假的。
                    field.visible = countdownNeeded;
                    if (countdownNeeded)
                    {
                        field.value = "程序将在10秒后重启计算机，如需取消请点“返回”。";
                    }
                }
                else if (field.id == "Pro_End")
                {
                    field.progress = success ? 100 : 0;
                }
            }
        }
    }

    showPage("done");

    // 倒计时：秒数取图纸文案里的 10 秒。上面已经把可见性定好了，
    // 这里只负责起/停定时器（顺序不能反：showPage 会重建控件）。
    if (doneTimer != 0)
    {
        ::KillTimer(m_hWnd, kDoneTimer);
        doneTimer = 0;
    }
    doneCountdown = countdownNeeded ? 10 : 0;
    if (doneCountdown > 0)
    {
        doneTimer = ::SetTimer(m_hWnd, kDoneTimer, 1000, nullptr);
    }
    refreshStatus();
}

void MainFrame::requestPowerAction(bool reboot)
{
    if (reboot)
    {
        cfg.sysprep.afterAction = "reboot";
        ++restartIntentCount;
    }
    else
    {
        cfg.sysprep.afterAction = "shutdown";
        ++shutdownIntentCount;
    }
    ++powerActionRequests;

    if (powerActionsDryRun)
    {
        refreshStatus();
        return;
    }

    // 真执行：启用 SE_SHUTDOWN_NAME 后调 ExitWindowsEx。
    // 失败要把原因说清楚，不能静默什么都不发生。
    std::string error;
    if (!osp::win7::requestSystemPowerAction(reboot, error))
    {
        osp::ui::showMessageDialog(m_hWnd, "关机 / 重启失败：\n" + error, osp::ui::MessageKind::Info);
    }
    refreshStatus();
}

LRESULT MainFrame::OnCreate(UINT, WPARAM, LPARAM, BOOL&)
{
    // 页面表先建好：导航按钮的标题就取页名（避免在循环里反复 pagesFromConfig）
    pages = pagesFromConfig(cfg);

    // 外壳：5 个 100x78 导航按钮（SC 的 Btn_sys/Btn_Targetsys/Btn_Task/Btn_deploy/Btn_prep）。
    // 标题文字沿用我们自己的页名，SC 那 5 个按钮的 Caption 在 DFM 里是空的（纯图标），
    // 只有图标没有文字的导航对第一次用的人等于猜谜，这里两者都给。
    for (int i = 0; i < kNavCount; ++i)
    {
        const std::wstring caption = i < static_cast<int>(pages.size())
            ? toWide(pages[static_cast<std::size_t>(i)].title)
            : std::wstring();
        navButton[i].Create(
            m_hWnd,
            rcDefault,
            caption.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0,
            static_cast<UINT>(kIdcNavBase + i)
        );
        skin::attachPaint(navButton[i].m_hWnd, skin::PaintRole::NavButton, i);
    }

    panel = new PagePanel();
    panel->owner = this;
    panel->Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL, 0, kIdcPagePanel);

    // 顶栏右侧四枚窗口按钮（实测 32x26 @ y=0, x=669/702/735/768）：
    // 用户 / 菜单 / 最小化 / 关闭。按 SC 的排布，没有最大化 —— 它是固定尺寸对话框。
    {
        const wchar_t* captions[kWinBtnCount] = {L"", L"", L"", L""};
        for (int i = 0; i < kWinBtnCount; ++i)
        {
            winButton[i].Create(
                m_hWnd,
                rcDefault,
                captions[i],
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                0,
                static_cast<UINT>(kIdcWinBtnBase + i)
            );
            skin::attachPaint(
                winButton[i].m_hWnd, skin::PaintRole::NavButton, i + 5
            ); // 5..8 = 用户/菜单/最小化/关闭
        }
    }

    statusLine.Create(m_hWnd, rcDefault, nullptr, WS_CHILD, 0, kIdcStatus);
    statusLeft.Create(
        m_hWnd, rcDefault, L"就绪", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 0, kIdcStatus + 1
    );
    footerCopyright.Create(
        m_hWnd, rcDefault, L"", WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_ENDELLIPSIS, 0, kIdcStatus + 4
    );
    {
        // 全窗同一字体：页脚也要套，否则它们还是系统默认的宋体
        const HFONT font = reinterpret_cast<HFONT>(::SendMessageW(panel->m_hWnd, WM_GETFONT, 0, 0));
        if (font != nullptr)
        {
            ::SendMessageW(statusLeft.m_hWnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            ::SendMessageW(footerCopyright.m_hWnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
    }
    skin::attachPaint(statusLeft.m_hWnd, skin::PaintRole::Status, 0);
    skin::attachPaint(footerCopyright.m_hWnd, skin::PaintRole::Status, 1);

    // 菜单：只用系统标准菜单，配置的打开 / 另存为 / 退出，加一个与「封装体检」同源的立即体检
    if (HMENU menu = ::CreateMenu())
    {
        HMENU fileMenu = ::CreatePopupMenu();
        ::AppendMenuW(fileMenu, MF_STRING, kIdcMenuOpenConfig, L"打开配置(&O)...\tCtrl+O");
        ::AppendMenuW(fileMenu, MF_STRING, kIdcMenuSaveConfigAs, L"另存为配置(&S)...\tCtrl+S");
        ::AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(fileMenu, MF_STRING, kIdcMenuExit, L"退出(&X)");
        ::AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"文件(&F)");

        HMENU toolMenu = ::CreatePopupMenu();
        ::AppendMenuW(toolMenu, MF_STRING, kIdcMenuScanNow, L"立即封装体检(&R)");
        ::AppendMenuW(toolMenu, MF_SEPARATOR, 0, nullptr);
        // 运行部署：与 SC 的「运行」页对应 —— 跑起来后进度进那一页
        ::AppendMenuW(toolMenu, MF_STRING, kIdcMenuRunDeploy, L"运行部署(&D)...");
        ::AppendMenuW(toolMenu, MF_SEPARATOR, 0, nullptr);
        // 高级设置：SC 在主窗体上有两个入口（Btn_Sysprepaset / Btn_OemSet），都开 TMFFUN，
        // 只是初始页签不同。这里用菜单承载，初始页也照 SC 分开。
        ::AppendMenuW(toolMenu, MF_STRING, kIdcMenuTmffun, L"高级设置(&A)...");
        ::AppendMenuW(toolMenu, MF_STRING, kIdcMenuTmffunOem, L"高级设置：OEM(&M)...");
        ::AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(toolMenu), L"工具(&T)");

        // 不挂菜单条：SC 的主窗体没有菜单条，它把所有功能收在顶栏右侧那个
        // 「菜单」按钮（实测 x=702）弹出的下拉里。我们照同一位置放同一个入口。
        mainMenu.Attach(menu); // 交给窗口持有，随窗口一起销毁
    }

    // 页脚：左「版本:... [环境]」、右「版权」。坐标照 SC 实测
    // （482x16 @ 36,516 与 268x16 @ 524,516）。
    setStatus("就绪");
    // 268px 是 SC 版权行的实测宽度，容得下就这一行；不写 SC 的 SysCeo.com。
    footerCopyright.SetWindowTextW(toWide(std::string("Copyright © OpenSysprepTool   GPL-3.0")).c_str());

    applyUiFontToShell();
    layoutShell();
    selectPageIndex(0);
    updateTitle();
    return 0;
}

// ---------------------------------------------------------------- 自绘顶栏
//
// 参考图的顶栏是蓝白渐变 + 右端三枚窗口按钮（关闭钮红底）。系统标题栏做不出
// 这个观感，所以在非客户区上自己画：窗口样式仍是 WS_OVERLAPPEDWINDOW
// （拖动、拉伸、Snap 全由系统照旧处理），只是把标题栏的像素接管过来。
//
// 顶栏高度不写死：取「整窗上沿」到「客户区上沿」的距离，DPI 缩放与
// 有没有菜单条都不会画歪。

RECT MainFrame::captionBand() const
{
    RECT window = {};
    ::GetWindowRect(m_hWnd, &window);
    POINT clientOrigin = {0, 0};
    ::ClientToScreen(m_hWnd, &clientOrigin);
    const int width = window.right - window.left;
    const int height = clientOrigin.y - window.top;
    RECT band = {0, 0, width, height};
    return band;
}

void MainFrame::paintCaptionOverWindow()
{
    if (!::IsWindow(m_hWnd))
    {
        return;
    }
    const RECT band = captionBand();
    if (band.right <= 0 || band.bottom <= 0)
    {
        return;
    }
    HDC dc = ::GetWindowDC(m_hWnd);
    if (dc == nullptr)
    {
        return;
    }
    // 只动顶栏这一条，客户区与边框保持系统画的结果
    ::IntersectClipRect(dc, band.left, band.top, band.right, band.bottom);
    wchar_t title[512] = {};
    ::GetWindowTextW(m_hWnd, title, static_cast<int>(std::size(title)));
    skin::paintCaption(dc, band, std::wstring(title));
    ::ReleaseDC(m_hWnd, dc);
}

LRESULT MainFrame::OnNcPaint(UINT, WPARAM wParam, LPARAM lParam, BOOL&)
{
    // 先让系统把边框与顶栏画完（它还会处理最大化时的那一圈），再盖一层我们的。
    DefWindowProc(WM_NCPAINT, wParam, lParam);
    paintCaptionOverWindow();
    return 0;
}

LRESULT MainFrame::OnNcActivate(UINT, WPARAM wParam, LPARAM lParam, BOOL&)
{
    const LRESULT result = DefWindowProc(WM_NCACTIVATE, wParam, lParam);
    paintCaptionOverWindow();
    return result;
}

LRESULT MainFrame::OnNcHitTest(UINT, WPARAM, LPARAM lParam, BOOL& handled)
{
    // 窗口是无边框自绘（与 SC 一致：800x540 全客户区，没有系统标题栏），
    // 拖动只能自己给热区：顶栏那条蓝带当标题栏，落在按钮上就不给 HTCAPTION，
    // 否则按下就变拖动、按钮永远点不着。
    POINT screenPoint = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
    RECT window = {};
    ::GetWindowRect(m_hWnd, &window);
    const int localX = screenPoint.x - window.left;
    const int localY = screenPoint.y - window.top;

    if (localY < kTopBandHeight)
    {
        for (int i = 0; i < kNavCount; ++i)
        {
            if (localX >= kNavX[i] && localX < kNavX[i] + kNavWidth && localY >= kNavTop &&
                localY < kNavTop + kNavHeight)
            {
                handled = FALSE;
                return 0;
            }
        }
        for (int i = 0; i < kWinBtnCount; ++i)
        {
            if (localX >= kWinBtnX[i] && localX < kWinBtnX[i] + kWinBtnWidth && localY >= kWinBtnTop &&
                localY < kWinBtnTop + kWinBtnHeight)
            {
                handled = FALSE;
                return 0;
            }
        }
        return HTCAPTION;
    }
    handled = FALSE;
    return 0;
}

void MainFrame::showShellMenu()
{
    if (mainMenu.m_hMenu == nullptr)
    {
        return;
    }
    RECT box = {};
    ::GetWindowRect(winButton[1].m_hWnd, &box);
    // 按钮在顶栏，下拉必然往下弹（往上会跑出屏幕）
    const UINT flags = TPM_LEFTALIGN | TPM_RIGHTBUTTON;
    ::TrackPopupMenu(mainMenu.m_hMenu, flags, box.left, box.top, 0, m_hWnd, nullptr);
}

void MainFrame::goToFirstPage()
{
    if (!pages.empty())
    {
        selectPageIndex(0);
    }
}

void MainFrame::goToNextPage()
{
    if (pages.empty())
    {
        return;
    }
    const std::string current = currentNav >= 0 && currentNav < static_cast<int>(pages.size())
        ? pages[static_cast<std::size_t>(currentNav)].id
        : std::string();
    int index = -1;
    for (std::size_t i = 0; i < pages.size(); ++i)
    {
        if (pages[i].id == current)
        {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0)
    {
        selectPageIndex(0);
        return;
    }
    if (index + 1 < static_cast<int>(pages.size()))
    {
        selectPageIndex(index + 1);
        setStatus("已切换到：" + pages[static_cast<std::size_t>(index + 1)].title);
        return;
    }
    setStatus("已经是最后一个功能页：" + pages[static_cast<std::size_t>(index)].title);
}

void MainFrame::showHelp()
{
    // 帮助内容就地写清楚：当前页在做什么、逐页流程、常见问题从哪看。
    const std::string page = currentNav >= 0 && currentNav < static_cast<int>(pages.size())
        ? pages[static_cast<std::size_t>(currentNav)].title
        : std::string("未知");
    std::string text = std::string("OpenSysprepTool ") + versionString() + "\n\n";
    text += "当前页：" + page + "\n\n";
    text += "顶部一列是全部功能，点哪一项下面就显示哪一页的详细设置。\n\n";
    text += "推荐顺序：\n";
    text += "  1. 当前系统 —— 先做封装体检，看清镜像状态与阻塞项\n";
    text += "  2. 目标系统 —— 指定要部署到的分区与分辨率\n";
    text += "  3. 计划任务 —— 封装 / 部署前后的自动动作\n";
    text += "  4. 系统封装 —— 逐项开关，高风险项默认关闭\n";
    text += "  5. 部署过程 —— 先把配置铺到目标分区，再看进度\n\n";
    text += "右上角：菜单里有打开 / 另存为配置、立即封装体检、运行部署、高级设置。\n";
    text += "每一项都有悬停提示，写的是该开关到底改什么。\n";
    osp::ui::showMessageDialog(m_hWnd, text, osp::ui::MessageKind::Info);
}

void MainFrame::updateTitle()
{
    const std::string name = configPath.empty() ? std::string("未命名配置") : configPath;
    const std::wstring title = toWide("OpenSysprepTool 配置 - " + name + (configDirty ? " *" : ""));
    SetWindowTextW(title.c_str());
    // SetWindowTextW 不一定触发 WM_NCPAINT，顶栏是我们自己画的，这里显式重画一次
    paintCaptionOverWindow();
}

void MainFrame::markDirty()
{
    if (!configDirty)
    {
        configDirty = true;
        updateTitle();
    }
}

void MainFrame::setStatus(const std::string& text)
{
    statusText = text;
    refreshStatusLabel();
}

// 底栏左段 = 「当前页 · 状态」。只有一页名或只有一句话都读不出「我在哪、在干什么」，
// 拼在一起才是一句完整的话；分段显示过一次，右侧单独一个页名挤在按钮旁，
// 看着像第三个按钮，所以合成一条。
// 页脚版本行方括号里的那段，照 SC 的写法「Windows 10 x64 桌面环境」。
// 这里只做便宜的判断：WinPE 看 MiniNT 键，位数看进程/系统，环境看 WOW64。
static std::string environmentSummary()
{
    std::string arch = "x64";
    SYSTEM_INFO info = {};
    ::GetNativeSystemInfo(&info);
    if (info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL)
    {
        arch = "x86";
    }

    HKEY key = nullptr;
    const bool winPe = RegOpenKeyExW(
                           HKEY_LOCAL_MACHINE,
                           L"SYSTEM\\CurrentControlSet\\Control\\MiniNT",
                           0,
                           KEY_READ | KEY_WOW64_64KEY,
                           &key
                       ) == ERROR_SUCCESS;
    if (winPe)
    {
        RegCloseKey(key);
        return "WinPE " + arch;
    }

    return "Windows " + arch + " 桌面环境";
}

void MainFrame::refreshStatusLabel()
{
    if (statusLeft.m_hWnd == nullptr)
    {
        return;
    }
    // SC 的页脚左段是「版本:3.0.0.178 [Windows 10 x64 桌面环境]」，恒定显示；
    // 它没有状态消息这一栏。我们保留状态能力，但按 SC 的语义排：
    // 平时就是版本行，只有在真有事发生时（部署中/失败/未保存）才在后面追一句，
    // 而不是把版本行挤掉 —— 早先把页名顶在第一位，页脚就完全不像 SC 了。
    std::string line = "版本:" + std::string(versionString()) + " [" + environmentSummary() + "]";
    if (!statusText.empty() && statusText != "就绪")
    {
        line += "  ·  " + statusText;
    }
    statusLeft.SetWindowTextW(toWide(line).c_str());
}

void MainFrame::applyAllPages()
{
    // 界面上改过的值一律先落到配置模型，再谈保存
    cfg = configFromPages(pages);
}

void MainFrame::refreshPagesFromConfig()
{
    pages = pagesFromConfig(cfg);
    // 导航按钮的标题随页名更新（页名是稳定的，但换配置后仍以模型为准）
    for (int i = 0; i < kNavCount && i < static_cast<int>(pages.size()); ++i)
    {
        if (navButton[i].m_hWnd != nullptr)
        {
            ::SetWindowTextW(navButton[i].m_hWnd, toWide(pages[static_cast<std::size_t>(i)].title).c_str());
        }
    }
    selectPageIndex(0);
    updateTitle();
}

bool MainFrame::loadConfigFrom(const std::string& path)
{
    config::Config loaded;
    std::string error;
    if (!loadConfigFile(path, loaded, error))
    {
        osp::ui::showMessageDialog(m_hWnd, "载入失败：\n" + error, osp::ui::MessageKind::Info);
        setStatus("载入失败：" + error);
        return false;
    }

    cfg = loaded;
    configPath = path;
    configDirty = false;
    refreshPagesFromConfig();
    setStatus("已载入 " + path);
    return true;
}

bool MainFrame::saveConfigTo(const std::string& path)
{
    applyAllPages();
    std::string error;
    if (!saveConfigFile(path, cfg, error))
    {
        osp::ui::showMessageDialog(m_hWnd, "保存失败：\n" + error, osp::ui::MessageKind::Info);
        setStatus("保存失败：" + error);
        return false;
    }

    configPath = path;
    configDirty = false;
    updateTitle();
    setStatus("已保存到 " + path);
    return true;
}

bool MainFrame::promptOpenConfig()
{
    if (configDirty)
    {
        // 图纸 TAPPMSGFORM 只有「确定 / 取消」两个按钮，所以「是否丢弃修改」用双选；
        // 退出时那个「是/否/取消」三选保留系统对话框（图纸没有第三键）
        const osp::ui::MessageResult answer = osp::ui::showMessageDialog(
            m_hWnd,
            "当前配置有未保存的修改，继续打开会丢弃它们。\n\n要打开其它配置吗？",
            osp::ui::MessageKind::Confirm
        );
        if (!answer.confirmed)
        {
            return false;
        }
    }

    wchar_t buffer[MAX_PATH] = L"";
    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = m_hWnd;
    dialog.lpstrFilter = L"配置文件 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = buffer;
    dialog.nMaxFile = ARRAYSIZE(buffer);
    dialog.lpstrDefExt = L"json";
    dialog.lpstrTitle = L"打开配置";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;

    if (GetOpenFileNameW(&dialog) == 0)
    {
        return false; // 用户取消
    }
    return loadConfigFrom(fromWide(std::wstring(buffer)));
}

bool MainFrame::promptSaveConfigAs()
{
    wchar_t buffer[MAX_PATH] = L"";
    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = m_hWnd;
    dialog.lpstrFilter = L"配置文件 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = buffer;
    dialog.nMaxFile = ARRAYSIZE(buffer);
    dialog.lpstrDefExt = L"json";
    dialog.lpstrTitle = L"另存为配置";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;

    if (GetSaveFileNameW(&dialog) == 0)
    {
        return false; // 用户取消
    }
    return saveConfigTo(fromWide(std::wstring(buffer)));
}

LRESULT MainFrame::OnCommand(UINT, WPARAM wParam, LPARAM lParam, BOOL&)
{
    const int id = LOWORD(wParam);

    // 导航按钮（BD_CLICKED，lParam 是按钮句柄）：切到对应页
    if (id >= kIdcNavBase && id < kIdcNavBase + kNavCount && HIWORD(wParam) == BN_CLICKED)
    {
        selectPageIndex(id - kIdcNavBase);
        return 0;
    }

    if (HIWORD(wParam) == BN_CLICKED && lParam != 0)
    {
        // 顶栏右侧四枚按钮，顺序照 SC 实测：用户 / 菜单 / 最小化 / 关闭
        switch (id - kIdcWinBtnBase)
        {
        case 0: // 用户：SC 那里是账户入口，我们如实说明「暂未实现」
            if (!powerActionsDryRun)
            {
                osp::ui::showMessageDialog(
                    m_hWnd,
                    "账户入口暂未实现。\n\n配置的打开 / 另存为在「菜单」里。",
                    osp::ui::MessageKind::Info
                );
            }
            return 0;
        case 1: // 菜单：文件 / 工具 的下拉
            showShellMenu();
            return 0;
        case 2: // 最小化
            ::ShowWindow(m_hWnd, SW_MINIMIZE);
            return 0;
        case 3: // 关闭
            SendMessageW(WM_CLOSE, 0, 0);
            return 0;
        default:
            break;
        }
    }

    if (HIWORD(wParam) == 0 && lParam == 0)
    {
        // 菜单命令：lParam 为 0；子控件通知由各自的面板处理
        switch (id)
        {
        case kIdcMenuOpenConfig:
            promptOpenConfig();
            return 0;
        case kIdcMenuSaveConfigAs:
            promptSaveConfigAs();
            return 0;
        case kIdcMenuExit:
            SendMessageW(WM_CLOSE, 0, 0);
            return 0;
        case kIdcMenuTmffun:
        case kIdcMenuTmffunOem: {
            const int initialTab = wParam == kIdcMenuTmffunOem
                ? osp::ui::tmffunTabIndex("MlSkinTabSheet10") // OEM 页
                : osp::ui::tmffunTabIndex("MlSkinTabSheet3"); // 转移文档（SC 的第一个可用页）
            if (osp::ui::showTmffunDialog(m_hWnd, cfg, initialTab))
            {
                configDirty = true;
                refreshStatus();
            }
            return 0;
        }
        case kIdcMenuRunDeploy: {
            std::string error;
            if (!startDeployment(error))
            {
                osp::ui::showMessageDialog(m_hWnd, "无法开始部署：\n" + error, osp::ui::MessageKind::Info);
            }
            return 0;
        }
        case kIdcMenuScanNow:
            handleAction("scan", "Btn_Scan");
            setStatus("已完成封装体检");
            return 0;
        default:
            return 0;
        }
    }
    return 0;
}

void MainFrame::layoutShell()
{
    RECT client = {};
    ::GetClientRect(m_hWnd, &client);
    const int width = client.right;
    const int height = client.bottom;
    if (width <= 0 || height <= 0)
    {
        return;
    }

    // 五个页面导航：100x78 @ y=23，x=16/122/228/334/440（逐条照 SC 实测）
    for (int i = 0; i < kNavCount; ++i)
    {
        if (navButton[i].m_hWnd == nullptr)
        {
            continue;
        }
        ::SetWindowPos(
            navButton[i], nullptr, kNavX[i], kNavTop, kNavWidth, kNavHeight, SWP_NOZORDER | SWP_NOACTIVATE
        );
    }

    // 顶栏右侧四枚窗口按钮：32x26 @ y=0，x=669/702/735/768
    for (int i = 0; i < kWinBtnCount; ++i)
    {
        if (winButton[i].m_hWnd == nullptr)
        {
            continue;
        }
        ::SetWindowPos(
            winButton[i],
            nullptr,
            kWinBtnX[i],
            kWinBtnTop,
            kWinBtnWidth,
            kWinBtnHeight,
            SWP_NOZORDER | SWP_NOACTIVATE
        );
    }

    // 页面容器：800x398 @ (0,107)。SC 是固定尺寸对话框，这里也不随窗口缩放 ——
    // 窗口本身不允许改变大小，所以设计空间就是客户区。
    if (panel != nullptr && panel->m_hWnd != nullptr)
    {
        ::SetWindowPos(
            panel->m_hWnd,
            nullptr,
            0,
            kTopBandHeight,
            kPageDesignWidth,
            kPageDesignHeight,
            SWP_NOZORDER | SWP_NOACTIVATE
        );
    }

    // 页脚两行：版本/状态 482x16 @ 36,516；版权 268x16 @ 524,516
    if (statusLeft.m_hWnd != nullptr)
    {
        ::SetWindowPos(statusLeft.m_hWnd, nullptr, 36, kFooterTop, 482, 16, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (footerCopyright.m_hWnd != nullptr)
    {
        ::SetWindowPos(
            footerCopyright.m_hWnd, nullptr, 524, kFooterTop, 268, 16, SWP_NOZORDER | SWP_NOACTIVATE
        );
    }
}

void MainFrame::applyUiFontToShell()
{
    const HFONT font = skin::uiFont();
    for (int i = 0; i < kNavCount; ++i)
    {
        if (navButton[i].m_hWnd != nullptr)
        {
            ::SendMessageW(navButton[i].m_hWnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
    }
    HWND shell[] = {
        statusLeft.m_hWnd,
        footerCopyright.m_hWnd,
    };
    for (HWND control : shell)
    {
        if (control != nullptr)
        {
            ::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
    }
}

LRESULT MainFrame::OnSize(UINT, WPARAM, LPARAM, BOOL&)
{
    layoutShell();
    // 顶栏宽度跟着窗口变，我们自己画的，得自己重画
    paintCaptionOverWindow();
    return 0;
}

LRESULT MainFrame::OnNotify(UINT, WPARAM, LPARAM lParam, BOOL&)
{
    // 页签控件已移除（外壳改为 5 个导航按钮），导航切换走 WM_COMMAND。
    // 这里只留一条兜底：将来若有别的通知码误送到这里，不去碰页面状态。
    (void)lParam;
    return 0;
}

LRESULT MainFrame::OnClose(UINT, WPARAM, LPARAM, BOOL&)
{
    if (configDirty)
    {
        const int answer = MessageBoxW(
            L"配置有未保存的修改。\n\n点『是』退出前先另存为，点『否』直接退出，点『取消』留在界面上。",
            L"退出",
            MB_YESNOCANCEL | MB_ICONQUESTION
        );
        if (answer == IDCANCEL)
        {
            return 0; // 不关窗
        }
        if (answer == IDYES && !promptSaveConfigAs())
        {
            return 0; // 用户取消了保存，留在界面上
        }
    }
    DestroyWindow();
    return 0;
}

LRESULT MainFrame::OnDestroy(UINT, WPARAM, LPARAM, BOOL&)
{
    // 完成页倒计时也要停：窗口没了还留定时器，回调会打到已释放的 this 上
    if (doneTimer != 0)
    {
        ::KillTimer(m_hWnd, kDoneTimer);
        doneTimer = 0;
    }
    if (panel != nullptr && panel->m_hWnd != nullptr)
    {
        panel->DestroyWindow();
    }
    delete panel;
    panel = nullptr;
    PostQuitMessage(0);
    return 0;
}

// ---------------------------------------------------------------- 冒烟测试

struct SmokeContext
{
    SmokeResult result;
    MainFrame frame;
    bool moduleInitialized = false;

    void record(bool ok, const std::string& what, const std::string& detail = std::string())
    {
        ++result.checks;
        if (ok)
        {
            result.lines.push_back("PASS  " + what);
            return;
        }
        ++result.failures;
        std::string line = "FAIL  " + what;
        if (!detail.empty())
        {
            line += "  [" + detail + "]";
        }
        result.lines.push_back(line);
        result.failuresDetail.push_back(line);
    }
};

// 把窗口消息真正泵一遍，确认消息循环在跑而不是死窗口
void pumpMessages(int rounds)
{
    MSG msg = {};
    for (int i = 0; i < rounds; ++i)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE) != 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(1);
    }
}

// 真实控件在用户操作时是把 WM_COMMAND 发给自己的父窗口的（编辑框/下拉是通知码）。
void notifyCommand(HWND parent, int controlId, int code, HWND control)
{
    ::SendMessageW(
        parent, WM_COMMAND, MAKEWPARAM(controlId, static_cast<WORD>(code)), reinterpret_cast<LPARAM>(control)
    );
}

// 真实点导航按钮时，按钮会向父窗口发 WM_COMMAND(BN_CLICKED)。
// 冒烟与 --ui-shot 都走这条，和用户手点完全同一条路径。
void notifyNavClick(HWND frame, HWND button, int navIndex)
{
    ::SendMessageW(
        frame,
        WM_COMMAND,
        MAKEWPARAM(static_cast<WORD>(kIdcNavBase + navIndex), static_cast<WORD>(BN_CLICKED)),
        reinterpret_cast<LPARAM>(button)
    );
}

// 一个页面上按这个页面的字段去驱动控件。
// 注意：点「封装体检」这类按钮会换掉当前页的字段表，所以遍历用快照，
// 校验时再按控件名回到活页面上查。
void drivePage(SmokeContext& context, const Page& livePage)
{
    PagePanel* panel = context.frame.panel;
    const Page snapshot = livePage;
    const std::string pageName = snapshot.title + "（" + snapshot.dfmSheet + "）";

    int index = 0;
    for (const Group& group : snapshot.groups)
    {
        for (const Field& field : group.fields)
        {
            const int controlId = kIdcFieldBase + index;
            HWND handle = panel->controlAt(index);
            if (handle == nullptr)
            {
                context.record(false, pageName + " 找到控件 " + field.id);
                ++index;
                continue;
            }
            // 用户点不到的控件不要驱动：DFM 里 Visible=False 的堆叠面板（SRS 注入、
            // 一键修复、帮助页）平时是藏着的，真去点会触发注入/修复这类重动作。
            // 按模型判断而不是 IsWindowVisible —— 冒烟默认不上屏，窗口可见性恒为假。
            if (!field.visible || !group.visible)
            {
                context.record(true, pageName + " 隐藏控件跳过: " + field.id);
                ++index;
                continue;
            }

            switch (field.kind)
            {
            case FieldKind::Check: {
                const bool before = field.checked;
                ::SendMessageW(handle, BM_CLICK, 0, 0);
                pumpMessages(2);
                const bool after = (::SendMessageW(handle, BM_GETCHECK, 0, 0) == BST_CHECKED);
                const Field* updated = findField(livePage, field.id);
                context.record(
                    updated != nullptr && updated->checked == after && after != before,
                    pageName + " 复选框可切换: " + field.id,
                    "before=" + std::string(before ? "1" : "0") + " after=" + std::string(after ? "1" : "0")
                );
                ++context.result.controlsDriven;
                break;
            }
            case FieldKind::Radio: {
                if (!field.checked)
                {
                    ::SendMessageW(handle, BM_CLICK, 0, 0);
                    pumpMessages(2);
                    const Field* updated = findField(livePage, field.id);
                    context.record(
                        updated != nullptr && updated->checked,
                        pageName + " 单选可选中: " + field.id,
                        updated == nullptr ? "字段丢失" : "checked=1"
                    );
                    ++context.result.controlsDriven;
                }
                break;
            }
            case FieldKind::Edit:
            case FieldKind::Number: {
                const std::string probe =
                    field.kind == FieldKind::Number ? std::string("77") : ("probe-" + field.id);
                ::SetWindowTextW(handle, toWide(probe).c_str());
                notifyCommand(panel->m_hWnd, controlId, EN_CHANGE, handle);
                const Field* updated = findField(livePage, field.id);
                context.record(
                    updated != nullptr && updated->value == probe,
                    pageName + " 编辑框往返一致: " + field.id,
                    updated == nullptr ? "字段丢失"
                                       : ("控件=" + windowText(handle) + " 模型=" + updated->value)
                );
                ++context.result.controlsDriven;
                break;
            }
            case FieldKind::Combo: {
                const LRESULT count = ::SendMessageW(handle, CB_GETCOUNT, 0, 0);
                const LRESULT target = count - 1;
                ::SendMessageW(handle, CB_SETCURSEL, static_cast<WPARAM>(target), 0);
                notifyCommand(panel->m_hWnd, controlId, CBN_SELCHANGE, handle);
                const Field* updated = findField(livePage, field.id);
                context.record(
                    updated != nullptr && updated->comboIndex == static_cast<int>(target) && count > 0,
                    pageName + " 下拉可选中: " + field.id,
                    "count=" + std::to_string(count) +
                        " sel=" + std::to_string(updated == nullptr ? -99 : updated->comboIndex)
                );
                ++context.result.controlsDriven;
                break;
            }
            case FieldKind::Progress: {
                ::SendMessageW(handle, PBM_SETPOS, 42, 0);
                const LRESULT position = ::SendMessageW(handle, PBM_GETPOS, 0, 0);
                context.record(
                    position == 42, pageName + " 进度条可读写: " + field.id, "pos=" + std::to_string(position)
                );
                ++context.result.controlsDriven;
                break;
            }
            case FieldKind::List: {
                const LRESULT items = ::SendMessageW(handle, LVM_GETITEMCOUNT, 0, 0);
                context.record(
                    items == static_cast<LRESULT>(field.rows.size()),
                    pageName + " 列表行数与模型一致: " + field.id,
                    "控件=" + std::to_string(items) + " 模型=" + std::to_string(field.rows.size())
                );
                ++context.result.controlsDriven;
                break;
            }
            case FieldKind::Button: {
                // 「添加」按钮要改运行计划，单独在下面按固定顺序验一遍，这里跳过
                if (field.action == "addTask")
                {
                    ++index;
                    continue;
                }
                ::SendMessageW(handle, BM_CLICK, 0, 0);
                pumpMessages(2);
                context.record(true, pageName + " 按钮已点击: " + field.id);
                ++context.result.controlsDriven;
                break;
            }
            case FieldKind::Info: {
                const std::string text = windowText(handle);
                context.record(
                    text == field.value,
                    pageName + " 只读值显示正确: " + field.id,
                    "控件=" + (text.empty() ? std::string("(空)") : text) + " 模型=" + field.value
                );
                ++context.result.controlsDriven;
                break;
            }
            }
            ++index;
        }
    }
}

// SRS 面板（图纸 Gb_SRS）是否可见。图纸里它是 Visible=False 的堆叠面板之一。
bool srsPanelVisible(const SmokeContext& context)
{
    if (context.frame.panel == nullptr)
    {
        return false;
    }
    const std::vector<Page>& pages = context.frame.pages;
    for (const Page& page : pages)
    {
        for (const Group& group : page.groups)
        {
            if (group.id == "Gb_SRS")
            {
                return group.visible;
            }
        }
    }
    return false;
}

} // namespace

SmokeResult runSmokeTest(bool visible)
{
    SmokeResult result;

    // 无头/无窗口站环境：显式声明跳过，绝不静默略过（宪章 §9.7 M7）
    if (GetProcessWindowStation() == nullptr) // NOLINT
    {
        result.skipped = true;
        result.skipReason = "当前进程没有窗口站（无头环境），UI 冒烟测试无法执行";
        result.lines.push_back(std::string(kSkipMarker) + "  " + result.skipReason);
        return result;
    }

    SmokeContext context;

    _Module.Init(nullptr, GetModuleHandleW(nullptr));
    context.moduleInitialized = true;

    INITCOMMONCONTROLSEX controls = {};
    controls.dwSize = sizeof(controls);
    controls.dwICC =
        ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    ::InitCommonControlsEx(&controls);

    // 客户区尺寸取 SC 主窗体的 DFM 值（TSCMF: ClientWidth=800 / ClientHeight=540）。
    // 用 900x640 时，图纸绝对坐标的页面会被放大 12%，与 DFM 的版面比例对不上。
    // 冒烟测试会对每个按钮发 BM_CLICK，包括完成页的「关机(&T)」「重启(&R)」。
    // 必须是 dry-run：CI 的 runner 是管理员会话，真调 ExitWindowsEx 会把机器关掉，
    // 整条流水线就此挂死（第一次跑就踩到了）。按钮的响应仍然照常记录进报告。
    context.frame.powerActionsDryRun = true;

    // 按客户区 800x540 反推窗口尺寸：直接把 800x540 当窗口尺寸，客户区只有
    // 784x481，整页会被缩到 0.98 倍，控件位置和图纸对不上。
    RECT rect = {0, 0, kMainWindowWidth, kMainWindowHeight};
    // 第三个参数是「有没有菜单条」：菜单已移到顶栏按钮里，这里必须传 FALSE，
    // 否则客户区会凭空多出 20px 菜单高度，底栏被顶出窗口。
    // 无边框：SC 的主窗体 800x540 里全是客户区，标题栏/最小化/关闭都是它自己
    // 画在客户区里的控件（实测 32x26 @ y=0）。这里照做 —— 加系统标题栏会把
    // 整窗撑到 816x579，与实测尺寸立刻不符。
    // 保留 WS_SYSMENU | WS_MINIMIZEBOX 是为了任务栏与 Alt+F4 行为正常。
    const DWORD shellStyle = WS_POPUP | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX;
    ::AdjustWindowRectEx(&rect, shellStyle, FALSE, 0);
    HWND handle = context.frame.Create(
        nullptr, rect, L"OpenSysprepTool 配置", shellStyle | WS_VISIBLE, WS_EX_APPWINDOW
    );
    if (handle == nullptr)
    {
        context.record(
            false, "创建主窗口", "CreateWindowEx 失败，GetLastError=" + std::to_string(GetLastError())
        );
        result = context.result;
        _Module.Term();
        return result;
    }
    context.record(true, "创建主窗口");
    pumpMessages(5);

    // 窗口形态：SC 的主窗体是 800x540 的无边框对话框 —— 没有系统标题栏，
    // 最小化/关闭是它自己画在客户区顶栏的 32x26 按钮（实测 x=735 / 768）。
    // 所以这里不能要求 WS_CAPTION：加了系统标题栏，整窗就变成 816x579，
    // 与实测尺寸立刻不符。判据改成「无系统标题栏 + 整窗即 800x540」。
    {
        const LONG_PTR style = ::GetWindowLongPtrW(handle, GWL_STYLE);
        const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
        const bool hasSystem = (style & WS_SYSMENU) != 0;
        const bool hasMin = (style & WS_MINIMIZEBOX) != 0;
        context.record(
            !hasCaption && hasSystem && hasMin,
            "窗口无系统标题栏（与 SC 一致），保留系统菜单与最小化能力",
            "caption=" + std::string(hasCaption ? "1" : "0") + " sys=" + std::string(hasSystem ? "1" : "0") +
                " min=" + std::string(hasMin ? "1" : "0")
        );

        RECT windowBox = {};
        RECT clientBox = {};
        ::GetWindowRect(handle, &windowBox);
        ::GetClientRect(handle, &clientBox);
        const int nonClientHeight = (windowBox.bottom - windowBox.top) - (clientBox.bottom - clientBox.top);
        const int windowW = windowBox.right - windowBox.left;
        const int windowH = windowBox.bottom - windowBox.top;
        context.record(
            nonClientHeight == 0 && windowW == kMainWindowWidth && windowH == kMainWindowHeight,
            "整窗即客户区，且为 800x540（SC 实测尺寸）",
            "非客户区=" + std::to_string(nonClientHeight) + " 整窗=" + std::to_string(windowW) + "x" +
                std::to_string(windowH)
        );
    }

    // 分组框必须装得下自己的标题带（18px），否则标题会被控件边界裁掉。
    // 这条防的正是用户看到的「标题字显示不完全」：标题曾经画在控件上边界之外，
    // 负坐标直接被裁，只剩半截字。
    {
        int captioned = 0;
        int tooShort = 0;
        std::string detail;
        for (const Page& page : context.frame.pages)
        {
            for (const Group& group : page.groups)
            {
                if (group.caption.empty())
                {
                    continue;
                }
                ++captioned;
                if (group.height > 0 && group.height < 24)
                {
                    ++tooShort;
                    detail += group.id + "(" + std::to_string(group.height) + ") ";
                }
            }
        }
        context.record(
            captioned > 0 && tooShort == 0,
            "带标题的分组框高度都装得下 18px 标题带",
            "分组=" + std::to_string(captioned) + " 过矮=" + std::to_string(tooShort) + " " + detail
        );
    }

    HWND panelHandle = context.frame.panel != nullptr ? context.frame.panel->m_hWnd : nullptr;
    context.record(panelHandle != nullptr, "页面面板存在");

    // 外壳：5 个 100x78 导航按钮（SC 的 Btn_sys/Btn_Targetsys/Btn_Task/Btn_deploy/Btn_prep）。
    // 页签控件已经移除，这里逐条核对按钮真的建出来、尺寸与图纸一致、文字非空。
    int navFound = 0;
    std::string navDetail;
    for (int i = 0; i < kNavCount; ++i)
    {
        HWND button = context.frame.navButtonHandle(i);
        if (button == nullptr)
        {
            navDetail += "[" + std::to_string(i) + "]缺失 ";
            continue;
        }
        ++navFound;
        RECT box = {};
        ::GetWindowRect(button, &box);
        const int width = box.right - box.left;
        const int height = box.bottom - box.top;
        wchar_t caption[64] = {};
        ::GetWindowTextW(button, caption, static_cast<int>(std::size(caption)));
        // 图纸逐字：100x78。尺寸漂了说明排版没照 DFM 走
        context.record(
            width == kNavWidth && height == kNavHeight && caption[0] != L'\0',
            "导航按钮 " + std::to_string(i) + " 尺寸与文案符合图纸",
            "size=" + std::to_string(width) + "x" + std::to_string(height) +
                " caption=" + fromWide(std::wstring(caption))
        );
    }
    context.record(
        navFound == kNavCount, "五个导航按钮全部就位", "found=" + std::to_string(navFound) + " " + navDetail
    );

    // 导航按钮必须是系统标准 Button 类（自绘是子类化接管绘制，不是自造窗口类）
    if (HWND firstNav = context.frame.navButtonHandle(0); firstNav != nullptr)
    {
        wchar_t className[64] = {};
        ::GetClassNameW(firstNav, className, static_cast<int>(std::size(className)));
        context.record(
            std::wstring(className) == L"Button", "导航按钮是系统标准的 Button 类", fromWide(className)
        );
        context.record(::GetModuleHandleW(L"comctl32.dll") != nullptr, "通用控件库 comctl32 已加载");
    }

    // 字体必须显式设置：没设时控件用系统默认字体，109px 的值列在不同机器上宽度不同，
    // 版面对不上图纸也测不出来 —— 这条就是那次「系统信息只剩值、标签全被省略」的回归闸门。
    if (panelHandle != nullptr)
    {
        HWND firstChild = ::GetWindow(panelHandle, GW_CHILD);
        const bool fontSet = firstChild != nullptr && ::SendMessageW(firstChild, WM_GETFONT, 0, 0) != 0;
        context.record(fontSet, "页面控件已显式设置字体");
    }

    // 逐页打开、逐页驱动
    if (panelHandle != nullptr)
    {
        for (int pageIndex = 0; pageIndex < static_cast<int>(context.frame.pages.size()); ++pageIndex)
        {
            // 必须是**副本**，不能是引用：页面里的按钮动作会调 rebuildPages()，
            // 那一步会整体重赋值 context.frame.pages，引用当场悬空。
            // 之前这里写的是 const Page&，表现为「偶发段错误」——实测每 15 次冒烟崩 1 次。
            const Page page = context.frame.pages[static_cast<std::size_t>(pageIndex)];

            // 用真实控件切页：0..4 点导航按钮（与用户手点同一条 WM_COMMAND 路径），
            // 5/6（运行/完成）不属于导航，按程序里真实的 showPage 路径切。
            if (pageIndex < kNavCount)
            {
                if (HWND button = context.frame.navButtonHandle(pageIndex); button != nullptr)
                {
                    ::SendMessageW(button, BM_CLICK, 0, 0);
                }
            }
            else
            {
                context.frame.showPage(page.id);
            }
            pumpMessages(3);

            const bool navHighlighted = pageIndex < kNavCount ? context.frame.currentNav == pageIndex
                                                              : context.frame.currentNav == -1;
            const bool opened = (context.frame.panel->currentPage == pageIndex) && navHighlighted &&
                !context.frame.panel->controls.empty();
            context.record(
                opened,
                "页面能打开: " + page.title + "（" + page.dfmSheet + "）",
                "currentNav=" + std::to_string(context.frame.currentNav) +
                    " 面板控件数=" + std::to_string(context.frame.panel->controls.size())
            );

            // 图纸绝对布局的页面（运行 / 完成）：把每个控件的实际矩形也记进报告，
            // 验收脚本据此核对「真的按图纸坐标摆出来了」，而不是只在模型里对。
            if (page.dfmLayout && opened)
            {
                RECT panelRect = {};
                ::GetClientRect(context.frame.panel->m_hWnd, &panelRect);
                const double scale =
                    page.clientWidth > 0 ? static_cast<double>(panelRect.right) / page.clientWidth : 1.0;
                int controlIndex = 0;
                for (const auto& group : page.groups)
                {
                    // 与 layout() 同一套算法：分组框用绝对坐标，组内控件叠加分组框原点。
                    // 核对时少加这一层，就会把「正确摆放」误报成错位（实测踩过）。
                    const int groupX = static_cast<int>(group.x * scale);
                    const int groupY = static_cast<int>(group.y * scale);
                    const int originX = group.placed() ? groupX : 0;
                    const int originY = group.placed() ? groupY : 0;
                    // 组内控件还要再加标题带高度，与 layout() 完全一致
                    const int bandOffset = group.placed() ? kGroupCaptionBand : 0;
                    for (const auto& field : group.fields)
                    {
                        HWND control = context.frame.panel->controlAt(controlIndex);
                        ++controlIndex;
                        if (control == nullptr || !field.placed())
                        {
                            continue;
                        }
                        // 叫 controlRect 而不是 rect：函数入口已有一个 RECT rect（窗口矩形），
                        // 重名是 /W4 的 C4456，开 /WX 就编不过。
                        RECT controlRect = {};
                        ::GetWindowRect(control, &controlRect);
                        ::MapWindowPoints(
                            nullptr, context.frame.panel->m_hWnd, reinterpret_cast<LPPOINT>(&controlRect), 2
                        );
                        const int expectedX = originX + static_cast<int>(field.x * scale);
                        const int expectedY = originY + bandOffset + static_cast<int>(field.y * scale);
                        const int expectedW = (std::max)(1, static_cast<int>(field.width * scale));
                        const int expectedH = (std::max)(1, static_cast<int>(field.height * scale));
                        // 位置容差 2px；高度容差放宽到 6px —— 下拉框（COMBOBOX）的实际
                        // 高度受字体与 CB_SETITEMHEIGHT 影响，比图纸低/高几像素是系统行为，
                        // 不是错位。位置对不上才是真问题。
                        const bool closeEnough = std::abs(controlRect.left - expectedX) <= 2 &&
                            std::abs(controlRect.top - expectedY) <= 2 &&
                            std::abs((controlRect.right - controlRect.left) - expectedW) <= 2 &&
                            std::abs((controlRect.bottom - controlRect.top) - expectedH) <= 6;
                        context.record(
                            closeEnough,
                            "控件按图纸坐标摆放: " + field.id,
                            "实际=" + std::to_string(controlRect.left) + "," +
                                std::to_string(controlRect.top) + " " +
                                std::to_string(controlRect.right - controlRect.left) + "x" +
                                std::to_string(controlRect.bottom - controlRect.top) +
                                " 期望=" + std::to_string(expectedX) + "," + std::to_string(expectedY) + " " +
                                std::to_string(expectedW) + "x" + std::to_string(expectedH) +
                                " 缩放=" + std::to_string(scale)
                        );
                    }
                }
            }

            PageSummary summary;
            summary.id = page.id;
            summary.title = page.title;
            summary.dfmSheet = page.dfmSheet;
            summary.fields = static_cast<int>(fieldCount(page));
            summary.dfmLayout = page.dfmLayout;
            summary.controls = static_cast<int>(context.frame.panel->controls.size());
            summary.opened = opened;
            context.result.pages.push_back(summary);

            if (!opened)
            {
                continue;
            }
            ++context.result.pagesOpened;

            context.record(
                context.frame.panel->controls.size() == fieldCount(page),
                page.title + " 控件数与页面模型一致",
                "控件=" + std::to_string(context.frame.panel->controls.size()) +
                    " 模型=" + std::to_string(fieldCount(page))
            );

            // 悬停提示必须真的挂上：说明文字只写在 Field::note 里用户看不到。
            // 判据是 tooltip 上的注册条数，而不是「代码里调过 TTM_ADDTOOL」。
            {
                const HWND tip = context.frame.panel->tooltip;
                const LRESULT registered = tip == nullptr ? 0 : ::SendMessageW(tip, TTM_GETTOOLCOUNT, 0, 0);
                context.record(
                    registered > 0,
                    page.title + " 悬停提示已挂载",
                    "tooltip=" + std::string(tip == nullptr ? "无" : "有") +
                        " 条数=" + std::to_string(registered)
                );
            }

            drivePage(context, context.frame.pages[static_cast<std::size_t>(pageIndex)]);
        }
    }

    // 部署过程页：分辨率是「下拉 + 宽 + 高」三控件表达同一件事，必须联动。
    // 这条防的正是用户会踩的那个坑 —— 改了下拉，宽高框不动，
    // 用户以为改了、存下去的却是旧值。
    if (panelHandle != nullptr)
    {
        const int deployIndex = 3; // pages 顺序：system/target/tasks/deploy/sysprep/run/done
        if (HWND button = context.frame.navButtonHandle(deployIndex); button != nullptr)
        {
            ::SendMessageW(button, BM_CLICK, 0, 0);
        }
        pumpMessages(3);

        const Page* deploy = findPage(context.frame.pages, "deploy");
        context.record(
            deploy != nullptr && context.frame.panel->currentPage == deployIndex, "切到部署过程页"
        );

        const auto handleOf = [&context](const char* id) -> HWND {
            const Page* page = findPage(context.frame.pages, "deploy");
            if (page == nullptr)
            {
                return nullptr;
            }
            const int flat = indexOfField(*page, id);
            return flat < 0 ? nullptr : context.frame.panel->controlAt(flat);
        };
        const auto textOf = [&context](const char* id) -> std::string {
            const Page* page = findPage(context.frame.pages, "deploy");
            if (page == nullptr)
            {
                return std::string();
            }
            const Field* field = findField(*page, id);
            return field == nullptr ? std::string() : field->value;
        };

        HWND combo = handleOf("Cb_DeployResolution");
        HWND widthEdit = handleOf("Ed_DeployResolution_Width");
        HWND heightEdit = handleOf("Ed_DeployResolution_Height");
        context.record(
            combo != nullptr && widthEdit != nullptr && heightEdit != nullptr, "部署分辨率三个控件都在"
        );

        if (combo != nullptr && widthEdit != nullptr && heightEdit != nullptr)
        {
            // 1) 选一个非首项的分辨率，宽高框必须跟着变
            const LRESULT count = ::SendMessageW(combo, CB_GETCOUNT, 0, 0);
            const LRESULT target = count > 2 ? 2 : count - 1;
            ::SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(target), 0);
            const int comboFlat =
                indexOfField(*findPage(context.frame.pages, "deploy"), "Cb_DeployResolution");
            notifyCommand(context.frame.panel->m_hWnd, kIdcFieldBase + comboFlat, CBN_SELCHANGE, combo);
            pumpMessages(2);

            int expectX = 0;
            int expectY = 0;
            osp::ui::splitResolution(textOf("Cb_DeployResolution"), expectX, expectY);
            context.record(
                expectX > 0 && expectY > 0 && osp::ui::toInt(windowText(widthEdit), 0) == expectX &&
                    osp::ui::toInt(windowText(heightEdit), 0) == expectY,
                "改分辨率下拉后，宽/高输入框跟着更新",
                "combo=" + textOf("Cb_DeployResolution") + " 宽框=" + windowText(widthEdit) +
                    " 高框=" + windowText(heightEdit)
            );

            // 2) 反过来：改宽高，下拉必须选中对应项（或清空表示自定义）
            ::SetWindowTextW(widthEdit, L"1280");
            ::SetWindowTextW(heightEdit, L"800");
            notifyCommand(
                context.frame.panel->m_hWnd,
                kIdcFieldBase +
                    indexOfField(*findPage(context.frame.pages, "deploy"), "Ed_DeployResolution_Width"),
                EN_CHANGE,
                widthEdit
            );
            notifyCommand(
                context.frame.panel->m_hWnd,
                kIdcFieldBase +
                    indexOfField(*findPage(context.frame.pages, "deploy"), "Ed_DeployResolution_Height"),
                EN_CHANGE,
                heightEdit
            );
            pumpMessages(2);
            const std::string comboAfter = textOf("Cb_DeployResolution");
            context.record(
                comboAfter == "1280*800",
                "改宽/高输入框后，下拉同步成对应分辨率",
                "combo=" + (comboAfter.empty() ? std::string("(自定义)") : comboAfter)
            );
        }
    }

    // 计划任务页：点『添加』必须真的往运行计划里加一条，且列表跟着长
    if (panelHandle != nullptr)
    {
        const int tasksIndex = 2; // pages 顺序：system/target/tasks/deploy/sysprep/run/done
        if (HWND button = context.frame.navButtonHandle(tasksIndex); button != nullptr)
        {
            ::SendMessageW(button, BM_CLICK, 0, 0);
        }
        pumpMessages(3);

        Page* tasks = findPage(context.frame.pages, "tasks");
        context.record(tasks != nullptr && context.frame.panel->currentPage == tasksIndex, "切到计划任务页");

        if (tasks != nullptr)
        {
            // 草稿行先填上内容，再点『添加』
            if (Field* path = findField(*tasks, "Ed_RunPath"))
            {
                path->value = "tools\\hello.cmd";
            }
            if (Field* args = findField(*tasks, "Ed_CmdLine"))
            {
                args->value = "/quiet";
            }

            int flat = 0;
            HWND addButton = nullptr;
            for (const Group& group : tasks->groups)
            {
                for (const Field& field : group.fields)
                {
                    if (field.id == "Btn_Add")
                    {
                        addButton = context.frame.panel->controlAt(flat);
                    }
                    ++flat;
                }
            }
            context.record(addButton != nullptr, "找到『添加』按钮");

            const std::size_t before = context.frame.cfg.runPlan.size();
            if (addButton != nullptr)
            {
                ::SendMessageW(addButton, BM_CLICK, 0, 0);
                pumpMessages(3);
            }
            const std::size_t after = context.frame.cfg.runPlan.size();
            context.record(
                after == before + 1,
                "点『添加』后运行计划正好多出一条任务",
                "before=" + std::to_string(before) + " after=" + std::to_string(after)
            );
            if (after > before)
            {
                const config::RunPlanTask& task = context.frame.cfg.runPlan.back();
                context.record(
                    task.target == "tools\\hello.cmd" && task.arguments == "/quiet",
                    "添加的任务带上了草稿行的执行路径与参数",
                    "target=" + task.target + " args=" + task.arguments
                );
                context.record(
                    !task.phase.empty() && !task.type.empty() && !task.windowStyle.empty() &&
                        !task.waitMode.empty(),
                    "新增任务带齐阶段/类型/运行方式/运行等待",
                    "phase=" + task.phase + " type=" + task.type + " mode=" + task.windowStyle +
                        " wait=" + task.waitMode
                );
            }

            Page* refreshed = findPage(context.frame.pages, "tasks");
            if (refreshed != nullptr)
            {
                if (const Field* list = findField(*refreshed, "Lv_Tasklist"))
                {
                    context.record(
                        list->rows.size() == context.frame.cfg.runPlan.size(),
                        "任务列表行数与运行计划一致",
                        "rows=" + std::to_string(list->rows.size()) +
                            " 计划=" + std::to_string(context.frame.cfg.runPlan.size())
                    );
                }
            }

            // 反向：『删除选中』必须真的删掉选中的那一条，且不能删错行。
            // 这一条是防回归的核心 —— 误加的任务不删掉，部署时会真的执行它的
            // 善后处理（删除文件 / 删除目录）。
            {
                // 注意：上面点『添加』会触发页面重建，tasks 指针早已失效，
                // 这里必须重新取一次，否则读的是已释放的 Page。
                const Page* liveTasks = findPage(context.frame.pages, "tasks");
                const std::size_t rows = context.frame.cfg.runPlan.size();
                HWND delButton = nullptr;
                int flat2 = 0;
                if (liveTasks != nullptr)
                {
                    for (const Group& group : liveTasks->groups)
                    {
                        for (const Field& field : group.fields)
                        {
                            if (field.id == "Btn_DelTask")
                            {
                                delButton = context.frame.panel->controlAt(flat2);
                            }
                            ++flat2;
                        }
                    }
                }
                context.record(delButton != nullptr, "找到『删除选中』按钮");

                if (delButton != nullptr && rows >= 1)
                {
                    // 没选中任何行时点删除：必须一条都不删（不能默默删第 0 行）
                    const std::size_t keptRows = context.frame.cfg.runPlan.size();
                    ::SendMessageW(delButton, BM_CLICK, 0, 0);
                    pumpMessages(3);
                    context.record(
                        context.frame.cfg.runPlan.size() == keptRows,
                        "未选中行时点『删除选中』不删任何任务",
                        "rows=" + std::to_string(context.frame.cfg.runPlan.size())
                    );

                    // 选中最后一行再删：删掉的必须是那一行，不能是别的
                    const std::string lastTarget = context.frame.cfg.runPlan.back().target;
                    if (const Page* live = findPage(context.frame.pages, "tasks"); live != nullptr)
                    {
                        if (const int listFlat = indexOfField(*live, "Lv_Tasklist"); listFlat >= 0)
                        {
                            HWND list = context.frame.panel->controlAt(listFlat);
                            if (list != nullptr)
                            {
                                const int lastItem = static_cast<int>(context.frame.cfg.runPlan.size()) - 1;
                                LVITEMW sel = {};
                                sel.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
                                sel.state = LVIS_SELECTED | LVIS_FOCUSED;
                                ::SendMessageW(
                                    list,
                                    LVM_SETITEMSTATE,
                                    static_cast<WPARAM>(lastItem),
                                    reinterpret_cast<LPARAM>(&sel)
                                );
                                pumpMessages(2);
                            }
                        }
                    }
                    ::SendMessageW(delButton, BM_CLICK, 0, 0);
                    pumpMessages(3);
                    const bool removedOne = context.frame.cfg.runPlan.size() + 1 == keptRows;
                    // 只剩一行时删完就该是空表；还有剩余时，被删的那一条
                    // 绝不能还留在表尾（防止手滑删成第 0 行）
                    const bool removedRight = context.frame.cfg.runPlan.empty() ||
                        context.frame.cfg.runPlan.back().target != lastTarget;
                    context.record(
                        removedOne && removedRight,
                        "选中最后一行后『删除选中』删掉的正是那一行",
                        "rows=" + std::to_string(context.frame.cfg.runPlan.size()) +
                            " 期望=" + std::to_string(keptRows - 1)
                    );
                }
            }
        }
    }

    // 按钮动作的安全性：这些计数器必须涨，而机器绝不能真的重启/封装。
    // SRS 面板在图纸里是 Visible=False（要靠按钮切出来，我们没做切换），
    // 面板藏着时按钮点不到，这条就只在面板可见时才要求计数。
    context.record(
        !srsPanelVisible(context) || context.frame.srsRunCount >= 1,
        "SRS 执行按钮只记录意图（不真跑 dism）",
        "count=" + std::to_string(context.frame.srsRunCount)
    );
    context.record(
        context.frame.sysprepRunCount >= 1,
        "开始封装按钮只记录意图（不启动 sysprep）",
        "count=" + std::to_string(context.frame.sysprepRunCount)
    );
    context.record(
        context.frame.scanCount >= 1,
        "重新体检按钮触发了采集",
        "count=" + std::to_string(context.frame.scanCount)
    );

    // 体检页的状态机：点过体检必须停在「结果」态，且结果面板真的可见。
    // 只数 scanCount 是不够的 —— 计数涨了但面板没切过去，用户看到的还是初始页。
    // 注意：前面的走查已经切到别的页了，这里必须先切回第 1 页 ——
    // panel->controlAt() 取的是**当前页**的控件，跨页拿到的句柄是错的
    // （实测：不切页时点「处理」列一点反应都没有，计数器不动）。
    {
        context.frame.selectPageForCapture(0);
        pumpMessages(2);
        const Page* system = findPage(context.frame.pages, "system");
        bool outVisible = false;
        bool initialVisible = false;
        if (system != nullptr)
        {
            for (const Group& group : system->groups)
            {
                if (group.id == "Gb_ScanOutList")
                {
                    outVisible = group.visible;
                }
                if (group.id == "Gb_Osallinfo")
                {
                    initialVisible = group.visible;
                }
            }
        }
        context.record(
            context.frame.scanView.stage == ScanStage::Results && outVisible && !initialVisible,
            "体检后切到扫描结果面板（Gb_ScanOutList 可见、初始面板让位）",
            std::string("stage=") + std::to_string(static_cast<int>(context.frame.scanView.stage))
        );

        // 三栏开机启动项都要真的出现在结果表里：SC 的 [Scandata] 把
        // 启动项_文件 / 服务名 / 计划任务 分成三行，缺一行就是漏了 SC 的体检项。
        // 只查模型不够（模型有、控件里丢了的情况真实发生过），这里直接读控件文本。
        {
            const Page* live = findPage(context.frame.pages, "system");
            const int flat = live == nullptr ? -1 : indexOfField(*live, "Lv_ScanOut");
            HWND list = flat >= 0 ? context.frame.panel->controlAt(flat) : nullptr;
            std::string firstColumn;
            if (list != nullptr)
            {
                const int rows = static_cast<int>(::SendMessageW(list, LVM_GETITEMCOUNT, 0, 0));
                for (int row = 0; row < rows && row < 80; ++row)
                {
                    wchar_t text[256] = {};
                    LVITEMW item = {};
                    item.iSubItem = 1; // 「项目」列
                    item.pszText = text;
                    item.cchTextMax = static_cast<int>(std::size(text));
                    ::SendMessageW(
                        list, LVM_GETITEMTEXTW, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&item)
                    );
                    for (wchar_t* ch = text; *ch != L'\0'; ++ch)
                    {
                        if (*ch < 128)
                        {
                            firstColumn.push_back(static_cast<char>(*ch));
                        }
                        else
                        {
                            const int need =
                                ::WideCharToMultiByte(CP_UTF8, 0, ch, 1, nullptr, 0, nullptr, nullptr);
                            char buffer[8] = {};
                            if (need > 0 && need < static_cast<int>(std::size(buffer)))
                            {
                                ::WideCharToMultiByte(CP_UTF8, 0, ch, 1, buffer, need, nullptr, nullptr);
                                firstColumn.append(buffer, static_cast<std::size_t>(need));
                            }
                        }
                    }
                    firstColumn.push_back('\n');
                }
            }
            const auto hasRow = [&firstColumn](const char* needle) {
                return firstColumn.find(needle) != std::string::npos;
            };
            context.record(
                hasRow("启动项_文件"), "结果表里出现「启动项_文件」这一行", firstColumn.substr(0, 120)
            );
            context.record(
                hasRow("启动项_服务名"), "结果表里出现「启动项_服务名」这一行", firstColumn.substr(0, 120)
            );
            context.record(
                hasRow("启动项_计划任务"), "结果表里出现「启动项_计划任务」这一行", firstColumn.substr(0, 120)
            );
        }
    }

    // 一键修复 / 立即处理 的接线：冒烟是 dry-run，只要求计数器涨、绝不真改注册表。
    {
        context.frame.selectPageForCapture(0);
        pumpMessages(2);
        const Page* system = findPage(context.frame.pages, "system");
        HWND repairButton = nullptr;
        const osp::ui::Field* list = nullptr;
        int listFlat = -1;
        if (system != nullptr)
        {
            listFlat = indexOfField(*system, "Lv_ScanOut");
            if (const int flat = indexOfField(*system, "Btn_OsRepair"); flat >= 0)
            {
                repairButton = context.frame.panel->controlAt(flat);
            }
            list = osp::ui::findField(*system, "Lv_ScanOut");
        }

        std::size_t actionRow = static_cast<std::size_t>(-1);
        if (list != nullptr)
        {
            for (std::size_t i = 0; i < list->rowActions.size(); ++i)
            {
                if (!list->rowActions[i].empty())
                {
                    actionRow = i;
                    break;
                }
            }
        }

        const int repairBefore = context.frame.repairRunCount;
        if (repairButton != nullptr && ::IsWindowVisible(repairButton))
        {
            ::SendMessageW(repairButton, BM_CLICK, 0, 0);
            pumpMessages(2);
        }
        context.record(
            // 没有可修项时按钮不显示，那就不该要求计数涨
            repairButton == nullptr || !::IsWindowVisible(repairButton)
                ? context.frame.repairRunCount == repairBefore
                : context.frame.repairRunCount == repairBefore + 1,
            "一键修复按钮接上了动作（冒烟只记意图，不真改注册表）",
            "count=" + std::to_string(context.frame.repairRunCount)
        );

        // 「立即处理」在列表最后一列：发一条 NM_CLICK 走真实通知路径
        const int instantBefore = context.frame.instantFixCount;
        HWND listHandle = listFlat >= 0 ? context.frame.panel->controlAt(listFlat) : nullptr;
        if (listHandle != nullptr && actionRow != static_cast<std::size_t>(-1) && list != nullptr)
        {
            NMITEMACTIVATE hit = {};
            hit.hdr.hwndFrom = listHandle;
            hit.hdr.idFrom = static_cast<UINT_PTR>(kIdcFieldBase + listFlat);
            hit.hdr.code = NM_CLICK;
            hit.iItem = static_cast<int>(actionRow);
            hit.iSubItem = static_cast<int>(list->columns.size()) - 1;
            ::SendMessageW(
                ::GetParent(listHandle), WM_NOTIFY, hit.hdr.idFrom, reinterpret_cast<LPARAM>(&hit)
            );
            pumpMessages(2);
        }
        context.record(
            actionRow == static_cast<std::size_t>(-1) ? (context.frame.instantFixCount == instantBefore)
                                                      : context.frame.instantFixCount == instantBefore + 1,
            "列表「处理」列点一下就走「立即处理」（冒烟只记意图）",
            "count=" + std::to_string(context.frame.instantFixCount) +
                " row=" + std::to_string(static_cast<int>(actionRow))
        );
    }

    // ---------------------------------------------------------------- 菜单与配置读写
    //
    // 外壳改成参考图的形态后，窗口上不再挂菜单条（参考图本来就没有），
    // 文件/工具两项挂到底栏「菜单」按钮弹出的下拉里。所以这里不能再问
    // ::GetMenu(handle)：那个调用永远返回 0，会误报成「菜单没了」。
    // 改成核三件事：①窗口确实没有菜单条 ②下拉菜单对象里两项都在
    // ③「菜单」按钮真的建出来了。
    if (handle != nullptr)
    {
        context.record(::GetMenu(handle) == nullptr, "窗口没有菜单条（参考图形态）");

        HMENU menu = context.frame.mainMenu.m_hMenu;
        const int topCount = menu != nullptr ? static_cast<int>(::GetMenuItemCount(menu)) : 0;
        context.record(
            menu != nullptr && topCount == 2,
            "顶栏『菜单』下拉里是『文件』与『工具』两项",
            "顶层项数=" + std::to_string(topCount)
        );

        wchar_t firstItem[64] = {};
        if (menu != nullptr)
        {
            ::GetMenuStringW(menu, 0, firstItem, static_cast<int>(std::size(firstItem)), MF_BYPOSITION);
        }
        const std::string firstLabel = fromWide(std::wstring(firstItem));
        context.record(
            firstLabel.find("文件") != std::string::npos, "第一项是『文件』菜单", "实际=" + firstLabel
        );

        HMENU fileMenu = menu != nullptr ? ::GetSubMenu(menu, 0) : nullptr;
        const int fileCount = fileMenu != nullptr ? static_cast<int>(::GetMenuItemCount(fileMenu)) : 0;
        context.record(
            fileCount == 4,
            "『文件』菜单是 打开配置 / 另存为配置 / 分隔线 / 退出",
            "项数=" + std::to_string(fileCount)
        );

        // 顶栏右侧四枚按钮：按 SC 的实测矩形逐条核对（32x26 @ y=0，x=669/702/735/768）。
        // 它们没有文字（纯图标，与 SC 一致），所以判据是几何而不是标题。
        std::string winDetail;
        int winFound = 0;
        for (int i = 0; i < kWinBtnCount; ++i)
        {
            HWND button = context.frame.winButton[i].m_hWnd;
            if (button == nullptr)
            {
                winDetail += "[" + std::to_string(i) + "]缺失 ";
                continue;
            }
            ++winFound;
            RECT box = {};
            ::GetWindowRect(button, &box);
            const int bw = box.right - box.left;
            const int bh = box.bottom - box.top;
            POINT origin = {box.left, box.top};
            ::MapWindowPoints(nullptr, handle, &origin, 1);
            if (bw != kWinBtnWidth || bh != kWinBtnHeight || origin.x != kWinBtnX[i])
            {
                winDetail += "[" + std::to_string(i) + "]" + std::to_string(bw) + "x" + std::to_string(bh) +
                    "@" + std::to_string(origin.x) + " ";
            }
        }
        context.record(
            winFound == kWinBtnCount && winDetail.empty(),
            "顶栏四枚窗口按钮 32x26 @ 669/702/735/768",
            winDetail
        );

        // 五个导航按钮的几何：100x78 @ y=23，x=16/122/228/334/440（SC 实测）
        std::string navGeomDetail;
        int navGeomBad = 0;
        for (int i = 0; i < kNavCount; ++i)
        {
            HWND button = context.frame.navButtonHandle(i);
            if (button == nullptr)
            {
                continue;
            }
            RECT box = {};
            ::GetWindowRect(button, &box);
            POINT origin = {box.left, box.top};
            ::MapWindowPoints(nullptr, handle, &origin, 1);
            if ((box.right - box.left) != kNavWidth || (box.bottom - box.top) != kNavHeight ||
                origin.x != kNavX[i] || origin.y != kNavTop)
            {
                ++navGeomBad;
                navGeomDetail += "[" + std::to_string(i) + "]" + std::to_string(origin.x) + "," +
                    std::to_string(origin.y) + " " + std::to_string(box.right - box.left) + "x" +
                    std::to_string(box.bottom - box.top) + " ";
            }
        }
        context.record(navGeomBad == 0, "五个导航按钮 100x78 @ y=23，x 逐条符合 SC 实测", navGeomDetail);

        // 页脚两行：482x16 @ 36,516 与 268x16 @ 524,516
        {
            std::string footDetail;
            const struct
            {
                HWND handle;
                int x;
                int w;
                const char* name;
            } footRows[] = {
                {context.frame.statusLeft.m_hWnd, 36, 482, "版本行"},
                {context.frame.footerCopyright.m_hWnd, 524, 268, "版权行"},
            };
            for (const auto& row : footRows)
            {
                if (row.handle == nullptr)
                {
                    footDetail += std::string(row.name) + "缺失 ";
                    continue;
                }
                RECT box = {};
                ::GetWindowRect(row.handle, &box);
                POINT origin = {box.left, box.top};
                ::MapWindowPoints(nullptr, handle, &origin, 1);
                if (origin.x != row.x || origin.y != kFooterTop || (box.right - box.left) != row.w)
                {
                    footDetail += std::string(row.name) + "=" + std::to_string(origin.x) + "," +
                        std::to_string(origin.y) + " " + std::to_string(box.right - box.left) + " ";
                }
            }
            context.record(footDetail.empty(), "页脚两行几何符合 SC 实测（36,516 与 524,516）", footDetail);
        }

        // 菜单命令走真实 WM_COMMAND（与用户点菜单同一条路径）
        const int scanBefore = context.frame.scanCount;
        ::SendMessageW(handle, WM_COMMAND, MAKEWPARAM(kIdcMenuScanNow, 0), 0);
        pumpMessages(2);
        context.record(
            context.frame.scanCount == scanBefore + 1,
            "菜单命令『立即封装体检』真的执行了体检",
            "before=" + std::to_string(scanBefore) + " after=" + std::to_string(context.frame.scanCount)
        );

        // 动过控件之后必须被标记成「有未保存修改」
        context.record(
            context.frame.configDirty,
            "编辑过控件后进入未保存状态",
            std::string("configDirty=") + (context.frame.configDirty ? "1" : "0")
        );
        context.record(
            windowText(handle).find("*") != std::string::npos,
            "窗口标题里出现了未保存标记 *",
            windowText(handle)
        );
    }

    // 配置读写：界面上改过的值存成 cfg.json，再读回来必须与内存里的页面模型一致
    {
        const std::filesystem::path work = std::filesystem::temp_directory_path() / "ospt-ui-smoke";
        std::error_code ec;
        std::filesystem::create_directories(work, ec);
        const std::filesystem::path cfgPath = work / "roundtrip.json";

        context.frame.applyAllPages();
        const std::string savedJson = config::toJson(context.frame.cfg);
        std::string error;
        context.record(
            saveConfigFile(cfgPath.string(), context.frame.cfg, error),
            "配置能存成 cfg.json",
            error.empty() ? cfgPath.string() : error
        );

        config::Config reloaded;
        error.clear();
        const bool loaded = loadConfigFile(cfgPath.string(), reloaded, error);
        context.record(loaded, "cfg.json 能读回来", error.empty() ? cfgPath.string() : error);
        if (loaded)
        {
            context.record(
                config::toJson(reloaded) == savedJson,
                "读回来的配置与存出去前逐字一致",
                std::to_string(savedJson.size()) + " 字节"
            );
            // 两次 pagesFromConfig(cfg) 会各自重采一次体检，磁盘/页面文件用量在两个采样之间
            // 漂 0.01GB 就又不一样了（CI x64 runner 偶发红）。两边共用同一份报告。
            const osp::sysinfo::CheckupReport report = osp::sysinfo::collect();
            context.record(
                toJson(pagesFromConfig(reloaded, report)) ==
                    toJson(pagesFromConfig(context.frame.cfg, report)),
                "用文件里的配置重建页面与当前页面一致"
            );
        }

        // 错误路径：非法 JSON 必须被拒绝、给出原因，而且不崩
        const std::filesystem::path badPath = work / "broken.json";
        {
            std::ofstream bad(badPath, std::ios::binary | std::ios::trunc);
            bad << "{ this is not json ";
        }
        config::Config ignored;
        error.clear();
        const bool badLoaded = loadConfigFile(badPath.string(), ignored, error);
        context.record(!badLoaded && !error.empty(), "非法 JSON 被拒绝并给出原因", error);
        context.record(true, "非法 JSON 没有把程序搞崩");
    }

    // TSBOX 弹窗（冒烟里不上屏）：尺寸 300x136、控件位置、点确定后的返回值。
    // 必须在主窗口还活着的时候验 —— 它要拿主窗口当 owner。
    for (const auto kind : {osp::ui::ChoiceKind::Restart, osp::ui::ChoiceKind::BroadbandCreate})
    {
        std::string detail;
        const bool ok = osp::ui::smokeChoiceDialog(context.frame.m_hWnd, kind, detail);
        context.record(
            ok,
            std::string("TSBOX 弹窗（") +
                (kind == osp::ui::ChoiceKind::Restart ? "重启方式" : "宽带创建方式") + "）",
            detail
        );
    }

    // TTLMF 任务对话框（同样不上屏）：尺寸 740x400、五个阶段按钮齐、空路径被拦下
    {
        std::string detail;
        const bool ok = osp::ui::smokeTaskDialog(context.frame.m_hWnd, detail);
        context.record(ok, "TTLMF 任务对话框", detail);
    }

    // TMFFUN 高级设置窗体（不上屏）：740x400、页签数、三页控件、保存回写、大小校验
    {
        osp::config::Config scratch = context.frame.cfg;
        std::string detail;
        const bool ok = osp::ui::smokeTmffunDialog(context.frame.m_hWnd, scratch, detail);
        // 验收脚本按 PASS 行里的数字核对，所以把 detail 并进标题（PASS 行不带 detail）
        context.record(ok, "TMFFUN 高级设置窗体：" + detail);
    }

    // 视觉样式：manifest 里没有 comctl32 v6 依赖时，InitCommonControlsEx 会退回 v5，
    // 按钮/页签全变成 Win95 立体灰 —— 这种退化在坐标断言里完全看不出来，必须单独查。
    //
    // 探针必须是**真实控件**：之前查的是 PagePanel（自定义窗口类），它的
    // GetWindowTheme 本来就该是 0，拿它当判据等于什么都没测。
    {
        wchar_t modulePath[MAX_PATH] = {};
        ::GetModuleFileNameW(::GetModuleHandleW(L"comctl32.dll"), modulePath, MAX_PATH);
        const bool v6 = std::wstring(modulePath).find(L"WinSxS") != std::wstring::npos;
        context.record(v6, "控件使用 comctl32 v6 视觉样式（manifest 依赖生效）");

        HWND panel = context.frame.panel != nullptr ? context.frame.panel->m_hWnd : nullptr;
        HWND firstButton = nullptr;
        for (HWND child = ::GetWindow(panel, GW_CHILD); child != nullptr;
             child = ::GetWindow(child, GW_HWNDNEXT))
        {
            wchar_t cls[64] = {};
            ::GetClassNameW(child, cls, 64);
            if (std::wstring(cls) == L"Button")
            {
                firstButton = child;
                break;
            }
        }
        // 会话 0（vmtoolsd 拉起）、经典主题、Server Core 上 IsThemeActive()=0，
        // 这时按钮本来就不该有视觉样式 —— 那是环境的属性，不是程序的缺陷。
        // 但它也不能静默放过：有主题的会话里必须真的挂上，否则等于没验。
        const bool themed = ::IsThemeActive() != 0;
        if (!themed)
        {
            context.record(
                true,
                "环境无视觉样式，跳过按钮主题检查（IsThemeActive=0）",
                "会话 0 / 经典主题下属正常；有主题的会话里这条必须真的通过"
            );
        }
        else
        {
            context.record(
                firstButton != nullptr && ::GetWindowTheme(firstButton) != nullptr,
                "真实按钮挂上了视觉样式（GetWindowTheme 非空）",
                firstButton == nullptr ? "页面上没有按钮"
                                       : "IsThemeActive=" + std::to_string(::IsThemeActive())
            );
        }
    }

    // TAPPMSGFORM 提示框（不上屏）：尺寸 480x242、正文回显、确定返回确认
    {
        std::string detail;
        const bool ok = osp::ui::smokeMessageDialog(context.frame.m_hWnd, detail);
        context.record(ok, "TAPPMSGFORM 提示框：" + detail);
    }

    // 完成页的失败分支：必须把真实原因带出来，而不是只说「错误，执行失败！」
    // 用户原话：「失败页没有任何出错后该怎么办的指引」。
    {
        context.frame.enterDonePage(false, "磁盘空间不足（需要 3.2 GB，可用 0.8 GB）");
        pumpMessages(3);

        const Page* done = findPage(context.frame.pages, "done");
        const Field* label = done == nullptr ? nullptr : findField(*done, "Lab_CompleteErr");
        const Field* successImage = done == nullptr ? nullptr : findField(*done, "PIC_Success");
        context.record(
            label != nullptr && label->visible && label->value.find("磁盘空间不足") != std::string::npos,
            "失败页文案带上了真实原因",
            label == nullptr ? "(缺 Lab_CompleteErr)" : label->value
        );
        context.record(
            label != nullptr && label->note.find("排查顺序") != std::string::npos,
            "失败页把排查步骤写进了悬停提示",
            label == nullptr ? "(缺)" : label->note.substr(0, 40)
        );
        context.record(successImage == nullptr || !successImage->visible, "失败时不显示成功图");

        // 成功分支要反过来：错误文案隐藏、成功图显示
        context.frame.enterDonePage(true, std::string());
        pumpMessages(3);
        const Page* done2 = findPage(context.frame.pages, "done");
        const Field* err2 = done2 == nullptr ? nullptr : findField(*done2, "Lab_CompleteErr");
        const Field* ok2 = done2 == nullptr ? nullptr : findField(*done2, "PIC_Success");
        context.record(
            err2 != nullptr && !err2->visible && ok2 != nullptr && ok2->visible,
            "成功时错误文案隐藏、成功图显示"
        );

        // 完成页的「返回」必须存在：图纸倒计时文案写着「如需取消请点“返回”」，
        // 没有这个按钮，文案就是空头支票。
        {
            const Page* backPage = findPage(context.frame.pages, "done");
            const Field* backField = backPage == nullptr ? nullptr : findField(*backPage, "Btn_Back");
            context.record(
                backField != nullptr && backField->visible,
                "完成页有「返回」按钮（图纸文案指向它）",
                backField == nullptr ? "(缺 Btn_Back)" : backField->label
            );

            // 进度条不得压在按钮上：图纸里 Pro_End(254..262) 与
            // 关机/重启(242..269) 是叠着的，我们把它默认隐藏
            const Field* endBar = backPage == nullptr ? nullptr : findField(*backPage, "Pro_End");
            context.record(
                endBar != nullptr && !endBar->visible,
                "完成页的进度条不显示，避免压在关机/重启按钮底下",
                endBar == nullptr ? "(缺 Pro_End)" : "visible=1"
            );
        }

        // 倒计时只在用户选了「重启」时出现，且「返回」能取消它。
        // 原来是无条件 success → 10 秒后重启，把用户选的「停留在当前界面」
        // 或「关机」当没写。
        {
            context.frame.cfg.sysprep.afterAction = "stay";
            context.frame.enterDonePage(true, std::string());
            pumpMessages(2);
            const Page* stayPage = findPage(context.frame.pages, "done");
            const Field* stayCountdown =
                stayPage == nullptr ? nullptr : findField(*stayPage, "Lab_Countdown");
            context.record(
                stayCountdown != nullptr && !stayCountdown->visible && context.frame.doneCountdown == 0,
                "选「停留在当前界面」时不起重启倒计时",
                "countdown=" + std::to_string(context.frame.doneCountdown)
            );

            context.frame.cfg.sysprep.afterAction = "reboot";
            context.frame.enterDonePage(true, std::string());
            pumpMessages(2);
            const Page* rebootPage = findPage(context.frame.pages, "done");
            const Field* rebootCountdown =
                rebootPage == nullptr ? nullptr : findField(*rebootPage, "Lab_Countdown");
            context.record(
                rebootCountdown != nullptr && rebootCountdown->visible && context.frame.doneCountdown == 10,
                "选「重启」时起 10 秒倒计时",
                "countdown=" + std::to_string(context.frame.doneCountdown)
            );

            // 点「返回」：倒计时必须停、计数 +1（dryRun 下不真的切页）
            const int beforeCancel = context.frame.countdownCancelCount;
            if (HWND backButton = context.frame.panel->controlAt(indexOfField(*rebootPage, "Btn_Back"));
                backButton != nullptr)
            {
                ::SendMessageW(backButton, BM_CLICK, 0, 0);
                pumpMessages(2);
            }
            context.record(
                context.frame.countdownCancelCount == beforeCancel + 1 && context.frame.doneCountdown == 0,
                "点「返回」取消了自动重启倒计时",
                "cancel=" + std::to_string(context.frame.countdownCancelCount) +
                    " countdown=" + std::to_string(context.frame.doneCountdown)
            );
            context.frame.cfg.sysprep.afterAction.clear();
        }
    }

    // ---------------------------------------------------------------- 服务器授权模式（Gb_Sysprep_Ser）
    // 这一组的行为分两半：界面上「同时连接数」跟着「每服务器」走（选每设备就置灰），
    // 落盘上它进 Sysprep.inf 的 [LicenseFilePrintData]。这里验界面那一半；
    // 落盘那一半由单测与工序 5 的日志覆盖。
    {
        const Page* found = findPage(context.frame.pages, "sysprep");
        const int sysprepIndex = found == nullptr ? -1 : static_cast<int>(found - context.frame.pages.data());
        if (sysprepIndex >= 0)
        {
            context.frame.showPage("sysprep");
            pumpMessages(3);
            const Page page = context.frame.pages[static_cast<std::size_t>(sysprepIndex)];
            HWND everyone = nullptr;
            HWND perServer = nullptr;
            HWND count = nullptr;
            for (int i = 0; i < static_cast<int>(page.groups.size()); ++i)
            {
                for (int j = 0; j < static_cast<int>(page.groups[static_cast<std::size_t>(i)].fields.size());
                     ++j)
                {
                    const Field& field =
                        page.groups[static_cast<std::size_t>(i)].fields[static_cast<std::size_t>(j)];
                    if (field.id != "Rb_EveryOne" && field.id != "Rb_EverySer" && field.id != "Se_Serconut")
                    {
                        continue;
                    }
                    HWND control = context.frame.panel->controlAt(indexOfField(page, field.id));
                    if (field.id == "Rb_EveryOne")
                    {
                        everyone = control;
                    }
                    else if (field.id == "Rb_EverySer")
                    {
                        perServer = control;
                    }
                    else
                    {
                        count = control;
                    }
                }
            }
            if (everyone != nullptr && perServer != nullptr && count != nullptr)
            {
                // 默认是「每设备或每用户」：同时连接数应该是灰的
                ::SendMessageW(everyone, BM_CLICK, 0, 0);
                pumpMessages(2);
                context.record(
                    ::IsWindowEnabled(count) == FALSE,
                    "选「每设备或每用户」时同时连接数置灰",
                    std::string("enabled=") + (::IsWindowEnabled(count) ? "1" : "0")
                );
                // 切到「每服务器」：框要能用，单选状态也要落到页面模型上。
                // 配置（cfg）不在这里核：它由 applyTo() 在「开始封装/部署」那一刻才写，
                // 点一下单选就要求 cfg 变，等于要求界面每一下都回写配置文件。
                ::SendMessageW(perServer, BM_CLICK, 0, 0);
                pumpMessages(2);
                const Field* everyoneField =
                    findField(context.frame.pages[static_cast<std::size_t>(sysprepIndex)], "Rb_EveryOne");
                const Field* perServerField =
                    findField(context.frame.pages[static_cast<std::size_t>(sysprepIndex)], "Rb_EverySer");
                context.record(
                    ::IsWindowEnabled(count) != FALSE && perServerField != nullptr &&
                        perServerField->checked && everyoneField != nullptr && !everyoneField->checked,
                    "选「每服务器」时同时连接数可用",
                    std::string("enabled=") + (::IsWindowEnabled(count) ? "1" : "0") +
                        " perServer=" + (perServerField != nullptr && perServerField->checked ? "1" : "0")
                );
                // 再切回「每设备」：框重新置灰，配置也回到 false
                ::SendMessageW(everyone, BM_CLICK, 0, 0);
                pumpMessages(2);
                const Field* backField =
                    findField(context.frame.pages[static_cast<std::size_t>(sysprepIndex)], "Rb_EveryOne");
                context.record(
                    ::IsWindowEnabled(count) == FALSE && backField != nullptr && backField->checked,
                    "切回「每设备或每用户」时同时连接数重新置灰",
                    std::string("enabled=") + (::IsWindowEnabled(count) ? "1" : "0") +
                        " everyone=" + (backField != nullptr && backField->checked ? "1" : "0")
                );
            }
            else
            {
                context.record(false, "服务器授权模式三个控件都在", "有控件没找到");
            }
        }
        else
        {
            context.record(false, "找到封装过程页", "indexOfPage 返回 -1");
        }
    }

    // 退出无崩溃：销毁窗口并确认进程能继续
    context.frame.DestroyWindow();
    pumpMessages(5);
    context.record(true, "窗口销毁无崩溃");
    context.record(context.frame.panel == nullptr, "面板随窗口一起销毁");

    if (visible)
    {
        context.record(true, "（可见模式）窗口已按请求显示过");
    }

    context.result.excludedControls = excludedControlIds();
    context.result.powerActionRequests = context.frame.powerActionRequests;
    context.result.powerActionsDryRun = context.frame.powerActionsDryRun;
    context.result.forbiddenBindings = forbiddenBindings();
    result = context.result;
    result.ok = (result.failures == 0);

    if (context.moduleInitialized)
    {
        _Module.Term();
    }
    return result;
}

// ---------------------------------------------------------------- 离屏截图（--ui-shot）
//
// 本机桌面上常有置顶窗口，屏幕截图会被挡住；这里直接让窗口把自己的内容画到
// 内存 DIB 上，逐页存成 BMP，用来核对版面和观感。
bool saveWindowToBmp(HWND window, const std::string& path, bool fromScreen)
{
    // 一律按整窗（含标题栏与边框）取尺寸与位置。
    // 之前离线截图只取客户区，于是证据里根本看不到系统的标题栏、
    // 最小化 / 最大化 / 关闭按钮 —— 用户据截图质疑「连最小化和关闭都没有」，
    // 这就是原因：图里被裁掉了，不是窗口没有。
    RECT windowBox = {};
    ::GetWindowRect(window, &windowBox);
    const int width = windowBox.right - windowBox.left;
    const int height = windowBox.bottom - windowBox.top;
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // 自上而下
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* pixels = nullptr;
    HDC screen = ::GetDC(nullptr);
    HDC memory = ::CreateCompatibleDC(screen);
    HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    ::ReleaseDC(nullptr, screen);
    if (bitmap == nullptr || pixels == nullptr)
    {
        ::DeleteDC(memory);
        return false;
    }

    const HGDIOBJ old = ::SelectObject(memory, bitmap);
    {
        // DIB 初始内容未定义（实测是黑的）。先铺一层"不该看见"的洋红：
        // 离线截图里凡是留下洋红的地方就是没有控件画过，一眼能看出漏画区域。
        RECT all = {0, 0, width, height};
        HBRUSH probe = ::CreateSolidBrush(RGB(255, 0, 255));
        ::FillRect(memory, &all, probe);
        ::DeleteObject(probe);
    }
    if (fromScreen)
    {
        // 从屏幕上抓：能拿到主题样式（WM_PRINT 画不出来），代价是窗口必须真的可见、
        // 且不被别的窗口挡住。
        RECT box = {};
        ::GetWindowRect(window, &box);
        HDC screenDc = ::GetDC(nullptr);
        ::BitBlt(memory, 0, 0, width, height, screenDc, box.left, box.top, SRCCOPY);
        ::ReleaseDC(nullptr, screenDc);
    }
    else
    {
        // PRF_NONCLIENT 负责标题栏与边框，PRF_CLIENT 是内容区。
        ::SendMessageW(
            window, WM_PRINT, reinterpret_cast<WPARAM>(memory), PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND
        );
        // 顶栏是我们自己在 WM_NCPAINT 里画的，WM_PRINT 的 PRF_NONCLIENT
        // 不会回放自绘内容，这里按同样的画法补一遍，保证证据图里
        // 有蓝渐变顶栏与右端三枚窗口按钮。
        {
            wchar_t title[512] = {};
            ::GetWindowTextW(window, title, static_cast<int>(std::size(title)));
            POINT clientOrigin = {0, 0};
            ::ClientToScreen(window, &clientOrigin);
            RECT band = {0, 0, width, clientOrigin.y - windowBox.top};
            skin::paintCaption(memory, band, std::wstring(title));
        }

        // 子控件的坐标是相对客户区的，加到「客户区在整窗里的偏移」上。
        RECT clientBox = {};
        ::GetClientRect(window, &clientBox);
        POINT clientOrigin = {0, 0};
        ::ClientToScreen(window, &clientOrigin);
        printWindowTree(
            window,
            memory,
            clientOrigin.x - windowBox.left,
            clientOrigin.y - windowBox.top,
            skin::palette().pageBg
        );
    }
    ::GdiFlush();

    // 32bpp DIB 的 alpha 通道是垃圾，BMP 里按 24 位存，避免看图工具显示成全透明
    const int rowBytes = ((width * 3 + 3) / 4) * 4;
    std::vector<unsigned char> rows(static_cast<std::size_t>(rowBytes) * static_cast<std::size_t>(height), 0);
    const auto* source = static_cast<const unsigned char*>(pixels);
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const unsigned char* pixel = source + (static_cast<std::size_t>(y) * width + x) * 4;
            unsigned char* target =
                rows.data() + static_cast<std::size_t>(y) * rowBytes + static_cast<std::size_t>(x) * 3;
            target[0] = pixel[0];
            target[1] = pixel[1];
            target[2] = pixel[2];
        }
    }

    ::SelectObject(memory, old);
    ::DeleteObject(bitmap);
    ::DeleteDC(memory);

    BITMAPFILEHEADER header = {};
    BITMAPINFOHEADER bmpInfo = info.bmiHeader;
    bmpInfo.biBitCount = 24; // 下面按 24 位写，头里必须也写 24
    bmpInfo.biHeight = -height;
    bmpInfo.biSizeImage = static_cast<DWORD>(rows.size());
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(bmpInfo);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(rows.size());

    std::ofstream out(win7::pathFromUtf8(path), std::ios::binary | std::ios::trunc);
    if (!out)
    {
        return false;
    }
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(&bmpInfo), sizeof(bmpInfo));
    out.write(reinterpret_cast<const char*>(rows.data()), static_cast<std::streamsize>(rows.size()));
    return out.good();
}

int capturePagesToFiles(const std::string& prefix, bool fromScreen)
{
    // 前缀所在目录不存在就建出来：--ui-shot C:\new\shot 不该因为目录没建就一张都写不出
    {
        const std::filesystem::path parent = std::filesystem::path(prefix).parent_path();
        if (!parent.empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
        }
    }

    MainFrame frame;
    _Module.Init(nullptr, GetModuleHandleW(nullptr));

    INITCOMMONCONTROLSEX controls = {};
    controls.dwSize = sizeof(controls);
    controls.dwICC =
        ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    ::InitCommonControlsEx(&controls);

    // 按客户区 800x540 反推窗口尺寸：直接把 800x540 当窗口尺寸，客户区只有
    // 784x481，整页会被缩到 0.98 倍，控件位置和图纸对不上。
    RECT rect = {0, 0, kMainWindowWidth, kMainWindowHeight};
    // 第三个参数是「有没有菜单条」：菜单已移到顶栏按钮里，这里必须传 FALSE，
    // 否则客户区会凭空多出 20px 菜单高度，底栏被顶出窗口。
    // 无边框：SC 的主窗体 800x540 里全是客户区，标题栏/最小化/关闭都是它自己
    // 画在客户区里的控件（实测 32x26 @ y=0）。这里照做 —— 加系统标题栏会把
    // 整窗撑到 816x579，与实测尺寸立刻不符。
    // 保留 WS_SYSMENU | WS_MINIMIZEBOX 是为了任务栏与 Alt+F4 行为正常。
    const DWORD shellStyle = WS_POPUP | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX;
    ::AdjustWindowRectEx(&rect, shellStyle, FALSE, 0);
    if (frame.Create(nullptr, rect, L"OpenSysprepTool 配置", shellStyle | WS_VISIBLE, WS_EX_APPWINDOW) ==
        nullptr)
    {
        _Module.Term();
        return 4;
    }
    // 不上屏也要有正确的客户区尺寸，否则版面按 0 缩放
    frame.ShowWindow(SW_SHOWNA);
    frame.UpdateWindow();
    frame.pumpForCapture(6);

    if (fromScreen)
    {
        // 屏幕抓取按窗口矩形 1:1 取像素，先把窗口挪到左上角空处并置顶
        ::SetWindowPos(frame.m_hWnd, HWND_TOPMOST, 40, 40, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    }

    int written = 0;
    for (int i = 0; i < static_cast<int>(frame.pages.size()); ++i)
    {
        frame.selectPageForCapture(i);
        frame.pumpForCapture(4);
        if (fromScreen)
        {
            ::SetForegroundWindow(frame.m_hWnd);
            ::Sleep(250);
        }
        const std::string path = prefix + "-" + std::to_string(i) + ".bmp";
        if (saveWindowToBmp(frame.m_hWnd, path, fromScreen))
        {
            ++written;
            // 把整窗/客户区/非客户区尺寸一起打出来，让「标题栏到底在不在图里」
            // 变成一串可核对的数字，而不是靠肉眼猜。
            RECT windowBox = {};
            RECT clientBox = {};
            ::GetWindowRect(frame.m_hWnd, &windowBox);
            ::GetClientRect(frame.m_hWnd, &clientBox);
            std::printf(
                "截图 %s  整窗=%dx%d 客户区=%dx%d 非客户区高=%d\n",
                path.c_str(),
                static_cast<int>(windowBox.right - windowBox.left),
                static_cast<int>(windowBox.bottom - windowBox.top),
                static_cast<int>(clientBox.right - clientBox.left),
                static_cast<int>(clientBox.bottom - clientBox.top),
                static_cast<int>((windowBox.bottom - windowBox.top) - (clientBox.bottom - clientBox.top))
            );
            // 版面是按面板客户区宽度等比缩放的，缩放比不为 1 时图上量出来的坐标
            // 就不能和图纸直接比 —— 这两个数必须打出来，否则「差 18px」永远查不明白。
            if (frame.panel != nullptr && frame.panel->m_hWnd != nullptr)
            {
                RECT panelBox = {};
                ::GetClientRect(frame.panel->m_hWnd, &panelBox);
                RECT groupBox = {};
                if (HWND group = ::GetDlgItem(frame.panel->m_hWnd, 1500))
                {
                    ::GetWindowRect(group, &groupBox);
                }
                std::printf(
                    "        面板客户区=%dx%d 首个分组框=%dx%d\n",
                    static_cast<int>(panelBox.right - panelBox.left),
                    static_cast<int>(panelBox.bottom - panelBox.top),
                    static_cast<int>(groupBox.right - groupBox.left),
                    static_cast<int>(groupBox.bottom - groupBox.top)
                );
            }
        }
    }

    // 封装体检有四态，各截一张：只截初始页看不出「正在扫描」「立即处理」「优化完成」
    // 这三屏到底长什么样，而这三屏正是本轮要核对的东西。
    {
        frame.scanReport = osp::sysinfo::collect();
        frame.hasScanReport = true;
        // 从真实体检结果里挑两条可修项：一条画「执行完成」、一条画「执行中...」
        std::string firstFix;
        std::string secondFix;
        for (const osp::sysinfo::Check& check : frame.scanReport.checks)
        {
            if (check.evaluated && check.detected && !check.autoFix.empty())
            {
                if (firstFix.empty())
                {
                    firstFix = check.id;
                }
                else if (secondFix.empty())
                {
                    secondFix = check.id;
                    break;
                }
            }
        }

        struct ScanShot
        {
            osp::ui::ScanStage stage;
            const char* name;
        };
        const ScanShot shots[] = {
            {osp::ui::ScanStage::Scanning, "scanning"},
            {osp::ui::ScanStage::Results, "results"},
            {osp::ui::ScanStage::Repaired, "repaired"},
        };
        for (const ScanShot& shot : shots)
        {
            frame.scanView = osp::ui::ScanView();
            frame.scanView.stage = shot.stage;
            frame.scanView.repairedCount = 3;
            frame.scanView.fixedIds = {firstFix};
            frame.scanView.busyId = secondFix;
            frame.selectPageForCapture(0);
            frame.refreshSystemPage();
            frame.pumpForCapture(4);
            if (fromScreen)
            {
                ::SetForegroundWindow(frame.m_hWnd);
                ::Sleep(250);
            }
            const std::string path = prefix + "-" + shot.name + ".bmp";
            if (saveWindowToBmp(frame.m_hWnd, path, fromScreen))
            {
                ++written;
                std::printf("截图 %s  （体检页：%s）\n", path.c_str(), shot.name);
            }
        }
        // 复原成初始态，免得后续页面截图带着体检结果
        frame.scanView = osp::ui::ScanView();
        frame.refreshSystemPage();
    }

    frame.DestroyWindow();
    _Module.Term();
    return written > 0 ? 0 : 5;
}

int runApplication(const std::string& initialConfigPath)
{
    if (GetProcessWindowStation() == nullptr) // NOLINT
    {
        std::fputs("无窗口站（无头环境），打不开配置界面。用 --ui-smoke-test 做无人值守检查。\n", stderr);
        return 3;
    }

    MainFrame frame;

    _Module.Init(nullptr, GetModuleHandleW(nullptr));

    INITCOMMONCONTROLSEX controls = {};
    controls.dwSize = sizeof(controls);
    controls.dwICC =
        ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    ::InitCommonControlsEx(&controls);

    // 按客户区 800x540 反推窗口尺寸：直接把 800x540 当窗口尺寸，客户区只有
    // 784x481，整页会被缩到 0.98 倍，控件位置和图纸对不上。
    RECT rect = {0, 0, kMainWindowWidth, kMainWindowHeight};
    // 第三个参数是「有没有菜单条」：菜单已移到顶栏按钮里，这里必须传 FALSE，
    // 否则客户区会凭空多出 20px 菜单高度，底栏被顶出窗口。
    // 无边框：SC 的主窗体 800x540 里全是客户区，标题栏/最小化/关闭都是它自己
    // 画在客户区里的控件（实测 32x26 @ y=0）。这里照做 —— 加系统标题栏会把
    // 整窗撑到 816x579，与实测尺寸立刻不符。
    // 保留 WS_SYSMENU | WS_MINIMIZEBOX 是为了任务栏与 Alt+F4 行为正常。
    const DWORD shellStyle = WS_POPUP | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX;
    ::AdjustWindowRectEx(&rect, shellStyle, FALSE, 0);
    if (frame.Create(nullptr, rect, L"OpenSysprepTool 配置", shellStyle | WS_VISIBLE, WS_EX_APPWINDOW) ==
        nullptr)
    {
        _Module.Term();
        std::fprintf(stderr, "创建主窗口失败，GetLastError=%lu\n", GetLastError());
        return 4;
    }

    frame.ShowWindow(SW_SHOWNORMAL);
    frame.UpdateWindow();

    // 启动时带了配置文件就直接载入；载入失败只在界面上报警，不退出
    if (!initialConfigPath.empty())
    {
        frame.loadConfigFrom(initialConfigPath);
    }
    else
    {
        // 初始提示要能在页脚 482px 的版本行里放下（宋体 9pt 实测 456px）；
        // 原句多出「文件菜单」四字就溢出到省略号了。
        frame.setStatus("就绪：可打开 / 另存为配置（cfg.json）");
    }

    // 常驻消息循环：等到窗口关闭（WM_QUIT）才返回
    MSG message = {};
    while (::GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
        ++frame.messageCount;
    }

    _Module.Term();
    return static_cast<int>(message.wParam);
}

std::string smokeReport(const SmokeResult& result)
{
    std::string out;
    out += "UI 冒烟测试（宪章 §8 M7b）\n";

    if (result.skipped)
    {
        out += std::string(kSkipMarker) + "  " + result.skipReason + "\n";
        out += "RESULT: SMOKE-SKIP\n";
        return out;
    }

    for (const std::string& line : result.lines)
    {
        out += "  " + line + "\n";
    }
    out += "\n打开页面 " + std::to_string(result.pagesOpened) + " 个，驱动控件 " +
        std::to_string(result.controlsDriven) + " 个\n";
    out += "检查 " + std::to_string(result.checks) + " 项，失败 " + std::to_string(result.failures) + " 项\n";
    out += result.ok ? "RESULT: SMOKE-OK\n" : "RESULT: SMOKE-FAILED\n";
    return out;
}

std::string smokeJson(const SmokeResult& result)
{
    const auto quote = [](const std::string& text) {
        std::string out;
        for (const char ch : text)
        {
            if (ch == '"' || ch == '\\')
            {
                out += '\\';
            }
            if (ch == '\n')
            {
                out += "\\n";
                continue;
            }
            out += ch;
        }
        return out;
    };

    std::string out = "{\n";
    out += "  \"schemaVersion\": 2,\n";
    out += std::string("  \"ok\": ") + (result.ok ? "true" : "false") + ",\n";
    out += std::string("  \"skipped\": ") + (result.skipped ? "true" : "false") + ",\n";
    out += "  \"skipReason\": \"" + quote(result.skipReason) + "\",\n";
    out += "  \"checks\": " + std::to_string(result.checks) + ",\n";
    out += "  \"failures\": " + std::to_string(result.failures) + ",\n";
    out += "  \"pagesOpened\": " + std::to_string(result.pagesOpened) + ",\n";
    out += "  \"controlsDriven\": " + std::to_string(result.controlsDriven) + ",\n";

    // 页面一览：走查时按这份清单核对「哪些页开了、每页多少字段与控件」
    out += "  \"pages\": [";
    for (std::size_t i = 0; i < result.pages.size(); ++i)
    {
        const PageSummary& page = result.pages[i];
        out += "\n    {\"id\": \"" + quote(page.id) + "\", \"title\": \"" + quote(page.title) +
            "\", \"dfmSheet\": \"" + quote(page.dfmSheet) + "\", \"fields\": " + std::to_string(page.fields) +
            ", \"controls\": " + std::to_string(page.controls) +
            ", \"dfmLayout\": " + (page.dfmLayout ? "true" : "false") +
            ", \"opened\": " + (page.opened ? "true" : "false") + "}";
        if (i + 1 < result.pages.size())
        {
            out += ",";
        }
    }
    out += "\n  ],\n";

    out += "  \"powerActionRequests\": " + std::to_string(result.powerActionRequests) + ",\n";
    out += std::string("  \"powerActionsDryRun\": ") + (result.powerActionsDryRun ? "true" : "false") + ",\n";
    out += "  \"excludedControls\": [";
    for (std::size_t i = 0; i < result.excludedControls.size(); ++i)
    {
        out += "\n    \"" + quote(result.excludedControls[i]) + "\"";
        if (i + 1 < result.excludedControls.size())
        {
            out += ",";
        }
    }
    out += "\n  ],\n";

    out += "  \"forbiddenBindings\": [";
    for (std::size_t i = 0; i < result.forbiddenBindings.size(); ++i)
    {
        out += "\n    \"" + quote(result.forbiddenBindings[i]) + "\"";
        if (i + 1 < result.forbiddenBindings.size())
        {
            out += ",";
        }
    }
    out += "\n  ],\n";

    out += "  \"lines\": [";
    for (std::size_t i = 0; i < result.lines.size(); ++i)
    {
        out += "\n    \"" + quote(result.lines[i]) + "\"";
        if (i + 1 < result.lines.size())
        {
            out += ",";
        }
    }
    out += "\n  ],\n";
    out += "  \"failuresDetail\": [";
    for (std::size_t i = 0; i < result.failuresDetail.size(); ++i)
    {
        out += "\n    \"" + quote(result.failuresDetail[i]) + "\"";
        if (i + 1 < result.failuresDetail.size())
        {
            out += ",";
        }
    }
    out += "\n  ]\n}\n";
    return out;
}

} // namespace osp::ui
