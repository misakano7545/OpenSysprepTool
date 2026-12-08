#include "progress_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <shellapi.h>
#include "core/oem.hpp"
#include "core/presentation.hpp"
#include "core/win7.hpp"

namespace osp::deploy {
namespace {

constexpr const wchar_t* kWindowClass = L"OSPTDeployProgress";
constexpr int kHotkeyId = 0x0F11;         // Ctrl+F11 黑屏急救
constexpr int kUserHotkeyIdBase = 0x0F21; // 用户三格快捷键（Cb_Openhotkey）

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
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

std::string toUtf8(const std::wstring& text)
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
    std::string utf8(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr
    );
    return utf8;
}

std::string describeMode()
{
    // 供状态行显示当前显示模式（黑屏急救后能确认真的恢复了）
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) == 0)
    {
        return std::string();
    }
    char buffer[64] = {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%lux%lu %luHz",
        static_cast<unsigned long>(mode.dmPelsWidth),
        static_cast<unsigned long>(mode.dmPelsHeight),
        static_cast<unsigned long>(mode.dmDisplayFrequency)
    );
    return std::string(buffer);
}

std::uint64_t nowMs()
{
    return GetTickCount64();
}

std::string formatDuration(std::uint64_t milliseconds)
{
    const std::uint64_t totalSeconds = milliseconds / 1000;
    char buffer[32] = {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%02llu:%02llu",
        static_cast<unsigned long long>(totalSeconds / 60),
        static_cast<unsigned long long>(totalSeconds % 60)
    );
    return std::string(buffer);
}

// 系统当前时间 "hh:mm:ss"（SC 的 Cb_DM2systime 那一格）。
// 用 GetLocalTime 而不是 time()：部署页跑在别人机器上，要的是本地墙钟。
std::string formatClock()
{
    SYSTEMTIME now = {};
    ::GetLocalTime(&now);
    // SC 实测那一行是「系统时间:2026/12/8 18:54:12」—— 带日期，而且月日不补零。
    // 只印时分秒的话，屏幕上的信息比 SC 少一截，右对齐后整行还会明显变短。
    char buffer[32] = {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%u/%u/%u %02u:%02u:%02u",
        now.wYear,
        now.wMonth,
        now.wDay,
        now.wHour,
        now.wMinute,
        now.wSecond
    );
    return std::string(buffer);
}

// ---------------------------------------------------------------- gdiplus 扁平 API
//
// 只声明用到的那几个。不链 gdiplus.lib：WinPE 里 gdiplus.dll 不一定在，
// 动态取不到就退回纯色背景 + LoadImage 的 BMP 路径。
struct GdiplusStartupInput
{
    UINT32 GdiplusVersion;
    void* DebugEventCallback;
    BOOL SuppressBackgroundThread;
    BOOL SuppressExternalCodecs;
};

using GdiplusStartupFn = int(WINAPI*)(ULONG_PTR*, const GdiplusStartupInput*, void*);
using GdiplusShutdownFn = void(WINAPI*)(ULONG_PTR);
using GdipCreateBitmapFromFileFn = int(WINAPI*)(const wchar_t*, void**);
using GdipGetImageWidthFn = int(WINAPI*)(void*, UINT*);
using GdipGetImageHeightFn = int(WINAPI*)(void*, UINT*);
using GdipCreateFromHDCFn = int(WINAPI*)(HDC, void**);
using GdipDrawImageRectIFn = int(WINAPI*)(void*, void*, int, int, int, int);
using GdipDeleteGraphicsFn = int(WINAPI*)(void*);
using GdipDisposeImageFn = int(WINAPI*)(void*);

struct GdiplusApi
{
    bool available = false;
    ULONG_PTR token = 0;
    GdiplusStartupFn startup = nullptr;
    GdiplusShutdownFn shutdown = nullptr;
    GdipCreateBitmapFromFileFn createBitmapFromFile = nullptr;
    GdipGetImageWidthFn getWidth = nullptr;
    GdipGetImageHeightFn getHeight = nullptr;
    GdipCreateFromHDCFn createFromHdc = nullptr;
    GdipDrawImageRectIFn drawImageRect = nullptr;
    GdipDeleteGraphicsFn deleteGraphics = nullptr;
    GdipDisposeImageFn disposeImage = nullptr;
};

GdiplusApi& gdiplus()
{
    static GdiplusApi api;
    static bool tried = false;
    if (tried)
    {
        return api;
    }
    tried = true;

    HMODULE module = LoadLibraryW(L"gdiplus.dll");
    if (module == nullptr)
    {
        return api;
    }

    api.startup =
        reinterpret_cast<GdiplusStartupFn>(reinterpret_cast<void*>(GetProcAddress(module, "GdiplusStartup")));
    api.shutdown =
        reinterpret_cast<GdiplusShutdownFn>(reinterpret_cast<void*>(GetProcAddress(module, "GdiplusShutdown"))
        );
    api.createBitmapFromFile = reinterpret_cast<GdipCreateBitmapFromFileFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipCreateBitmapFromFile"))
    );
    api.getWidth = reinterpret_cast<GdipGetImageWidthFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipGetImageWidth"))
    );
    api.getHeight = reinterpret_cast<GdipGetImageHeightFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipGetImageHeight"))
    );
    api.createFromHdc = reinterpret_cast<GdipCreateFromHDCFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipCreateFromHDC"))
    );
    api.drawImageRect = reinterpret_cast<GdipDrawImageRectIFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipDrawImageRectI"))
    );
    api.deleteGraphics = reinterpret_cast<GdipDeleteGraphicsFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipDeleteGraphics"))
    );
    api.disposeImage = reinterpret_cast<GdipDisposeImageFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "GdipDisposeImage"))
    );

    if (api.startup == nullptr || api.shutdown == nullptr || api.createBitmapFromFile == nullptr ||
        api.getWidth == nullptr || api.getHeight == nullptr || api.createFromHdc == nullptr ||
        api.drawImageRect == nullptr || api.deleteGraphics == nullptr || api.disposeImage == nullptr)
    {
        return api;
    }

    GdiplusStartupInput input = {};
    input.GdiplusVersion = 1;
    if (api.startup(&api.token, &input, nullptr) != 0)
    {
        return api;
    }
    api.available = true;
    return api;
}

std::vector<std::string> listImages(const std::string& directory)
{
    namespace fs = std::filesystem;
    std::vector<std::string> result;

    std::error_code ec;
    const std::u8string u8dir(reinterpret_cast<const char8_t*>(directory.data()), directory.size());
    const fs::path dir(u8dir);
    if (!fs::is_directory(dir, ec))
    {
        return result;
    }

    for (const auto& entry : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
    {
        if (ec || !entry.is_regular_file(ec))
        {
            continue;
        }
        std::string extension = entry.path().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        if (extension == ".bmp" || extension == ".jpg" || extension == ".jpeg" || extension == ".png")
        {
            const std::u8string u8 = entry.path().u8string();
            result.emplace_back(reinterpret_cast<const char*>(u8.data()), u8.size());
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace

// 进度条自定义样式的两张图：GDI+ 解码 + 按 rect 拉伸绘制。
// 为什么不在 core 里直接收 HBITMAP：PNG/JPG 得靠 GDI+，而 core 不链 gdiplus，
// 所以这里用接口把「怎么解码」留在页面侧，模块只问「帮我画到这个矩形」。
class GraphProgressPage::GdiplusBarImage final : public BarImageSource
{
public:
    explicit GdiplusBarImage(const std::string& utf8Path)
    {
        const GdiplusApi& api = gdiplus();
        if (!api.available)
        {
            return;
        }
        const std::wstring wide = toWide(utf8Path);
        void* image = nullptr;
        if (api.createBitmapFromFile(wide.c_str(), &image) == 0)
        {
            image_ = image;
        }
    }

    ~GdiplusBarImage() override
    {
        const GdiplusApi& api = gdiplus();
        if (image_ != nullptr && api.available && api.disposeImage != nullptr)
        {
            api.disposeImage(image_);
        }
    }

    GdiplusBarImage(const GdiplusBarImage&) = delete;
    GdiplusBarImage& operator=(const GdiplusBarImage&) = delete;

    bool valid() const
    {
        return image_ != nullptr;
    }

    bool paint(HDC dc, const RECT& rect) override
    {
        const GdiplusApi& api = gdiplus();
        if (image_ == nullptr || !api.available)
        {
            return false;
        }
        void* graphics = nullptr;
        if (api.createFromHdc(dc, &graphics) != 0 || graphics == nullptr)
        {
            return false;
        }
        api.drawImageRect(
            graphics, image_, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top
        );
        api.deleteGraphics(graphics);
        return true;
    }

private:
    void* image_ = nullptr;
};

void GraphProgressPage::loadBarImages()
{
    if (presentation_.barStyle != "diy")
    {
        return;
    }
    if (!presentation_.barBackgroundImage.empty())
    {
        auto image = std::make_unique<GdiplusBarImage>(presentation_.barBackgroundImage);
        if (image->valid())
        {
            barBackgroundImage_ = std::move(image);
        }
    }
    if (!presentation_.barFillImage.empty())
    {
        auto image = std::make_unique<GdiplusBarImage>(presentation_.barFillImage);
        if (image->valid())
        {
            barFillImage_ = std::move(image);
        }
    }
}

// ---------------------------------------------------------------- Presentation

Presentation Presentation::fromPlan(const Plan& plan)
{
    Presentation presentation;
    if (!plan.presentationModule.empty())
    {
        presentation.module = plan.presentationModule;
    }
    if (!plan.presentationBackground.empty())
    {
        presentation.background = plan.presentationBackground;
    }
    presentation.title = plan.presentationTitle;
    presentation.imagePath = plan.presentationImage;
    presentation.switchSeconds = plan.presentationSwitchSeconds > 0 ? plan.presentationSwitchSeconds : 10;
    presentation.resolutionX = plan.presentationResolutionX;
    presentation.resolutionY = plan.presentationResolutionY;
    presentation.hasFontColor = parseHexColor(plan.presentationFontColor, presentation.fontColor);
    // 四套模块各自的配色：先按当前 module 找自己那条，找不到就用全局字段/模块默认。
    for (const Plan::ModuleStyle& style : plan.presentationModuleStyles)
    {
        if (style.id != presentation.module)
        {
            continue;
        }
        if (!style.fontColor.empty())
        {
            presentation.hasFontColor = parseHexColor(style.fontColor, presentation.fontColor);
        }
        presentation.hasFontHotColor = parseHexColor(style.fontHotColor, presentation.fontHotColor);
        presentation.hasBarColor = parseHexColor(style.barColor, presentation.barColor);
        presentation.hasBarHotColor = parseHexColor(style.barHotColor, presentation.barHotColor);
        // Pictype：SC 是换位图，我们换成同一组的主色。用户显式填了 barHotColor 时以填的为准。
        COLORREF paletteColor = 0;
        if (!presentation.hasBarHotColor && picTypeColor(style.picType, paletteColor))
        {
            presentation.barHotColor = paletteColor;
            presentation.hasBarHotColor = true;
        }
        presentation.moduleStageTitles = style.stageTitles;
        presentation.moduleStageTexts = style.stageTexts;
        presentation.hasModuleStages = true;
        break;
    }
    presentation.barStyle =
        plan.presentationProgressBarStyle.empty() ? "straight" : plan.presentationProgressBarStyle;
    presentation.barBackgroundImage = plan.presentationProgressBarBgImage;
    presentation.barFillImage = plan.presentationProgressBarFillImage;
    presentation.stages = plan.presentationStages;
    presentation.showElapsed = plan.presentationShowElapsed;
    presentation.showInstallTimer = plan.presentationShowInstallTimer;
    presentation.showSystemTime = plan.presentationShowSystemTime;
    presentation.enableHotkeys = plan.presentationEnableHotkeys;
    for (std::size_t i = 0; i < presentation.hotkeys.size(); ++i)
    {
        presentation.hotkeys[i].tip = plan.presentationHotkeys[i].tip;
        presentation.hotkeys[i].key = plan.presentationHotkeys[i].key;
        presentation.hotkeys[i].tool = plan.presentationHotkeys[i].tool;
    }
    return presentation;
}

const StageText* Presentation::stageFor(const std::string& phaseId) const
{
    // 模块自己的四段文案优先（SC 的 Text1~4_DM*）：
    //   0 部署前 = preinstall，1 部署中 = install，2 注册组件 = postinstall，
    //   3 部署后 = logon / desktop。
    // 这一段和下面三段老字段并存，是因为「四段」是 SC 模块页里填的，
    // 「三段」是部署设置页里填的全局兜底 —— 两边都填了就以模块页为准。
    if (hasModuleStages)
    {
        int index = 3;
        if (phaseId == "preinstall")
        {
            index = 0;
        }
        else if (phaseId == "install")
        {
            index = 1;
        }
        else if (phaseId == "postinstall")
        {
            index = 2;
        }
        const std::string& stageTitle = moduleStageTitles[static_cast<std::size_t>(index)];
        const std::string& stageText = moduleStageTexts[static_cast<std::size_t>(index)];
        if (!stageTitle.empty() || !stageText.empty())
        {
            moduleStage_.id = phaseId;
            moduleStage_.title = stageTitle;
            moduleStage_.text = stageText;
            return &moduleStage_;
        }
    }
    // 与 core/deploy 的 stageTextFor 同一套映射：desktop / logon 都算「部署后」
    const char* wanted = "after";
    if (phaseId == "preinstall")
    {
        wanted = "before";
    }
    else if (phaseId == "install")
    {
        wanted = "during";
    }
    for (const StageText& stage : stages)
    {
        if (stage.id == wanted)
        {
            return &stage;
        }
    }
    return nullptr;
}

bool graphicalPageAvailable()
{
    // 服务会话或没有输入桌面时不要试图开窗口
    HWINSTA station = GetProcessWindowStation();
    HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
    if (station == nullptr || desktop == nullptr)
    {
        return false;
    }
    USEROBJECTFLAGS flags = {};
    DWORD needed = 0;
    if (GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof(flags), &needed) == 0)
    {
        return false;
    }
    if ((flags.dwFlags & WSF_VISIBLE) == 0)
    {
        return false;
    }
    return GetSystemMetrics(SM_CXSCREEN) > 0 && GetSystemMetrics(SM_CYSCREEN) > 0;
}

// ---------------------------------------------------------------- 窗口

GraphProgressPage::GraphProgressPage(const Presentation& presentation, int totalTasks)
    : presentation_(presentation), totalTasks_(totalTasks)
{
    // 模块在窗口之前选定：窗体的扩展样式与 DWM 玻璃都由模块决定
    module_ = createPresentationModule(presentation_.module);
    startedAtMs_ = nowMs();
    lastSwitchTick_ = startedAtMs_;

    if (!createWindow())
    {
        return;
    }
    applyResolution();
    loadImages();
    loadBarImages();
}

GraphProgressPage::~GraphProgressPage()
{
    if (hotkeyRegistered_)
    {
        UnregisterHotKey(hwnd_, kHotkeyId);
    }
    unregisterUserHotkeys();
    restoreResolution();

    const GdiplusApi& api = gdiplus();
    if (gdiplusImage_ != nullptr && api.available && api.disposeImage != nullptr)
    {
        api.disposeImage(gdiplusImage_);
        gdiplusImage_ = nullptr;
    }

    if (memoryDc_ != nullptr)
    {
        if (oldBitmap_ != nullptr)
        {
            SelectObject(memoryDc_, oldBitmap_);
        }
        DeleteDC(memoryDc_);
        memoryDc_ = nullptr;
    }
    if (backBuffer_ != nullptr)
    {
        DeleteObject(backBuffer_);
        backBuffer_ = nullptr;
    }
    if (hwnd_ != nullptr)
    {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool GraphProgressPage::createWindow()
{
    HINSTANCE instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = &GraphProgressPage::windowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kWindowClass;
    windowClass.hbrBackground = nullptr;
    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }

    const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = GetSystemMetrics(SM_CYSCREEN);

    // 模块可以要求「有边框的小窗」而不是全屏页（SC 的 TrueTrans 就是窗口，
    // 真机日志 [Deploy.Modular] ...\TrueTrans.exe），尺寸与位置由模块给。
    const RECT frame = module_ != nullptr ? module_->windowRect(screenWidth, screenHeight)
                                          : RECT{0, 0, screenWidth, screenHeight};
    const int width = std::max(1, static_cast<int>(frame.right - frame.left));
    const int height = std::max(1, static_cast<int>(frame.bottom - frame.top));

    hwnd_ = CreateWindowExW(
        module_ != nullptr ? module_->windowExStyle() : WS_EX_TOPMOST,
        kWindowClass,
        L"OpenSysprepTool 部署",
        WS_POPUP,
        frame.left,
        frame.top,
        width,
        height,
        nullptr,
        nullptr,
        instance,
        this
    );
    if (hwnd_ == nullptr)
    {
        return false;
    }

    width_ = width;
    height_ = height;

    // Aero 模块在这里把客户区扩成玻璃；其余模块是空实现
    if (module_ != nullptr)
    {
        module_->onWindowCreated(hwnd_);
    }

    HDC screenDc = GetDC(hwnd_);
    memoryDc_ = CreateCompatibleDC(screenDc);
    backBuffer_ = CreateCompatibleBitmap(screenDc, width_, height_);
    ReleaseDC(hwnd_, screenDc);
    if (memoryDc_ == nullptr || backBuffer_ == nullptr)
    {
        return false;
    }
    oldBitmap_ = SelectObject(memoryDc_, backBuffer_);

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    // Ctrl+F11 黑屏急救：分辨率改坏了能一键恢复
    hotkeyRegistered_ = RegisterHotKey(hwnd_, kHotkeyId, MOD_CONTROL, VK_F11) != 0;
    registerUserHotkeys();
    return true;
}

void GraphProgressPage::forceCanvas(int width, int height)
{
    if (width <= 0 || height <= 0 || hwnd_ == nullptr)
    {
        return;
    }
    width_ = width;
    height_ = height;
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, width, height, SWP_SHOWWINDOW);

    // 后备缓冲按新尺寸重建（与 createWindow 里那段同一套动作）
    if (oldBitmap_ != nullptr && memoryDc_ != nullptr)
    {
        SelectObject(memoryDc_, oldBitmap_);
        oldBitmap_ = nullptr;
    }
    if (backBuffer_ != nullptr)
    {
        DeleteObject(backBuffer_);
        backBuffer_ = nullptr;
    }
    HDC screenDc = GetDC(hwnd_);
    if (screenDc != nullptr)
    {
        if (memoryDc_ == nullptr)
        {
            memoryDc_ = CreateCompatibleDC(screenDc);
        }
        backBuffer_ = CreateCompatibleBitmap(screenDc, width_, height_);
        ReleaseDC(hwnd_, screenDc);
        if (backBuffer_ != nullptr && memoryDc_ != nullptr)
        {
            oldBitmap_ = SelectObject(memoryDc_, backBuffer_);
        }
    }
}

bool GraphProgressPage::applyResolution()
{
    if (presentation_.resolutionX <= 0 || presentation_.resolutionY <= 0)
    {
        return false;
    }

    DEVMODEW current = {};
    current.dmSize = sizeof(current);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &current) != 0)
    {
        savedMode_ = current;
        hasSavedMode_ = true;
        if (static_cast<int>(current.dmPelsWidth) == presentation_.resolutionX &&
            static_cast<int>(current.dmPelsHeight) == presentation_.resolutionY)
        {
            return false; // 已经是目标分辨率，不用改
        }
    }

    DEVMODEW target = current;
    target.dmSize = sizeof(target);
    target.dmPelsWidth = static_cast<DWORD>(presentation_.resolutionX);
    target.dmPelsHeight = static_cast<DWORD>(presentation_.resolutionY);
    target.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;

    if (ChangeDisplaySettingsW(&target, CDS_FULLSCREEN) != DISP_CHANGE_SUCCESSFUL)
    {
        return false;
    }
    resolutionChanged_ = true;

    width_ = presentation_.resolutionX;
    height_ = presentation_.resolutionY;
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, width_, height_, SWP_SHOWWINDOW);
    return true;
}

void GraphProgressPage::restoreResolution()
{
    if (!resolutionChanged_ || !hasSavedMode_)
    {
        return;
    }
    DEVMODEW restore = savedMode_;
    restore.dmSize = sizeof(restore);
    ChangeDisplaySettingsW(&restore, 0);
    resolutionChanged_ = false;
}

void GraphProgressPage::loadImages()
{
    if (presentation_.background == "systemDefault" || presentation_.imagePath.empty())
    {
        return;
    }

    if (presentation_.background == "multi")
    {
        // SC 的 Lab_oemDeploy「遇品牌电脑则改变相应品牌部署图片」：
        // 目录里再按品牌分子目录时，先挑本机品牌的那些图。
        // 品牌判不出来或没有该目录，就退回目录本身（不多一层就少一层）。
        backgroundBrand_ = osp::oem::classifyBrand(osp::oem::readBios());
        if (backgroundBrand_ != "unknown")
        {
            const std::string branded = presentation_.imagePath + "\\" + backgroundBrand_;
            imagePaths_ = listImages(branded);
        }
        if (imagePaths_.empty())
        {
            imagePaths_ = listImages(presentation_.imagePath);
        }
    }
    else
    {
        imagePaths_.push_back(presentation_.imagePath);
    }
    if (imagePaths_.empty())
    {
        return;
    }

    const GdiplusApi& api = gdiplus();
    if (!api.available)
    {
        return; // 退回纯色背景；BMP 也能在 drawBackground 里用 LoadImage 兜底
    }
    const std::wstring wide = toWide(imagePaths_.front());
    void* image = nullptr;
    if (api.createBitmapFromFile(wide.c_str(), &image) == 0)
    {
        gdiplusImage_ = image;
    }
}

void GraphProgressPage::advanceImageIfNeeded()
{
    if (imagePaths_.size() <= 1 || presentation_.switchSeconds <= 0)
    {
        return;
    }
    const std::uint64_t interval = static_cast<std::uint64_t>(presentation_.switchSeconds) * 1000ull;
    if (nowMs() - lastSwitchTick_ < interval)
    {
        return;
    }
    lastSwitchTick_ = nowMs();
    currentImage_ = (currentImage_ + 1) % imagePaths_.size();

    const GdiplusApi& api = gdiplus();
    if (gdiplusImage_ != nullptr && api.available && api.disposeImage != nullptr)
    {
        api.disposeImage(gdiplusImage_);
        gdiplusImage_ = nullptr;
    }
    if (api.available)
    {
        const std::wstring wide = toWide(imagePaths_[currentImage_]);
        void* image = nullptr;
        if (api.createBitmapFromFile(wide.c_str(), &image) == 0)
        {
            gdiplusImage_ = image;
        }
    }
}

LRESULT CALLBACK GraphProgressPage::windowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE)
    {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }

    auto* self = reinterpret_cast<GraphProgressPage*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr)
    {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    return self->handleMessage(message, wparam, lparam);
}

LRESULT GraphProgressPage::handleMessage(UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message)
    {
    case WM_PAINT: {
        PAINTSTRUCT paintStruct = {};
        HDC dc = BeginPaint(hwnd_, &paintStruct);
        if (memoryDc_ != nullptr)
        {
            paint(memoryDc_);
            BitBlt(dc, 0, 0, width_, height_, memoryDc_, 0, 0, SRCCOPY);
        }
        EndPaint(hwnd_, &paintStruct);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1; // 全部在 WM_PAINT 里双缓冲绘制，不擦背景避免闪烁
    case WM_HOTKEY:
        for (const RegisteredHotkey& hotkey : userHotkeys_)
        {
            if (hotkey.id != 0 && static_cast<int>(wparam) == hotkey.id)
            {
                launchHotkeyTool(hotkey.tool);
                return 0;
            }
        }
        if (wparam == kHotkeyId)
        {
            // 黑屏急救：回到驱动默认显示模式
            ChangeDisplaySettingsW(nullptr, 0);
            resolutionChanged_ = false;
            statusLine_ =
                "已恢复默认显示模式（Ctrl+F11 急救）" + (describeMode().empty() ? "" : "：" + describeMode());
            InvalidateRect(hwnd_, nullptr, FALSE);
            UpdateWindow(hwnd_);
            return 0;
        }
        break;
    case WM_CLOSE:
        // 部署过程中不允许关窗，只有执行结束才会销毁
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void GraphProgressPage::pump()
{
    if (hwnd_ == nullptr)
    {
        return;
    }
    MSG message = {};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    advanceImageIfNeeded();

    const std::uint64_t elapsed = nowMs() - startedAtMs_;
    if (elapsed % 1000 < 60)
    {
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    }
}

bool GraphProgressPage::saveToBmp(const std::string& utf8Path, std::string& error)
{
    error.clear();
    if (memoryDc_ == nullptr || width_ <= 0 || height_ <= 0)
    {
        error = "还没有可保存的画面";
        return false;
    }

    paint(memoryDc_); // 先确保后备缓冲是最新的

    const int rowBytes = ((width_ * 3 + 3) / 4) * 4;
    const int imageBytes = rowBytes * height_;
    const int headerBytes = 14 + 40;
    const int fileBytes = headerBytes + imageBytes;

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(imageBytes), 0);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width_;
    info.bmiHeader.biHeight = height_; // 正值 = 自下而上，BMP 就是这个顺序
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    info.bmiHeader.biCompression = BI_RGB;
    if (GetDIBits(
            memoryDc_, backBuffer_, 0, static_cast<UINT>(height_), pixels.data(), &info, DIB_RGB_COLORS
        ) == 0)
    {
        error = "GetDIBits 失败，GetLastError=" + std::to_string(GetLastError());
        return false;
    }

    std::vector<std::uint8_t> header(static_cast<std::size_t>(headerBytes), 0);
    const auto put16 = [&header](std::size_t offset, std::uint16_t value) {
        header[offset] = static_cast<std::uint8_t>(value & 0xFF);
        header[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    };
    const auto put32 = [&header](std::size_t offset, std::uint32_t value) {
        for (int i = 0; i < 4; ++i)
        {
            header[offset + static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>((value >> (8 * i)) & 0xFF);
        }
    };

    header[0] = 'B';
    header[1] = 'M';
    put32(2, static_cast<std::uint32_t>(fileBytes));
    put32(10, static_cast<std::uint32_t>(headerBytes));
    put32(14, 40);
    put32(18, static_cast<std::uint32_t>(width_));
    put32(22, static_cast<std::uint32_t>(height_));
    put16(26, 1);
    put16(28, 24);
    put32(34, static_cast<std::uint32_t>(imageBytes));

    std::ofstream out(osp::win7::pathFromUtf8(utf8Path), std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "打不开写入目标：" + utf8Path;
        return false;
    }
    out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    out.close();
    if (!out)
    {
        error = "写入失败：" + utf8Path;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- 绘制

// 页面把「有没有背景图 / 怎么铺」交给模块，模块自己决定要不要用
bool GraphProgressPage::hasBackgroundImage() const
{
    return gdiplusImage_ != nullptr || !imagePaths_.empty();
}

namespace {

class PageBackground final : public BackgroundSource
{
public:
    explicit PageBackground(GraphProgressPage& page) : page_(page)
    {}

    bool hasImage() const override
    {
        return page_.hasBackgroundImage();
    }

    bool paint(HDC dc, int width, int height) override
    {
        (void)width;
        (void)height;
        if (!page_.hasBackgroundImage())
        {
            return false;
        }
        page_.paintBackground(dc);
        return true;
    }

private:
    GraphProgressPage& page_;
};

} // namespace

void GraphProgressPage::paintBackground(HDC dc)
{
    // SC 的默认底是蓝径向渐变（ScDeployBG 画的），不是一块深灰。
    // 之前这里是纯 RGB(24,32,44)，模块3/4 那种「半透明底栏」叠上去必然偏色，
    // 也是它们看着不像 SC 的主要来源（§11.39）。
    paintDeployGradient(dc, width_, height_);

    if (gdiplusImage_ != nullptr)
    {
        const GdiplusApi& api = gdiplus();
        void* graphics = nullptr;
        if (api.available && api.createFromHdc(dc, &graphics) == 0 && graphics != nullptr)
        {
            api.drawImageRect(graphics, gdiplusImage_, 0, 0, width_, height_);
            api.deleteGraphics(graphics);
        }
        return;
    }

    if (!imagePaths_.empty())
    {
        // gdiplus 不可用时至少支持 BMP
        const std::wstring wide = toWide(imagePaths_[currentImage_]);
        HBITMAP bitmap =
            static_cast<HBITMAP>(LoadImageW(nullptr, wide.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE));
        if (bitmap != nullptr)
        {
            HDC source = CreateCompatibleDC(dc);
            HGDIOBJ previous = SelectObject(source, bitmap);
            SetStretchBltMode(dc, HALFTONE);
            StretchBlt(dc, 0, 0, width_, height_, source, 0, 0, width_, height_, SRCCOPY);
            SelectObject(source, previous);
            DeleteDC(source);
            DeleteObject(bitmap);
        }
    }
}

void GraphProgressPage::paint(HDC dc)
{
    if (module_ == nullptr)
    {
        return;
    }

    // 页面只负责「攒一份状态 + 交出背景能力」，版面与画法全在模块里
    Scene scene;
    scene.width = width_;
    scene.height = height_;
    scene.percent = totalTasks_ <= 0 ? 0 : std::min(100, doneTasks_ * 100 / totalTasks_);
    if (forcePercent_ >= 0)
    {
        // 验收用：按真机帧的百分比渲染，才能逐像素比
        scene.percent = std::max(0, std::min(100, forcePercent_));
    }
    scene.doneTasks = totalTasks_ > 0 ? std::min(doneTasks_, totalTasks_) : doneTasks_;
    scene.totalTasks = totalTasks_;
    scene.failedTasks = failedTasks_;
    scene.title = presentation_.title;
    scene.stageTitle = stageTitle_;
    scene.stageText = stageText_;
    // 模块1 的四段步骤条：模块页填了就用模块页，没填用 SC 的设计期文案。
    // 与 SC 的模块1设置页（Text1~4_DM1_Tilte/Text）同一批字符串，逐字不差。
    static const char* const kStageTitles[4] = {"开始信息", "安装系统", "注册组件", "完成安装"};
    static const char* const kStageTexts[4] = {
        "收集信息与初始化安装", "最小化安装Windows", "注册系统组件与服务", "完成系统配置并清理"
    };
    // 这两串是**模块1**的设计期文案。模块3 不画四段（它只有一行中央字），
    // 模块4 的四段是它自己的中英双语文案（初始化 / 安装 Windows / …），
    // 所以只有 grid 才回落到这里 —— 回落给别的模块，屏幕上就会出现
    // 「开始信息」这种模块1 的词挂在模块4 的带子里（实测比图发现的）。
    const bool usesStageWords = std::string(presentation_.module) == "grid";
    for (std::size_t i = 0; i < scene.stageTitles.size(); ++i)
    {
        scene.stageTitles[i] =
            presentation_.hasModuleStages ? presentation_.moduleStageTitles[i] : std::string();
        scene.stageTexts[i] =
            presentation_.hasModuleStages ? presentation_.moduleStageTexts[i] : std::string();
        if (usesStageWords && scene.stageTitles[i].empty())
        {
            scene.stageTitles[i] = kStageTitles[i];
        }
        if (usesStageWords && scene.stageTexts[i].empty())
        {
            scene.stageTexts[i] = kStageTexts[i];
        }
    }
    // 当前在第几段：相位序号优先（SC 也是按阶段推进），还没进相位就按百分比推。
    if (forcePercent_ >= 0)
    {
        // 验收用：钉了百分比就按百分比推段号 —— 真机帧就是「46.97% 时第 2 段」
        // 这种状态，靠相位序号凑不出来
        scene.curStage = std::min(3, std::max(0, scene.percent * 4 / 100));
    }
    else if (phaseTotal_ > 0 && phaseOrdinal_ > 0)
    {
        scene.curStage = std::min(4, phaseOrdinal_) - 1;
    }
    else
    {
        scene.curStage = std::min(3, std::max(0, scene.percent * 4 / 100));
    }
    // 中央那行短状态：SC 部署画面里是「准备就绪」这种一句话。
    // 不把 taskText_（"任务 2/2 cmd.exe /c …"）搬上去 —— 那是给日志看的，
    // 屏幕上摆一条命令行既不是 SC 的样子，也不是给人看的。
    scene.centerText = statusLine_.empty() ? phaseLabel_ : statusLine_;
    scene.phaseLabel = phaseLabel_;
    scene.phaseOrdinal = phaseOrdinal_;
    scene.phaseTotal = phaseTotal_;
    scene.taskText = taskText_;
    scene.statusLine = statusLine_;
    scene.recent = recent_;
    scene.hotkeyRegistered = hotkeyRegistered_;
    scene.elapsed = formatDuration(nowMs() - startedAtMs_);
    scene.showElapsed = presentation_.showElapsed;
    scene.showInstallTimer = presentation_.showInstallTimer;
    scene.timeLine = composeTimeLine(
        presentation_.showInstallTimer,
        presentation_.showElapsed,
        presentation_.showSystemTime,
        scene.elapsed,
        formatClock()
    );
    if (presentation_.enableHotkeys)
    {
        std::vector<std::string> keys;
        std::vector<std::string> tips;
        for (const Presentation::HotkeySpec& hotkey : presentation_.hotkeys)
        {
            if (hotkey.tool.empty())
            {
                continue; // 没填程序就不占提示位
            }
            keys.push_back(hotkey.key);
            tips.push_back(hotkey.tip);
        }
        scene.hotkeyHint = composeHotkeyHint(keys, tips);
    }
    scene.hasFontColor = presentation_.hasFontColor;
    scene.fontColor = presentation_.fontColor;
    scene.hasFontHotColor = presentation_.hasFontHotColor;
    scene.fontHotColor = presentation_.fontHotColor;
    scene.hasBarColor = presentation_.hasBarColor;
    scene.barColor = presentation_.barColor;
    scene.hasBarHotColor = presentation_.hasBarHotColor;
    scene.barHotColor = presentation_.barHotColor;
    scene.barStyle = presentation_.barStyle == "fillet" ? 1 : (presentation_.barStyle == "diy" ? 2 : 0);
    scene.barBackground = barBackgroundImage_.get();
    scene.barFill = barFillImage_.get();

    PageBackground background(*this);
    // 背景是页面级图层（SC 的 ScDeployBG 就在这里）：先铺背景，再让模块往上画。
    // 模块通过 scene.hasBackground 知道自己不该再铺满屏实底。
    scene.hasBackground = background.hasImage() && background.paint(dc, width_, height_);
    // 页面先铺底：SC 的部署页永远有 ScDeployBG 那一层（蓝径向渐变，或用户配的背景图）。
    // 模块只画自己的条和字，四个模块都不负责铺底 —— 之前没人铺，画面就是全黑。
    paintBackground(dc);
    module_->paint(dc, scene, &background);
}

void GraphProgressPage::phaseStart(const Phase& phase, int ordinal, int total)
{
    phaseLabel_ = phase.label.empty() ? phase.id : phase.label;
    // 部署文案：用户填了就用用户的，没填就留空，界面退回只显示阶段名
    stageTitle_.clear();
    stageText_.clear();
    if (const StageText* stage = presentation_.stageFor(phase.id))
    {
        stageTitle_ = stage->title;
        stageText_ = stage->text;
    }
    phaseOrdinal_ = ordinal;
    phaseTotal_ = total;
    taskText_.clear();
    statusLine_.clear();
    recent_.push_back("[阶段] " + phaseLabel_);
    pump();
    if (hwnd_ != nullptr)
    {
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    }
}

void GraphProgressPage::taskStart(const Phase& phase, const Task& task, int ordinal, int total)
{
    (void)phase;
    taskText_ = "任务 " + std::to_string(ordinal) + "/" + std::to_string(total) + "  " + task.commandLine;
    pump();
    if (hwnd_ != nullptr)
    {
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    }
}

void GraphProgressPage::taskFinish(const Phase& phase, const Task& task, const TaskOutcome& outcome)
{
    (void)phase;
    (void)task;
    ++doneTasks_;
    if (!outcome.ok)
    {
        ++failedTasks_;
        recent_.push_back("[失败] " + outcome.message);
    }
    if (recent_.size() > 12)
    {
        recent_.erase(recent_.begin());
    }
    pump();
    if (hwnd_ != nullptr)
    {
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    }
}

void GraphProgressPage::phaseFinish(const Phase& phase, int okCount, int failedCount)
{
    recent_.push_back(
        "[完成] " + phase.label + " 成功 " + std::to_string(okCount) + " 失败 " + std::to_string(failedCount)
    );
    pump();
}

void GraphProgressPage::registerUserHotkeys()
{
    if (!presentation_.enableHotkeys || hwnd_ == nullptr)
    {
        return;
    }
    // SC 的 Cb_Hotkey*key 只有 F1..F12，没有修饰键 —— 部署页是全屏的，
    // 普通 F 键不会跟别的程序抢。三个槽共用一个 id 段，撞了就跳过并留空。
    for (std::size_t i = 0; i < presentation_.hotkeys.size(); ++i)
    {
        const Presentation::HotkeySpec& hotkey = presentation_.hotkeys[i];
        if (hotkey.tool.empty())
        {
            continue;
        }
        const int vk = vkFromKeyName(hotkey.key);
        if (vk == 0)
        {
            continue;
        }
        const int id = kUserHotkeyIdBase + static_cast<int>(i);
        if (RegisterHotKey(hwnd_, id, 0, static_cast<UINT>(vk)) == 0)
        {
            // 被别的程序占了：不硬抢（SC 也是直接失败），但也不能悄悄不生效 ——
            // 状态行上留一句，运维一眼能看出「这个键没挂上」。
            if (statusLine_.empty())
            {
                statusLine_ = hotkey.key + " 未注册（已被其他程序占用），该快捷键本次不可用";
            }
            continue;
        }
        userHotkeys_[i].id = id;
        userHotkeys_[i].tool = hotkey.tool;
    }
}

void GraphProgressPage::unregisterUserHotkeys()
{
    for (RegisteredHotkey& hotkey : userHotkeys_)
    {
        if (hotkey.id != 0)
        {
            UnregisterHotKey(hwnd_, hotkey.id);
            hotkey.id = 0;
        }
    }
}

void GraphProgressPage::launchHotkeyTool(const std::string& tool)
{
    if (tool.empty())
    {
        return;
    }
    // 用 ShellExecuteW 而不是 CreateProcessW：SC 的三个默认程序里
    // 设备管理器是 .msc，CreateProcess 拉不起来，ShellExecute 才认关联。
    const std::wstring wide = toWide(tool);
    if (wide.empty())
    {
        return;
    }
    const HINSTANCE result = ::ShellExecuteW(hwnd_, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    // ShellExecute 的返回值 > 32 才算成功；失败记在状态行上，不静默吞掉
    if (reinterpret_cast<INT_PTR>(result) <= 32)
    {
        statusLine_ = "快捷键启动失败：" + tool;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void GraphProgressPage::fireHotkey(int index)
{
    if (index < 0 || index >= static_cast<int>(presentation_.hotkeys.size()))
    {
        return;
    }
    launchHotkeyTool(presentation_.hotkeys[static_cast<std::size_t>(index)].tool);
}

std::string GraphProgressPage::timeLineText() const
{
    return composeTimeLine(
        presentation_.showInstallTimer,
        presentation_.showElapsed,
        presentation_.showSystemTime,
        formatDuration(nowMs() - startedAtMs_),
        formatClock()
    );
}

std::string GraphProgressPage::hotkeySummary() const
{
    if (!presentation_.enableHotkeys)
    {
        return "关";
    }
    std::string out;
    for (std::size_t i = 0; i < presentation_.hotkeys.size(); ++i)
    {
        const Presentation::HotkeySpec& hotkey = presentation_.hotkeys[i];
        if (hotkey.tool.empty())
        {
            continue;
        }
        if (!out.empty())
        {
            out += "  ";
        }
        out += hotkey.key.empty() ? std::string("(没选键)") : hotkey.key;
        out += "→" + hotkey.tool;
        if (userHotkeys_[i].id == 0)
        {
            // 注册失败要么是键名不认（只认 F1..F12），要么是被别的程序占了
            out += vkFromKeyName(hotkey.key) == 0 ? "(未注册：键名不认)" : "(未注册：键被占用)";
        }
        else
        {
            out += "(已注册)";
        }
    }
    if (out.empty())
    {
        return "开，但三格都没填程序，不注册";
    }
    return out;
}

} // namespace osp::deploy
