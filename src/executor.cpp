#include "executor.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>

#include "task.h"
#include "watchdog.h"

namespace {
bool ShouldRun(TaskPtr& task) {
    if (task == nullptr) {
        return false;
    }
    auto task_state = task->GetState();
    return task_state == TaskState::kSubmitted;
}

}  // namespace

Executor::Executor() : Executor{std::thread::hardware_concurrency()} {
}

Executor::Executor(uint32_t num_threads) : watchdog_{this}, threads_count_{num_threads} {};
Executor::~Executor() {
    WaitStop();
}

void Executor::Start() {
    workers_.reserve(threads_count_);
    watchdog_.Start();
    for (auto i = 0U; i < threads_count_; ++i) {
        workers_.emplace_back([this]() { Work(); });
    }
}

void Executor::Work() {
    while (!is_finished_.test()) {
        std::unique_lock<std::mutex> ul{executor_lock_};
        cv_.wait(ul, [&]() { return is_finished_.test() || !task_queue_.empty(); });
        if (is_finished_.test()) {
            return;
        }

        auto task = task_queue_.front();
        task_queue_.pop();
        ul.unlock();
        if (!ShouldRun(task)) {
            continue;
        }
        try {
            task->SetRunning();
            task->Run();
            task->Finish(TaskState::kSuccess, {});
        } catch (...) {
            task->Finish(TaskState::kFail, std::current_exception());
        }
    }
}

void Executor::Stop() {
    std::unique_lock<std::mutex> ul{executor_lock_};
    task_queue_ = {};
    is_finished_.test_and_set();
    ul.unlock();
    watchdog_.Finish();
    cv_.notify_all();
}

void Executor::WaitStop() {
    Stop();
    for (auto& worker : workers_) {
        if (!worker.joinable()) {
            continue;
        }
        worker.join();
    }

    if (watchdog_.IsJoinable()) {
        watchdog_.Join();
    }
}

void Executor::SubmitAfter(TimePoint tp, TaskPtr task) {
    task->BindExecutor(this);
    if (is_finished_.test()) {
        return;
    }

    watchdog_.WatchTask(std::move(task), tp);
}

void Executor::SubmitAfter(TaskPtr trigger, TaskPtr task) {
    if (is_finished_.test()) {
        return;
    }
    trigger->BindExecutor(this);
    task->BindExecutor(this);
    trigger->AddTaskToTrigger(task);
    std::lock_guard lock{executor_lock_};
    submitted_tasks_.emplace(trigger->GetId(), trigger);
    submitted_tasks_.emplace(task->GetId(), task);
}

void Executor::SubmitNow(TaskPtr task) {
    if (is_finished_.test()) {
        return;
    }

    {
        std::lock_guard lock{executor_lock_};

        auto state = task->GetState();
        if (state != TaskState::kReady || task->HasDependencies()) {
            return;
        }

        active_tasks_.fetch_add(1);
        task->SetSubmitted();
        task_queue_.push(std::move(task));
    }

    cv_.notify_one();
}

void Executor::BatchSubmit(std::vector<TaskPtr> tasks) {
    if (is_finished_.test()) {
        return;
    }

    std::lock_guard lock{executor_lock_};
    for (auto& task : tasks) {
        task->BindExecutor(this);
        auto state = task->GetState();
        if (state == TaskState::kCancel || state == TaskState::kFail ||
            state == TaskState::kSuccess || state == TaskState::kRunning ||
            state == TaskState::kSubmitted) {
            continue;
        }

        if (state == TaskState::kWait || task->HasDependencies()) {
            waiting_tasks_.insert(std::move(task));
            return;
        }

        if (task->GetState() != TaskState::kReady || task->HasDependencies()) {
            waiting_tasks_.insert(std::move(task));
            return;
        }

        active_tasks_.fetch_add(1);
        task->SetSubmitted();

        task_queue_.push(std::move(task));
        cv_.notify_one();
    }
}

void Executor::Submit(TaskPtr task) {
    task->BindExecutor(this);
    if (is_finished_.test()) {
        return;
    }
    auto state = task->GetState();
    if (state == TaskState::kCancel || state == TaskState::kFail || state == TaskState::kSuccess ||
        state == TaskState::kRunning || state == TaskState::kSubmitted) {
        return;
    }

    {
        std::lock_guard lock{executor_lock_};

        if (task->GetState() != TaskState::kReady || task->HasDependencies()) {
            waiting_tasks_.insert(std::move(task));
            return;
        }

        active_tasks_.fetch_add(1);
        task->SetSubmitted();

        task_queue_.push(std::move(task));
    }

    cv_.notify_one();
}

void Executor::WaitIdle() {
    while (active_tasks_.load() > 0) {
        std::this_thread::yield();
    }
}

void Executor::NotifyTaskFinished() {
    active_tasks_.fetch_sub(1, std::memory_order_release);
}

std::shared_ptr<Executor> MakeThreadPoolExecutor(uint32_t num_threads) {
    return std::make_shared<Executor>(num_threads);
}
// Trigger