#include "task_dialog.hpp"

#include <cstdlib>
#include <string>

#include <windows.h>

#include "dui_page.hpp"

namespace osp::ui {
namespace {

// ---- DFM 坐标（TTLMF.dfm，逐字） ----
struct PhaseButton
{
    const wchar_t* caption;
    const char* phase;
    int x;
    int y;
    int width;
    int height;
};
constexpr PhaseButton kPhaseButtons[] = {
    {L"部署前(&B)", "preinstall", 4, 9, 93, 27},
    {L"部署中(&C)", "install", 103, 9, 93, 27},
    {L"部署后(&A)", "postinstall", 202, 9, 93, 27},
    {L"登录时(&L)", "logon", 301, 9, 93, 27},
    {L"桌面后(&D)", "desktop", 401, 9, 93, 27},
};

// 下拉条目：与 core/runplan 的四个维度一致（值取自那里的 id，文案取自图纸）
struct ComboItem
{
    const wchar_t* text;
    const char* value;
};
constexpr ComboItem kTaskTypes[] = {
    {L"运行程序", "run"},
    {L"导注册表", "reg"},
    {L"删除文件", "deleteFile"},
    {L"删除目录", "deleteDir"},
};
constexpr ComboItem kRunModes[] = {
    {L"常规窗口", "normal"},
    {L"隐藏窗口", "hidden"},
    {L"最小化", "minimized"},
    {L"最大化", "maximized"},
};
constexpr ComboItem kRunWaits[] = {
    {L"等待完成", "wait"},
    {L"不等待", "noWait"},
    {L"自定义秒数", "custom"},
};
constexpr ComboItem kRunAfters[] = {
    {L"保留文件", "keep"},
    {L"删除文件", "deleteFile"},
};

template <std::size_t N> const char* valueOf(const ComboItem (&items)[N], int index)
{
    if (index < 0 || index >= static_cast<int>(N))
    {
        return items[0].value;
    }
    return items[static_cast<std::size_t>(index)].value;
}

template <std::size_t N> int indexOf(const ComboItem (&items)[N], const std::string& value)
{
    for (std::size_t i = 0; i < N; ++i)
    {
        if (value == items[i].value)
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

std::string fromWide(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
    );
    if (size <= 0)
    {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr
    );
    return out;
}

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

struct DialogState
{
    TaskDraft draft;
    bool confirmed = false;
    bool closed = false;
    HWND window = nullptr;
    DuiXmlHost* host = nullptr;
    int activePhase = 2;
};

void fillCombo(DuiCtl combo, const ComboItem* items, int count, int selected)
{
    for (int i = 0; i < count; ++i)
    {
        duiComboAdd(combo, items[i].text);
    }
    duiComboSetIndex(combo, selected);
}

// 五个阶段按钮：点哪个哪个亮，记录到草稿的 phase（图纸上是一排互斥按钮）
void phaseActionCb(void* ctx, const std::string& id)
{
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr || id.rfind("Btn_RunPlan", 0) != 0)
    {
        return;
    }
    const int phase = std::atoi(id.c_str() + 11);
    if (phase < 0 || phase >= static_cast<int>(sizeof(kPhaseButtons) / sizeof(kPhaseButtons[0])))
    {
        return;
    }
    state->activePhase = phase;
    state->draft.phase = kPhaseButtons[phase].phase;
    for (int i = 0; i < 5; ++i)
    {
        duiButtonSetActive(state->host->find(("Btn_RunPlan" + std::to_string(i)).c_str()), i == phase);
    }
}

void saveActionCb(void* ctx, const std::string& id)
{
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr || id != "Btn_Save")
    {
        return;
    }
    DuiXmlHost* host = state->host;
    const std::string target = fromWide(duiText(host->find("Ed_RunPath")));
    if (target.empty())
    {
        // 图纸的 Lab_run 就是状态行：路径为空时把原因显示在这里，不弹二级对话框
        duiSetText(host->find("Lab_run"), L"执行路径不能为空");
        return;
    }
    state->draft.type = valueOf(kTaskTypes, duiComboCurSel(host->find("Cb_Tasktype")));
    state->draft.windowStyle = valueOf(kRunModes, duiComboCurSel(host->find("Cb_RunMode")));
    state->draft.waitMode = valueOf(kRunWaits, duiComboCurSel(host->find("Cb_RunWait")));
    state->draft.cleanup = valueOf(kRunAfters, duiComboCurSel(host->find("Cb_RunAfter")));
    state->draft.waitSeconds = std::atoi(fromWide(duiText(host->find("Sed_WaitTime"))).c_str());
    state->draft.target = target;
    state->draft.arguments = fromWide(duiText(host->find("Ed_CmdLine")));
    // 没点过阶段按钮时按图纸默认「部署后」（与旧版 BM_CLICK 默认一致）
    if (state->draft.phase.empty())
    {
        state->draft.phase = kPhaseButtons[state->activePhase].phase;
    }
    state->confirmed = true;
    // 回调还在 duilib 的 SendNotify 栈上：同步 DestroyWindow 会把正在派发消息的
    // 内容窗口拆掉（实测段错误），延后到消息循环里关
    if (state->window != nullptr)
    {
        ::PostMessageW(state->window, WM_APP + 1, 0, 0);
    }
}

LRESULT CALLBACK taskDialogProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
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

        // 标签：坐标逐字来自 DFM
        DuiMarkup markup(kTaskDialogWidth, kTaskDialogHeight);
        markup.label("Lab_Tasktype", 83, 72, 61, 21, L"任务类型:");
        markup.label("Lab_RunPlan", 83, 127, 61, 21, L"运行计划:");
        markup.label("Lab_RunMode", 87, 176, 61, 21, L"运行方式:");
        markup.label("Lab_RunWait", 279, 176, 61, 21, L"运行等待:");
        markup.label("Lab_WaitTime", 470, 176, 61, 21, L"等待时间:");
        markup.label("Lab_WaitTime_S", 626, 176, 17, 21, L"S");
        markup.label("Lab_RunPath", 87, 224, 61, 21, L"执行路径:");
        markup.label("Lab_CmdLine", 87, 272, 61, 21, L"执行参数:");
        markup.label("Lab_RunAfter", 470, 272, 61, 21, L"善后处理:");

        markup.combo("Cb_Tasktype", 150, 67, 106, 26);
        markup.combo("Cb_RunMode", 154, 171, 106, 26);
        markup.combo("Cb_RunWait", 346, 171, 106, 26);
        markup.combo("Cb_RunAfter", 537, 267, 106, 26);

        // 五个阶段按钮（图纸上 Pl_RunPlan 面板里横排，原点 150,111）
        for (int i = 0; i < 5; ++i)
        {
            const PhaseButton& button = kPhaseButtons[i];
            markup.button(
                ("Btn_RunPlan" + std::to_string(i)).c_str(),
                150 + button.x,
                111 + button.y,
                button.width,
                button.height,
                button.caption
            );
        }

        markup.edit("Sed_WaitTime", 537, 171, 90, 26, L"0", true);
        markup.combo("Cb_RunPath", 154, 219, 106, 26); // 路径类型下拉先给一项，避免空框
        markup.edit("Ed_RunPath", 266, 219, 297, 26, L"");
        markup.button("Btn_Open", 569, 219, 75, 27, L"浏览(&O)");
        markup.edit("Ed_CmdLine", 154, 267, 298, 26, L"");
        markup.button("Btn_Save", 537, 330, 106, 27, L"添 加(&T)");
        markup.label("Lab_run", 87, 336, 444, 15, L"");

        DuiPageEvents events;
        events.ctx = state;
        events.onAction = [](void* ctx, const std::string& id) {
            if (id == "Btn_Save")
            {
                saveActionCb(ctx, id);
            }
            else
            {
                phaseActionCb(ctx, id);
            }
        };
        auto* host = new DuiXmlHost();
        if (!host->create(wnd, kTaskDialogWidth, kTaskDialogHeight, markup.xml(), events))
        {
            delete host;
            return -1;
        }
        state->host = host;

        // 初值回填
        fillCombo(
            host->find("Cb_Tasktype"),
            kTaskTypes,
            static_cast<int>(sizeof(kTaskTypes) / sizeof(kTaskTypes[0])),
            indexOf(kTaskTypes, state->draft.type)
        );
        fillCombo(
            host->find("Cb_RunMode"),
            kRunModes,
            static_cast<int>(sizeof(kRunModes) / sizeof(kRunModes[0])),
            indexOf(kRunModes, state->draft.windowStyle)
        );
        fillCombo(
            host->find("Cb_RunWait"),
            kRunWaits,
            static_cast<int>(sizeof(kRunWaits) / sizeof(kRunWaits[0])),
            indexOf(kRunWaits, state->draft.waitMode)
        );
        fillCombo(
            host->find("Cb_RunAfter"),
            kRunAfters,
            static_cast<int>(sizeof(kRunAfters) / sizeof(kRunAfters[0])),
            indexOf(kRunAfters, state->draft.cleanup)
        );
        duiComboAdd(host->find("Cb_RunPath"), kRunModes[0].text);
        duiComboSetIndex(host->find("Cb_RunPath"), 0);
        duiSetText(host->find("Sed_WaitTime"), std::to_wstring(state->draft.waitSeconds).c_str());
        duiSetText(host->find("Ed_RunPath"), toWideUtf8(state->draft.target));
        duiSetText(host->find("Ed_CmdLine"), toWideUtf8(state->draft.arguments));
        // 初值：阶段按钮选中草稿里的阶段
        for (int i = 0; i < 5; ++i)
        {
            if (state->draft.phase == kPhaseButtons[i].phase)
            {
                state->activePhase = i;
            }
        }
        for (int i = 0; i < 5; ++i)
        {
            duiButtonSetActive(
                host->find(("Btn_RunPlan" + std::to_string(i)).c_str()), i == state->activePhase
            );
        }
        duiFocus(host->find("Ed_RunPath"));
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
                duiClick(state->host->find("Btn_Save"));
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
    cls.lpfnWndProc = taskDialogProc;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"OSPTTaskDialog";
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
    RECT rect = {0, 0, kTaskDialogWidth, kTaskDialogHeight};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | (visible ? WS_VISIBLE : 0);
    ::AdjustWindowRectEx(&rect, style, FALSE, WS_EX_DLGMODALFRAME);
    return ::CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"OSPTTaskDialog",
        L"添加任务",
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

bool showTaskDialog(void* ownerHwnd, TaskDraft& draft)
{
    DialogState state;
    state.draft = draft;
    if (state.draft.phase.empty())
    {
        state.draft.phase = "postinstall"; // 默认「部署后」，与 SC 的常用路径一致
    }
    if (state.draft.cleanup.empty())
    {
        state.draft.cleanup = "keep";
    }

    HWND dialog = createDialog(ownerHwnd, &state, true, true);
    if (dialog == nullptr)
    {
        return false;
    }

    centerOn(dialog, static_cast<HWND>(ownerHwnd));
    ::EnableWindow(static_cast<HWND>(ownerHwnd), FALSE);
    MSG message = {};
    while (!state.closed && ::GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        if (message.message == WM_KEYDOWN && (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE) &&
            ::IsChild(dialog, message.hwnd) != FALSE)
        {
            ::SendMessageW(dialog, message.message, message.wParam, 0);
            continue;
        }
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    ::EnableWindow(static_cast<HWND>(ownerHwnd), TRUE);
    if (::IsWindow(static_cast<HWND>(ownerHwnd)) != FALSE)
    {
        ::SetActiveWindow(static_cast<HWND>(ownerHwnd));
    }

    if (state.confirmed)
    {
        draft = state.draft;
    }
    return state.confirmed;
}

bool smokeTaskDialog(void* ownerHwnd, std::string& detail)
{
    DialogState state;
    state.draft.type = "run";
    state.draft.windowStyle = "hidden";
    state.draft.waitMode = "wait";
    state.draft.cleanup = "keep";

    HWND dialog = createDialog(ownerHwnd, &state, false, false);
    if (dialog == nullptr)
    {
        detail = "创建 TTLMF 弹窗失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }
    DuiXmlHost* host = state.host;

    RECT client = {};
    ::GetClientRect(dialog, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width != kTaskDialogWidth || height != kTaskDialogHeight)
    {
        detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，期望 740x400";
        ::DestroyWindow(dialog);
        return false;
    }
    if (host == nullptr || host->find("Cb_Tasktype") == nullptr || host->find("Cb_RunMode") == nullptr ||
        host->find("Cb_RunWait") == nullptr || host->find("Sed_WaitTime") == nullptr ||
        host->find("Cb_RunAfter") == nullptr || host->find("Ed_RunPath") == nullptr ||
        host->find("Ed_CmdLine") == nullptr || host->find("Lab_run") == nullptr ||
        host->find("Btn_Save") == nullptr)
    {
        detail = "TTLMF 控件缺失";
        ::DestroyWindow(dialog);
        return false;
    }
    for (int i = 0; i < 5; ++i)
    {
        if (host->find(("Btn_RunPlan" + std::to_string(i)).c_str()) == nullptr)
        {
            detail = "阶段按钮 Btn_RunPlan" + std::to_string(i + 1) + " 缺失";
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 空路径点「添加」必须被拦下（图纸的 Lab_run 状态行给出原因）
    duiClick(host->find("Btn_Save"));
    if (state.confirmed)
    {
        detail = "空路径竟然通过了校验";
        ::DestroyWindow(dialog);
        return false;
    }
    if (fromWide(duiText(host->find("Lab_run"))).find("执行路径") == std::string::npos)
    {
        detail = "空路径时状态行没有给出原因：" + fromWide(duiText(host->find("Lab_run")));
        ::DestroyWindow(dialog);
        return false;
    }

    // 填上路径再点：应当确认，并把字段带出来
    duiSetText(host->find("Ed_RunPath"), L"C:\\Windows\\System32\\notepad.exe");
    duiSetText(host->find("Ed_CmdLine"), L"/quiet");
    duiClick(host->find("Btn_RunPlan2")); // 部署后
    duiClick(host->find("Btn_Save"));
    const bool confirmed = state.confirmed;
    // 状态是栈上的：必须在 smoke 返回前把窗口拆掉（回调里 post 的关闭消息不能在
    // state 析构之后再执行）
    ::DestroyWindow(dialog);
    if (!confirmed)
    {
        detail = "填好路径后仍未能确认";
        return false;
    }
    if (state.draft.target != "C:\\Windows\\System32\\notepad.exe" || state.draft.arguments != "/quiet" ||
        state.draft.phase != "postinstall")
    {
        detail = "确认后草稿不对：target=" + state.draft.target + " args=" + state.draft.arguments +
            " phase=" + state.draft.phase;
        return false;
    }

    detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) +
        "，空路径被拦下，填好后 phase/target/args 正确";
    return true;
}

} // namespace osp::ui
