#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <unordered_set>
#include <memory>
#include <functional>
#include <chrono>
#include <vector>
#include <queue>
#include <thread>

#include "declaration.h"
#include "watchdog.h"
#include "future.h"

using TimePoint = std::chrono::system_clock::time_point;

class Executor : public std::enable_shared_from_this<Executor> {
public:
    Executor();
    explicit Executor(uint32_t num_threads);
    ~Executor();

    void Start();
    void Stop();
    void WaitStop();
    void Work();
    void Submit(TaskPtr task);
    void WaitIdle();
    void SubmitAfter(TimePoint tp, TaskPtr task);
    void SubmitAfter(TaskPtr trigger, TaskPtr task);
    void SubmitNow(TaskPtr task);

    void BatchSubmit(std::vector<TaskPtr> tasks);

    template <class T>
    TaskWithResultPtr<T> Invoke(std::function<T()> fn) {
        auto task = std::make_shared<TaskWithResult<T>>(std::move(fn));
        Submit(task);
        return task;
    }

    template <class Y, class T>
    TaskWithResultPtr<Y> Then(TaskWithResultPtr<T> input, std::function<Y()> fn) {
        auto task = std::make_shared<TaskWithResult<Y>>([f = std::move(fn)]() { return f(); });

        SubmitAfter(std::move(input), task);

        return task;
    }

    template <class T>
    TaskWithResultPtr<std::vector<T>> WhenAll(std::vector<TaskWithResultPtr<T>> inputs) {
        auto task = std::make_shared<TaskWithResult<std::vector<T>>>([inputs] mutable {
            std::vector<T> result;
            result.reserve(inputs.size());

            for (auto& input : inputs) {
                result.push_back(input->Get());
            }

            return result;
        });

        for (auto& input : inputs) {
            task->AddDependency(std::move(input));
        }

        Submit(task);

        return task;
    }

    template <class T>
    TaskWithResultPtr<T> WhenAny(std::vector<TaskWithResultPtr<T>> inputs) {
        auto task = std::make_shared<TaskWithResult<T>>([inputs] {
            for (auto& input : inputs) {
                if (input->Ready()) {
                    return input->Get();
                }
            }

            while (true) {
                for (auto& input : inputs) {
                    if (input->Ready()) {
                        return input->Get();
                    }
                }

                std::this_thread::yield();
            }
        });
        for (auto& input : inputs) {
            SubmitAfter(std::move(input), task);
        }

        return task;
    }

    template <class T>
    TaskWithResultPtr<std::vector<T>> WhenAllBeforeDeadline(
        std::vector<TaskWithResultPtr<T>> inputs, TimePoint deadline) {

        auto result_task = std::make_shared<TaskWithResult<std::vector<T>>>([inputs] {
            std::vector<T> result;

            for (auto& input : inputs) {
                if (input->Ready()) {
                    result.push_back(input->Get());
                }
            }

            return result;
        });

        auto all_done_trigger = std::make_shared<TaskWithResult<Unit>>([] { return Unit{}; });

        for (auto& input : inputs) {
            all_done_trigger->AddDependency(std::move(input));
        }

        SubmitAfter(deadline, result_task);

        Submit(all_done_trigger);
        SubmitAfter(std::move(all_done_trigger), result_task);

        return result_task;
    }

    void NotifyTaskFinished();

private:
    bool HasTasksToRun();

    void Resubmit(TaskPtr task, int thread_num);
    int GetNextWorkerId();
    bool IsEmpty();
    bool AreWorkersBusy() const;
    TaskPtr GetTask(int thread_num);

    std::unordered_map<std::int64_t, TaskPtr> submitted_tasks_;
    std::unordered_set<TaskPtr> waiting_tasks_;
    Watchdog watchdog_;
    std::mutex executor_lock_;
    std::condition_variable cv_;
    std::queue<TaskPtr> task_queue_;
    std::vector<std::jthread> workers_;
    std::atomic_flag is_finished_;
    std::atomic<uint32_t> next_worker_id_ = 1;
    std::atomic<int> active_tasks_ = 0;
    uint32_t threads_count_;
};

std::shared_ptr<Executor> MakeThreadPoolExecutor(uint32_t num_threads);
