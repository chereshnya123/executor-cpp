#pragma once

#include <cassert>
#include <exception>
#include <memory>
#include <vector>
#include <mutex>
#include <atomic>

#include "declaration.h"

enum class TaskState : std::uint8_t {
    kReady,  // Task is ready to execute
    kWait,   // Task has some unfinished dependencies
    kSubmitted,
    kCancel,
    kRunning,
    kSuccess,
    kFail
};

int GetRandomInt();

class Task : public std::enable_shared_from_this<Task> {
    friend class Executor;
    friend class Worker;
    template <typename T>
    friend class TaskWithResult;

public:
    virtual ~Task() = default;
    virtual void Run() = 0;

    std::exception_ptr GetError();

    void AddDependency(TaskPtr dep);
    void AddTaskToTrigger(TaskPtr task);

    void Cancel();
    int GetId();
    TaskState GetState() const;
    void SetRunning();
    bool HasDependencies();
    void SetSubmitted();
    void TriggerTasks();
    void Trigger();

    void Lock() {
        task_lock_.lock();
    }
    void Unlock() {
        task_lock_.unlock();
    }

protected:
    void Finish(TaskState state, std::exception_ptr ex);

    TaskState GetRawState();
    void BindExecutor(Executor* executor);
    mutable std::mutex task_lock_;
    std::exception_ptr exception_;

private:
    void AddDependant(TaskPtr task);
    void ActualizeWaitState();
    void Notify(TaskState dependant_state);
    void NotifyDependents(TaskState state);

    std::vector<std::weak_ptr<Task>> dependents_;
    std::vector<std::weak_ptr<Task>> to_trigger_;
    std::atomic<int> unfinished_dependencies_{0};
    std::atomic<Executor*> executor_ = nullptr;
    std::atomic<TaskState> state_{TaskState::kReady};

    std::atomic<int> notifications_count_{0};

    int id_ = GetRandomInt();
};