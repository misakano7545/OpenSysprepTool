// duilib 原型：把「系统封装」一页（MlSkinTabSheet5）重排到 duilib 控件树上。
//
// 为什么做这一页：它是 SC 主窗体里控件最全的一页（单选/复选/编辑/组合框/
// 主色按钮/次按钮 + 分组框），能一次验证三件事：
//   1. duilib 的 float+pos 能不能按 DFM 绝对坐标摆位（ui_dfm_coords.inc 的值）
//   2. duilib 的控件树里能不能复用 skin.cpp 的 GDI 自绘画法（外观不走样）
//   3. 静态库编入 duilib（MIT）+ /MT + Win7 目标下能否正常渲染
//
// 原型边界：交互（点击写回 config、下拉展开、输入落盘）不接，状态取
// config::Config 的默认值（与 sysprepPage() 建出的页面一致）。

// duilib 的 UITreeView.h 里有 `using namespace std;`，在 C++17 起 std::byte
// 会与 Windows 的 byte 冲突（GdiplusPath.h 里用到 byte）。关掉 std::byte 即可。
// 必须放在任何 STL 头之前。
#define _HAS_STD_BYTE 0

#include "dui_sysprep.hpp"

#include <windows.h>

#pragma warning(push, 0)
#include "UIlib.h"
#pragma warning(pop)

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "core/version.hpp"
#include "core/win7.hpp"
#include "skin.hpp"

namespace osp::ui {
namespace {

using namespace DuiLib;

constexpr int kWindowWidth = 800;
constexpr int kWindowHeight = 540;
constexpr int kPageTop = 107; // Page_mf 在整窗里的 y（SC 实测）

std::wstring utf8ToWide(const std::string& text)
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

// ---------------------------------------------------------------- 自定义控件
//
// 每个控件只覆盖 DoPaint：用 skin.cpp 的那套 GDI 画法画自己，事件/状态仍由
// duilib 负责（COptionUI 的 group 单选、CCheckBoxUI 的勾选、CButtonUI 的点击）。
// 这样原型的外观与现版原生控件窗口逐像素一致，迁移不改变观感。

class CScShellUI : public CContainerUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScShell";
    }
    bool DoPaint(HDC dc, const RECT& rcPaint, CControlUI* stopControl) override
    {
        const RECT box = {0, 0, m_rcItem.right - m_rcItem.left, m_rcItem.bottom - m_rcItem.top};
        skin::fillPageBackground(dc, box, 0);
        skin::drawLine(dc, box.left, 506, box.right - 1, 506, RGB(0xE3, 0xE3, 0xE3));
        const RECT brand = {622, 50, 792, 90};
        skin::paintBrand(dc, brand, L"OpenSysprepTool", L"sysprep tool");
        const RECT badge = {16, 517, 30, 531};
        skin::paintFooterBadge(dc, badge);
        return CContainerUI::DoPaint(dc, rcPaint, stopControl);
    }
};

class CScGroupUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScGroup";
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintGroupBox(dc, m_rcItem, std::wstring(m_sText.GetData()), RGB(0xFF, 0xFF, 0xFF));
        return true;
    }
};

class CScLabelUI : public CLabelUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScLabel";
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (_tcsicmp(name, L"salign") == 0)
        {
            m_align = _wtoi(value);
            return;
        }
        CLabelUI::SetAttribute(name, value);
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintLabel(
            dc, m_rcItem, std::wstring(m_sText.GetData()), m_align, skin::palette().text, nullptr, 2
        );
        return true;
    }

private:
    int m_align = 0;
};

class CScNavUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScNav";
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (_tcsicmp(name, L"glyph") == 0)
        {
            m_glyph = _wtoi(value);
            return;
        }
        if (_tcsicmp(name, L"active") == 0)
        {
            m_active = _tcsicmp(value, L"true") == 0;
            return;
        }
        CControlUI::SetAttribute(name, value);
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintNavItem(dc, m_rcItem, std::wstring(m_sText.GetData()), m_glyph, m_active, false);
        return true;
    }

private:
    int m_glyph = 0;
    bool m_active = false;
};

class CScButtonUI : public CButtonUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScButton";
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (_tcsicmp(name, L"primary") == 0)
        {
            m_primary = _tcsicmp(value, L"true") == 0;
            return;
        }
        if (_tcsicmp(name, L"radius") == 0)
        {
            m_radius = _wtoi(value);
            return;
        }
        CButtonUI::SetAttribute(name, value);
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const bool pressed = (m_uButtonState & UISTATE_PUSHED) != 0;
        const bool focused = (m_uButtonState & UISTATE_FOCUSED) != 0;
        skin::paintButton(
            dc, m_rcItem, std::wstring(m_sText.GetData()), pressed, focused, m_primary, m_radius
        );
        return true;
    }

private:
    bool m_primary = false;
    int m_radius = 0;
};

class CScOptionUI : public COptionUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScOption";
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintRadio(dc, m_rcItem, std::wstring(m_sText.GetData()), IsSelected(), IsEnabled());
        return true;
    }
};

class CScCheckUI : public CCheckBoxUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScCheck";
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintCheck(dc, m_rcItem, std::wstring(m_sText.GetData()), GetCheck(), IsEnabled());
        return true;
    }
};

class CScEditUI : public CEditUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScEdit";
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        // CEditUI 构造时把底色设成 0xFFFFFFFF，基类 DoPaint 会先拿它整块填掉
        // （实测直接调基类会把边框擦成白的）。所以自己铺底(247,248,249) + 1px 边
        // (171,189,198)，再调 PaintText 画值（PaintText 不填背景）。
        skin::fillRoundRect(dc, m_rcItem, 0, skin::kEditBackColor, skin::kEditFrameColor);
        CEditUI::PaintText(dc);
        return true;
    }
};

class CScComboUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return L"ScCombo";
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        // 原型只画闭合态：白底 1px 边 (171,189,198) + 文字 + 右侧下拉三角。
        skin::fillRoundRect(dc, m_rcItem, 0, RGB(0xFF, 0xFF, 0xFF), skin::kEditFrameColor);
        RECT textBox = {m_rcItem.left + 5, m_rcItem.top, m_rcItem.right - 18, m_rcItem.bottom};
        skin::drawText(dc, textBox, std::wstring(m_sText.GetData()), skin::uiFont(), skin::palette().text, 0);
        const int cx = m_rcItem.right - 11;
        const int cy = (m_rcItem.top + m_rcItem.bottom) / 2;
        POINT arrow[3] = {{cx - 4, cy - 2}, {cx + 4, cy - 2}, {cx, cy + 3}};
        HBRUSH brush = ::CreateSolidBrush(skin::palette().text);
        HGDIOBJ oldBrush = ::SelectObject(dc, brush);
        HGDIOBJ oldPen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        ::Polygon(dc, arrow, 3);
        ::SelectObject(dc, oldPen);
        ::SelectObject(dc, oldBrush);
        ::DeleteObject(brush);
        return true;
    }
};

// 「系统封装」页的 XML：坐标 = DFM 坐标，y 加 kPageTop（页面在整窗里的原点）。
// 组内控件 y 再加 15px 标题带（docs/SC行为对照.md §10.2）。
std::wstring buildSysprepXml()
{
    // CMarkup 只认双引号属性（Core/UIMarkup.cpp 的 _ParseAttributes 固定找 '"'），\n    // 单引号会整段解析失败 → WindowImplBase 弹「加载资源文件失败」。所以这里写双引号。
    // 每个控件都要 float="true"：否则 CContainerUI 按行排，非 float 子控件拿到整块
    // 客户区矩形（主色按钮会把几乎整窗填成蓝的）。
    // pos 是 duilib 的「左,上,右,下」矩形（不是 x,y,w,h——给成 w,h 时非 float 的
    // 控件宽高会算成负数而被丢掉）。数值 = DFM 的 (x,y,x+w,y+h)，y 另加 kPageTop
    // （页面在整窗里的原点，组内控件再加 15px 标题带，见 docs/SC行为对照.md §10.2）。
    std::wstring xml;
    xml.reserve(8192);
    xml += L"<Window>";
    xml += L"<Font id=\"0\" name=\"SimSun\" size=\"9\" default=\"true\"/>";
    xml += L"<ScShell name=\"shell\">";

    // ---- 顶栏：5 个导航块 + 右上 4 枚窗口按钮（SC 实测 100x78 @ y=23、32x26 @ y=0）
    xml += L"<ScNav name=\"Btn_sys\" float=\"true\" pos=\"16,23,116,101\" glyph=\"0\" text=\"当前系统\"/>";
    xml += L"<ScNav name=\"Btn_Targetsys\" float=\"true\" pos=\"122,23,222,101\" glyph=\"1\" "
           L"text=\"目标系统\"/>";
    xml += L"<ScNav name=\"Btn_Task\" float=\"true\" pos=\"228,23,328,101\" glyph=\"2\" text=\"计划任务\"/>";
    xml +=
        L"<ScNav name=\"Btn_deploy\" float=\"true\" pos=\"334,23,434,101\" glyph=\"3\" text=\"部署过程\"/>";
    xml += L"<ScNav name=\"Btn_prep\" float=\"true\" pos=\"440,23,540,101\" glyph=\"4\" text=\"系统封装\" "
           L"active=\"true\"/>";
    xml += L"<ScNav name=\"WinUser\" float=\"true\" pos=\"669,0,701,26\" glyph=\"5\"/>";
    xml += L"<ScNav name=\"WinMenu\" float=\"true\" pos=\"702,0,734,26\" glyph=\"6\"/>";
    xml += L"<ScNav name=\"WinMin\" float=\"true\" pos=\"735,0,767,26\" glyph=\"7\"/>";
    xml += L"<ScNav name=\"WinClose\" float=\"true\" pos=\"768,0,800,26\" glyph=\"8\"/>";

    // ---- 封装方式：Gb_Sysprep_Type (40,20,725,53)
    xml += L"<ScGroup name=\"Gb_Sysprep_Type\" float=\"true\" pos=\"40,127,765,180\" text=\"封装方式\"/>";
    xml += L"<ScOption name=\"Rb_Sysprep_Type1\" float=\"true\" pos=\"43,154,373,171\" group=\"mode\" "
           L"selected=\"true\" "
           L"text=\"系统封装传统方式[普通用户]\"/>";

    // ---- 设备类：Gb_Sysprep_Runset (40,79,725,53)
    xml += L"<ScGroup name=\"Gb_Sysprep_Runset\" float=\"true\" pos=\"40,186,765,239\" text=\"设备类\"/>";
    xml += L"<ScCheck name=\"Cb_Uninstalldriver\" float=\"true\" pos=\"43,213,233,230\" "
           L"text=\"卸载本机设备驱动\"/>";
    xml += L"<ScCheck name=\"Cb_LoadSrsDrv\" float=\"true\" pos=\"250,213,448,230\" "
           L"text=\"加载SRS磁盘控制器驱动\"/>";
    xml += L"<ScCheck name=\"Cb_Createnewsid\" float=\"true\" pos=\"467,213,753,230\" "
           L"text=\"在目标计算机系统中生成全新的安全标识符\" selected=\"true\"/>";

    // ---- 系统类：Gb_Sysprep_Sysset (40,138,725,53)
    xml += L"<ScGroup name=\"Gb_Sysprep_Sysset\" float=\"true\" pos=\"40,245,765,298\" text=\"系统类\"/>";
    xml += L"<ScCheck name=\"Cb_Cutdesktopfile\" float=\"true\" pos=\"43,272,233,289\" "
           L"text=\"转移桌面文件到所有用户\"/>";
    xml += L"<ScCheck name=\"Cb_Cleanjunkfiles\" float=\"true\" pos=\"250,272,440,289\" "
           L"text=\"封装后清理系统垃圾文件\"/>";
    xml += L"<ScCheck name=\"Cb_Dllcache\" float=\"true\" pos=\"467,272,753,289\" "
           L"text=\"清理DLLcache目录并在部署时还原(减少体积)\"/>";

    // ---- 网络类：Gb_Sysprep_Netset (40,197,725,53)
    xml += L"<ScGroup name=\"Gb_Sysprep_Netset\" float=\"true\" pos=\"40,304,765,357\" text=\"网络类\"/>";
    xml += L"<ScOption name=\"Rb_WorkGroup\" float=\"true\" pos=\"43,333,108,350\" group=\"net\" "
           L"selected=\"true\" text=\"工作组\"/>";
    xml += L"<ScEdit name=\"Ed_WorkGroup\" float=\"true\" pos=\"110,328,185,354\" text=\"\" "
           L"textpadding=\"4,2,4,2\" font=\"0\" "
           L"nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"/>";
    xml += L"<ScOption name=\"Rb_Domain\" float=\"true\" pos=\"209,333,276,350\" group=\"net\" "
           L"text=\"加入域\"/>";
    xml += L"<ScEdit name=\"Ed_Domain_name\" float=\"true\" pos=\"278,328,375,354\" text=\"\" "
           L"textpadding=\"4,2,4,2\" font=\"0\" "
           L"nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"/>";
    xml += L"<ScLabel name=\"Lab_Domain_user\" float=\"true\" pos=\"392,333,456,353\" text=\"域用户：\"/>";
    xml += L"<ScEdit name=\"Ed_Domain_user\" float=\"true\" pos=\"458,328,555,354\" text=\"\" "
           L"textpadding=\"4,2,4,2\" font=\"0\" "
           L"nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"/>";
    xml += L"<ScLabel name=\"Lab_Domain_pw\" float=\"true\" pos=\"574,333,650,353\" text=\"用户密码：\"/>";
    xml += L"<ScEdit name=\"Ed_Domain_pw\" float=\"true\" pos=\"656,328,753,354\" text=\"\" "
           L"textpadding=\"4,2,4,2\" font=\"0\" "
           L"nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"/>";

    // ---- 服务器类：Gb_Sysprep_Ser (40,256,725,53)
    xml += L"<ScGroup name=\"Gb_Sysprep_Ser\" float=\"true\" pos=\"40,363,765,416\" text=\"服务器类\"/>";
    xml += L"<ScOption name=\"Rb_EveryOne\" float=\"true\" pos=\"43,390,161,407\" group=\"ser\" "
           L"selected=\"true\" text=\"每设备或每用户\"/>";
    xml += L"<ScOption name=\"Rb_EverySer\" float=\"true\" pos=\"178,390,328,407\" group=\"ser\" "
           L"text=\"每服务器,同时连接数：\"/>";
    xml += L"<ScEdit name=\"Se_Serconut\" float=\"true\" pos=\"334,381,417,407\" text=\"5\" "
           L"textpadding=\"4,2,4,2\" font=\"0\" "
           L"nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"/>";

    // ---- 页面直属控件（MlSkinTabSheet5，无分组框）
    xml +=
        L"<ScLabel name=\"Lab_AfterSysprep\" float=\"true\" pos=\"359,459,476,479\" text=\"封装后处理:\"/>";
    xml +=
        L"<ScCombo name=\"Cb_AfterSysprep\" float=\"true\" pos=\"482,454,636,480\" text=\"停留在当前界面\"/>";
    xml += L"<ScButton name=\"Btn_Syspreprun\" float=\"true\" pos=\"655,449,765,485\" primary=\"true\" "
           L"text=\"开始封装(&R)\"/>";
    xml += L"<ScButton name=\"Btn_Sysprepaset\" float=\"true\" pos=\"40,449,150,485\" primary=\"true\" "
           L"radius=\"4\" text=\"高级设置(&A)\"/>";

    // ---- 页脚两行（SC 实测 482x16 @ 36,516 与 268x16 @ 524,516）
    xml += L"<ScLabel name=\"Lab_Version\" float=\"true\" pos=\"36,516,518,532\" text=\"版本:" +
        utf8ToWide(std::string(versionString())) + L" [Windows x64 桌面环境]\"/>";
    xml += L"<ScLabel name=\"Lab_Copyright\" float=\"true\" pos=\"524,516,792,532\" salign=\"1\" "
           L"text=\"Copyright © OpenSysprepTool   GPL-3.0\"/>";

    xml += L"</ScShell></Window>";
    return xml;
}

class CDuiSysprepWindow : public WindowImplBase
{
public:
    explicit CDuiSysprepWindow(std::wstring xml) : m_xml(std::move(xml))
    {}

    CControlUI* CreateControl(LPCTSTR pstrClass) override
    {
        if (_tcsicmp(pstrClass, L"ScShell") == 0)
        {
            return new CScShellUI();
        }
        if (_tcsicmp(pstrClass, L"ScGroup") == 0)
        {
            return new CScGroupUI();
        }
        if (_tcsicmp(pstrClass, L"ScLabel") == 0)
        {
            return new CScLabelUI();
        }
        if (_tcsicmp(pstrClass, L"ScNav") == 0)
        {
            return new CScNavUI();
        }
        if (_tcsicmp(pstrClass, L"ScButton") == 0)
        {
            return new CScButtonUI();
        }
        if (_tcsicmp(pstrClass, L"ScOption") == 0)
        {
            return new CScOptionUI();
        }
        if (_tcsicmp(pstrClass, L"ScCheck") == 0)
        {
            return new CScCheckUI();
        }
        if (_tcsicmp(pstrClass, L"ScEdit") == 0)
        {
            return new CScEditUI();
        }
        if (_tcsicmp(pstrClass, L"ScCombo") == 0)
        {
            return new CScComboUI();
        }
        return nullptr;
    }

    void OnClick(TNotifyUI& msg) override
    {
        // 原型只接「关窗」：别的按钮点了不做配置写回（迁移时再接 handleAction）
        if (msg.pSender != nullptr && msg.pSender->GetName() == _T("WinClose"))
        {
            Close();
            return;
        }
        WindowImplBase::OnClick(msg);
    }

    LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL& handled) override
    {
        handled = FALSE;
        ::PostQuitMessage(0);
        return 0;
    }

protected:
    CDuiString GetSkinFolder() override
    {
        return CDuiString(_T(""));
    }
    CDuiString GetSkinFile() override
    {
        return CDuiString(m_xml.c_str());
    }
    LPCTSTR GetWindowClassName() const override
    {
        return _T("OSPTDuiSysprep");
    }

private:
    std::wstring m_xml;
};

// 往内存 DIB 里 WM_PRINTCLIENT 一下，再写 24 位 BMP（与 ui_frame 的存图格式一致：
// 正 biHeight 自下而上、每行 4 字节对齐）。
bool captureClientToBmp(HWND window, const std::string& path)
{
    RECT client = {};
    ::GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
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
        if (memory != nullptr)
        {
            ::DeleteDC(memory);
        }
        return false;
    }

    const HGDIOBJ old = ::SelectObject(memory, bitmap);
    // 先铺洋红：凡是残留洋红的地方就是没画到的
    RECT all = {0, 0, width, height};
    HBRUSH probe = ::CreateSolidBrush(RGB(255, 0, 255));
    ::FillRect(memory, &all, probe);
    ::DeleteObject(probe);

    ::SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(memory), PRF_CLIENT | PRF_CHILDREN);

    const int srcStride = width * 4;
    const int rowBytes = (width * 3 + 3) & ~3;
    std::vector<unsigned char> rows(static_cast<std::size_t>(rowBytes) * height, 0);
    const unsigned char* src = static_cast<const unsigned char*>(pixels);
    for (int y = 0; y < height; ++y)
    {
        // DIB 自上而下（biHeight = -height），BMP 文件头写正 biHeight 时自下而上
        const unsigned char* line = src + static_cast<std::size_t>(height - 1 - y) * srcStride;
        unsigned char* out = rows.data() + static_cast<std::size_t>(y) * rowBytes;
        for (int x = 0; x < width; ++x)
        {
            out[x * 3 + 0] = line[x * 4 + 0];
            out[x * 3 + 1] = line[x * 4 + 1];
            out[x * 3 + 2] = line[x * 4 + 2];
        }
    }

    ::SelectObject(memory, old);
    ::DeleteObject(bitmap);
    ::DeleteDC(memory);

    BITMAPFILEHEADER header = {};
    BITMAPINFOHEADER bmpInfo = info.bmiHeader;
    bmpInfo.biBitCount = 24;
    bmpInfo.biHeight = height; // 正数 = 自下而上，与 rows 的排法一致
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

void pumpMessages(int rounds)
{
    for (int i = 0; i < rounds; ++i)
    {
        MSG msg = {};
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE) != 0)
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        ::Sleep(10);
    }
}

} // namespace

int captureDuiSysprepPrototype(const std::string& bmpPath)
{
    CPaintManagerUI::SetInstance(::GetModuleHandleW(nullptr));
    CDuiSysprepWindow window(buildSysprepXml());
    RECT rect = {0, 0, kWindowWidth, kWindowHeight};
    // WS_POPUP：没有系统标题栏（WindowImplBase 自己也是这个前提）
    HWND hwnd = window.Create(
        nullptr, L"OpenSysprepTool", WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW, rect, nullptr
    );
    if (hwnd == nullptr)
    {
        std::fprintf(stderr, "duilib 原型窗口创建失败\n");
        return 3;
    }
    ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    pumpMessages(6);

    const bool ok = captureClientToBmp(hwnd, bmpPath);
    if (!ok)
    {
        std::fprintf(stderr, "duilib 原型截图写出失败：%s\n", bmpPath.c_str());
    }
    else
    {
        std::printf("duilib 原型截图 %s (%dx%d，系统封装页)\n", bmpPath.c_str(), kWindowWidth, kWindowHeight);
    }
    ::DestroyWindow(hwnd);
    pumpMessages(2);
    return ok ? 0 : 1;
}

int runDuiSysprepPrototype()
{
    CPaintManagerUI::SetInstance(::GetModuleHandleW(nullptr));
    CDuiSysprepWindow window(buildSysprepXml());
    RECT rect = {0, 0, kWindowWidth, kWindowHeight};
    HWND hwnd = window.Create(
        nullptr,
        L"OpenSysprepTool（duilib 原型 · 系统封装）",
        WS_POPUP | WS_CLIPCHILDREN,
        WS_EX_APPWINDOW,
        rect,
        nullptr
    );
    if (hwnd == nullptr)
    {
        return 3;
    }
    window.CenterWindow();
    ::ShowWindow(hwnd, SW_SHOW);
    CPaintManagerUI::MessageLoop();
    return 0;
}

} // namespace osp::ui
