#include "task.h"

#include <atomic>
#include <exception>
#include <mutex>
#include <random>
#include <stdexcept>

#include "executor.h"

int GetRandomInt() {
    static thread_local std::mt19937 generator{std::random_device{}()};
    std::uniform_int_distribution<int> distribution(0, 19999999);
    return distribution(generator);
}
namespace {
bool IsFinishedState(TaskState state) {
    return state == TaskState::kCancel || state == TaskState::kFail || state == TaskState::kSuccess;
}

};  // namespace

std::exception_ptr Task::GetError() {
    std::unique_lock<std::mutex> ul{task_lock_};
    return exception_;
}

void Task::Cancel() {
    std::unique_lock<std::mutex> ul{task_lock_};
    auto prev_state = state_.load();
    if (IsFinishedState(prev_state) || prev_state == TaskState::kRunning) {
        return;
    }
    ul.unlock();
    Finish(TaskState::kCancel, {});
    unfinished_dependencies_.store(0);
}

TaskState Task::GetState() const {
    return state_.load();
}

void Task::NotifyDependents(TaskState state) {
    std::vector<TaskPtr> dependents;
    {
        std::lock_guard lock{task_lock_};
        for (auto& weak_task : dependents_) {
            if (auto task = weak_task.lock(); task != nullptr) {
                dependents.push_back(std::move(task));
            }
        }
        dependents_.clear();
    }

    for (auto& dep : dependents) {
        dep->Notify(state);
    }
}

void Task::Trigger() {
    std::unique_lock<std::mutex> ul{task_lock_};
    auto state = state_.exchange(TaskState::kReady, std::memory_order_acq_rel);
    if (state != TaskState::kReady && state != TaskState::kWait) {
        state_.store(state, std::memory_order_release);
        return;
    }
    ul.unlock();
    unfinished_dependencies_.store(0);
    if (executor_.load(std::memory_order_acquire) != nullptr) {
        executor_.load(std::memory_order_acquire)->SubmitNow(shared_from_this());
    }
}

void Task::TriggerTasks() {
    std::vector<TaskPtr> tasks_to_trigger;
    {
        std::lock_guard lock{task_lock_};
        for (auto& w_task : to_trigger_) {
            if (auto task = w_task.lock(); task != nullptr) {
                tasks_to_trigger.emplace_back(std::move(task));
            }
        }
    }

    for (auto& task : tasks_to_trigger) {
        task->Trigger();
    }
}

int Task::GetId() {
    return id_;
}

void Task::Finish(TaskState state, std::exception_ptr ex) {
    std::unique_lock<std::mutex> ul{task_lock_};
    auto cur_state = state_.load(std::memory_order_acquire);
    if (IsFinishedState(cur_state)) {
        return;
    }
    if (state == TaskState::kFail) {
        exception_ = ex;
    }
    state_.store(state, std::memory_order_release);
    ul.unlock();
    NotifyDependents(state);
    if (state != TaskState::kCancel) {
        TriggerTasks();
    }
    if (cur_state == TaskState::kSubmitted || cur_state == TaskState::kRunning) {
        if (executor_ != nullptr) {
            notifications_count_.fetch_add(1);
            if (notifications_count_.load(std::memory_order_acquire) > 1) {
                throw std::runtime_error{"Task notified executor twice"};
            }
            executor_.load(std::memory_order_acquire)->NotifyTaskFinished();
        }
    }
}

void Task::AddDependency(TaskPtr dep) {
    if (dep.get() == this) {
        throw std::runtime_error{"Can not add self-dependency"};
    }

    {
        std::lock_guard<std::mutex> lock{task_lock_};

        auto self_state = state_.load(std::memory_order_acquire);

        if (self_state == TaskState::kFail || self_state == TaskState::kSuccess ||
            self_state == TaskState::kCancel || self_state == TaskState::kRunning) {
            return;
        }

        state_.store(TaskState::kWait, std::memory_order_release);
        unfinished_dependencies_.fetch_add(1, std::memory_order_acq_rel);
    }

    auto dep_state = dep->GetState();

    if (dep_state == TaskState::kSuccess || dep_state == TaskState::kFail ||
        dep_state == TaskState::kCancel) {
        Notify(dep_state);
        return;
    }

    dep->AddDependant(shared_from_this());
}

bool Task::HasDependencies() {
    return unfinished_dependencies_.load(std::memory_order_acquire) != 0;
}

void Task::AddDependant(TaskPtr task) {
    TaskState state;

    {
        std::lock_guard<std::mutex> lock{task_lock_};

        state = state_.load(std::memory_order_acquire);

        if (state != TaskState::kCancel && state != TaskState::kFail &&
            state != TaskState::kSuccess) {
            dependents_.push_back(std::move(task));
            return;
        }
    }

    task->Notify(state);
}

void Task::AddTaskToTrigger(TaskPtr task) {
    std::unique_lock<std::mutex> ul{task_lock_};

    auto state = task->GetState();
    if (state != TaskState::kWait && state != TaskState::kReady) {
        return;
    }

    auto self_state = state_.load(std::memory_order_acquire);
    if (self_state == TaskState::kCancel) {
        return;
    }

    if (self_state == TaskState::kFail || self_state == TaskState::kSuccess) {
        ul.unlock();
        task->Trigger();  // Self trigger from same thread
        return;
    }

    to_trigger_.emplace_back(std::move(task));
}

void Task::Notify(TaskState dependant_state) {
    auto state = state_.load(std::memory_order_acquire);
    if (state != TaskState::kWait) {
        return;
    }

    if (dependant_state == TaskState::kSuccess) {
        auto left = unfinished_dependencies_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        auto waiting_state = TaskState::kWait;
        if (left == 0 && state_.compare_exchange_strong(waiting_state, TaskState::kReady)) {
            if (executor_ != nullptr) {
                executor_.load(std::memory_order_acquire)->SubmitNow(shared_from_this());
            }
        }
        return;
    }

    Cancel();
}

void Task::SetRunning() {
    // std::unique_lock<std::mutex> ul{task_lock_};
    state_.store(TaskState::kRunning, std::memory_order_release);
}

void Task::SetSubmitted() {
    // std::unique_lock<std::mutex> ul{task_lock_};
    state_.store(TaskState::kSubmitted, std::memory_order_release);
}

void Task::BindExecutor(Executor* executor) {
    executor_.exchange(executor);
}