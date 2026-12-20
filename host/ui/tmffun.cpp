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
#include "popups.hpp"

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

constexpr int kIdcTabs = 4300;
constexpr int kIdcFirstControl = 4400;
constexpr int kIdcTamperDelete = 4390;
constexpr int kIdcTamperDeleteAll = 4391;

// 页签条与内容区的相对位置：DFM 里 Mfpage 占满窗体上部，页签内容自己带坐标。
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
    std::vector<HWND> controls;
    HWND status = nullptr;
    bool dirty = false;
    // 只在第一次显示时从配置装载。切页签不再重读，否则正在编辑但没点保存的内容
    // 会被静默丢掉（切一下页签就白打了）。
    bool loaded = false;
};

struct DialogState
{
    config::Config* cfg = nullptr;
    HWND tabs = nullptr;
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

// 哪些控件吃 Tab。创建时据此给 WS_TABSTOP，切换页签时据此把它摘掉 ——
// 摘不掉的话 Tab 会跳到隐藏页的不存在控件上，焦点直接消失。
bool isTabbable(const std::string& kind)
{
    // memo 是只读展示，不进回写路径：它的内容由几个字段算出来，不是用户直接编辑的。
    return kind == "edit" || kind == "number" || kind == "check" || kind == "radio" || kind == "combo" ||
        kind == "button" || kind == "list";
}

HWND createControl(HWND parent, int baseX, int baseY, const ControlSpec& spec, const ControlSpec* groupSpec)
{
    // 控件统一挂在**对话框**上（而不是页签内的中间容器）：按钮/勾选框/单选的
    // WM_COMMAND 只会发给父窗口，挂在 STATIC 容器上的话消息到那就被丢掉了 ——
    // 表现是「按钮看得见但点了没反应」。所以这里把页签内容区的偏移直接加进坐标。
    // 组框里的控件：DFM 的坐标相对组框，组框本身相对页签 —— 两级都要加上
    const int x = baseX + (groupSpec == nullptr ? 0 : groupSpec->x) + spec.x;
    const int y = baseY + (groupSpec == nullptr ? 0 : groupSpec->y) + spec.y;
    const std::wstring text = wide(spec.text);
    const std::string kind = spec.kind;

    DWORD style = WS_CHILD | WS_VISIBLE;
    const wchar_t* cls = L"STATIC";

    if (kind == "label")
    {
        cls = L"STATIC";
        style |= SS_LEFT;
    }
    else if (kind == "group")
    {
        cls = L"BUTTON";
        style |= BS_GROUPBOX;
    }
    else if (kind == "edit" || kind == "number")
    {
        cls = L"EDIT";
        style |= WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP;
        if (kind == "number")
        {
            style |= ES_NUMBER;
        }
    }
    else if (kind == "check")
    {
        cls = L"BUTTON";
        style |= BS_AUTOCHECKBOX | WS_TABSTOP;
    }
    else if (kind == "radio")
    {
        cls = L"BUTTON";
        // 用手动单选而不是 AUTO：图纸里「虚拟内存大小」只有倍数/固定值两个单选，
        // 没有「回到系统管理」的第三个。再点一次已选中的单选就取消勾选，两个都不选
        // 即「由系统管理大小」——不加图纸里没有的控件。
        style |= BS_RADIOBUTTON | WS_TABSTOP;
    }
    else if (kind == "combo")
    {
        cls = L"COMBOBOX";
        style |= WS_BORDER | CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP;
    }
    else if (kind == "memo")
    {
        cls = L"EDIT";
        // 只读多行：OEM 页的「技术支持信息」把要写进 oeminfo.ini 的那几行原样摆出来，
        // 真正改内容的是上面那几个字段，这里编辑它没有意义。
        style |= WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL;
    }
    else if (kind == "button")
    {
        cls = L"BUTTON";
        style |= BS_PUSHBUTTON | WS_TABSTOP;
    }
    else if (kind == "list")
    {
        cls = WC_LISTVIEWW;
        style =
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP;
    }

    HWND handle = ::CreateWindowExW(
        0,
        cls,
        text.c_str(),
        style,
        x,
        y,
        spec.width,
        spec.height,
        parent,
        nullptr,
        ::GetModuleHandleW(nullptr),
        nullptr
    );
    if (handle != nullptr && kind == "list")
    {
        // 防篡改清单三列：文件 / MD5 / 说明。SC 的列头是运行时加的，图纸里看不到，
        // 这里按实际存的三样东西给列名。补丁安装页的 Lv_Hotfix 用另一套列。
        const bool hotfixList = std::string(spec.id) == "Lv_Hotfix";
        const wchar_t* hotfixHeaders[] = {L"补丁", L"大小", L"状态"};
        const wchar_t* tamperHeaders[] = {L"文件", L"MD5", L"说明"};
        const wchar_t** headers = hotfixList ? hotfixHeaders : tamperHeaders;
        for (int i = 0; i < 3; ++i)
        {
            LVCOLUMNW column = {};
            column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            column.pszText = const_cast<wchar_t*>(headers[i]);
            column.cx =
                hotfixList ? (i == 0 ? 400 : (i == 1 ? 140 : 170)) : (i == 0 ? 330 : (i == 1 ? 230 : 130));
            column.iSubItem = i;
            ::SendMessageW(
                handle, LVM_INSERTCOLUMNW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&column)
            );
        }
    }
    if (handle != nullptr && kind == "combo" && spec.items != nullptr)
    {
        for (int i = 0; i < spec.itemCount; ++i)
        {
            ::SendMessageW(handle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide(spec.items[i]).c_str()));
        }
    }
    // 组框要排在子控件之后创建，否则会盖住它们 —— 生成器已按 DFM 顺序把组框排在前面，
    // 这里用 SetWindowPos 把它沉到同级最底解决。
    if (kind == "group" && handle != nullptr)
    {
        ::SetWindowPos(handle, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return handle;
}

// 补丁安装页的清单：补丁路径 / 字节数 / 状态（Items_HotfixPath/Size/state）。
void fillHotfixList(
    HWND list,
    const std::vector<osp::hotfix::Package>& packages,
    const std::vector<std::string>& states = std::vector<std::string>()
)
{
    if (list == nullptr)
    {
        return;
    }
    ::SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);
    for (std::size_t row = 0; row < packages.size(); ++row)
    {
        std::wstring path = toWide(packages[row].path.c_str());
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(row);
        item.iSubItem = 0;
        item.pszText = path.data();
        ::SendMessageW(list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));

        std::wstring size = std::to_wstring(packages[row].size);
        LVITEMW sub = {};
        sub.iItem = static_cast<int>(row);
        sub.iSubItem = 1;
        sub.mask = LVIF_TEXT;
        sub.pszText = size.data();
        ::SendMessageW(list, LVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&sub));

        const std::string stateText = row < states.size() ? states[row] : std::string("待安装");
        std::wstring state = toWide(stateText.c_str());
        sub.iSubItem = 2;
        sub.pszText = state.data();
        ::SendMessageW(list, LVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&sub));
    }
}

// 防篡改清单：把 cfg.deploy.tamperFiles 填进 ListView
void fillTamperList(HWND list, const config::Config& cfg)
{
    if (list == nullptr)
    {
        return;
    }
    ::SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);
    int row = 0;
    for (const config::DeploySettings::TamperEntry& entry : cfg.deploy.tamperFiles)
    {
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = row;
        item.iSubItem = 0;
        std::wstring path = toWide(entry.path.c_str());
        item.pszText = path.data();
        ::SendMessageW(list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));

        std::wstring md5 = toWide(entry.md5.c_str());
        LVITEMW sub = {};
        sub.iItem = row;
        sub.iSubItem = 1;
        sub.mask = LVIF_TEXT;
        sub.pszText = md5.data();
        ::SendMessageW(list, LVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&sub));

        std::wstring tip = toWide(entry.tip.c_str());
        sub.iSubItem = 2;
        sub.pszText = tip.data();
        ::SendMessageW(list, LVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&sub));
        ++row;
    }
}

// 防篡改清单的一行：读文件算 MD5 再收进配置。
// 加不进去的三种情况分别给原因（没填路径 / 读不到文件 / 已经在了），不静默失败。
// wnd 当前用不到（状态栏刷新走 state 里的句柄），但保留形参与调用点一致；
// 加 [[maybe_unused]] 让 /W4 的 C4100 闭嘴，好让 /WX 能真的开起来。
void addTamperEntry(DialogState& state, [[maybe_unused]] HWND wnd)
{
    if (state.current < 0 || state.cfg == nullptr)
    {
        return;
    }
    HWND pathEdit = nullptr;
    HWND tipEdit = nullptr;
    HWND list = nullptr;
    HWND status = nullptr;
    const TabSpec* tabSpec = kTabs[state.current];
    TabPageState& page = state.pages[static_cast<std::size_t>(state.current)];
    for (int i = 0; i < tabSpec->controlCount; ++i)
    {
        const std::string role =
            tabSpec->controls[i].role == nullptr ? std::string() : tabSpec->controls[i].role;
        HWND handle = page.controls[static_cast<std::size_t>(i)];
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
    auto say = [status](const std::string& text) {
        if (status != nullptr)
        {
            ::SetWindowTextW(status, toWide(text.c_str()).c_str());
        }
    };

    if (pathEdit == nullptr)
    {
        return;
    }
    wchar_t buffer[MAX_PATH * 4] = {};
    ::GetWindowTextW(pathEdit, buffer, MAX_PATH * 4);
    const std::string path = narrow(buffer);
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
        wchar_t tipBuffer[512] = {};
        ::GetWindowTextW(tipEdit, tipBuffer, 512);
        entry.tip = narrow(tipBuffer);
    }
    state.cfg->deploy.tamperFiles.push_back(entry);
    // 清单非空就意味着要校验：SC 的 Cb_Tampering 与这份清单是一件事
    state.cfg->deploy.verifyIntegrity = true;
    state.saved = true;
    page.dirty = true;

    fillTamperList(list, *state.cfg);
    ::SetWindowTextW(pathEdit, L"");
    if (tipEdit != nullptr)
    {
        ::SetWindowTextW(tipEdit, L"");
    }
    say("已加入 " + entry.path + "（MD5 " + digest + "）");
}

// 按绑定路径找本页的输入框（浏览按钮与被它填的框就是这么配对的）
HWND findBoundEdit(DialogState& state, const std::string& binding)
{
    if (state.current < 0)
    {
        return nullptr;
    }
    const TabSpec* tabSpec = kTabs[state.current];
    TabPageState& page = state.pages[static_cast<std::size_t>(state.current)];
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
void fillBrandCombo(DialogState& state, HWND combo)
{
    if (state.cfg == nullptr || combo == nullptr)
    {
        return;
    }
    ::SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    ::SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"（不预设）"));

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
        ::SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide(label.c_str()).c_str()));
        if (!state.cfg->oem.presetBrand.empty() && brands[i].brand == state.cfg->oem.presetBrand)
        {
            select = static_cast<int>(i) + 1;
        }
    }
    ::SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(select), 0);
    if (brands.empty() && !error.empty())
    {
        // 没有目录不是错误，但要让用户知道为什么下拉是空的
        ::SendMessageW(combo, CB_SETITEMDATA, 0, reinterpret_cast<LPARAM>(wide(error.c_str()).c_str()));
    }
}

// 选中某个品牌后，把它那份档案套进配置并重装本页控件。
// 返回给人看的一句话（进状态行）。
std::string applyBrandSelection(DialogState& state, int tab, HWND combo)
{
    if (state.cfg == nullptr || combo == nullptr)
    {
        return std::string();
    }
    const LRESULT selected = ::SendMessageW(combo, CB_GETCURSEL, 0, 0);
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

// 按控件 id 找本页的窗口句柄
HWND findControl(DialogState& state, const char* id)
{
    if (state.current < 0)
    {
        return nullptr;
    }
    const TabSpec* tabSpec = kTabs[state.current];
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
void deleteTamperEntries(DialogState& state, HWND list, bool all)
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
        const int selected =
            static_cast<int>(::SendMessageW(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
        if (selected >= 0 && selected < static_cast<int>(state.cfg->deploy.tamperFiles.size()))
        {
            state.cfg->deploy.tamperFiles.erase(state.cfg->deploy.tamperFiles.begin() + selected);
            removed = 1;
        }
    }
    if (removed == 0)
    {
        if (HWND hint = findControl(state, "Lab_TamperinguseTip"); hint != nullptr && !all)
        {
            ::SetWindowTextW(hint, L"先在清单里选一条再删除");
        }
        return;
    }
    if (state.cfg->deploy.tamperFiles.empty())
    {
        state.cfg->deploy.verifyIntegrity = false;
    }
    state.saved = true;
    fillTamperList(list, *state.cfg);
    if (HWND hint = findControl(state, "Lab_TamperinguseTip"); hint != nullptr)
    {
        const std::string text = "已删除 " + std::to_string(removed) + " 条，剩 " +
            std::to_string(state.cfg->deploy.tamperFiles.size()) + " 条";
        ::SetWindowTextW(hint, toWide(text.c_str()).c_str());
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
    HWND multiplier = findControl(state, "Rb_PageFilevarValue");
    HWND fixed = findControl(state, "Rb_PageFileconstValue");
    const bool isMultiplier =
        multiplier != nullptr && ::SendMessageW(multiplier, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool isFixed = fixed != nullptr && ::SendMessageW(fixed, BM_GETCHECK, 0, 0) == BST_CHECKED;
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
    if (HWND status = findControl(state, "Lab_Tip_MovePagefile"); status != nullptr)
    {
        ::SetWindowTextW(status, toWide(text.c_str()).c_str());
    }
}

// 「开启快捷键启动程序功能」勾选框控制 Gb_Hotkeyinfo 那一组能否编辑。
// SC 的 Cb_OpenhotkeyClick 就是干这个的：不勾的时候三格是灰的。
// 用名字前缀判断，避免再维护一份控件清单。
// 按「页签 + 控件名」找句柄。findControl 用的是 state.current，
// 而重装控件时当前页可能还没切过来，所以这里单独一份按 tab 查的。
HWND controlOnPage(DialogState& state, int tab, const char* id)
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
    HWND memo = controlOnPage(state, tab, "MM_Supportinfo");
    if (memo == nullptr)
    {
        return;
    }
    const auto textOf = [&state, tab](const char* id) -> std::string {
        HWND handle = controlOnPage(state, tab, id);
        if (handle == nullptr)
        {
            return std::string();
        }
        wchar_t buffer[1024] = {};
        ::GetWindowTextW(handle, buffer, 1024);
        return narrow(buffer);
    };
    const std::string provider = state.cfg == nullptr ? std::string() : state.cfg->oem.supportProvider;
    const std::string text =
        supportInfoText(provider, textOf("Ed_OemTel"), textOf("Ed_Oemservicetime"), textOf("Ed_OemUrl"));
    ::SetWindowTextW(memo, wide(text.c_str()).c_str());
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
            HWND box = page.controls[static_cast<std::size_t>(i)];
            if (box != nullptr)
            {
                enabled = ::SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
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
        HWND handle = page.controls[static_cast<std::size_t>(i)];
        if (handle != nullptr)
        {
            ::EnableWindow(handle, enabled ? TRUE : FALSE);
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
        HWND handle = page.controls[static_cast<std::size_t>(i)];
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
                ::SetWindowTextW(handle, wide(value.c_str()).c_str());
            }
        }
        else if (kind == "check")
        {
            bool flag = false;
            std::string ignored;
            const bool bound = spec.binding != nullptr && *spec.binding != '\0' &&
                readBinding(spec.binding, *state.cfg, ignored, flag) == BindResult::Ok;
            ::SendMessageW(handle, BM_SETCHECK, bound && flag ? BST_CHECKED : BST_UNCHECKED, 0);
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
            ::SendMessageW(handle, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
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
                const LRESULT index = ::SendMessageW(
                    handle,
                    CB_FINDSTRINGEXACT,
                    static_cast<WPARAM>(-1),
                    reinterpret_cast<LPARAM>(wide(value.c_str()).c_str())
                );
                if (index >= 0)
                {
                    ::SendMessageW(handle, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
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
        HWND handle = page.controls[static_cast<std::size_t>(i)];
        if (handle == nullptr || spec.binding == nullptr || *spec.binding == '\0')
        {
            continue;
        }
        const std::string kind = spec.kind;
        if (kind == "edit" || kind == "number")
        {
            wchar_t buffer[512] = {};
            ::GetWindowTextW(handle, buffer, 512);
            const std::string value = narrow(buffer);
            if (kind == "number" && !value.empty() && toInt(value, -1) < 0)
            {
                error = std::string("『") + spec.text + "』只能填非负整数";
                return false;
            }
            writeBinding(spec.binding, value, false, false, staged);
        }
        else if (kind == "check")
        {
            const bool checked = ::SendMessageW(handle, BM_GETCHECK, 0, 0) == BST_CHECKED;
            writeBinding(spec.binding, std::string(), checked, true, staged);
        }
        else if (kind == "radio")
        {
            const LRESULT checked = ::SendMessageW(handle, BM_GETCHECK, 0, 0);
            if (checked != BST_CHECKED)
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
            const LRESULT index = ::SendMessageW(handle, CB_GETCURSEL, 0, 0);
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
            HWND radio = page.controls[static_cast<std::size_t>(i)];
            if (radio != nullptr && ::SendMessageW(radio, BM_GETCHECK, 0, 0) == BST_CHECKED)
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
    for (int i = 0; i < static_cast<int>(state.pages.size()); ++i)
    {
        const bool visible = i == tab;
        const TabSpec* tabSpec = kTabs[i];
        TabPageState& page = state.pages[static_cast<std::size_t>(i)];
        for (std::size_t c = 0; c < page.controls.size(); ++c)
        {
            HWND handle = page.controls[c];
            if (handle == nullptr)
            {
                continue;
            }
            ::ShowWindow(handle, visible ? SW_SHOW : SW_HIDE);
            if (tabSpec == nullptr || tabSpec->controls == nullptr ||
                c >= static_cast<std::size_t>(tabSpec->controlCount) ||
                !isTabbable(tabSpec->controls[c].kind))
            {
                continue;
            }
            const LONG_PTR style = ::GetWindowLongPtrW(handle, GWL_STYLE);
            ::SetWindowLongPtrW(
                handle,
                GWL_STYLE,
                visible ? (style | WS_TABSTOP) : (style & ~static_cast<LONG_PTR>(WS_TABSTOP))
            );
        }
    }
    state.current = tab;
    if (!state.pages[static_cast<std::size_t>(tab)].loaded)
    {
        loadTabInto(state, tab);
    }
    refreshPagefileStatus(state);
}

void buildTabs(DialogState& state, HWND parent)
{
    state.tabs = ::CreateWindowExW(
        0,
        WC_TABCONTROLW,
        L"",
        WS_CHILD | WS_VISIBLE | TCS_MULTILINE,
        kTabStripX,
        kTabStripY,
        kTabStripW,
        kTabStripH,
        parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdcTabs)),
        ::GetModuleHandleW(nullptr),
        nullptr
    );
    if (state.tabs == nullptr)
    {
        return;
    }

    state.pages.resize(static_cast<std::size_t>(kTabCount));
    for (int i = 0; i < kTabCount; ++i)
    {
        TCITEMW item = {};
        item.mask = TCIF_TEXT;
        std::wstring caption = wide(kTabs[i]->caption);
        item.pszText = caption.data();
        ::SendMessageW(state.tabs, TCM_INSERTITEMW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item));

        // 内容区：页签控件客户区减去页签条高度，控件坐标直接用 DFM 的页签内坐标
        RECT client = {};
        ::GetClientRect(state.tabs, &client);
        RECT strip = {};
        ::SendMessageW(state.tabs, TCM_ADJUSTRECT, FALSE, reinterpret_cast<LPARAM>(&strip));

        const int contentX = strip.left - client.left;
        const int contentY = strip.top - client.top;
        const int contentW = (strip.right - strip.left);
        const int contentH = (strip.bottom - strip.top);

        // 内容区在对话框客户区里的绝对偏移（页签控件自身位置 + 页签条占掉的部分）
        const int baseX = kTabStripX + contentX;
        const int baseY = kTabStripY + contentY;

        const TabSpec* tabSpec = kTabs[i];
        if (tabSpec == nullptr || tabSpec->controls == nullptr)
        {
            // 未实现的页签：把原因写在内容区，别让用户面对一个空白页
            HWND note = ::CreateWindowExW(
                0,
                L"STATIC",
                wide(tabSpec == nullptr ? "本页未实现" : tabSpec->note).c_str(),
                WS_CHILD | SS_LEFT | SS_EDITCONTROL,
                19,
                24,
                contentW - 40,
                contentH - 60,
                parent,
                nullptr,
                ::GetModuleHandleW(nullptr),
                nullptr
            );
            state.pages[static_cast<std::size_t>(i)].controls.push_back(note);
            continue;
        }

        // 两遍：先建组框，再建组框里的控件（子控件要盖在组框上面）
        std::vector<int> order;
        for (int c = 0; c < tabSpec->controlCount; ++c)
        {
            if (std::string(tabSpec->controls[c].kind) == "group")
            {
                order.push_back(c);
            }
        }
        for (int c = 0; c < tabSpec->controlCount; ++c)
        {
            if (std::string(tabSpec->controls[c].kind) != "group")
            {
                order.push_back(c);
            }
        }

        state.pages[static_cast<std::size_t>(i)].controls.assign(
            static_cast<std::size_t>(tabSpec->controlCount), nullptr
        );

        std::map<std::string, const ControlSpec*> groups;
        for (int c : order)
        {
            const ControlSpec& spec = tabSpec->controls[c];
            const std::string kind = spec.kind;
            const ControlSpec* groupSpec = nullptr;
            if (spec.parent != nullptr && *spec.parent != '\0')
            {
                const auto found = groups.find(spec.parent);
                if (found != groups.end())
                {
                    groupSpec = found->second;
                }
            }
            HWND handle = createControl(parent, baseX, baseY, spec, groupSpec);
            state.pages[static_cast<std::size_t>(i)].controls[static_cast<std::size_t>(c)] = handle;
            if (kind == "group" && handle != nullptr)
            {
                groups[spec.id] = &spec;
            }
            if (handle != nullptr && std::string(spec.role) == "status")
            {
                state.pages[static_cast<std::size_t>(i)].status = handle;
            }
            // 按钮的点击通过父窗口的 WM_COMMAND 上报，这里给每个控件一个稳定 id
            if (handle != nullptr)
            {
                ::SetWindowLongPtrW(handle, GWLP_ID, kIdcFirstControl + c);
            }
        }
        // 全部控件都是对话框的直接子窗口，显示/隐藏按页签逐个处理（见 showTab）。
    }
    showTab(state, 0);
}

void browseFor(HWND owner, HWND edit)
{
    wchar_t buffer[MAX_PATH] = {};
    ::GetWindowTextW(edit, buffer, MAX_PATH);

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
        ::SetWindowTextW(edit, path);
    }
    ::CoTaskMemFree(item);
}

void setStatus(DialogState& state, const std::string& text)
{
    if (state.current < 0)
    {
        return;
    }
    HWND status = state.pages[static_cast<std::size_t>(state.current)].status;
    if (status != nullptr)
    {
        ::SetWindowTextW(status, wide(text.c_str()).c_str());
    }
}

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
        buildTabs(*state, wnd);
        return 0;
    }
    case WM_NOTIFY: {
        auto* header = reinterpret_cast<LPNMHDR>(lParam);
        if (state != nullptr && header != nullptr && header->code == NM_RCLICK)
        {
            // 防篡改清单的右键菜单：删除 / 删除所有（对应图纸的 Tampering_menu）
            HWND list = findControl(*state, "Lv_Tampering");
            if (list != nullptr && header->hwndFrom == list)
            {
                HMENU menu = ::CreatePopupMenu();
                if (menu != nullptr)
                {
                    ::AppendMenuW(menu, MF_STRING, kIdcTamperDelete, L"删除(&D)");
                    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    ::AppendMenuW(menu, MF_STRING, kIdcTamperDeleteAll, L"删除所有(&A)");
                    POINT cursor = {};
                    ::GetCursorPos(&cursor);
                    const int command = ::TrackPopupMenu(
                        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, wnd, nullptr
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
            }
            return 0;
        }
        if (state != nullptr && header != nullptr && header->idFrom == kIdcTabs &&
            header->code == TCN_SELCHANGE)
        {
            const int selected = static_cast<int>(::SendMessageW(state->tabs, TCM_GETCURSEL, 0, 0));
            showTab(*state, selected);
        }
        return 0;
    }
    case WM_COMMAND: {
        if (state == nullptr)
        {
            return 0;
        }
        const int id = LOWORD(wParam);
        const int notify = HIWORD(wParam);
        // 品牌下拉选一项就立刻套用档案（SC 的 Cb_OemManufacturerlist OnChange 就是这个）。
        // 其它控件仍只认 BN_CLICKED：超时类通知不该触发「保存」这类动作。
        if (notify == CBN_SELCHANGE)
        {
            const int comboIndex = id - kIdcFirstControl;
            const ControlSpec* comboSpec = specAt(state->current, comboIndex);
            if (comboSpec != nullptr && std::string(comboSpec->id) == "Cb_OemManufacturerlist")
            {
                TabPageState& comboPage = state->pages[static_cast<std::size_t>(state->current)];
                const std::string brandMessage = applyBrandSelection(
                    *state, state->current, comboPage.controls[static_cast<std::size_t>(comboIndex)]
                );
                if (!brandMessage.empty())
                {
                    setStatus(*state, brandMessage);
                }
                refreshOemSupportMemo(*state, state->current);
                return 0;
            }
            return 0;
        }
        if (notify == EN_CHANGE)
        {
            const int editIndex = id - kIdcFirstControl;
            const ControlSpec* editSpec = specAt(state->current, editIndex);
            if (editSpec != nullptr)
            {
                const std::string editId = editSpec->id;
                if (editId == "Ed_OemTel" || editId == "Ed_Oemservicetime" || editId == "Ed_OemUrl")
                {
                    refreshOemSupportMemo(*state, state->current);
                }
            }
            return 0;
        }
        if (notify != BN_CLICKED)
        {
            return 0;
        }
        const int index = id - kIdcFirstControl;
        const ControlSpec* spec = specAt(state->current, index);
        if (spec == nullptr)
        {
            return 0;
        }
        const TabSpec* tabSpec = kTabs[state->current];
        TabPageState& page = state->pages[static_cast<std::size_t>(state->current)];
        if (std::string(spec->kind) == "radio")
        {
            HWND handle = page.controls[static_cast<std::size_t>(index)];
            // 点已选中的那个 = 取消，全部不选由调用方解释（虚拟内存 = 系统管理）
            const bool wasChecked = ::SendMessageW(handle, BM_GETCHECK, 0, 0) == BST_CHECKED;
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
                HWND sibling = page.controls[static_cast<std::size_t>(i)];
                if (sibling != nullptr)
                {
                    const bool wantChecked = i == index && !wasChecked;
                    ::SendMessageW(sibling, BM_SETCHECK, wantChecked ? BST_CHECKED : BST_UNCHECKED, 0);
                }
            }
            page.dirty = true;
            refreshPagefileStatus(*state);
            return 0;
        }
        if (spec->binding != nullptr && std::string(spec->binding) == "deploy.enableHotkeys")
        {
            updateHotkeyEnablement(*state, state->current);
        }
        const std::string action = spec->action == nullptr ? std::string() : spec->action;
        if (action == "close")
        {
            ::DestroyWindow(wnd);
            return 0;
        }
        if (action == "save")
        {
            std::string error;
            if (saveTab(*state, state->current, error))
            {
                setStatus(*state, "已保存");
            }
            else
            {
                setStatus(*state, "保存失败：" + error);
            }
            return 0;
        }
        if (action == "hotfixBrowse")
        {
            HWND edit = findControl(*state, "Ed_Hotfixpath");
            HWND list = findControl(*state, "Lv_Hotfix");
            if (edit == nullptr || list == nullptr)
            {
                return 0;
            }
            browseFor(wnd, edit);
            wchar_t buffer[MAX_PATH * 4] = {};
            ::GetWindowTextW(edit, buffer, MAX_PATH * 4);
            const std::string directory = narrow(buffer);
            const osp::hotfix::ScanResult scanned = osp::hotfix::scanDirectory(directory);
            if (!scanned.ok)
            {
                fillHotfixList(list, {});
                setStatus(*state, scanned.error);
                return 0;
            }
            fillHotfixList(list, scanned.packages);
            setStatus(
                *state, "找到 " + std::to_string(scanned.packages.size()) + " 个补丁（.msu / .cab / .exe）"
            );
            return 0;
        }
        if (action == "hotfixInstall")
        {
            HWND edit = findControl(*state, "Ed_Hotfixpath");
            HWND list = findControl(*state, "Lv_Hotfix");
            if (edit == nullptr || list == nullptr)
            {
                return 0;
            }
            wchar_t buffer[MAX_PATH * 4] = {};
            ::GetWindowTextW(edit, buffer, MAX_PATH * 4);
            const std::string directory = narrow(buffer);
            if (directory.empty())
            {
                showMessageDialog(wnd, "先选择补丁所在目录", MessageKind::Info);
                return 0;
            }
            const osp::hotfix::Plan plan = osp::hotfix::build(directory, std::string());
            if (!plan.ok)
            {
                showMessageDialog(wnd, plan.error, MessageKind::Info);
                return 0;
            }
            fillHotfixList(list, plan.packages);
            if (plan.packages.empty())
            {
                showMessageDialog(wnd, "目录里没有 .msu / .cab / .exe 补丁", MessageKind::Info);
                return 0;
            }
            ::UpdateWindow(list);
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
            setStatus(*state, result.ok ? "补丁安装完成" : "补丁安装有失败项");
            showMessageDialog(wnd, summaryText, MessageKind::Info);
            return 0;
        }
        if (action == "browseFile")
        {
            // 选一个文件写进本页的 Ed_Tampering（role=tamperPath）
            if (state->current < 0)
            {
                return 0;
            }
            HWND edit = nullptr;
            for (int i = 0; i < kTabs[state->current]->controlCount; ++i)
            {
                if (std::string(kTabs[state->current]->controls[i].role) == "tamperPath")
                {
                    edit = state->pages[static_cast<std::size_t>(state->current)]
                               .controls[static_cast<std::size_t>(i)];
                }
            }
            if (edit != nullptr)
            {
                wchar_t path[MAX_PATH * 4] = {};
                OPENFILENAMEW ofn = {};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = wnd;
                ofn.lpstrFile = path;
                ofn.nMaxFile = MAX_PATH * 4;
                ofn.lpstrFilter = L"所有文件\0*.*\0";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (::GetOpenFileNameW(&ofn) != FALSE)
                {
                    ::SetWindowTextW(edit, path);
                }
            }
            return 0;
        }
        if (action == "color")
        {
            // 取色（SC 的 Btn_DM1_FontColorSet 一类）：把选中的颜色写回同一个绑定的编辑框。
            // 颜色统一存 #RRGGBB，和 deploy.fontColor 一致 —— 部署端只用一种解析函数。
            HWND edit = spec->binding == nullptr ? nullptr : findBoundEdit(*state, spec->binding);
            if (edit == nullptr)
            {
                setStatus(*state, "取色失败：找不到对应的编辑框");
                return 0;
            }
            wchar_t current[32] = {};
            ::GetWindowTextW(edit, current, 32);
            COLORREF initial = RGB(240, 240, 240);
            parseHexColorText(narrow(current), initial);
            COLORREF chosen[16] = {initial};
            CHOOSECOLORW picker = {};
            picker.lStructSize = sizeof(picker);
            picker.hwndOwner = wnd;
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
                ::SetWindowTextW(edit, wide(text).c_str());
                page.dirty = true;
                setStatus(*state, std::string("已选颜色 ") + text + "，点保存生效");
            }
            return 0;
        }
        if (action == "browse")
        {
            // 进度条自定义样式的两张图（SC 的 Ed_PbtypeDiybg / Ed_PbtypeDiypro）
            HWND edit = spec->binding == nullptr ? nullptr : findBoundEdit(*state, spec->binding);
            if (edit == nullptr)
            {
                return 0;
            }
            wchar_t path[MAX_PATH * 4] = {};
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = wnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH * 4;
            ofn.lpstrFilter = L"图片文件\0*.bmp;*.png;*.jpg;*.jpeg\0所有文件\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (::GetOpenFileNameW(&ofn) != FALSE)
            {
                ::SetWindowTextW(edit, path);
                page.dirty = true;
            }
            return 0;
        }
        if (action == "browseOemLogo")
        {
            // 厂商图片：只选文件，路径写进 oem.logo
            HWND edit = findBoundEdit(*state, "oem.logo");
            if (edit != nullptr)
            {
                wchar_t path[MAX_PATH * 4] = {};
                OPENFILENAMEW ofn = {};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = wnd;
                ofn.lpstrFile = path;
                ofn.nMaxFile = MAX_PATH * 4;
                // 只认 BMP：系统属性读的就是 .bmp，选个 jpg 进来等于「存了不生效」
                ofn.lpstrFilter = L"位图(*.bmp)\0*.bmp\0所有文件\0*.*\0";
                ofn.lpstrDefExt = L"bmp";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (::GetOpenFileNameW(&ofn) != FALSE)
                {
                    ::SetWindowTextW(edit, path);
                }
            }
            return 0;
        }
        if (action == "browseOemMenuIcon")
        {
            // 开始菜单项的图标：Windows 只认 .ico，所以过滤器给 .ico
            HWND edit = findBoundEdit(*state, "oem.menuIcon");
            if (edit != nullptr)
            {
                wchar_t path[MAX_PATH * 4] = {};
                OPENFILENAMEW ofn = {};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = wnd;
                ofn.lpstrFile = path;
                ofn.nMaxFile = MAX_PATH * 4;
                ofn.lpstrFilter = L"图标(*.ico)\0*.ico\0所有文件\0*.*\0";
                ofn.lpstrDefExt = L"ico";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (::GetOpenFileNameW(&ofn) != FALSE)
                {
                    ::SetWindowTextW(edit, path);
                    page.dirty = true;
                }
            }
            return 0;
        }
        if (action == "oemPreview")
        {
            // 预览：把当前配置会生成的 OEM 段落原样摆出来，让人自己看
            std::string error;
            if (!saveTab(*state, state->current, error))
            {
                setStatus(*state, "预览前先修正：" + error);
                return 0;
            }
            const std::string preview = osp::oem::buildPreviewText(
                state->cfg->oem, state->cfg->systemInfo.registeredName, state->cfg->systemInfo.registeredOrg
            );
            osp::ui::showMessageDialog(wnd, preview, osp::ui::MessageKind::Info);
            return 0;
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
            const std::string profileDir = state->cfg->oem.profileDir;
            state->cfg->oem = osp::config::OemSettings{};
            state->cfg->oem.profileDir = profileDir;
            loadTabInto(*state, state->current);
            page.dirty = false;
            setStatus(
                *state,
                "已清除 OEM 信息（厂商/型号/支持/图片/IE "
                "标题与底部/开始菜单）；注册姓名与单位属于系统信息页，未动"
            );
            return 0;
        }
        if (action == "tamperAdd")
        {
            addTamperEntry(*state, wnd);
            return 0;
        }
        if (action == "browse")
        {
            // 浏览按钮和同页第一个 edit 配对（图纸里就是这个布局）
            HWND edit = nullptr;
            for (HWND handle : state->pages[static_cast<std::size_t>(state->current)].controls)
            {
                wchar_t cls[32] = {};
                if (handle != nullptr && ::GetClassNameW(handle, cls, 32) > 0 &&
                    std::wstring(cls) == L"Edit" && edit == nullptr)
                {
                    edit = handle;
                }
            }
            if (edit != nullptr)
            {
                browseFor(wnd, edit);
            }
            return 0;
        }
        return 0;
    }
    case WM_DESTROY:
        if (state != nullptr)
        {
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
    if (initialTab >= 0 && initialTab < kTabCount && state.tabs != nullptr)
    {
        ::SendMessageW(state.tabs, TCM_SETCURSEL, static_cast<WPARAM>(initialTab), 0);
        showTab(state, initialTab);
    }
    centerOnOwner(dialog, static_cast<HWND>(ownerHwnd));
    ::EnableWindow(static_cast<HWND>(ownerHwnd), FALSE);

    MSG message = {};
    while (!state.closed && ::GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        if (::IsDialogMessageW(dialog, &message) == FALSE)
        {
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }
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
    for (int tab : {documents, favorites, pagefile})
    {
        const TabPageState& page = state.pages[static_cast<std::size_t>(tab)];
        for (HWND handle : page.controls)
        {
            if (handle == nullptr)
            {
                detail = std::string("页签『") + kTabs[tab]->caption + "』有控件没建出来";
                ::DestroyWindow(dialog);
                return false;
            }
        }
    }

    // 摆位核对：智能/指定两个单选的矩形必须与图纸一致
    const TabPageState& documentsPage = state.pages[static_cast<std::size_t>(documents)];
    RECT smart = {};
    RECT diy = {};
    ::GetWindowRect(documentsPage.controls[0], &smart);
    ::GetWindowRect(documentsPage.controls[1], &diy);
    ::MapWindowPoints(nullptr, dialog, reinterpret_cast<LPPOINT>(&smart), 2);
    ::MapWindowPoints(nullptr, dialog, reinterpret_cast<LPPOINT>(&diy), 2);
    // 图纸 19,37 与 19,140（相对页签内容区，这里允许内容区偏移，只校验两者纵向差 103）
    if (diy.top - smart.top != 103)
    {
        detail = "两个单选的纵向间距 " + std::to_string(diy.top - smart.top) + "，图纸是 103";
        ::DestroyWindow(dialog);
        return false;
    }

    // 保存回写：把「指定转移目录」选上并填一个路径，保存后配置里应当是 diy + 该路径
    HWND radioDiy = documentsPage.controls[1];
    HWND editPath = nullptr;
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
    ::SendMessageW(radioDiy, BM_SETCHECK, BST_CHECKED, 0);
    ::SetWindowTextW(editPath, L"D:\\DocsForTest");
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

    // 隐藏页的控件必须是 Tab 不可达：切到收藏夹后，转移文档页的单选要摘掉 WS_TABSTOP
    {
        showTab(state, favorites);
        HWND hiddenRadio = state.pages[static_cast<std::size_t>(documents)].controls[0];
        HWND visibleRadio = state.pages[static_cast<std::size_t>(favorites)].controls[0];
        const LONG_PTR hiddenStyle = ::GetWindowLongPtrW(hiddenRadio, GWL_STYLE);
        const LONG_PTR visibleStyle = ::GetWindowLongPtrW(visibleRadio, GWL_STYLE);
        if ((hiddenStyle & WS_TABSTOP) != 0)
        {
            detail = "隐藏页的控件仍是 Tab 停点";
            ::DestroyWindow(dialog);
            return false;
        }
        if ((visibleStyle & WS_TABSTOP) == 0)
        {
            detail = "当前页的控件没有 Tab 停点";
            ::DestroyWindow(dialog);
            return false;
        }
        showTab(state, documents);
    }

    // 真点一次页签上的「保存」按钮：控件必须挂在对话框上，否则 WM_COMMAND 会
    // 发给中间的 STATIC 容器然后被丢掉，表现是「按钮看得见但点了没反应」。
    {
        HWND saveButton = findControl(state, "Btn_MoveDocuments_Save");
        if (saveButton == nullptr)
        {
            detail = "转移文档页没有保存按钮";
            ::DestroyWindow(dialog);
            return false;
        }
        cfg.optimization.myDocumentsTarget.clear();
        HWND editor = findControl(state, "Ed_MovePath");
        ::SetWindowTextW(editor, L"D:\\点按钮写入");
        ::SendMessageW(saveButton, BM_CLICK, 0, 0);
        if (cfg.optimization.myDocumentsTarget != "D:\\点按钮写入")
        {
            detail = "点「保存」按钮没有落到配置（按钮消息没到对话框）";
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 虚拟内存大小：两个都不选 = 由系统管理（再点一次已选中的单选）
    {
        state.current = pagefile; // findControl 按当前页找，先切过来
        HWND radioFixed = findControl(state, "Rb_PageFileconstValue");
        HWND radioMultiplier = findControl(state, "Rb_PageFilevarValue");
        if (radioFixed == nullptr || radioMultiplier == nullptr)
        {
            detail = "虚拟内存页缺少大小单选";
            ::DestroyWindow(dialog);
            return false;
        }
        // 先选「固定值」并保存
        ::SendMessageW(radioFixed, BM_SETCHECK, BST_CHECKED, 0);
        ::SendMessageW(radioMultiplier, BM_SETCHECK, BST_UNCHECKED, 0);
        if (HWND fixedMin = findControl(state, "Ed_PageFileCMinisize"); fixedMin != nullptr)
        {
            ::SetWindowTextW(fixedMin, L"4096");
        }
        if (HWND fixedMax = findControl(state, "Ed_PageFileCMaxsize"); fixedMax != nullptr)
        {
            ::SetWindowTextW(fixedMax, L"8192");
        }
        if (!saveTab(state, pagefile, error) || cfg.optimization.pageFileSizeMode != "fixed")
        {
            detail = "选固定值没保存成：" + error;
            ::DestroyWindow(dialog);
            return false;
        }
        // 再点一次同一个单选 -> 取消 -> 保存成 system
        ::SendMessageW(radioFixed, BM_CLICK, 0, 0);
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
        HWND pathEdit = nullptr;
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
        ::SetWindowTextW(pathEdit, L"D:\\未保存也要留着");
        showTab(state, favorites);
        showTab(state, documents);
        wchar_t buffer[256] = {};
        ::GetWindowTextW(pathEdit, buffer, 256);
        if (narrow(buffer) != "D:\\未保存也要留着")
        {
            detail = "切页签把未保存的输入丢了：" + narrow(buffer);
            ::DestroyWindow(dialog);
            return false;
        }
    }

    // 虚拟内存页的校验：最小倍数大于最大倍数要拦住
    const TabPageState& pagePage = state.pages[static_cast<std::size_t>(pagefile)];
    HWND minMult = nullptr;
    HWND maxMult = nullptr;
    HWND radioMult = nullptr;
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
    ::SendMessageW(radioMult, BM_SETCHECK, BST_CHECKED, 0);
    ::SetWindowTextW(minMult, L"4");
    ::SetWindowTextW(maxMult, L"2");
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
    ::SetWindowTextW(minMult, L"1.5");
    ::SetWindowTextW(maxMult, L"3");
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
    HWND radioRandom = nullptr;
    HWND editBase = nullptr;
    HWND editFrom = nullptr;
    HWND editTo = nullptr;
    for (int i = 0; i < kTabs[ipTab]->controlCount; ++i)
    {
        const std::string id = kTabs[ipTab]->controls[i].id;
        HWND handle = ipPage.controls[static_cast<std::size_t>(i)];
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
    ::SendMessageW(radioRandom, BM_SETCHECK, BST_CHECKED, 0);
    ::SetWindowTextW(editBase, L"192.168.1");
    ::SetWindowTextW(editFrom, L"2");
    ::SetWindowTextW(editTo, L"254");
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
    HWND pathEdit = nullptr;
    HWND list = nullptr;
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

    // 用自身可执行文件当样本：它一定存在、一定能读
    wchar_t selfPath[MAX_PATH] = {};
    if (::GetModuleFileNameW(nullptr, selfPath, MAX_PATH) == 0)
    {
        detail = "取不到自身路径，无法验防篡改添加";
        ::DestroyWindow(dialog);
        return false;
    }
    ::SetWindowTextW(pathEdit, selfPath);
    state.current = lockTab;
    const std::size_t before = cfg.deploy.tamperFiles.size();
    addTamperEntry(state, dialog);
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
    ::SetWindowTextW(pathEdit, selfPath);
    addTamperEntry(state, dialog);
    if (cfg.deploy.tamperFiles.size() != before + 1)
    {
        detail = "同一个文件被重复加入清单";
        ::DestroyWindow(dialog);
        return false;
    }
    if (::SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) != static_cast<LRESULT>(before + 1))
    {
        detail = "清单里显示的行数与配置不一致";
        ::DestroyWindow(dialog);
        return false;
    }

    // 删除：删掉选中的那条，清单要跟着少一行
    state.current = lockTab;
    ::SendMessageW(list, LVM_SETITEMSTATE, 0, 0);
    LVITEMW select = {};
    select.state = LVIS_SELECTED | LVIS_FOCUSED;
    select.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    ::SendMessageW(list, LVM_SETITEMSTATE, static_cast<WPARAM>(before), reinterpret_cast<LPARAM>(&select));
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
    state.current = oemTab;
    HWND oemManufacturer = findBoundEdit(state, "oem.manufacturer");
    HWND oemModel = findBoundEdit(state, "oem.model");
    HWND oemPhone = findBoundEdit(state, "oem.supportPhone");
    HWND oemTitle = findBoundEdit(state, "oem.ieTitle");
    if (oemManufacturer == nullptr || oemModel == nullptr || oemPhone == nullptr || oemTitle == nullptr)
    {
        detail = "OEM 页缺少输入框";
        ::DestroyWindow(dialog);
        return false;
    }
    ::SetWindowTextW(oemManufacturer, L"TestBrand");
    ::SetWindowTextW(oemModel, L"Model-X");
    ::SetWindowTextW(oemPhone, L"400-000-0000");
    ::SetWindowTextW(oemTitle, L"TestBrand 定制系统");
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
        HWND brandCombo = findControl(state, "Cb_OemManufacturerlist");
        if (brandCombo == nullptr)
        {
            detail = "OEM 页没有「预设品牌标识」下拉";
            ::DestroyWindow(dialog);
            return false;
        }
        const LRESULT brandCount = ::SendMessageW(brandCombo, CB_GETCOUNT, 0, 0);
        if (brandCount != 3)
        {
            detail = "预设品牌下拉应有 3 项（不预设 + 两个品牌），实际 " + std::to_string(brandCount);
            ::DestroyWindow(dialog);
            return false;
        }
        // 选中第 1 项（第一个品牌 BrandA），按真实通知路径告诉父窗口
        ::SendMessageW(brandCombo, CB_SETCURSEL, 1, 0);
        ::SendMessageW(
            dialog,
            WM_COMMAND,
            MAKEWPARAM(::GetDlgCtrlID(brandCombo), CBN_SELCHANGE),
            reinterpret_cast<LPARAM>(brandCombo)
        );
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
        wchar_t brandText[256] = {};
        if (HWND edit = findControl(state, "Ed_OemManufacturer"); edit != nullptr)
        {
            ::GetWindowTextW(edit, brandText, 256);
            if (narrow(brandText) != "品牌甲")
            {
                detail = std::string("选品牌后编辑框没更新：") + narrow(brandText);
                ::DestroyWindow(dialog);
                return false;
            }
        }
        // 选回「（不预设）」只清掉记住的品牌键，各格内容保持用户已经填的样子
        ::SendMessageW(brandCombo, CB_SETCURSEL, 0, 0);
        ::SendMessageW(
            dialog,
            WM_COMMAND,
            MAKEWPARAM(::GetDlgCtrlID(brandCombo), CBN_SELCHANGE),
            reinterpret_cast<LPARAM>(brandCombo)
        );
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
        HWND clearButton = findControl(state, "Btn_OemClear");
        if (clearButton == nullptr)
        {
            detail = "OEM 页没有「清除OEM」按钮";
            ::DestroyWindow(dialog);
            return false;
        }
        ::SendMessageW(clearButton, BM_CLICK, 0, 0);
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
        wchar_t cleared[256] = {};
        if (HWND manufacturer = findControl(state, "Ed_OemManufacturer"); manufacturer != nullptr)
        {
            ::GetWindowTextW(manufacturer, cleared, 256);
            if (cleared[0] != L'\0')
            {
                detail = std::string("清除OEM 之后编辑框里还写着：") + narrow(cleared);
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
    HWND autoLogon = nullptr;
    HWND logonCount = nullptr;
    HWND hijackTerminate = nullptr;
    HWND showTip = nullptr;
    HWND brandInfo = nullptr;
    for (int i = 0; i < kTabs[advTab]->controlCount; ++i)
    {
        const std::string id = kTabs[advTab]->controls[i].id;
        HWND handle = state.pages[static_cast<std::size_t>(advTab)].controls[static_cast<std::size_t>(i)];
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
    ::SendMessageW(autoLogon, BM_SETCHECK, BST_CHECKED, 0);
    ::SetWindowTextW(logonCount, L"3");
    ::SendMessageW(hijackTerminate, BM_SETCHECK, BST_CHECKED, 0);
    ::SendMessageW(showTip, BM_SETCHECK, BST_UNCHECKED, 0);
    ::SendMessageW(brandInfo, BM_SETCHECK, BST_CHECKED, 0);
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
        HWND openHotkey = findControl(state, "Cb_Openhotkey");
        HWND hotkeyGroup = findControl(state, "Gb_Hotkeyinfo");
        HWND hotkey1Key = findControl(state, "Cb_Hotkey1key");
        HWND hotkey2Tip = findControl(state, "Ed_Hotkey2tip");
        HWND hotkey3Tool = findControl(state, "Ed_Hotkey3Tool");
        if (openHotkey == nullptr || hotkeyGroup == nullptr || hotkey1Key == nullptr ||
            hotkey2Tip == nullptr || hotkey3Tool == nullptr)
        {
            detail = "模块2设置页的快捷键控件没建全";
            ::DestroyWindow(dialog);
            return false;
        }
        // 不勾的时候三格是灰的（SC 的 Cb_OpenhotkeyClick 干的就是这个）
        ::SendMessageW(openHotkey, BM_SETCHECK, BST_UNCHECKED, 0);
        updateHotkeyEnablement(state, sheet2);
        if (::IsWindowEnabled(hotkey1Key) != FALSE)
        {
            detail = "没勾「开启快捷键启动程序功能」时快捷键下拉仍是可用的";
            ::DestroyWindow(dialog);
            return false;
        }
        ::SendMessageW(openHotkey, BM_SETCHECK, BST_CHECKED, 0);
        updateHotkeyEnablement(state, sheet2);
        if (::IsWindowEnabled(hotkey1Key) == FALSE || ::IsWindowEnabled(hotkey2Tip) == FALSE)
        {
            detail = "勾上之后快捷键三格还是灰的";
            ::DestroyWindow(dialog);
            return false;
        }
        // 下拉里必须真是 F1..F12 这 12 项
        if (::SendMessageW(hotkey1Key, CB_GETCOUNT, 0, 0) != 12)
        {
            detail = "快捷键下拉不是 12 项";
            ::DestroyWindow(dialog);
            return false;
        }
        const LRESULT foundF12 = ::SendMessageW(
            hotkey1Key, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(L"F12")
        );
        if (foundF12 < 0)
        {
            detail = "快捷键下拉里找不到 F12";
            ::DestroyWindow(dialog);
            return false;
        }
        // 三个槽各填一份，保存后必须分别落到 hotkeys[0..2]
        ::SendMessageW(hotkey1Key, CB_SETCURSEL, static_cast<WPARAM>(foundF12), 0);
        if (HWND tip1 = findControl(state, "Ed_Hotkey1tip"); tip1 != nullptr)
        {
            ::SetWindowTextW(tip1, L"任务管理器");
        }
        if (HWND tool1 = findControl(state, "Ed_Hotkey1Tool"); tool1 != nullptr)
        {
            ::SetWindowTextW(tool1, L"C:\\Windows\\System32\\taskmgr.exe");
        }
        ::SetWindowTextW(hotkey2Tip, L"设备管理器");
        if (HWND key2 = findControl(state, "Cb_Hotkey2key"); key2 != nullptr)
        {
            const LRESULT foundF2 = ::SendMessageW(
                key2, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(L"F2")
            );
            if (foundF2 >= 0)
            {
                ::SendMessageW(key2, CB_SETCURSEL, static_cast<WPARAM>(foundF2), 0);
            }
        }
        if (HWND tool2 = findControl(state, "Ed_Hotkey2Tool"); tool2 != nullptr)
        {
            ::SetWindowTextW(tool2, L"C:\\Windows\\System32\\devmgmt.msc");
        }
        ::SetWindowTextW(hotkey3Tool, L"C:\\Windows\\System32\\cmd.exe");
        if (HWND systime = findControl(state, "Cb_DM2systime"); systime != nullptr)
        {
            ::SendMessageW(systime, BM_SETCHECK, BST_CHECKED, 0);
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
        if (HWND reopened = findControl(state, "Cb_Openhotkey"); reopened != nullptr)
        {
            if (::SendMessageW(reopened, BM_GETCHECK, 0, 0) != BST_CHECKED)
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
            HWND control = findControl(state, sample.id);
            if (control == nullptr)
            {
                detail = std::string("OEM 页缺少控件 ") + sample.id;
                ::DestroyWindow(dialog);
                return false;
            }
            ::SetWindowTextW(control, wide(sample.value).c_str());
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
        if (HWND memo = findControl(state, "MM_Supportinfo"); memo != nullptr)
        {
            wchar_t memoBuffer[1024] = {};
            ::GetWindowTextW(memo, memoBuffer, 1024);
            const std::string memoText = narrow(memoBuffer);
            if (memoText.find("服务电话：") == std::string::npos)
            {
                detail = "技术支持信息框没拼出服务电话：" + memoText;
                ::DestroyWindow(dialog);
                return false;
            }
            if ((::GetWindowLongPtrW(memo, GWL_STYLE) & ES_READONLY) == 0)
            {
                detail = "技术支持信息框不是只读的";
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

} // namespace osp::ui
