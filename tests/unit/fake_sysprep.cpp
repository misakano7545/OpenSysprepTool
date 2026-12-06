// 单测专用：一个最小的「假 sysprep.exe」。
//
// 存在的理由：core/sysprep::run() 的判定只看「退出码」与「Sysprep_succeeded.tag 在不在」，
// 而这条判定在真机上只能靠真的封装一次来验证 —— 那件事不可逆、也不能进 CI。
// 这个可执行件由 CMake 单独产出，只读三个环境变量，不碰任何系统状态：
//
//   OSP_FAKE_EXIT   退出码（缺省 0）
//   OSP_FAKE_TAG    若非空，就在该路径生成一个空文件（模拟成功标记）
//   OSP_FAKE_LOG    若非空，就往该文件追加一行（模拟 setupact.log）
//
// run() 会照常把 /generalize /oobe ... 这些参数拼在命令行上，这个程序一律忽略。

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

namespace {

std::wstring environmentVariable(const wchar_t* name)
{
    wchar_t buffer[2048] = {};
    const DWORD length = GetEnvironmentVariableW(name, buffer, 2048);
    if (length == 0 || length >= 2048)
    {
        return std::wstring();
    }
    return std::wstring(buffer, length);
}

} // namespace

int wmain()
{
    const std::wstring tag = environmentVariable(L"OSP_FAKE_TAG");
    if (!tag.empty())
    {
        const HANDLE file = CreateFileW(
            tag.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
        );
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
    }

    const std::wstring log = environmentVariable(L"OSP_FAKE_LOG");
    if (!log.empty())
    {
        FILE* stream = nullptr;
        if (_wfopen_s(&stream, log.c_str(), L"ab") == 0 && stream != nullptr)
        {
            std::fputs("fake sysprep pass\r\n", stream);
            std::fclose(stream);
        }
    }

    const std::wstring exitText = environmentVariable(L"OSP_FAKE_EXIT");
    return exitText.empty() ? 0 : static_cast<int>(std::wcstol(exitText.c_str(), nullptr, 10));
}
