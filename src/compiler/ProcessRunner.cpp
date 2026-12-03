#include "compiler/ProcessRunner.hpp"
#include "app/I18n.hpp"

#include <uv.h>

#include <csignal>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>

struct ProcessRunner::Job
{
    uv_loop_t loop{};
    uv_async_t stopAsync{};
    uv_async_t inputAsync{};
    uv_process_t proc{};
    uv_pipe_t inPipe{};
    uv_pipe_t outPipe{};
    uv_pipe_t errPipe{};

    std::vector<Command> steps;
    std::size_t index = 0;
    OutputCb onOutput;
    FinishCb onFinish;
    InputStateCb onInputState;

    int openHandles = 0;
    int exitCode = 0;
    bool cancelled = false;
    bool procRunning = false;
    bool inputPipeOpen = false;
    bool interactive = false;
    bool closeInputRequested = false;
    std::size_t writesPending = 0;

    std::mutex inputMutex;
    std::deque<std::string> inputQueue;

    std::mutex* ownerMutex = nullptr;
    Job** ownerSlot = nullptr;
};

namespace {
using Job = ProcessRunner::Job;

struct WriteRequest
{
    uv_write_t request{};
    Job* job = nullptr;
    std::string bytes;
};

void startStep(Job* job);
void onClose(uv_handle_t* handle);

void setInputEnabled(Job* job, bool enabled)
{
    if (job->onInputState) job->onInputState(enabled);
}

void closeInputPipe(Job* job)
{
    if (job->inputPipeOpen && !uv_is_closing(reinterpret_cast<uv_handle_t*>(&job->inPipe))) {
        job->inputPipeOpen = false;
        uv_close(reinterpret_cast<uv_handle_t*>(&job->inPipe), onClose);
    }
}

void finishJob(Job* job)
{
    {
        std::lock_guard<std::mutex> lock(*job->ownerMutex);
        *job->ownerSlot = nullptr;
    }
    if (!uv_is_closing(reinterpret_cast<uv_handle_t*>(&job->stopAsync)))
        uv_close(reinterpret_cast<uv_handle_t*>(&job->stopAsync), nullptr);
    if (!uv_is_closing(reinterpret_cast<uv_handle_t*>(&job->inputAsync)))
        uv_close(reinterpret_cast<uv_handle_t*>(&job->inputAsync), nullptr);
}

void stepFinished(Job* job)
{
    setInputEnabled(job, false);
    const bool last = (job->index + 1 >= job->steps.size());
    if (job->exitCode != 0 || job->cancelled || last) {
        finishJob(job);
        return;
    }
    ++job->index;
    startStep(job);
}

void onClose(uv_handle_t* handle)
{
    auto* job = static_cast<Job*>(handle->data);
    if (--job->openHandles == 0)
        stepFinished(job);
}

void onExit(uv_process_t* process, int64_t status, int termSignal)
{
    auto* job = static_cast<Job*>(process->data);
    job->exitCode = termSignal != 0 ? 128 + termSignal : static_cast<int>(status);
    job->procRunning = false;
    closeInputPipe(job);
    {
        std::lock_guard<std::mutex> lock(job->inputMutex);
        job->inputQueue.clear();
    }
    setInputEnabled(job, false);
    uv_close(reinterpret_cast<uv_handle_t*>(process), onClose);
}

void onAlloc(uv_handle_t*, size_t suggested, uv_buf_t* buffer)
{
    buffer->base = static_cast<char*>(std::malloc(suggested));
    buffer->len = buffer->base ? static_cast<decltype(buffer->len)>(suggested) : 0;
}

void onRead(uv_stream_t* stream, ssize_t nread, const uv_buf_t* buffer)
{
    auto* job = static_cast<Job*>(stream->data);
    if (nread > 0) {
        const bool isError = stream == reinterpret_cast<uv_stream_t*>(&job->errPipe);
        job->onOutput(std::string(buffer->base, static_cast<std::size_t>(nread)), isError);
    }
    if (buffer->base) std::free(buffer->base);

    if (nread < 0 && !uv_is_closing(reinterpret_cast<uv_handle_t*>(stream)))
        uv_close(reinterpret_cast<uv_handle_t*>(stream), onClose);
}

void onWrite(uv_write_t* request, int)
{
    auto* write = static_cast<WriteRequest*>(request->data);
    Job* job = write->job;
    if (job->writesPending > 0) --job->writesPending;
    delete write;

    // EOF viene inviato solo dopo che tutti i dati accodati sono stati scritti.
    bool shouldClose = false;
    {
        std::lock_guard<std::mutex> lock(job->inputMutex);
        shouldClose = job->closeInputRequested && job->writesPending == 0 && job->inputQueue.empty();
    }
    if (shouldClose) closeInputPipe(job);
}

void flushInput(Job* job)
{
    std::deque<std::string> pending;
    {
        std::lock_guard<std::mutex> lock(job->inputMutex);
        pending.swap(job->inputQueue);
    }

    if (!job->procRunning || !job->inputPipeOpen || !job->interactive) return;

    for (auto& bytes : pending) {
        if (bytes.empty()) continue;
        auto* write = new WriteRequest;
        write->job = job;
        write->bytes = std::move(bytes);
        write->request.data = write;
        uv_buf_t buffer = uv_buf_init(write->bytes.data(), static_cast<unsigned int>(write->bytes.size()));
        ++job->writesPending;
        const int result = uv_write(&write->request,
                                    reinterpret_cast<uv_stream_t*>(&job->inPipe),
                                    &buffer, 1, onWrite);
        if (result < 0) {
            --job->writesPending;
            delete write;
            job->onOutput(std::string("\n[stdin] ") + uv_strerror(result) + "\n", true);
        }
    }

    bool shouldClose = false;
    {
        std::lock_guard<std::mutex> lock(job->inputMutex);
        shouldClose = job->closeInputRequested && job->inputQueue.empty() && job->writesPending == 0;
    }
    if (shouldClose) closeInputPipe(job);
}

void onInputAsync(uv_async_t* async)
{
    auto* job = static_cast<Job*>(async->data);
    flushInput(job);
}

void onStopAsync(uv_async_t* async)
{
    auto* job = static_cast<Job*>(async->data);
    job->cancelled = true;
    setInputEnabled(job, false);
    closeInputPipe(job);
    if (job->procRunning) {
#ifdef _WIN32
        uv_process_kill(&job->proc, SIGTERM);
#else
        uv_process_kill(&job->proc, SIGKILL);
#endif
    }
}

void startStep(Job* job)
{
    const Command& command = job->steps[job->index];

    std::string line = "$ " + command.program;
    for (const auto& arg : command.args) line += " " + arg;
    line += "\n";
    job->onOutput(line, false);

    std::vector<char*> argv;
    argv.reserve(command.args.size() + 2);
    argv.push_back(const_cast<char*>(command.program.c_str()));
    for (const auto& arg : command.args)
        argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);

    uv_pipe_init(&job->loop, &job->inPipe, 0);
    uv_pipe_init(&job->loop, &job->outPipe, 0);
    uv_pipe_init(&job->loop, &job->errPipe, 0);
    job->inPipe.data = job;
    job->outPipe.data = job;
    job->errPipe.data = job;
    job->proc.data = job;
    job->inputPipeOpen = true;
    job->interactive = command.interactive;
    job->closeInputRequested = !command.interactive;
    job->writesPending = 0;
    {
        std::lock_guard<std::mutex> lock(job->inputMutex);
        job->inputQueue.clear();
    }

    uv_stdio_container_t stdio[3]{};
    stdio[0].flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE | UV_READABLE_PIPE);
    stdio[0].data.stream = reinterpret_cast<uv_stream_t*>(&job->inPipe);
    stdio[1].flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE | UV_WRITABLE_PIPE);
    stdio[1].data.stream = reinterpret_cast<uv_stream_t*>(&job->outPipe);
    stdio[2].flags = static_cast<uv_stdio_flags>(UV_CREATE_PIPE | UV_WRITABLE_PIPE);
    stdio[2].data.stream = reinterpret_cast<uv_stream_t*>(&job->errPipe);

    uv_process_options_t options{};
    options.file = command.program.c_str();
    options.args = argv.data();
    options.cwd = command.workDir.empty() ? nullptr : command.workDir.c_str();
    options.stdio_count = 3;
    options.stdio = stdio;
    options.exit_cb = onExit;
    options.flags = UV_PROCESS_WINDOWS_HIDE;

    job->exitCode = 0;
    const int result = uv_spawn(&job->loop, &job->proc, &options);
    if (result < 0) {
        job->onOutput(I18n::tr("Impossibile avviare '") + command.program + "': " +
                          uv_strerror(result) + "\n", true);
        job->exitCode = 127;
        // In caso di errore uv_spawn non esiste un processo da chiudere: restano le tre pipe.
        job->openHandles = 3;
        closeInputPipe(job);
        uv_close(reinterpret_cast<uv_handle_t*>(&job->outPipe), onClose);
        uv_close(reinterpret_cast<uv_handle_t*>(&job->errPipe), onClose);
        return;
    }

    job->openHandles = 4; // processo + stdin + stdout + stderr
    job->procRunning = true;
    setInputEnabled(job, command.interactive);
    uv_read_start(reinterpret_cast<uv_stream_t*>(&job->outPipe), onAlloc, onRead);
    uv_read_start(reinterpret_cast<uv_stream_t*>(&job->errPipe), onAlloc, onRead);
    if (!command.interactive)
        closeInputPipe(job); // il compilatore riceve EOF immediatamente
}

} // namespace

ProcessRunner::~ProcessRunner()
{
    stop();
    wait();
}

bool ProcessRunner::start(std::vector<Command> steps, OutputCb onOutput,
                          FinishCb onFinish, InputStateCb onInputState)
{
    if (steps.empty() || !onOutput) return false;
    if (running_.exchange(true)) return false;
    if (thread_.joinable()) thread_.join();

    thread_ = std::thread([this, steps = std::move(steps),
                           onOutput = std::move(onOutput),
                           onFinish = std::move(onFinish),
                           onInputState = std::move(onInputState)]() mutable {
        Job job;
        job.steps = std::move(steps);
        job.onOutput = std::move(onOutput);
        job.onFinish = std::move(onFinish);
        job.onInputState = std::move(onInputState);
        job.ownerMutex = &mutex_;
        job.ownerSlot = &jobSlot_;

        int rc = uv_loop_init(&job.loop);
        bool loopReady = (rc == 0);
        bool stopReady = false;
        if (loopReady) {
            rc = uv_async_init(&job.loop, &job.stopAsync, onStopAsync);
            stopReady = (rc == 0);
            if (stopReady) job.stopAsync.data = &job;
        }
        if (stopReady) rc = uv_async_init(&job.loop, &job.inputAsync, onInputAsync);
        if (rc != 0) {
            job.onOutput(std::string("libuv: ") + uv_strerror(rc) + "\n", true);
            if (stopReady) {
                uv_close(reinterpret_cast<uv_handle_t*>(&job.stopAsync), nullptr);
                uv_run(&job.loop, UV_RUN_DEFAULT);
            }
            if (loopReady) uv_loop_close(&job.loop);
            running_ = false;
            if (job.onFinish) job.onFinish(127);
            return;
        }
        job.inputAsync.data = &job;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobSlot_ = &job;
        }

        startStep(&job);
        uv_run(&job.loop, UV_RUN_DEFAULT);
        uv_loop_close(&job.loop);

        const int code = job.exitCode;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobSlot_ = nullptr;
        }
        running_ = false;
        if (job.onFinish) job.onFinish(code);
    });
    return true;
}

void ProcessRunner::writeInput(std::string_view text)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!jobSlot_) return;
    {
        std::lock_guard<std::mutex> queueLock(jobSlot_->inputMutex);
        if (jobSlot_->closeInputRequested || !jobSlot_->interactive) return;
        jobSlot_->inputQueue.emplace_back(text);
    }
    uv_async_send(&jobSlot_->inputAsync);
}

void ProcessRunner::closeInput()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!jobSlot_) return;
    {
        std::lock_guard<std::mutex> queueLock(jobSlot_->inputMutex);
        jobSlot_->closeInputRequested = true;
    }
    uv_async_send(&jobSlot_->inputAsync);
}

void ProcessRunner::stop()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (jobSlot_) uv_async_send(&jobSlot_->stopAsync);
}

void ProcessRunner::wait()
{
    if (thread_.joinable()) thread_.join();
}
