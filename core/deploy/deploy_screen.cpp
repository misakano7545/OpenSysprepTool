#include "core/deploy.hpp"

#include <windows.h>

#include <string>

#include "core/dism.hpp"
#include "core/win7.hpp"

namespace osp::deploy {

namespace {

std::string displayCodeText(LONG code)
{
    switch (code)
    {
    case DISP_CHANGE_SUCCESSFUL:
        return "成功";
    case DISP_CHANGE_RESTART:
        return "成功，但需要重启才真正生效（DISP_CHANGE_RESTART）";
    case DISP_CHANGE_BADMODE:
        return "显示器不支持该模式（DISP_CHANGE_BADMODE）";
    case DISP_CHANGE_NOTUPDATED:
        return "无法写入注册表（DISP_CHANGE_NOTUPDATED）";
    case DISP_CHANGE_BADFLAGS:
        return "参数标志无效（DISP_CHANGE_BADFLAGS）";
    case DISP_CHANGE_FAILED:
        return "显示驱动拒绝该模式（DISP_CHANGE_FAILED）";
    case DISP_CHANGE_BADPARAM:
        return "参数组合非法（DISP_CHANGE_BADPARAM）";
    default:
        return "未知返回码 " + std::to_string(code);
    }
}

bool enableShutdownPrivilege(std::string& error)
{
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token) == 0)
    {
        error = "OpenProcessToken 失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }
    LUID luid = {};
    if (::LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &luid) == 0)
    {
        error =
            "LookupPrivilegeValue(SE_SHUTDOWN_NAME) 失败，GetLastError=" + std::to_string(::GetLastError());
        ::CloseHandle(token);
        return false;
    }
    TOKEN_PRIVILEGES privileges = {};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Luid = luid;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ::AdjustTokenPrivileges(token, FALSE, &privileges, sizeof(privileges), nullptr, nullptr);
    const DWORD adjustError = ::GetLastError();
    ::CloseHandle(token);
    if (adjustError != ERROR_SUCCESS)
    {
        error = "启用关机特权失败，GetLastError=" + std::to_string(adjustError);
        return false;
    }
    return true;
}

} // namespace

bool currentResolution(int& width, int& height)
{
    width = 0;
    height = 0;
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (::EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) == 0)
    {
        return false;
    }
    width = static_cast<int>(mode.dmPelsWidth);
    height = static_cast<int>(mode.dmPelsHeight);
    return width > 0 && height > 0;
}

bool applyResolution(int width, int height, DisplayChange& change, std::string& error)
{
    change = DisplayChange{};
    error.clear();

    // 0 表示「不改」，调用方不该走到这里；真走到了就当没配置，不是错误
    if (width <= 0 && height <= 0)
    {
        return true;
    }
    if (width <= 0 || height <= 0)
    {
        error = "部署分辨率必须同时给出宽和高";
        return false;
    }

    int currentX = 0;
    int currentY = 0;
    if (!currentResolution(currentX, currentY))
    {
        error = "读不到当前显示模式（EnumDisplaySettings 失败）";
        return false;
    }
    change.previousX = currentX;
    change.previousY = currentY;

    if (currentX == width && currentY == height)
    {
        change.applied = true;
        change.currentX = currentX;
        change.currentY = currentY;
        return true;
    }

    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    mode.dmPelsWidth = static_cast<DWORD>(width);
    mode.dmPelsHeight = static_cast<DWORD>(height);
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;

    const LONG code = ::ChangeDisplaySettingsExW(nullptr, &mode, nullptr, CDS_UPDATEREGISTRY, nullptr);
    if (code != DISP_CHANGE_SUCCESSFUL && code != DISP_CHANGE_RESTART)
    {
        error = "设置 " + std::to_string(width) + "x" + std::to_string(height) + " 失败：" +
            displayCodeText(code);
        return false;
    }

    // 不信返回码，回读一次：某些驱动会「接受」但不真的切换
    int actualX = 0;
    int actualY = 0;
    if (!currentResolution(actualX, actualY))
    {
        error = "设置后读不到显示模式";
        return false;
    }
    change.applied = true;
    change.currentX = actualX;
    change.currentY = actualY;
    if (actualX != width || actualY != height)
    {
        error = "设置后回读为 " + std::to_string(actualX) + "x" + std::to_string(actualY) + "，与目标不一致";
        return false;
    }
    return true;
}

bool restoreResolution(const DisplayChange& change, std::string& error)
{
    error.clear();
    if (!change.applied || change.previousX <= 0 || change.previousY <= 0)
    {
        return true;
    }
    if (change.previousX == change.currentX && change.previousY == change.currentY)
    {
        return true;
    }
    DisplayChange ignored;
    return applyResolution(change.previousX, change.previousY, ignored, error);
}

bool requestRestart(bool silent, int delaySeconds, std::string& error)
{
    error.clear();
    if (!enableShutdownPrivilege(error))
    {
        return false;
    }

    // InitiateSystemShutdownExW 的第二个参数是 LPWSTR（非 const），必须给可写缓冲
    wchar_t message[] = L"OpenSysprepTool 部署已完成，计算机即将重启";
    const DWORD timeout = silent ? 0u : static_cast<DWORD>(delaySeconds < 0 ? 0 : delaySeconds);
    const DWORD reason =
        SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_INSTALLATION | SHTDN_REASON_FLAG_PLANNED;
    // bForceAppsClosed：静默重启必须强制关掉挡路的程序 —— 否则一个「是否保存」的对话框
    // 就能把无人值守的部署卡在重启前（SC 为此专门写了 ScClosebox.exe 去关那个框）。
    // 倒计时模式保持 FALSE：那是给用户留的取消机会，不该替他强杀程序。
    const BOOL forceApps = silent ? TRUE : FALSE;
    if (::InitiateSystemShutdownExW(nullptr, message, timeout, forceApps, TRUE, reason) == 0)
    {
        error = "InitiateSystemShutdownExW 失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }
    return true;
}

} // namespace osp::deploy
