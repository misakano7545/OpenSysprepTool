#include "core/scimport.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/ini.hpp"
#include "core/win7.hpp"

#include "miniz.h"

namespace osp::scimport {
namespace {

std::string lowerAscii(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (char ch : text)
    {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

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

bool endsWithIgnoreCase(const std::string& text, const std::string& suffix)
{
    if (text.size() < suffix.size())
    {
        return false;
    }
    return lowerAscii(text.substr(text.size() - suffix.size())) == lowerAscii(suffix);
}

int toInt(const std::string& text, int fallback)
{
    const std::string value = trim(text);
    if (value.empty())
    {
        return fallback;
    }
    try
    {
        std::size_t used = 0;
        const int parsed = std::stoi(value, &used, 10);
        return used == value.size() ? parsed : fallback;
    }
    catch (...)
    {
        return fallback;
    }
}

double toDouble(const std::string& text, double fallback)
{
    const std::string value = trim(text);
    if (value.empty())
    {
        return fallback;
    }
    try
    {
        std::size_t used = 0;
        const double parsed = std::stod(value, &used);
        return used == value.size() ? parsed : fallback;
    }
    catch (...)
    {
        return fallback;
    }
}

bool toBool(const std::string& text)
{
    const std::string value = lowerAscii(trim(text));
    return value == "1" || value == "true" || value == "yes";
}

// ---------------------------------------------------------------- .sc 归档

std::uint16_t readLe16(const std::string& bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>(
        static_cast<unsigned char>(bytes[offset]) |
        (static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[offset + 1])) << 8)
    );
}

std::uint32_t readLe32(const std::string& bytes, std::size_t offset)
{
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset])) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 1])) << 8) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 2])) << 16) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 3])) << 24);
}

struct ZipCrypto
{
    std::uint32_t k0 = 0x12345678u;
    std::uint32_t k1 = 0x23456789u;
    std::uint32_t k2 = 0x34567890u;
    std::uint32_t table[256] = {};

    ZipCrypto()
    {
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit)
            {
                c = (c & 1u) != 0 ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
            }
            table[i] = c;
        }
    }

    void update(std::uint8_t plain)
    {
        k0 = (k0 >> 8) ^ table[(k0 ^ plain) & 0xFFu];
        k1 = (k1 + (k0 & 0xFFu)) * 134775813u + 1u;
        k2 = (k2 >> 8) ^ table[(k2 ^ ((k1 >> 24) & 0xFFu)) & 0xFFu];
    }

    std::uint8_t streamByte() const
    {
        const std::uint32_t temp = (k2 | 2u) & 0xFFFFu;
        return static_cast<std::uint8_t>(((temp * (temp ^ 1u)) >> 8) & 0xFFu);
    }

    void setPassword(const std::string& password)
    {
        for (char ch : password)
        {
            update(static_cast<std::uint8_t>(ch));
        }
    }

    std::string decrypt(const std::string& cipher)
    {
        std::string plain(cipher.size(), '\0');
        for (std::size_t i = 0; i < cipher.size(); ++i)
        {
            const std::uint8_t c = static_cast<std::uint8_t>(cipher[i]);
            const std::uint8_t p = static_cast<std::uint8_t>(c ^ streamByte());
            update(p);
            plain[i] = static_cast<char>(p);
        }
        return plain;
    }
};

struct ZipEntry
{
    std::string name;
    std::string error;
    std::uint16_t flags = 0;
    std::uint16_t method = 0;
    std::uint16_t modTime = 0;
    std::uint32_t crc = 0;
    std::uint32_t compressedSize = 0;
    std::uint32_t uncompressedSize = 0;
    std::uint32_t localOffset = 0;
};

bool readFileBytes(const std::string& utf8Path, std::string& out, std::string& error)
{
    std::ifstream in(osp::win7::pathFromUtf8(utf8Path), std::ios::binary);
    if (!in)
    {
        error = "打不开文件：" + utf8Path;
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    in.close();
    return true;
}

bool parseCentralDirectory(const std::string& bytes, std::vector<ZipEntry>& entries, std::string& error)
{
    if (bytes.size() < 22)
    {
        error = "文件太小，不是 ZIP 归档";
        return false;
    }
    const std::size_t minOffset = bytes.size() > 22 + 65535 ? bytes.size() - 22 - 65535 : 0;
    std::size_t eocd = std::string::npos;
    for (std::size_t pos = bytes.size() - 22 + 1; pos > minOffset; --pos)
    {
        const std::size_t at = pos - 1;
        if (readLe32(bytes, at) == 0x06054b50u)
        {
            eocd = at;
            break;
        }
    }
    if (eocd == std::string::npos)
    {
        error = "找不到 ZIP 的中央目录结尾记录（EOCD）";
        return false;
    }
    const std::uint16_t disk = readLe16(bytes, eocd + 4);
    const std::uint16_t cdDisk = readLe16(bytes, eocd + 6);
    const std::uint16_t count = readLe16(bytes, eocd + 10);
    const std::uint32_t cdSize = readLe32(bytes, eocd + 12);
    const std::uint32_t cdOffset = readLe32(bytes, eocd + 16);
    if (disk != 0 || cdDisk != 0)
    {
        error = "不支持分卷 ZIP 归档";
        return false;
    }
    if (static_cast<std::uint64_t>(cdOffset) + cdSize > bytes.size())
    {
        error = "中央目录越界";
        return false;
    }

    std::size_t cursor = cdOffset;
    for (std::uint16_t i = 0; i < count; ++i)
    {
        if (cursor + 46 > bytes.size() || readLe32(bytes, cursor) != 0x02014b50u)
        {
            error = "中央目录项损坏";
            return false;
        }
        ZipEntry entry;
        entry.flags = readLe16(bytes, cursor + 8);
        entry.method = readLe16(bytes, cursor + 10);
        entry.modTime = readLe16(bytes, cursor + 12);
        entry.crc = readLe32(bytes, cursor + 16);
        entry.compressedSize = readLe32(bytes, cursor + 20);
        entry.uncompressedSize = readLe32(bytes, cursor + 24);
        const std::uint16_t nameLen = readLe16(bytes, cursor + 28);
        const std::uint16_t extraLen = readLe16(bytes, cursor + 30);
        const std::uint16_t commentLen = readLe16(bytes, cursor + 32);
        entry.localOffset = readLe32(bytes, cursor + 42);
        if (cursor + 46 + nameLen > bytes.size())
        {
            error = "中央目录文件名越界";
            return false;
        }
        entry.name = bytes.substr(cursor + 46, nameLen);
        entries.push_back(std::move(entry));
        cursor += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool extractEntry(
    const std::string& bytes,
    const ZipEntry& entry,
    const std::string& password,
    std::string& out,
    std::string& error
)
{
    if (entry.compressedSize == 0xFFFFFFFFu || entry.uncompressedSize == 0xFFFFFFFFu ||
        entry.localOffset == 0xFFFFFFFFu)
    {
        error = "不支持 ZIP64 成员";
        return false;
    }
    if (entry.compressedSize > 256u * 1024u * 1024u || entry.uncompressedSize > 256u * 1024u * 1024u)
    {
        error = "归档成员过大（超过 256 MB 上限）";
        return false;
    }
    const std::size_t local = entry.localOffset;
    if (local + 30 > bytes.size() || readLe32(bytes, local) != 0x04034b50u)
    {
        error = "本地文件头损坏";
        return false;
    }
    const std::uint16_t nameLen = readLe16(bytes, local + 26);
    const std::uint16_t extraLen = readLe16(bytes, local + 28);
    const std::size_t dataStart = local + 30 + nameLen + extraLen;
    if (dataStart + entry.compressedSize > bytes.size())
    {
        error = "成员数据越界";
        return false;
    }
    std::string payload = bytes.substr(dataStart, entry.compressedSize);

    if ((entry.flags & 1u) != 0)
    {
        if (payload.size() < 12)
        {
            error = "加密成员太短";
            return false;
        }
        ZipCrypto crypto;
        crypto.setPassword(password);
        const std::string plain = crypto.decrypt(payload);
        // ZipCrypto 校验字节：有数据描述符时是 modTime 高字节，否则是 crc 高字节
        const std::uint8_t check = (entry.flags & 8u) != 0
            ? static_cast<std::uint8_t>((entry.modTime >> 8) & 0xFFu)
            : static_cast<std::uint8_t>((entry.crc >> 24) & 0xFFu);
        if (static_cast<std::uint8_t>(plain[11]) != check)
        {
            error = "口令错误或归档已损坏（成员 " + entry.name + "）";
            return false;
        }
        payload = plain.substr(12);
    }

    if (entry.method == 0)
    {
        if (payload.size() != entry.uncompressedSize)
        {
            error = "存储成员长度不符";
            return false;
        }
        out = payload;
    }
    else if (entry.method == 8)
    {
        if (entry.uncompressedSize == 0)
        {
            out.clear();
        }
        else
        {
            out.assign(entry.uncompressedSize, '\0');
            const size_t got =
                tinfl_decompress_mem_to_mem(out.data(), out.size(), payload.data(), payload.size(), 0);
            if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED)
            {
                error = "DEFLATE 解压失败（成员 " + entry.name + "）";
                return false;
            }
            out.resize(got);
            if (out.size() != entry.uncompressedSize)
            {
                error = "解压长度不符（成员 " + entry.name + "）";
                return false;
            }
        }
    }
    else
    {
        error = "不支持的压缩方式 " + std::to_string(entry.method);
        return false;
    }

    const std::uint32_t actual =
        static_cast<std::uint32_t>(mz_crc32(0, reinterpret_cast<const unsigned char*>(out.data()), out.size())
        );
    if (actual != entry.crc)
    {
        error = "CRC32 校验失败（成员 " + entry.name + "）";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- 颜色 / 任务

// SC 用 Delphi TColor：clWhite 这类名字，或 $00BBGGRR；我们的配置用 #RRGGBB。
std::string delphiColorToHex(const std::string& raw)
{
    const std::string value = trim(raw);
    if (value.empty())
    {
        return {};
    }
    if (value.size() == 7 && value[0] == '#')
    {
        return value;
    }
    const std::string lower = lowerAscii(value);
    static const std::pair<const char*, const char*> kNames[] = {
        {"clwhite", "#FFFFFF"},      {"clblack", "#000000"},   {"clred", "#FF0000"},
        {"clgreen", "#008000"},      {"clblue", "#0000FF"},    {"clyellow", "#FFFF00"},
        {"clfuchsia", "#FF00FF"},    {"clmagenta", "#FF00FF"}, {"claqua", "#00FFFF"},
        {"clcyan", "#00FFFF"},       {"clgray", "#808080"},    {"clsilver", "#C0C0C0"},
        {"cllime", "#00FF00"},       {"clmaroon", "#800000"},  {"clnavy", "#000080"},
        {"clolive", "#808000"},      {"clpurple", "#800080"},  {"clteal", "#008080"},
        {"clwindowtext", "#000000"}, {"clbtnface", "#F0F0F0"}, {"clinfobk", "#FFFFE1"},
    };
    for (const auto& row : kNames)
    {
        if (lower == row.first)
        {
            return row.second;
        }
    }
    std::string hex = value;
    if (hex[0] == '$')
    {
        hex = hex.substr(1);
    }
    if (hex.rfind("0x", 0) == 0 || hex.rfind("0X", 0) == 0)
    {
        hex = hex.substr(2);
    }
    if (hex.empty())
    {
        return {};
    }
    for (char ch : hex)
    {
        if (std::isxdigit(static_cast<unsigned char>(ch)) == 0)
        {
            return {};
        }
    }
    unsigned long color = 0;
    try
    {
        color = std::stoul(hex, nullptr, 16);
    }
    catch (...)
    {
        return {};
    }
    const unsigned int red = static_cast<unsigned int>(color & 0xFFu);
    const unsigned int green = static_cast<unsigned int>((color >> 8) & 0xFFu);
    const unsigned int blue = static_cast<unsigned int>((color >> 16) & 0xFFu);
    char buffer[8] = {};
    std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X", red, green, blue);
    return buffer;
}

std::vector<std::string> split(const std::string& text, char delimiter)
{
    std::vector<std::string> parts;
    std::size_t begin = 0;
    while (true)
    {
        const std::size_t at = text.find(delimiter, begin);
        if (at == std::string::npos)
        {
            parts.push_back(text.substr(begin));
            break;
        }
        parts.push_back(text.substr(begin, at - begin));
        begin = at + 1;
    }
    return parts;
}

std::string join(const std::vector<std::string>& parts, std::size_t begin, std::size_t end, char delimiter)
{
    std::string out;
    for (std::size_t i = begin; i < end; ++i)
    {
        if (!out.empty())
        {
            out.push_back(delimiter);
        }
        out += parts[i];
    }
    return out;
}

void splitCommandLine(const std::string& raw, std::string& executable, std::string& arguments)
{
    const std::string command = trim(raw);
    executable.clear();
    arguments.clear();
    if (command.empty())
    {
        return;
    }
    if (command.front() == '"')
    {
        const std::size_t close = command.find('"', 1);
        if (close != std::string::npos)
        {
            executable = command.substr(1, close - 1);
            arguments = trim(command.substr(close + 1));
            return;
        }
    }
    const std::size_t space = command.find_first_of(" \t");
    if (space == std::string::npos)
    {
        executable = command;
        return;
    }
    executable = command.substr(0, space);
    arguments = trim(command.substr(space + 1));
}

std::string stripLeadingSeparators(const std::string& text)
{
    std::size_t pos = 0;
    while (pos < text.size() && (text[pos] == '\\' || text[pos] == '/'))
    {
        ++pos;
    }
    return text.substr(pos);
}

bool startsWithIgnoreCase(const std::string& text, const std::string& prefix)
{
    if (text.size() < prefix.size())
    {
        return false;
    }
    return lowerAscii(text.substr(0, prefix.size())) == lowerAscii(prefix);
}

// ---------------------------------------------------------------- 映射器

class Mapper
{
public:
    Mapper(const ini::Document& doc, ImportResult& result) : doc_(doc), result_(result)
    {}

    std::string
    get(const std::string& section, const std::string& key, const std::string& fallback = {}) const
    {
        return trim(doc_.get(section, key, fallback));
    }

    bool has(const std::string& section, const std::string& key) const
    {
        return doc_.has(section, key);
    }

    void warn(const std::string& text)
    {
        result_.warnings.push_back(text);
    }

    void mapSystem()
    {
        config::Config& cfg = result_.config;

        if (has("System", "FullName"))
        {
            cfg.systemInfo.registeredName = get("System", "FullName");
        }
        if (has("System", "OrgName"))
        {
            cfg.systemInfo.registeredOrg = get("System", "OrgName");
        }
        if (has("System", "ProductKey"))
        {
            cfg.systemInfo.serialNumber = get("System", "ProductKey");
        }
        if (has("System", "PcnameType") || has("System", "Pcname"))
        {
            const int type = toInt(get("System", "PcnameType", "0"), 0);
            // SC：0=系统默认随机 / 1=前缀随机 / 2=完全固定
            cfg.systemInfo.computerNameMode = type == 0 ? "random" : (type == 1 ? "prefixRandom" : "fixed");
            cfg.systemInfo.computerName = get("System", "Pcname");
        }
        if (has("System", "Timeout"))
        {
            cfg.systemInfo.bootMenuTimeoutSec =
                toInt(get("System", "Timeout"), cfg.systemInfo.bootMenuTimeoutSec);
        }
        if (has("System", "CloseKeypad"))
        {
            cfg.optimization.closeNumLock = toBool(get("System", "CloseKeypad"));
        }
        if (has("System", "Dormancy"))
        {
            cfg.optimization.enableHibernate = toBool(get("System", "Dormancy"));
        }
        if (has("System", "MoveDocuments"))
        {
            cfg.optimization.moveDocuments = toBool(get("System", "MoveDocuments"));
        }
        if (has("System", "MoveFavorites"))
        {
            cfg.optimization.moveFavorites = toBool(get("System", "MoveFavorites"));
        }
        if (has("System", "Reboot"))
        {
            cfg.firstLogon.rebootAfterRun = toBool(get("System", "Reboot"));
        }
        if (has("System", "Reboot_Silence"))
        {
            cfg.sysprep.restartSilent = toBool(get("System", "Reboot_Silence"));
        }
        if (has("System", "SetNetWork"))
        {
            cfg.optimization.autoNetworkLocation = toBool(get("System", "SetNetWork"));
        }
        if (has("System", "SetNetWorktype"))
        {
            const int type = toInt(get("System", "SetNetWorktype"), -1);
            if (type == 0)
            {
                cfg.optimization.networkLocation = "home";
            }
            else if (type == 1)
            {
                cfg.optimization.networkLocation = "work";
            }
            else if (type == 2)
            {
                cfg.optimization.networkLocation = "public";
            }
            else
            {
                warn("SetNetWorktype 取值无法识别：" + get("System", "SetNetWorktype") + "（已保留为空）");
            }
        }
        if (has("System", "CloseRestartbox"))
        {
            cfg.optimization.closeRebootDialog = toBool(get("System", "CloseRestartbox"));
        }
        if (has("System", "ClearSrs"))
        {
            cfg.optimization.clearSrsDrivers = toBool(get("System", "ClearSrs"));
        }
        if (has("System", "Resolution"))
        {
            cfg.optimization.setResolution = toBool(get("System", "Resolution"));
        }
        if (has("System", "ResolutionX"))
        {
            const int x = toInt(get("System", "ResolutionX"), 0);
            if (x > 0)
            {
                cfg.firstLogon.resolutionX = x;
            }
        }
        if (has("System", "ResolutionY"))
        {
            const int y = toInt(get("System", "ResolutionY"), 0);
            if (y > 0)
            {
                cfg.firstLogon.resolutionY = y;
            }
        }
        if (has("System", "Refresh"))
        {
            const int hz = toInt(get("System", "Refresh"), 0);
            if (hz > 0)
            {
                cfg.firstLogon.refreshRate = hz;
            }
        }
        if (has("System", "ResolutionSos"))
        {
            warn("ResolutionSos（黑屏急救）：本工具部署页的 Ctrl+F11 急救始终开启，配置项无独立开关，已忽略");
        }
        if (has("System", "Saveiehomepage"))
        {
            cfg.optimization.saveIeHomePage = toBool(get("System", "Saveiehomepage"));
        }
        if (has("System", "SaveieFavorites"))
        {
            cfg.firstLogon.syncIeFavorites = toBool(get("System", "SaveieFavorites"));
        }
        const bool lockTaskbar = toBool(get("System", "Locktaskbar"));
        const bool unlockTaskbar = toBool(get("System", "UnLocktaskbar"));
        if (lockTaskbar || unlockTaskbar)
        {
            cfg.optimization.pinTaskbarItems = true;
            for (const ini::Entry& entry : doc_.inSection("Locktaskbarlist"))
            {
                const std::string path = trim(entry.value.empty() ? entry.key : entry.value);
                if (path.empty())
                {
                    continue;
                }
                if (lockTaskbar)
                {
                    cfg.optimization.lockTaskbarFiles.push_back(path);
                }
                if (unlockTaskbar)
                {
                    cfg.optimization.unlockTaskbarFiles.push_back(path);
                }
            }
        }
        if (toBool(get("System", "Driveinstall")) || toBool(get("System", "Mboxinstall")))
        {
            warn("Driveinstall / Mboxinstall（驱动总裁 / 软件魔盒在线安装器）属宪章 §7 红线，未导入");
        }
        mapPageFile();
        mapNetworking();
    }

    void mapPageFile()
    {
        config::Config& cfg = result_.config;
        if (!toBool(get("System", "MovePageFile")))
        {
            return;
        }
        cfg.optimization.pageFileDrive = get("System", "MovePageFile_Drive");
        if (cfg.optimization.pageFileDrive.empty() && has("System", "MovePageFile_Drive"))
        {
            cfg.optimization.autoPagefileDrive = true;
        }
        const std::string type = get("System", "MovePageFile_Type");
        if (type == "1")
        {
            cfg.optimization.pageFileSizeMode = "multiplier";
            cfg.optimization.pageFileMinMultiplier = toDouble(get("System", "MovePageFile_VLow"), 0.0);
            cfg.optimization.pageFileMaxMultiplier = toDouble(get("System", "MovePageFile_VMax"), 0.0);
        }
        else if (type == "2")
        {
            cfg.optimization.pageFileSizeMode = "fixed";
            cfg.optimization.pageFileMinFixedMb = toInt(get("System", "MovePageFile_CLow"), 0);
            cfg.optimization.pageFileMaxFixedMb = toInt(get("System", "MovePageFile_CMax"), 0);
        }
        else if (!type.empty() && type != "0")
        {
            warn("MovePageFile_Type 取值无法识别：" + type + "（按系统管理处理）");
        }
    }

    void mapNetworking()
    {
        config::Config& cfg = result_.config;
        if (!toBool(get("System", "SetIP")))
        {
            return;
        }
        cfg.optimization.autoSetIp = true;
        const std::string type = lowerAscii(get("System", "SetIP_Type"));
        const bool random = type == "1" || type == "random" || type == "randomip" || type == "随机";
        cfg.optimization.ipMode = random ? "random" : "fixed";
        cfg.optimization.ipAddress = get("System", "SetIP_IP");
        cfg.optimization.ipRandomBase = get("System", "SetIP_IPS");
        const std::string start = get("System", "SetIP_Startip");
        const std::string end = get("System", "SetIP_Endip");
        if (start.find('.') != std::string::npos && end.find('.') != std::string::npos)
        {
            // 完整 IPv4 的起止地址：落到「IP 段」模式
            cfg.optimization.ipMode = "range";
            cfg.optimization.ipRangeStart = start;
            cfg.optimization.ipRangeEnd = end;
        }
        else
        {
            cfg.optimization.ipRandomOctetStart = toInt(start, 0);
            cfg.optimization.ipRandomOctetEnd = toInt(end, 0);
        }
        cfg.optimization.subnetMask = get("System", "SetIP_SubntMask");
        cfg.optimization.gateway = get("System", "SetIP_DefaultGateway");
        cfg.optimization.dnsPreferred = get("System", "SetIP_PreferredDNS");
        cfg.optimization.dnsAlternate = get("System", "SetIP_AltenateDNS");
    }

    void mapDeploy()
    {
        config::Config& cfg = result_.config;
        config::DeploySettings& dp = cfg.deploy;

        if (has("Deploy", "BackgroundType"))
        {
            const int type = toInt(get("Deploy", "BackgroundType"), 0);
            dp.background = type == 0 ? "single" : (type == 1 ? "multi" : "systemDefault");
        }
        if (has("Deploy", "BackgroundPath"))
        {
            dp.backgroundImage = get("Deploy", "BackgroundPath");
        }
        if (has("Deploy", "PictureSpeed"))
        {
            dp.imageSwitchSeconds = toInt(get("Deploy", "PictureSpeed"), dp.imageSwitchSeconds);
        }
        if (has("Deploy", "BackgroundTitle"))
        {
            dp.titleText = get("Deploy", "BackgroundTitle");
            dp.titleEnabled = !dp.titleText.empty();
        }
        if (has("Deploy", "DeployResolutionWidth"))
        {
            dp.deployResolutionX = toInt(get("Deploy", "DeployResolutionWidth"), 0);
        }
        if (has("Deploy", "DeployResolutionHeight"))
        {
            dp.deployResolutionY = toInt(get("Deploy", "DeployResolutionHeight"), 0);
        }
        if (has("Deploy", "DeployFontcolour"))
        {
            const std::string color = delphiColorToHex(get("Deploy", "DeployFontcolour"));
            if (!color.empty())
            {
                dp.fontColor = color;
            }
            else
            {
                warn("DeployFontcolour 无法解析：" + get("Deploy", "DeployFontcolour"));
            }
        }
        if (has("Deploy", "SkipOOBE"))
        {
            dp.skipOobe = toBool(get("Deploy", "SkipOOBE"));
        }
        if (has("Deploy", "DisableVmrun"))
        {
            dp.blockVirtualMachine = toBool(get("Deploy", "DisableVmrun"));
        }
        if (has("Deploy", "EnableAdministrator"))
        {
            dp.enableAdministrator = toBool(get("Deploy", "EnableAdministrator"));
        }
        if (has("Deploy", "ActivationAdmin"))
        {
            dp.enableAdministrator = toBool(get("Deploy", "ActivationAdmin"));
        }
        if (has("Deploy", "UserAdd"))
        {
            dp.autoCreateUser = toBool(get("Deploy", "UserAdd"));
        }
        // UserList：key=用户名，value=组（重构的 users.py：UserAccount.parse 按 | 分隔，组名归一化）
        const std::vector<ini::Entry> users = doc_.inSection("UserList");
        if (!users.empty())
        {
            dp.autoCreateUser = true;
            const ini::Entry& first = users.front();
            dp.userName = trim(first.key);
            const std::string group = lowerAscii(trim(first.value));
            dp.userGroup = (group == "administrator" || group == "administrators" || group == "admin" ||
                            group == "管理员")
                ? "Administrators"
                : "Users";
            if (users.size() > 1)
            {
                warn(
                    "UserList 有 " + std::to_string(users.size()) +
                    " 个账户，本工具配置模型只支持单个自动创建用户，已导入第一个：" + dp.userName
                );
            }
        }
        if (has("Deploy", "Tampering") || !doc_.inSection("TamperingList").empty())
        {
            const bool tamper = toBool(get("Deploy", "Tampering"));
            std::vector<config::DeploySettings::TamperEntry> entries;
            for (const ini::Entry& entry : doc_.inSection("TamperingList"))
            {
                const std::string key = trim(entry.key);
                const std::string value = trim(entry.value);
                config::DeploySettings::TamperEntry item;
                auto isMd5 = [](const std::string& text) {
                    if (text.size() != 32)
                    {
                        return false;
                    }
                    for (char ch : text)
                    {
                        if (std::isxdigit(static_cast<unsigned char>(ch)) == 0)
                        {
                            return false;
                        }
                    }
                    return true;
                };
                if (isMd5(value))
                {
                    item.path = key;
                    item.md5 = lowerAscii(value);
                }
                else if (isMd5(key))
                {
                    item.path = value;
                    item.md5 = lowerAscii(key);
                }
                else
                {
                    warn("TamperingList 条目格式未识别，已跳过：" + key + "=" + value);
                    continue;
                }
                item.tip = get("Deploy", "TamperingTip");
                entries.push_back(std::move(item));
            }
            // 清单本身始终导入；开不开校验由 [Deploy] Tampering 与 [VKPBIZBE] FCTJPTNN 决定
            dp.tamperFiles = std::move(entries);
            if (tamper && !dp.tamperFiles.empty())
            {
                dp.verifyIntegrity = true;
            }
            else if (tamper)
            {
                warn("Tampering=1 但 TamperingList 里没有可识别的文件摘要条目，未启用防篡改校验");
            }
        }
        if (has("Deploy", "Adpetip"))
        {
            warn("Adpetip / Adpeshowbox / Adpegotonext 属 SC 的防流氓提示配置，未导入");
        }
    }

    void mapSysprep()
    {
        config::Config& cfg = result_.config;
        config::SysprepSettings& sp = cfg.sysprep;

        if (has("Sysprep", "RunType"))
        {
            const int type = toInt(get("Sysprep", "RunType"), 0);
            if (type == 0)
            {
                sp.mode = "classic";
            }
            else if (type == 1)
            {
                sp.mode = "antiRogue";
            }
            else
            {
                sp.mode = "volume";
            }
        }
        if (has("Sysprep", "CreateSid"))
        {
            sp.generateNewSid = toBool(get("Sysprep", "CreateSid"));
        }
        if (has("Sysprep", "UninstallDrivers"))
        {
            sp.uninstallDrivers = toBool(get("Sysprep", "UninstallDrivers"));
        }
        if (has("Sysprep", "LoadsrsDrivers"))
        {
            sp.loadSrsDrivers = toBool(get("Sysprep", "LoadsrsDrivers"));
        }
        if (has("Sysprep", "DesktoptoAll"))
        {
            sp.transferDesktopFiles = toBool(get("Sysprep", "DesktoptoAll"));
        }
        if (has("Sysprep", "Clearjunkfiles"))
        {
            sp.cleanTemp = toBool(get("Sysprep", "Clearjunkfiles"));
        }
        if (has("Sysprep", "ClearDllcache"))
        {
            sp.cleanDllCache = toBool(get("Sysprep", "ClearDllcache"));
        }
        if (has("Sysprep", "PerServer"))
        {
            sp.perServerLicensing = toBool(get("Sysprep", "PerServer"));
        }
        if (has("Sysprep", "AutoUsers"))
        {
            sp.maxConnections = toInt(get("Sysprep", "AutoUsers"), sp.maxConnections);
        }
        if (has("Sysprep", "Domain") || has("Sysprep", "Domain_name"))
        {
            if (toBool(get("Sysprep", "Domain")) && !get("Sysprep", "Domain_name").empty())
            {
                sp.domain = get("Sysprep", "Domain_name");
                sp.domainUser = get("Sysprep", "Domain_user");
                sp.domainPassword = get("Sysprep", "Domain_pw");
            }
            else if (has("Sysprep", "WorkGroup"))
            {
                sp.workgroup = get("Sysprep", "WorkGroup");
            }
        }
        if (has("Sysprep", "AdminAutoLogon"))
        {
            sp.autoLogon = toBool(get("Sysprep", "AdminAutoLogon"));
        }
        if (has("Sysprep", "AdminPassword"))
        {
            sp.autoLogonPassword = trim(doc_.get("Sysprep", "AdminPassword"));
        }
        if (has("Sysprep", "AutoLogonCount"))
        {
            const int count = toInt(get("Sysprep", "AutoLogonCount"), sp.autoLogonCount);
            if (count > 0)
            {
                sp.autoLogonCount = count;
            }
        }
    }

    void mapModules()
    {
        config::Config& cfg = result_.config;
        config::DeploySettings& dp = cfg.deploy;

        struct ModuleMap
        {
            const char* section;
            const char* id;
        };
        const ModuleMap maps[] = {
            {"ScProcessBar.exe", "grid"},
            {"ScColourPb.exe", "colorBar"},
            {"Scpicm.exe", "image"},
        };

        std::string selected;
        for (const ModuleMap& item : maps)
        {
            if (!doc_.has(item.section, "show"))
            {
                continue;
            }
            if (toBool(get(item.section, "show")))
            {
                if (selected.empty())
                {
                    selected = item.id;
                }
            }
            config::DeploySettings::ModuleStyle style;
            style.fontColor = delphiColorToHex(get(item.section, "FontColor"));
            style.fontHotColor = delphiColorToHex(get(item.section, "FontHotColor"));
            style.barColor = delphiColorToHex(get(item.section, "ProBarBackgroundColor"));
            style.barHotColor = delphiColorToHex(get(item.section, "ProBarPositionColor"));
            style.picType = get(item.section, "PicType");
            for (int i = 1; i <= 4; ++i)
            {
                const std::string index = std::to_string(i);
                style.stageTitles[static_cast<std::size_t>(i - 1)] =
                    get(item.section, std::string("Procedure") + index + "Tilte");
                style.stageTexts[static_cast<std::size_t>(i - 1)] =
                    get(item.section, std::string("Procedure") + index + "Text");
            }
            dp.moduleStyles[item.id] = std::move(style);

            if (item.id == std::string("grid"))
            {
                dp.showInstallTimer = toBool(get(item.section, "InstallTimer"));
            }
            if (has(item.section, "Openhotkey"))
            {
                dp.enableHotkeys = toBool(get(item.section, "Openhotkey"));
            }
            if (has(item.section, "OpenUseTime"))
            {
                dp.showElapsed = toBool(get(item.section, "OpenUseTime"));
            }
            if (has(item.section, "OpenSysTime"))
            {
                dp.showSystemTime = toBool(get(item.section, "OpenSysTime"));
            }
            // Scpicm/ScColourPb 的节里不一定都有三格快捷键；没有就别清掉上一份
            const bool hasHotkeyKeys = has(item.section, "Hotkey1tip") || has(item.section, "Hotkey1key") ||
                has(item.section, "Hotkey1Tool") || has(item.section, "Hotkey2tip") ||
                has(item.section, "Hotkey2key") || has(item.section, "Hotkey2Tool") ||
                has(item.section, "Hotkey3tip") || has(item.section, "Hotkey3key") ||
                has(item.section, "Hotkey3Tool");
            if (hasHotkeyKeys)
            {
                for (int i = 1; i <= 3; ++i)
                {
                    const std::string index = std::to_string(i);
                    auto& slot = dp.hotkeys[static_cast<std::size_t>(i - 1)];
                    slot.tip = get(item.section, "Hotkey" + index + "tip");
                    slot.tool = get(item.section, "Hotkey" + index + "Tool");
                    const std::string key = get(item.section, "Hotkey" + index + "key");
                    if (!key.empty())
                    {
                        const int indexValue = toInt(key, -1);
                        // SC 存的是 0..11（对应 F1..F12）；也兼容直接写 F1 的配置
                        slot.key = (indexValue >= 0 && indexValue < 12)
                            ? ("F" + std::to_string(indexValue + 1))
                            : key;
                    }
                }
            }
        }

        if (doc_.has("ScColourPb.exe", "PBType"))
        {
            const int pbType = toInt(get("ScColourPb.exe", "PBType"), 0);
            dp.progressBarStyle = pbType == 0 ? "straight" : (pbType == 1 ? "fillet" : "diy");
        }
        if (doc_.has("ScColourPb.exe", "PbtypeDiybg"))
        {
            dp.progressBarBgImage = get("ScColourPb.exe", "PbtypeDiybg");
        }
        if (doc_.has("ScColourPb.exe", "PbtypeDiypro"))
        {
            dp.progressBarFillImage = get("ScColourPb.exe", "PbtypeDiypro");
        }
        if (doc_.has("TrueTrans.exe", "show") && toBool(get("TrueTrans.exe", "show")))
        {
            warn("TrueTrans.exe 模块（SC 的会员版 Aero 钩子）已从本工具删除，未导入");
        }
        dp.module = selected.empty() ? "grid" : selected;
    }

    void mapTasks()
    {
        config::Config& cfg = result_.config;
        static const char* const kPhases[] = {"preinstall", "install", "postinstall", "logon", "desktop"};
        static const char* const kTypes[] = {"run", "reg", "deleteFile", "deleteDir"};
        static const char* const kWindows[] = {"normal", "hidden", "minimized", "maximized"};

        for (int stage = 1; stage <= 5; ++stage)
        {
            const std::string section = "Tasklist" + std::to_string(stage);
            for (const ini::Entry& entry : doc_.inSection(section))
            {
                const std::vector<std::string> parts = split(entry.value, '|');
                if (parts.size() < 7)
                {
                    warn(section + "." + entry.key + " 任务行不足 7 列，已跳过");
                    continue;
                }
                config::RunPlanTask task;
                task.phase = kPhases[stage - 1];

                // 列语义见 doc 12 月重构 §28.2：0=运行程序、1=regedit.exe /s、2=删文件、3=删目录
                const int runType = toInt(parts[0], 0);
                if (runType >= 0 && runType < 4)
                {
                    task.type = kTypes[runType];
                }
                else
                {
                    warn(section + "." + entry.key + " 运行类型 " + parts[0] + " 无法识别，按运行程序导入");
                    task.type = "run";
                }

                const std::string waitMode = trim(parts[1]);
                const int waitValue = toInt(parts[2], 0);
                if (waitMode == "1")
                {
                    task.waitMode = "noWait";
                }
                else if (waitMode == "2")
                {
                    if (waitValue > 0)
                    {
                        task.waitMode = "custom";
                        task.waitSeconds = waitValue;
                    }
                    else
                    {
                        task.waitMode = "wait";
                    }
                }
                else
                {
                    task.waitMode = "wait";
                }

                const int style = toInt(parts[3], 0);
                task.windowStyle = (style >= 0 && style < 4) ? kWindows[style] : kWindows[0];

                // 第 5 列（parts[4]）= "1" 时任务后删掉它（SC 的 [..RunAfter] DeleteFile）；
                // 第 6 列（parts[5]）重构确认整段未读。
                std::string command;
                std::string waitFlag = "*";
                std::string tag;
                if (parts.size() >= 9)
                {
                    command = join(parts, 6, parts.size() - 2, '|');
                    waitFlag = trim(parts[parts.size() - 2]);
                    tag = trim(parts.back());
                }
                else
                {
                    command = parts[6];
                    if (parts.size() >= 8)
                    {
                        waitFlag = trim(parts[7]);
                    }
                }
                (void)tag;

                std::string executable;
                std::string arguments;
                splitCommandLine(command, executable, arguments);
                task.arguments = arguments;
                task.cleanup = (trim(parts[4]) == "1") ? "deleteFile" : "keep";
                task.timeoutAction = "continue";
                task.searchScope = "systemPath";
                task.target = executable;

                struct Token
                {
                    const char* prefix;
                    const char* scope;
                };
                const Token tokens[] = {
                    {"%SCU%", "usbDrive"},
                    {"%SCCD%", "cdRom"},
                    {"%SCALL%", "allDrives"},
                };
                for (const Token& token : tokens)
                {
                    if (!startsWithIgnoreCase(executable, token.prefix))
                    {
                        continue;
                    }
                    task.searchScope = token.scope;
                    task.target =
                        stripLeadingSeparators(executable.substr(std::char_traits<char>::length(token.prefix))
                        );
                    break;
                }
                if (waitFlag != "*" && !waitFlag.empty())
                {
                    warn(
                        section + "." + entry.key + " 第 8 列筛选参数 '" + waitFlag +
                        "' 未建模，未导入（按通配 * 处理）"
                    );
                }
                cfg.runPlan.push_back(std::move(task));
            }
        }
    }

    void mapRedLines()
    {
        // [VKPBIZBE]：FCTJPTNN 是防篡改开关（写点 0x7f57dc，1/0）；其余 8 个键来自
        // SC 的联盟授权响应（宪章 §7 第 8 项），导入时丢弃。
        const std::string tamperSwitch = get("VKPBIZBE", "FCTJPTNN");
        if (!tamperSwitch.empty() && toBool(tamperSwitch))
        {
            if (result_.config.deploy.verifyIntegrity)
            {
                // [Deploy] Tampering 已经打开了，这里不用再动
            }
            else if (!result_.config.deploy.tamperFiles.empty())
            {
                result_.config.deploy.verifyIntegrity = true;
            }
            else
            {
                warn("[VKPBIZBE] FCTJPTNN=1（防篡改开关）但 TamperingList 没有条目，未启用防篡改校验");
            }
        }
        for (const ini::Entry& entry : doc_.inSection("VKPBIZBE"))
        {
            if (entry.key == "FCTJPTNN")
            {
                continue;
            }
            warn("[VKPBIZBE]." + entry.key + " 是 SC 的联盟/授权材料（宪章 §7 第 8 项），未导入");
        }
    }

private:
    const ini::Document& doc_;
    ImportResult& result_;
};

} // namespace

ExtractResult extractScArchive(const std::string& utf8Path, const std::string& password)
{
    ExtractResult result;
    std::string bytes;
    if (!readFileBytes(utf8Path, bytes, result.error))
    {
        return result;
    }
    std::vector<ZipEntry> entries;
    if (!parseCentralDirectory(bytes, entries, result.error))
    {
        return result;
    }
    for (const ZipEntry& entry : entries)
    {
        result.members.push_back(entry.name);
    }
    if (entries.empty())
    {
        result.error = "归档里没有任何成员";
        return result;
    }

    const ZipEntry* chosen = nullptr;
    for (const ZipEntry& entry : entries)
    {
        if (endsWithIgnoreCase(entry.name, "scset.ini"))
        {
            chosen = &entry;
            break;
        }
    }
    if (chosen == nullptr)
    {
        for (const ZipEntry& entry : entries)
        {
            if (endsWithIgnoreCase(entry.name, ".ini"))
            {
                chosen = &entry;
                break;
            }
        }
    }
    if (chosen == nullptr)
    {
        result.error = "归档里找不到 Scset.ini";
        return result;
    }

    if (!extractEntry(bytes, *chosen, password, result.bytes, result.error))
    {
        return result;
    }
    result.member = chosen->name;
    result.ok = true;
    return result;
}

ImportResult importScIniText(const std::string& utf8Text, const std::string& sourceName)
{
    ImportResult result;
    result.source = sourceName;
    result.format = "ini";

    if (trim(utf8Text).empty())
    {
        result.error = "配置文件为空";
        return result;
    }
    const ini::Document doc = ini::parse(utf8Text);
    if (!doc.ok)
    {
        result.error = doc.error.empty() ? std::string("INI 解析失败") : doc.error;
        return result;
    }
    for (const std::string& warning : doc.warnings)
    {
        result.warnings.push_back(warning);
    }

    Mapper mapper(doc, result);
    mapper.mapSystem();
    mapper.mapDeploy();
    mapper.mapSysprep();
    mapper.mapModules();
    mapper.mapTasks();
    mapper.mapRedLines();
    result.ok = true;
    return result;
}

ImportResult importScConfigBytes(const std::string& bytes, const std::string& sourceName)
{
    ImportResult result;
    result.source = sourceName;
    result.format = "ini";
    return importScIniText(ini::decodeToUtf8(bytes), sourceName);
}

ImportResult importScConfigFile(const std::string& utf8Path)
{
    std::string bytes;
    std::string error;
    if (!readFileBytes(utf8Path, bytes, error))
    {
        ImportResult result;
        result.error = error;
        return result;
    }
    if (endsWithIgnoreCase(utf8Path, ".sc"))
    {
        ExtractResult extracted = extractScArchive(utf8Path);
        if (!extracted.ok)
        {
            ImportResult result;
            result.error = extracted.error;
            result.source = utf8Path;
            result.format = "sc";
            return result;
        }
        ImportResult result = importScConfigBytes(extracted.bytes, utf8Path);
        result.format = "sc";
        return result;
    }
    return importScConfigBytes(bytes, utf8Path);
}

} // namespace osp::scimport
