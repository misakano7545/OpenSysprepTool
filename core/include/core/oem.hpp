#pragma once

// OEM 信息：识别本机厂商 + 生成 unattend 的 <OEMInformation>
//
// 对标 SC 的「OEM 智能识别」。它的数据是一棵 Scoem\<品牌>\ 目录，每个品牌两份
// 配置文件：nt6.ini（Vista 之后）与 nt5.ini（XP 时代）。nt6.ini 的形状是
//
//   [Support]        Url= / Tel= / Stime=
//   [General_CHS]    Manufacturer= / Model=
//   [General_EN]     Manufacturer= / Model=
//
// 这五个字段正好对上 unattend 的 OEMInformation 子元素，所以「导入 OEM 档案」
// 与「写进应答文件」是同一张表，不需要中间翻译层。本模块只认这个**格式**，
// 不搬运 SC 的品牌数据（那些图片与文案各有其权利人，见宪章 §6.1）。
//
// 注意 Win10 之后 Manufacturer / Model / Logo / SupportHours / SupportPhone
// 在文档里标注为已弃用，改为 SupportProvider + SupportURL；但 Win7（本项目
// 最低目标）仍然只认老的那几个。所以两边都写：老字段给 Win7，新字段给 Win10+。

#include <string>
#include <vector>

#include "core/config.hpp"

#include "core/win7.hpp"

namespace osp::oem {

// 一台机器的 BIOS 标识，来自 HKLM\HARDWARE\DESCRIPTION\System\BIOS。
// 走注册表而不是 WMI：这是系统启动时就填好的静态值，读一次几毫秒，
// 而 WMI 的 Win32_ComputerSystem 在某些机器上要几百毫秒甚至更久。
struct BiosInfo
{
    bool ok = false;
    std::string manufacturer; // SystemManufacturer，如 "LENOVO"
    std::string productName;  // SystemProductName，如 "20UD..."
    std::string version;      // SystemVersion
    std::string family;       // SystemFamily
    std::string biosVendor;   // BIOSVendor
    std::string biosVersion;  // BIOSVersion
    std::string error;
};

BiosInfo readBios();

// OEM 档案：字段与 unattend OEMInformation 一一对应
struct Profile
{
    std::string manufacturer;    // -> <Manufacturer>（Win7 显示用；Win10+ 已弃用但仍被读取）
    std::string model;           // -> <Model>
    std::string supportHours;    // -> <SupportHours>（Win7）
    std::string supportPhone;    // -> <SupportPhone>（Win7）
    std::string supportProvider; // -> <SupportProvider>（Win10+ 显示名，优先于此）
    std::string supportUrl;      // -> <SupportURL>
    std::string source;          // 来源说明：哪份 ini、选了什么语言
};

// 从 SC 的 nt6.ini / nt5.ini 读档案。
// language 取 "CHS" 或 "EN"：优先 [General_<language>]，取不到回退 [General]。
// nt5.ini 只有 [General]，所以一条路径同时覆盖两种代次。
struct LoadResult
{
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    Profile profile;
};

LoadResult loadIni(const std::string& utf8Path, const std::string& language = "CHS");

// ---------------------------------------------------------------- 预设品牌标识
//
// SC 的「预设品牌标识」下拉（Cb_OemManufacturerlist）列的是它自带 Scoem\<品牌>\ 目录下的
// 品牌，选中一个就把那份 nt6.ini 填进 OEM 各格。本仓库不分发任何品牌素材（宪章 §5），
// 所以这里改成**读用户自己的档案目录**：目录下每个子目录算一个品牌，
// 里面放 nt6.ini（或 nt5.ini）。没有目录就是空表，下拉里只剩「（不预设）」。
struct BrandProfile
{
    std::string brand;        // 子目录名，即品牌键
    std::string iniPath;      // 命中的 nt6.ini；没有就 nt5.ini
    std::string manufacturer; // ini 里的 Manufacturer（可能为空）
};

// 列目录下的品牌。目录不存在 / 不是目录 / 一个品牌都没有时返回空表并写 error，不抛。
std::vector<BrandProfile>
listBrandProfiles(const std::string& utf8Dir, std::string& error, const std::string& language = "CHS");

// 把档案写进配置的 oem 段。只覆盖厂商/型号/支持信息那几格 ——
// 厂商图片、IE 标题、开始菜单是用户自己的东西，换品牌不该把它们冲掉。
void applyProfileToOem(const Profile& profile, config::OemSettings& oem);

// OEM 页「预览」的正文：把当前配置会落盘的内容逐条摆出来（含落点与尺寸校核）。
// 抽到 core 是因为它要被三处共用：界面弹窗、命令行 --oem-preview、验收脚本。
std::string buildPreviewText(
    const config::OemSettings& oem, const std::string& registeredName, const std::string& registeredOrg
);

// 没有 ini 时的兜底：直接用 BIOS 的厂商与型号，只填 manufacturer/model。
Profile fromBios(const BiosInfo& bios);

// 档案是否有可写内容（全空则不该生成 <OEMInformation>）
bool hasContent(const Profile& profile);

// 按 SC 的品牌目录布局推断品牌：dir 下每个子目录视为一个品牌，
// 逐个读它的 nt6.ini（没有就试 nt5.ini），用 Manufacturer 与 BIOS 的厂商名做匹配。
// 返回匹配到的品牌目录名；匹配不上返回空。
struct DetectResult
{
    bool ok = false;
    std::string brand;   // 目录名，如 "Lenovo"
    std::string iniPath; // 命中的 ini 绝对路径
    Profile profile;
    std::vector<std::string> tried;
    std::vector<std::string> warnings;
    std::string error;
};

// SC 的品牌串表（ScDeployBG 里那张 49 条的硬编码 OEM 字符串表）。
// 一个 struct 表 + 一条匹配规则，不涉及任何品牌素材：品牌键只是目录名与文件名，
// 图片仍然由用户自己提供（宪章 §5 / §7：不搬运品牌资产）。
struct BrandRule
{
    const char* brand;  // 规范化的品牌键，小写，用于目录/文件名
    const char* needle; // BIOS 厂商/型号里应该出现的片段（大小写不敏感的子串）
    const char* source; // SC 表里的原始字符串，便于与样本对照
};

// 返回 SC 那张表的全部规则（顺序即 SC 的顺序）
const std::vector<BrandRule>& brandRules();

// 按 BIOS 的 Manufacturer（必要时也看 ProductName / Version）判品牌。
// 匹配不上返回 "unknown"。同一品牌有多个别名时（LENOVO / LEGEND / Lenovo），
// 命中哪个都归到同一个品牌键。
std::string classifyBrand(const BiosInfo& bios);

// 只判一个字符串的品牌（给单测和「已经有厂商名」的调用方用）
std::string classifyBrandText(const std::string& manufacturer);

DetectResult
detectFromSkinDir(const std::string& utf8SkinDir, const BiosInfo& bios, const std::string& language = "CHS");

// ---------------------------------------------------------------- 厂商图片（Lab_OemLogo）
//
// SC 分两代铺这张图（Scpt_unpacked.exe 实测）：
//   NT6（Vista/7/8/8.1）：CopyFile(用户图 → %windir%\Web\Oemlogo.bmp)，
//     再把 HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\OEMInformation 的 Logo
//     设成那个路径（0x8bcfa3–0x8bd078）。「系统属性」里那块图读的就是这个值。
//   NT5（XP/2003）：%windir%\system32\Oemlogo.bmp + %windir%\system32\oeminfo.ini
//     （[General] Manufacturer/Model + [Support Information]）。
//
// Win10 起「系统属性」被「设置 → 关于」取代，那块图不再显示 —— SC 写了也不显示。
// 所以 Win10+ 明确跳过并说明，不假装做了。
struct LogoPlan
{
    bool applicable = false;   // 目标系统会不会显示厂商图片
    bool nt5 = false;          // true = XP/2003 的 oeminfo.ini 那条路
    std::string imagePath;     // 映像内的目标路径（绝对，带盘符）
    std::string registryValue; // NT6：写进 OEMInformation\Logo 的值；NT5 为空
    std::string oemInfoPath;   // NT5：oeminfo.ini 的路径；NT6 为空
    std::string reason;        // 不适用时给人看的原因
};

// 纯计算：给定映像根与目标系统版本，得出这张图该落到哪。不做任何写操作，
// 所以 plan()/dry-run 也能调用，界面与真跑看到的落点一致。
LogoPlan planLogo(const std::string& systemRoot, const win7::OsVersion& os);

// 读 BMP 头（BITMAPFILEHEADER + BITMAPINFOHEADER）。不是 BMP 返回 false。
bool readBmpInfo(const std::string& utf8Path, int& width, int& height, int& bitCount, std::string& error);

struct LogoDeployOptions
{
    std::string sourcePath;                // 用户选的图（本机路径，UTF-8）；空 = 什么都不做
    std::string systemRoot;                // 映像根；空 = 本机 %SystemRoot%
    win7::OsVersion os;                    // 目标系统版本（决定落点）
    std::string manufacturer;              // NT5 的 oeminfo.ini [General] Manufacturer
    std::string model;                     // NT5 的 [General] Model
    std::vector<std::string> supportLines; // NT5 的 [Support Information] Line1..N
    // 是否真的写 HKLM。单测必须传 false：那会改到跑测试的这台机器。
    bool applyRegistry = false;
    // [Link] 段：oeminfo.ini 里除了厂商/型号，还记着开始菜单项的名称与说明。
    // SC 的加载器读的就是 [Link] Info / [Link] InfoTip（Scpt 0x8e2d7a / 0x8e2da3）。
    std::string linkInfo;
    std::string linkTip;
    // 写到哪个键。默认就是真键；留这个口子是给「自检」用的 ——
    // 验注册表那条路不该顺手改掉跑测试这台机器的「系统属性」。
    std::string registryKey;
};

struct LogoDeployResult
{
    bool ok = true;
    bool skipped = false;
    std::string reason;        // skipped 时给人看的原因
    std::string deployedPath;  // 实际写进映像的路径；空 = 没铺
    std::string registryValue; // 写进 OEMInformation\Logo 的值；空 = 不写
    int width = 0;
    int height = 0;
    int bitCount = 0;
    std::vector<std::string> log;
    std::vector<std::string> warnings;
};

// 把图铺进映像（必要时写注册表 / oeminfo.ini）。每个落盘动作都读回核对 ——
// 「复制过了」和「复制成功」是两件事。
LogoDeployResult deployLogo(const LogoDeployOptions& options);

// NT5 的 oeminfo.ini 正文。抽出来是为了让单测能逐节核对。
std::string buildOemInfoIni(
    const std::string& manufacturer,
    const std::string& model,
    const std::vector<std::string>& supportLines,
    const std::string& linkInfo = std::string(),
    const std::string& linkTip = std::string()
);

} // namespace osp::oem
