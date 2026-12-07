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

CddStore machineCddStore(const std::string& rootKey)
{
    CddStore store;
    // 离线 hive 与在线 SYSTEM 用同一套读写，只有根路径不同 ——
    // 这样「只增不覆盖 + 写一个读回一个」的规矩只有一份实现。
    store.existing = [rootKey](const std::string& id) -> std::string {
        const std::string subKey = rootKey + kSlash + id;
        std::string error;
        regio::Key key = regio::open(regio::Hive::LocalMachine, subKey, false, error);
        if (!key.valid())
        {
            return std::string();
        }
        regio::Value value;
        bool exists = false;
        if (!regio::readValue(key, "Service", value, exists, error) || !exists)
        {
            return std::string();
        }
        return value.text;
    };
    store.write = [rootKey](const CddEntry& entry, std::string& error) {
        const std::string subKey = rootKey + kSlash + entry.id;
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

CddStore systemCddStore()
{
    return machineCddStore(cddRoot());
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

StorageDrivers detectStorageDrivers(const std::string& systemRoot)
{
    StorageDrivers drivers;
    const std::string root = systemRootOf(systemRoot);
    if (root.empty())
    {
        return drivers;
    }
    const fs::path driversDir = fs::path(osp::win7::pathFromUtf8(root)) / L"System32" / L"drivers";
    std::error_code dirEc;
    drivers.driversDirPresent = fs::is_directory(driversDir, dirEc);
    if (!drivers.driversDirPresent)
    {
        return drivers;
    }
    const auto has = [&driversDir](const wchar_t* name) {
        std::error_code ec;
        return fs::is_regular_file(driversDir / name, ec);
    };
    // AHCI：Win8+ 是 storahci，Win7 是 msahci。两个都在时取 storahci（更新的那个）。
    if (has(L"storahci.sys"))
    {
        drivers.ahci = "storahci";
    }
    else if (has(L"msahci.sys"))
    {
        drivers.ahci = "msahci";
    }
    if (has(L"stornvme.sys"))
    {
        drivers.nvme = "stornvme";
    }
    if (has(L"pciide.sys"))
    {
        drivers.ide = "pciide";
    }
    return drivers;
}

std::vector<CddEntry> standardStorageEntries(const std::string& systemRoot)
{
    const StorageDrivers drivers = detectStorageDrivers(systemRoot);

    // 类 GUID 取自 devguid.h：HDC = {4D36E96A-…}、SCSIAdapter = {4D36E97B-…}。
    // 0101/0104/0106 都归 HDC（pciide 与 storahci 都是 HDC 类），0108 是 SCSIAdapter（stornvme）。
    std::vector<CddEntry> entries;
    if (!drivers.ide.empty())
    {
        entries.push_back({"pci#cc_0101", drivers.ide, "HDC", "{4d36e96a-e325-11ce-bfc1-08002be10318}"});
    }
    if (!drivers.ahci.empty())
    {
        // 0104（RAID 模式）与 0106（AHCI 模式）在 Win8+ 都是 storahci 接管；
        // Win7 上则都是 msahci。这正是「厂商 RAID 机器封出来的映像搬到普通机器」
        // 最常踩的那一下 0x7B。
        entries.push_back({"pci#cc_0104", drivers.ahci, "HDC", "{4d36e96a-e325-11ce-bfc1-08002be10318}"});
        entries.push_back({"pci#cc_0106", drivers.ahci, "HDC", "{4d36e96a-e325-11ce-bfc1-08002be10318}"});
    }
    if (!drivers.nvme.empty())
    {
        entries.push_back(
            {"pci#cc_0108", drivers.nvme, "SCSIAdapter", "{4d36e97b-e325-11ce-bfc1-08002be10318}"}
        );
    }
    return entries;
}

StorageTarget storageTargetFor(const std::string& systemRoot)
{
    StorageTarget target;
    const std::string root = systemRootOf(systemRoot);
    if (root.empty())
    {
        target.describe = "推不出系统目录，只能写本机";
        return target;
    }
    const fs::path hive = fs::path(osp::win7::pathFromUtf8(root)) / L"System32" / L"config" / L"SYSTEM";
    std::error_code ec;
    if (!fs::is_regular_file(hive, ec))
    {
        target.describe = "写本机 HKLM\\SYSTEM（目标目录里没有 System32\\config\\SYSTEM）";
        return target;
    }

    // 目标目录里有 SYSTEM hive，但那个 hive 是不是「本机正在用的那份」？
    // 是本机就把路径比一下 —— 比得上就写本机（直接写更省事，也不需要管理员之外的权限）。
    const std::string localRoot = systemRootOf(std::string());
    if (!localRoot.empty())
    {
        std::error_code localEc;
        const fs::path localHive =
            fs::path(osp::win7::pathFromUtf8(localRoot)) / L"System32" / L"config" / L"SYSTEM";
        if (fs::exists(localHive, localEc) && fs::equivalent(hive, localHive, localEc) && !localEc)
        {
            target.describe = "写本机 HKLM\\SYSTEM";
            return target;
        }
    }

    target.offline = true;
    target.hivePath = osp::win7::toUtf8Path(hive);
    target.describe = "写离线映像的 SYSTEM hive：" + target.hivePath;
    return target;
}

namespace {

// 离线 SYSTEM hive 里 CurrentControlSet 是个 REG_LINK，挂载后不解析。
// 必须先读 Select\Current 拿到真正的 ControlSet00N —— 写 CurrentControlSet
// 只会在 hive 里多出一个没人读的字面键。
std::string offlineControlSet(const std::string& mountName, std::string& error)
{
    std::string selectError;
    regio::Key select =
        regio::open(regio::Hive::LocalMachine, mountName + kSlash + "Select", false, selectError);
    if (!select.valid())
    {
        error = "读不到离线 hive 的 Select：" + selectError;
        return std::string();
    }
    regio::Value value;
    bool exists = false;
    if (!regio::readValue(select, "Current", value, exists, selectError) || !exists)
    {
        error = "离线 hive 的 Select\\Current 缺失";
        return std::string();
    }
    const unsigned long index = value.dword;
    char name[32] = {};
    std::snprintf(name, sizeof(name), "ControlSet%03lu", index);
    return std::string(name);
}

} // namespace

Result applyStorageStandard(const std::string& systemRoot)
{
    const StorageTarget target = storageTargetFor(systemRoot);
    if (!target.offline)
    {
        Result result = applyStorageStandard(systemRoot, systemCddStore());
        result.log.push_back(target.describe);
        return result;
    }

    // 离线：挂 SYSTEM hive → 定位真正的 ControlSet → 写 CDD → 卸载。
    // 挂不上（没提权 / hive 被占用）时**不回退去写本机** —— 那等于把别人的
    // 机器配置写到这台机器上，比失败更糟。
    Result result;
    const stepprobe::StorageProbe probe = stepprobe::storage();
    result.log = probe.evidence;
    result.log.push_back(target.describe);

    regio::LoadedHive hive;
    std::string error;
    if (!hive.loadAt(static_cast<void*>(HKEY_LOCAL_MACHINE), target.hivePath, "OSP_CDD_SYSTEM", error))
    {
        result.ok = false;
        result.verdict = "存储控制器兜底：挂不上离线 SYSTEM hive，什么都没写";
        result.warnings.push_back(error);
        result.warnings.push_back(
            "离线写 hive 需要管理员权限（SeBackup/SeRestore）且该 hive 没有被别的进程占用"
        );
        return result;
    }

    std::string controlSetError;
    const std::string controlSet = offlineControlSet(hive.name(), controlSetError);
    if (controlSet.empty())
    {
        result.ok = false;
        result.verdict = "存储控制器兜底：离线 hive 里定位不到控制集，什么都没写";
        result.warnings.push_back(controlSetError);
        return result;
    }

    const std::string rootKey =
        hive.name() + kSlash + controlSet + kSlash + "Control" + kSlash + "CriticalDeviceDatabase";
    result.log.push_back("离线控制集：" + controlSet);

    const Result inner = applyStorageStandard(systemRoot, machineCddStore(rootKey));
    result.ok = inner.ok;
    result.changed = inner.changed;
    result.verdict = inner.verdict;
    for (const std::string& line : inner.log)
    {
        result.log.push_back(line);
    }
    for (const std::string& warning : inner.warnings)
    {
        result.warnings.push_back(warning);
    }

    // 显式卸载并核对：卸载失败说明还有键句柄没放，那份 hive 在下次引导前是脏的
    std::string unloadError;
    if (!hive.unload(unloadError))
    {
        result.warnings.push_back(unloadError);
    }
    return result;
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

    // 驱动文件不在映像里就不写那条 —— 写一条指向不存在服务的 CDD 照样 0x7B，
    // 而且把「为什么不行」藏了起来。
    const StorageDrivers drivers = detectStorageDrivers(root);
    const std::vector<CddEntry> wanted = standardStorageEntries(root);
    for (const char* skipped : {"pci#cc_0107", "pci#cc_0180"})
    {
        result.log.push_back(
            std::string("不补 ") + skipped + "：微软 in-box 没有对应的通用功能驱动，依据不足就不猜"
        );
    }
    const auto covered = [&wanted](const char* id) {
        for (const CddEntry& entry : wanted)
        {
            if (entry.id == id)
            {
                return true;
            }
        }
        return false;
    };
    if (!covered("pci#cc_0101"))
    {
        result.warnings.push_back("映像里没有 pciide.sys，IDE（0101）条目跳过");
    }
    if (!covered("pci#cc_0106"))
    {
        result.warnings.push_back("映像里既没有 storahci.sys 也没有 msahci.sys，AHCI/RAID 条目跳过");
    }
    if (!covered("pci#cc_0108"))
    {
        result.warnings.push_back("映像里没有 stornvme.sys（Win7 未装 NVMe 热修时就是这样），NVMe 条目跳过");
    }
    result.log.push_back(
        "目标映像的标准存储驱动：" + std::string(drivers.ide.empty() ? "-" : drivers.ide) + " / " +
        (drivers.ahci.empty() ? "-" : drivers.ahci) + " / " + (drivers.nvme.empty() ? "-" : drivers.nvme)
    );

    Result inner = applyCdd(store, wanted, "存储控制器兜底");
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
    if (!drivers.driversDirPresent)
    {
        // 目标目录根本不是系统目录（临时目录 / 没挂载的映像根）：只报「无法判断」。
        // 硬报失败会让「计划阶段指向一个空目录」这件事变成阻塞项。
        result.ok = true;
        result.verdict = "存储控制器兜底：目标目录里没有 System32\\drivers，无法判断，未写任何条目";
        return result;
    }
    if (wanted.empty())
    {
        // 是真系统目录却一个标准存储驱动都没有 —— 那这台机器本来就起不来，
        // 别报「成功」，那会让人以为兜底做过了。
        result.ok = false;
        result.verdict = "存储控制器兜底：映像里一个标准存储驱动都没有，没写任何条目";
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
        outcome.verdict = "目标目录没有 dllcache（Vista 起由组件存储承担）；WinSxS\\Backup " +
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
