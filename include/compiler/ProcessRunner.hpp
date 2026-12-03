#pragma once

#include "compiler/Compiler.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Esegue una sequenza di comandi in un thread dedicato con il proprio loop libuv.
// Le callback sono chiamate dal thread libuv: per aggiornare GTK usare il main loop.
class ProcessRunner
{
public:
    using OutputCb = std::function<void(const std::string& text, bool isError)>;
    using FinishCb = std::function<void(int exitCode)>;
    using InputStateCb = std::function<void(bool enabled)>;

    struct Job;

    ProcessRunner() = default;
    ~ProcessRunner();

    ProcessRunner(const ProcessRunner&) = delete;
    ProcessRunner& operator=(const ProcessRunner&) = delete;

    bool start(std::vector<Command> steps, OutputCb onOutput, FinishCb onFinish,
               InputStateCb onInputState = {});
    void writeInput(std::string_view text);
    void closeInput();
    void stop();
    void wait();

    bool running() const { return running_.load(); }

private:
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    Job* jobSlot_ = nullptr; // valido solo mentre mutex_ è bloccato
};
