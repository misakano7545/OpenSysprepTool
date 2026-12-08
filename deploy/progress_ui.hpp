#pragma once

// 图形化部署进度页（M10）
//
// 对标 SC 的四种部署模块：四格进度 / TrueTrans（Aero 风格）/ 多彩进度条 / 图片控件。
// 与 ConsoleProgressPage 的关系：同一个 Sink 接口的两种实现，由 osptd 按
// runplan.json 的 presentation 段和当前会话能不能开窗口来选。
//
// 为什么用 GDI 而不是 Direct2D：宪章把自绘与换肤后置，这里只需要「能显示背景图、
// 标题、进度条」，GDI 在 Win7 SP1 与 WinPE 里都在，且不引入任何新依赖。
// 图片解码：BMP 走 LoadImage；JPG/PNG 走动态加载的 gdiplus 扁平 API（不链 gdiplus.lib，
// 取不到就退回纯色背景，绝不因为缺 DLL 而崩）。

#include <cstdint>
#include <memory>
#include <array>
#include <string>
#include <vector>

#include <windows.h>

#include "core/deploy.hpp"
#include "core/presentation.hpp"

namespace osp::deploy {

// 呈现设置的解析结果（来自 runplan.json 的 presentation 段）
struct Presentation
{
    std::string module = "grid";              // grid / trueTrans / colorBar / image
    std::string background = "systemDefault"; // single / multi / systemDefault
    std::string title;
    std::string imagePath; // 单图路径，或多图目录
    int switchSeconds = 10;
    int resolutionX = 0;
    int resolutionY = 0;
    COLORREF fontColor = RGB(240, 240, 240);
    bool hasFontColor = false;
    // 当前模块自己的配色（SC 的 Lab_DM*_FontHotColor / ProBarColor / ProBarHotColor）。
    // 取不到该模块的配置时保持 false，模块用自己那套默认色。
    COLORREF fontHotColor = RGB(255, 200, 96);
    bool hasFontHotColor = false;
    COLORREF barColor = RGB(52, 62, 78);
    bool hasBarColor = false;
    COLORREF barHotColor = RGB(58, 150, 240);
    bool hasBarHotColor = false;
    // 进度条样式（SC 的 Pbtype_*）：straight / fillet / diy
    std::string barStyle;
    std::string barBackgroundImage;
    std::string barFillImage;
    // 三段部署文案（SC 部署模块的 Text1/2/4）与已用时间开关
    std::vector<StageText> stages;
    // 当前模块自己的四段文案（SC 的 Text1~4_DM*：部署前/部署中/注册组件/部署后）。
    // 下标 0..3；空串表示这段没配，stageFor() 回落到上面的三段 stages。
    std::array<std::string, 4> moduleStageTitles;
    std::array<std::string, 4> moduleStageTexts;
    bool hasModuleStages = false;
    // stageFor() 是 const 但要把「模块四段」当 StageText 返回，所以这里放一个可写缓存
    mutable StageText moduleStage_;
    bool showElapsed = true;
    bool showInstallTimer = false; // Cb_DM1_Timer
    bool showSystemTime = false;   // Cb_DM2systime
    // 快捷键启动（Cb_Openhotkey + Gb_Hotkeyinfo 三格）
    struct HotkeySpec
    {
        std::string tip;
        std::string key;
        std::string tool;
    };
    bool enableHotkeys = false;
    std::array<HotkeySpec, 3> hotkeys;

    static Presentation fromPlan(const Plan& plan);
    // 取该阶段的标题/正文；没有配置返回空串，调用方回退到阶段 label
    const StageText* stageFor(const std::string& phaseId) const;
};

// "#RRGGBB" -> COLORREF；解析失败返回 false
bool parseHexColor(const std::string& text, COLORREF& color);

// 图形页是否可用：需要能在当前窗口站上创建窗口。
// WinPE 里可用；纯服务会话或 CI 无桌面时会返回 false，调用方退回控制台页。
bool graphicalPageAvailable();

class GraphProgressPage : public Sink
{
public:
    // 构造即创建窗口。失败时 ok() 为 false，调用方应退回控制台页。
    GraphProgressPage(const Presentation& presentation, int totalTasks);
    ~GraphProgressPage() override;

    // 验收用：把进度钉在某个百分比（真机帧是 46.97% 这种数，靠任务计数凑不出来）。
    void forcePercent(int percent)
    {
        forcePercent_ = percent;
    }

    // 验收用：不依赖 ChangeDisplaySettings，直接把画布钉成真机帧的尺寸。
    // 无桌面会话里 applyResolution() 会失败，那个时候只有这条能出同尺寸的图。
    void forceCanvas(int width, int height);

    GraphProgressPage(const GraphProgressPage&) = delete;
    GraphProgressPage& operator=(const GraphProgressPage&) = delete;

    bool ok() const
    {
        return hwnd_ != nullptr;
    }

    void phaseStart(const Phase& phase, int ordinal, int total) override;
    void taskStart(const Phase& phase, const Task& task, int ordinal, int total) override;
    void taskFinish(const Phase& phase, const Task& task, const TaskOutcome& outcome) override;
    void phaseFinish(const Phase& phase, int okCount, int failedCount) override;

    // 进度页自己的消息泵。执行器在长任务之间会调用它，保证窗口不假死。
    void pump();

    // 背景：模块通过 BackgroundSource 回问页面「有没有图 / 把图铺上去」。
    // 这两个方法对模块是接口的一部分，所以放在 public。
    bool hasBackgroundImage() const;
    void paintBackground(HDC dc);

    // 多图模式下按品牌挑图时命中的品牌键（"unknown" = 没用品牌子目录）。
    // --preview-presentation 会把它打出来，验收脚本据此判断品牌目录真的生效了。
    const std::string& backgroundBrand() const
    {
        return backgroundBrand_;
    }

    // 验收专用：直接触发第 n 个快捷键槽的动作（0..2）。
    // RegisterHotKey 的按键投递没法在无桌面会话里模拟，但「按下之后会发生什么」
    // 必须验到 —— 否则「注册上了」也可能只是拉不起程序。
    void fireHotkey(int index);

    // 预览模式下打给人看的两行（验收脚本据此判断「时间栏/快捷键真的生效了」）。
    // 时间栏：按三个开关拼出来的那一行（SC 的 Lab_Time_Text）。
    std::string timeLineText() const;
    // 快捷键：每个槽的键与程序，以及「注册上了没有」。
    std::string hotkeySummary() const;

    // 把当前画面存成 24 位 BMP。
    // 验收需要它：CI 与锁屏会话里看不见窗口，只能靠「自己画出像素再存盘」证明
    // 页面真的渲染了，而不是「窗口建起来了但一片黑」。
    bool saveToBmp(const std::string& utf8Path, std::string& error);

    int forcePercent_ = -1;

private:
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handleMessage(UINT message, WPARAM wparam, LPARAM lparam);

    bool createWindow();
    bool applyResolution();
    void restoreResolution();
    void loadImages();
    void advanceImageIfNeeded();
    void paint(HDC dc);

    Presentation presentation_;
    // 呈现模块：四个模块各有自己的布局、配色与窗口样式（见 core/presentation.hpp）
    PresentationModule* module_ = nullptr;
    int totalTasks_ = 0;
    int doneTasks_ = 0;
    int failedTasks_ = 0;

    std::string phaseLabel_;
    std::string stageTitle_; // 该阶段的部署文案标题（SC 的 Text1/2/4）
    std::string stageText_;
    int phaseOrdinal_ = 0;
    int phaseTotal_ = 0;
    std::string taskText_;
    std::string statusLine_;
    std::vector<std::string> recent_;

    HWND hwnd_ = nullptr;
    HDC memoryDc_ = nullptr;
    HBITMAP backBuffer_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    int width_ = 0;
    int height_ = 0;

    // 进度条「自定义样式」的两张图（SC 的 Ed_PbtypeDiybg / Ed_PbtypeDiypro）。
    // 用 GDI+ 解码，模块只拿到 BarImageSource 接口 —— core 里不出现 GDI+ 类型。
    class GdiplusBarImage;
    std::unique_ptr<GdiplusBarImage> barBackgroundImage_;
    std::unique_ptr<GdiplusBarImage> barFillImage_;
    void loadBarImages();

    // 背景图：多图模式下 imagePaths_ 里轮换，currentImage_ 是当前索引
    std::vector<std::string> imagePaths_;
    std::string backgroundBrand_ = "unknown";
    std::size_t currentImage_ = 0;
    std::uint64_t lastSwitchTick_ = 0;
    void* gdiplusImage_ = nullptr; // GpImage*

    std::uint64_t startedAtMs_ = 0;

    // 分辨率切换与黑屏急救
    bool resolutionChanged_ = false;
    DEVMODEW savedMode_ = {};
    bool hasSavedMode_ = false;
    bool hotkeyRegistered_ = false;
    // 三个「快捷键启动程序」槽（SC 的 Hotkey1..3）：注册成功才记，析构时逐个注销。
    // id 从 0x0F21 起，避开上面 Ctrl+F11 急救用的 0x0F11。
    struct RegisteredHotkey
    {
        int id = 0;
        std::string tool;
    };
    std::array<RegisteredHotkey, 3> userHotkeys_;
    void registerUserHotkeys();
    void unregisterUserHotkeys();
    void launchHotkeyTool(const std::string& tool);
};

} // namespace osp::deploy
