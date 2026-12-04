#include "pack_runner.hpp"

#include <chrono>
#include <exception>
#include <utility>

namespace osp::ui {

PackRunner::~PackRunner()
{
    if (worker_.joinable())
    {
        worker_.join();
    }
}

bool PackRunner::start(const osp::pipeline::Options& options, std::string& error)
{
    if (running_.load())
    {
        error = "封装已经在跑了";
        return false;
    }
    if (worker_.joinable())
    {
        worker_.join();
    }
    running_.store(true);
    try
    {
        worker_ = std::thread(&PackRunner::run, this, options);
    }
    catch (const std::exception& exc)
    {
        running_.store(false);
        error = std::string("起线程失败：") + exc.what();
        return false;
    }
    return true;
}

void PackRunner::setProgressCallback(ProgressCallback callback)
{
    onProgress_ = std::move(callback);
}

void PackRunner::setFinishCallback(FinishCallback callback)
{
    onFinish_ = std::move(callback);
}

void PackRunner::wait(int timeoutMs)
{
    // std::thread 没有带超时的 join，用轮询；超时后仍然 join（调用方通常不超时）
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (running_.load() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (worker_.joinable())
    {
        worker_.join();
    }
}

void PackRunner::run(osp::pipeline::Options options)
{
    // 进度回调里只做 PostMessage，不碰任何控件
    const auto onStage = [this](const osp::pipeline::Stage& stage) {
        if (onProgress_)
        {
            onProgress_(stage);
        }
    };

    osp::pipeline::Report report;
    try
    {
        report = osp::pipeline::run(options, onStage);
    }
    catch (const std::exception& exc)
    {
        report.ok = false;
        report.error = std::string("封装流程异常：") + exc.what();
    }
    catch (...)
    {
        report.ok = false;
        report.error = "封装流程异常（未知）";
    }

    running_.store(false);
    if (onFinish_)
    {
        onFinish_(report);
    }
}

} // namespace osp::ui
