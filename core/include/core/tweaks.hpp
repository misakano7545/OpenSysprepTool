#pragma once

// 系统优化项 —— 数据来自 SC 自带的优化表，不是自己编的
//
// SC 把优化项存成一串 `reg|寄存器号|类型|路径|键名|值` 的记录（`cmd|` 开头的是命令行），
// 除寄存器号以外还有一种**命名记录**：`reg|aero`、`reg|Netfast`、`reg|PMTU`、
// `reg|Netcmd`、`reg|DoReport`、`reg|sdmsg` —— 这六条一个记录写多个值，
// 具体写什么由 SC 的固定代码决定（反汇编见 docs/SC行为对照.md §11.23），
// 所以它们在本表里展开成多条 ValueEntry，而不是一条。
//
// 33 条记录 = 25 条普通 reg 记录 + 6 条命名记录 + 2 条 cmd 记录
// （`cmd|powercfg /hibernate off` 由 envcheck 的休眠项消费，
//  `cmd|sfc /purgecache` 是工序 6 的 ClearDllcache，不在本表里）。
//
// 唯一刻意偏离 SC 数据的地方：SC 写死 `SYSTEM\ControlSet001\...`，本模块改成
// `CurrentControlSet` —— 目标机的当前控制集不一定是 001，照抄会把设置写进一份
// 没被使用的控制集，看起来生效其实是空转。
//
// 语言键与记录的配对不是靠猜：SC 的体检代码里每个检查块都先引用 `reg|XXX`
// 再引用 `optimize_YYY`，按这个顺序扫出来就是权威配对（§11.23 有地址表）。
// 注意 SC 自己的文案与记录语义常有错位（例如 `disablecad` 配的是
// `optimize_Cmsgsd`、`NoSimpleNetIDList` 配的是 `optimize_RefreshFile`），
// 我们照抄配对关系，不替厂商纠正文案。

#include <string>
#include <vector>

namespace osp::tweaks {

enum class Hive
{
    CurrentUser,  // SC 记录里的寄存器号 2
    LocalMachine, // 寄存器号 3
};

enum class ValueType
{
    Integer,
    String,
    Binary,
};

// 一条记录要写的一个值。普通记录只有一个，命名记录有好几个。
struct ValueEntry
{
    Hive hive = Hive::LocalMachine;
    std::string path; // 不含 hive 前缀
    std::string name; // 值名
    ValueType type = ValueType::Integer;
    std::string value; // 统一按文本存，写盘时按 type 转换
};

struct Tweak
{
    std::string id;      // 稳定标识，如 tweak.diskTimeout
    std::string scLabel; // SC 的语言键，如 optimize_diskouttime
    std::string title;   // 中文说明，取自 SC 语言文件
    // SC 的记录里没有「要不要重启」这个字段；这个标记是按落点判的：
    // 写在 SYSTEM\ 下的（内核/驱动参数）标 true，用户态偏好标 false。
    bool requiresReboot = false;
    std::vector<ValueEntry> values; // 至少一条
};

// SC 的完整优化表（33 条）
const std::vector<Tweak>& all();

// 按 id 取一条；找不到返回 nullptr
const Tweak* find(const std::string& id);

// 表里要写的值总数（33 条记录展开后是 45 个注册表值）—— 给文档/测试对账用
std::size_t valueCount();

// 语言文件里有描述、但两条记录副本里都没有原始数据的那几条。
// 现在**是空的**：SC 的 34 个 `optimize_*` 语言键全部能对上记录（§11.23）。
// 保留这个接口是为了让 --prepare 的 deferred 段继续有地方如实报，
// 而不是把「已经全覆盖」写死在调用点里。
const std::vector<std::string>& unresolvedLabels();

} // namespace osp::tweaks
