#include "core/oem.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <cwchar>

#include <windows.h>

#include "core/ini.hpp"
#include "core/win7.hpp"

namespace osp::oem {
namespace {

std::string trim(const std::string& text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0)
    {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0)
    {
        --end;
    }
    return text.substr(begin, end - begin);
}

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
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size);
    return out;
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
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr
    );
    return out;
}

std::string readString(HKEY root, const wchar_t* subKey, const wchar_t* name)
{
    std::wstring buffer(512, L'\0');
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        DWORD bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
        DWORD type = 0;
        const LSTATUS status = RegGetValueW(root, subKey, name, RRF_RT_REG_SZ, &type, buffer.data(), &bytes);
        if (status == ERROR_SUCCESS)
        {
            const std::size_t length = bytes / sizeof(wchar_t);
            std::size_t actual = 0;
            while (actual < length && buffer[actual] != L'\0')
            {
                ++actual;
            }
            buffer.resize(actual);
            return toUtf8(buffer);
        }
        if (status == ERROR_MORE_DATA)
        {
            // 值比缓冲区长：按返回的长度重来一次
            buffer.resize(bytes / sizeof(wchar_t) + 1);
            continue;
        }
        return std::string();
    }
    return std::string();
}

std::string lowerAscii(const std::string& text)
{
    std::string out = text;
    for (char& ch : out)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string upperAscii(const std::string& text)
{
    std::string out = text;
    for (char& ch : out)
    {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return out;
}

// 品牌名匹配：BIOS 里的厂商名往往带尾缀或与目录名不完全一致
// （"LENOVO" vs "Lenovo"、"Hewlett-Packard" vs "HP"）。
// 这里只做两件事：忽略大小写；一方包含另一方即算命中。
bool brandMatches(const std::string& brand, const std::string& biosManufacturer)
{
    const std::string a = lowerAscii(trim(brand));
    const std::string b = lowerAscii(trim(biosManufacturer));
    if (a.empty() || b.empty())
    {
        return false;
    }
    return a == b || b.find(a) != std::string::npos || a.find(b) != std::string::npos;
}

} // namespace

BiosInfo readBios()
{
    BiosInfo info;
    const wchar_t* kPath = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    info.manufacturer = readString(HKEY_LOCAL_MACHINE, kPath, L"SystemManufacturer");
    info.productName = readString(HKEY_LOCAL_MACHINE, kPath, L"SystemProductName");
    info.version = readString(HKEY_LOCAL_MACHINE, kPath, L"SystemVersion");
    info.family = readString(HKEY_LOCAL_MACHINE, kPath, L"SystemFamily");
    info.biosVendor = readString(HKEY_LOCAL_MACHINE, kPath, L"BIOSVendor");
    info.biosVersion = readString(HKEY_LOCAL_MACHINE, kPath, L"BIOSVersion");

    if (info.manufacturer.empty() && info.productName.empty())
    {
        info.ok = false;
        info.error = "BIOS 标识读不到（HKLM\\HARDWARE\\DESCRIPTION\\System\\BIOS 为空）";
        return info;
    }
    info.ok = true;
    return info;
}

LoadResult loadIni(const std::string& utf8Path, const std::string& language)
{
    LoadResult result;

    const ini::Document doc = ini::loadFile(utf8Path);
    if (!doc.ok)
    {
        result.error = doc.error;
        return result;
    }
    result.warnings = doc.warnings;

    // [General_<LANG>] 优先，退回 [General]（nt5.ini 只有后者）
    std::string generalSection = "General_" + upperAscii(language);
    if (!doc.has(generalSection, "Manufacturer") && !doc.has(generalSection, "Model"))
    {
        generalSection = "General";
    }

    Profile& p = result.profile;
    p.manufacturer = trim(doc.get(generalSection, "Manufacturer"));
    p.model = trim(doc.get(generalSection, "Model"));
    // [Support] 是 nt6 的写法，[Support Information] 是 nt5 的，两个都看
    p.supportUrl = trim(doc.get("Support", "Url"));
    if (p.supportUrl.empty())
    {
        p.supportUrl = trim(doc.get("Support", "URL"));
    }
    p.supportPhone = trim(doc.get("Support", "Tel"));
    p.supportHours = trim(doc.get("Support", "Stime"));
    p.supportProvider = trim(doc.get("Support", "Provider"));

    if (p.manufacturer.empty() && p.model.empty() && p.supportUrl.empty() && p.supportPhone.empty())
    {
        result.error = "这份 ini 里没有可用的 OEM 字段（找过 " + generalSection + " 与 [Support]）";
        return result;
    }

    p.source = utf8Path + "（" + generalSection + "）";
    result.ok = true;
    return result;
}

Profile fromBios(const BiosInfo& bios)
{
    Profile profile;
    if (!bios.ok)
    {
        return profile;
    }
    profile.manufacturer = trim(bios.manufacturer);
    profile.model = trim(bios.productName);
    profile.supportProvider = profile.manufacturer;
    profile.source = "BIOS 标识（HKLM\\HARDWARE\\DESCRIPTION\\System\\BIOS）";
    return profile;
}

bool hasContent(const Profile& profile)
{
    return !profile.manufacturer.empty() || !profile.model.empty() || !profile.supportUrl.empty() ||
        !profile.supportPhone.empty() || !profile.supportHours.empty() || !profile.supportProvider.empty();
}

// ---------------------------------------------------------------- 品牌判定

namespace {

// 表就是 ScDeployBG 里那张硬编码 OEM 串表，顺序照抄，一条不多一条不少。
// 竖着写成三列，改动时容易看出「哪条是哪个品牌」。
const std::vector<BrandRule> kBrandRules = {
    {"unknown", "Unknown", "Unknown"},
    {"huawei", "HUAWEI", "HUAWEI"},
    {"huawei", "Timi", "Timi"},
    {"apple", "Apple Inc.", "Apple Inc."},
    {"apple", "Apple", "Apple"},
    {"microsoft", "Microsoft Corporation", "Microsoft Corporation"},
    {"microsoft", "surface", "surface"},
    {"microsoft", "Microsoft", "Microsoft"},
    {"alienware", "Alienware", "Alienware"},
    {"lenovo", "LENOVO", "LENOVO"},
    {"lenovo", "LEGEND", "LEGEND"},
    {"lenovo", "Lenovo", "Lenovo"},
    {"acer", "Acer", "Acer"},
    {"hasee", "HASEE Computer", "HASEE Computer"},
    {"hasee", "Hasee Computer Co.,Ltd.", "Hasee Computer Co.,Ltd."},
    {"hasee", "Hasee", "Hasee"},
    {"hasee", "HASEE", "HASEE"},
    {"terrans", "Terrans Force", "Terrans Force"},
    {"haier", "Haier", "Haier"},
    {"sony", "Sony", "Sony"},
    {"thtf", "Thtf", "Thtf"},
    {"thtf", "thtf", "thtf"},
    {"vmware", "VmWare", "VmWare"},
    {"vmware", "VMware, Inc.", "VMware, Inc."},
    {"virtualbox", "innotek GmbH", "innotek GmbH"},
    {"virtualbox", "VirtualBox", "VirtualBox"},
    {"asus", "ASUSTeK COMPUTER INC.", "ASUSTeK COMPUTER INC."},
    {"asus", "Asus", "Asus"},
    {"dell", "Dell Inc.", "Dell Inc."},
    {"dell", "Dell", "Dell"},
    {"hp", "Hewlett-Packard", "Hewlett-Packard"},
    {"hp", "HP", "HP"},
    {"benq", "BenQ", "BenQ"},
    {"gigabyte", "Gigabyte Technology Co., Ltd.", "Gigabyte Technology Co., Ltd."},
    {"gigabyte", "Gigabyte", "Gigabyte"},
    {"msi", "Micro-Star International Co., Ltd.", "Micro-Star International Co., Ltd."},
    {"msi", "MSI", "MSI"},
    {"foxconn", "Foxconn", "Foxconn"},
    {"intel", "INTEL", "INTEL"},
    {"samsung", "SAMSUNG ELECTRONICS CO., LTD.", "SAMSUNG ELECTRONICS CO., LTD."},
    {"samsung", "SAMSUNG", "SAMSUNG"},
    {"samsung", "Samsung", "Samsung"},
    {"onda", "Onda Technology Corporation", "Onda Technology Corporation"},
    {"onda", "Onda", "Onda"},
    {"toshiba", "TOSHIBA", "TOSHIBA"},
    {"toshiba", "Toshiba", "Toshiba"},
    {"gateway", "Gateway", "Gateway"},
    {"emachines", "eMachines", "eMachines"},
};

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

} // namespace

const std::vector<BrandRule>& brandRules()
{
    return kBrandRules;
}

std::string classifyBrandText(const std::string& manufacturer)
{
    if (manufacturer.empty())
    {
        return "unknown";
    }
    const std::string haystack = lower(manufacturer);
    // 长串优先：先试最具体的（"Hasee Computer Co.,Ltd." 先于 "Hasee"），
    // 否则 "HASEE Computer" 会被 "HASEE" 抢走，虽然品牌一样，但报告里想写具体的那条。
    const BrandRule* best = nullptr;
    for (const BrandRule& rule : kBrandRules)
    {
        if (std::string(rule.brand) == "unknown")
        {
            continue;
        }
        if (haystack.find(lower(rule.needle)) == std::string::npos)
        {
            continue;
        }
        if (best == nullptr || std::strlen(rule.needle) > std::strlen(best->needle))
        {
            best = &rule;
        }
    }
    if (best == nullptr)
    {
        return "unknown";
    }
    return best->brand;
}

std::string classifyBrand(const BiosInfo& bios)
{
    // 先看 Manufacturer（SC 表里绝大多数就是这个字段），
    // 再退到 ProductName / Version —— 有些机器 Manufacturer 写 "To Be Filled By O.E.M."，
    // 真正的品牌只出现在型号里。
    std::string brand = classifyBrandText(bios.manufacturer);
    if (brand != "unknown")
    {
        return brand;
    }
    brand = classifyBrandText(bios.productName);
    if (brand != "unknown")
    {
        return brand;
    }
    return classifyBrandText(bios.version);
}

DetectResult
detectFromSkinDir(const std::string& utf8SkinDir, const BiosInfo& bios, const std::string& language)
{
    DetectResult result;

    if (utf8SkinDir.empty())
    {
        result.error = "没有给品牌目录";
        return result;
    }

    std::error_code ec;
    const std::filesystem::path root = osp::win7::pathFromUtf8(utf8SkinDir);
    if (!std::filesystem::is_directory(root, ec))
    {
        result.error = "品牌目录不存在或不是目录：" + utf8SkinDir;
        return result;
    }

    // 品牌目录顺序不稳定，排序后再试，保证同样输入同样结果
    std::vector<std::filesystem::path> brands;
    for (const auto& item : std::filesystem::directory_iterator(root, ec))
    {
        if (item.is_directory(ec))
        {
            brands.push_back(item.path());
        }
    }
    std::sort(brands.begin(), brands.end());

    for (const std::filesystem::path& brandDir : brands)
    {
        const std::string brand = osp::win7::toUtf8Path(brandDir.filename());
        std::filesystem::path iniPath = brandDir / "nt6.ini";
        if (!std::filesystem::is_regular_file(iniPath, ec))
        {
            iniPath = brandDir / "nt5.ini";
            if (!std::filesystem::is_regular_file(iniPath, ec))
            {
                continue;
            }
        }

        const std::string iniUtf8 = osp::win7::toUtf8Path(iniPath);
        result.tried.push_back(brand);

        // 先用目录名与 BIOS 厂商对一次；对不上再看 ini 里的 Manufacturer。
        // 目录名更可靠：SC 的目录名就是品牌名，而 ini 里可能是「ACER（宏碁）」这种带注释的写法。
        const LoadResult loaded = loadIni(iniUtf8, language);
        const std::string iniManufacturer = loaded.ok ? loaded.profile.manufacturer : std::string();

        bool matched = brandMatches(brand, bios.manufacturer);
        if (!matched && !iniManufacturer.empty())
        {
            // ini 里的 Manufacturer 常带中文括注，取 '（' / '(' 之前的部分比
            std::string head = iniManufacturer;
            const std::size_t cut = head.find_first_of("（(");
            if (cut != std::string::npos)
            {
                head = head.substr(0, cut);
            }
            matched = brandMatches(brand, head) || brandMatches(head, bios.manufacturer);
        }
        if (!matched)
        {
            continue;
        }

        if (!loaded.ok)
        {
            // 品牌对上了但 ini 读不出字段：仍然算命中，只是没有可写的档案内容
            result.ok = true;
            result.brand = brand;
            result.iniPath = iniUtf8;
            result.profile = fromBios(bios);
            result.error = loaded.error;
            return result;
        }

        result.ok = true;
        result.brand = brand;
        result.iniPath = iniUtf8;
        result.profile = loaded.profile;
        result.warnings = loaded.warnings;
        return result;
    }

    result.error = "品牌目录里没有与 BIOS 厂商 \"" + bios.manufacturer + "\" 匹配的品牌";
    return result;
}

// ---------------------------------------------------------------- 厂商图片

namespace {

std::string systemRootOf(const std::string& configured)
{
    if (!configured.empty())
    {
        std::string root = configured;
        while (!root.empty() && (root.back() == '\\' || root.back() == '/'))
        {
            root.pop_back();
        }
        return root;
    }
    wchar_t buffer[MAX_PATH] = {};
    const UINT length = ::GetWindowsDirectoryW(buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::string();
    }
    return toUtf8(buffer);
}

// 目录逐级创建（映像根可能是个临时目录，CopyFile 不会替我们建父目录）
bool ensureDirectory(const std::string& utf8Path)
{
    const std::wstring wide = toWide(utf8Path);
    if (wide.empty())
    {
        return false;
    }
    const DWORD attributes = ::GetFileAttributesW(wide.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES)
    {
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    std::wstring partial;
    for (std::size_t i = 0; i < wide.size(); ++i)
    {
        partial.push_back(wide[i]);
        const bool last = i + 1 == wide.size();
        if (wide[i] == L'\\' || wide[i] == L'/' || last)
        {
            // "C:\" 这种根已经存在，CreateDirectory 对它会失败但无害
            if (partial.size() <= 3 && partial.size() >= 2 && partial[1] == L':')
            {
                continue;
            }
            ::CreateDirectoryW(partial.c_str(), nullptr);
        }
    }
    const DWORD after = ::GetFileAttributesW(wide.c_str());
    return after != INVALID_FILE_ATTRIBUTES && (after & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 复制 + 读回核对大小。CopyFileW 返回 TRUE 不等于落盘成功（杀软拦截、磁盘满都可能）。
bool copyAndVerify(const std::string& from, const std::string& to, std::string& error)
{
    const std::wstring wideFrom = toWide(from);
    const std::wstring wideTo = toWide(to);
    if (wideFrom.empty() || wideTo.empty())
    {
        error = "路径无法转换为宽字符";
        return false;
    }
    if (::CopyFileW(wideFrom.c_str(), wideTo.c_str(), FALSE) == FALSE)
    {
        error = "复制失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }
    WIN32_FILE_ATTRIBUTE_DATA source = {};
    WIN32_FILE_ATTRIBUTE_DATA target = {};
    if (::GetFileAttributesExW(wideFrom.c_str(), GetFileExInfoStandard, &source) == FALSE ||
        ::GetFileAttributesExW(wideTo.c_str(), GetFileExInfoStandard, &target) == FALSE)
    {
        error = "复制后读不到文件属性";
        return false;
    }
    const unsigned long long sourceSize =
        (static_cast<unsigned long long>(source.nFileSizeHigh) << 32) | source.nFileSizeLow;
    const unsigned long long targetSize =
        (static_cast<unsigned long long>(target.nFileSizeHigh) << 32) | target.nFileSizeLow;
    if (sourceSize == 0 || sourceSize != targetSize)
    {
        error = "复制后大小不一致（源 " + std::to_string(sourceSize) + "，目标 " +
            std::to_string(targetSize) + "）";
        return false;
    }
    return true;
}

bool writeText(const std::string& utf8Path, const std::string& text, std::string& error)
{
    const std::wstring wide = toWide(utf8Path);
    if (wide.empty())
    {
        error = "路径无法转换为宽字符";
        return false;
    }
    HANDLE handle =
        ::CreateFileW(wide.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        error = "打开失败，GetLastError=" + std::to_string(::GetLastError());
        return false;
    }
    DWORD written = 0;
    const BOOL ok = ::WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    ::CloseHandle(handle);
    if (ok == FALSE || written != text.size())
    {
        error = "写入 " + std::to_string(written) + "/" + std::to_string(text.size()) + " 字节";
        return false;
    }
    return true;
}

// 写 HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\OEMInformation 的一个 REG_SZ。
// 显式走 64 位视图：32 位的 ospt 在 64 位系统上默认会被重定向到 WOW6432Node，
// 而「系统属性」读的是 64 位那份。
bool writeOemInformationString(
    const std::string& keyPath, const wchar_t* name, const std::string& value, std::string& error
)
{
    // 允许用 "HKCU\..." 前缀指到当前用户（自检用：验证这条写路径不该去动
    // 跑命令这台机器的「系统属性」）。默认就是 HKLM 的真键。
    HKEY hive = HKEY_LOCAL_MACHINE;
    std::string path = keyPath;
    if (path.rfind("HKCU\\", 0) == 0 || path.rfind("HKCU/", 0) == 0)
    {
        hive = HKEY_CURRENT_USER;
        path = path.substr(5);
    }
    else if (path.rfind("HKLM\\", 0) == 0 || path.rfind("HKLM/", 0) == 0)
    {
        path = path.substr(5);
    }
    const std::wstring wideKey = toWide(path);
    const wchar_t* kKey = wideKey.c_str();
    HKEY key = nullptr;
    LONG status = ::RegCreateKeyExW(
        hive,
        kKey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_WOW64_64KEY,
        nullptr,
        &key,
        nullptr
    );
    if (status != ERROR_SUCCESS)
    {
        // 32 位系统上 KEY_WOW64_64KEY 无效但会成功；失败时退回默认视图再试一次。
        status = ::RegCreateKeyExW(
            hive, kKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr
        );
    }
    if (status != ERROR_SUCCESS)
    {
        error = "打开 OEMInformation 失败，错误码 " + std::to_string(status);
        if (status == ERROR_ACCESS_DENIED)
        {
            error += "（拒绝访问：写 HKLM 需要管理员权限）";
        }
        return false;
    }
    const std::wstring wideValue = toWide(value);
    const DWORD bytes = static_cast<DWORD>((wideValue.size() + 1) * sizeof(wchar_t));
    status = ::RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(wideValue.c_str()), bytes);
    ::RegCloseKey(key);
    if (status != ERROR_SUCCESS)
    {
        error = "写 " + std::string(toUtf8(name)) + " 失败，错误码 " + std::to_string(status);
        return false;
    }
    return true;
}

std::string joinPath(const std::string& root, const char* relative)
{
    // 统一成反斜杠：调用方给的映像根可能是正斜杠（命令行 / 配置里都常见），
    // 混着两种分隔符写进日志与注册表看着就像 bug。
    std::string out = root;
    for (char& ch : out)
    {
        if (ch == '/')
        {
            ch = '\\';
        }
    }
    if (!out.empty() && out.back() != '\\')
    {
        out.push_back('\\');
    }
    out += relative;
    return out;
}

} // namespace

LogoPlan planLogo(const std::string& systemRoot, const win7::OsVersion& os)
{
    LogoPlan plan;
    const std::string root = systemRootOf(systemRoot);
    if (root.empty())
    {
        plan.reason = "无法确定 %SystemRoot%，厂商图片无处可铺";
        return plan;
    }
    // Win10（10.0）起「系统属性」换成「设置 → 关于」，那块图不再显示。
    if (os.major >= 10)
    {
        plan.reason = "Win10 起系统属性不再显示厂商图片（设置→关于 里没有这块图），SC 写了也不显示";
        return plan;
    }
    plan.applicable = true;
    if (os.major == 5)
    {
        // XP / 2003：oeminfo.ini + system32\Oemlogo.bmp
        plan.nt5 = true;
        plan.imagePath = joinPath(root, "system32\\Oemlogo.bmp");
        plan.oemInfoPath = joinPath(root, "system32\\oeminfo.ini");
        return plan;
    }
    // Vista / 7 / 8 / 8.1：%windir%\Web\Oemlogo.bmp + OEMInformation\Logo
    plan.imagePath = joinPath(root, "Web\\Oemlogo.bmp");
    plan.registryValue = plan.imagePath;
    return plan;
}

bool readBmpInfo(const std::string& utf8Path, int& width, int& height, int& bitCount, std::string& error)
{
    const std::wstring wide = toWide(utf8Path);
    HANDLE handle = wide.empty()
        ? INVALID_HANDLE_VALUE
        : ::CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        error = "打不开：" + utf8Path;
        return false;
    }
    unsigned char header[54] = {};
    DWORD read = 0;
    const BOOL ok = ::ReadFile(handle, header, sizeof(header), &read, nullptr);
    ::CloseHandle(handle);
    if (ok == FALSE || read < 26)
    {
        error = "文件太短，不像 BMP";
        return false;
    }
    if (header[0] != 'B' || header[1] != 'M')
    {
        error = "不是 BMP（缺少 BM 标识）。系统属性只认 .bmp";
        return false;
    }
    // BITMAPINFOHEADER 紧跟在 14 字节的文件头后面
    const int infoSize = header[14] | (header[15] << 8) | (header[16] << 16) | (header[17] << 24);
    if (infoSize < 40)
    {
        error = "不支持的 BMP 头（信息头 " + std::to_string(infoSize) + " 字节）";
        return false;
    }
    width = header[18] | (header[19] << 8) | (header[20] << 16) | (header[21] << 24);
    height = header[22] | (header[23] << 8) | (header[24] << 16) | (header[25] << 24);
    if (height < 0)
    {
        height = -height; // 自上而下 / 自下而上只差符号
    }
    bitCount = header[28] | (header[29] << 8);
    if (width <= 0 || height <= 0)
    {
        error = "BMP 尺寸非法：" + std::to_string(width) + "x" + std::to_string(height);
        return false;
    }
    return true;
}

std::string buildOemInfoIni(
    const std::string& manufacturer,
    const std::string& model,
    const std::vector<std::string>& supportLines,
    const std::string& linkInfo,
    const std::string& linkTip
)
{
    std::string ini;
    ini += "; OpenSysprepTool 生成的 oeminfo.ini（NT5 分支）\r\n";
    ini += "; XP/2003 的「系统属性 → 常规」读这个文件显示厂商与型号。\r\n";
    ini += "\r\n";
    ini += "[General]\r\n";
    if (!manufacturer.empty())
    {
        ini += "Manufacturer=" + manufacturer + "\r\n";
    }
    if (!model.empty())
    {
        ini += "Model=" + model + "\r\n";
    }
    // [Link]：开始菜单项的名称与说明。SC 也把它们记在这里（读回来填界面用），
    // 真正让菜单出现的是 CLSID 那几个注册表值 —— 两处都有才是 SC 的完整行为。
    if (!linkInfo.empty() || !linkTip.empty())
    {
        ini += "\r\n[Link]\r\n";
        if (!linkInfo.empty())
        {
            ini += "Info=" + linkInfo + "\r\n";
        }
        if (!linkTip.empty())
        {
            ini += "InfoTip=" + linkTip + "\r\n";
        }
    }
    if (!supportLines.empty())
    {
        ini += "\r\n[Support Information]\r\n";
        for (std::size_t i = 0; i < supportLines.size(); ++i)
        {
            ini += "Line" + std::to_string(i + 1) + "=" + supportLines[i] + "\r\n";
        }
    }
    return ini;
}

LogoDeployResult deployLogo(const LogoDeployOptions& options)
{
    LogoDeployResult result;
    if (options.sourcePath.empty())
    {
        result.skipped = true;
        result.reason = "没有配置厂商图片";
        return result;
    }

    const LogoPlan plan = planLogo(options.systemRoot, options.os);
    result.reason = plan.reason;
    if (!plan.applicable)
    {
        // 目标系统不显示这块图：不铺、不写，但要说清楚为什么（不许静默跳过）
        result.skipped = true;
        result.log.push_back("跳过厂商图片：" + plan.reason);
        return result;
    }

    std::string error;
    if (!readBmpInfo(options.sourcePath, result.width, result.height, result.bitCount, error))
    {
        result.ok = false;
        result.reason = error;
        result.log.push_back("厂商图片不可用：" + error);
        return result;
    }
    result.log.push_back(
        "厂商图片：" + options.sourcePath + "（" + std::to_string(result.width) + "x" +
        std::to_string(result.height) + "，" + std::to_string(result.bitCount) + " 位）"
    );
    // 尺寸不对不算失败：Windows 会按固定区域缩放/裁剪，SC 也只管复制。
    // 但要说一句 —— 用户多半是想让图「正好」贴上去。
    if (result.width > 512 || result.height > 512)
    {
        result.warnings.push_back(
            "厂商图片偏大（" + std::to_string(result.width) + "x" + std::to_string(result.height) +
            "），系统属性里会被缩到固定区域，建议先用小图"
        );
    }

    // 父目录：%windir%\Web 在精简过的映像里可能不存在（SC 也是先 CreateDir 再复制）
    const std::size_t slash = plan.imagePath.find_last_of("\\/");
    const std::string directory =
        slash == std::string::npos ? std::string() : plan.imagePath.substr(0, slash);
    if (directory.empty() || !ensureDirectory(directory))
    {
        result.ok = false;
        result.reason = "建不了目标目录：" + directory;
        result.log.push_back("失败 " + result.reason);
        return result;
    }

    if (!copyAndVerify(options.sourcePath, plan.imagePath, error))
    {
        result.ok = false;
        result.reason = error;
        result.log.push_back("失败 " + error);
        return result;
    }
    result.deployedPath = plan.imagePath;
    result.log.push_back("写入 " + plan.imagePath + "（读回大小一致）");

    if (plan.nt5)
    {
        const std::string ini = buildOemInfoIni(
            options.manufacturer, options.model, options.supportLines, options.linkInfo, options.linkTip
        );
        if (!writeText(plan.oemInfoPath, ini, error))
        {
            result.ok = false;
            result.reason = error;
            result.log.push_back("失败 写 oeminfo.ini：" + error);
            return result;
        }
        result.log.push_back("写入 " + plan.oemInfoPath + "（" + std::to_string(ini.size()) + " 字节）");
        return result;
    }

    result.registryValue = plan.registryValue;
    if (!options.applyRegistry)
    {
        result.log.push_back("（未写注册表：调用方要求只铺文件）");
        return result;
    }
    const std::string keyPath = options.registryKey.empty()
        ? std::string("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\OEMInformation")
        : options.registryKey;
    if (!writeOemInformationString(keyPath, L"Logo", plan.registryValue, error))
    {
        // 文件铺好了但注册表没写上 = 图不会显示。这是真失败，不能当警告。
        result.ok = false;
        result.reason = error;
        result.log.push_back("失败 写 OEMInformation\\Logo：" + error);
        return result;
    }
    result.log.push_back("注册表 OEMInformation\\Logo = " + plan.registryValue);
    return result;
}

// ---------------------------------------------------------------- 预设品牌标识

std::vector<BrandProfile>
listBrandProfiles(const std::string& utf8Dir, std::string& error, const std::string& language)
{
    std::vector<BrandProfile> out;
    error.clear();
    if (utf8Dir.empty())
    {
        error = "没有指定 OEM 档案目录";
        return out;
    }
    std::error_code ec;
    const std::filesystem::path root = osp::win7::pathFromUtf8(utf8Dir);
    if (!std::filesystem::is_directory(root, ec))
    {
        error = "OEM 档案目录不存在：";
        error += utf8Dir;
        return out;
    }

    // 目录枚举顺序不稳定，排一遍保证同样的目录出同样的下拉顺序
    std::vector<std::filesystem::path> brands;
    for (const auto& item : std::filesystem::directory_iterator(root, ec))
    {
        if (item.is_directory(ec))
        {
            brands.push_back(item.path());
        }
    }
    std::sort(brands.begin(), brands.end());

    for (const std::filesystem::path& brandDir : brands)
    {
        std::filesystem::path iniPath = brandDir / "nt6.ini";
        if (!std::filesystem::is_regular_file(iniPath, ec))
        {
            iniPath = brandDir / "nt5.ini";
            if (!std::filesystem::is_regular_file(iniPath, ec))
            {
                continue; // 没有 ini 的子目录不是品牌
            }
        }
        BrandProfile item;
        item.brand = osp::win7::toUtf8Path(brandDir.filename());
        item.iniPath = osp::win7::toUtf8Path(iniPath);
        // Manufacturer 只用于下拉里显示得更像 SC（「ACER（宏碁）」那种写法），
        // 读不出来不影响列出这一项 —— 目录名本身就是品牌键。
        const LoadResult loaded = loadIni(item.iniPath, language);
        if (loaded.ok)
        {
            item.manufacturer = loaded.profile.manufacturer;
        }
        out.push_back(std::move(item));
    }
    if (out.empty())
    {
        error = "目录里没有可用的品牌档案（每个品牌要有一个 nt6.ini 或 nt5.ini）：";
        error += utf8Dir;
    }
    return out;
}

void applyProfileToOem(const Profile& profile, config::OemSettings& oem)
{
    // 只动「档案里有的那几张表」：厂商、型号、支持信息。
    // 厂商图片 / IE 标题 / IE 底部 / 开始菜单五项 / 壁纸 / 部署图 都不在档案里，
    // 换一次预设品牌就把它们清掉是错的。
    if (!profile.manufacturer.empty())
    {
        oem.manufacturer = profile.manufacturer;
    }
    if (!profile.model.empty())
    {
        oem.model = profile.model;
    }
    if (!profile.supportHours.empty())
    {
        oem.supportHours = profile.supportHours;
    }
    if (!profile.supportPhone.empty())
    {
        oem.supportPhone = profile.supportPhone;
    }
    if (!profile.supportProvider.empty())
    {
        oem.supportProvider = profile.supportProvider;
    }
    if (!profile.supportUrl.empty())
    {
        oem.supportUrl = profile.supportUrl;
    }
    oem.source = profile.source;
}

// ---------------------------------------------------------------- 预览正文

std::string buildPreviewText(
    const config::OemSettings& oem, const std::string& registeredName, const std::string& registeredOrg
)
{
    std::string text;
    const auto line = [&text](const char* label, const std::string& value) {
        if (value.empty())
        {
            return;
        }
        text += label;
        text += value;
        text += "\n";
    };

    const bool anyMenu = !oem.menuName.empty() || !oem.menuTip.empty() || !oem.menuRightClick.empty() ||
        !oem.menuAction.empty() || !oem.menuIcon.empty();
    if (oem.manufacturer.empty() && oem.model.empty() && oem.supportPhone.empty() && oem.supportUrl.empty() &&
        oem.supportHours.empty() && oem.logo.empty() && oem.ieTitle.empty() && oem.ieBottom.empty() &&
        !anyMenu && registeredName.empty() && registeredOrg.empty())
    {
        return "OEM 信息全为空：不会生成 OEM 段（unattend.xml 里不带 OEM 相关节点），"
               "也不会写系统属性的注册信息。";
    }

    text += "将写入 oeminfo / unattend / 系统属性的内容：\n\n";
    line("厂商名称：", oem.manufacturer);
    line("系统型号：", oem.model);
    line("厂商网址：", oem.supportUrl);
    line("服务时间：", oem.supportHours);
    line("服务电话：", oem.supportPhone);
    line("支持入口名：", oem.supportProvider);

    // 厂商图片：光写路径没用，用户真正要知道的是「它会落到哪、那一代系统认不认」。
    if (!oem.logo.empty())
    {
        line("厂商图片：", oem.logo);
        const LogoPlan plan = planLogo(std::string(), win7::osVersion());
        if (plan.applicable)
        {
            text += "  落到：";
            text += plan.imagePath;
            text += plan.nt5 ? "（并写 oeminfo.ini）" : "（并写 OEMInformation\\Logo）";
            text += "\n";
        }
        else
        {
            text += "  注意：";
            text += plan.reason;
            text += "\n";
        }
        int width = 0;
        int height = 0;
        int bits = 0;
        std::string bmpError;
        if (readBmpInfo(oem.logo, width, height, bits, bmpError))
        {
            text += "  尺寸：";
            text +=
                std::to_string(width) + "x" + std::to_string(height) + "，" + std::to_string(bits) + " 位\n";
            if (width > 512 || height > 512)
            {
                text += "  注意：图偏大，系统属性里会被缩到固定区域\n";
            }
        }
        else
        {
            text += "  注意：";
            text += bmpError;
            text += "\n";
        }
    }

    line("IE 标题栏：", oem.ieTitle);
    if (!oem.ieTitle.empty())
    {
        text += "  落到：默认用户配置单元的 Software\\Microsoft\\Internet Explorer\\Main 的 Window Title\n";
    }
    line("IE 底部：", oem.ieBottom);
    if (!oem.ieBottom.empty())
    {
        text += "  落到：Internet Settings\\Zones\\3 的 DisplayName（IE 状态栏右下角那个区域名）\n";
    }

    // 开始菜单信息：五项各自落到哪，逐条写出来 —— 这一组最容易「填了但没生效」
    if (anyMenu)
    {
        text += "\n开始菜单信息（XP 的开始菜单右侧 OEM 链接）：\n";
        line("  名称：", oem.menuName);
        if (!oem.menuName.empty())
        {
            text += "    → CLSID {2559a1f6-…} 的默认值\n";
        }
        line("  链接说明：", oem.menuTip);
        if (!oem.menuTip.empty())
        {
            text += "    → 同一个键的 InfoTip（悬停提示）\n";
        }
        line("  右键说明：", oem.menuRightClick);
        if (!oem.menuRightClick.empty())
        {
            text += "    → Instance\\InitPropertyBag 的 Param1\n";
        }
        line("  链接动作：", oem.menuAction);
        if (!oem.menuAction.empty())
        {
            text += "    → Instance\\InitPropertyBag 的 Command\n";
        }
        line("  菜单图标：", oem.menuIcon);
        if (!oem.menuIcon.empty())
        {
            text += "    → %SystemRoot%\\system32\\OemLink.ico（并写 DefaultIcon）\n";
        }
        if (oem.menuName.empty() || oem.menuAction.empty())
        {
            text += "  注意：菜单名称与链接动作缺一个，目标机上这一项不会出现\n";
        }
    }

    if (!registeredName.empty() || !registeredOrg.empty())
    {
        text += "\n系统属性「注册到」：\n";
        line("  注册姓名：", registeredName);
        line("  注册单位：", registeredOrg);
        text += "    → HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion 的 "
                "RegisteredOwner / RegisteredOrganization\n";
    }
    if (!oem.source.empty())
    {
        text += "\n";
        line("来源：", oem.source);
    }
    return text;
}

} // namespace osp::oem
