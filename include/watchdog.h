#pragma once

#include <queue>
#include <condition_variable>
#include <mutex>
#include <chrono>
#include <thread>

#include "declaration.h"

struct TaskWithDeadline {
    TaskPtr task;
    std::chrono::system_clock::time_point deadline;

    bool operator>(const TaskWithDeadline& other) const& {
        return deadline > other.deadline;
    }
};

class Watchdog {
public:
    Watchdog(Executor* executor);

    void Notify();
    void WatchTask(TaskPtr task, std::chrono::system_clock::time_point deadline);
    bool HasTimers();
    void Start();
    void Finish();
    void Join();
    bool IsJoinable();

private:
    void Work();
    Executor* executor_;
    std::priority_queue<TaskWithDeadline, std::vector<TaskWithDeadline>,
                        std::greater<TaskWithDeadline>>
        task_heap_;
    std::mutex watchdog_lock_;
    std::condition_variable cv_;
    std::jthread watchdog_;
    std::atomic_flag is_finished_;
};