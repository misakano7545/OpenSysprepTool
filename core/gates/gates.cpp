#include "core/gates.hpp"

#include "core/regio.hpp"
#include "core/stepprobe.hpp"
#include "core/win7.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>

namespace osp::gates {
namespace {

namespace fs = std::filesystem;

const char kSlash = static_cast<char>(92);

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
    std::string utf8(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), size, nullptr, nullptr
    );
    return utf8;
}

std::string join(const std::string& left, const std::string& right)
{
    if (left.empty())
    {
        return right;
    }
    std::string base = left;
    if (base.back() == kSlash || base.back() == '/')
    {
        base.pop_back();
    }
    return base + kSlash + right;
}

std::string systemRootOf(const std::string& override_)
{
    if (!override_.empty())
    {
        return override_;
    }
    wchar_t buffer[MAX_PATH * 2] = {};
    const UINT length = ::GetSystemWindowsDirectoryW(buffer, static_cast<UINT>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer))
    {
        return std::string();
    }
    return toUtf8(std::wstring(buffer, length));
}

const std::string& cddRoot()
{
    static const std::string value = "SYSTEM" + std::string(1, kSlash) + "CurrentControlSet" + kSlash +
        "Control" + kSlash + "CriticalDeviceDatabase";
    return value;
}

std::string readString(const std::string& subKey, const std::string& name)
{
    std::string error;
    regio::Key key = regio::open(regio::Hive::LocalMachine, subKey, false, error);
    if (!key.valid())
    {
        return std::string();
    }
    regio::Value value;
    bool exists = false;
    if (!regio::readValue(key, name, value, exists, error) || !exists)
    {
        return std::string();
    }
    return value.text;
}

bool keyExists(const std::string& subKey)
{
    std::string error;
    regio::Key key = regio::open(regio::Hive::LocalMachine, subKey, false, error);
    return key.valid();
}

struct StoreSummary
{
    unsigned long long winSxSBackupFiles = 0;
    unsigned long long servicingPackages = 0;
    unsigned long long driverStoreRepos = 0;
};

StoreSummary summariseStore(const std::string& root)
{
    StoreSummary summary;
    const fs::path base = win7::pathFromUtf8(root);

    const auto countFiles = [](const fs::path& dir) {
        unsigned long long count = 0;
        std::error_code code;
        for (fs::directory_iterator it(dir, code), end; !code && it != end; it.increment(code))
        {
            std::error_code inner;
            if (it->is_regular_file(inner) && !inner)
            {
                ++count;
            }
        }
        return count;
    };
    const auto countDirs = [](const fs::path& dir) {
        unsigned long long count = 0;
        std::error_code code;
        for (fs::directory_iterator it(dir, code), end; !code && it != end; it.increment(code))
        {
            std::error_code inner;
            if (it->is_directory(inner) && !inner)
            {
                ++count;
            }
        }
        return count;
    };

    summary.winSxSBackupFiles = countFiles(base / L"WinSxS" / L"Backup");
    summary.servicingPackages = countFiles(base / L"servicing" / L"Packages");
    summary.driverStoreRepos = countDirs(base / L"System32" / L"DriverStore" / L"FileRepository");
    return summary;
}

} // namespace

CddStore systemCddStore()
{
    CddStore store;
    store.existing = existingService;
    store.write = [](const CddEntry& entry, std::string& error) {
        const std::string subKey = cddRoot() + kSlash + entry.id;
        regio::Key key = regio::create(regio::Hive::LocalMachine, subKey, error);
        if (!key.valid())
        {
            return false;
        }

        regio::Value service;
        service.type = regio::ValueType::String;
        service.text = entry.service;
        if (!regio::writeValue(key, "Service", service, error))
        {
            return false;
        }

        regio::Value guid;
        guid.type = regio::ValueType::String;
        guid.text = entry.classGuid;
        if (!regio::writeValue(key, "ClassGUID", guid, error))
        {
            return false;
        }

        regio::Value className;
        className.type = regio::ValueType::String;
        className.text = entry.className;
        if (!regio::writeValue(key, "ClassName", className, error))
        {
            return false;
        }

        // 写进去不等于生效：32 位进程会被 WOW64 重定向，读回同一个视图才有意义。
        const std::string readBack = readString(subKey, "Service");
        if (readBack != entry.service)
        {
            error = "读回 Service=[" + readBack + "]，期望 [" + entry.service + "]";
            return false;
        }
        return true;
    };
    return store;
}

CddStore memoryCddStore(std::map<std::string, std::string>* values)
{
    CddStore store;
    store.existing = [values](const std::string& id) -> std::string {
        if (values == nullptr)
        {
            return std::string();
        }
        const auto it = values->find(id);
        return it == values->end() ? std::string() : it->second;
    };
    store.write = [values](const CddEntry& entry, std::string& error) {
        if (values == nullptr)
        {
            error = "内存表为空";
            return false;
        }
        (*values)[entry.id] = entry.service;
        return true;
    };
    return store;
}

Result applyCdd(const CddStore& store, const std::vector<CddEntry>& wanted, const std::string& what)
{
    Result result;
    const CddPlan plan = planCdd(wanted, store.existing);

    for (const std::string& id : plan.alreadyOk)
    {
        result.log.push_back(id + "：条目已存在且指向同一个服务，不动");
    }
    for (const std::string& id : plan.conflicts)
    {
        result.warnings.push_back(
            id + "：条目已存在但服务不同，按规矩不覆盖（覆盖会把当前这台机器变成 0x7B）"
        );
        result.log.push_back(id + "：有冲突，保留现状");
    }

    std::size_t written = 0;
    for (const CddEntry& entry : plan.add)
    {
        std::string error;
        if (store.write(entry, error) && store.existing(entry.id) == entry.service)
        {
            result.log.push_back("写入 " + entry.id + " → " + entry.service + "（读回一致）");
            ++written;
        }
        else
        {
            result.log.push_back(
                "失败 " + entry.id + "：" + (error.empty() ? std::string("读回不一致") : error)
            );
        }
    }

    result.changed = written > 0;
    if (written < plan.add.size())
    {
        result.ok = false;
    }

    if (plan.add.empty())
    {
        result.verdict = what + "：兜底条目都已就位，无需改动";
    }
    else
    {
        result.verdict = what + "：新建 " + std::to_string(written) + " 条、已有 " +
            std::to_string(plan.alreadyOk.size()) + " 条、冲突未动 " + std::to_string(plan.conflicts.size()) +
            " 条";
    }
    return result;
}

// ---------------------------------------------------------------- 工序 1

std::vector<CddEntry> standardStorageEntries()
{
    // 两条微软标准存储控制器：AHCI（storahci）与 NVMe（stornvme）。
    // 类 GUID 取自 devguid.h：HDC = {4D36E96A-…}、SCSIAdapter = {4D36E97B-…}。
    return {
        {"pci#cc_0106", "storahci", "HDC", "{4d36e96a-e325-11ce-bfc1-08002be10318}"},
        {"pci#cc_0108", "stornvme", "SCSIAdapter", "{4d36e97b-e325-11ce-bfc1-08002be10318}"},
    };
}

CddPlan
planCdd(const std::vector<CddEntry>& wanted, const std::function<std::string(const std::string&)>& existing)
{
    CddPlan plan;
    for (const CddEntry& entry : wanted)
    {
        const std::string current = existing(entry.id);
        if (current.empty())
        {
            plan.add.push_back(entry);
        }
        else if (current == entry.service)
        {
            plan.alreadyOk.push_back(entry.id);
        }
        else
        {
            plan.conflicts.push_back(entry.id);
        }
    }
    return plan;
}

std::string existingService(const std::string& cddId)
{
    const std::string subKey = cddRoot() + kSlash + cddId;
    const std::string value = readString(subKey, "Service");
    return value;
}

Result applyStorageStandard(const std::string& systemRoot, const CddStore& store)
{
    Result result;
    const std::string root = systemRootOf(systemRoot);
    const stepprobe::StorageProbe probe = stepprobe::storage();
    result.log = probe.evidence;

    // 已经是微软标准驱动（NVMe / AHCI 走 in-box）时，补兜底条目依然是值得的：
    // 映像会被搬到别的机器上，那边可能是另一种控制器。SC 的「改标准模式」
    // 做的正是这件事，只是它靠改写当前控制器达到目的，我们靠补条目。
    const bool standardNow = probe.nvme || probe.ahci;
    result.log.push_back(
        std::string("当前启动盘存储控制器：") + (probe.driverName.empty() ? "未知" : probe.driverName) +
        (standardNow ? "（已是微软标准驱动）" : "（不是微软标准驱动）")
    );

    Result inner = applyCdd(store, standardStorageEntries(), "存储控制器兜底");
    result.ok = inner.ok;
    result.changed = inner.changed;
    result.verdict = inner.verdict;
    for (std::string& line : inner.log)
    {
        result.log.push_back(std::move(line));
    }
    for (std::string& warning : inner.warnings)
    {
        result.warnings.push_back(std::move(warning));
    }
    if (root.empty())
    {
        result.warnings.push_back("推不出系统目录，存储控制器兜底只做了取证");
    }
    return result;
}

// ---------------------------------------------------------------- 工序 3

std::vector<CddEntry> acpiEntries()
{
    // ACPI 的引导期条目：acpi#*pnp0a03 → acpi。
    // System 类 GUID = {4D36E97D-E325-11CE-BFC1-08002BE10318}。
    return {
        {"acpi#*pnp0a03", "acpi", "System", "{4d36e97d-e325-11ce-bfc1-08002be10318}"},
    };
}

Result applyAcpiStandard(const std::string& systemRoot, const CddStore& store)
{
    Result result;
    const stepprobe::HalProbe probe = stepprobe::hal();
    result.log = probe.evidence;
    result.log.push_back(
        std::string("HAL：") + (probe.halDesc.empty() ? "未取到 DeviceDesc" : probe.halDesc) +
        "；dtecthal.inf " + (probe.dtecthalInf ? "存在（XP/2003 才有）" : "不存在（Vista 起统一 ACPI）")
    );

    Result inner = applyCdd(store, acpiEntries(), "ACPI 引导期兜底");
    result.ok = inner.ok;
    result.changed = inner.changed;
    result.verdict = inner.verdict;
    for (std::string& line : inner.log)
    {
        result.log.push_back(std::move(line));
    }
    for (std::string& warning : inner.warnings)
    {
        result.warnings.push_back(std::move(warning));
    }

    // NT5 才有意义的两行交给工序 5 写进 Sysprep.inf。
    if (!systemRoot.empty())
    {
        result.log.push_back(
            "NT5 分支：Sysprep.inf 里会写 " + std::to_string(sysprepInfHalLines().size()) +
            " 行 HAL 重识别指令"
        );
    }
    return result;
}

std::vector<std::string> sysprepInfHalLines()
{
    // XP/2003 的 Sysprep.inf 靠这两行让目标机重新检测 HAL。
    // SC 用 dtecthal.inf 干的是同一件事，只是它把那套 INF 换成了自己的。
    return {
        "UpdateHAL=*",
        "UpdateUPHAL=ACPIAPIC_UP,%systemroot%\\inf",
    };
}

// ---------------------------------------------------------------- 工序 6

DllCacheOutcome clearDllCache(const std::string& systemRoot, bool allowDestroy)
{
    DllCacheOutcome outcome;
    const std::string root = systemRootOf(systemRoot);
    const stepprobe::DllCacheProbe probe = stepprobe::dllCache();

    // 路径自己拼：systemRoot 可以指向离线映像，那时 stepprobe 读的是本机，
    // 数出来的会是另一台机器的账。
    outcome.path = root.empty() ? probe.path : join(root, "System32" + std::string(1, kSlash) + "dllcache");

    unsigned long long files = 0;
    unsigned long long bytes = 0;
    {
        std::error_code code;
        for (fs::recursive_directory_iterator it(win7::pathFromUtf8(outcome.path), code), end;
             !code && it != end;
             it.increment(code))
        {
            std::error_code inner;
            if (!it->is_regular_file(inner) || inner)
            {
                continue;
            }
            std::error_code sizeCode;
            const std::uintmax_t size = it->file_size(sizeCode);
            ++files;
            if (!sizeCode)
            {
                bytes += size;
            }
        }
        outcome.existed = files > 0 || (!code && fs::is_directory(win7::pathFromUtf8(outcome.path), code));
    }

    const StoreSummary store = summariseStore(root);

    if (!outcome.existed)
    {
        // 没有 dllcache 不是「没事可做」就完了 —— 要说明它的职责现在由谁承担，
        // 否则用户会以为这一步被我们糊弄过去了。
        outcome.verdict = "本机没有 dllcache 目录（Vista 起由组件存储承担）；WinSxS\\Backup " +
            std::to_string(store.winSxSBackupFiles) + " 个文件、servicing\\Packages " +
            std::to_string(store.servicingPackages) + " 个包、DriverStore " +
            std::to_string(store.driverStoreRepos) + " 个仓库，未改动";
        outcome.log.push_back("dllcache 路径：" + outcome.path + "（不存在）");
        outcome.log.push_back(std::string("WinSxS：") + (probe.winSxS ? "存在" : "不存在") + "，不动它");
        return outcome;
    }

    if (!allowDestroy)
    {
        outcome.verdict = "dllcache 存在（" + std::to_string(files) + " 个文件 / " +
            std::to_string(bytes / 1024ULL) + " KB）；未开启 --allow-risky-steps，只取证不清";
        outcome.log.push_back("目录：" + outcome.path);
        return outcome;
    }

    // 真清：只删文件，保留目录本身（SC 也是清内容，不是删目录）。
    std::error_code code;
    for (fs::recursive_directory_iterator it(win7::pathFromUtf8(outcome.path), code), end; !code && it != end;
         it.increment(code))
    {
        std::error_code inner;
        if (!it->is_regular_file(inner) || inner)
        {
            continue;
        }
        std::error_code sizeCode;
        const std::uintmax_t size = it->file_size(sizeCode);
        std::error_code removeCode;
        if (fs::remove(it->path(), removeCode) && !removeCode)
        {
            ++outcome.removedFiles;
            if (!sizeCode)
            {
                outcome.removedBytes += size;
            }
        }
        else
        {
            ++outcome.keptFiles;
        }
    }

    outcome.changed = outcome.removedFiles > 0;
    outcome.verdict = "清 dllcache：删除 " + std::to_string(outcome.removedFiles) + " 个文件 / " +
        std::to_string(outcome.removedBytes / 1024ULL) + " KB，占用中跳过 " +
        std::to_string(outcome.keptFiles) + " 个";
    outcome.log.push_back("目录：" + outcome.path);
    if (outcome.keptFiles > 0)
    {
        outcome.warnings.push_back(
            std::to_string(outcome.keptFiles) + " 个文件占用中没删掉；它们由部署阶段的还原负责"
        );
    }
    if (code)
    {
        outcome.ok = false;
        outcome.warnings.push_back("遍历 dllcache 中途出错：" + code.message());
    }
    return outcome;
}

// ---------------------------------------------------------------- 工序 9

HalAudit auditHal(const std::string& systemRoot)
{
    HalAudit audit;
    const std::string root = systemRootOf(systemRoot);
    const stepprobe::HalProbe probe = stepprobe::hal();
    if (!root.empty())
    {
        audit.log.push_back("系统目录：" + root);
    }
    audit.acpiHalKey = probe.acpiHal;
    audit.rootAcpiHalKey = probe.rootAcpiHal;
    audit.halDesc = probe.halDesc;
    audit.halImagePath = readString(
        "SYSTEM" + std::string(1, kSlash) + "CurrentControlSet" + kSlash + "Services" + kSlash + "hal",
        "ImagePath"
    );
    audit.log = probe.evidence;

    const drvinv::Inventory inventory = drvinv::inventory();
    if (!inventory.ok)
    {
        audit.warnings.push_back("设备枚举失败（" + inventory.error + "），设备树没核对");
    }
    else
    {
        audit.problemDevices = countProblemDevices(inventory.devices, &audit.problemSample);
        audit.log.push_back(
            "设备树：" + std::to_string(inventory.presentDevices) + " 个在用设备，其中带问题码 " +
            std::to_string(audit.problemDevices) + " 个"
        );
    }

    // 「处理硬件抽象层」的现代等价物：HAL 还在、还是 ACPI、设备树没被清键搞花。
    if (!audit.acpiHalKey && !audit.rootAcpiHalKey)
    {
        audit.ok = false;
        audit.verdict = "HAL 键缺失（Enum\\ACPI_HAL 与 Enum\\Root\\ACPI_HAL 都不在），封装结果不可信";
    }
    else
    {
        audit.verdict = "HAL 完好：" + std::string(audit.halDesc.empty() ? "ACPI HAL" : audit.halDesc) +
            "，ImagePath=" + (audit.halImagePath.empty() ? "未读到" : audit.halImagePath) +
            "；带问题码设备 " + std::to_string(audit.problemDevices) + " 个（不删任何 HAL 键）";
    }
    return audit;
}

int countProblemDevices(const std::vector<drvinv::Device>& devices, std::vector<std::string>* sample)
{
    int count = 0;
    for (const drvinv::Device& device : devices)
    {
        if (device.problem == 0)
        {
            continue;
        }
        ++count;
        if (sample != nullptr && sample->size() < 10)
        {
            sample->push_back(
                device.instanceId + "（" + device.className + "，问题码 " + std::to_string(device.problem) +
                "）"
            );
        }
    }
    return count;
}

} // namespace osp::gates
