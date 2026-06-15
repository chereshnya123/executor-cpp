#include "watchdog.h"

#include <atomic>
#include <chrono>
#include <mutex>

#include "executor.h"
#include "task.h"

Watchdog::Watchdog(Executor* executor) : executor_{executor} {
}

void Watchdog::Start() {
    watchdog_ = std::jthread{[this]() { Work(); }};
}

void Watchdog::Notify() {
    cv_.notify_one();
}

void Watchdog::WatchTask(TaskPtr task, std::chrono::system_clock::time_point deadline) {
    TaskWithDeadline task_with_deadline{task, deadline};
    std::unique_lock<std::mutex> ul{watchdog_lock_};
    const auto need_notify = task_heap_.empty() || task_heap_.top().deadline > deadline;
    task_heap_.push(std::move(task_with_deadline));
    ul.unlock();
    if (need_notify) {
        Notify();
    }
}

void Watchdog::Finish() {
    std::unique_lock<std::mutex> ul{watchdog_lock_};
    is_finished_.test_and_set();
    ul.unlock();
    Notify();
}

void Watchdog::Join() {
    watchdog_.join();
}
bool Watchdog::IsJoinable() {
    return watchdog_.joinable();
}

void Watchdog::Work() {
    while (!is_finished_.test(std::memory_order_acquire)) {
        std::unique_lock<std::mutex> ul{watchdog_lock_};
        // While task heap is empty and we are not finished
        cv_.wait(ul, [this]() { return is_finished_.test() || !task_heap_.empty(); });
        if (is_finished_.test()) {
            return;
        }

        // Take task from task heap
        // and wait until its deadline
        auto task = task_heap_.top();
        task_heap_.pop();
        cv_.wait_until(ul, task.deadline, [this, &task]() {
            return is_finished_.test() ||
                   (!task_heap_.empty() && task_heap_.top().deadline < task.deadline) || // Deadline is expired
                   (task.task->GetState() != TaskState::kWait && // Task must not be executed
                    task.task->GetState() != TaskState::kReady);
        });

        if (is_finished_.test(std::memory_order_acquire)) {
            return;
        }

        if ((!task_heap_.empty() && task_heap_.top().deadline < task.deadline)) {
            task_heap_.push(std::move(task));
            continue;
        }
        ul.unlock();


        const auto task_state = task.task->GetState();
        if (task_state == TaskState::kWait) {
            task.task->Trigger();
        } else if (task_state == TaskState::kReady) {
            executor_->Submit(task.task);
        }

        auto now = std::chrono::system_clock::now();
        // These vectors are needed to struggle with
        // tasks spamming
        std::vector<TaskPtr> ready;
        ready.reserve(100);
        std::vector<TaskPtr> wait;
        wait.reserve(100);
        ul.lock();
        while (!task_heap_.empty()) {
            if (task_heap_.top().deadline > now) {
                break;
            }
            auto task_state = task_heap_.top().task->GetState();

            if (task_state == TaskState::kReady) {
                ready.push_back(std::move(task_heap_.top().task));
            } else if (task_state == TaskState::kWait) {
                wait.push_back(std::move(task_heap_.top().task));
            }
            task_heap_.pop();
        }
        ul.unlock();
        executor_->BatchSubmit(std::move(ready));
        for (auto& w_task : wait) {
            w_task->Trigger();
        }
    }
}