#include "tmffun.hpp"

#include <windows.h>
#include <commctrl.h>

#include <cctype>
#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include <commdlg.h>
#include <shlobj.h>

#include "core/hotfix.hpp"
#include "core/md5.hpp"
#include "core/oem.hpp"
#include "core/win7.hpp"
#include "dui_page.hpp"
#include "popups.hpp"
#include "skin.hpp"

namespace osp::ui {
namespace {

// ---------------------------------------------------------------- 控件表结构
//
// 表由 tools/gen_tmffun.py 从 DFM 生成（坐标）与 tools/ui_bindings/tmffun.json
// （类型/文案/绑定）合并而来，不要手改。

struct ControlSpec
{
    const char* id;
    const char* kind; // label / edit / number / radio / combo / button / group / list
    const char* text;
    int x;
    int y;
    int width;
    int height;
    const char* binding;    // 落到 config 的字段路径（空 = 不绑定）
    const char* radioGroup; // 同组单选互斥
    const char* radioValue; // 选中时写进 binding 的值
    const char* action;     // 按钮动作：browse / save / close
    const char* role;       // 特殊用途：status = 底部状态行
    const char* const* items;
    int itemCount;
    const char* parent; // 组框名（坐标相对组框）
};

struct TabSpec
{
    const char* id;
    const char* caption;
    const char* note; // 未实现页的说明，或已实现页的一句备注
    const ControlSpec* controls;
    int controlCount;
};

#include "tmffun_table.inc"

constexpr int kIdcTamperDelete = 4390;
constexpr int kIdcTamperDeleteAll = 4391;

// 页签条与内容区的相对位置：DFM 里 Mfpage 占满窗体上部，页签内容自己带坐标。
// 分组框标题带高度：组内控件的 DFM Top 相对分组框客户区（标题带以下），
// 与主窗体页面同一个值（SC 的 TMlSkinGroupBox 实测 15）
constexpr int kGroupCaptionBand = 15;
constexpr int kTabStripX = 6;
constexpr int kTabStripY = 6;
constexpr int kTabStripW = kTmffunClientWidth - 12;
constexpr int kTabStripH = kTmffunClientHeight - 12;

std::wstring wide(const char* text)
{
    if (text == nullptr || *text == '\0')
    {
        return std::wstring();
    }
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (size <= 0)
    {
        return std::wstring();
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), size);
    out.resize(static_cast<std::size_t>(size - 1)); // 去掉结尾的 NUL
    return out;
}

std::wstring toWide(const char* text)
{
    return wide(text);
}

std::string narrow(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 0)
    {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), size, nullptr, nullptr);
    out.resize(static_cast<std::size_t>(size - 1));
    return out;
}

// "#RRGGBB" → COLORREF。tmffun 不链 core/presentation（那是部署端的东西），
// 取色按钮只需要这一小段解析，就地写一份比拖一个依赖干净。
bool parseHexColorText(const std::string& text, COLORREF& color)
{
    std::string hex = text;
    if (!hex.empty() && hex[0] == '#')
    {
        hex.erase(hex.begin());
    }
    if (hex.size() != 6)
    {
        return false;
    }
    unsigned int value = 0;
    for (char ch : hex)
    {
        if (!std::isxdigit(static_cast<unsigned char>(ch)))
        {
            return false;
        }
    }
    value = static_cast<unsigned int>(std::stoul(hex, nullptr, 16));
    color = RGB((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
    return true;
}

int toInt(const std::string& text, int fallback)
{
    if (text.empty())
    {
        return fallback;
    }
    try
    {
        return std::stoi(text);
    }
    catch (...)
    {
        return fallback;
    }
}
// 倍数额是浮点（SC 的这两个框调 StrToFloat，「1.5 倍」是合法输入）
double toDouble(const std::string& text, double fallback)
{
    if (text.empty())
    {
        return fallback;
    }
    try
    {
        return std::stod(text);
    }
    catch (...)
    {
        return fallback;
    }
}

// 回填到编辑框：去掉多余的零，2.0 显示成 "2"、1.50 显示成 "1.5"
std::string formatMultiplier(double value)
{
    if (value <= 0.0)
    {
        return std::string();
    }
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.3f", value);
    std::string text(buffer);
    while (!text.empty() && text.back() == '0')
    {
        text.pop_back();
    }
    if (!text.empty() && text.back() == '.')
    {
        text.pop_back();
    }
    return text;
}

// ---------------------------------------------------------------- 配置读写
//
// 只按 TMFFUN 里出现的字段改写，不碰其它配置项；未认识的绑定直接忽略并记一笔。

enum class BindResult
{
    Ok,
    Unknown
};

BindResult readBinding(const std::string& path, const config::Config& cfg, std::string& out, bool& flag)
{
    flag = false;
    out.clear();
    if (path == "optimization.myDocumentsTarget")
    {
        out = cfg.optimization.myDocumentsTarget;
        return BindResult::Ok;
    }
    if (path == "optimization.favoritesTarget")
    {
        out = cfg.optimization.favoritesTarget;
        return BindResult::Ok;
    }
    if (path == "optimization.documentsSmart")
    {
        flag = cfg.optimization.documentsSmart;
        return BindResult::Ok;
    }
    if (path == "optimization.favoritesSmart")
    {
        flag = cfg.optimization.favoritesSmart;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileSmart")
    {
        flag = cfg.optimization.pageFileSmart;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileDrive")
    {
        out = cfg.optimization.pageFileDrive;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileSizeMode")
    {
        out = cfg.optimization.pageFileSizeMode;
        return BindResult::Ok;
    }
    if (path == "sysprep.autoLogon")
    {
        flag = cfg.sysprep.autoLogon;
        return BindResult::Ok;
    }
    if (path == "sysprep.autoLogonPassword")
    {
        out = cfg.sysprep.autoLogonPassword;
        return BindResult::Ok;
    }
    if (path == "sysprep.autoLogonCount")
    {
        out = std::to_string(cfg.sysprep.autoLogonCount);
        return BindResult::Ok;
    }
    if (path == "deploy.hijackMode")
    {
        out = cfg.deploy.hijackMode;
        return BindResult::Ok;
    }
    if (path == "deploy.hijackShowTip")
    {
        flag = cfg.deploy.hijackShowTip;
        return BindResult::Ok;
    }
    if (path == "deploy.hijackTip")
    {
        out = cfg.deploy.hijackTip;
        return BindResult::Ok;
    }
    if (path == "oem.autoBrandInfo")
    {
        flag = cfg.oem.autoBrandInfo;
        return BindResult::Ok;
    }
    if (path == "oem.manufacturer")
    {
        out = cfg.oem.manufacturer;
        return BindResult::Ok;
    }
    if (path == "oem.model")
    {
        out = cfg.oem.model;
        return BindResult::Ok;
    }
    if (path == "oem.supportUrl")
    {
        out = cfg.oem.supportUrl;
        return BindResult::Ok;
    }
    if (path == "oem.supportHours")
    {
        out = cfg.oem.supportHours;
        return BindResult::Ok;
    }
    if (path == "oem.supportPhone")
    {
        out = cfg.oem.supportPhone;
        return BindResult::Ok;
    }
    if (path == "oem.logo")
    {
        out = cfg.oem.logo;
        return BindResult::Ok;
    }
    if (path == "oem.ieBottom")
    {
        out = cfg.oem.ieBottom;
        return BindResult::Ok;
    }
    if (path == "oem.menuName")
    {
        out = cfg.oem.menuName;
        return BindResult::Ok;
    }
    if (path == "oem.menuTip")
    {
        out = cfg.oem.menuTip;
        return BindResult::Ok;
    }
    if (path == "oem.menuRightClick")
    {
        out = cfg.oem.menuRightClick;
        return BindResult::Ok;
    }
    if (path == "oem.menuAction")
    {
        out = cfg.oem.menuAction;
        return BindResult::Ok;
    }
    if (path == "oem.menuIcon")
    {
        out = cfg.oem.menuIcon;
        return BindResult::Ok;
    }
    if (path == "oem.ieTitle")
    {
        out = cfg.oem.ieTitle;
        return BindResult::Ok;
    }
    if (path == "systemInfo.registeredName")
    {
        out = cfg.systemInfo.registeredName;
        return BindResult::Ok;
    }
    if (path == "systemInfo.registeredOrg")
    {
        out = cfg.systemInfo.registeredOrg;
        return BindResult::Ok;
    }
    if (path == "optimization.ipMode")
    {
        out = cfg.optimization.ipMode;
        return BindResult::Ok;
    }
    if (path == "optimization.ipAddress")
    {
        out = cfg.optimization.ipAddress;
        return BindResult::Ok;
    }
    if (path == "optimization.ipRandomBase")
    {
        out = cfg.optimization.ipRandomBase;
        return BindResult::Ok;
    }
    if (path == "optimization.ipRandomOctetStart")
    {
        out = std::to_string(cfg.optimization.ipRandomOctetStart);
        return BindResult::Ok;
    }
    if (path == "optimization.ipRandomOctetEnd")
    {
        out = std::to_string(cfg.optimization.ipRandomOctetEnd);
        return BindResult::Ok;
    }
    if (path == "optimization.subnetMask")
    {
        out = cfg.optimization.subnetMask;
        return BindResult::Ok;
    }
    if (path == "optimization.gateway")
    {
        out = cfg.optimization.gateway;
        return BindResult::Ok;
    }
    if (path == "optimization.dnsPreferred")
    {
        out = cfg.optimization.dnsPreferred;
        return BindResult::Ok;
    }
    if (path == "optimization.dnsAlternate")
    {
        out = cfg.optimization.dnsAlternate;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMinMultiplier")
    {
        out = formatMultiplier(cfg.optimization.pageFileMinMultiplier);
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMaxMultiplier")
    {
        out = formatMultiplier(cfg.optimization.pageFileMaxMultiplier);
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMinFixedMb")
    {
        out = std::to_string(cfg.optimization.pageFileMinFixedMb);
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMaxFixedMb")
    {
        out = std::to_string(cfg.optimization.pageFileMaxFixedMb);
        return BindResult::Ok;
    }
    // ---- 四套模块各自的配色与文字（SC 的 Gb_DM*_Fontset / Probarset / Textset）
    // 路径形如 deploy.style.grid.fontColor；模块 id 与四段文案下标直接写在路径里，
    // 这样一套绑定代码覆盖四套模块，不用为每个模块各写一份 if。
    if (path.rfind("deploy.style.", 0) == 0)
    {
        const std::string rest = path.substr(std::string("deploy.style.").size());
        const std::size_t dot = rest.find('.');
        if (dot == std::string::npos)
        {
            return BindResult::Unknown;
        }
        const std::string module = rest.substr(0, dot);
        const std::string field = rest.substr(dot + 1);
        const auto found = cfg.deploy.moduleStyles.find(module);
        if (found == cfg.deploy.moduleStyles.end())
        {
            out = std::string();
            return BindResult::Ok;
        }
        const config::DeploySettings::ModuleStyle& style = found->second;
        if (field == "fontColor")
        {
            out = style.fontColor;
            return BindResult::Ok;
        }
        if (field == "fontHotColor")
        {
            out = style.fontHotColor;
            return BindResult::Ok;
        }
        if (field == "barColor")
        {
            out = style.barColor;
            return BindResult::Ok;
        }
        if (field == "barHotColor")
        {
            out = style.barHotColor;
            return BindResult::Ok;
        }
        if (field == "picType")
        {
            out = style.picType;
            return BindResult::Ok;
        }
        if (field.rfind("title", 0) == 0 || field.rfind("text", 0) == 0)
        {
            const std::string index = field.substr(field.rfind("title", 0) == 0 ? 5 : 4);
            const int slot = toInt(index, -1);
            if (slot < 0 || slot > 3)
            {
                return BindResult::Unknown;
            }
            out = field.rfind("title", 0) == 0 ? style.stageTitles[static_cast<std::size_t>(slot)]
                                               : style.stageTexts[static_cast<std::size_t>(slot)];
            return BindResult::Ok;
        }
        return BindResult::Unknown;
    }
    if (path == "deploy.progressBarStyle")
    {
        // 界面上是中文三项，配置里存 straight / fillet / diy
        const std::string& style = cfg.deploy.progressBarStyle;
        out = style == "fillet" ? "圆角彩色" : (style == "diy" ? "自定义样式" : "直角彩色");
        return BindResult::Ok;
    }
    if (path == "deploy.progressBarBgImage")
    {
        out = cfg.deploy.progressBarBgImage;
        return BindResult::Ok;
    }
    if (path == "deploy.progressBarFillImage")
    {
        out = cfg.deploy.progressBarFillImage;
        return BindResult::Ok;
    }
    if (path == "deploy.showElapsed")
    {
        out = std::string();
        flag = cfg.deploy.showElapsed;
        return BindResult::Ok;
    }
    if (path == "deploy.showInstallTimer")
    {
        out = std::string();
        flag = cfg.deploy.showInstallTimer;
        return BindResult::Ok;
    }
    if (path == "deploy.showSystemTime")
    {
        out = std::string();
        flag = cfg.deploy.showSystemTime;
        return BindResult::Ok;
    }
    if (path == "deploy.enableHotkeys")
    {
        out = std::string();
        flag = cfg.deploy.enableHotkeys;
        return BindResult::Ok;
    }
    // 快捷键三格：deploy.hotkey.<1..3>.<tip|key|tool>
    if (path.rfind("deploy.hotkey.", 0) == 0)
    {
        const std::string rest = path.substr(std::string("deploy.hotkey.").size());
        if (rest.size() < 5 || rest[1] != '.')
        {
            return BindResult::Unknown;
        }
        const int slot = rest[0] - '1';
        if (slot < 0 || slot > 2)
        {
            return BindResult::Unknown;
        }
        const std::string field = rest.substr(2);
        const config::DeploySettings::HotkeySpec& hotkey = cfg.deploy.hotkeys[static_cast<std::size_t>(slot)];
        if (field == "tip")
        {
            out = hotkey.tip;
        }
        else if (field == "key")
        {
            out = hotkey.key;
        }
        else if (field == "tool")
        {
            out = hotkey.tool;
        }
        else
        {
            return BindResult::Unknown;
        }
        return BindResult::Ok;
    }
    return BindResult::Unknown;
}

BindResult
writeBinding(const std::string& path, const std::string& text, bool flag, bool hasFlag, config::Config& cfg)
{
    if (path == "sysprep.autoLogon")
    {
        cfg.sysprep.autoLogon = flag;
        return BindResult::Ok;
    }
    if (path == "sysprep.autoLogonPassword")
    {
        cfg.sysprep.autoLogonPassword = text;
        return BindResult::Ok;
    }
    if (path == "sysprep.autoLogonCount")
    {
        cfg.sysprep.autoLogonCount = toInt(text, cfg.sysprep.autoLogonCount);
        return BindResult::Ok;
    }
    if (path == "deploy.hijackMode")
    {
        cfg.deploy.hijackMode = text;
        return BindResult::Ok;
    }
    if (path == "deploy.hijackShowTip")
    {
        cfg.deploy.hijackShowTip = flag;
        return BindResult::Ok;
    }
    if (path == "deploy.hijackTip")
    {
        cfg.deploy.hijackTip = text;
        return BindResult::Ok;
    }
    if (path == "oem.autoBrandInfo")
    {
        cfg.oem.autoBrandInfo = flag;
        return BindResult::Ok;
    }
    if (path == "optimization.myDocumentsTarget")
    {
        cfg.optimization.myDocumentsTarget = text;
        return BindResult::Ok;
    }
    if (path == "optimization.favoritesTarget")
    {
        cfg.optimization.favoritesTarget = text;
        return BindResult::Ok;
    }
    if (path == "optimization.documentsSmart")
    {
        cfg.optimization.documentsSmart = flag;
        return BindResult::Ok;
    }
    if (path == "optimization.favoritesSmart")
    {
        cfg.optimization.favoritesSmart = flag;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileSmart")
    {
        cfg.optimization.pageFileSmart = flag;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileDrive")
    {
        cfg.optimization.pageFileDrive = text;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileSizeMode")
    {
        cfg.optimization.pageFileSizeMode = text;
        return BindResult::Ok;
    }
    if (path == "oem.manufacturer")
    {
        cfg.oem.manufacturer = text;
        return BindResult::Ok;
    }
    if (path == "oem.model")
    {
        cfg.oem.model = text;
        return BindResult::Ok;
    }
    if (path == "oem.supportUrl")
    {
        cfg.oem.supportUrl = text;
        return BindResult::Ok;
    }
    if (path == "oem.supportHours")
    {
        cfg.oem.supportHours = text;
        return BindResult::Ok;
    }
    if (path == "oem.supportPhone")
    {
        cfg.oem.supportPhone = text;
        return BindResult::Ok;
    }
    if (path == "oem.logo")
    {
        cfg.oem.logo = text;
        return BindResult::Ok;
    }
    if (path == "oem.ieBottom")
    {
        cfg.oem.ieBottom = text;
        return BindResult::Ok;
    }
    if (path == "oem.menuName")
    {
        cfg.oem.menuName = text;
        return BindResult::Ok;
    }
    if (path == "oem.menuTip")
    {
        cfg.oem.menuTip = text;
        return BindResult::Ok;
    }
    if (path == "oem.menuRightClick")
    {
        cfg.oem.menuRightClick = text;
        return BindResult::Ok;
    }
    if (path == "oem.menuAction")
    {
        cfg.oem.menuAction = text;
        return BindResult::Ok;
    }
    if (path == "oem.menuIcon")
    {
        cfg.oem.menuIcon = text;
        return BindResult::Ok;
    }
    if (path == "oem.ieTitle")
    {
        cfg.oem.ieTitle = text;
        return BindResult::Ok;
    }
    if (path == "systemInfo.registeredName")
    {
        cfg.systemInfo.registeredName = text;
        return BindResult::Ok;
    }
    if (path == "systemInfo.registeredOrg")
    {
        cfg.systemInfo.registeredOrg = text;
        return BindResult::Ok;
    }
    if (path == "optimization.ipMode")
    {
        cfg.optimization.ipMode = text;
        return BindResult::Ok;
    }
    if (path == "optimization.ipAddress")
    {
        cfg.optimization.ipAddress = text;
        return BindResult::Ok;
    }
    if (path == "optimization.ipRandomBase")
    {
        cfg.optimization.ipRandomBase = text;
        return BindResult::Ok;
    }
    if (path == "optimization.ipRandomOctetStart")
    {
        cfg.optimization.ipRandomOctetStart = toInt(text, 0);
        return BindResult::Ok;
    }
    if (path == "optimization.ipRandomOctetEnd")
    {
        cfg.optimization.ipRandomOctetEnd = toInt(text, 0);
        return BindResult::Ok;
    }
    if (path == "optimization.subnetMask")
    {
        cfg.optimization.subnetMask = text;
        return BindResult::Ok;
    }
    if (path == "optimization.gateway")
    {
        cfg.optimization.gateway = text;
        return BindResult::Ok;
    }
    if (path == "optimization.dnsPreferred")
    {
        cfg.optimization.dnsPreferred = text;
        return BindResult::Ok;
    }
    if (path == "optimization.dnsAlternate")
    {
        cfg.optimization.dnsAlternate = text;
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMinMultiplier")
    {
        cfg.optimization.pageFileMinMultiplier = toDouble(text, 0.0);
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMaxMultiplier")
    {
        cfg.optimization.pageFileMaxMultiplier = toDouble(text, 0.0);
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMinFixedMb")
    {
        cfg.optimization.pageFileMinFixedMb = toInt(text, 0);
        return BindResult::Ok;
    }
    if (path == "optimization.pageFileMaxFixedMb")
    {
        cfg.optimization.pageFileMaxFixedMb = toInt(text, 0);
        return BindResult::Ok;
    }
    if (path.rfind("deploy.style.", 0) == 0)
    {
        const std::string rest = path.substr(std::string("deploy.style.").size());
        const std::size_t dot = rest.find('.');
        if (dot == std::string::npos)
        {
            return BindResult::Unknown;
        }
        const std::string module = rest.substr(0, dot);
        const std::string field = rest.substr(dot + 1);
        config::DeploySettings::ModuleStyle& style = cfg.deploy.moduleStyles[module];
        if (field == "fontColor" || field == "fontHotColor" || field == "barColor" ||
            field == "barHotColor" || field == "picType")
        {
            // 颜色只收 #RRGGBB（含 #）；空串表示「不覆盖，用模块默认色」
            std::string value = text;
            if (!value.empty() && value[0] != '#')
            {
                value.insert(value.begin(), '#');
            }
            if (field == "fontColor")
            {
                style.fontColor = value;
            }
            else if (field == "fontHotColor")
            {
                style.fontHotColor = value;
            }
            else if (field == "barColor")
            {
                style.barColor = value;
            }
            else if (field == "barHotColor")
            {
                style.barHotColor = value;
            }
            else
            {
                style.picType = value;
            }
            return BindResult::Ok;
        }
        if (field.rfind("title", 0) == 0 || field.rfind("text", 0) == 0)
        {
            const bool isTitle = field.rfind("title", 0) == 0;
            const int slot = toInt(field.substr(isTitle ? 5 : 4), -1);
            if (slot < 0 || slot > 3)
            {
                return BindResult::Unknown;
            }
            if (isTitle)
            {
                style.stageTitles[static_cast<std::size_t>(slot)] = text;
            }
            else
            {
                style.stageTexts[static_cast<std::size_t>(slot)] = text;
            }
            return BindResult::Ok;
        }
        return BindResult::Unknown;
    }
    if (path == "deploy.progressBarStyle")
    {
        // 中文三项 → 配置里的 id；认不出的按直角彩色处理（下拉里只有这三项）
        if (text == "圆角彩色")
        {
            cfg.deploy.progressBarStyle = "fillet";
        }
        else if (text == "自定义样式")
        {
            cfg.deploy.progressBarStyle = "diy";
        }
        else
        {
            cfg.deploy.progressBarStyle = "straight";
        }
        return BindResult::Ok;
    }
    if (path == "deploy.progressBarBgImage")
    {
        cfg.deploy.progressBarBgImage = text;
        return BindResult::Ok;
    }
    if (path == "deploy.progressBarFillImage")
    {
        cfg.deploy.progressBarFillImage = text;
        return BindResult::Ok;
    }
    if (path == "deploy.showElapsed")
    {
        if (hasFlag)
        {
            cfg.deploy.showElapsed = flag;
        }
        return BindResult::Ok;
    }
    if (path == "deploy.showInstallTimer")
    {
        if (hasFlag)
        {
            cfg.deploy.showInstallTimer = flag;
        }
        return BindResult::Ok;
    }
    if (path == "deploy.showSystemTime")
    {
        if (hasFlag)
        {
            cfg.deploy.showSystemTime = flag;
        }
        return BindResult::Ok;
    }
    if (path == "deploy.enableHotkeys")
    {
        if (hasFlag)
        {
            cfg.deploy.enableHotkeys = flag;
        }
        return BindResult::Ok;
    }
    if (path.rfind("deploy.hotkey.", 0) == 0)
    {
        const std::string rest = path.substr(std::string("deploy.hotkey.").size());
        if (rest.size() < 5 || rest[1] != '.')
        {
            return BindResult::Unknown;
        }
        const int slot = rest[0] - '1';
        if (slot < 0 || slot > 2)
        {
            return BindResult::Unknown;
        }
        const std::string field = rest.substr(2);
        config::DeploySettings::HotkeySpec& hotkey = cfg.deploy.hotkeys[static_cast<std::size_t>(slot)];
        if (field == "tip")
        {
            hotkey.tip = text;
        }
        else if (field == "key")
        {
            hotkey.key = text;
        }
        else if (field == "tool")
        {
            hotkey.tool = text;
        }
        else
        {
            return BindResult::Unknown;
        }
        return BindResult::Ok;
    }
    (void)hasFlag;
    return BindResult::Unknown;
}

// ---------------------------------------------------------------- 窗体状态

struct TabPageState
{
    std::vector<DuiCtl> controls;
    DuiCtl status = nullptr;
    bool dirty = false;
    // 只在第一次显示时从配置装载。切页签不再重读，否则正在编辑但没点保存的内容
    // 会被静默丢掉（切一下页签就白打了）。
    bool loaded = false;
};

struct DialogState
{
    config::Config* cfg = nullptr;
    DuiXmlHost* host = nullptr;
    HWND window = nullptr;
    std::vector<TabPageState> pages;
    int current = -1;
    bool saved = false;
    bool closed = false;
};

const ControlSpec* specAt(int tab, int index)
{
    if (tab < 0 || tab >= kTabCount)
    {
        return nullptr;
    }
    const TabSpec* spec = kTabs[tab];
    if (spec == nullptr || spec->controls == nullptr)
    {
        return nullptr;
    }
    if (index < 0 || index >= spec->controlCount)
    {
        return nullptr;
    }
    return &spec->controls[index];
}

// 控件名：页签头 t<页签序号>；页内控件 c<页签>_<页内序号>。
// 页内控件按索引起名而不按 id —— 不同页签的 id 会重名，按索引天然唯一，
// 回调里再拆回页签 / 序号查 ControlSpec。
std::string tabName(int tab)
{
    return "t" + std::to_string(tab);
}

std::string controlName(int tab, int index)
{
    return "c" + std::to_string(tab) + "_" + std::to_string(index);
}

bool parseControlName(const std::string& name, int& tab, int& index)
{
    if (name.size() < 4 || name[0] != 'c' || name[1] < '0' || name[1] > '9')
    {
        return false;
    }
    const std::size_t sep = name.find('_', 1);
    if (sep == std::string::npos)
    {
        return false;
    }
    tab = std::atoi(name.substr(1, sep - 1).c_str());
    index = std::atoi(name.substr(sep + 1).c_str());
    return tab >= 0 && tab < kTabCount && index >= 0;
}

// ---------------------------------------------------------------- 页签条布局
//
// 原来是系统的 WC_TABCONTROLW，靠 TCM_ADJUSTRECT 算内容区。迁 duilib 后页签头是
// 一排 ScTab 自绘控件，这里自己排：从左到右，放不下就换行；内容区在页签行下方。
struct TabStripLayout
{
    std::vector<RECT> headers;
    int rows = 0;
    int contentX = kTabStripX;
    int contentY = kTabStripY;
    int contentW = 0;
    int contentH = 0;
};

TabStripLayout layoutTabStrip()
{
    constexpr int kRowHeight = 22;
    constexpr int kMinTabWidth = 44;
    constexpr int kPadX = 20;
    const int right = kTmffunClientWidth - kTabStripX;

    TabStripLayout layout;
    layout.headers.resize(static_cast<std::size_t>(kTabCount));
    HDC dc = ::GetDC(nullptr);
    HGDIOBJ old = dc != nullptr ? ::SelectObject(dc, skin::uiFont()) : nullptr;
    int x = kTabStripX;
    int y = kTabStripY;
    for (int i = 0; i < kTabCount; ++i)
    {
        const std::wstring caption = wide(kTabs[i]->caption);
        int width = kMinTabWidth;
        if (dc != nullptr)
        {
            SIZE extent = {};
            if (::GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &extent) != 0)
            {
                width = extent.cx + kPadX;
                if (width < kMinTabWidth)
                {
                    width = kMinTabWidth;
                }
            }
        }
        if (x + width > right && x > kTabStripX)
        {
            x = kTabStripX;
            y += kRowHeight;
        }
        layout.headers[static_cast<std::size_t>(i)] = RECT{x, y, x + width, y + kRowHeight};
        x += width;
    }
    if (dc != nullptr)
    {
        ::SelectObject(dc, old);
        ::ReleaseDC(nullptr, dc);
    }
    layout.rows = (y - kTabStripY) / kRowHeight + 1;
    // DFM 的页内控件最右到 x+w=737（补丁页 Lv_Hotfix），内容起点必须 ≤ 3，
    // 否则最右边 2-4px 会被对话框客户区裁掉
    layout.contentX = 2;
    layout.contentY = kTabStripY + layout.rows * kRowHeight + 2;
    layout.contentW = kTmffunClientWidth - 2 * layout.contentX;
    layout.contentH = kTmffunClientHeight - layout.contentY - 6;
    return layout;
}

// 控件表 → XML：页签头 + 每个页签的全部控件。
// 组框先于组内控件（z 序在下），与旧版「建完其它控件再把组框沉底」同一效果。
std::wstring buildTmffunXml(const TabStripLayout& layout, int activeTab)
{
    DuiMarkup markup(kTmffunClientWidth, kTmffunClientHeight);
    for (int i = 0; i < kTabCount; ++i)
    {
        const RECT box = layout.headers[static_cast<std::size_t>(i)];
        markup.tab(
            tabName(i).c_str(),
            box.left,
            box.top,
            box.right - box.left,
            box.bottom - box.top,
            wide(kTabs[i]->caption),
            i == activeTab
        );
    }
    for (int tab = 0; tab < kTabCount; ++tab)
    {
        const TabSpec* tabSpec = kTabs[tab];
        if (tabSpec == nullptr)
        {
            continue;
        }
        if (tabSpec->controls == nullptr)
        {
            // 未实现页：把原因写在内容区，别让用户面对一个空白页
            markup.label(
                controlName(tab, 0).c_str(),
                layout.contentX + 13,
                layout.contentY + 6,
                layout.contentW - 20,
                layout.contentH - 20,
                wide(tabSpec->note),
                0,
                true
            );
            continue;
        }
        std::map<std::string, const ControlSpec*> groups;
        for (int c = 0; c < tabSpec->controlCount; ++c)
        {
            const ControlSpec& spec = tabSpec->controls[c];
            if (std::string(spec.kind) == "group" && spec.id != nullptr)
            {
                groups[spec.id] = &spec;
            }
        }
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int c = 0; c < tabSpec->controlCount; ++c)
            {
                const ControlSpec& spec = tabSpec->controls[c];
                const std::string kind = spec.kind;
                if ((pass == 0) != (kind == "group"))
                {
                    continue;
                }
                // 组框里的控件：DFM 的坐标相对组框，组框本身相对页签 —— 两级都加
                const ControlSpec* groupSpec = nullptr;
                if (spec.parent != nullptr && *spec.parent != '\0')
                {
                    const auto found = groups.find(spec.parent);
                    if (found != groups.end())
                    {
                        groupSpec = found->second;
                    }
                }
                // 组框里的控件：DFM 的坐标相对组框**客户区**（标题带以下），
                // 和主窗页面同一套语义（kGroupCaptionBand = 15）；少了这条会让每组
                // 第一行控件压在分组框标题上
                const int x = layout.contentX + (groupSpec == nullptr ? 0 : groupSpec->x) + spec.x;
                const int y =
                    layout.contentY + (groupSpec == nullptr ? 0 : groupSpec->y + kGroupCaptionBand) + spec.y;
                const std::string name = controlName(tab, c);
                const std::wstring text = wide(spec.text);
                if (kind == "label")
                {
                    markup.label(name.c_str(), x, y, spec.width, spec.height, text);
                }
                else if (kind == "group")
                {
                    markup.group(name.c_str(), x, y, spec.width, spec.height, text);
                }
                else if (kind == "edit" || kind == "number")
                {
                    markup.edit(name.c_str(), x, y, spec.width, spec.height, L"", kind == "number");
                }
                else if (kind == "check")
                {
                    markup.check(name.c_str(), x, y, spec.width, spec.height, text);
                }
                else if (kind == "radio")
                {
                    // 手动单选（再点一次取消），与旧版 BS_RADIOBUTTON + WM_COMMAND 同义
                    markup.manualRadio(name.c_str(), x, y, spec.width, spec.height, text);
                }
                else if (kind == "combo")
                {
                    markup.combo(name.c_str(), x, y, spec.width, spec.height);
                }
                else if (kind == "memo")
                {
                    // 只读展示框（「技术支持信息」）：自动换行的标签，不可编辑
                    markup.label(name.c_str(), x, y, spec.width, spec.height, L"", 0, true);
                }
                else if (kind == "button")
                {
                    markup.button(name.c_str(), x, y, spec.width, spec.height, text);
                }
                else if (kind == "list")
                {
                    markup.list(name.c_str(), x, y, spec.width, spec.height);
                }
            }
        }
    }
    return markup.xml();
}

// 补丁安装页的清单：补丁路径 / 字节数 / 状态（Items_HotfixPath/Size/state）。
void fillHotfixList(
    DuiCtl list,
    const std::vector<osp::hotfix::Package>& packages,
    const std::vector<std::string>& states = std::vector<std::string>()
)
{
    if (list == nullptr)
    {
        return;
    }
    std::vector<std::vector<std::wstring>> rows;
    rows.reserve(packages.size());
    for (std::size_t row = 0; row < packages.size(); ++row)
    {
        const std::string stateText = row < states.size() ? states[row] : std::string("待安装");
        rows.push_back(
            {wide(packages[row].path.c_str()), std::to_wstring(packages[row].size), wide(stateText.c_str())}
        );
    }
    duiListSetData(list, {L"补丁", L"大小", L"状态"}, rows);
}

// 防篡改清单：把 cfg.deploy.tamperFiles 填进列表
void fillTamperList(DuiCtl list, const config::Config& cfg)
{
    if (list == nullptr)
    {
        return;
    }
    std::vector<std::vector<std::wstring>> rows;
    rows.reserve(cfg.deploy.tamperFiles.size());
    for (const config::DeploySettings::TamperEntry& entry : cfg.deploy.tamperFiles)
    {
        rows.push_back({wide(entry.path.c_str()), wide(entry.md5.c_str()), wide(entry.tip.c_str())});
    }
    duiListSetData(list, {L"文件", L"MD5", L"说明"}, rows);
}

// 防篡改清单的一行：读文件算 MD5 再收进配置。
// 加不进去的三种情况分别给原因（没填路径 / 读不到文件 / 已经在了），不静默失败。
void addTamperEntry(DialogState& state)
{
    if (state.current < 0 || state.cfg == nullptr)
    {
        return;
    }
    DuiCtl pathEdit = nullptr;
    DuiCtl tipEdit = nullptr;
    DuiCtl list = nullptr;
    DuiCtl status = nullptr;
    const TabSpec* tabSpec = kTabs[state.current];
    TabPageState& page = state.pages[static_cast<std::size_t>(state.current)];
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const std::string role =
            tabSpec->controls[i].role == nullptr ? std::string() : tabSpec->controls[i].role;
        DuiCtl handle = page.controls[static_cast<std::size_t>(i)];
        if (role == "tamperPath")
        {
            pathEdit = handle;
        }
        else if (role == "tamperTip")
        {
            tipEdit = handle;
        }
        else if (role == "tamperList")
        {
            list = handle;
        }
        else if (role == "status")
        {
            status = handle;
        }
    }
    const auto say = [status](const std::string& text) {
        if (status != nullptr)
        {
            duiSetText(status, wide(text.c_str()));
        }
    };

    if (pathEdit == nullptr)
    {
        return;
    }
    const std::string path = narrow(duiText(pathEdit));
    if (path.empty())
    {
        say("先填要锁定的文件路径");
        return;
    }
    for (const config::DeploySettings::TamperEntry& entry : state.cfg->deploy.tamperFiles)
    {
        if (entry.path == path)
        {
            say("这个文件已经在清单里了");
            return;
        }
    }

    std::string error;
    const std::string digest = osp::crypto::md5File(path, error);
    if (digest.empty())
    {
        // 读不到就别加 —— 加一条空摘要，部署时会永远「校验失败」，比不加更难查
        say("读不到文件，未加入：" + error);
        return;
    }

    config::DeploySettings::TamperEntry entry;
    entry.path = path;
    entry.md5 = digest;
    if (tipEdit != nullptr)
    {
        entry.tip = narrow(duiText(tipEdit));
    }
    state.cfg->deploy.tamperFiles.push_back(entry);
    // 清单非空就意味着要校验：SC 的 Cb_Tampering 与这份清单是一件事
    state.cfg->deploy.verifyIntegrity = true;
    state.saved = true;
    page.dirty = true;

    fillTamperList(list, *state.cfg);
    duiSetText(pathEdit, L"");
    if (tipEdit != nullptr)
    {
        duiSetText(tipEdit, L"");
    }
    say("已加入 " + entry.path + "（MD5 " + digest + "）");
}

// 按绑定路径找本页的输入框（浏览按钮与被它填的框就是这么配对的）
DuiCtl findBoundEdit(DialogState& state, const std::string& binding)
{
    if (state.current < 0)
    {
        return nullptr;
    }
    const TabSpec* tabSpec = kTabs[state.current];
    TabPageState& page = state.pages[static_cast<std::size_t>(state.current)];
    if (tabSpec == nullptr || tabSpec->controls == nullptr)
    {
        return nullptr;
    }
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        if (tabSpec->controls[i].binding == nullptr)
        {
            continue;
        }
        if (binding == tabSpec->controls[i].binding)
        {
            return page.controls[static_cast<std::size_t>(i)];
        }
    }
    return nullptr;
}

// OEM 预览：把会写进 oeminfo 的内容按字段逐条列出来。
// 不假装「预览即将写入的效果图」—— 那需要真实的 oeminfo 渲染，这里给的是数据。
// 「预设品牌标识」下拉用的档案目录：配置里给了就用它，否则用程序目录下的 Scoem。
// SC 把品牌档案放在 exe 旁边的 Scoem\ 里；本仓库不打包任何素材（宪章 §5），
// 用户把自己那份放进去即可。两个位置都没有时返回空串 → 下拉里只剩「（不预设）」。
void loadTabInto(DialogState& state, int tab);
void refreshOemSupportMemo(DialogState& state, int tab);

// 把窗口消息泵一遍。冒烟里发完 WM_COMMAND 要等控件重画，否则读到的是旧文字。
void pumpUiMessages(int rounds)
{
    MSG message = {};
    for (int i = 0; i < rounds; ++i)
    {
        while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0)
        {
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }
        ::Sleep(1);
    }
}

std::string brandProfileDir(const config::Config& cfg)
{
    if (!cfg.oem.profileDir.empty())
    {
        return cfg.oem.profileDir;
    }
    wchar_t exePath[MAX_PATH * 4] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, exePath, MAX_PATH * 4);
    if (length == 0 || length >= MAX_PATH * 4)
    {
        return std::string();
    }
    std::wstring exe(exePath, length);
    const std::size_t slash = exe.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
    {
        return std::string();
    }
    const std::wstring dir = exe.substr(0, slash) + L"\\Scoem";
    return narrow(dir.c_str());
}

// 把「预设品牌标识」下拉灌满：第 0 项是（不预设），后面按目录顺序列品牌。
void fillBrandCombo(DialogState& state, DuiCtl combo)
{
    if (state.cfg == nullptr || combo == nullptr)
    {
        return;
    }
    duiComboReset(combo);
    duiComboAdd(combo, L"（不预设）");

    const std::string dir = brandProfileDir(*state.cfg);
    std::string error;
    const std::vector<oem::BrandProfile> brands = oem::listBrandProfiles(dir, error);
    int select = 0;
    for (std::size_t i = 0; i < brands.size(); ++i)
    {
        // 有 Manufacturer 时带上它，和 SC 下拉里的「ACER（宏碁）」一个观感
        std::string label = brands[i].brand;
        if (!brands[i].manufacturer.empty() && brands[i].manufacturer != brands[i].brand)
        {
            label += "（" + brands[i].manufacturer + "）";
        }
        duiComboAdd(combo, wide(label.c_str()));
        if (!state.cfg->oem.presetBrand.empty() && brands[i].brand == state.cfg->oem.presetBrand)
        {
            select = static_cast<int>(i) + 1;
        }
    }
    duiComboSetIndex(combo, select);
    // 没有目录不是错误（下拉里只剩「（不预设）」），选品牌时 applyBrandSelection 会说明原因
    (void)error;
}

// 选中某个品牌后，把它那份档案套进配置并重装本页控件。
// 返回给人看的一句话（进状态行）。
std::string applyBrandSelection(DialogState& state, int tab, DuiCtl combo)
{
    if (state.cfg == nullptr || combo == nullptr)
    {
        return std::string();
    }
    const int selected = duiComboCurSel(combo);
    if (selected <= 0)
    {
        // 选「不预设」：只清掉记住的品牌键，各格内容保持用户已经填的样子
        state.cfg->oem.presetBrand.clear();
        return "不预设品牌（各格内容保持不变）";
    }
    const std::string dir = brandProfileDir(*state.cfg);
    std::string error;
    const std::vector<oem::BrandProfile> brands = oem::listBrandProfiles(dir, error);
    const std::size_t index = static_cast<std::size_t>(selected) - 1;
    if (index >= brands.size())
    {
        return "下拉与档案目录不一致，请重新打开本页";
    }
    const oem::LoadResult loaded = oem::loadIni(brands[index].iniPath, "CHS");
    if (!loaded.ok)
    {
        return "读不出档案：" + loaded.error;
    }
    oem::applyProfileToOem(loaded.profile, state.cfg->oem);
    state.cfg->oem.presetBrand = brands[index].brand;
    // 把新值铺回编辑框（这里不能用 saveTab：控件里还是旧文字，会把刚套用的值写回去）
    loadTabInto(state, tab);
    return "已套用品牌档案 " + brands[index].brand + "（来源：" + loaded.profile.source + "）";
}

// 按控件 id 找本页的控件
DuiCtl findControl(DialogState& state, const char* id)
{
    if (state.current < 0)
    {
        return nullptr;
    }
    const TabSpec* tabSpec = kTabs[state.current];
    if (tabSpec == nullptr || tabSpec->controls == nullptr)
    {
        return nullptr;
    }
    TabPageState& page = state.pages[static_cast<std::size_t>(state.current)];
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        if (tabSpec->controls[i].id != nullptr && std::string(tabSpec->controls[i].id) == id)
        {
            return page.controls[static_cast<std::size_t>(i)];
        }
    }
    return nullptr;
}

// 防篡改清单的删除。SC 图纸里这份清单带右键菜单「删除 / 删除所有」
// （Tampering_menu），这里照做：清单空了就把 verifyIntegrity 关掉 ——
// 否则部署端会以「要求校验但列表为空」拒绝执行，等于把自己锁死。
void deleteTamperEntries(DialogState& state, DuiCtl list, bool all)
{
    if (state.cfg == nullptr || list == nullptr)
    {
        return;
    }
    int removed = 0;
    if (all)
    {
        removed = static_cast<int>(state.cfg->deploy.tamperFiles.size());
        state.cfg->deploy.tamperFiles.clear();
    }
    else
    {
        const int selected = duiListSelected(list);
        if (selected >= 0 && selected < static_cast<int>(state.cfg->deploy.tamperFiles.size()))
        {
            state.cfg->deploy.tamperFiles.erase(state.cfg->deploy.tamperFiles.begin() + selected);
            removed = 1;
        }
    }
    if (removed == 0)
    {
        if (DuiCtl hint = findControl(state, "Lab_TamperinguseTip"); hint != nullptr && !all)
        {
            duiSetText(hint, L"先在清单里选一条再删除");
        }
        return;
    }
    if (state.cfg->deploy.tamperFiles.empty())
    {
        state.cfg->deploy.verifyIntegrity = false;
    }
    state.saved = true;
    fillTamperList(list, *state.cfg);
    if (DuiCtl hint = findControl(state, "Lab_TamperinguseTip"); hint != nullptr)
    {
        const std::string text = "已删除 " + std::to_string(removed) + " 条，剩 " +
            std::to_string(state.cfg->deploy.tamperFiles.size()) + " 条";
        duiSetText(hint, wide(text.c_str()));
    }
}

// 虚拟内存页的状态行：说清当前是哪种大小方式。
// 两个单选都不选 = 由系统管理 —— 这个状态没有专门控件，只能在这里讲明白。
void refreshPagefileStatus(DialogState& state)
{
    if (state.current < 0 || std::string(kTabs[state.current]->id) != "MlSkinTabSheet7")
    {
        return;
    }
    DuiCtl multiplier = findControl(state, "Rb_PageFilevarValue");
    DuiCtl fixed = findControl(state, "Rb_PageFileconstValue");
    const bool isMultiplier = multiplier != nullptr && duiChecked(multiplier);
    const bool isFixed = fixed != nullptr && duiChecked(fixed);
    std::string text;
    if (!isMultiplier && !isFixed)
    {
        text = "当前：由系统管理大小（两个都不选）";
    }
    else if (isMultiplier)
    {
        text = "当前：按物理内存的倍数";
    }
    else
    {
        text = "当前：固定值（MB）";
    }
    if (DuiCtl status = findControl(state, "Lab_Tip_MovePagefile"); status != nullptr)
    {
        duiSetText(status, wide(text.c_str()));
    }
}

// 「开启快捷键启动程序功能」勾选框控制 Gb_Hotkeyinfo 那一组能否编辑。
// SC 的 Cb_OpenhotkeyClick 就是干这个的：不勾的时候三格是灰的。
// 用名字前缀判断，避免再维护一份控件清单。
// 按「页签 + 控件名」找控件。findControl 用的是 state.current，
// 而重装控件时当前页可能还没切过来，所以这里单独一份按 tab 查的。
DuiCtl controlOnPage(DialogState& state, int tab, const char* id)
{
    if (tab < 0 || tab >= kTabCount || kTabs[tab] == nullptr || kTabs[tab]->controls == nullptr)
    {
        return nullptr;
    }
    const TabSpec* tabSpec = kTabs[tab];
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        if (std::string(tabSpec->controls[i].id) == id)
        {
            return state.pages[static_cast<std::size_t>(tab)].controls[static_cast<std::size_t>(i)];
        }
    }
    return nullptr;
}

// [Support Information] 那几行的正文。界面上是只读展示，写进 oeminfo.ini 的是同一份，
// 所以这里一处拼、两处用。
std::string supportInfoText(
    const std::string& provider, const std::string& phone, const std::string& hours, const std::string& url
)
{
    std::string text;
    const auto add = [&text](const char* label, const std::string& value) {
        if (value.empty())
        {
            return;
        }
        if (!text.empty())
        {
            text += "\r\n";
        }
        text += label;
        text += value;
    };
    add("技术支持：", provider);
    add("服务电话：", phone);
    add("服务时间：", hours);
    add("网站：", url);
    if (text.empty())
    {
        return "（厂商名称/服务电话/服务时间/网址 都没填，oeminfo.ini 里不会生成 [Support Information]）";
    }
    text += "\r\n\r\n（以上几行会被写进 %SystemRoot%\\system32\\oeminfo.ini 的 [Support Information]）";
    return text;
}

// 只读框跟着编辑框走：用户改了电话/时间/网址还没保存时，这里也该显示新值。
void refreshOemSupportMemo(DialogState& state, int tab)
{
    DuiCtl memo = controlOnPage(state, tab, "MM_Supportinfo");
    if (memo == nullptr)
    {
        return;
    }
    const auto textOf = [&state, tab](const char* id) -> std::string {
        DuiCtl handle = controlOnPage(state, tab, id);
        return handle == nullptr ? std::string() : narrow(duiText(handle));
    };
    const std::string provider = state.cfg == nullptr ? std::string() : state.cfg->oem.supportProvider;
    const std::string text =
        supportInfoText(provider, textOf("Ed_OemTel"), textOf("Ed_Oemservicetime"), textOf("Ed_OemUrl"));
    duiSetText(memo, wide(text.c_str()));
}

bool isHotkeyGroupControl(const std::string& id)
{
    static const char* const kPrefixes[] = {
        "Gb_Hotkeyinfo", "Lab_Hotkey", "Ed_Hotkey", "Cb_Hotkey", "Btn_Hotkey"
    };
    for (const char* prefix : kPrefixes)
    {
        if (id.rfind(prefix, 0) == 0)
        {
            return true;
        }
    }
    return false;
}

void updateHotkeyEnablement(DialogState& state, int tab)
{
    if (tab < 0 || tab >= kTabCount || state.cfg == nullptr)
    {
        return;
    }
    const TabSpec* tabSpec = kTabs[tab];
    if (tabSpec == nullptr || tabSpec->controls == nullptr)
    {
        return;
    }
    TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
    bool enabled = state.cfg->deploy.enableHotkeys;
    // 以界面上那个勾选框的实时状态为准：勾了还没保存时，编辑框也该是能填的
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const ControlSpec& spec = tabSpec->controls[i];
        if (spec.binding != nullptr && std::string(spec.binding) == "deploy.enableHotkeys")
        {
            DuiCtl box = page.controls[static_cast<std::size_t>(i)];
            if (box != nullptr)
            {
                enabled = duiChecked(box);
            }
            break;
        }
    }
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const ControlSpec& spec = tabSpec->controls[i];
        if (!isHotkeyGroupControl(spec.id))
        {
            continue;
        }
        DuiCtl handle = page.controls[static_cast<std::size_t>(i)];
        if (handle != nullptr)
        {
            duiSetEnabled(handle, enabled);
        }
    }
}

void loadTabInto(DialogState& state, int tab)
{
    if (tab < 0 || tab >= kTabCount || state.cfg == nullptr)
    {
        return;
    }
    const TabSpec* tabSpec = kTabs[tab];
    TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
    if (tabSpec == nullptr || tabSpec->controls == nullptr)
    {
        return;
    }

    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const ControlSpec& spec = tabSpec->controls[i];
        DuiCtl handle = page.controls[static_cast<std::size_t>(i)];
        if (handle == nullptr)
        {
            continue;
        }
        const std::string kind = spec.kind;
        if (kind == "memo")
        {
            // 「技术支持信息」把要写进 oeminfo.ini [Support Information] 的几行原样列出来。
            // 内容按控件当前文字算（本页编辑框在它前面装载），所以它永远是「真的会被写进去的」
            // 那一份，不会和配置不一致。
            refreshOemSupportMemo(state, tab);
        }
        else if (kind == "list")
        {
            if (std::string(spec.id) == "Lv_Hotfix")
            {
                // 补丁目录不持久化到配置（SC 也不写进 Scset.ini），清单在浏览/安装时填
            }
            else
            {
                fillTamperList(handle, *state.cfg);
            }
        }
        else if (kind == "edit" || kind == "number")
        {
            std::string value;
            bool flag = false;
            if (spec.binding != nullptr && *spec.binding != '\0' &&
                readBinding(spec.binding, *state.cfg, value, flag) == BindResult::Ok)
            {
                duiSetText(handle, wide(value.c_str()));
            }
        }
        else if (kind == "check")
        {
            bool flag = false;
            std::string ignored;
            const bool bound = spec.binding != nullptr && *spec.binding != '\0' &&
                readBinding(spec.binding, *state.cfg, ignored, flag) == BindResult::Ok;
            duiSetChecked(handle, bound && flag);
        }
        else if (kind == "radio")
        {
            std::string value;
            bool flag = false;
            bool checked = false;
            if (spec.binding != nullptr && *spec.binding != '\0' &&
                readBinding(spec.binding, *state.cfg, value, flag) == BindResult::Ok)
            {
                // 单选有两种绑定形态：布尔（smart/diy）与字符串（mode）
                const std::string want = spec.radioValue == nullptr ? std::string() : spec.radioValue;
                if (want == "smart" || want == "diy")
                {
                    checked = (want == "smart") == flag;
                }
                else
                {
                    checked = value == want;
                }
            }
            duiSetChecked(handle, checked);
        }
        else if (kind == "combo")
        {
            // 「预设品牌标识」的条目来自档案目录，不是图纸里的静态 Items.Strings
            if (std::string(spec.id) == "Cb_OemManufacturerlist")
            {
                fillBrandCombo(state, handle);
                continue;
            }
            std::string value;
            bool flag = false;
            if (spec.binding != nullptr && *spec.binding != '\0' &&
                readBinding(spec.binding, *state.cfg, value, flag) == BindResult::Ok && !value.empty())
            {
                const int index = duiComboFind(handle, wide(value.c_str()));
                if (index >= 0)
                {
                    duiComboSetIndex(handle, index);
                }
            }
        }
    }
    updateHotkeyEnablement(state, tab);
    page.dirty = false;
    page.loaded = true;
}

// 把当前页签的控件写回配置。返回 false = 校验没过（原因写进状态行）。
bool saveTab(DialogState& state, int tab, std::string& error)
{
    if (tab < 0 || tab >= kTabCount || state.cfg == nullptr)
    {
        error = "页签下标越界";
        return false;
    }
    const TabSpec* tabSpec = kTabs[tab];
    TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
    if (tabSpec == nullptr || tabSpec->controls == nullptr)
    {
        error = "本页尚未实现，没有可保存的内容";
        return false;
    }

    // 先收集，校验通过才落地 —— 半途失败会把配置改成「一部分新一部分旧」的状态，
    // 那比不保存更难查。这里用一份配置副本做暂存。
    config::Config staged = *state.cfg;

    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const ControlSpec& spec = tabSpec->controls[i];
        DuiCtl handle = page.controls[static_cast<std::size_t>(i)];
        if (handle == nullptr || spec.binding == nullptr || *spec.binding == '\0')
        {
            continue;
        }
        const std::string kind = spec.kind;
        if (kind == "edit" || kind == "number")
        {
            const std::string value = narrow(duiText(handle));
            if (kind == "number" && !value.empty() && toInt(value, -1) < 0)
            {
                error = std::string("『") + spec.text + "』只能填非负整数";
                return false;
            }
            writeBinding(spec.binding, value, false, false, staged);
        }
        else if (kind == "check")
        {
            const bool checked = duiChecked(handle);
            writeBinding(spec.binding, std::string(), checked, true, staged);
        }
        else if (kind == "radio")
        {
            if (!duiChecked(handle))
            {
                continue; // 只写选中的那个，未选中的不动
            }
            const std::string want = spec.radioValue == nullptr ? std::string() : spec.radioValue;
            if (want == "smart" || want == "diy")
            {
                writeBinding(spec.binding, std::string(), want == "smart", true, staged);
            }
            else
            {
                writeBinding(spec.binding, want, false, true, staged);
            }
        }
        else if (kind == "combo")
        {
            const int index = duiComboCurSel(handle);
            if (index >= 0 && spec.items != nullptr && index < spec.itemCount)
            {
                writeBinding(spec.binding, spec.items[index], false, false, staged);
            }
        }
    }

    // 虚拟内存那页的大小关系要在保存时就拦下来，不然要等到封装前才报错
    if (std::string(tabSpec->id) == "MlSkinTabSheet7")
    {
        // 两个单选都不选 = 由系统管理（图纸没有第三个单选，靠「再点一次取消」到达）
        bool anySizeRadio = false;
        for (int i = 0; i < tabSpec->controlCount; ++i)
        {
            const ControlSpec& candidate = tabSpec->controls[i];
            const std::string group = candidate.radioGroup == nullptr ? std::string() : candidate.radioGroup;
            if (std::string(candidate.kind) != "radio" || group != "pageFileSize")
            {
                continue;
            }
            DuiCtl radio = page.controls[static_cast<std::size_t>(i)];
            if (radio != nullptr && duiChecked(radio))
            {
                anySizeRadio = true;
            }
        }
        if (!anySizeRadio)
        {
            staged.optimization.pageFileSizeMode = "system";
        }

        const config::Optimization& opt = staged.optimization;
        if (opt.pageFileSizeMode == "multiplier" && opt.pageFileMinMultiplier > 0 &&
            opt.pageFileMaxMultiplier > 0 && opt.pageFileMinMultiplier > opt.pageFileMaxMultiplier)
        {
            error = "虚拟内存最小倍数不能大于最大倍数";
            return false;
        }
        if (opt.pageFileSizeMode == "fixed" && opt.pageFileMinFixedMb > 0 && opt.pageFileMaxFixedMb > 0 &&
            opt.pageFileMinFixedMb > opt.pageFileMaxFixedMb)
        {
            error = "虚拟内存最小固定值不能大于最大固定值";
            return false;
        }
    }

    *state.cfg = staged;
    page.dirty = false;
    // 保存后控件内容与配置一致，算「已装载」——否则下次显示会再读一遍配置，
    // 把刚保存的值读回来倒也无害，但页签会闪一下，且未保存判定的语义会乱。
    page.loaded = true;
    state.saved = true;
    return true;
}

void showTab(DialogState& state, int tab)
{
    if (tab < 0 || tab >= kTabCount)
    {
        return;
    }
    for (int i = 0; i < kTabCount; ++i)
    {
        const bool visible = i == tab;
        if (state.host != nullptr)
        {
            // 页签头选中态跟着当前页走
            duiButtonSetActive(state.host->find(tabName(i).c_str()), visible);
        }
        if (i >= static_cast<int>(state.pages.size()))
        {
            continue;
        }
        for (DuiCtl control : state.pages[static_cast<std::size_t>(i)].controls)
        {
            if (control != nullptr)
            {
                duiSetVisible(control, visible);
            }
        }
    }
    state.current = tab;
    if (!state.pages[static_cast<std::size_t>(tab)].loaded)
    {
        loadTabInto(state, tab);
    }
    refreshPagefileStatus(state);
}

void tmffunOnAction(void* ctx, const std::string& id);
void tmffunOnToggle(void* ctx, const std::string& id, bool checked);
void tmffunOnCombo(void* ctx, const std::string& id, int index);
void tmffunOnEdit(void* ctx, const std::string& id, const std::string& text);
void tmffunOnMenu(void* ctx, const std::string& id);

// 建 duilib 内容宿主：页签头 + 18 个页签的全部控件（同一棵树里，按页签切显隐），
// 再按名字把每个控件的令牌收进 state.pages[tab].controls，与旧版 HWND 数组一一对应。
bool buildContent(DialogState& state, HWND parent)
{
    const TabStripLayout layout = layoutTabStrip();
    state.pages.resize(static_cast<std::size_t>(kTabCount));
    for (int tab = 0; tab < kTabCount; ++tab)
    {
        const TabSpec* tabSpec = kTabs[tab];
        TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
        if (tabSpec == nullptr)
        {
            continue;
        }
        page.controls.assign(
            tabSpec->controls == nullptr ? static_cast<std::size_t>(1)
                                         : static_cast<std::size_t>(tabSpec->controlCount),
            nullptr
        );
    }

    DuiPageEvents events;
    events.ctx = &state;
    events.onAction = &tmffunOnAction;
    events.onToggle = &tmffunOnToggle;
    events.onCombo = &tmffunOnCombo;
    events.onEdit = &tmffunOnEdit;
    events.onMenu = &tmffunOnMenu;

    auto* host = new DuiXmlHost();
    if (!host->create(parent, kTmffunClientWidth, kTmffunClientHeight, buildTmffunXml(layout, 0), events))
    {
        delete host;
        return false;
    }
    state.host = host;

    for (int tab = 0; tab < kTabCount; ++tab)
    {
        const TabSpec* tabSpec = kTabs[tab];
        if (tabSpec == nullptr)
        {
            continue;
        }
        TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
        if (tabSpec->controls == nullptr)
        {
            page.controls[0] = host->find(controlName(tab, 0).c_str());
            continue;
        }
        for (int c = 0; c < tabSpec->controlCount; ++c)
        {
            DuiCtl control = host->find(controlName(tab, c).c_str());
            page.controls[static_cast<std::size_t>(c)] = control;
            if (control == nullptr)
            {
                continue;
            }
            const ControlSpec& spec = tabSpec->controls[c];
            const std::string kind = spec.kind;
            if (kind == "combo" && spec.items != nullptr)
            {
                for (int k = 0; k < spec.itemCount; ++k)
                {
                    duiComboAdd(control, wide(spec.items[k]));
                }
            }
            else if (kind == "list")
            {
                // 列头：防篡改清单三列 / 补丁清单三列（行由 loadTabInto 或浏览时填）
                if (spec.id != nullptr && std::string(spec.id) == "Lv_Hotfix")
                {
                    duiListSetData(control, {L"补丁", L"大小", L"状态"}, {});
                }
                else
                {
                    duiListSetData(control, {L"文件", L"MD5", L"说明"}, {});
                }
            }
            if (spec.role != nullptr && std::string(spec.role) == "status")
            {
                page.status = control;
            }
        }
    }
    showTab(state, 0);
    return true;
}

void browseFor(HWND owner, DuiCtl edit)
{
    if (edit == nullptr)
    {
        return;
    }
    BROWSEINFOW info = {};
    info.hwndOwner = owner;
    info.lpszTitle = L"选择转移目录";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST item = ::SHBrowseForFolderW(&info);
    if (item == nullptr)
    {
        return;
    }
    wchar_t path[MAX_PATH] = {};
    if (::SHGetPathFromIDListW(item, path) != FALSE)
    {
        duiSetText(edit, path);
    }
    ::CoTaskMemFree(item);
}

void setStatus(DialogState& state, const std::string& text)
{
    if (state.current < 0)
    {
        return;
    }
    DuiCtl status = state.pages[static_cast<std::size_t>(state.current)].status;
    if (status != nullptr)
    {
        duiSetText(status, wide(text.c_str()));
    }
}

// 一次点击（按钮 / 手动单选）：与旧版 WM_COMMAND 的 BN_CLICKED 分支同一套逻辑，
// 只是句柄换成 duilib 控件令牌，读写换 dui* 门面。
void handleClick(DialogState& state, const std::string& id)
{
    int tab = 0;
    int index = 0;
    if (!parseControlName(id, tab, index))
    {
        return;
    }
    const ControlSpec* spec = specAt(tab, index);
    if (spec == nullptr)
    {
        return;
    }
    const TabSpec* tabSpec = kTabs[tab];
    TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
    DuiCtl handle = page.controls[static_cast<std::size_t>(index)];
    if (std::string(spec->kind) == "radio")
    {
        // 点已选中的那个 = 取消，全部不选由调用方解释（虚拟内存 = 系统管理）
        const bool wasChecked = duiChecked(handle);
        const std::string group = spec->radioGroup == nullptr ? std::string() : spec->radioGroup;
        for (int i = 0; i < tabSpec->controlCount; ++i)
        {
            const ControlSpec& other = tabSpec->controls[i];
            if (std::string(other.kind) != "radio")
            {
                continue;
            }
            const std::string otherGroup = other.radioGroup == nullptr ? std::string() : other.radioGroup;
            if (otherGroup != group)
            {
                continue;
            }
            DuiCtl sibling = page.controls[static_cast<std::size_t>(i)];
            if (sibling != nullptr)
            {
                duiSetChecked(sibling, i == index && !wasChecked);
            }
        }
        page.dirty = true;
        refreshPagefileStatus(state);
        return;
    }
    if (spec->binding != nullptr && std::string(spec->binding) == "deploy.enableHotkeys")
    {
        updateHotkeyEnablement(state, tab);
    }
    const std::string action = spec->action == nullptr ? std::string() : spec->action;
    if (action == "close")
    {
        ::DestroyWindow(state.window);
        return;
    }
    if (action == "save")
    {
        std::string error;
        if (saveTab(state, tab, error))
        {
            setStatus(state, "已保存");
        }
        else
        {
            setStatus(state, "保存失败：" + error);
        }
        return;
    }
    if (action == "hotfixBrowse")
    {
        DuiCtl edit = findControl(state, "Ed_Hotfixpath");
        DuiCtl list = findControl(state, "Lv_Hotfix");
        if (edit == nullptr || list == nullptr)
        {
            return;
        }
        browseFor(state.window, edit);
        const std::string directory = narrow(duiText(edit));
        const osp::hotfix::ScanResult scanned = osp::hotfix::scanDirectory(directory);
        if (!scanned.ok)
        {
            fillHotfixList(list, {});
            setStatus(state, scanned.error);
            return;
        }
        fillHotfixList(list, scanned.packages);
        setStatus(state, "找到 " + std::to_string(scanned.packages.size()) + " 个补丁（.msu / .cab / .exe）");
        return;
    }
    if (action == "hotfixInstall")
    {
        DuiCtl edit = findControl(state, "Ed_Hotfixpath");
        DuiCtl list = findControl(state, "Lv_Hotfix");
        if (edit == nullptr || list == nullptr)
        {
            return;
        }
        const std::string directory = narrow(duiText(edit));
        if (directory.empty())
        {
            showMessageDialog(state.window, "先选择补丁所在目录", MessageKind::Info);
            return;
        }
        const osp::hotfix::Plan plan = osp::hotfix::build(directory, std::string());
        if (!plan.ok)
        {
            showMessageDialog(state.window, plan.error, MessageKind::Info);
            return;
        }
        fillHotfixList(list, plan.packages);
        if (plan.packages.empty())
        {
            showMessageDialog(state.window, "目录里没有 .msu / .cab / .exe 补丁", MessageKind::Info);
            return;
        }
        const osp::hotfix::RunResult result = osp::hotfix::install(plan);
        std::vector<std::string> states(plan.packages.size(), "失败");
        for (std::size_t i = 0; i < plan.packages.size(); ++i)
        {
            for (const std::string& line : result.log)
            {
                if (line.rfind("成功  " + plan.packages[i].name, 0) == 0)
                {
                    states[i] = "已安装";
                    break;
                }
            }
        }
        fillHotfixList(list, plan.packages, states);

        std::string summaryText;
        for (const std::string& line : result.log)
        {
            summaryText += line + "\r\n";
        }
        summaryText += "\r\n";
        if (result.ok)
        {
            // SC 的 Installhotfixed 原文
            summaryText += std::to_string(result.installed) + " 个补丁已安装完成,请重启计算机!";
        }
        else
        {
            summaryText += "安装失败（成功 " + std::to_string(result.installed) + "，失败 " +
                std::to_string(result.failed) + "）";
        }
        setStatus(state, result.ok ? "补丁安装完成" : "补丁安装有失败项");
        showMessageDialog(state.window, summaryText, MessageKind::Info);
        return;
    }
    if (action == "browseFile")
    {
        // 选一个文件写进本页的 Ed_Tampering（role=tamperPath）
        if (state.current < 0)
        {
            return;
        }
        DuiCtl edit = nullptr;
        for (int i = 0; i < kTabs[state.current]->controlCount; ++i)
        {
            const char* role = kTabs[state.current]->controls[i].role;
            if (role != nullptr && std::string(role) == "tamperPath")
            {
                edit = state.pages[static_cast<std::size_t>(state.current)]
                           .controls[static_cast<std::size_t>(i)];
            }
        }
        if (edit != nullptr)
        {
            wchar_t path[MAX_PATH * 4] = {};
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = state.window;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH * 4;
            ofn.lpstrFilter = L"所有文件\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (::GetOpenFileNameW(&ofn) != FALSE)
            {
                duiSetText(edit, path);
            }
        }
        return;
    }
    if (action == "color")
    {
        // 取色（SC 的 Btn_DM1_FontColorSet 一类）：把选中的颜色写回同一个绑定的编辑框。
        // 颜色统一存 #RRGGBB，和 deploy.fontColor 一致 —— 部署端只用一种解析函数。
        DuiCtl edit = spec->binding == nullptr ? nullptr : findBoundEdit(state, spec->binding);
        if (edit == nullptr)
        {
            setStatus(state, "取色失败：找不到对应的编辑框");
            return;
        }
        COLORREF initial = RGB(240, 240, 240);
        parseHexColorText(narrow(duiText(edit)), initial);
        COLORREF chosen[16] = {initial};
        CHOOSECOLORW picker = {};
        picker.lStructSize = sizeof(picker);
        picker.hwndOwner = state.window;
        picker.rgbResult = initial;
        picker.lpCustColors = chosen;
        picker.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (::ChooseColorW(&picker) != FALSE)
        {
            char text[16] = {};
            std::snprintf(
                text,
                sizeof(text),
                "#%02X%02X%02X",
                GetRValue(picker.rgbResult),
                GetGValue(picker.rgbResult),
                GetBValue(picker.rgbResult)
            );
            duiSetText(edit, wide(text));
            page.dirty = true;
            setStatus(state, std::string("已选颜色 ") + text + "，点保存生效");
        }
        return;
    }
    if (action == "browse")
    {
        // 「浏览」按钮两种形态：
        //   有绑定（进度条自定义图片 / 快捷键程序路径）→ 选文件写进绑定的那个编辑框；
        //   没绑定（转移文档 / 收藏夹的目录按钮）→ 选目录写进本页的路径编辑框。
        const bool bound = spec->binding != nullptr && *spec->binding != '\0';
        if (bound)
        {
            DuiCtl edit = findBoundEdit(state, spec->binding);
            if (edit != nullptr)
            {
                wchar_t path[MAX_PATH * 4] = {};
                OPENFILENAMEW ofn = {};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = state.window;
                ofn.lpstrFile = path;
                ofn.nMaxFile = MAX_PATH * 4;
                ofn.lpstrFilter = L"图片文件\0*.bmp;*.png;*.jpg;*.jpeg\0所有文件\0*.*\0";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (::GetOpenFileNameW(&ofn) != FALSE)
                {
                    duiSetText(edit, path);
                    page.dirty = true;
                }
            }
            return;
        }
        DuiCtl edit = nullptr;
        for (DuiCtl control : page.controls)
        {
            if (control != nullptr && std::string(duiClass(control)) == "ScEdit" && edit == nullptr)
            {
                edit = control;
            }
        }
        if (edit != nullptr)
        {
            browseFor(state.window, edit);
        }
        return;
    }
    if (action == "browseOemLogo")
    {
        // 厂商图片：只选文件，路径写进 oem.logo
        DuiCtl edit = findBoundEdit(state, "oem.logo");
        if (edit != nullptr)
        {
            wchar_t path[MAX_PATH * 4] = {};
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = state.window;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH * 4;
            // 只认 BMP：系统属性读的就是 .bmp，选个 jpg 进来等于「存了不生效」
            ofn.lpstrFilter = L"位图(*.bmp)\0*.bmp\0所有文件\0*.*\0";
            ofn.lpstrDefExt = L"bmp";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (::GetOpenFileNameW(&ofn) != FALSE)
            {
                duiSetText(edit, path);
            }
        }
        return;
    }
    if (action == "browseOemMenuIcon")
    {
        // 开始菜单项的图标：Windows 只认 .ico，所以过滤器给 .ico
        DuiCtl edit = findBoundEdit(state, "oem.menuIcon");
        if (edit != nullptr)
        {
            wchar_t path[MAX_PATH * 4] = {};
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = state.window;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH * 4;
            ofn.lpstrFilter = L"图标(*.ico)\0*.ico\0所有文件\0*.*\0";
            ofn.lpstrDefExt = L"ico";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (::GetOpenFileNameW(&ofn) != FALSE)
            {
                duiSetText(edit, path);
                page.dirty = true;
            }
        }
        return;
    }
    if (action == "oemPreview")
    {
        // 预览：把当前配置会生成的 OEM 段落原样摆出来，让人自己看
        std::string error;
        if (!saveTab(state, state.current, error))
        {
            setStatus(state, "预览前先修正：" + error);
            return;
        }
        const std::string preview = osp::oem::buildPreviewText(
            state.cfg->oem, state.cfg->systemInfo.registeredName, state.cfg->systemInfo.registeredOrg
        );
        showMessageDialog(state.window, preview, MessageKind::Info);
        return;
    }
    if (action == "oemClear")
    {
        // 清除 OEM：清掉 oem 段里所有「会被写进映像」的内容，
        // 但保留档案目录（那是工具设置，不是 OEM 内容），也不动注册姓名/单位
        // （它们与「系统信息」页共用，清这里等于清别的页）。
        //
        // 这里**不能**调 saveTab：saveTab 会照着还留着旧文字的编辑框把值写回去，
        // 清洗动作等于没做（上一版就是这么错的）。正确顺序是
        // 「清配置 → 按配置重装控件」。
        const std::string profileDir = state.cfg->oem.profileDir;
        state.cfg->oem = osp::config::OemSettings{};
        state.cfg->oem.profileDir = profileDir;
        loadTabInto(state, state.current);
        page.dirty = false;
        setStatus(
            state,
            "已清除 OEM 信息（厂商/型号/支持/图片/IE "
            "标题与底部/开始菜单）；注册姓名与单位属于系统信息页，未动"
        );
        return;
    }
    if (action == "tamperAdd")
    {
        addTamperEntry(state);
        return;
    }
}

void tmffunOnAction(void* ctx, const std::string& id)
{
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr)
    {
        return;
    }
    // 页签头（t<序号>）：切页
    if (id.size() >= 2 && id[0] == 't' && id[1] >= '0' && id[1] <= '9')
    {
        showTab(*state, std::atoi(id.c_str() + 1));
        return;
    }
    handleClick(*state, id);
}

void tmffunOnToggle(void* ctx, const std::string& id, bool checked)
{
    (void)checked;
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr)
    {
        return;
    }
    int tab = 0;
    int index = 0;
    if (!parseControlName(id, tab, index))
    {
        return;
    }
    const ControlSpec* spec = specAt(tab, index);
    if (spec == nullptr || std::string(spec->kind) != "check")
    {
        return;
    }
    if (spec->binding != nullptr && std::string(spec->binding) == "deploy.enableHotkeys")
    {
        updateHotkeyEnablement(*state, tab);
    }
}

void tmffunOnCombo(void* ctx, const std::string& id, int index)
{
    (void)index;
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr)
    {
        return;
    }
    int tab = 0;
    int control = 0;
    if (!parseControlName(id, tab, control))
    {
        return;
    }
    const ControlSpec* spec = specAt(tab, control);
    if (spec == nullptr || spec->id == nullptr)
    {
        return;
    }
    // 品牌下拉选一项就立刻套用档案（SC 的 Cb_OemManufacturerlist OnChange 就是这个）。
    if (std::string(spec->id) == "Cb_OemManufacturerlist")
    {
        DuiCtl combo =
            state->pages[static_cast<std::size_t>(tab)].controls[static_cast<std::size_t>(control)];
        const std::string brandMessage = applyBrandSelection(*state, tab, combo);
        if (!brandMessage.empty())
        {
            setStatus(*state, brandMessage);
        }
        refreshOemSupportMemo(*state, tab);
    }
}

void tmffunOnEdit(void* ctx, const std::string& id, const std::string& text)
{
    (void)text;
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr)
    {
        return;
    }
    int tab = 0;
    int control = 0;
    if (!parseControlName(id, tab, control))
    {
        return;
    }
    const ControlSpec* spec = specAt(tab, control);
    if (spec == nullptr || spec->id == nullptr)
    {
        return;
    }
    const std::string editId = spec->id;
    if (editId == "Ed_OemTel" || editId == "Ed_Oemservicetime" || editId == "Ed_OemUrl")
    {
        refreshOemSupportMemo(*state, tab);
    }
}

void tmffunOnMenu(void* ctx, const std::string& id)
{
    // 防篡改清单的右键菜单：删除 / 删除所有（对应图纸的 Tampering_menu）
    auto* state = static_cast<DialogState*>(ctx);
    if (state == nullptr)
    {
        return;
    }
    int tab = 0;
    int control = 0;
    if (!parseControlName(id, tab, control))
    {
        return;
    }
    const ControlSpec* spec = specAt(tab, control);
    if (spec == nullptr || spec->id == nullptr || std::string(spec->id) != "Lv_Tampering")
    {
        return;
    }
    DuiCtl list = state->pages[static_cast<std::size_t>(tab)].controls[static_cast<std::size_t>(control)];
    if (list == nullptr)
    {
        return;
    }
    HMENU menu = ::CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    ::AppendMenuW(menu, MF_STRING, kIdcTamperDelete, L"删除(&D)");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, kIdcTamperDeleteAll, L"删除所有(&A)");
    POINT cursor = {};
    ::GetCursorPos(&cursor);
    const int command = ::TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, state->window, nullptr
    );
    ::DestroyMenu(menu);
    if (command == kIdcTamperDelete)
    {
        deleteTamperEntries(*state, list, false);
    }
    else if (command == kIdcTamperDeleteAll)
    {
        deleteTamperEntries(*state, list, true);
    }
}

// 外层仍是原生对话框窗口（标题栏 / 关闭照旧），客户区由 DuiXmlHost 铺 duilib 控件树。
LRESULT CALLBACK tmffunProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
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
        if (!buildContent(*state, wnd))
        {
            return -1;
        }
        return 0;
    }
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

void centerOnOwner(HWND dialog, HWND ownerHwnd)
{
    RECT target = {};
    if (ownerHwnd != nullptr && ::IsWindow(ownerHwnd) != FALSE)
    {
        ::GetWindowRect(ownerHwnd, &target);
    }
    else
    {
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &target, 0);
    }
    RECT self = {};
    ::GetWindowRect(dialog, &self);
    const int x = target.left + ((target.right - target.left) - (self.right - self.left)) / 2;
    const int y = target.top + ((target.bottom - target.top) - (self.bottom - self.top)) / 2;
    ::SetWindowPos(dialog, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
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
    cls.lpfnWndProc = tmffunProc;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"OSPTTmffun";
    if (::RegisterClassExW(&cls) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    registered = true;
    return true;
}

HWND createWindow(void* ownerHwnd, DialogState* state, bool visible, bool withOwner)
{
    if (!ensureClass())
    {
        return nullptr;
    }
    RECT rect = {0, 0, kTmffunClientWidth, kTmffunClientHeight};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | (visible ? WS_VISIBLE : 0);
    ::AdjustWindowRectEx(&rect, style, FALSE, WS_EX_DLGMODALFRAME);
    return ::CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"OSPTTmffun",
        L"高级设置",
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

// 打开时把焦点给当前页第一个可编辑控件（否则键盘没有落点，Tab 走不动）
void focusFirstControl(DialogState& state)
{
    if (state.current < 0 || state.host == nullptr)
    {
        return;
    }
    const TabSpec* tabSpec = kTabs[state.current];
    if (tabSpec == nullptr || tabSpec->controls == nullptr)
    {
        return;
    }
    const TabPageState& page = state.pages[static_cast<std::size_t>(state.current)];
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const std::string kind = tabSpec->controls[i].kind;
        if (kind == "edit" || kind == "number" || kind == "check" || kind == "radio" || kind == "combo" ||
            kind == "button")
        {
            DuiCtl control = page.controls[static_cast<std::size_t>(i)];
            if (control != nullptr && duiIsVisible(control) && duiIsEnabled(control))
            {
                duiFocus(control);
                return;
            }
        }
    }
}

} // namespace

int tmffunTabIndex(const std::string& tabId)
{
    for (int i = 0; i < kTabCount; ++i)
    {
        if (tabId == kTabs[i]->id)
        {
            return i;
        }
    }
    return -1;
}

bool showTmffunDialog(void* ownerHwnd, config::Config& cfg, int initialTab)
{
    DialogState state;
    state.cfg = &cfg;

    HWND dialog = createWindow(ownerHwnd, &state, true, true);
    if (dialog == nullptr)
    {
        return false;
    }
    if (initialTab >= 0 && initialTab < kTabCount && state.host != nullptr)
    {
        showTab(state, initialTab);
    }
    focusFirstControl(state);
    centerOnOwner(dialog, static_cast<HWND>(ownerHwnd));
    ::EnableWindow(static_cast<HWND>(ownerHwnd), FALSE);

    MSG message = {};
    while (!state.closed && ::GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        // Tab 切焦点 / 快捷键走 duilib 的预翻译（原来靠 IsDialogMessageW）
        if (duiTranslateMessage(&message))
        {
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
    return state.saved;
}

bool smokeTmffunDialog(void* ownerHwnd, config::Config& cfg, std::string& detail)
{
    DialogState state;
    state.cfg = &cfg;
    HWND dialog = createWindow(ownerHwnd, &state, false, false);
    if (dialog == nullptr)
    {
        detail = "创建 TMFFUN 失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }

    RECT client = {};
    ::GetClientRect(dialog, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width != kTmffunClientWidth || height != kTmffunClientHeight)
    {
        detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，期望 740x400";
        ::DestroyWindow(dialog);
        return false;
    }

    if (kTabs == nullptr || kTabCount < 18)
    {
        detail = "页签数 " + std::to_string(kTabCount) + "，图纸是 18 个以上";
        ::DestroyWindow(dialog);
        return false;
    }

    // 页签头与全部控件都走 duilib（ScTab / Sc* 自绘）：18 个页签头一个不能少，
    // 且必须不再是系统的 Tab 控件（逻辑页签 = 我们的 ScTab，不再是 WC_TABCONTROLW）
    if (state.host == nullptr)
    {
        detail = "TMFFUN 的 duilib 内容宿主没建出来";
        ::DestroyWindow(dialog);
        return false;
    }
    for (int tab = 0; tab < kTabCount; ++tab)
    {
        DuiCtl header = state.host->find(tabName(tab).c_str());
        if (header == nullptr)
        {
            detail = "页签头 " + tabName(tab) + " 没建出来";
            ::DestroyWindow(dialog);
            return false;
        }
        if (tab == 0 && std::string(duiClass(header)) != "ScTab")
        {
            detail = std::string("页签头不是 duilib 自绘的 ScTab：") + duiClass(header);
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 三个已排页签的控件都要建出来
    const int documents = tmffunTabIndex("MlSkinTabSheet3");
    const int favorites = tmffunTabIndex("MlSkinTabSheet4");
    const int pagefile = tmffunTabIndex("MlSkinTabSheet7");
    if (documents < 0 || favorites < 0 || pagefile < 0)
    {
        detail = "三个已排页签至少缺一个";
        ::DestroyWindow(dialog);
        return false;
    }
    // 页内控件也都是 duilib 自绘（不再是原生 EDIT / COMBOBOX / SysListView32）
    if (DuiCtl saveCtl = state.pages[static_cast<std::size_t>(documents)].status;
        saveCtl != nullptr && std::string(duiClass(saveCtl)) != "ScLabel")
    {
        detail = std::string("状态行不是 duilib 自绘控件：") + duiClass(saveCtl);
        ::DestroyWindow(dialog);
        return false;
    }
    for (int tab : {documents, favorites, pagefile})
    {
        const TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
        for (DuiCtl control : page.controls)
        {
            if (control == nullptr)
            {
                detail = std::string("页签『") + kTabs[tab]->caption + "』有控件没建出来";
                ::DestroyWindow(dialog);
                return false;
            }
        }
    }

    // 摆位核对：智能/指定两个单选的矩形必须与图纸一致
    const TabPageState& documentsPage = state.pages[static_cast<std::size_t>(documents)];
    const RECT smart = duiRect(documentsPage.controls[0]);
    const RECT diy = duiRect(documentsPage.controls[1]);
    // 图纸 19,37 与 19,140（相对页签内容区，这里允许内容区偏移，只校验两者纵向差 103）
    if (diy.top - smart.top != 103)
    {
        detail = "两个单选的纵向间距 " + std::to_string(diy.top - smart.top) + "，图纸是 103";
        ::DestroyWindow(dialog);
        return false;
    }

    // 保存回写：把「指定转移目录」选上并填一个路径，保存后配置里应当是 diy + 该路径
    DuiCtl radioDiy = documentsPage.controls[1];
    DuiCtl editPath = nullptr;
    for (int i = 0; i < kTabs[documents]->controlCount; ++i)
    {
        if (std::string(kTabs[documents]->controls[i].id) == "Ed_MovePath")
        {
            editPath = documentsPage.controls[static_cast<std::size_t>(i)];
        }
    }
    if (editPath == nullptr)
    {
        detail = "转移文档页没有 Ed_MovePath";
        ::DestroyWindow(dialog);
        return false;
    }
    duiSetChecked(radioDiy, true);
    duiSetText(editPath, L"D:\\DocsForTest");
    state.current = documents;
    std::string error;
    if (!saveTab(state, documents, error))
    {
        detail = "保存转移文档页失败：" + error;
        ::DestroyWindow(dialog);
        return false;
    }
    if (cfg.optimization.documentsSmart)
    {
        detail = "保存后 documentsSmart 仍是 true，单选没写回去";
        ::DestroyWindow(dialog);
        return false;
    }
    if (cfg.optimization.myDocumentsTarget != "D:\\DocsForTest")
    {
        detail = "保存后 myDocumentsTarget = " + cfg.optimization.myDocumentsTarget;
        ::DestroyWindow(dialog);
        return false;
    }

    // 隐藏页的控件必须隐掉（Tab 不可达、也点不到）：切到收藏夹后，转移文档页的单选不可见
    {
        showTab(state, favorites);
        DuiCtl hiddenRadio = state.pages[static_cast<std::size_t>(documents)].controls[0];
        DuiCtl visibleRadio = state.pages[static_cast<std::size_t>(favorites)].controls[0];
        if (duiIsVisible(hiddenRadio))
        {
            detail = "隐藏页的控件还是可见的（Tab / 鼠标会落到不存在的页上）";
            ::DestroyWindow(dialog);
            return false;
        }
        if (!duiIsVisible(visibleRadio))
        {
            detail = "当前页的控件不可见";
            ::DestroyWindow(dialog);
            return false;
        }
        showTab(state, documents);
    }

    // 真点一次页签上的「保存」按钮：控件必须真的响应点击（经 duilib 通知回传）
    {
        DuiCtl saveButton = findControl(state, "Btn_MoveDocuments_Save");
        if (saveButton == nullptr)
        {
            detail = "转移文档页没有保存按钮";
            ::DestroyWindow(dialog);
            return false;
        }
        cfg.optimization.myDocumentsTarget.clear();
        DuiCtl editor = findControl(state, "Ed_MovePath");
        duiSetText(editor, L"D:\\点按钮写入");
        duiClick(saveButton);
        if (cfg.optimization.myDocumentsTarget != "D:\\点按钮写入")
        {
            detail = "点「保存」按钮没有落到配置（按钮点击没回传）";
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 虚拟内存大小：两个都不选 = 由系统管理（再点一次已选中的单选）
    {
        showTab(state, pagefile); // findControl 按当前页找，且点击要落在可见控件上
        DuiCtl radioFixed = findControl(state, "Rb_PageFileconstValue");
        DuiCtl radioMultiplier = findControl(state, "Rb_PageFilevarValue");
        if (radioFixed == nullptr || radioMultiplier == nullptr)
        {
            detail = "虚拟内存页缺少大小单选";
            ::DestroyWindow(dialog);
            return false;
        }
        // 先选「固定值」并保存
        duiSetChecked(radioFixed, true);
        duiSetChecked(radioMultiplier, false);
        if (DuiCtl fixedMin = findControl(state, "Ed_PageFileCMinisize"); fixedMin != nullptr)
        {
            duiSetText(fixedMin, L"4096");
        }
        if (DuiCtl fixedMax = findControl(state, "Ed_PageFileCMaxsize"); fixedMax != nullptr)
        {
            duiSetText(fixedMax, L"8192");
        }
        if (!saveTab(state, pagefile, error) || cfg.optimization.pageFileSizeMode != "fixed")
        {
            detail = "选固定值没保存成：" + error;
            ::DestroyWindow(dialog);
            return false;
        }
        // 再点一次同一个单选 -> 取消 -> 保存成 system
        duiClick(radioFixed);
        if (!saveTab(state, pagefile, error))
        {
            detail = "取消选中后保存失败：" + error;
            ::DestroyWindow(dialog);
            return false;
        }
        if (cfg.optimization.pageFileSizeMode != "system")
        {
            detail = "再点一次单选没回到系统管理，mode=" + cfg.optimization.pageFileSizeMode;
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 切页签不能丢未保存的输入：改了转移文档的路径，切走再切回来要还在
    {
        DuiCtl pathEdit = nullptr;
        for (int i = 0; i < kTabs[documents]->controlCount; ++i)
        {
            if (std::string(kTabs[documents]->controls[i].id) == "Ed_MovePath")
            {
                pathEdit = documentsPage.controls[static_cast<std::size_t>(i)];
            }
        }
        if (pathEdit == nullptr)
        {
            detail = "转移文档页没有 Ed_MovePath（切页签检查）";
            ::DestroyWindow(dialog);
            return false;
        }
        duiSetText(pathEdit, L"D:\\未保存也要留着");
        showTab(state, favorites);
        showTab(state, documents);
        if (narrow(duiText(pathEdit)) != "D:\\未保存也要留着")
        {
            detail = "切页签把未保存的输入丢了：" + narrow(duiText(pathEdit));
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 虚拟内存页的校验：最小倍数大于最大倍数要拦住
    const TabPageState& pagePage = state.pages[static_cast<std::size_t>(pagefile)];
    DuiCtl minMult = nullptr;
    DuiCtl maxMult = nullptr;
    DuiCtl radioMult = nullptr;
    for (int i = 0; i < kTabs[pagefile]->controlCount; ++i)
    {
        const std::string id = kTabs[pagefile]->controls[i].id;
        if (id == "Ed_PageFileVMinisize")
        {
            minMult = pagePage.controls[static_cast<std::size_t>(i)];
        }
        else if (id == "Ed_PageFileVMaxsize")
        {
            maxMult = pagePage.controls[static_cast<std::size_t>(i)];
        }
        else if (id == "Rb_PageFilevarValue")
        {
            radioMult = pagePage.controls[static_cast<std::size_t>(i)];
        }
    }
    if (minMult == nullptr || maxMult == nullptr || radioMult == nullptr)
    {
        detail = "虚拟内存页缺少倍数相关控件";
        ::DestroyWindow(dialog);
        return false;
    }
    duiSetChecked(radioMult, true);
    duiSetText(minMult, L"4");
    duiSetText(maxMult, L"2");
    if (saveTab(state, pagefile, error))
    {
        detail = "最小倍数 4 > 最大倍数 2 竟然保存成功";
        ::DestroyWindow(dialog);
        return false;
    }
    if (error.find("最小倍数") == std::string::npos)
    {
        detail = "拦截了但原因写的是：" + error;
        ::DestroyWindow(dialog);
        return false;
    }

    // 倍数额必须接受小数：SC 的这两个框是浮点（1.5 倍是常见写法），
    // 用 toInt 会把它悄悄截成 1 —— 那种「看着存了、其实少一半」的错最难查。
    duiSetText(minMult, L"1.5");
    duiSetText(maxMult, L"3");
    if (!saveTab(state, pagefile, error))
    {
        detail = "小数倍数保存失败：" + error;
        ::DestroyWindow(dialog);
        return false;
    }
    if (state.cfg->optimization.pageFileMinMultiplier != 1.5)
    {
        detail = "小数倍数被截断了：存成 " + std::to_string(state.cfg->optimization.pageFileMinMultiplier);
        ::DestroyWindow(dialog);
        return false;
    }
    if (state.cfg->optimization.pageFileSizeMode != "multiplier")
    {
        detail = "保存倍数后模式不是 multiplier：" + state.cfg->optimization.pageFileSizeMode;
        ::DestroyWindow(dialog);
        return false;
    }

    // 预置IP 页：随机模式的网段基址与末段范围要落回配置
    const int ipTab = tmffunTabIndex("MlSkinTabSheet6");
    if (ipTab < 0)
    {
        detail = "找不到预置IP页";
        ::DestroyWindow(dialog);
        return false;
    }
    const TabPageState& ipPage = state.pages[static_cast<std::size_t>(ipTab)];
    DuiCtl radioRandom = nullptr;
    DuiCtl editBase = nullptr;
    DuiCtl editFrom = nullptr;
    DuiCtl editTo = nullptr;
    for (int i = 0; i < kTabs[ipTab]->controlCount; ++i)
    {
        const std::string id = kTabs[ipTab]->controls[i].id;
        DuiCtl handle = ipPage.controls[static_cast<std::size_t>(i)];
        if (id == "Rb_SetRandomip")
        {
            radioRandom = handle;
        }
        else if (id == "Ed_ips")
        {
            editBase = handle;
        }
        else if (id == "Ed_Startip")
        {
            editFrom = handle;
        }
        else if (id == "Ed_Endip")
        {
            editTo = handle;
        }
    }
    if (radioRandom == nullptr || editBase == nullptr || editFrom == nullptr || editTo == nullptr)
    {
        detail = "预置IP页缺少随机模式相关控件";
        ::DestroyWindow(dialog);
        return false;
    }
    duiSetChecked(radioRandom, true);
    duiSetText(editBase, L"192.168.1");
    duiSetText(editFrom, L"2");
    duiSetText(editTo, L"254");
    state.current = ipTab;
    if (!saveTab(state, ipTab, error))
    {
        detail = "保存预置IP页失败：" + error;
        ::DestroyWindow(dialog);
        return false;
    }
    if (cfg.optimization.ipMode != "random" || cfg.optimization.ipRandomBase != "192.168.1" ||
        cfg.optimization.ipRandomOctetStart != 2 || cfg.optimization.ipRandomOctetEnd != 254)
    {
        detail = "预置IP页没写回：mode=" + cfg.optimization.ipMode + " base=" + cfg.optimization.ipRandomBase;
        ::DestroyWindow(dialog);
        return false;
    }

    // 文件锁定页：加一条防篡改记录，MD5 要真的算出来
    const int lockTab = tmffunTabIndex("MlSkinTabSheet12");
    if (lockTab < 0)
    {
        detail = "找不到文件锁定页";
        ::DestroyWindow(dialog);
        return false;
    }
    const TabPageState& lockPage = state.pages[static_cast<std::size_t>(lockTab)];
    DuiCtl pathEdit = nullptr;
    DuiCtl list = nullptr;
    for (int i = 0; i < kTabs[lockTab]->controlCount; ++i)
    {
        const std::string role =
            kTabs[lockTab]->controls[i].role == nullptr ? std::string() : kTabs[lockTab]->controls[i].role;
        if (role == "tamperPath")
        {
            pathEdit = lockPage.controls[static_cast<std::size_t>(i)];
        }
        else if (role == "tamperList")
        {
            list = lockPage.controls[static_cast<std::size_t>(i)];
        }
    }
    if (pathEdit == nullptr || list == nullptr)
    {
        detail = "文件锁定页缺少清单或路径框";
        ::DestroyWindow(dialog);
        return false;
    }
    if (std::string(duiClass(list)) != "ScList")
    {
        detail = std::string("防篡改清单不是 duilib 自绘列表：") + duiClass(list);
        ::DestroyWindow(dialog);
        return false;
    }

    // 用自身可执行文件当样本：它一定存在、一定能读
    wchar_t selfPath[MAX_PATH] = {};
    if (::GetModuleFileNameW(nullptr, selfPath, MAX_PATH) == 0)
    {
        detail = "取不到自身路径，无法验防篡改添加";
        ::DestroyWindow(dialog);
        return false;
    }
    duiSetText(pathEdit, selfPath);
    state.current = lockTab;
    const std::size_t before = cfg.deploy.tamperFiles.size();
    addTamperEntry(state);
    if (cfg.deploy.tamperFiles.size() != before + 1)
    {
        detail = "防篡改条目没加上（当前 " + std::to_string(cfg.deploy.tamperFiles.size()) + " 条）";
        ::DestroyWindow(dialog);
        return false;
    }
    const std::string digest = cfg.deploy.tamperFiles.back().md5;
    if (digest.size() != 32)
    {
        detail = "算出来的 MD5 长度 " + std::to_string(digest.size()) + "，期望 32";
        ::DestroyWindow(dialog);
        return false;
    }
    // 重复添加要被拦住
    duiSetText(pathEdit, selfPath);
    addTamperEntry(state);
    if (cfg.deploy.tamperFiles.size() != before + 1)
    {
        detail = "同一个文件被重复加入清单";
        ::DestroyWindow(dialog);
        return false;
    }
    if (duiListCount(list) != static_cast<int>(before + 1))
    {
        detail = "清单里显示的行数与配置不一致";
        ::DestroyWindow(dialog);
        return false;
    }

    // 删除：删掉选中的那条，清单要跟着少一行
    state.current = lockTab;
    duiListSelect(list, static_cast<int>(before));
    deleteTamperEntries(state, list, false);
    if (cfg.deploy.tamperFiles.size() != before)
    {
        detail = "删除一条后剩 " + std::to_string(cfg.deploy.tamperFiles.size()) + " 条，应为 " +
            std::to_string(before);
        ::DestroyWindow(dialog);
        return false;
    }
    // 删除所有：清单空时 verifyIntegrity 必须关掉，否则部署端会拒绝执行
    cfg.deploy.tamperFiles.push_back(config::DeploySettings::TamperEntry{});
    deleteTamperEntries(state, list, true);
    if (!cfg.deploy.tamperFiles.empty() || cfg.deploy.verifyIntegrity)
    {
        detail = "删除所有后清单没清空或 verifyIntegrity 仍为真";
        ::DestroyWindow(dialog);
        return false;
    }

    // OEM 页：写回、预览、清除三件事
    const int oemTab = tmffunTabIndex("MlSkinTabSheet10");
    if (oemTab < 0)
    {
        detail = "找不到 OEM 页";
        ::DestroyWindow(dialog);
        return false;
    }
    showTab(state, oemTab);
    DuiCtl oemManufacturer = findBoundEdit(state, "oem.manufacturer");
    DuiCtl oemModel = findBoundEdit(state, "oem.model");
    DuiCtl oemPhone = findBoundEdit(state, "oem.supportPhone");
    DuiCtl oemTitle = findBoundEdit(state, "oem.ieTitle");
    if (oemManufacturer == nullptr || oemModel == nullptr || oemPhone == nullptr || oemTitle == nullptr)
    {
        detail = "OEM 页缺少输入框";
        ::DestroyWindow(dialog);
        return false;
    }
    duiSetText(oemManufacturer, L"TestBrand");
    duiSetText(oemModel, L"Model-X");
    duiSetText(oemPhone, L"400-000-0000");
    duiSetText(oemTitle, L"TestBrand 定制系统");
    if (!saveTab(state, oemTab, error))
    {
        detail = "保存 OEM 页失败：" + error;
        ::DestroyWindow(dialog);
        return false;
    }
    if (cfg.oem.manufacturer != "TestBrand" || cfg.oem.model != "Model-X" ||
        cfg.oem.supportPhone != "400-000-0000" || cfg.oem.ieTitle != "TestBrand 定制系统")
    {
        detail = "OEM 字段没写回：manufacturer=" + cfg.oem.manufacturer + " model=" + cfg.oem.model;
        ::DestroyWindow(dialog);
        return false;
    }

    // 预览文本必须带上刚才填的内容，空配置时要说清「不会生成」。
    // 直接调界面按钮用的那个函数（弹窗是模态的，冒烟里点不了）。
    const std::string preview =
        osp::oem::buildPreviewText(cfg.oem, cfg.systemInfo.registeredName, cfg.systemInfo.registeredOrg);
    if (preview.find("TestBrand") == std::string::npos || preview.find("400-000-0000") == std::string::npos)
    {
        detail = "OEM 预览没带上已填内容";
        ::DestroyWindow(dialog);
        return false;
    }
    const std::string emptyPreview =
        osp::oem::buildPreviewText(config::OemSettings{}, std::string(), std::string());
    if (emptyPreview.find("不会生成") == std::string::npos)
    {
        detail = "OEM 全空时预览没有说明不生成";
        ::DestroyWindow(dialog);
        return false;
    }

    // 预设品牌标识：下拉的条目来自「档案目录」，选一项就把那份 ini 套进各格。
    // 这里造两个品牌，验三件事：下拉真列出它们、选中真的套用、套用后能存回来。
    {
        wchar_t tempPath[MAX_PATH] = {};
        ::GetTempPathW(MAX_PATH, tempPath);
        std::wstring root = std::wstring(tempPath) + L"ospt-brand-smoke";
        const std::wstring brandA = root + L"\\BrandA";
        const std::wstring brandB = root + L"\\BrandB";
        ::SHCreateDirectoryExW(nullptr, root.c_str(), nullptr);
        ::SHCreateDirectoryExW(nullptr, brandA.c_str(), nullptr);
        ::SHCreateDirectoryExW(nullptr, brandB.c_str(), nullptr);
        const auto writeIni = [](const std::wstring& path, const char* text) {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << text;
        };
        writeIni(
            brandA + L"\\nt6.ini",
            "[Support]\r\nUrl=http://brand-a.example\r\nTel=400-111-1111\r\nStime=9*5\r\n"
            "[General_CHS]\r\nManufacturer=品牌甲\r\nModel=型号甲\r\n"
        );
        writeIni(brandB + L"\\nt5.ini", "[General]\r\nManufacturer=品牌乙\r\nModel=型号乙\r\n");

        cfg.oem.profileDir = narrow(root.c_str());
        cfg.oem.presetBrand.clear();
        loadTabInto(state, oemTab);
        DuiCtl brandCombo = findControl(state, "Cb_OemManufacturerlist");
        if (brandCombo == nullptr)
        {
            detail = "OEM 页没有「预设品牌标识」下拉";
            ::DestroyWindow(dialog);
            return false;
        }
        const int brandCount = duiComboCount(brandCombo);
        if (brandCount != 3)
        {
            detail = "预设品牌下拉应有 3 项（不预设 + 两个品牌），实际 " + std::to_string(brandCount);
            ::DestroyWindow(dialog);
            return false;
        }
        // 选中第 1 项（第一个品牌 BrandA），走 duilib 的下拉选择通知
        duiComboSelect(brandCombo, 1);
        pumpUiMessages(2);
        if (cfg.oem.manufacturer != "品牌甲" || cfg.oem.model != "型号甲")
        {
            detail = "选品牌没套用档案：manufacturer=" + cfg.oem.manufacturer + " model=" + cfg.oem.model;
            ::DestroyWindow(dialog);
            return false;
        }
        if (cfg.oem.supportPhone != "400-111-1111" || cfg.oem.presetBrand != "BrandA")
        {
            detail = "品牌档案没填全：tel=" + cfg.oem.supportPhone + " preset=" + cfg.oem.presetBrand;
            ::DestroyWindow(dialog);
            return false;
        }
        // 控件里也要真的换成新值（不是只改内存里的配置）
        if (DuiCtl edit = findControl(state, "Ed_OemManufacturer"); edit != nullptr)
        {
            if (narrow(duiText(edit)) != "品牌甲")
            {
                detail = "选品牌后编辑框没更新：" + narrow(duiText(edit));
                ::DestroyWindow(dialog);
                return false;
            }
        }
        // 选回「（不预设）」只清掉记住的品牌键，各格内容保持用户已经填的样子
        duiComboSelect(brandCombo, 0);
        pumpUiMessages(2);
        if (!cfg.oem.presetBrand.empty() || cfg.oem.manufacturer != "品牌甲")
        {
            detail = "选「（不预设）」不该清掉已经套用的内容";
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 真点一次「清除OEM」：oem 段必须真的空、编辑框也要跟着空。
    // 上一版是先清配置再 saveTab，而 saveTab 会照着还留着旧文字的编辑框写回去 ——
    // 清除等于没做，这条断言就是为抓它写的。
    cfg.systemInfo.registeredName = "保留我";
    {
        DuiCtl clearButton = findControl(state, "Btn_OemClear");
        if (clearButton == nullptr)
        {
            detail = "OEM 页没有「清除OEM」按钮";
            ::DestroyWindow(dialog);
            return false;
        }
        duiClick(clearButton);
        pumpUiMessages(2);
        if (!cfg.oem.manufacturer.empty() || !cfg.oem.model.empty() || !cfg.oem.supportPhone.empty() ||
            !cfg.oem.logo.empty() || !cfg.oem.ieTitle.empty() || !cfg.oem.menuName.empty())
        {
            detail = "点「清除OEM」后配置里还留着：" + cfg.oem.manufacturer + "/" + cfg.oem.menuName;
            ::DestroyWindow(dialog);
            return false;
        }
        if (cfg.systemInfo.registeredName != "保留我")
        {
            detail = "清除OEM 把注册姓名也清了（那属于系统信息页）";
            ::DestroyWindow(dialog);
            return false;
        }
        if (DuiCtl manufacturer = findControl(state, "Ed_OemManufacturer"); manufacturer != nullptr)
        {
            if (!duiText(manufacturer).empty())
            {
                detail = std::string("清除OEM 之后编辑框里还写着：") + narrow(duiText(manufacturer));
                ::DestroyWindow(dialog);
                return false;
            }
        }
    }

    // 封装高级设置页：自动登录开关与次数、劫持方式、提示开关、OEM 智能识别
    const int advTab = tmffunTabIndex("MlSkinTabSheet15");
    if (advTab < 0)
    {
        detail = "找不到封装高级设置页";
        ::DestroyWindow(dialog);
        return false;
    }
    state.current = advTab;
    DuiCtl autoLogon = nullptr;
    DuiCtl logonCount = nullptr;
    DuiCtl hijackTerminate = nullptr;
    DuiCtl showTip = nullptr;
    DuiCtl brandInfo = nullptr;
    for (int i = 0; i < kTabs[advTab]->controlCount; ++i)
    {
        const std::string id = kTabs[advTab]->controls[i].id;
        DuiCtl handle = state.pages[static_cast<std::size_t>(advTab)].controls[static_cast<std::size_t>(i)];
        if (id == "SA_Swb_AdminAutoLogon")
        {
            autoLogon = handle;
        }
        else if (id == "SA_Se_Lnum")
        {
            logonCount = handle;
        }
        else if (id == "SA_Rb_hijack_type2")
        {
            hijackTerminate = handle;
        }
        else if (id == "SA_Swb_Showbox")
        {
            showTip = handle;
        }
        else if (id == "SA_Swb_oemlogo")
        {
            brandInfo = handle;
        }
    }
    if (autoLogon == nullptr || logonCount == nullptr || hijackTerminate == nullptr || showTip == nullptr ||
        brandInfo == nullptr)
    {
        detail = "封装高级设置页缺少控件";
        ::DestroyWindow(dialog);
        return false;
    }
    duiSetChecked(autoLogon, true);
    duiSetText(logonCount, L"3");
    duiSetChecked(hijackTerminate, true);
    duiSetChecked(showTip, false);
    duiSetChecked(brandInfo, true);
    if (!saveTab(state, advTab, error))
    {
        detail = "保存封装高级设置页失败：" + error;
        ::DestroyWindow(dialog);
        return false;
    }
    if (!cfg.sysprep.autoLogon || cfg.sysprep.autoLogonCount != 3)
    {
        detail = "自动登录没写回：on=" + std::string(cfg.sysprep.autoLogon ? "1" : "0") +
            " count=" + std::to_string(cfg.sysprep.autoLogonCount);
        ::DestroyWindow(dialog);
        return false;
    }
    if (cfg.deploy.hijackMode != "terminate" || cfg.deploy.hijackShowTip || !cfg.oem.autoBrandInfo)
    {
        detail = "劫持/品牌开关没写回：mode=" + cfg.deploy.hijackMode;
        ::DestroyWindow(dialog);
        return false;
    }

    // 模块2设置页：快捷键启动三格（SC 的 Gb_Hotkeyinfo）+ 已用时间/系统时间。
    // 这里验四件事：控件真的建出来了、勾选框能开关整组、三个槽分别落到自己的位置、
    // 存的键就是 F1..F12 字面量（部署端按这个字符串反查 VK）。
    {
        const int sheet2 = tmffunTabIndex("MlSkinTabSheet2");
        if (sheet2 < 0)
        {
            detail = "找不到模块2设置页";
            ::DestroyWindow(dialog);
            return false;
        }
        showTab(state, sheet2);
        state.current = sheet2;
        DuiCtl openHotkey = findControl(state, "Cb_Openhotkey");
        DuiCtl hotkeyGroup = findControl(state, "Gb_Hotkeyinfo");
        DuiCtl hotkey1Key = findControl(state, "Cb_Hotkey1key");
        DuiCtl hotkey2Tip = findControl(state, "Ed_Hotkey2tip");
        DuiCtl hotkey3Tool = findControl(state, "Ed_Hotkey3Tool");
        if (openHotkey == nullptr || hotkeyGroup == nullptr || hotkey1Key == nullptr ||
            hotkey2Tip == nullptr || hotkey3Tool == nullptr)
        {
            detail = "模块2设置页的快捷键控件没建全";
            ::DestroyWindow(dialog);
            return false;
        }
        // 不勾的时候三格是灰的（SC 的 Cb_OpenhotkeyClick 干的就是这个）
        duiSetChecked(openHotkey, false);
        updateHotkeyEnablement(state, sheet2);
        if (duiIsEnabled(hotkey1Key))
        {
            detail = "没勾「开启快捷键启动程序功能」时快捷键下拉仍是可用的";
            ::DestroyWindow(dialog);
            return false;
        }
        duiSetChecked(openHotkey, true);
        updateHotkeyEnablement(state, sheet2);
        if (!duiIsEnabled(hotkey1Key) || !duiIsEnabled(hotkey2Tip))
        {
            detail = "勾上之后快捷键三格还是灰的";
            ::DestroyWindow(dialog);
            return false;
        }
        // 下拉里必须真是 F1..F12 这 12 项
        if (duiComboCount(hotkey1Key) != 12)
        {
            detail = "快捷键下拉不是 12 项";
            ::DestroyWindow(dialog);
            return false;
        }
        const int foundF12 = duiComboFind(hotkey1Key, L"F12");
        if (foundF12 < 0)
        {
            detail = "快捷键下拉里找不到 F12";
            ::DestroyWindow(dialog);
            return false;
        }
        // 三个槽各填一份，保存后必须分别落到 hotkeys[0..2]
        duiComboSetIndex(hotkey1Key, foundF12);
        if (DuiCtl tip1 = findControl(state, "Ed_Hotkey1tip"); tip1 != nullptr)
        {
            duiSetText(tip1, L"任务管理器");
        }
        if (DuiCtl tool1 = findControl(state, "Ed_Hotkey1Tool"); tool1 != nullptr)
        {
            duiSetText(tool1, L"C:\\Windows\\System32\\taskmgr.exe");
        }
        duiSetText(hotkey2Tip, L"设备管理器");
        if (DuiCtl key2 = findControl(state, "Cb_Hotkey2key"); key2 != nullptr)
        {
            const int foundF2 = duiComboFind(key2, L"F2");
            if (foundF2 >= 0)
            {
                duiComboSetIndex(key2, foundF2);
            }
        }
        if (DuiCtl tool2 = findControl(state, "Ed_Hotkey2Tool"); tool2 != nullptr)
        {
            duiSetText(tool2, L"C:\\Windows\\System32\\devmgmt.msc");
        }
        duiSetText(hotkey3Tool, L"C:\\Windows\\System32\\cmd.exe");
        if (DuiCtl systime = findControl(state, "Cb_DM2systime"); systime != nullptr)
        {
            duiSetChecked(systime, true);
        }
        if (!saveTab(state, sheet2, error))
        {
            detail = "保存模块2设置页失败：" + error;
            ::DestroyWindow(dialog);
            return false;
        }
        if (!cfg.deploy.enableHotkeys)
        {
            detail = "「开启快捷键启动程序功能」没写回";
            ::DestroyWindow(dialog);
            return false;
        }
        if (cfg.deploy.hotkeys[0].key != "F12" || cfg.deploy.hotkeys[0].tip != "任务管理器")
        {
            detail = "第 1 格存成了 " + cfg.deploy.hotkeys[0].key + "/" + cfg.deploy.hotkeys[0].tip;
            ::DestroyWindow(dialog);
            return false;
        }
        if (cfg.deploy.hotkeys[1].key != "F2" ||
            cfg.deploy.hotkeys[1].tool.find("devmgmt.msc") == std::string::npos)
        {
            detail = "第 2 格存成了 " + cfg.deploy.hotkeys[1].key + "/" + cfg.deploy.hotkeys[1].tool;
            ::DestroyWindow(dialog);
            return false;
        }
        if (cfg.deploy.hotkeys[2].tool.find("cmd.exe") == std::string::npos)
        {
            detail = "第 3 格的程序没写回：" + cfg.deploy.hotkeys[2].tool;
            ::DestroyWindow(dialog);
            return false;
        }
        if (!cfg.deploy.showSystemTime)
        {
            detail = "「显示系统当前时间」没写回";
            ::DestroyWindow(dialog);
            return false;
        }
        // 切走再切回来，控件要按配置重新勾上（不是只在第一次装载时对）
        showTab(state, documents);
        showTab(state, sheet2);
        state.current = sheet2;
        if (DuiCtl reopened = findControl(state, "Cb_Openhotkey"); reopened != nullptr)
        {
            if (!duiChecked(reopened))
            {
                detail = "切页签回来「开启快捷键启动程序功能」的勾丢了";
                ::DestroyWindow(dialog);
                return false;
            }
        }
    }

    // OEM 页：注册姓名/单位、IE 底部、开始菜单五项都要能存回来，
    // 且「技术支持信息」那块只读框要真的按当前配置拼出那几行。
    {
        const int oemSheetTab = tmffunTabIndex("MlSkinTabSheet10");
        if (oemSheetTab < 0)
        {
            detail = "找不到 OEM 页";
            ::DestroyWindow(dialog);
            return false;
        }
        showTab(state, oemSheetTab);
        state.current = oemSheetTab;
        struct Sample
        {
            const char* id;
            const char* value;
            const char* field;
        };
        const Sample samples[] = {
            {"Ed_OemRegname", "OSP 注册姓名", "systemInfo.registeredName"},
            {"Ed_OemRegunit", "OSP 注册单位", "systemInfo.registeredOrg"},
            {"Ed_OemTel", "400-000-0000", "oem.supportPhone"},
            {"Ed_Oemietitle", "OSP 定制浏览器", "oem.ieTitle"},
            {"Ed_Oemiebottom", "OSP 内网", "oem.ieBottom"},
            {"Ed_Oemmenu", "OSP 技术支持", "oem.menuName"},
            {"Ed_Oemmenutip", "点这里找我们", "oem.menuTip"},
            {"Ed_Oemmenurk", "OSP 说明", "oem.menuRightClick"},
            {"Ed_Oemmenurun", "https://example.invalid/help", "oem.menuAction"},
            {"Ed_Oemmenupic", "C:\\Windows\\System32\\OemLink.ico", "oem.menuIcon"},
        };
        for (const Sample& sample : samples)
        {
            DuiCtl control = findControl(state, sample.id);
            if (control == nullptr)
            {
                detail = std::string("OEM 页缺少控件 ") + sample.id;
                ::DestroyWindow(dialog);
                return false;
            }
            duiSetText(control, wide(sample.value));
        }
        if (findControl(state, "MM_Supportinfo") == nullptr)
        {
            detail = "OEM 页缺少 MM_Supportinfo";
            ::DestroyWindow(dialog);
            return false;
        }
        if (!saveTab(state, oemSheetTab, error))
        {
            detail = "保存 OEM 页失败：" + error;
            ::DestroyWindow(dialog);
            return false;
        }
        // 技术支持信息：保存后重新装载，只读框要按新配置拼出「服务电话」那一行
        loadTabInto(state, oemSheetTab);
        if (DuiCtl memo = findControl(state, "MM_Supportinfo"); memo != nullptr)
        {
            const std::string memoText = narrow(duiText(memo));
            if (memoText.find("服务电话：") == std::string::npos)
            {
                detail = "技术支持信息框没拼出服务电话：" + memoText;
                ::DestroyWindow(dialog);
                return false;
            }
            // 只读展示：它是自动换行的只读标签，不是可编辑框
            if (std::string(duiClass(memo)) != "ScLabel")
            {
                detail = std::string("技术支持信息框不是只读展示控件：") + duiClass(memo);
                ::DestroyWindow(dialog);
                return false;
            }
        }
        const auto same = [](const std::string& got, const std::string& want) {
            return got == want;
        };
        if (!same(cfg.systemInfo.registeredName, "OSP 注册姓名") ||
            !same(cfg.systemInfo.registeredOrg, "OSP 注册单位"))
        {
            detail =
                "注册姓名/单位没写回：" + cfg.systemInfo.registeredName + "/" + cfg.systemInfo.registeredOrg;
            ::DestroyWindow(dialog);
            return false;
        }
        if (!same(cfg.oem.ieBottom, "OSP 内网") || !same(cfg.oem.ieTitle, "OSP 定制浏览器"))
        {
            detail = "IE 标题/底部没写回：" + cfg.oem.ieTitle + "/" + cfg.oem.ieBottom;
            ::DestroyWindow(dialog);
            return false;
        }
        if (!same(cfg.oem.menuName, "OSP 技术支持") || !same(cfg.oem.menuTip, "点这里找我们") ||
            !same(cfg.oem.menuRightClick, "OSP 说明") ||
            !same(cfg.oem.menuAction, "https://example.invalid/help") ||
            cfg.oem.menuIcon.find("OemLink.ico") == std::string::npos)
        {
            detail = "开始菜单五项没写回：" + cfg.oem.menuName + "/" + cfg.oem.menuAction;
            ::DestroyWindow(dialog);
            return false;
        }
    }

    detail = "客户区 " + std::to_string(width) + "x" + std::to_string(height) + "，" +
        std::to_string(kTabCount) + " 个页签，" + std::to_string(kTabs[documents]->controlCount) + "/" +
        std::to_string(kTabs[favorites]->controlCount) + "/" + std::to_string(kTabs[pagefile]->controlCount) +
        "/" + std::to_string(kTabs[ipTab]->controlCount) + "/" +
        std::to_string(kTabs[lockTab]->controlCount) + "/" + std::to_string(kTabs[oemTab]->controlCount) +
        "/" + std::to_string(kTabs[advTab]->controlCount) +
        " 个控件，保存回写、大小校验、随机网段、防篡改 MD5、OEM 预览与清除、高设开关都对";
    ::DestroyWindow(dialog);
    return true;
}

int captureTmffunShot(const std::string& path, int tab)
{
    config::Config cfg;
    DialogState state;
    state.cfg = &cfg;
    HWND dialog = createWindow(nullptr, &state, false, false);
    if (dialog == nullptr)
    {
        return 1;
    }
    if (tab >= 0 && tab < kTabCount)
    {
        showTab(state, tab);
    }
    // 置顶显示（别切前台）：后台进程 SetForegroundWindow 拿不到前台权，窗口会被
    // 别的程序挡着，抓屏抓到的就不是它
    ::SetWindowPos(dialog, HWND_TOPMOST, 60, 60, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    ::UpdateWindow(dialog);
    pumpUiMessages(5);
    ::Sleep(250);
    pumpUiMessages(3);

    RECT box = {};
    ::GetWindowRect(dialog, &box);
    const int width = box.right - box.left;
    const int height = box.bottom - box.top;
    bool saved = false;
    if (width > 0 && height > 0)
    {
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
        if (bitmap != nullptr && pixels != nullptr)
        {
            const HGDIOBJ old = ::SelectObject(memory, bitmap);
            ::BitBlt(memory, 0, 0, width, height, screen, box.left, box.top, SRCCOPY);
            ::GdiFlush();
            const int rowBytes = ((width * 3 + 3) / 4) * 4;
            std::vector<unsigned char> rows(static_cast<std::size_t>(rowBytes) * height, 0);
            const auto* source = static_cast<const unsigned char*>(pixels);
            for (int y = 0; y < height; ++y)
            {
                for (int x = 0; x < width; ++x)
                {
                    const unsigned char* p = source + (static_cast<std::size_t>(y) * width + x) * 4;
                    unsigned char* out = rows.data() + static_cast<std::size_t>(y) * rowBytes + x * 3;
                    out[0] = p[0];
                    out[1] = p[1];
                    out[2] = p[2];
                }
            }
            BITMAPFILEHEADER header = {};
            header.bfType = 0x4D42;
            header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
            header.bfSize = header.bfOffBits + static_cast<DWORD>(rows.size());
            BITMAPINFOHEADER bmpInfo = {};
            bmpInfo.biSize = sizeof(bmpInfo);
            bmpInfo.biWidth = width;
            bmpInfo.biHeight = height; // 文件里是正高（自下而上）
            bmpInfo.biPlanes = 1;
            bmpInfo.biBitCount = 24; // BMP 里按 24 位存（32 位 DIB 的 alpha 是垃圾）
            std::ofstream out(win7::pathFromUtf8(path), std::ios::binary | std::ios::trunc);
            if (out)
            {
                out.write(reinterpret_cast<const char*>(&header), sizeof(header));
                out.write(reinterpret_cast<const char*>(&bmpInfo), sizeof(bmpInfo));
                // 行序是自上而下存的；BMP 正高要求自下而上 → 逐行倒着写
                for (int y = height - 1; y >= 0; --y)
                {
                    out.write(
                        reinterpret_cast<const char*>(rows.data() + static_cast<std::size_t>(y) * rowBytes),
                        rowBytes
                    );
                }
                saved = out.good();
            }
            ::SelectObject(memory, old);
            ::DeleteObject(bitmap);
        }
        if (memory != nullptr)
        {
            ::DeleteDC(memory);
        }
        ::ReleaseDC(nullptr, screen);
    }
    ::DestroyWindow(dialog);
    pumpUiMessages(2);
    return saved ? 0 : 1;
}

} // namespace osp::ui
