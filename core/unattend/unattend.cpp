#include "core/unattend.hpp"

#include "core/deploy_install.hpp"
#include "core/oem.hpp"

#include <pugixml.hpp>

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "core/win7.hpp"

namespace osp::unattend {
namespace {

// 参考：ADK Unattend.chm
//   Microsoft-Windows-Shell-Setup / -Deployment / -UnattendedJoin 组件页
constexpr const char* kProcessorArchitecture = "amd64";
constexpr const char* kPublicKeyToken = "31bf3856ad364e35";
constexpr const char* kLanguage = "neutral";
constexpr const char* kVersionScope = "nonSxS";

// 参考 ComputerName 页面列出的禁用字符
constexpr const char* kForbiddenNameChars = "{}|~[]\\^':;<=>?@!\"#$%`()+/.,*&";
constexpr std::size_t kMaxComputerNameBytes = 15;

bool isForbiddenNameChar(char c)
{
    return std::strchr(kForbiddenNameChars, c) != nullptr;
}

// 全零序列号（00000-00000-…）是示例配置的占位值，不是真密钥。写成 ProductKey 会让
// Win10 specialize 拒绝整份应答文件（2026-12-19 实测：值超出可接受范围），必须跳过。
bool isPlaceholderProductKey(const std::string& key)
{
    for (char c : key)
    {
        if (c != '-' && c != '0')
        {
            return false;
        }
    }
    return true;
}

std::uint32_t fnv1a(const std::string& text)
{
    std::uint32_t hash = 2166136261u;
    for (unsigned char c : text)
    {
        hash ^= static_cast<std::uint32_t>(c);
        hash *= 16777619u;
    }
    return hash;
}

bool validateComputerName(const std::string& name, std::string& error)
{
    if (name.empty())
    {
        error = "ComputerName is empty";
        return false;
    }

    if (name.size() > kMaxComputerNameBytes)
    {
        error = "ComputerName exceeds 15 bytes: \"" + name + "\" (" + std::to_string(name.size()) + " bytes)";
        return false;
    }

    bool allDigits = true;
    for (char c : name)
    {
        if (c == ' ')
        {
            error = "ComputerName contains a space: \"" + name + "\"";
            return false;
        }
        if (isForbiddenNameChar(c))
        {
            error = std::string("ComputerName contains a forbidden character '") + c + "': \"" + name + "\"";
            return false;
        }
        if (c < '0' || c > '9')
        {
            allDigits = false;
        }
    }

    if (allDigits)
    {
        error = "ComputerName cannot consist of digits only: \"" + name + "\"";
        return false;
    }

    return true;
}

pugi::xml_node addComponent(pugi::xml_node settings, const char* name)
{
    pugi::xml_node component = settings.append_child("component");
    component.append_attribute("name") = name;
    component.append_attribute("processorArchitecture") = kProcessorArchitecture;
    component.append_attribute("publicKeyToken") = kPublicKeyToken;
    component.append_attribute("language") = kLanguage;
    component.append_attribute("versionScope") = kVersionScope;
    return component;
}

pugi::xml_node addChild(pugi::xml_node parent, const char* name)
{
    return parent.append_child(name);
}

void addTextChild(pugi::xml_node parent, const char* name, const std::string& value)
{
    addChild(parent, name).text().set(value.c_str());
}

void addTextChild(pugi::xml_node parent, const char* name, int value)
{
    addChild(parent, name).text().set(value);
}

void addTextChild(pugi::xml_node parent, const char* name, bool value)
{
    addChild(parent, name).text().set(value ? "true" : "false");
}

// ---------------------------------------------------------------- AutoLogon 密码

// unattend 的 <AutoLogon><Password><Value> 要求
// base64(UTF-16LE(password + "Password"))，且 PlainText 必须是 false。
std::string base64Encode(const std::vector<std::uint8_t>& bytes)
{
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 2 < bytes.size())
    {
        const std::uint32_t chunk = (static_cast<std::uint32_t>(bytes[i]) << 16) |
            (static_cast<std::uint32_t>(bytes[i + 1]) << 8) | static_cast<std::uint32_t>(bytes[i + 2]);
        out.push_back(table[(chunk >> 18) & 0x3F]);
        out.push_back(table[(chunk >> 12) & 0x3F]);
        out.push_back(table[(chunk >> 6) & 0x3F]);
        out.push_back(table[chunk & 0x3F]);
        i += 3;
    }
    const std::size_t rest = bytes.size() - i;
    if (rest == 1)
    {
        const std::uint32_t chunk = static_cast<std::uint32_t>(bytes[i]) << 16;
        out.push_back(table[(chunk >> 18) & 0x3F]);
        out.push_back(table[(chunk >> 12) & 0x3F]);
        out.append("==");
    }
    else if (rest == 2)
    {
        const std::uint32_t chunk =
            (static_cast<std::uint32_t>(bytes[i]) << 16) | (static_cast<std::uint32_t>(bytes[i + 1]) << 8);
        out.push_back(table[(chunk >> 18) & 0x3F]);
        out.push_back(table[(chunk >> 12) & 0x3F]);
        out.push_back(table[(chunk >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

std::string encodeAutoLogonPassword(const std::string& utf8Password)
{
    const std::string withSuffix = utf8Password + "Password";
    std::vector<std::uint8_t> utf16le;
    const int wide =
        MultiByteToWideChar(CP_UTF8, 0, withSuffix.c_str(), static_cast<int>(withSuffix.size()), nullptr, 0);
    if (wide <= 0)
    {
        return std::string();
    }
    std::wstring buffer(static_cast<std::size_t>(wide), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, withSuffix.c_str(), static_cast<int>(withSuffix.size()), buffer.data(), wide
    );
    utf16le.reserve(buffer.size() * 2);
    for (wchar_t ch : buffer)
    {
        utf16le.push_back(static_cast<std::uint8_t>(ch & 0xFF));
        utf16le.push_back(static_cast<std::uint8_t>((ch >> 8) & 0xFF));
    }
    return base64Encode(utf16le);
}

const char* networkLocationValue(const std::string& raw)
{
    if (raw == "home")
        return "Home";
    if (raw == "work")
        return "Work";
    if (raw == "public")
        return "Other";
    return nullptr;
}

// 落点依据 ADK 离线参考 Unattend.chm：
//   FirstLogonCommands -> SynchronousCommand：「run the first time a user logs on」，
//     「after logon but before the user sees the desktop」，逐条同步等待 -> 登录时
//   LogonCommands     -> AsynchronousCommand：「the first time that a user logs onto
//     the computer」，「The computer does not wait for one command to finish」
//     （不推迟桌面出现）-> 进桌面
// 两个元素的合法 pass 都是 oobeSystem。
bool isFirstLogonPhase(const std::string& phase)
{
    return phase == "logon";
}

bool isLogonCommandsPhase(const std::string& phase)
{
    return phase == "desktop";
}

// 一个字段都没填就不生成 <OEMInformation>：空的 OEM 段会让 OOBE 显示一个
// 没有厂商名的「支持」入口，比不写更糟。
bool hasOemContent(const osp::config::OemSettings& oem)
{
    return !oem.manufacturer.empty() || !oem.model.empty() || !oem.supportHours.empty() ||
        !oem.supportPhone.empty() || !oem.supportProvider.empty() || !oem.supportUrl.empty() ||
        !oem.logo.empty();
}

std::string buildCommandLine(const osp::config::RunPlanTask& task)
{
    if (task.arguments.empty())
    {
        return task.target;
    }
    return task.target + " " + task.arguments;
}

// SynchronousCommand 的 Order 必须从 1 连续递增
struct CommandList
{
    std::vector<std::string> commandLines;
    std::vector<std::string> descriptions;
};

} // namespace

const std::vector<const char*>& shellSetupSpecializeOrder()
{
    static const std::vector<const char*> kOrder{
        "ComputerName",
        "CopyProfile",
        "ProductKey",
        "RegisteredOrganization",
        "RegisteredOwner",
        // TimeZone 在 ADK 的 Child Elements 列表里按字母序排在 RegisteredOwner 之后
        "TimeZone"
    };
    return kOrder;
}

const std::vector<const char*>& shellSetupOobeSystemOrder()
{
    // 参考 Microsoft-Windows-Shell-Setup 的 oobeSystem 子元素，按文档的字母序：
    // AutoLogon, Display, FirstLogonCommands, LogonCommands, OEMInformation, OOBE, UserAccounts
    static const std::vector<const char*> kOrder{
        "AutoLogon",
        "Display",
        "FirstLogonCommands",
        "LogonCommands",
        "OEMInformation",
        "OOBE",
        "UserAccounts"
    };
    return kOrder;
}

const std::vector<const char*>& oemInformationChildOrder()
{
    // OEMInformation 的子元素，同样按文档字母序。
    // Manufacturer / Model / SupportHours / SupportPhone 在 Win10 文档里标为已弃用，
    // 但 Win7（本项目最低目标）只认它们，且 Win10+ 在缺 SupportProvider 时仍会用
    // Manufacturer，所以两代字段一起写。
    // Logo 在文档字母序里排在 Manufacturer 之后、Model 之前。
    static const std::vector<const char*> kOrder{
        "Manufacturer", "Logo", "Model", "SupportHours", "SupportPhone", "SupportProvider", "SupportURL"
    };
    return kOrder;
}

const std::vector<const char*>& asynchronousCommandChildOrder()
{
    // 参考 AsynchronousCommand 页：CommandLine / Description / Order，
    // 同页另有一个 RequiresUserInput 标注为 "This setting is not used."，故不生成
    static const std::vector<const char*> kOrder{"CommandLine", "Description", "Order"};
    return kOrder;
}

const std::vector<const char*>& oobeChildOrder()
{
    static const std::vector<const char*> kOrder{
        "HideEULAPage",
        "HideLocalAccountScreen",
        "HideOEMRegistrationScreen",
        "HideOnlineAccountScreens",
        "HideWirelessSetupInOOBE",
        "NetworkLocation",
        "OEMAppID",
        "ProtectYourPC",
        "SkipMachineOOBE",
        "SkipUserOOBE"
    };
    return kOrder;
}

const std::vector<const char*>& autoLogonChildOrder()
{
    static const std::vector<const char*> kOrder{"Domain", "Enabled", "LogonCount", "Password", "Username"};
    return kOrder;
}

const std::vector<const char*>& displayChildOrder()
{
    static const std::vector<const char*> kOrder{
        "ColorDepth", "DPI", "HorizontalResolution", "RefreshRate", "VerticalResolution"
    };
    return kOrder;
}

const std::vector<const char*>& synchronousCommandChildOrder()
{
    static const std::vector<const char*> kOrder{"CommandLine", "Description", "Order", "RequiresUserInput"};
    return kOrder;
}

const std::vector<const char*>& localAccountChildOrder()
{
    static const std::vector<const char*> kOrder{"Description", "DisplayName", "Group", "Name", "Password"};
    return kOrder;
}

bool resolveComputerName(const osp::config::SystemInfo& info, std::string& out, std::string& error)
{
    if (info.computerNameMode == "random")
    {
        // 参考 ComputerName 页面：星号表示由系统随机生成
        out = "*";
        return true;
    }

    if (info.computerNameMode == "prefixRandom")
    {
        const std::uint32_t hash =
            fnv1a(info.computerName + "|" + info.serialNumber + "|" + info.registeredName);
        static const char kHex[] = "0123456789ABCDEF";
        std::string name = info.computerName;
        for (int shift = 0; shift < 16; shift += 4)
        {
            name.push_back(kHex[(hash >> shift) & 0xFu]);
        }
        out = name;
        return validateComputerName(out, error);
    }

    out = info.computerName;
    return validateComputerName(out, error);
}

// 首次登录向导用 `rasphone.exe -a "<名称>"`：命令经 cmd 执行，双引号会提前
// 结束参数、%VAR% 会展开、& | < > ^ ( ) 会拆出第二条命令，控制符会拆行。
// 白名单只放字母、数字、空格、下划线、连字符和 CJK 统一表意文字（中文名常用），
// 其余字符直接拒绝并报错，不生成一条可被改写的命令。
bool isSafeConnectionName(const std::string& name, std::string& error)
{
    for (std::size_t i = 0; i < name.size();)
    {
        const unsigned char ch = static_cast<unsigned char>(name[i]);
        if (ch < 0x80)
        {
            const bool asciiAllowed = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                (ch >= '0' && ch <= '9') || ch == ' ' || ch == '_' || ch == '-';
            if (!asciiAllowed)
            {
                error = "宽带连接名称含不允许的字符（位置 " + std::to_string(i) +
                    "）：只允许中文、英文字母、数字、空格、下划线和连字符";
                return false;
            }
            ++i;
            continue;
        }

        // 解析 UTF-8 多字节码点，只接受 U+4E00–U+9FFF（CJK 统一表意文字）。
        std::size_t extra = 0;
        std::uint32_t codePoint = 0;
        if ((ch & 0xE0) == 0xC0)
        {
            extra = 1;
            codePoint = ch & 0x1F;
            if (codePoint < 2)
            {
                extra = 0; // 过长编码拒绝
            }
        }
        else if ((ch & 0xF0) == 0xE0)
        {
            extra = 2;
            codePoint = ch & 0x0F;
        }
        else if ((ch & 0xF8) == 0xF0)
        {
            extra = 3;
            codePoint = ch & 0x07;
        }
        if (extra == 0 || i + extra >= name.size())
        {
            error = "宽带连接名称含不允许的非 ASCII 字符（位置 " + std::to_string(i) +
                "）：只允许中文、英文字母、数字、空格、下划线和连字符";
            return false;
        }
        for (std::size_t j = 1; j <= extra; ++j)
        {
            const unsigned char next = static_cast<unsigned char>(name[i + j]);
            if ((next & 0xC0) != 0x80)
            {
                error = "宽带连接名称不是合法的 UTF-8（位置 " + std::to_string(i + j) + "）";
                return false;
            }
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        if (codePoint < 0x4E00 || codePoint > 0x9FFF)
        {
            error = "宽带连接名称含不允许的非 ASCII 字符（位置 " + std::to_string(i) +
                "）：只允许中文、英文字母、数字、空格、下划线和连字符";
            return false;
        }
        i += extra + 1;
    }
    return true;
}

GenResult generate(const osp::config::Config& cfg, const win7::OsVersion& targetOs)
{
    GenResult result;

    // Win8（6.2）起 OOBE 才有 HideOnlineAccountScreens；Win7 写了会被 OOBE 整份拒收
    const win7::OsVersion os = targetOs.major != 0 ? targetOs : win7::osVersion();
    const bool hideOnlineAccountSupported = os.major > 6 || (os.major == 6 && os.minor >= 2);

    std::string computerName;
    if (!resolveComputerName(cfg.systemInfo, computerName, result.error))
    {
        return result;
    }

    const bool showConnectionWizard = cfg.firstLogon.createConnection &&
        (cfg.firstLogon.connectionMode.empty() || cfg.firstLogon.connectionMode == "show");
    if (showConnectionWizard)
    {
        const std::string name =
            cfg.firstLogon.connectionName.empty() ? std::string("宽带连接") : cfg.firstLogon.connectionName;
        if (!isSafeConnectionName(name, result.error))
        {
            return result;
        }
    }

    pugi::xml_document doc;
    pugi::xml_node declaration = doc.append_child(pugi::node_declaration);
    declaration.append_attribute("version") = "1.0";
    declaration.append_attribute("encoding") = "utf-8";

    pugi::xml_node root = doc.append_child("unattend");
    root.append_attribute("xmlns") = kNamespace;
    root.append_attribute("xmlns:wcm") = kWcmNamespace;

    // ---------------------------------------------------------- generalize
    //
    // 两项都来自 2026-12-03 虚拟机实测拿到的 SC 真实产物
    // （C:\Windows\Panther\unattend.xml，SC 把它自己生成的应答文件拷到这里）：
    //
    //   <component name="Microsoft-Windows-PnpSysprep">
    //     <DoNotCleanUpNonPresentDevices>true</DoNotCleanUpNonPresentDevices>
    //     <PersistAllDeviceInstalls>true</PersistAllDeviceInstalls>
    //   </component>
    //
    // PersistAllDeviceInstalls 之前只敢「等对照 SC 的真实产物后再补」，
    // 现在有了实测产物，按原样补上：它让 generalize 保留已安装的设备驱动，
    // 配合「加载SRS磁盘控制器驱动」才能在换控制器后不起来找驱动。
    pugi::xml_node generalize = root.append_child("settings");
    generalize.append_attribute("pass") = "generalize";
    {
        pugi::xml_node component = addComponent(generalize, "Microsoft-Windows-PnpSysprep");
        addTextChild(component, "DoNotCleanUpNonPresentDevices", true);
        addTextChild(component, "PersistAllDeviceInstalls", true);
    }

    // ---------------------------------------------------------- specialize
    pugi::xml_node specialize = root.append_child("settings");
    specialize.append_attribute("pass") = "specialize";

    {
        pugi::xml_node component = addComponent(specialize, "Microsoft-Windows-Shell-Setup");
        // 顺序按 shellSetupSpecializeOrder()
        addTextChild(component, "ComputerName", computerName);

        // CopyProfile=true：把封装前当前用户的配置文件（桌面、开始菜单、文档、
        // 已装软件的 HKCU 设置）复制成"默认用户"模板，之后每个新建账户都拿到同一套。
        // 这是 SC 的固定行为 —— 实测产物 C:\Windows\Panther\unattend.xml 里
        // Shell-Setup/specialize 段逐字写着 <CopyProfile>true</CopyProfile>，
        // 与它界面上的复选框无关，所以我们也不绑任何开关，直接照写。
        addTextChild(component, "CopyProfile", true);

        if (!cfg.systemInfo.serialNumber.empty() && !isPlaceholderProductKey(cfg.systemInfo.serialNumber))
        {
            pugi::xml_node productKey = addChild(component, "ProductKey");
            addTextChild(productKey, "Key", cfg.systemInfo.serialNumber);
        }

        if (!cfg.systemInfo.registeredOrg.empty())
        {
            addTextChild(component, "RegisteredOrganization", cfg.systemInfo.registeredOrg);
        }
        if (!cfg.systemInfo.registeredName.empty())
        {
            addTextChild(component, "RegisteredOwner", cfg.systemInfo.registeredName);
        }

        // 目标机时区。SC 在这里写死 "China Standard Time"（实测产物逐字如此），
        // 我们改成跟随本机：host 层在生成前把本机 TimeZoneKeyName 填进
        // cfg.systemInfo.timeZone。写死厂商所在地的时区，对不在那个时区的用户就是错的，
        // 而且这一项没有任何"必须与 SC 一致"的功能理由。
        if (!cfg.systemInfo.timeZone.empty())
        {
            addTextChild(component, "TimeZone", cfg.systemInfo.timeZone);
        }
    }

    {
        // 空密码自动登录：unattend 的 <AutoLogon> 在密码为空时会被 Winlogon 静默忽略，
        // 只能改走 Winlogon 注册表。DefaultPassword 必须**存在**（空 REG_SZ 也算），
        // 否则 AutoAdminLogon 同样不生效。
        std::vector<std::string> commands;
        if (cfg.sysprep.autoLogon && cfg.sysprep.autoLogonPassword.empty())
        {
            const std::string userName = cfg.deploy.userName.empty() ? "Administrator" : cfg.deploy.userName;
            const std::string winlogon = "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
            commands.push_back("reg add \"" + winlogon + "\" /v AutoAdminLogon /t REG_SZ /d 1 /f");
            commands.push_back(
                "reg add \"" + winlogon + "\" /v DefaultUserName /t REG_SZ /d \"" + userName + "\" /f"
            );
            commands.push_back("reg add \"" + winlogon + "\" /v DefaultPassword /t REG_SZ /d \"\" /f");
            if (cfg.sysprep.autoLogonCount > 0)
            {
                commands.push_back(
                    "reg add \"" + winlogon + "\" /v AutoLogonCount /t REG_DWORD /d " +
                    std::to_string(cfg.sysprep.autoLogonCount) + " /f"
                );
            }
        }

        // 启用内置 Administrator 必须放在 specialize，不能放在封装前。
        //
        // 实测（2026-12-05，Win10 22H2 母盘）：封装前执行 `net user Administrator /active:yes`
        // 确实能把账户启用（确认过 Enabled=True），但 sysprep /generalize 跑完又变回
        // 「帐户启用 No」。也就是说在母盘上先启用会被通用化抹掉。
        //
        // specialize 在通用化之后、OOBE 之前、每台目标机各跑一次，时序才是对的 ——
        // 也正好对应 SC 把这个复选框放在「部署过程」页而不是封装页。
        if (cfg.deploy.enableAdministrator)
        {
            commands.push_back("net user Administrator /active:yes");
        }

        // 登记部署入口（SC 的 ScTasks.exe /Reg）：让「部署中途重启」这件事能被接上。
        // 只写一条 shell 条件表达式，盘上没有组件时静默跳过，与 FirstLogonCommands 同款保护。
        // 顺序放在任务之前：任务失败时登录任务还在，下次登录会重试整段。
        if (cfg.deploy.installRuntime)
        {
            commands.push_back(
                "cmd /c if exist \"%" + std::string("SystemRoot") + "%\\System32\\osp\\osptd.exe\" \"%" +
                std::string("SystemRoot") + "%\\System32\\osp\\osptd.exe\" --register"
            );
        }

        for (const auto& task : cfg.runPlan)
        {
            if (task.phase == "postinstall")
            {
                commands.push_back(buildCommandLine(task));
            }
        }

        // 一条命令都没有时整个 component 都不写。原来无条件建出来，
        // 生成的 XML 里会留一个空的 <component name="Microsoft-Windows-Deployment" />，
        // 与 SC 的产物对照时属于噪声（SC 那里必有 RunSynchronous）。
        if (!commands.empty())
        {
            pugi::xml_node component = addComponent(specialize, "Microsoft-Windows-Deployment");
            pugi::xml_node runSync = addChild(component, "RunSynchronous");
            int order = 1;
            for (const std::string& commandLine : commands)
            {
                pugi::xml_node command = addChild(runSync, "RunSynchronousCommand");
                command.append_attribute("wcm:action") = "add";
                // 顺序按 synchronousCommandChildOrder() 的子集：Order, Path
                addTextChild(command, "Order", order);
                addTextChild(command, "Path", commandLine);
                ++order;
            }
        }
    }

    if (!cfg.sysprep.workgroup.empty() || !cfg.sysprep.domain.empty())
    {
        pugi::xml_node component = addComponent(specialize, "Microsoft-Windows-UnattendedJoin");
        pugi::xml_node identification = addChild(component, "Identification");
        // 参考 Identification 页：JoinDomain 与 JoinWorkgroup 互斥，只能出现一个
        if (!cfg.sysprep.domain.empty())
        {
            addTextChild(identification, "JoinDomain", cfg.sysprep.domain);
        }
        else
        {
            addTextChild(identification, "JoinWorkgroup", cfg.sysprep.workgroup);
        }
    }

    // --------------------------------------------------------- oobeSystem
    pugi::xml_node oobeSystem = root.append_child("settings");
    oobeSystem.append_attribute("pass") = "oobeSystem";

    {
        pugi::xml_node component = addComponent(oobeSystem, "Microsoft-Windows-Shell-Setup");

        // 顺序按 shellSetupOobeSystemOrder()：AutoLogon -> Display ->
        // FirstLogonCommands -> OOBE -> UserAccounts
        if (cfg.sysprep.autoLogon)
        {
            pugi::xml_node autoLogon = addChild(component, "AutoLogon");
            // 顺序按 autoLogonChildOrder()：Domain -> Enabled -> LogonCount -> Password -> Username
            addTextChild(autoLogon, "Enabled", true);
            addTextChild(autoLogon, "LogonCount", cfg.sysprep.autoLogonCount);
            if (!cfg.sysprep.autoLogonPassword.empty())
            {
                // Winlogon 会静默忽略没有 <Password> 的 <AutoLogon>，密码必须按
                // base64(UTF-16LE(密码 + "Password")) 写进 Value，且 PlainText=false
                pugi::xml_node password = addChild(autoLogon, "Password");
                addTextChild(password, "Value", encodeAutoLogonPassword(cfg.sysprep.autoLogonPassword));
                addTextChild(password, "PlainText", false);
            }
            const std::string userName = cfg.deploy.userName.empty() ? "Administrator" : cfg.deploy.userName;
            addTextChild(autoLogon, "Username", userName);
        }

        if (cfg.firstLogon.resolutionX > 0 && cfg.firstLogon.resolutionY > 0)
        {
            pugi::xml_node display = addChild(component, "Display");
            // 顺序按 displayChildOrder()
            if (cfg.firstLogon.colorDepth > 0)
            {
                addTextChild(display, "ColorDepth", cfg.firstLogon.colorDepth);
            }
            addTextChild(display, "HorizontalResolution", cfg.firstLogon.resolutionX);
            if (cfg.firstLogon.refreshRate > 0)
            {
                addTextChild(display, "RefreshRate", cfg.firstLogon.refreshRate);
            }
            addTextChild(display, "VerticalResolution", cfg.firstLogon.resolutionY);
        }

        // 登录时 -> FirstLogonCommands（桌面出现前同步执行）
        CommandList commands;
        if (cfg.firstLogon.runDeviceManager)
        {
            commands.commandLines.emplace_back("devmgmt.msc");
            commands.descriptions.emplace_back("运行设备管理器");
        }
        for (const auto& task : cfg.runPlan)
        {
            if (isFirstLogonPhase(task.phase))
            {
                commands.commandLines.push_back(buildCommandLine(task));
                commands.descriptions.emplace_back(task.phase);
            }
        }

        // 部署运行时钩子：工序 12 把 osptd.exe + 运行计划铺到 System32\osp，
        // 这里挂一条登录命令把它拉起来（SC 的 ScTasks.exe /Logon 就是这个位置）。
        // 指向启动器而不是 osptd 本体 —— 钩子在通用化之前就写进应答文件，
        // 组件却是之后才铺的；万一封装在工序 8 之后失败，启动器会静默退出。
        if (cfg.deploy.installRuntime)
        {
            commands.commandLines.push_back(osp::runtime::hookCommandLine());
            commands.descriptions.emplace_back("启动部署运行时");
        }

        // 宽带连接（SC 的 Rb_Show_nc「倒计时创建[有界面]」）：首次进桌面时弹创建向导。
        // rasphone -a 就是「添加新连接」向导本身，用户点几下就建好——这就是 SC
        // 那个「询问是否创建」的行为，不需要我们自己画一个倒计时的窗口。
        if (showConnectionWizard)
        {
            const std::string name = cfg.firstLogon.connectionName.empty() ? std::string("宽带连接")
                                                                           : cfg.firstLogon.connectionName;
            commands.commandLines.push_back("rasphone.exe -a \"" + name + "\"");
            commands.descriptions.emplace_back("创建宽带连接（询问用户）");
        }

        if (!commands.commandLines.empty())
        {
            pugi::xml_node firstLogon = addChild(component, "FirstLogonCommands");
            int order = 1;
            for (std::size_t i = 0; i < commands.commandLines.size(); ++i)
            {
                pugi::xml_node command = addChild(firstLogon, "SynchronousCommand");
                command.append_attribute("wcm:action") = "add";
                // 顺序按 synchronousCommandChildOrder()
                addTextChild(command, "CommandLine", commands.commandLines[i]);
                addTextChild(command, "Description", commands.descriptions[i]);
                addTextChild(command, "Order", order);
                ++order;
            }
        }

        // 进桌面 -> LogonCommands（异步执行，不推迟桌面出现）
        CommandList logonCommands;
        for (const auto& task : cfg.runPlan)
        {
            if (isLogonCommandsPhase(task.phase))
            {
                logonCommands.commandLines.push_back(buildCommandLine(task));
                logonCommands.descriptions.emplace_back(task.phase);
            }
        }

        if (!logonCommands.commandLines.empty())
        {
            pugi::xml_node logon = addChild(component, "LogonCommands");
            int order = 1;
            for (std::size_t i = 0; i < logonCommands.commandLines.size(); ++i)
            {
                pugi::xml_node command = addChild(logon, "AsynchronousCommand");
                command.append_attribute("wcm:action") = "add";
                // 顺序按 asynchronousCommandChildOrder()
                addTextChild(command, "CommandLine", logonCommands.commandLines[i]);
                addTextChild(command, "Description", logonCommands.descriptions[i]);
                addTextChild(command, "Order", order);
                ++order;
            }
        }

        // OEM 信息：文档字母序里排在 LogonCommands 与 OOBE 之间
        // SA_Swb_oemlogo：遇品牌电脑用 SMBIOS 读到的厂商/型号补空字段。
        // SC 靠它自己的品牌库；我们用机器自己报的值，不需要品牌素材（§5）。
        osp::config::OemSettings oemInfo = cfg.oem;
        if (oemInfo.autoBrandInfo && (oemInfo.manufacturer.empty() || oemInfo.model.empty()))
        {
            const ::osp::oem::BiosInfo bios = ::osp::oem::readBios();
            if (oemInfo.manufacturer.empty() && !bios.manufacturer.empty())
            {
                oemInfo.manufacturer = bios.manufacturer;
            }
            if (oemInfo.model.empty() && !bios.productName.empty())
            {
                oemInfo.model = bios.productName;
            }
        }

        if (hasOemContent(oemInfo))
        {
            pugi::xml_node oem = addChild(component, "OEMInformation");
            // 顺序按 oemInformationChildOrder()
            if (!oemInfo.manufacturer.empty())
            {
                addTextChild(oem, "Manufacturer", oemInfo.manufacturer);
            }
            if (!oemInfo.model.empty())
            {
                addTextChild(oem, "Model", oemInfo.model);
            }
            // 厂商图片（DFM 的 Ed_OemLogo / Pic_Logo）。unattend 的 OEMInformation
            // 支持 <Logo>，指向 BMP。路径由用户给，我们不预置任何品牌素材（宪章 §5）。
            if (!oemInfo.logo.empty())
            {
                addTextChild(oem, "Logo", oemInfo.logo);
            }
            if (!oemInfo.supportHours.empty())
            {
                addTextChild(oem, "SupportHours", oemInfo.supportHours);
            }
            if (!oemInfo.supportPhone.empty())
            {
                addTextChild(oem, "SupportPhone", oemInfo.supportPhone);
            }
            if (!oemInfo.supportProvider.empty())
            {
                addTextChild(oem, "SupportProvider", oemInfo.supportProvider);
            }
            if (!oemInfo.supportUrl.empty())
            {
                addTextChild(oem, "SupportURL", oemInfo.supportUrl);
            }
        }

        // SC 的 Cb_SetNetWork 只有「自动设置网络位置」一个勾选框：勾了就按工作网络写。
        // networkLocation 显式给了值时以它为准（命令行 / 高级用法）。
        const std::string requested =
            cfg.optimization.networkLocation.empty() && cfg.optimization.autoNetworkLocation
            ? std::string("work")
            : cfg.optimization.networkLocation;
        const char* location = networkLocationValue(requested);
        if (cfg.deploy.skipOobe || location != nullptr)
        {
            pugi::xml_node oobe = addChild(component, "OOBE");
            // 顺序按 oobeChildOrder()
            if (cfg.deploy.skipOobe)
            {
                addTextChild(oobe, "HideEULAPage", true);
                if (hideOnlineAccountSupported)
                {
                    addTextChild(oobe, "HideOnlineAccountScreens", true);
                }
                addTextChild(oobe, "HideWirelessSetupInOOBE", true);
            }
            if (location != nullptr)
            {
                // 显式构造 std::string：否则 const char* 会优先匹配 bool 重载
                addTextChild(oobe, "NetworkLocation", std::string(location));
            }
            if (cfg.deploy.skipOobe)
            {
                // 跳过 OOBE，不只是遮住页面。两项在 Win10+ 已 deprecated，
                // 真机矩阵要复核是否仍生效。
                addTextChild(oobe, "SkipMachineOOBE", true);
                addTextChild(oobe, "SkipUserOOBE", true);
            }
        }

        if (cfg.deploy.autoCreateUser && !cfg.deploy.userName.empty())
        {
            pugi::xml_node userAccounts = addChild(component, "UserAccounts");
            pugi::xml_node localAccounts = addChild(userAccounts, "LocalAccounts");
            pugi::xml_node account = addChild(localAccounts, "LocalAccount");
            account.append_attribute("wcm:action") = "add";
            // 顺序按 localAccountChildOrder()
            if (!cfg.deploy.userGroup.empty())
            {
                addTextChild(account, "Group", cfg.deploy.userGroup);
            }
            addTextChild(account, "Name", cfg.deploy.userName);
            // 密码空也显式写 <Password>：省略密码时 Win7 会给账户挂上「首次登录必须改密码」，
            // 自动登录就卡在对话框上（实测）。空密码与其他密码同样按 base64(UTF-16LE(pw+"Password")) 编码。
            pugi::xml_node password = addChild(account, "Password");
            addTextChild(password, "Value", encodeAutoLogonPassword(cfg.deploy.userPassword));
            addTextChild(password, "PlainText", false);
        }
    }

    std::ostringstream stream;
    doc.save(stream, "  ", pugi::format_default | pugi::format_indent);
    result.xml = stream.str();
    result.ok = true;
    return result;
}

bool writeToFile(const std::string& utf8Path, const std::string& xml, std::string& error)
{
    // 父目录不存在时先建出来：--gen-unattend cfg --out run\unattend.xml 很常见，
    // --gen-runplan 那边（host 的 writeTextFile）已经是这个语义，两边不能分叉。
    const std::filesystem::path path = osp::win7::pathFromUtf8(utf8Path);
    if (path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "cannot open for writing: " + utf8Path;
        return false;
    }

    out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    out.close();

    if (!out)
    {
        error = "write failed: " + utf8Path;
        return false;
    }
    return true;
}

} // namespace osp::unattend
