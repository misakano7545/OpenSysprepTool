#pragma once

// 在界面里跑全流程封装（SC 的「开始封装」）
//
// sysprep /shutdown 一执行，机器就关机了 —— 这条链必须放在工作线程里，
// 界面线程只负责收进度、刷新状态栏。回调都在**后台线程**触发，
// 调用方用 PostMessage 转回界面线程再碰控件（Win32 控件不是线程安全的）。

#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "core/pipeline.hpp"

namespace osp::ui {

class PackRunner
{
public:
    using ProgressCallback = std::function<void(const osp::pipeline::Stage&)>;
    using FinishCallback = std::function<void(const osp::pipeline::Report&)>;

    PackRunner() = default;
    ~PackRunner();
    PackRunner(const PackRunner&) = delete;
    PackRunner& operator=(const PackRunner&) = delete;

    bool start(const osp::pipeline::Options& options, std::string& error);

    void setProgressCallback(ProgressCallback callback);
    void setFinishCallback(FinishCallback callback);

    bool running() const noexcept
    {
        return running_.load();
    }

    void wait(int timeoutMs = 30000);

private:
    void run(osp::pipeline::Options options);

    std::thread worker_;
    std::atomic<bool> running_{false};
    ProgressCallback onProgress_;
    FinishCallback onFinish_;
};

} // namespace osp::ui
