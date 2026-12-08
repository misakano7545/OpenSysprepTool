#pragma once

// 部署画面的四个呈现模块（对标 SC 的四个独立 exe）
//
// SC 把「部署时屏幕上长什么样」做成了四个互相独立的程序：
//   ScProcessBar.exe  —— Items_Line11「四格进度部署模块」
//   ScColourPb.exe    —— Items_Line31「多彩进度条部署模块」
//   Scpicm.exe        —— Items_Line41「图片控件部署模块」
//   TrueTrans         —— Items_Line22「让部署中所有窗体拥有 Aero 风格的控件」
// 之前我们只有一个 paint() 里的 switch：四个分支共用同一套布局，只有进度条那一条
// 画法不同，等于只有一个模块。这里把它们拆成真模块：**布局、配色、窗口样式各自决定**，
// 页面只负责开窗、缓冲、背景图轮换与把状态喂进来。
//
// 为什么模块放在 core 而不是 deploy：单测要直接对每个模块离屏渲染并断言布局差异，
// 而 deploy/ 只产出 osptd.exe，测试目标链的是 osp::core。

#include <windows.h>

#include <array>
#include <string>
#include <vector>

namespace osp::deploy {

// 进度条「自定义样式」的两张图（SC 的 Ed_PbtypeDiybg / Ed_PbtypeDiypro）。
// 和背景图一样用接口而不是 HBITMAP：页面用 GDI+ 解码 PNG/JPG，模块只负责「铺到哪」。
// 部署页时间栏文本（SC 的 Lab_Time_Text）。
//   安装计时（Cb_DM1_Timer）→ 裸 mm:ss，SC 的模块1页就是这么显示的；
//   已用时间（Cb_DM2usetime）→ "已用时间 mm:ss"；
//   系统时间（Cb_DM2systime）→ "系统时间 hh:mm:ss"。
// 计时和已用时间是同一个计数器（SC 两个模块各画一遍，我们只有一页），
// 两个都开时不重复印同一个数字：留下带标签的那条。
std::string composeTimeLine(
    bool installTimer,
    bool elapsed,
    bool systemTime,
    const std::string& elapsedText,
    const std::string& clockText
);

// 快捷键提示行（SC 的 Lab_HotKeyinfo）："F1:任务管理器  F2:设备管理器  F3:命令提示符"。
// 空槽跳过；key 与 tip 都空时整行返回空串。
std::string composeHotkeyHint(const std::vector<std::string>& keys, const std::vector<std::string>& tips);

// "F1".."F12" → VK_F1..VK_F12；认不出返回 0（不注册）。
// SC 的 Cb_Hotkey*key 是 csDropDownList，选项就是 F1..F12，没有修饰键。
int vkFromKeyName(const std::string& key);

class BarImageSource
{
public:
    virtual ~BarImageSource() = default;
    // 把图画进 rect；返回 false 表示这张图不可用（模块应退回纯色）
    virtual bool paint(HDC dc, const RECT& rect) = 0;
};
// 模块执行时需要的一切状态（只读）。页面每帧组一份，模块不持有任何页面状态。
struct Scene
{
    int width = 0;
    int height = 0;
    int percent = 0;
    int doneTasks = 0;
    int totalTasks = 0;
    int failedTasks = 0;

    std::string title;      // 顶部标题（空 = 模块自己给默认文案）
    std::string stageTitle; // 三段文案的标题（SC 的 Text1/2/4）
    std::string stageText;
    // 四段步骤条（SC 模块1 的 Text1~4_DM1_Tilte / Text1~4_DM1_Text）：
    // 模块1 一屏就把四段全画出来，当前到哪一段靠 curStage 挑颜色和下划线，
    // 所以四段都必须传进 Scene —— 只有当前那段的话，另外三段就没字可画。
    std::array<std::string, 4> stageTitles;
    std::array<std::string, 4> stageTexts;
    int curStage = 0;       // 0..3：当前在哪一段（SC 用高亮色 + 下划线标它）
    std::string centerText; // 屏幕中央的状态行（SC 部署画面里的「准备就绪」）
    std::string phaseLabel;
    int phaseOrdinal = 0;
    int phaseTotal = 0;
    std::string taskText;
    std::string statusLine;
    std::vector<std::string> recent;
    bool hotkeyRegistered = false;

    std::string elapsed; // 已用时间，如 "00:42"
    bool showElapsed = true;
    // SC 模块1 的「安装计时」（Cb_DM1_Timer）：模块1 只认这一个开关，
    // 已用时间/系统时间是模块2 的开关（OpenUseTime/OpenSysTime），别混用。
    bool showInstallTimer = false;
    // 部署页右上角的时间栏（SC 的 Lab_Time_Text）整行文本。
    // 由 composeTimeLine() 按三个开关拼好，模块只负责画 —— 四个模块各拼一遍
    // 迟早会拼出四种样子。
    std::string timeLine;
    // 快捷键提示（SC 的 Lab_HotKeyinfo）："F1:任务管理器  F2:设备管理器"
    std::string hotkeyHint;

    // 页面已经铺过背景图（ScDeployBG 的位置）。模块必须据此**跳过**自己的
    // 全屏实底，否则背景永远被盖住 —— 这正是拆模块前的老问题。
    bool hasBackground = false;
    bool hasFontColor = false;
    COLORREF fontColor = RGB(226, 232, 240);
    // 模块自己的配色（SC 的 Lab_DM1_FontHotColor / ProBarColor / ProBarHotColor）。
    // 没配置时保持 has* = false，模块用自己那套默认色 —— 四个模块的默认色本来就不同，
    // 这正是「真的拆开了」的可见证据。
    bool hasFontHotColor = false;
    COLORREF fontHotColor = RGB(255, 200, 96);
    bool hasBarColor = false;
    COLORREF barColor = RGB(52, 62, 78);
    bool hasBarHotColor = false;
    COLORREF barHotColor = RGB(58, 150, 240);
    // 进度条样式（SC 的 Pbtype_*）：0 = 直角彩色，1 = 圆角彩色，2 = 自定义（用下面两张图）
    int barStyle = 0;
    // 自定义样式用的两张图（页面加载好塞进来；空 = 退回纯色）
    BarImageSource* barBackground = nullptr;
    BarImageSource* barFill = nullptr;
};

// 模块决定的版面。单测拿它断言「四个模块的布局确实不一样」，
// 而不是只断言「都画了东西」。
struct Layout
{
    RECT title = {};
    RECT progress = {};
    RECT caption = {};
    RECT detail = {};
    RECT stats = {};
};

// 页面能提供的背景（背景图与多图轮换在页面里，模块只决定要不要铺）
class BackgroundSource
{
public:
    virtual ~BackgroundSource() = default;
    virtual bool hasImage() const = 0;
    virtual bool paint(HDC dc, int width, int height) = 0;
};

class PresentationModule
{
public:
    virtual ~PresentationModule() = default;

    virtual const char* id() const = 0;
    // SC 语言文件里的模块名，界面对照用
    virtual const char* label() const = 0;

    virtual Layout layout(int width, int height) const = 0;

    // 窗口扩展样式：TrueTrans 要分层/玻璃窗体，其余用 WS_EX_TOPMOST
    virtual DWORD windowExStyle() const;
    // TrueTrans 用 DWM 把客户区扩到边框，形成 Aero 玻璃
    virtual bool usesGlassFrame() const;
    // 是不是「有边框的小窗」而不是全屏页。
    // SC 的 TrueTrans 就是这样：它不是画一屏部署页，而是给部署期间的所有窗体套
    // Win7 Aero 边框（资源里那份是 TrueTransparency.exe + skin\Win7_Aero）。
    // 真机上 ScDeploy 日志写的是 `[Deploy.Modular] C:\Windows\ScData\TrueTrans.exe`，
    // 也就是说这一格跑的是个窗口，不是铺满屏幕的页面。
    virtual bool wantsFramedWindow() const;
    // 有边框小窗的尺寸与位置（居中）。默认全屏。
    virtual RECT windowRect(int screenWidth, int screenHeight) const;
    // DWM 合成是否可用（Win7 起一直可用；服务会话里可能是关的）
    virtual void onWindowCreated(HWND hwnd) const;

    virtual void paint(HDC dc, const Scene& scene, BackgroundSource* background) const = 0;
};

struct ModuleInfo
{
    std::string id;
    std::string label;
};

// id 未知时返回 grid 模块（与 runplan 的校验口径一致：非法值按默认处理）
PresentationModule* createPresentationModule(const std::string& id);

// 四个模块的 id 与标签，界面下拉与验收脚本共用这一份
const std::vector<ModuleInfo>& presentationModules();

// ---- 供模块与页面共用的绘制原语（单测也用） ----

void fillRectColor(HDC dc, const RECT& rect, COLORREF color);
void drawTextLeft(HDC dc, int x, int y, const std::wstring& text, COLORREF color, HFONT font);
void drawTextAligned(
    HDC dc, const RECT& area, const std::wstring& text, COLORREF color, HFONT font, UINT flags
);
COLORREF blendColor(COLORREF from, COLORREF to, int percent);
// Pictype1_* / Pictype2_* → 主色（SC 用位图换色，我们画矢量色块，取同一组的代表色）
bool picTypeColor(const std::string& picType, COLORREF& color);
// 圆角实心矩形（进度条「圆角彩色」样式用；radius 会被夹到高度的一半）
void fillRoundedRect(HDC dc, const RECT& rect, int radius, COLORREF color);
// 把位图拉伸铺满 rect（进度条「自定义样式」的底图/进度图）
void drawStretchedBitmap(HDC dc, const RECT& rect, HBITMAP bitmap);

// 背景图上的可读性压暗（GDI 没有 alpha）：从 topRatio 处开始，逐行加深到 base。
// 上半屏保持原图可见，文字区才压暗 —— 一块实心暗带会把图整片盖掉，
// 那和「没有背景」在观感上没有区别。
void paintScrim(HDC dc, int width, int height, int topPercent, COLORREF base);
HFONT makeFont(HDC dc, int pointSize, int weight, const wchar_t* face);

// SC 部署页的默认底：蓝径向渐变（中心 RGB(12,163,245) → 四角 RGB(0,43,83)）。
// 这是 ScDeployBG（另一个 exe）画的，不是模块画的；页面在没配背景图时用它。
// 数值是对真机帧 work/probe_cb5/dep_10.png 按椭圆半径分箱平均量出来的（§11.39）。
void paintDeployGradient(HDC dc, int width, int height);

// 半透明填充：把 color 以 alphaPercent 叠在**已经画好的内容**上。
// 模块4 的底栏与圆点在 SC 真机里是半透明的（实测同一块底色的颜色随背景位置变化，
// 解出来的 alpha≈62.5%），不叠的话在渐变底上就偏色。
void blendRectColor(HDC dc, const RECT& rect, COLORREF color, int alphaPercent);
void blendCircleColor(HDC dc, int centerX, int centerY, int radius, COLORREF color, int alphaPercent);

// UTF-8 -> UTF-16（模块里所有文案都是 UTF-8 字符串）
std::wstring toWideText(const std::string& text);

// "#RRGGBB" -> COLORREF
bool parseHexColor(const std::string& text, COLORREF& color);

} // namespace osp::deploy
