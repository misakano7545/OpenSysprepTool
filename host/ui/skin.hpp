#pragma once

// 自绘皮肤层（宪章 §8 M7 的延伸）
//
// 为什么不直接用系统主题控件：SC 的界面观感来自第三方商用皮肤库 MLSSKIN 3.5
// （Delphi 侧 TMlSkin* 一族 + Graphics32 渲染）。那套素材既不能搬（商用授权，
// 且属演绎作品），也不能靠系统主题复现 —— 系统主题给的是 Explorer 风格，
// 与 SC 的圆角渐变外壳是两种东西。
//
// 这里做的是「等价观感」：几何全部沿用 DFM 逐控件的原坐标（docs/sc_layout/*.json），
// 外观用一套自写的调色板 + 绘制原语重新画出来，一个像素的 SC 素材都不使用。
//
// 分工：
//   - 纯装饰/只读：分组框、标签、分隔线 —— 自绘，不再走系统控件画法
//   - 有状态的按钮类：按钮、复选框、单选 —— BS_OWNERDRAW，父窗口在 WM_DRAWITEM 里画，
//     点击/勾选语义仍是系统的（BM_CLICK / BM_GETCHECK 照常可用，冒烟测试不受影响）
//   - 真输入类：编辑框、下拉框、列表 —— 保留原生控件（输入法、剪贴板、无障碍都要它），
//     只改配色与边框
//   - 进度条：原生 PBM_*，只改颜色

#include <windows.h>

#include <string>

namespace osp::ui::skin {

// ---------------------------------------------------------------- 调色板

// 取值来源：参考图（Easy Sysprep v4.3）逐像素取样，不是凭感觉调的。
// 顶栏渐变 (152,180,208) → (185,209,234)；顶栏按钮字形 (83,86,102)；
// 关闭钮底 (186,74,51)；分组框边线 (213,223,229)；底栏按钮边框 (112,112,112)。
struct Palette
{
    COLORREF pageBg;      // 页面/侧栏/底栏底色（白）
    COLORREF groupBorder; // 分组框边线（SC 实测不用，留着给别的容器）
    COLORREF groupTitle;  // 分组框标题（实测 (89,89,89) 灰）
    COLORREF groupRule;   // 分组框标题右侧那条细线的起色
    COLORREF text;        // 正文
    COLORREF textDim;     // 次要说明
    COLORREF textOnAccent;
    COLORREF accent; // 主色
    COLORREF accentDown;
    COLORREF controlBg;     // 输入框底
    COLORREF controlBorder; // 输入框/按钮 1px 边线（参考图是深灰）
    COLORREF controlLine;   // 控件内部分隔线
    COLORREF separator;     // 分隔线
    COLORREF captionTop;    // 顶栏渐变起色
    COLORREF captionBottom; // 顶栏渐变止色
    COLORREF captionGlow;   // 顶栏底部亮边
    COLORREF captionText;   // 顶栏标题
    COLORREF captionGlyph;  // 顶栏按钮字形
    COLORREF captionClose;  // 关闭钮底
    COLORREF navHover;      // 导航项悬停底
    COLORREF navActiveBg;   // 导航项选中底
    COLORREF navGlyph;      // 导航项图标
    COLORREF topBand;       // 顶栏底色
    COLORREF success;
    COLORREF danger;
};

const Palette& palette();

// ---------------------------------------------------------------- 外壳背景
//
// 整窗背景分三段，全部来自 nav0_win.png 逐像素测量：
//   0..100    顶栏平涂蓝 (26,142,255)
//   101..129  由 (202,228,254) 渐白到纯白的过渡带
//   130 起    纯白
// 页签内容区从 107 起，也就是说过渡带压在内容区上沿 23 行 —— 所以内容区容器
// 与分组框都不能直接刷白，得按行取这里的颜色，否则那条淡蓝过渡会被打成白块。
constexpr int kBandHeight = 101;
constexpr int kFadeBottom = 130;

// 窗口内坐标 y 处的背景色（含过渡带）
COLORREF pageBackgroundAt(int windowY);

// 整窗外壳底色：白底 + 顶栏蓝带 + 过渡带 + 页脚分隔线 + 右上品牌区 + 页脚蓝圆徽。
// 逐条照 SC 实测；duilib 外壳控件（ScShell）调它，ui_frame 不再自己画。
void paintShellBackground(HDC dc, const RECT& client);

// 用上面的背景刷一块客户区：box 是控件自己的客户区，windowY 是它左上角在窗口里的 y
void fillPageBackground(HDC dc, const RECT& box, int windowY);

// 控件左上角在**整窗客户区**里的 y。分组框要知道自己压在过渡带的哪一行，
// 才能把标题右侧那条细线淡出到正确的背景色上。
int windowYOf(HWND control);

// ---------------------------------------------------------------- 字体

// 首次调用时按 DPI 建好并缓存；进程内复用，不做引用计数（都用 GDI 默认对象池）
HFONT uiFont();   // 9pt 正文
HFONT boldFont(); // 9pt 粗体（分组标题、选中项）
HFONT navFont();  // 10pt（导航按钮）
// 20pt：SC 的「立即体检，检测系统封装环境」用的就是这一档（实测字形高 26px）
HFONT headingFont();
void releaseFonts();

// ---------------------------------------------------------------- 绘制原语

// 圆角矩形：填充 + 1px 描边。radius <= 0 时退化成直角。
void fillRoundRect(HDC dc, const RECT& box, int radius, COLORREF fill, COLORREF border);

// 竖直渐变填充（topColor → bottomColor），圆角。
void fillRoundGradient(
    HDC dc, const RECT& box, int radius, COLORREF topColor, COLORREF bottomColor, COLORREF border
);

// 单行文字，超宽用省略号。align: 0 左 / 1 右 / 2 居中。
// vertCenter=false 时按顶对齐画（SC 的标签都是顶对齐，见 paintLabel）。
void drawText(
    HDC dc,
    const RECT& box,
    const std::wstring& text,
    HFONT font,
    COLORREF color,
    int align,
    bool vertCenter = true,
    bool ellipsis = true
);

// 横线 / 竖线
void drawLine(HDC dc, int x1, int y1, int x2, int y2, COLORREF color);

// ---------------------------------------------------------------- 控件画法

// 只读标签（DFM 的 Lab_*）。align 同上。
void paintLabel(
    HDC dc,
    const RECT& box,
    const std::wstring& text,
    int align,
    COLORREF color,
    HFONT font = nullptr,
    int topInset = 2
);

// 分组框：SC 实测不是闭合边框，而是「左上角标题 + 标题右侧一条渐隐的细线」。
// background 是这条细线所在行的背景色，细线由它线性淡出到看不见。
void paintGroupBox(HDC dc, const RECT& box, const std::wstring& caption, COLORREF background);

// 命令按钮。primary = 主色按钮（开始部署 / 开始封装 / 高级设置），
// primaryRadius > 0 时主色按钮用该圆角（SC 的「高级设置」是 4px 小圆角矩形），否则为胶囊。
void paintButton(
    HDC dc,
    const RECT& box,
    const std::wstring& text,
    bool pressed,
    bool focused,
    bool primary,
    int primaryRadius = 0
);

// 复选框 / 单选框，方框与文字都在这里画
void paintCheck(HDC dc, const RECT& box, const std::wstring& text, bool checked, bool enabled = true);
void paintRadio(HDC dc, const RECT& box, const std::wstring& text, bool checked, bool enabled = true);

// 进度条（0..100）
void paintProgress(HDC dc, const RECT& box, int percent);

// 导航项：图标在左、文字在右（参考图左侧功能列的行样式）
void paintNavItem(HDC dc, const RECT& box, const std::wstring& text, int glyph, bool active, bool hot);

// 顶栏右侧品牌区：图形标 + 主标题（12pt 粗）+ 副标题（7pt）。SC 实测占 x 622..786, y 51..88。
void paintBrand(HDC dc, const RECT& area, const std::wstring& title, const std::wstring& subtitle);

// 页脚左侧的蓝色圆形徽标（SC 实测 14x14 @ (16,517)：蓝圆 (55,145,234) + 白勾）
void paintFooterBadge(HDC dc, const RECT& box);

// 编辑框/下拉框的浅色边框与底色取自 SC 实测：边 (171,189,198)、底 (247,248,249)。
constexpr COLORREF kEditFrameColor = RGB(0xAB, 0xBD, 0xC6);
constexpr COLORREF kEditBackColor = RGB(0xF7, 0xF8, 0xF9);
void attachEditLook(HWND edit);

// 自绘顶栏：渐变 + 左侧图标 + 标题 + 右侧三枚窗口按钮。
// box 是整窗坐标下的顶栏矩形（宽 = 整窗宽，高 = 非客户区顶条高）。
void paintCaption(HDC dc, const RECT& box, const std::wstring& title);

// 顶栏按钮命中：pt 用顶栏自身坐标（即整窗坐标去掉顶栏偏移）。
// 返回 0 = 最小化、1 = 最大化/还原、2 = 关闭、-1 = 不在按钮上。
int captionButtonIndex(const RECT& box, POINT pt);

// 顶栏按钮矩形（整窗坐标）。index 同 captionButtonIndex。
RECT captionButtonRect(const RECT& box, int index);

// ---------------------------------------------------------------- 悬停跟踪

// 给一个控件挂上「鼠标在图内」跟踪，状态供 paintXxx 用。
// 只处理 WM_MOUSEMOVE / WM_MOUSELEAVE，其余消息原样退回，
// 所以 BS_OWNERDRAW 按钮该发的 WM_DRAWITEM 照样会发。
void attachHover(HWND control);
bool isHot(HWND control);

// ---------------------------------------------------------------- 整控件自绘

// 把任意一个标准控件换成「自己画自己」：子类化后接管 WM_PAINT / WM_ERASEBKGND /
// WM_PRINTCLIENT，其余消息原样退回。
//
// 为什么不用 BS_OWNERDRAW：BS_ 系列样式共用低 4 位（BS_TYPEMASK = 0x0F），
// BS_AUTOCHECKBOX | BS_OWNERDRAW 在语法上就是互斥的，写下去只会得到一个
// 既不自动切换也不自绘的怪控件。而复选框必须保住自动切换语义
// （BM_CLICK / BM_GETCHECK 是冒烟测试和键盘交互都依赖的），
// 所以选择子类化：状态仍由系统维护，画面由我们出。
//
// caption 仍留在控件里（无障碍与 WM_GETTEXT 用得上），绘制时由我们取出来画。
enum class PaintRole
{
    Label,         // 只读文本；param = 对齐（0 左 / 1 右 / 2 居中）
    GroupBox,      // 圆角边框 + 标题压在左上
    Button,        // 普通命令按钮
    PrimaryButton, // 主色按钮（开始部署 / 开始封装）
    Check,         // 复选框（勾选状态由系统维护）
    Radio,         // 单选框
    Separator,     // 1px 竖线
    NavButton,     // 外壳导航按钮；param = 占位图形编号
    Status,        // 底栏状态文本：次要色，避免被读成第五个按钮
};

void attachPaint(HWND control, PaintRole role, int param = 0);

// 换字号 / 上边距（必须在 attachPaint 之后调）。SC 的「立即体检…」是 20pt 大字
// 且文字自框顶 +5 起；普通标签是 9pt、+2。
void setLabelStyle(HWND control, HFONT font, int topInset);

// 导航按钮的「当前选中」由调用方维护：SC 用 5 个独立按钮而不是页签控件，
// 选中态没有地方存，只能显式告诉绘制层。
void setNavActive(HWND control, bool active);

} // namespace osp::ui::skin
