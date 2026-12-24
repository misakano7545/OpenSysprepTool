#include "popups.hpp"

#include <cstdlib>
#include <string>

#include <windows.h>

#include "dui_page.hpp"

namespace osp::ui {
namespace {

// ---- DFM 坐标（TSBOX.dfm，逐字） ----
// 页签容器 Sbpage 在 (7,8)；下面两组控件坐标相对页签内容区，
// 所以绝对位置 = (7,8) + 相对坐标。
constexpr int kPageX = 7;
constexpr int kPageY = 8;
constexpr int kRadioSilentX = 5;
constexpr int kRadioSilentY = 36;
constexpr int kRadioSilentW = 126;
constexpr int kRadioSilentH = 17;
constexpr int kRadioShowX = 147;
constexpr int kRadioShowY = 36;
constexpr int kRadioShowW = 134;
constexpr int kRadioShowH = 17;
constexpr int kButtonX = 184;
constexpr int kButtonY = 81;
constexpr int kButtonW = 73;
constexpr int kButtonH = 27;

std::wstring toWideUtf8(const std::string& text)
{
    if (text.empty())
    {
        return std::wstring();
    }
    const int size =
        ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// 文案以语言文件为准：DFM 里页签 2 的两个单选按钮 Caption 写的是「静默重启」，
// 那是 SC 自己的复制粘贴错误，运行时被 LANGS_SCCHS_2052.bin 覆盖成「静默创建」。
const wchar_t* radioSilentText(ChoiceKind kind)
{
    return kind == ChoiceKind::Restart ? L"静默重启[无界面]" : L"静默创建[无界面]";
}

const wchar_t* radioShowText(ChoiceKind kind)
{
    return kind == ChoiceKind::Restart ? L"倒计时重启[有界面]" : L"倒计时创建[有界面]";
}

// 弹窗状态由调用方持有：窗口销毁后还要读结果，不能在窗口过程里 new/delete
struct DialogState
{
    ChoiceKind kind = ChoiceKind::Restart;
    bool silent = true;
    bool confirmed = false;
    bool closed = false;
    HWND window = nullptr;
    DuiXmlHost* host = nullptr;
};

// 内容区是 duilib（Sc* 自绘控件）：单选切换 / 点确定都走 DuiPageEvents 回来
void choiceToggleCb(void* ctx, const std::string& id, bool checked)
{
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr || !checked)
    {
        return;
    }
    if (id == "Rb_Silence")
    {
        state->silent = true;
    }
    else if (id == "Rb_Show")
    {
        state->silent = false;
    }
}

void choiceActionCb(void* ctx, const std::string& id)
{
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr || id != "Btn_Ok")
    {
        return;
    }
    state->confirmed = true;
    // 回调还在 duilib 的 SendNotify 栈上：同步 DestroyWindow 会把正在派发消息的
    // 内容窗口拆掉（实测段错误），延后到消息循环里关
    if (state->window != nullptr)
    {
        ::PostMessageW(state->window, WM_APP + 1, 0, 0);
    }
}

// 模态循环：回车 / Esc 交给对话框窗口自己处理（旧版靠 IsDialogMessage 的 IDOK /
// IDCANCEL；duilib 子窗口不认这两个键，Esc 还可能把内容区窗口关掉）
bool runDialogLoop(HWND dialog, const bool& closed)
{
    MSG message = {};
    while (!closed && ::GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        if (message.message == WM_KEYDOWN && (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE) &&
            ::IsChild(dialog, message.hwnd) != FALSE)
        {
            ::SendMessageW(dialog, WM_KEYDOWN, message.wParam, 0);
            continue;
        }
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return true;
}

LRESULT CALLBACK choiceProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<DialogState*>(::GetWindowLongPtrW(wnd, GWLP_USERDATA));

    switch (message)
    {
    case WM_CREATE: {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<DialogState*>(create->lpCreateParams);
        ::SetWindowLongPtrW(wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (state == nullptr)
        {
            return -1;
        }
        state->window = wnd;

        DuiMarkup markup(kChoiceClientWidth, kChoiceClientHeight);
        markup.radio(
            "Rb_Silence",
            kPageX + kRadioSilentX,
            kPageY + kRadioSilentY,
            kRadioSilentW,
            kRadioSilentH,
            radioSilentText(state->kind),
            "choice",
            state->silent
        );
        markup.radio(
            "Rb_Show",
            kPageX + kRadioShowX,
            kPageY + kRadioShowY,
            kRadioShowW,
            kRadioShowH,
            radioShowText(state->kind),
            "choice",
            !state->silent
        );
        markup.button("Btn_Ok", kPageX + kButtonX, kPageY + kButtonY, kButtonW, kButtonH, L"确定(&K)");

        DuiPageEvents events;
        events.ctx = state;
        events.onToggle = &choiceToggleCb;
        events.onAction = &choiceActionCb;
        auto* host = new DuiXmlHost();
        if (!host->create(wnd, kChoiceClientWidth, kChoiceClientHeight, markup.xml(), events))
        {
            delete host;
            return -1;
        }
        state->host = host;
        duiFocus(host->find("Btn_Ok"));
        return 0;
    }
    case WM_APP + 1:
        ::DestroyWindow(wnd);
        return 0;
    case WM_KEYDOWN:
        if (state != nullptr && state->host != nullptr)
        {
            if (wParam == VK_RETURN)
            {
                duiClick(state->host->find("Btn_Ok"));
                return 0;
            }
            if (wParam == VK_ESCAPE)
            {
                ::SendMessageW(wnd, WM_CLOSE, 0, 0);
                return 0;
            }
        }
        break;
    case WM_CLOSE:
        if (state != nullptr)
        {
            state->confirmed = false;
        }
        ::DestroyWindow(wnd);
        return 0;
    case WM_DESTROY:
        if (state != nullptr)
        {
            if (state->host != nullptr)
            {
                state->host->destroy();
                delete state->host;
                state->host = nullptr;
            }
            state->closed = true;
            ::SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        }
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(wnd, message, wParam, lParam);
}

bool ensureClass()
{
    static bool registered = false;
    if (registered)
    {
        return true;
    }
    WNDCLASSEXW cls = {};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = choiceProc;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"OSPTChoiceBox";
    if (::RegisterClassExW(&cls) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    registered = true;
    return true;
}

HWND createDialog(void* ownerHwnd, DialogState* state, bool visible, bool withOwner)
{
    if (!ensureClass())
    {
        return nullptr;
    }
    RECT rect = {0, 0, kChoiceClientWidth, kChoiceClientHeight};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | (visible ? WS_VISIBLE : 0);
    ::AdjustWindowRectEx(&rect, style, FALSE, WS_EX_DLGMODALFRAME);
    return ::CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"OSPTChoiceBox",
        L"OpenSysprepTool",
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rect.right - rect.left,
        rect.bottom - rect.top,
        withOwner ? static_cast<HWND>(ownerHwnd) : nullptr,
        nullptr,
        ::GetModuleHandleW(nullptr),
        state
    );
}

void centerOn(HWND dialog, HWND ownerHwnd)
{
    RECT target = {0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
    if (ownerHwnd != nullptr && ::IsWindow(ownerHwnd) != FALSE)
    {
        ::GetWindowRect(ownerHwnd, &target);
    }
    RECT window = {};
    ::GetWindowRect(dialog, &window);
    const int width = window.right - window.left;
    const int height = window.bottom - window.top;
    const int x = target.left + ((target.right - target.left) - width) / 2;
    const int y = target.top + ((target.bottom - target.top) - height) / 2;
    ::SetWindowPos(dialog, HWND_TOP, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
}

} // namespace

ChoiceResult showChoiceDialog(void* ownerHwnd, ChoiceKind kind, bool silentDefault)
{
    ChoiceResult result;
    DialogState state;
    state.kind = kind;
    state.silent = silentDefault;

    HWND dialog = createDialog(ownerHwnd, &state, true, true);
    if (dialog == nullptr)
    {
        return result;
    }

    centerOn(dialog, static_cast<HWND>(ownerHwnd));
    ::EnableWindow(static_cast<HWND>(ownerHwnd), FALSE);
    runDialogLoop(dialog, state.closed);

    ::EnableWindow(static_cast<HWND>(ownerHwnd), TRUE);
    if (::IsWindow(static_cast<HWND>(ownerHwnd)) != FALSE)
    {
        ::SetActiveWindow(static_cast<HWND>(ownerHwnd));
    }

    result.confirmed = state.confirmed;
    result.silent = state.silent;
    return result;
}

bool smokeChoiceDialog(void* ownerHwnd, ChoiceKind kind, std::string& detail)
{
    DialogState state;
    state.kind = kind;

    HWND dialog = createDialog(ownerHwnd, &state, false, false); // 不上屏
    if (dialog == nullptr)
    {
        detail = "创建 TSBOX 弹窗失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }

    RECT client = {};
    ::GetClientRect(dialog, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width != kChoiceClientWidth || height != kChoiceClientHeight)
    {
        detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，期望 300x136";
        ::DestroyWindow(dialog);
        return false;
    }
    DuiCtl silentRadio = state.host == nullptr ? nullptr : state.host->find("Rb_Silence");
    DuiCtl showRadio = state.host == nullptr ? nullptr : state.host->find("Rb_Show");
    DuiCtl okButton = state.host == nullptr ? nullptr : state.host->find("Btn_Ok");
    if (silentRadio == nullptr || showRadio == nullptr || okButton == nullptr)
    {
        detail = "弹窗控件缺失（单选或确定按钮没建起来）";
        ::DestroyWindow(dialog);
        return false;
    }

    // duiRect 是内容窗口客户区坐标，内容窗口贴对话框客户区 (0,0) —— 与对话框客户区一致
    const RECT ok = duiRect(okButton);
    const int expectedX = kPageX + kButtonX;
    const int expectedY = kPageY + kButtonY;
    if (std::abs(ok.left - expectedX) > 1 || std::abs(ok.top - expectedY) > 1)
    {
        detail = "确定按钮在 " + std::to_string(ok.left) + "," + std::to_string(ok.top) + "，期望 " +
            std::to_string(expectedX) + "," + std::to_string(expectedY);
        ::DestroyWindow(dialog);
        return false;
    }

    // 选「倒计时」再点确定：结果必须带回 confirmed=true / silent=false
    duiClick(showRadio);
    duiClick(okButton);
    ::DestroyWindow(dialog);
    if (!state.confirmed || state.silent)
    {
        detail = std::string("点确定后结果不对：confirmed=") + (state.confirmed ? "1" : "0") +
            " silent=" + (state.silent ? "1" : "0");
        return false;
    }

    detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，确定按钮 @" +
        std::to_string(ok.left) + "," + std::to_string(ok.top) + "，选择=倒计时";
    return true;
}

// ---------------------------------------------------------------- TAPPMSGFORM

namespace {

// ---- DFM 坐标（TAPPMSGFORM.dfm，逐字） ----
constexpr int kMsgTipX = 16;
constexpr int kMsgTipY = 72;
constexpr int kMsgTipW = 449;
constexpr int kMsgTipH = 73;
constexpr int kMsgLittleX = 16;
constexpr int kMsgLittleY = 6;
constexpr int kMsgLittleW = 121;
constexpr int kMsgLittleH = 25;
constexpr int kMsgButtonY = 191;
constexpr int kMsgButtonH = 51;
constexpr int kMsgBigOkW = 480;
constexpr int kMsgHalfW = 240;
constexpr int kMsgCloseX = 456;
constexpr int kMsgCloseW = 24;
constexpr int kMsgCloseH = 20;

struct MessageState
{
    MessageKind kind = MessageKind::Info;
    bool confirmed = false;
    bool closed = false;
    HWND window = nullptr;
    DuiXmlHost* host = nullptr;
};

void messageActionCb(void* ctx, const std::string& id)
{
    auto* state = static_cast<MessageState*>(ctx);
    if (state == nullptr)
    {
        return;
    }
    if (id == "Btn_Ok" || id == "Btn_Bigok")
    {
        state->confirmed = true;
    }
    else if (id == "Btn_Exit" || id == "Btn_Close")
    {
        state->confirmed = false;
    }
    else
    {
        return;
    }
    if (state->window != nullptr)
    {
        ::PostMessageW(state->window, WM_APP + 1, 0, 0);
    }
}

LRESULT CALLBACK messageProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<MessageState*>(::GetWindowLongPtrW(wnd, GWLP_USERDATA));

    switch (message)
    {
    case WM_CREATE: {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<MessageState*>(create->lpCreateParams);
        ::SetWindowLongPtrW(wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (state == nullptr)
        {
            return -1;
        }
        state->window = wnd;

        // 两种模式：Info 只留整条宽度的「确定」；Confirm 换成「取消 / 确定」两半
        const bool confirm = state->kind == MessageKind::Confirm;
        DuiMarkup markup(kMessageClientWidth, kMessageClientHeight);
        // 标题行的产品名：SC 那里写的是它的品牌名，我们不搬，用自己的
        markup.label("Lab_little", kMsgLittleX, kMsgLittleY, kMsgLittleW, kMsgLittleH, L"OpenSysprepTool");
        markup.label("lbTip", kMsgTipX, kMsgTipY, kMsgTipW, kMsgTipH, L"", 0, true);
        markup.button("Btn_Bigok", 0, kMsgButtonY, kMsgBigOkW, kMsgButtonH, L"确定(&K)", !confirm);
        markup.button("Btn_Exit", 0, kMsgButtonY, kMsgHalfW, kMsgButtonH, L"取消(&E)", confirm);
        markup.button("Btn_Ok", kMsgHalfW, kMsgButtonY, kMsgHalfW, kMsgButtonH, L"确定(&K)", confirm);
        markup.button("Btn_Close", kMsgCloseX, 0, kMsgCloseW, kMsgCloseH, L"×");

        DuiPageEvents events;
        events.ctx = state;
        events.onAction = &messageActionCb;
        auto* host = new DuiXmlHost();
        if (!host->create(wnd, kMessageClientWidth, kMessageClientHeight, markup.xml(), events))
        {
            delete host;
            return -1;
        }
        state->host = host;
        duiFocus(host->find(confirm ? "Btn_Ok" : "Btn_Bigok"));
        return 0;
    }
    case WM_APP + 1:
        ::DestroyWindow(wnd);
        return 0;
    case WM_KEYDOWN:
        if (state != nullptr && state->host != nullptr)
        {
            if (wParam == VK_RETURN)
            {
                duiClick(state->host->find(state->kind == MessageKind::Confirm ? "Btn_Ok" : "Btn_Bigok"));
                return 0;
            }
            if (wParam == VK_ESCAPE)
            {
                state->confirmed = false;
                ::DestroyWindow(wnd);
                return 0;
            }
        }
        break;
    case WM_DESTROY:
        if (state != nullptr)
        {
            if (state->host != nullptr)
            {
                state->host->destroy();
                delete state->host;
                state->host = nullptr;
            }
            state->closed = true;
            ::SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        }
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(wnd, message, wParam, lParam);
}

bool ensureMessageClass()
{
    static bool registered = false;
    if (registered)
    {
        return true;
    }
    WNDCLASSEXW cls = {};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = messageProc;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"OSPTMessageBox";
    if (::RegisterClassExW(&cls) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    registered = true;
    return true;
}

HWND createMessageWindow(void* ownerHwnd, MessageState* state, bool visible, bool withOwner)
{
    if (!ensureMessageClass())
    {
        return nullptr;
    }
    RECT rect = {0, 0, kMessageClientWidth, kMessageClientHeight};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | (visible ? WS_VISIBLE : 0);
    ::AdjustWindowRectEx(&rect, style, FALSE, WS_EX_DLGMODALFRAME);
    return ::CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"OSPTMessageBox",
        L"OpenSysprepTool",
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rect.right - rect.left,
        rect.bottom - rect.top,
        withOwner ? static_cast<HWND>(ownerHwnd) : nullptr,
        nullptr,
        ::GetModuleHandleW(nullptr),
        state
    );
}

} // namespace

MessageResult showMessageDialog(void* ownerHwnd, const std::string& text, MessageKind kind)
{
    MessageResult result;
    MessageState state;
    state.kind = kind;

    HWND dialog = createMessageWindow(ownerHwnd, &state, true, true);
    if (dialog == nullptr)
    {
        return result;
    }
    if (state.host != nullptr)
    {
        duiSetText(state.host->find("lbTip"), toWideUtf8(text));
    }
    centerOn(dialog, static_cast<HWND>(ownerHwnd));
    ::EnableWindow(static_cast<HWND>(ownerHwnd), FALSE);
    runDialogLoop(dialog, state.closed);

    ::EnableWindow(static_cast<HWND>(ownerHwnd), TRUE);
    if (::IsWindow(static_cast<HWND>(ownerHwnd)) != FALSE)
    {
        ::SetActiveWindow(static_cast<HWND>(ownerHwnd));
    }
    result.confirmed = kind == MessageKind::Info ? true : state.confirmed;
    return result;
}

bool smokeMessageDialog(void* ownerHwnd, std::string& detail)
{
    MessageState state;
    state.kind = MessageKind::Confirm;
    HWND dialog = createMessageWindow(ownerHwnd, &state, false, false);
    if (dialog == nullptr)
    {
        detail = "创建 TAPPMSGFORM 失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }

    RECT client = {};
    ::GetClientRect(dialog, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width != kMessageClientWidth || height != kMessageClientHeight)
    {
        detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，期望 480x242";
        ::DestroyWindow(dialog);
        return false;
    }

    DuiCtl exitButton = state.host == nullptr ? nullptr : state.host->find("Btn_Exit");
    DuiCtl okButton = state.host == nullptr ? nullptr : state.host->find("Btn_Ok");
    DuiCtl bigOk = state.host == nullptr ? nullptr : state.host->find("Btn_Bigok");
    DuiCtl tip = state.host == nullptr ? nullptr : state.host->find("lbTip");
    if (exitButton == nullptr || okButton == nullptr || bigOk == nullptr || tip == nullptr)
    {
        detail = "提示框控件缺失";
        ::DestroyWindow(dialog);
        return false;
    }
    // Confirm 模式：取消 / 确定可见，整条宽度的「确定」隐藏
    if (!duiIsVisible(exitButton) || !duiIsVisible(okButton) || duiIsVisible(bigOk))
    {
        detail = "Confirm 模式下按钮可见性不对";
        ::DestroyWindow(dialog);
        return false;
    }

    // 正文回显
    duiSetText(tip, L"测试提示正文");
    if (duiText(tip) != L"测试提示正文")
    {
        detail = "正文没有回显到 lbTip";
        ::DestroyWindow(dialog);
        return false;
    }

    // 点「确定」应当返回确认
    duiClick(okButton);
    const bool confirmed = state.confirmed;
    ::DestroyWindow(dialog);
    if (!confirmed)
    {
        detail = "点确定后没有返回确认";
        return false;
    }

    detail =
        "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，正文回显正常，确定返回确认";
    return true;
}

} // namespace osp::ui
