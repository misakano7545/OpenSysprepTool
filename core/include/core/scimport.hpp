#pragma once

// SC 配置导入：Scset.ini 的「设置段」 + `.sc` 归档
//
// 依据（D:\dev\scpt 12 月重构源码，只读参考、独立实现）：
//   - SC 的配置文件叫 Scset.ini，GBK 编码，节/键见 scpt/config/keys.py 与 model.py。
//   - `.sc` 是 Abbrevia TAbZipper 写的**带口令 PKZIP（ZipCrypto）**归档，
//     口令常量 RVA 0x54403c = "-Fj=E%^^BhiC%$Unk%new3Lrl+-A7PWfspPO@noime"，
//     成员是 Scset.ini（重构里按此名读取）。
//   - 宪章 §1 承诺「支持导入 SC 的 .ini 配置，不做导出」。本模块只做导入。
//
// 刻意丢弃的内容（宪章 §7 红线，导入时给出 warning 而不是静默保留）：
//   - [VKPBIZBE] 联盟/授权混淆键
//   - Driveinstall / Mboxinstall（驱动总裁 / 软件魔盒在线安装器）
//   - TrueTrans.exe 模块（SC 的会员版部署模式）

#include <string>
#include <vector>

#include "core/config.hpp"

namespace osp::scimport {

// SC `.sc` 归档的口令常量（ASCII）。
inline constexpr const char* kScArchivePassword = "-Fj=E%^^BhiC%$Unk%new3Lrl+-A7PWfspPO@noime";

struct ExtractResult
{
    bool ok = false;
    std::string error;
    std::string member;               // 选中的成员名
    std::string bytes;                // 成员原始字节（未解码）
    std::vector<std::string> members; // 归档里的全部文件名
};

// 从 `.sc` 归档中取出内嵌的 Scset.ini 字节。
// 支持存储(0)/压缩(8)、ZipCrypto 加密与不加密两种成员。
ExtractResult extractScArchive(const std::string& utf8Path, const std::string& password = kScArchivePassword);

struct ImportResult
{
    bool ok = false;
    std::string error;
    config::Config config;
    std::vector<std::string> warnings;
    std::string source;
    std::string format; // "ini" / "sc"
};

// 按扩展名读取 SC 配置（.sc 归档或 .ini），映射为 osp::config::Config。
ImportResult importScConfigFile(const std::string& utf8Path);

// 直接导入一段 INI 字节（内部按 UTF-8 BOM → UTF-16 BOM → 合法 UTF-8 → GBK(936) 解码）。
ImportResult importScConfigBytes(const std::string& bytes, const std::string& sourceName = {});

// 导入已经解码好的 UTF-8 INI 文本（单测用）。
ImportResult importScIniText(const std::string& utf8Text, const std::string& sourceName = {});

} // namespace osp::scimport
