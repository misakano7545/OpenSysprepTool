// duilib 页面宿主：Page 模型 → duilib 控件树。
//
// 为什么把页面渲染收进 duilib：此前「系统封装」页有一个 duilib 原型，其余六页 +
// 运行/完成页是原生控件各写一遍 —— 两套渲染路径、两套交互代码，改一处要改两边。
// 这里只留一条路：ui_pages.cpp 仍然描述版面（DFM 坐标的 Field/Group），
// 本文件把 Group/Field 翻译成 duilib 控件树，交互回传给调用方写回模型，
// skin.cpp 继续负责所有绘制（Sc* 控件只覆盖 DoPaint）。
//
// 画法直接复用 skin.cpp（paintLabel / paintButton / paintCheck / paintRadio /
// paintGroupBox / paintProgress ...），所以观感与原版逐像素一致。

// duilib 的 UITreeView.h 里有 `using namespace std;`，C++17 起 std::byte 会与
// Windows 的 byte 冲突。必须在任何 STL 头之前关掉 std::byte。
#define _HAS_STD_BYTE 0

#include "dui_page.hpp"

#include <cmath>

#include <windows.h>

#pragma warning(push, 0)
#include "UIlib.h"
#pragma warning(pop)

#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "skin.hpp"

namespace osp::ui {
namespace {

using namespace DuiLib;

constexpr int kGroupCaptionBand = 15; // 组内控件的 DFM Top 相对分组框标题带下沿（见 ui_frame 同名常量）
constexpr int kSpinTimerId = 0x5D;    // 运行页转圈动画
constexpr int kSpinStep = 24;

std::wstring toWide(const std::string& text)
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

std::string toUtf8(const std::wstring& text)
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

// duilib 的 CMarkup 认识 &amp; / &lt; / &gt; / &quot; / &apos; 这几个实体（_ParseMetaChar），
// 裸的 & 或半角双引号会把属性解析搞崩（实测整页控件全丢），所以文本一律转义。
std::wstring xmlValue(const std::wstring& text)
{
    std::wstring out;
    out.reserve(text.size() + 8);
    for (wchar_t ch : text)
    {
        switch (ch)
        {
        case L'&':
            out += L"&amp;";
            break;
        case L'<':
            out += L"&lt;";
            break;
        case L'>':
            out += L"&gt;";
            break;
        case L'"':
            out += L"&quot;";
            break;
        case L'\n':
        case L'\r':
        case L'\t':
            out += L' ';
            break;
        default:
            out += ch;
            break;
        }
    }
    return out;
}

std::wstring attr(const std::string& text)
{
    return xmlValue(toWide(text));
}

// 页面窗口客户区在整窗客户区里的 y（分组框的渐隐线要按行取背景色）
int pageTopY(CControlUI* control)
{
    CPaintManagerUI* manager = control == nullptr ? nullptr : control->GetManager();
    HWND host = manager == nullptr ? nullptr : manager->GetPaintWindow();
    return host == nullptr ? 0 : skin::windowYOf(host);
}

// 分组框标题右侧那条渐隐细线的终点色：主窗页面里取整窗过渡带上的那一行；
// 对话框（ScDialog 铺的是纯白页面底）里恒为 pageBg —— 否则会取到主窗顶栏的蓝。
COLORREF groupFadeColor(CControlUI* control, int offsetY)
{
    CControlUI* parent = control == nullptr ? nullptr : control->GetParent();
    if (parent != nullptr && std::wstring(parent->GetClass()) == L"ScDialog")
    {
        return skin::palette().pageBg;
    }
    return skin::pageBackgroundAt(pageTopY(control) + offsetY);
}

// ---------------------------------------------------------------- 控件
//
// 每个控件只覆盖 DoPaint（画自己，转调 skin.cpp）+ 少量 SetAttribute。
// 点击/勾选/下拉的状态与通知仍由 duilib 的基类负责（CButtonUI / COptionUI /
// CCheckBoxUI / CEditUI / CComboUI），主窗体通过 Notify 收到。

class CScGroupUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScGroup");
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintGroupBox(
            dc, m_rcItem, std::wstring(m_sText.GetData()), groupFadeColor(this, m_rcItem.top + 6)
        );
        return true;
    }
};

// Pan_Line 那一类「分组」在图纸里其实是两栏之间的 1px 分隔线
class CScLineUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScLine");
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::drawLine(
            dc, m_rcItem.left, m_rcItem.top, m_rcItem.left, m_rcItem.bottom - 1, skin::palette().separator
        );
        return true;
    }
};

// 外壳根容器（铺满整个客户区）：先画外壳底色（顶栏蓝带 + 过渡带 + 页脚分隔线 +
// 品牌区 + 页脚徽标），再把导航项 / 窗口按钮 / 页脚标签当子控件画上去。
class CScShellUI : public CContainerUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScShell");
    }
    bool DoPaint(HDC dc, const RECT& rcPaint, CControlUI* stop) override
    {
        skin::paintShellBackground(dc, m_rcItem);
        return CContainerUI::DoPaint(dc, rcPaint, stop);
    }
};

// 外壳上的导航项（glyph 0..4）与顶栏窗口按钮（glyph 5..8）：点击语义沿用 CButtonUI，
// 画面走 skin::paintNavItem（与原生外壳版同一份画法）。
class CScNavUI : public CButtonUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScNav");
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (::_tcsicmp(name, _T("glyph")) == 0)
        {
            m_glyph = ::_ttoi(value);
            return;
        }
        if (::_tcsicmp(name, _T("active")) == 0)
        {
            m_active = ::_tcsicmp(value, _T("true")) == 0;
            return;
        }
        CButtonUI::SetAttribute(name, value);
    }
    void SetActive(bool active)
    {
        if (m_active != active)
        {
            m_active = active;
            Invalidate();
        }
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const bool hot = (m_uButtonState & UISTATE_HOT) != 0;
        skin::paintNavItem(dc, m_rcItem, std::wstring(m_sText.GetData()), m_glyph, m_active, hot);
        return true;
    }

private:
    int m_glyph = 0;
    bool m_active = false;
};

// 对话框页签头（TMFFUN）：选中 = 白底 + 顶边主色条；未选中 = 浅灰蓝底 + 细边
class CScTabUI : public CButtonUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScTab");
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (::_tcsicmp(name, _T("active")) == 0)
        {
            m_active = ::_tcsicmp(value, _T("true")) == 0;
            return;
        }
        CButtonUI::SetAttribute(name, value);
    }
    void SetActive(bool active)
    {
        if (m_active != active)
        {
            m_active = active;
            Invalidate();
        }
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const skin::Palette& p = skin::palette();
        if (m_active)
        {
            skin::fillRoundRect(dc, m_rcItem, 0, p.pageBg, p.controlBorder);
            if (m_rcItem.right - m_rcItem.left > 2)
            {
                RECT bar = {m_rcItem.left + 1, m_rcItem.top + 1, m_rcItem.right - 1, m_rcItem.top + 3};
                HBRUSH brush = ::CreateSolidBrush(p.accent);
                ::FillRect(dc, &bar, brush);
                ::DeleteObject(brush);
            }
        }
        else
        {
            skin::fillRoundRect(dc, m_rcItem, 0, RGB(0xEE, 0xF2, 0xF8), p.controlLine);
        }
        skin::drawText(
            dc,
            m_rcItem,
            std::wstring(m_sText.GetData()),
            m_active ? skin::boldFont() : skin::uiFont(),
            m_active ? p.text : p.textDim,
            2
        );
        return true;
    }

private:
    bool m_active = false;
};

// 对话框内容区根容器：白底（与页面同一份 pageBg），子控件按 DFM 客户区坐标铺开
class CScDialogUI : public CContainerUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScDialog");
    }
    bool DoPaint(HDC dc, const RECT& rcPaint, CControlUI* stop) override
    {
        HBRUSH brush = ::CreateSolidBrush(skin::palette().pageBg);
        ::FillRect(dc, &m_rcItem, brush);
        ::DeleteObject(brush);
        return CContainerUI::DoPaint(dc, rcPaint, stop);
    }
};

class CScLabelUI : public CLabelUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScLabel");
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (::_tcsicmp(name, _T("salign")) == 0)
        {
            m_align = ::_ttoi(value);
            return;
        }
        if (::_tcsicmp(name, _T("heading")) == 0)
        {
            m_heading = ::_tcsicmp(value, _T("true")) == 0;
            return;
        }
        if (::_tcsicmp(name, _T("action")) == 0)
        {
            m_action = value;
            return;
        }
        if (::_tcsicmp(name, _T("wrap")) == 0)
        {
            m_wrap = ::_tcsicmp(value, _T("true")) == 0;
            return;
        }
        CLabelUI::SetAttribute(name, value);
    }
    void DoEvent(TEventUI& event) override
    {
        // 可点标签（SC 的「重新扫描」就是一枚标签）：与原生 SS_NOTIFY 一样发点击
        if (!m_action.IsEmpty() && IsEnabled() && event.Type == UIEVENT_BUTTONUP)
        {
            if (m_pManager != nullptr)
            {
                m_pManager->SendNotify(this, DUI_MSGTYPE_CLICK);
            }
            return;
        }
        CLabelUI::DoEvent(event);
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const std::wstring text(m_sText.GetData());
        if (m_wrap)
        {
            RECT box = m_rcItem;
            ::SetBkMode(dc, TRANSPARENT);
            ::SetTextColor(dc, IsEnabled() ? skin::palette().text : RGB(0xD1, 0xD1, 0xD1));
            HGDIOBJ old = ::SelectObject(dc, skin::uiFont());
            ::DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &box, DT_LEFT | DT_WORDBREAK);
            ::SelectObject(dc, old);
            return true;
        }
        skin::paintLabel(
            dc,
            m_rcItem,
            text,
            m_align,
            IsEnabled() ? skin::palette().text : RGB(0xD1, 0xD1, 0xD1),
            m_heading ? skin::headingFont() : nullptr,
            m_heading ? 0 : 2
        );
        return true;
    }

private:
    int m_align = 0;
    bool m_heading = false;
    bool m_wrap = false;
    CDuiString m_action;
};

class CScButtonUI : public CButtonUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScButton");
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (::_tcsicmp(name, _T("primary")) == 0)
        {
            m_primary = ::_tcsicmp(value, _T("true")) == 0;
            return;
        }
        if (::_tcsicmp(name, _T("radius")) == 0)
        {
            m_radius = ::_ttoi(value);
            return;
        }
        if (::_tcsicmp(name, _T("active")) == 0)
        {
            m_active = ::_tcsicmp(value, _T("true")) == 0;
            return;
        }
        CButtonUI::SetAttribute(name, value);
    }
    void SetActive(bool active)
    {
        if (m_active != active)
        {
            m_active = active;
            Invalidate();
        }
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const bool pressed = (m_uButtonState & UISTATE_PUSHED) != 0;
        const bool focused = (m_uButtonState & UISTATE_FOCUSED) != 0;
        const bool hot = (m_uButtonState & UISTATE_HOT) != 0;
        const bool primary = m_primary || m_active;
        if (hot && !pressed)
        {
            // 悬停描边提亮，和原生自绘按钮一致
            RECT glow = m_rcItem;
            skin::fillRoundRect(
                dc, glow, 3, CLR_INVALID, primary ? RGB(0x7A, 0xBD, 0xF5) : skin::palette().accent
            );
        }
        skin::paintButton(dc, m_rcItem, std::wstring(m_sText.GetData()), pressed, focused, primary, m_radius);
        return true;
    }

private:
    bool m_primary = false;
    bool m_active = false;
    int m_radius = 0;
};

class CScCheckUI : public CCheckBoxUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScCheck");
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        if ((m_uButtonState & UISTATE_HOT) != 0)
        {
            RECT underline = {m_rcItem.left, m_rcItem.bottom - 1, m_rcItem.right, m_rcItem.bottom};
            HBRUSH brush = ::CreateSolidBrush(skin::palette().controlLine);
            ::FillRect(dc, &underline, brush);
            ::DeleteObject(brush);
        }
        skin::paintCheck(dc, m_rcItem, std::wstring(m_sText.GetData()), GetCheck(), IsEnabled());
        return true;
    }
};

class CScOptionUI : public COptionUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScOption");
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintRadio(dc, m_rcItem, std::wstring(m_sText.GetData()), IsSelected(), IsEnabled());
        return true;
    }
};

// 手动单选（TMFFUN 的「虚拟内存大小」这类）：点击只发 click，不自动改选中态 ——
// 图纸里只有两个单选，「再点一次取消」= 由系统管理，选中/互斥由调用方按旧逻辑写。
class CScRadioUI : public COptionUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScRadio");
    }
    bool Activate() override
    {
        if (!CControlUI::Activate())
        {
            return false;
        }
        if (m_pManager != nullptr)
        {
            m_pManager->SendNotify(this, DUI_MSGTYPE_CLICK);
        }
        return true;
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintRadio(dc, m_rcItem, std::wstring(m_sText.GetData()), IsSelected(), IsEnabled());
        return true;
    }
};

class CScEditUI : public CEditUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScEdit");
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (::_tcsicmp(name, _T("cue")) == 0)
        {
            m_cue = value;
            return;
        }
        if (::_tcsicmp(name, _T("numberonly")) == 0)
        {
            SetNumberOnly(::_tcsicmp(value, _T("true")) == 0);
            return;
        }
        if (::_tcsicmp(name, _T("readonly")) == 0)
        {
            SetReadOnly(::_tcsicmp(value, _T("true")) == 0);
            return;
        }
        CEditUI::SetAttribute(name, value);
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        // CEditUI 构造时把底色设成 0xFFFFFFFF，基类 DoPaint 会先拿它整块填掉，
        // 所以自己铺底 (247,248,249) + 1px 边 (171,189,198)，再画文字。
        skin::fillRoundRect(dc, m_rcItem, 0, skin::kEditBackColor, skin::kEditFrameColor);
        if (!IsEnabled())
        {
            RECT box = m_rcItem;
            box.left += 4;
            box.right -= 4;
            skin::drawText(
                dc, box, std::wstring(m_sText.GetData()), skin::uiFont(), RGB(0x9A, 0x9A, 0x9A), 0
            );
            return true;
        }
        if (m_pWindow == nullptr && m_sText.IsEmpty() && !m_cue.IsEmpty())
        {
            // 占位提示（原生的 EM_SETCUEBANNER）：空值且没在编辑时把字段名画淡
            RECT box = m_rcItem;
            box.left += 5;
            box.right -= 4;
            skin::drawText(dc, box, std::wstring(m_cue.GetData()), skin::uiFont(), RGB(0xA6, 0xA6, 0xA6), 0);
            return true;
        }
        CEditUI::PaintText(dc);
        return true;
    }

private:
    CDuiString m_cue;
};

class CScComboItemUI : public CListLabelElementUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScComboItem");
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const bool selected = IsSelected();
        const bool hot = (m_uButtonState & UISTATE_HOT) != 0;
        const COLORREF bg =
            selected ? skin::palette().accent : (hot ? RGB(0xE8, 0xF1, 0xFB) : RGB(0xFF, 0xFF, 0xFF));
        HBRUSH brush = ::CreateSolidBrush(bg);
        ::FillRect(dc, &m_rcItem, brush);
        ::DeleteObject(brush);
        RECT box = {m_rcItem.left + 6, m_rcItem.top, m_rcItem.right - 4, m_rcItem.bottom};
        skin::drawText(
            dc,
            box,
            std::wstring(m_sText.GetData()),
            skin::uiFont(),
            selected ? RGB(0xFF, 0xFF, 0xFF) : skin::palette().text,
            0
        );
        return true;
    }
};

class CScComboUI : public CComboUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScCombo");
    }
    CDuiString GetText() const override
    {
        const int sel = GetCurSel();
        if (sel < 0 || sel >= GetCount())
        {
            return CDuiString(_T(""));
        }
        return GetItemAt(sel)->GetText();
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        // 闭合态：白底 1px 边 (171,189,198) + 当前项文字 + 右侧下拉三角
        skin::fillRoundRect(dc, m_rcItem, 0, RGB(0xFF, 0xFF, 0xFF), skin::kEditFrameColor);
        RECT textBox = {m_rcItem.left + 5, m_rcItem.top, m_rcItem.right - 18, m_rcItem.bottom};
        const int sel = GetCurSel();
        std::wstring text;
        if (sel >= 0 && sel < GetCount())
        {
            text = GetItemAt(sel)->GetText();
        }
        skin::drawText(
            dc, textBox, text, skin::uiFont(), IsEnabled() ? skin::palette().text : RGB(0xA6, 0xA6, 0xA6), 0
        );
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

class CScProgressUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScProgress");
    }
    void SetAttribute(LPCTSTR name, LPCTSTR value) override
    {
        if (::_tcsicmp(name, _T("value")) == 0)
        {
            m_value = ::_ttoi(value);
            return;
        }
        CControlUI::SetAttribute(name, value);
    }
    int value() const
    {
        return m_value;
    }
    void setValue(int percent)
    {
        if (m_value == percent)
        {
            return;
        }
        m_value = percent;
        Invalidate();
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        skin::paintProgress(dc, m_rcItem, m_value);
        return true;
    }

private:
    int m_value = 0;
};

// 图纸里的 TImage：SC 的位图不能搬，这里按同一矩形自绘自己的图案。
// 图案与原原生控件版的 OnDrawItem 一致（扫描示意 / 转圈圆弧 / 对勾 / 叉）。
class CScImageUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScImage");
    }
    int angle() const
    {
        return m_angle;
    }
    void setAngle(int angle)
    {
        m_angle = angle;
        Invalidate();
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        const std::string id = toUtf8(std::wstring(GetName()));
        const RECT area = m_rcItem;
        const int width = area.right - area.left;
        const int height = area.bottom - area.top;
        if (width <= 0 || height <= 0)
        {
            return true;
        }
        HBRUSH background = ::CreateSolidBrush(skin::palette().pageBg);
        ::FillRect(dc, &area, background);
        ::DeleteObject(background);

        const int size = width < height ? width : height;
        const int left = area.left + (width - size) / 2;
        const int top = area.top + (height - size) / 2;
        const int right = left + size;
        const int bottom = top + size;

        if (id == "Pic_RunGif")
        {
            HPEN pen = ::CreatePen(PS_SOLID, size / 14 > 3 ? size / 14 : 3, RGB(0x2F, 0x6F, 0xD0));
            HGDIOBJ oldPen = ::SelectObject(dc, pen);
            const int inset = size / 8;
            // AngleArc 会从「当前点」连一条线到弧起点，所以先 MoveToEx 到弧起点再画
            // （原来 MoveToEx(0,0) 在整页坐标系里会从页面左上角拉出一条长线）。
            const int cx = (left + right) / 2;
            const int cy = (top + bottom) / 2;
            const int radius = (size - inset * 2) / 2;
            const double pi = 3.14159265358979323846;
            for (int i = 0; i < 4; ++i)
            {
                const int start = (m_angle + i * 90) % 360;
                const double radians = static_cast<double>(start) * pi / 180.0;
                const int sx = cx + static_cast<int>(radius * std::cos(radians));
                const int sy = cy - static_cast<int>(radius * std::sin(radians));
                ::MoveToEx(dc, sx, sy, nullptr);
                ::AngleArc(dc, cx, cy, radius, static_cast<float>(start), 60.0f);
            }
            ::SelectObject(dc, oldPen);
            ::DeleteObject(pen);
            return true;
        }

        if (id == "Pic_Scan" || id == "Pic_Scanning")
        {
            // SC 体检区示意图（84x66 设计空间等比缩放）：显示器 + 屏内闪电，见原 OnDrawItem
            const double sx = static_cast<double>(width) / 84.0;
            const double sy = static_cast<double>(height) / 66.0;
            const auto dx = [&](double v) {
                return area.left + static_cast<int>(v * sx + 0.5);
            };
            const auto dy = [&](double v) {
                return area.top + static_cast<int>(v * sy + 0.5);
            };
            const int penWidth = static_cast<int>(sx + 0.5) > 1 ? static_cast<int>(sx + 0.5) : 1;
            HPEN pen = ::CreatePen(PS_SOLID, penWidth, RGB(0x67, 0x67, 0x67));
            HGDIOBJ oldPen = ::SelectObject(dc, pen);
            HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
            const int radius = static_cast<int>(4 * sx + 0.5) > 2 ? static_cast<int>(4 * sx + 0.5) : 2;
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
            if (id == "Pic_Scanning")
            {
                HPEN line = ::CreatePen(PS_SOLID, penWidth + 1 > 2 ? penWidth + 1 : 2, RGB(0x2F, 0x6F, 0xD0));
                ::SelectObject(dc, line);
                ::MoveToEx(dc, dx(8), dy(26), nullptr);
                ::LineTo(dc, dx(75), dy(26));
                ::DeleteObject(line);
                ::SelectObject(dc, pen);
            }
            ::SelectObject(dc, oldBrush);
            ::SelectObject(dc, oldPen);
            ::DeleteObject(pen);
            return true;
        }

        // 成功 / 失败：圆 + 对勾或叉
        const bool success = id == "PIC_Success";
        const COLORREF color = success ? RGB(0x2E, 0xA0, 0x43) : RGB(0xC0, 0x3A, 0x2B);
        HBRUSH fill = ::CreateSolidBrush(color);
        HPEN ring = ::CreatePen(PS_SOLID, 2, color);
        HGDIOBJ oldBrush = ::SelectObject(dc, fill);
        HGDIOBJ oldPen = ::SelectObject(dc, ring);
        ::Ellipse(dc, left + 4, top + 4, right - 4, bottom - 4);
        HPEN mark = ::CreatePen(PS_SOLID, size / 12 > 3 ? size / 12 : 3, RGB(255, 255, 255));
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
        return true;
    }

private:
    int m_angle = 0;
};

// 列表（计划任务 Lv_Tasklist / 体检结果 Lv_ScanOut）：
// 表头 + 网格 + 行选择 + 「处理」列点击回调，全部自己画（原来靠 ListView 主题）。
class CScListUI : public CControlUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScList");
    }
    void setData(
        std::vector<std::string> columns,
        std::vector<std::vector<std::string>> rows,
        std::vector<std::string> rowActions
    )
    {
        std::vector<std::wstring> wideColumns;
        for (const std::string& column : columns)
        {
            wideColumns.push_back(toWide(column));
        }
        std::vector<std::vector<std::wstring>> wideRows;
        for (const std::vector<std::string>& row : rows)
        {
            std::vector<std::wstring> wide;
            for (const std::string& cell : row)
            {
                wide.push_back(toWide(cell));
            }
            wideRows.push_back(std::move(wide));
        }
        m_rowActions = std::move(rowActions);
        setRows(wideColumns, wideRows);
    }
    // 对话框的列表（TMFFUN 防篡改 / 补丁清单）：每次整表重填，无行操作列
    void setRows(const std::vector<std::wstring>& columns, const std::vector<std::vector<std::wstring>>& rows)
    {
        m_columns = columns;
        m_rows = rows;
        m_selected = -1;
        m_topRow = 0;
        m_pendingRow = -1;
        Invalidate();
    }
    // 右键菜单（TMFFUN 防篡改清单的「删除 / 删除所有」）：WM_CONTEXTMENU 交给调用方
    bool IsContextMenuUsed() const override
    {
        return true;
    }
    int rowCount() const
    {
        return static_cast<int>(m_rows.size());
    }
    std::wstring cellText(int row, int column) const
    {
        if (row < 0 || row >= static_cast<int>(m_rows.size()))
        {
            return std::wstring();
        }
        const std::vector<std::wstring>& cells = m_rows[static_cast<std::size_t>(row)];
        if (column < 0 || column >= static_cast<int>(cells.size()))
        {
            return std::wstring();
        }
        return cells[static_cast<std::size_t>(column)];
    }
    void selectRow(int row)
    {
        m_selected = row;
        Invalidate();
    }
    int selectedRow() const
    {
        return m_selected;
    }
    void DoEvent(TEventUI& event) override
    {
        if (event.Type == UIEVENT_SCROLLWHEEL)
        {
            scrollBy(LOWORD(event.wParam) == SB_LINEUP ? -1 : 1);
            return;
        }
        if (event.Type == UIEVENT_BUTTONDOWN && IsEnabled())
        {
            // 竖向滚动条：滑块拖动 / 轨道翻页（与原生列表一致，有溢出才画）
            const ScrollBar bar = scrollBar();
            if (bar.shown && ::PtInRect(&bar.track, event.ptMouse))
            {
                if (::PtInRect(&bar.thumb, event.ptMouse))
                {
                    m_dragScroll = true;
                    m_dragOffset = event.ptMouse.y - bar.thumb.top;
                }
                else if (event.ptMouse.y < bar.thumb.top)
                {
                    scrollBy(-visibleRowCount());
                }
                else
                {
                    scrollBy(visibleRowCount());
                }
                return;
            }
        }
        if (event.Type == UIEVENT_MOUSEMOVE && m_dragScroll)
        {
            const ScrollBar bar = scrollBar();
            if (bar.shown)
            {
                const int thumbTop = event.ptMouse.y - m_dragOffset;
                const int range = (bar.track.bottom - bar.track.top) - (bar.thumb.bottom - bar.thumb.top);
                const int maxTop = rowCount() > visibleRowCount() ? rowCount() - visibleRowCount() : 0;
                if (range > 0 && maxTop > 0)
                {
                    int pos = (thumbTop - bar.track.top) * maxTop / range;
                    pos = pos < 0 ? 0 : (pos > maxTop ? maxTop : pos);
                    setTopRow(pos);
                }
            }
            return;
        }
        if (event.Type == UIEVENT_BUTTONUP && m_dragScroll)
        {
            m_dragScroll = false;
            return;
        }
        if (event.Type == UIEVENT_BUTTONUP && IsEnabled() && ::PtInRect(&m_rcItem, event.ptMouse))
        {
            const ScrollBar bar = scrollBar();
            if (bar.shown && ::PtInRect(&bar.track, event.ptMouse))
            {
                return;
            }
            const int row = rowAt(event.ptMouse.y);
            if (row >= 0)
            {
                m_selected = row;
                Invalidate();
                const int column = columnAt(event.ptMouse.x);
                if (column == static_cast<int>(m_columns.size()) - 1 && !m_columns.empty() &&
                    row < static_cast<int>(m_rowActions.size()) &&
                    !m_rowActions[static_cast<std::size_t>(row)].empty())
                {
                    m_pendingRow = row;
                    if (m_pManager != nullptr)
                    {
                        m_pManager->SendNotify(this, DUI_MSGTYPE_ITEMCLICK);
                    }
                }
            }
            return;
        }
        CControlUI::DoEvent(event);
    }
    // 模拟点某行的「处理」列：选中该行并发 itemclick（与真实鼠标点击同一条路径）
    bool triggerRowAction(int row)
    {
        if (row < 0 || row >= rowCount() || row >= static_cast<int>(m_rowActions.size()) ||
            m_rowActions[static_cast<std::size_t>(row)].empty())
        {
            return false;
        }
        m_selected = row;
        m_pendingRow = row;
        Invalidate();
        if (m_pManager != nullptr)
        {
            m_pManager->SendNotify(this, DUI_MSGTYPE_ITEMCLICK);
        }
        return true;
    }
    const std::string& takePendingAction()
    {
        static const std::string kEmpty;
        const int row = m_pendingRow;
        m_pendingRow = -1;
        if (row < 0 || row >= static_cast<int>(m_rowActions.size()))
        {
            return kEmpty;
        }
        return m_rowActions[static_cast<std::size_t>(row)];
    }
    bool DoPaint(HDC dc, const RECT&, CControlUI*) override
    {
        // 观感对齐原原生 ListView（LVS_REPORT + Explorer 主题，取自 --ui-shot 的旧版基线）：
        // 外框 (100,100,100) 1px、表头白底黑字 24px 高、列间竖线 (229,229,229)、
        // 网格线 (240,240,240)、行距 21px。
        skin::fillRoundRect(dc, m_rcItem, 0, RGB(0xFF, 0xFF, 0xFF), RGB(100, 100, 100));
        const std::vector<int> widths = columnWidths();
        const RECT header = {
            m_rcItem.left + 1, m_rcItem.top + 1, m_rcItem.right - 1, m_rcItem.top + 1 + kHeaderHeight
        };
        const int bodyTop = header.bottom;
        const int bodyBottom = m_rcItem.bottom - 1;

        int x = header.left;
        for (std::size_t c = 0; c < m_columns.size(); ++c)
        {
            const int width = c < widths.size() ? widths[c] : 0;
            RECT cell = {x + 6, header.top, x + width - 2, header.bottom};
            skin::drawText(dc, cell, m_columns[c], skin::uiFont(), RGB(0, 0, 0), 0);
            if (c + 1 < m_columns.size())
            {
                skin::drawLine(
                    dc, x + width - 1, header.top, x + width - 1, header.bottom - 1, RGB(229, 229, 229)
                );
            }
            x += width;
        }

        const int saved = ::SaveDC(dc);
        ::IntersectClipRect(dc, m_rcItem.left + 1, bodyTop, m_rcItem.right - 1, bodyBottom);
        // 网格：与原生一样铺满整个列表体（没行也画线），横线每行底 1px，竖线每列边界 1px
        for (int i = 0; i < visibleRowCount(); ++i)
        {
            const int lineY = bodyTop + (i + 1) * kRowHeight - 1;
            skin::drawLine(dc, m_rcItem.left + 1, lineY, m_rcItem.right - 1, lineY, RGB(240, 240, 240));
            if (lineY >= bodyBottom)
            {
                break;
            }
        }
        int cx = m_rcItem.left + 1;
        for (std::size_t c = 0; c + 1 < widths.size(); ++c)
        {
            cx += widths[c];
            skin::drawLine(dc, cx + 1, bodyTop, cx + 1, bodyBottom - 1, RGB(240, 240, 240));
        }

        const int visible = visibleRowCount();
        for (int row = m_topRow; row < rowCount() && row < m_topRow + visible; ++row)
        {
            const int top = bodyTop + (row - m_topRow) * kRowHeight;
            if (row == m_selected)
            {
                RECT line = {m_rcItem.left + 1, top, m_rcItem.right - 1, top + kRowHeight - 1};
                HBRUSH selected = ::CreateSolidBrush(RGB(0xD8, 0xEA, 0xFF));
                ::FillRect(dc, &line, selected);
                ::DeleteObject(selected);
            }
            int cellX = m_rcItem.left + 1;
            for (std::size_t c = 0; c < m_columns.size(); ++c)
            {
                const int width = c < widths.size() ? widths[c] : 0;
                RECT cell = {cellX + 6, top, cellX + width - 2, top + kRowHeight - 1};
                skin::drawText(dc, cell, cellText(row, static_cast<int>(c)), skin::uiFont(), RGB(0, 0, 0), 0);
                cellX += width;
            }
        }
        ::RestoreDC(dc, saved);

        // 竖向滚动条（有溢出才画）：右侧 17px，含上下箭头、轨道与滑块
        const ScrollBar bar = scrollBar();
        if (bar.shown)
        {
            skin::fillRoundRect(dc, bar.track, 0, RGB(240, 240, 240), RGB(160, 160, 160));
            HBRUSH thumbBrush = ::CreateSolidBrush(RGB(205, 205, 205));
            ::FillRect(dc, &bar.thumb, thumbBrush);
            ::DeleteObject(thumbBrush);
            HBRUSH frame = ::CreateSolidBrush(RGB(160, 160, 160));
            RECT r = bar.thumb;
            ::FrameRect(dc, &r, frame);
            // 上下箭头：实心小三角
            HBRUSH arrow = ::CreateSolidBrush(RGB(100, 100, 100));
            const int midX = (bar.track.left + bar.track.right) / 2;
            POINT up[3] = {
                {midX, bar.track.top + 6}, {midX - 4, bar.track.top + 11}, {midX + 4, bar.track.top + 11}
            };
            POINT down[3] = {
                {midX, bar.track.bottom - 7},
                {midX - 4, bar.track.bottom - 12},
                {midX + 4, bar.track.bottom - 12}
            };
            ::Polygon(dc, up, 3);
            ::Polygon(dc, down, 3);
            ::DeleteObject(arrow);
            ::DeleteObject(frame);
        }
        return true;
    }

private:
    static constexpr int kHeaderHeight = 24;
    static constexpr int kRowHeight = 21;

    struct ScrollBar
    {
        bool shown = false;
        RECT track = {};
        RECT thumb = {};
    };

    int visibleRowCount() const
    {
        const int bodyTop = static_cast<int>(m_rcItem.top) + 1 + kHeaderHeight;
        const int height = static_cast<int>(m_rcItem.bottom) - 1 - bodyTop;
        return height > 0 ? height / kRowHeight : 0;
    }
    ScrollBar scrollBar() const
    {
        ScrollBar bar;
        const int total = rowCount();
        const int visible = visibleRowCount();
        if (total <= visible || visible <= 0)
        {
            return bar;
        }
        const int bodyTop = static_cast<int>(m_rcItem.top) + 1 + kHeaderHeight;
        bar.track = {m_rcItem.right - 1 - 17, bodyTop, m_rcItem.right - 1, m_rcItem.bottom - 1};
        const int trackHeight = bar.track.bottom - bar.track.top - 2 * 17;
        if (trackHeight <= 0)
        {
            bar.shown = false;
            return bar;
        }
        const int thumbHeight = trackHeight * visible / total > 20 ? trackHeight * visible / total : 20;
        const int maxTop = total - visible;
        const int thumbTop =
            bar.track.top + 17 + (maxTop > 0 ? (trackHeight - thumbHeight) * m_topRow / maxTop : 0);
        bar.thumb = {bar.track.left + 1, thumbTop, bar.track.right - 1, thumbTop + thumbHeight};
        bar.shown = true;
        return bar;
    }
    void setTopRow(int row)
    {
        const int maxTop = rowCount() > visibleRowCount() ? rowCount() - visibleRowCount() : 0;
        const int next = row < 0 ? 0 : (row > maxTop ? maxTop : row);
        if (next != m_topRow)
        {
            m_topRow = next;
            Invalidate();
        }
    }

    std::vector<int> columnWidths() const
    {
        const int count = static_cast<int>(m_columns.size());
        std::vector<int> widths(static_cast<std::size_t>(count), 0);
        // 与原原生 ListView 的列宽公式一致（预留 24px：边框 + 竖向滚动条）
        int total = static_cast<int>(m_rcItem.right - m_rcItem.left) - 24;
        if (total < 120)
        {
            total = 120;
        }
        if (count == 1)
        {
            widths[0] = total;
        }
        else if (count == 2)
        {
            widths[0] = total * 3 / 10;
            widths[1] = total - widths[0];
        }
        else if (count >= 3)
        {
            HDC dc = ::GetDC(m_pManager == nullptr ? nullptr : m_pManager->GetPaintWindow());
            widths[0] = 56;
            if (dc != nullptr)
            {
                HGDIOBJ old = ::SelectObject(dc, skin::uiFont());
                SIZE extent = {};
                if (::GetTextExtentPoint32W(
                        dc, m_columns[0].c_str(), static_cast<int>(m_columns[0].size()), &extent
                    ) != 0)
                {
                    widths[0] = extent.cx + 18 > 56 ? extent.cx + 18 : 56;
                }
                ::SelectObject(dc, old);
                ::ReleaseDC(m_pManager == nullptr ? nullptr : m_pManager->GetPaintWindow(), dc);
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
        return widths;
    }
    int rowAt(int y) const
    {
        const int bodyTop = static_cast<int>(m_rcItem.top) + 1 + kHeaderHeight;
        if (y < bodyTop)
        {
            return -1;
        }
        const int row = m_topRow + (y - bodyTop) / kRowHeight;
        return row >= 0 && row < rowCount() ? row : -1;
    }
    int columnAt(int x) const
    {
        const std::vector<int> widths = columnWidths();
        int cx = static_cast<int>(m_rcItem.left) + 1;
        for (std::size_t c = 0; c < widths.size(); ++c)
        {
            if (x < cx + widths[c])
            {
                return static_cast<int>(c);
            }
            cx += widths[c];
        }
        return static_cast<int>(widths.size()) - 1;
    }
    void scrollBy(int delta)
    {
        setTopRow(m_topRow + delta);
        Invalidate();
    }

    std::vector<std::wstring> m_columns;
    std::vector<std::vector<std::wstring>> m_rows;
    std::vector<std::string> m_rowActions;
    int m_selected = -1;
    int m_topRow = 0;
    int m_pendingRow = -1;
    bool m_dragScroll = false;
    int m_dragOffset = 0;
};

// 页面根容器：按整窗 y 铺过渡带背景（含 101..129 的淡蓝渐白）
class CScPageUI : public CContainerUI
{
public:
    LPCTSTR GetClass() const override
    {
        return _T("ScPage");
    }
    bool DoPaint(HDC dc, const RECT& rcPaint, CControlUI* stop) override
    {
        skin::fillPageBackground(dc, m_rcItem, pageTopY(this));
        return CContainerUI::DoPaint(dc, rcPaint, stop);
    }
};

// ---------------------------------------------------------------- 页面窗口

class CPageWindow : public WindowImplBase
{
public:
    // 模型（调用方持有）
    Page* model = nullptr;
    DuiPageEvents events;
    // 外壳模式：不绑 Page 模型，按 SC 实测几何出外壳控件树（nav0..4 / winbtn0..3 /
    // StatusLeft / Copyright）。下面几项是外壳的当前状态，重建时编进 XML。
    bool shellMode = false;
    std::vector<std::string> navTitles;
    int activeNav = -1;
    std::wstring statusText;
    std::wstring copyrightText;
    std::vector<CControlUI*> flat; // 与模型扁平序号一一对应
    // 控件名 → 控件。duilib 的 CPaintManagerUI::AttachDialog 在已有根时会
    // m_mNameHash.Resize(0)（buckets 归零），之后内置 FindControl(name) 全部返回空，
    // 所以重建后自己建名字表。
    std::vector<std::pair<std::wstring, CControlUI*>> named;
    // 被隐藏（visible=false）的字段及其图纸矩形：duilib 的容器排版会跳过隐藏项，
    // 这里在挂完树后手工把坐标补上（隐藏只是不画/不响应，坐标仍要能核对）。
    std::vector<std::pair<std::wstring, RECT>> hiddenBoxes;
    // 全部字段的图纸矩形（与模型扁平序号一致）：悬停提示挂 tool 要用，
    // 此时控件还没走过容器排版，GetPos() 还是空的。
    std::vector<RECT> fieldBoxes;
    HWND tooltip = nullptr;
    std::deque<std::wstring> tooltipTexts;
    bool spinActive = false;
    // 重建控件树期间（含 XML 属性落地：selected/checked 会触发 selectchanged）不回传事件 ——
    // 那些通知是「按模型摆初始状态」，不是用户操作，回传会把 configDirty 污染成 true。
    bool building = false;

    HWND windowHandle() const
    {
        return m_hWnd;
    }

    // 外部给 XML 建完窗口后补一遍：把控件名表填上（find 才找得到）
    void afterCreate()
    {
        fillControls();
        // 布局一般由 duilib 在 WM_PAINT 里做；对话框不上屏（冒烟 / 隐藏创建）时
        // 收不到那帧，控件坐标全是 0，所以这里显式排一遍。
        if (CControlUI* root = m_PaintManager.GetRoot(); root != nullptr)
        {
            RECT rc = {};
            ::GetClientRect(m_hWnd, &rc);
            root->SetPos(rc, true);
        }
    }

    // 按控件名查（含外壳控件）：AttachDialog 之后 duilib 自带的 FindControl 失效，
    // 统一走这里。
    CControlUI* findByName(const std::wstring& name) const
    {
        return lookup(name);
    }

    std::wstring m_pendingXml;

    void setPendingXml(const std::wstring& xml)
    {
        m_pendingXml = xml;
    }

    // 重建：把当前模型编成 XML，解析成新的控件树挂到窗口上
    void rebuild()
    {
        if (m_hWnd == nullptr || (!shellMode && model == nullptr))
        {
            return;
        }
        RECT client = {};
        ::GetClientRect(m_hWnd, &client);
        const std::wstring xml = shellMode ? buildShellXml() : buildXml(client.right, client.bottom);
        building = true;
        CDialogBuilder builder;
        CControlUI* root = builder.Create(
            (LPCTSTR)xml.c_str(), _T("xml"), static_cast<IDialogBuilderCallback*>(this), &m_PaintManager
        );
        if (root == nullptr)
        {
            building = false;
            return;
        }
        m_PaintManager.AttachDialog(root);

        fillControls();
        placeHiddenControls();
        refreshTooltip();
        updateSpinTimer();
        building = false;
        ::InvalidateRect(m_hWnd, nullptr, TRUE);
        ::UpdateWindow(m_hWnd);
    }

    CControlUI* FindControl(LPCTSTR pstrName) const
    {
        return m_PaintManager.FindControl(pstrName);
    }
    CPaintManagerUI* paintManager()
    {
        return &m_PaintManager;
    }

    CControlUI* CreateControl(LPCTSTR pstrClass) override
    {
        if (::_tcsicmp(pstrClass, L"ScPage") == 0)
        {
            return new CScPageUI();
        }
        if (::_tcsicmp(pstrClass, L"ScShell") == 0)
        {
            return new CScShellUI();
        }
        if (::_tcsicmp(pstrClass, L"ScDialog") == 0)
        {
            return new CScDialogUI();
        }
        if (::_tcsicmp(pstrClass, L"ScNav") == 0)
        {
            return new CScNavUI();
        }
        if (::_tcsicmp(pstrClass, L"ScTab") == 0)
        {
            return new CScTabUI();
        }
        if (::_tcsicmp(pstrClass, L"ScRadio") == 0)
        {
            return new CScRadioUI();
        }
        if (::_tcsicmp(pstrClass, L"ScGroup") == 0)
        {
            return new CScGroupUI();
        }
        if (::_tcsicmp(pstrClass, L"ScLine") == 0)
        {
            return new CScLineUI();
        }
        if (::_tcsicmp(pstrClass, L"ScLabel") == 0)
        {
            return new CScLabelUI();
        }
        if (::_tcsicmp(pstrClass, L"ScButton") == 0)
        {
            return new CScButtonUI();
        }
        if (::_tcsicmp(pstrClass, L"ScCheck") == 0)
        {
            return new CScCheckUI();
        }
        if (::_tcsicmp(pstrClass, L"ScOption") == 0)
        {
            return new CScOptionUI();
        }
        if (::_tcsicmp(pstrClass, L"ScEdit") == 0)
        {
            return new CScEditUI();
        }
        if (::_tcsicmp(pstrClass, L"ScCombo") == 0)
        {
            return new CScComboUI();
        }
        if (::_tcsicmp(pstrClass, L"ScProgress") == 0)
        {
            return new CScProgressUI();
        }
        if (::_tcsicmp(pstrClass, L"ScImage") == 0)
        {
            return new CScImageUI();
        }
        if (::_tcsicmp(pstrClass, L"ScList") == 0)
        {
            return new CScListUI();
        }
        return nullptr;
    }

    void Notify(TNotifyUI& msg) override
    {
        if (building)
        {
            return;
        }
        CControlUI* sender = msg.pSender;
        if (sender == nullptr)
        {
            return;
        }
        const std::string id = toUtf8(std::wstring(sender->GetName()));
        if (msg.sType == _T("click"))
        {
            const std::wstring cls(sender->GetClass());
            if (cls == L"ScNav")
            {
                // 外壳导航项 / 窗口按钮（id = nav0.. / winbtn0..）
                if (events.onShell != nullptr)
                {
                    events.onShell(events.ctx, id);
                }
            }
            else if (cls == L"ScButton" || cls == L"ScTab" || cls == L"ScRadio")
            {
                if (events.onAction != nullptr)
                {
                    events.onAction(events.ctx, id);
                }
            }
            else if (cls == L"ScLabel")
            {
                // 可点标签（带 action 的）才会走到这里
                if (events.onAction != nullptr)
                {
                    events.onAction(events.ctx, id);
                }
            }
            return;
        }
        if (msg.sType == _T("selectchanged"))
        {
            // 复选/单选的选中态变化（COptionUI::Selected 之后发，此时状态已是新值）
            const std::wstring cls(sender->GetClass());
            if (cls == L"ScCheck")
            {
                CScCheckUI* check = static_cast<CScCheckUI*>(sender);
                if (events.onToggle != nullptr)
                {
                    events.onToggle(events.ctx, id, check->GetCheck());
                }
            }
            else if (cls == L"ScOption")
            {
                CScOptionUI* option = static_cast<CScOptionUI*>(sender);
                if (events.onToggle != nullptr)
                {
                    events.onToggle(events.ctx, id, option->IsSelected());
                }
            }
            return;
        }
        if (msg.sType == _T("textchanged"))
        {
            if (events.onEdit != nullptr)
            {
                events.onEdit(events.ctx, id, toUtf8(std::wstring(sender->GetText())));
            }
            return;
        }
        if (msg.sType == _T("itemselect"))
        {
            // 下拉选中项变了（CComboUI::SelectItem 发出，wParam = 新索引）
            if (events.onCombo != nullptr)
            {
                events.onCombo(events.ctx, id, static_cast<int>(msg.wParam));
            }
            return;
        }
        if (msg.sType == _T("menu"))
        {
            if (events.onMenu != nullptr)
            {
                events.onMenu(events.ctx, id);
            }
            return;
        }
        if (msg.sType == _T("itemclick"))
        {
            // 列表「处理」列被点
            const std::wstring cls(sender->GetClass());
            if (cls == L"ScList")
            {
                CScListUI* list = static_cast<CScListUI*>(sender);
                const std::string action = list->takePendingAction();
                if (!action.empty() && events.onListAction != nullptr)
                {
                    events.onListAction(events.ctx, id, action);
                }
            }
            return;
        }
    }

    void advanceSpin()
    {
        if (model == nullptr)
        {
            return;
        }
        for (CControlUI* control : flat)
        {
            if (control == nullptr)
            {
                continue;
            }
            if (std::wstring(control->GetClass()) == L"ScImage")
            {
                CScImageUI* image = static_cast<CScImageUI*>(control);
                image->setAngle((image->angle() + kSpinStep) % 360);
            }
        }
    }

protected:
    CDuiString GetSkinFolder() override
    {
        return CDuiString(_T(""));
    }
    CDuiString GetSkinFile() override
    {
        return CDuiString(m_pendingXml.c_str());
    }
    LPCTSTR GetWindowClassName() const override
    {
        return _T("OSPTDuiPage");
    }
    // 宿主是子窗口：Esc / 回车不归它管（默认实现会把子窗口自己 Close 掉 —— 页面
    // 或对话框内容窗整个消失）。转给外层对话框处理，主窗那边没人接就自然忽略。
    LRESULT ResponseDefaultKeyEvent(WPARAM wParam) override
    {
        if ((wParam == VK_ESCAPE || wParam == VK_RETURN) && m_hWnd != nullptr)
        {
            if (HWND parent = ::GetParent(m_hWnd); parent != nullptr)
            {
                ::SendMessageW(parent, WM_KEYDOWN, wParam, 0);
                return TRUE;
            }
        }
        return WindowImplBase::ResponseDefaultKeyEvent(wParam);
    }
    // 外壳窗口盖住整个客户区：顶栏那条蓝带（按钮之外）仍要能拖动主窗体，
    // 与外壳还在主窗原生控件里时 OnNcHitTest 的热区一致。
    LRESULT OnNcHitTest(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override
    {
        if (!shellMode)
        {
            return WindowImplBase::OnNcHitTest(uMsg, wParam, lParam, bHandled);
        }
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ::ScreenToClient(m_hWnd, &pt);
        if (pt.y >= 0 && pt.y < kTopBandHeight)
        {
            for (int i = 0; i < kNavCount; ++i)
            {
                if (pt.x >= kNavX[i] && pt.x < kNavX[i] + kNavWidth && pt.y >= kNavTop &&
                    pt.y < kNavTop + kNavHeight)
                {
                    bHandled = TRUE;
                    return HTCLIENT;
                }
            }
            for (int i = 0; i < kWinBtnCount; ++i)
            {
                if (pt.x >= kWinBtnX[i] && pt.x < kWinBtnX[i] + kWinBtnWidth && pt.y >= kWinBtnTop &&
                    pt.y < kWinBtnTop + kWinBtnHeight)
                {
                    bHandled = TRUE;
                    return HTCLIENT;
                }
            }
            bHandled = TRUE;
            return HTCAPTION;
        }
        bHandled = TRUE;
        return HTCLIENT;
    }

    LRESULT HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) override
    {
        if (uMsg == WM_NCLBUTTONDOWN && shellMode && wParam == HTCAPTION)
        {
            // 子窗口上按到「标题栏」：把这次拖动交给顶层窗口，否则主窗挪不动
            ::SendMessageW(::GetAncestor(m_hWnd, GA_ROOT), WM_NCLBUTTONDOWN, HTCAPTION, lParam);
            bHandled = TRUE;
            return 0;
        }
        if (uMsg == WM_TIMER && wParam == kSpinTimerId)
        {
            advanceSpin();
            bHandled = TRUE;
            return 0;
        }
        if (uMsg == WM_PRINT)
        {
            // printWindowTree 走 WM_PRINT；duilib 只认 WM_PRINTCLIENT，这里直接转过去
            LRESULT result = 0;
            m_PaintManager.MessageHandler(WM_PRINTCLIENT, wParam, lParam, result);
            bHandled = TRUE;
            return result;
        }
        if (uMsg == WM_DESTROY)
        {
            killSpinTimer();
            destroyTooltip();
        }
        bHandled = FALSE;
        return 0;
    }

    void killSpinTimer()
    {
        if (spinActive)
        {
            ::KillTimer(m_hWnd, kSpinTimerId);
            spinActive = false;
        }
    }
    void updateSpinTimer()
    {
        bool needsSpin = false;
        for (CControlUI* control : flat)
        {
            if (control != nullptr && std::wstring(control->GetClass()) == L"ScImage" &&
                std::wstring(control->GetName()) == L"Pic_RunGif")
            {
                needsSpin = true;
            }
        }
        if (needsSpin && !spinActive)
        {
            ::SetTimer(m_hWnd, kSpinTimerId, 80, nullptr);
            spinActive = true;
        }
        else if (!needsSpin)
        {
            killSpinTimer();
        }
    }
    void destroyTooltip()
    {
        if (tooltip != nullptr)
        {
            ::DestroyWindow(tooltip);
            tooltip = nullptr;
        }
        tooltipTexts.clear();
    }
    void refreshTooltip()
    {
        if (tooltip == nullptr)
        {
            tooltip = ::CreateWindowExW(
                WS_EX_TOPMOST,
                TOOLTIPS_CLASSW,
                nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                0,
                0,
                0,
                0,
                m_hWnd,
                nullptr,
                ::GetModuleHandleW(nullptr),
                nullptr
            );
            if (tooltip == nullptr)
            {
                return;
            }
            ::SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 320);
        }
        // 先把旧工具都删掉再挂新的（重建后控件矩形变了）
        const int count = static_cast<int>(::SendMessageW(tooltip, TTM_GETTOOLCOUNT, 0, 0));
        for (int i = count; i > 0; --i)
        {
            TOOLINFOW tool = {};
            tool.cbSize = sizeof(tool);
            tool.hwnd = m_hWnd;
            tool.uId = static_cast<UINT_PTR>(i);
            ::SendMessageW(tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        tooltipTexts.clear();
        if (model == nullptr)
        {
            return;
        }
        int index = 0;
        for (const Group& group : model->groups)
        {
            for (const Field& field : group.fields)
            {
                const std::string tip = tooltipTextFor(field);
                if (!tip.empty() && index < static_cast<int>(fieldBoxes.size()) &&
                    flat[static_cast<std::size_t>(index)] != nullptr)
                {
                    const RECT box = fieldBoxes[static_cast<std::size_t>(index)];
                    if (box.right > box.left && box.bottom > box.top && field.visible && group.visible)
                    {
                        tooltipTexts.push_back(toWide(tip));
                        TOOLINFOW tool = {};
                        tool.cbSize = sizeof(tool);
                        tool.uFlags = TTF_SUBCLASS;
                        tool.hwnd = m_hWnd;
                        tool.uId = static_cast<UINT_PTR>(index + 1);
                        tool.rect = box;
                        tool.lpszText = const_cast<wchar_t*>(tooltipTexts.back().c_str());
                        ::SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
                    }
                }
                ++index;
            }
        }
    }

    static std::string tooltipTextFor(const Field& field)
    {
        if (field.kind == FieldKind::Info && !field.value.empty())
        {
            std::string text = field.value;
            if (!field.note.empty())
            {
                text += "\n\n" + field.note;
            }
            return text;
        }
        return field.note;
    }

    // 解析完树之后：按模型顺序拿到每个字段的控件、填列表/下拉数据
    static void collectNames(CControlUI* control, std::vector<std::pair<std::wstring, CControlUI*>>& out)
    {
        if (control == nullptr)
        {
            return;
        }
        const CDuiString name = control->GetName();
        if (!name.IsEmpty())
        {
            out.emplace_back(std::wstring(name.GetData()), control);
        }
        IContainerUI* container = static_cast<IContainerUI*>(control->GetInterface(DUI_CTR_ICONTAINER));
        if (container == nullptr)
        {
            return;
        }
        for (int i = 0; i < container->GetCount(); ++i)
        {
            collectNames(container->GetItemAt(i), out);
        }
    }

    void placeHiddenControls()
    {
        for (const auto& item : hiddenBoxes)
        {
            CControlUI* control = lookup(item.first);
            if (control != nullptr)
            {
                control->SetPos(item.second, false);
            }
        }
    }

    CControlUI* lookup(const std::wstring& name) const
    {
        for (const auto& item : named)
        {
            if (item.first == name)
            {
                return item.second;
            }
        }
        return nullptr;
    }

    void fillControls()
    {
        named.clear();
        collectNames(m_PaintManager.GetRoot(), named);
        flat.assign(model == nullptr ? 0 : fieldCount(*model), nullptr);
        if (model == nullptr)
        {
            return;
        }
        int index = 0;
        for (const Group& group : model->groups)
        {
            for (const Field& field : group.fields)
            {
                CControlUI* control = lookup(toWide(field.id));
                if (control != nullptr)
                {
                    flat[static_cast<std::size_t>(index)] = control;
                }
                if (control != nullptr && field.kind == FieldKind::Combo)
                {
                    CScComboUI* combo = static_cast<CScComboUI*>(control);
                    for (const std::string& option : field.options)
                    {
                        CScComboItemUI* item = new CScComboItemUI();
                        item->SetFixedHeight(22);
                        item->SetText(toWide(option).c_str());
                        combo->Add(item);
                    }
                    if (field.comboIndex >= 0 && field.comboIndex < static_cast<int>(field.options.size()))
                    {
                        combo->SelectItem(field.comboIndex, false, false);
                    }
                }
                if (control != nullptr && field.kind == FieldKind::List)
                {
                    static_cast<CScListUI*>(control)->setData(field.columns, field.rows, field.rowActions);
                }
                ++index;
            }
        }
    }

    // 外壳 → XML。几何不随窗口缩放：主窗体是 800x540 固定尺寸对话框。
    std::wstring buildShellXml() const
    {
        std::wstring xml;
        xml.reserve(1024);
        xml += L"<Window>";
        xml += L"<Font id=\"0\" name=\"SimSun\" size=\"9\" default=\"true\"/>";
        xml += L"<ScShell name=\"shell\">";
        for (int i = 0; i < kNavCount; ++i)
        {
            xml += L"<ScNav name=\"nav";
            xml += std::to_wstring(i);
            xml += L"\" float=\"true\" pos=\"";
            xml += std::to_wstring(kNavX[i]) + L"," + std::to_wstring(kNavTop) + L"," +
                std::to_wstring(kNavX[i] + kNavWidth) + L"," + std::to_wstring(kNavTop + kNavHeight);
            xml += L"\" glyph=\"";
            xml += std::to_wstring(i);
            xml += L"\"";
            if (i == activeNav)
            {
                xml += L" active=\"true\"";
            }
            xml += L" text=\"";
            if (i < static_cast<int>(navTitles.size()))
            {
                xml += attr(navTitles[static_cast<std::size_t>(i)]);
            }
            xml += L"\"/>";
        }
        for (int i = 0; i < kWinBtnCount; ++i)
        {
            xml += L"<ScNav name=\"winbtn";
            xml += std::to_wstring(i);
            xml += L"\" float=\"true\" pos=\"";
            xml += std::to_wstring(kWinBtnX[i]) + L"," + std::to_wstring(kWinBtnTop) + L"," +
                std::to_wstring(kWinBtnX[i] + kWinBtnWidth) + L"," +
                std::to_wstring(kWinBtnTop + kWinBtnHeight);
            xml += L"\" glyph=\"";
            xml += std::to_wstring(i + 5);
            xml += L"\"/>";
        }
        xml += L"<ScLabel name=\"StatusLeft\" float=\"true\" pos=\"36,";
        xml += std::to_wstring(kFooterTop) + L",518," + std::to_wstring(kFooterTop + 16);
        xml += L"\" salign=\"0\" text=\"";
        xml += xmlValue(statusText);
        xml += L"\"/>";
        xml += L"<ScLabel name=\"Copyright\" float=\"true\" pos=\"524,";
        xml += std::to_wstring(kFooterTop) + L",792," + std::to_wstring(kFooterTop + 16);
        xml += L"\" salign=\"0\" text=\"";
        xml += xmlValue(copyrightText);
        xml += L"\"/>";
        xml += L"</ScShell></Window>";
        return xml;
    }

    // Page → XML。坐标 = DFM 坐标 × 缩放；组内控件叠加分组框原点 + 标题带 15px。
    std::wstring buildXml(int clientWidth, int clientHeight)
    {
        (void)clientHeight;
        hiddenBoxes.clear();
        fieldBoxes.clear();
        std::wstring xml;
        xml.reserve(8192);
        xml += L"<Window>";
        xml += L"<Font id=\"0\" name=\"SimSun\" size=\"9\" default=\"true\"/>";
        xml += L"<ScPage name=\"page\">";
        if (model == nullptr)
        {
            xml += L"</ScPage></Window>";
            return xml;
        }
        double scale = 1.0;
        if (model->dfmLayout && model->clientWidth > 0 && clientWidth > 0)
        {
            scale = static_cast<double>(clientWidth) / static_cast<double>(model->clientWidth);
        }

        for (std::size_t g = 0; g < model->groups.size(); ++g)
        {
            const Group& group = model->groups[g];
            const int originX = group.placed() ? static_cast<int>(group.x * scale) : 0;
            const int originY = group.placed() ? static_cast<int>(group.y * scale) : 0;
            if (!group.caption.empty())
            {
                RECT box = {
                    originX,
                    originY,
                    originX + (group.width > 0 ? static_cast<int>(group.width * scale) : 1),
                    originY + (group.height > 0 ? static_cast<int>(group.height * scale) : 1),
                };
                xml += L"<ScGroup name=\"";
                xml += attr(group.id);
                xml += L"\" float=\"true\"";
                appendPos(xml, box);
                if (!group.visible)
                {
                    xml += L" visible=\"false\"";
                }
                xml += L" text=\"";
                xml += attr(group.caption);
                xml += L"\"/>";
            }
            else if (group.id.rfind("Pan_Line", 0) == 0)
            {
                RECT box = {
                    originX,
                    originY,
                    originX + (group.width > 0 ? static_cast<int>(group.width * scale) : 1),
                    originY + (group.height > 0 ? static_cast<int>(group.height * scale) : 1),
                };
                xml += L"<ScLine name=\"";
                xml += attr(group.id);
                xml += L"\" float=\"true\"";
                appendPos(xml, box);
                if (!group.visible)
                {
                    xml += L" visible=\"false\"";
                }
                xml += L"/>";
            }
            const int band = group.placed() ? kGroupCaptionBand : 0;
            for (const Field& field : group.fields)
            {
                const int left = originX + static_cast<int>(field.x * scale);
                const int top = originY + band + static_cast<int>(field.y * scale);
                RECT box = {
                    left,
                    top,
                    left + (field.width > 0 ? static_cast<int>(field.width * scale) : 1),
                    top + (field.height > 0 ? static_cast<int>(field.height * scale) : 1),
                };
                if (!field.placed())
                {
                    box = {0, 0, 1, 1};
                }
                const bool visible = field.visible && group.visible;
                fieldBoxes.push_back(box);
                if (!visible)
                {
                    hiddenBoxes.emplace_back(toWide(field.id), box);
                }
                appendField(xml, field, box, visible, g);
            }
        }
        xml += L"</ScPage></Window>";
        return xml;
    }

    static void appendPos(std::wstring& xml, const RECT& box)
    {
        xml += L" pos=\"";
        xml += std::to_wstring(box.left);
        xml += L",";
        xml += std::to_wstring(box.top);
        xml += L",";
        xml += std::to_wstring(box.right);
        xml += L",";
        xml += std::to_wstring(box.bottom);
        xml += L"\"";
    }

    static void appendCommon(std::wstring& xml, const Field& field, const RECT& box, bool visible)
    {
        xml += L" name=\"";
        xml += attr(field.id);
        xml += L"\" float=\"true\"";
        appendPos(xml, box);
        if (!visible)
        {
            xml += L" visible=\"false\"";
        }
        if (!field.enabled)
        {
            xml += L" enabled=\"false\"";
        }
    }

    static void appendText(std::wstring& xml, const std::string& text)
    {
        xml += L" text=\"";
        xml += attr(text);
        xml += L"\"";
    }

    static void
    appendField(std::wstring& xml, const Field& field, const RECT& box, bool visible, std::size_t groupIndex)
    {
        switch (field.kind)
        {
        case FieldKind::Info:
        case FieldKind::Memo: {
            xml += L"<ScLabel";
            appendCommon(xml, field, box, visible);
            xml += L" salign=\"";
            xml += std::to_wstring(field.align);
            xml += L"\"";
            if (field.id == "Btn_ScanTip1")
            {
                xml += L" heading=\"true\"";
            }
            if (!field.action.empty())
            {
                xml += L" action=\"";
                xml += attr(field.action);
                xml += L"\"";
            }
            if (field.kind == FieldKind::Memo)
            {
                xml += L" wrap=\"true\"";
                appendText(xml, field.value);
            }
            else
            {
                appendText(xml, field.value);
            }
            xml += L"/>";
            break;
        }
        case FieldKind::Check: {
            xml += L"<ScCheck";
            appendCommon(xml, field, box, visible);
            if (field.checked)
            {
                xml += L" selected=\"true\"";
            }
            appendText(xml, field.label);
            xml += L"/>";
            break;
        }
        case FieldKind::Radio: {
            xml += L"<ScOption";
            appendCommon(xml, field, box, visible);
            xml += L" group=\"pg";
            xml += std::to_wstring(groupIndex);
            xml += L"\"";
            if (field.checked)
            {
                xml += L" selected=\"true\"";
            }
            appendText(xml, field.label);
            xml += L"/>";
            break;
        }
        case FieldKind::Button: {
            xml += L"<ScButton";
            appendCommon(xml, field, box, visible);
            const bool primary = field.id == "Btn_DeployRun" || field.id == "Btn_Syspreprun" ||
                field.id == "Btn_Scan" || field.id == "Btn_Sysprepaset";
            if (primary)
            {
                xml += L" primary=\"true\"";
            }
            if (field.id == "Btn_Sysprepaset")
            {
                xml += L" radius=\"4\"";
            }
            appendText(xml, field.label);
            xml += L"/>";
            break;
        }
        case FieldKind::Edit:
        case FieldKind::Number: {
            xml += L"<ScEdit";
            appendCommon(xml, field, box, visible);
            xml += L" font=\"0\" textpadding=\"4,2,4,2\" nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"";
            if (field.kind == FieldKind::Number)
            {
                xml += L" numberonly=\"true\"";
            }
            if (!field.label.empty())
            {
                xml += L" cue=\"";
                xml += attr(field.label);
                xml += L"\"";
            }
            appendText(xml, field.value);
            xml += L"/>";
            break;
        }
        case FieldKind::Combo: {
            xml += L"<ScCombo";
            appendCommon(xml, field, box, visible);
            xml += L" dropboxsize=\"0,220\"";
            xml += L"/>";
            break;
        }
        case FieldKind::Progress: {
            xml += L"<ScProgress";
            appendCommon(xml, field, box, visible);
            xml += L" value=\"";
            xml += std::to_wstring(field.progress);
            xml += L"\"";
            xml += L"/>";
            break;
        }
        case FieldKind::List: {
            xml += L"<ScList";
            appendCommon(xml, field, box, visible);
            xml += L"/>";
            break;
        }
        case FieldKind::Image: {
            xml += L"<ScImage";
            appendCommon(xml, field, box, visible);
            xml += L"/>";
            break;
        }
        }
    }
};

} // namespace

struct DuiPageHost::Impl
{
    CPageWindow* window = nullptr;
};

DuiPageHost::DuiPageHost() = default;

DuiPageHost::~DuiPageHost()
{
    destroy();
}

bool DuiPageHost::create(HWND parent, DuiPageEvents events)
{
    if (impl_ != nullptr)
    {
        return false;
    }
    CPaintManagerUI::SetInstance(::GetModuleHandleW(nullptr));
    auto* impl = new Impl();
    impl->window = new CPageWindow();
    impl->window->events = events;
    impl->window->setPendingXml(L"<Window><Font id=\"0\" name=\"SimSun\" size=\"9\" "
                                L"default=\"true\"/><ScPage name=\"page\"/></Window>");
    RECT rect = {0, 0, 800, 398};
    HWND hwnd = impl->window->Create(parent, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, rect, nullptr);
    if (hwnd == nullptr)
    {
        delete impl->window;
        delete impl;
        return false;
    }
    impl_ = impl;
    return true;
}

void DuiPageHost::destroy()
{
    if (impl_ == nullptr)
    {
        return;
    }
    if (::IsWindow(impl_->window->windowHandle()))
    {
        ::DestroyWindow(impl_->window->windowHandle());
    }
    delete impl_->window;
    delete impl_;
    impl_ = nullptr;
}

HWND DuiPageHost::hwnd() const
{
    return impl_ == nullptr ? nullptr : impl_->window->windowHandle();
}

void DuiPageHost::setModel(Page* page)
{
    if (impl_ != nullptr)
    {
        impl_->window->model = page;
    }
}

Page* DuiPageHost::model() const
{
    return impl_ == nullptr ? nullptr : impl_->window->model;
}

void DuiPageHost::rebuild()
{
    if (impl_ != nullptr)
    {
        impl_->window->rebuild();
    }
}

int DuiPageHost::controlCount() const
{
    return impl_ == nullptr ? 0 : static_cast<int>(impl_->window->flat.size());
}

DuiCtl DuiPageHost::controlAt(int flatIndex) const
{
    if (impl_ == nullptr || flatIndex < 0 || flatIndex >= static_cast<int>(impl_->window->flat.size()))
    {
        return nullptr;
    }
    return impl_->window->flat[static_cast<std::size_t>(flatIndex)];
}

HWND DuiPageHost::tooltip() const
{
    return impl_ == nullptr ? nullptr : impl_->window->tooltip;
}

void DuiPageHost::setShellMode(bool on)
{
    if (impl_ != nullptr)
    {
        impl_->window->shellMode = on;
    }
}

void DuiPageHost::setNavTitles(const std::vector<std::string>& titles)
{
    if (impl_ == nullptr)
    {
        return;
    }
    impl_->window->navTitles = titles;
    for (int i = 0; i < kNavCount && i < static_cast<int>(titles.size()); ++i)
    {
        CControlUI* ctl = impl_->window->findByName(L"nav" + std::to_wstring(i));
        if (ctl != nullptr)
        {
            ctl->SetText(toWide(titles[static_cast<std::size_t>(i)]).c_str());
            ctl->Invalidate();
        }
    }
}

void DuiPageHost::setActiveNav(int navIndex)
{
    if (impl_ == nullptr)
    {
        return;
    }
    impl_->window->activeNav = navIndex;
    for (int i = 0; i < kNavCount; ++i)
    {
        CControlUI* ctl = impl_->window->findByName(L"nav" + std::to_wstring(i));
        if (ctl != nullptr)
        {
            static_cast<CScNavUI*>(ctl)->SetActive(i == navIndex);
        }
    }
}

void DuiPageHost::setStatusText(const std::wstring& text)
{
    if (impl_ == nullptr)
    {
        return;
    }
    impl_->window->statusText = text;
    if (CControlUI* ctl = impl_->window->findByName(L"StatusLeft"))
    {
        ctl->SetText(text.c_str());
        ctl->Invalidate();
    }
}

void DuiPageHost::setCopyrightText(const std::wstring& text)
{
    if (impl_ == nullptr)
    {
        return;
    }
    impl_->window->copyrightText = text;
    if (CControlUI* ctl = impl_->window->findByName(L"Copyright"))
    {
        ctl->SetText(text.c_str());
        ctl->Invalidate();
    }
}

DuiCtl DuiPageHost::find(const char* name) const
{
    if (impl_ == nullptr || name == nullptr)
    {
        return nullptr;
    }
    return impl_->window->findByName(toWide(name));
}

// ---------------------------------------------------------------- 对话框内容宿主

struct DuiXmlHost::Impl
{
    CPageWindow* window = nullptr;
};

DuiXmlHost::DuiXmlHost() = default;

DuiXmlHost::~DuiXmlHost()
{
    destroy();
}

bool DuiXmlHost::create(HWND parent, int width, int height, const std::wstring& xml, DuiPageEvents events)
{
    if (impl_ != nullptr)
    {
        return false;
    }
    CPaintManagerUI::SetInstance(::GetModuleHandleW(nullptr));
    auto* impl = new Impl();
    impl->window = new CPageWindow();
    impl->window->events = events;
    impl->window->setPendingXml(xml);
    // 建树期间的 option selected 等通知是「按初值摆状态」，不是用户操作
    impl->window->building = true;
    RECT rect = {0, 0, width, height};
    HWND hwnd = impl->window->Create(parent, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, rect, nullptr);
    impl->window->building = false;
    if (hwnd == nullptr)
    {
        delete impl->window;
        delete impl;
        return false;
    }
    impl->window->afterCreate();
    impl_ = impl;
    return true;
}

void DuiXmlHost::destroy()
{
    if (impl_ == nullptr)
    {
        return;
    }
    if (::IsWindow(impl_->window->windowHandle()))
    {
        ::DestroyWindow(impl_->window->windowHandle());
    }
    delete impl_->window;
    delete impl_;
    impl_ = nullptr;
}

HWND DuiXmlHost::hwnd() const
{
    return impl_ == nullptr ? nullptr : impl_->window->windowHandle();
}

DuiCtl DuiXmlHost::find(const char* name) const
{
    if (impl_ == nullptr || name == nullptr)
    {
        return nullptr;
    }
    return impl_->window->findByName(toWide(name));
}

DuiMarkup::DuiMarkup(int width, int height)
{
    (void)width;
    (void)height;
    // 根容器不能写 float：float 控件的位置要父容器的 m_rcItem，根没有父容器，
    // SetPos 会什么都不做（m_rcItem 留在 0,0,0,0）—— 整块内容不画、客户区一片黑。
    // 非 float 的根由 CPaintManagerUI 按客户区大小 SetPos，和页面根 ScPage 一样。
    xml_ = L"<Window><Font id=\"0\" name=\"SimSun\" size=\"9\" default=\"true\"/>";
    xml_ += L"<ScDialog name=\"root\">";
}

namespace {

void appendBox(std::wstring& xml, int x, int y, int width, int height)
{
    xml += L" float=\"true\" pos=\"";
    xml += std::to_wstring(x) + L"," + std::to_wstring(y) + L"," + std::to_wstring(x + width) + L"," +
        std::to_wstring(y + height) + L"\"";
}

std::wstring attrUtf8(const char* text)
{
    return xmlValue(toWide(text == nullptr ? std::string() : std::string(text)));
}

} // namespace

void DuiMarkup::label(
    const char* name, int x, int y, int width, int height, const std::wstring& text, int align, bool wrap
)
{
    xml_ += L"<ScLabel name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L" salign=\"" + std::to_wstring(align) + L"\"";
    if (wrap)
    {
        xml_ += L" wrap=\"true\"";
    }
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::radio(
    const char* name,
    int x,
    int y,
    int width,
    int height,
    const std::wstring& text,
    const char* group,
    bool selected
)
{
    xml_ += L"<ScOption name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L" group=\"";
    xml_ += attrUtf8(group);
    xml_ += L"\"";
    if (selected)
    {
        xml_ += L" selected=\"true\"";
    }
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::button(
    const char* name, int x, int y, int width, int height, const std::wstring& text, bool visible
)
{
    xml_ += L"<ScButton name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    if (!visible)
    {
        xml_ += L" visible=\"false\"";
    }
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::group(const char* name, int x, int y, int width, int height, const std::wstring& text)
{
    xml_ += L"<ScGroup name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::manualRadio(
    const char* name, int x, int y, int width, int height, const std::wstring& text, bool selected
)
{
    xml_ += L"<ScRadio name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    if (selected)
    {
        xml_ += L" selected=\"true\"";
    }
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::check(const char* name, int x, int y, int width, int height, const std::wstring& text)
{
    xml_ += L"<ScCheck name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::list(const char* name, int x, int y, int width, int height)
{
    xml_ += L"<ScList name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L"/>";
}

void DuiMarkup::tab(
    const char* name, int x, int y, int width, int height, const std::wstring& text, bool active
)
{
    xml_ += L"<ScTab name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    if (active)
    {
        xml_ += L" active=\"true\"";
    }
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::edit(
    const char* name, int x, int y, int width, int height, const std::wstring& text, bool numberOnly
)
{
    xml_ += L"<ScEdit name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L" font=\"0\" textpadding=\"4,2,4,2\" nativebkcolor=\"FFF7F8F9\" textcolor=\"FF595959\"";
    if (numberOnly)
    {
        xml_ += L" numberonly=\"true\"";
    }
    xml_ += L" text=\"";
    xml_ += xmlValue(text);
    xml_ += L"\"/>";
}

void DuiMarkup::combo(const char* name, int x, int y, int width, int height)
{
    xml_ += L"<ScCombo name=\"";
    xml_ += attrUtf8(name);
    xml_ += L"\"";
    appendBox(xml_, x, y, width, height);
    xml_ += L" dropboxsize=\"0,220\"/>";
}

std::wstring DuiMarkup::xml() const
{
    return xml_ + L"</ScDialog></Window>";
}

// ---------------------------------------------------------------- 控件门面

namespace {

CControlUI* asControl(DuiCtl ctl)
{
    return static_cast<CControlUI*>(ctl);
}

std::wstring classOf(CControlUI* control)
{
    return control == nullptr ? std::wstring() : std::wstring(control->GetClass());
}

} // namespace

std::wstring duiText(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return std::wstring();
    }
    return std::wstring(ctl->GetText());
}

void duiSetText(DuiCtl control, const std::wstring& text)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return;
    }
    ctl->SetText(text.c_str());
    ctl->Invalidate();
}

void duiCommitEdit(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || ctl->GetManager() == nullptr)
    {
        return;
    }
    ctl->GetManager()->SendNotify(ctl, DUI_MSGTYPE_TEXTCHANGED);
}

bool duiClick(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || !ctl->IsEnabled())
    {
        return false;
    }
    const std::wstring cls = classOf(ctl);
    if (cls == L"ScLabel")
    {
        if (ctl->GetManager() != nullptr)
        {
            ctl->GetManager()->SendNotify(ctl, DUI_MSGTYPE_CLICK);
        }
        return true;
    }
    if (cls == L"ScButton" || cls == L"ScCheck" || cls == L"ScOption" || cls == L"ScNav" ||
        cls == L"ScRadio" || cls == L"ScTab")
    {
        return ctl->Activate();
    }
    return false;
}

bool duiChecked(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return false;
    }
    const std::wstring cls = classOf(ctl);
    if (cls == L"ScCheck")
    {
        return static_cast<CScCheckUI*>(ctl)->GetCheck();
    }
    if (cls == L"ScOption" || cls == L"ScRadio")
    {
        return static_cast<COptionUI*>(ctl)->IsSelected();
    }
    return false;
}

void duiSetChecked(DuiCtl control, bool checked)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return;
    }
    const std::wstring cls = classOf(ctl);
    if (cls == L"ScCheck")
    {
        static_cast<CCheckBoxUI*>(ctl)->SetCheck(checked, false);
    }
    else if (cls == L"ScOption" || cls == L"ScRadio")
    {
        static_cast<COptionUI*>(ctl)->Selected(checked, false);
    }
    else
    {
        return;
    }
    ctl->Invalidate();
}

void duiSetVisible(DuiCtl control, bool visible)
{
    CControlUI* ctl = asControl(control);
    if (ctl != nullptr)
    {
        ctl->SetVisible(visible);
    }
}

int duiComboCount(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return 0;
    }
    return static_cast<CScComboUI*>(ctl)->GetCount();
}

int duiComboCurSel(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return -1;
    }
    return static_cast<CScComboUI*>(ctl)->GetCurSel();
}

void duiButtonSetActive(DuiCtl control, bool active)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return;
    }
    const std::wstring cls = classOf(ctl);
    if (cls == L"ScButton")
    {
        static_cast<CScButtonUI*>(ctl)->SetActive(active);
    }
    else if (cls == L"ScTab")
    {
        static_cast<CScTabUI*>(ctl)->SetActive(active);
    }
}

void duiComboAdd(DuiCtl control, const std::wstring& text)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return;
    }
    CScComboItemUI* item = new CScComboItemUI();
    item->SetFixedHeight(22);
    item->SetText(text.c_str());
    static_cast<CScComboUI*>(ctl)->Add(item);
}

void duiComboReset(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return;
    }
    CScComboUI* combo = static_cast<CScComboUI*>(ctl);
    combo->RemoveAll();
    combo->Invalidate();
}

int duiComboFind(DuiCtl control, const std::wstring& text)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return -1;
    }
    CScComboUI* combo = static_cast<CScComboUI*>(ctl);
    for (int i = 0; i < combo->GetCount(); ++i)
    {
        CControlUI* item = combo->GetItemAt(i);
        if (item != nullptr && std::wstring(item->GetText()) == text)
        {
            return i;
        }
    }
    return -1;
}

void duiFocus(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl != nullptr && ctl->GetManager() != nullptr)
    {
        ctl->GetManager()->SetFocus(ctl);
    }
}

void duiComboSelect(DuiCtl control, int index)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return;
    }
    CScComboUI* combo = static_cast<CScComboUI*>(ctl);
    if (index < 0 || index >= combo->GetCount())
    {
        return;
    }
    if (combo->GetCurSel() == index)
    {
        // 已是当前项：SelectItem 会直接返回，不通知；这里补一次通知保持与用户点选一致
        if (combo->GetManager() != nullptr)
        {
            combo->GetManager()->SendNotify(combo, DUI_MSGTYPE_ITEMSELECT, static_cast<WPARAM>(index), 0);
        }
        return;
    }
    combo->SelectItem(index, false, true);
}

void duiComboSetIndex(DuiCtl control, int index)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScCombo")
    {
        return;
    }
    CScComboUI* combo = static_cast<CScComboUI*>(ctl);
    combo->SelectItem(index, false, false);
    combo->Invalidate();
}

int duiProgress(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScProgress")
    {
        return 0;
    }
    return static_cast<CScProgressUI*>(ctl)->value();
}

void duiSetProgress(DuiCtl control, int percent)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScProgress")
    {
        return;
    }
    static_cast<CScProgressUI*>(ctl)->setValue(percent);
}

int duiListCount(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScList")
    {
        return 0;
    }
    return static_cast<CScListUI*>(ctl)->rowCount();
}

std::wstring duiListText(DuiCtl control, int row, int column)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScList")
    {
        return std::wstring();
    }
    return static_cast<CScListUI*>(ctl)->cellText(row, column);
}

void duiListSetData(
    DuiCtl control,
    const std::vector<std::wstring>& columns,
    const std::vector<std::vector<std::wstring>>& rows
)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScList")
    {
        return;
    }
    static_cast<CScListUI*>(ctl)->setRows(columns, rows);
}

void duiListSelect(DuiCtl control, int row)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScList")
    {
        return;
    }
    static_cast<CScListUI*>(ctl)->selectRow(row);
}

int duiListSelected(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScList")
    {
        return -1;
    }
    return static_cast<CScListUI*>(ctl)->selectedRow();
}

bool duiListClickAction(DuiCtl control, int row)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr || classOf(ctl) != L"ScList")
    {
        return false;
    }
    return static_cast<CScListUI*>(ctl)->triggerRowAction(row);
}

void duiSetEnabled(DuiCtl control, bool enabled)
{
    CControlUI* ctl = asControl(control);
    if (ctl != nullptr)
    {
        ctl->SetEnabled(enabled);
        ctl->Invalidate();
    }
}

bool duiIsEnabled(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    return ctl != nullptr && ctl->IsEnabled();
}

bool duiIsVisible(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    return ctl != nullptr && ctl->IsVisible();
}

RECT duiRect(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return RECT{};
    }
    return ctl->GetPos();
}

const char* duiClass(DuiCtl control)
{
    CControlUI* ctl = asControl(control);
    if (ctl == nullptr)
    {
        return "";
    }
    const std::wstring cls(ctl->GetClass());
    if (cls == L"ScLabel")
    {
        return "ScLabel";
    }
    if (cls == L"ScNav")
    {
        return "ScNav";
    }
    if (cls == L"ScShell")
    {
        return "ScShell";
    }
    if (cls == L"ScButton")
    {
        return "ScButton";
    }
    if (cls == L"ScTab")
    {
        return "ScTab";
    }
    if (cls == L"ScRadio")
    {
        return "ScRadio";
    }
    if (cls == L"ScCheck")
    {
        return "ScCheck";
    }
    if (cls == L"ScOption")
    {
        return "ScOption";
    }
    if (cls == L"ScEdit")
    {
        return "ScEdit";
    }
    if (cls == L"ScCombo")
    {
        return "ScCombo";
    }
    if (cls == L"ScProgress")
    {
        return "ScProgress";
    }
    if (cls == L"ScList")
    {
        return "ScList";
    }
    if (cls == L"ScImage")
    {
        return "ScImage";
    }
    return "ScOther";
}

bool duiTranslateMessage(const MSG* message)
{
    return message != nullptr && CPaintManagerUI::TranslateMessage(const_cast<LPMSG>(message));
}

} // namespace osp::ui
