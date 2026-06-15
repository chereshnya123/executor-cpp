#pragma once

#include <functional>
#include <exception>
#include <condition_variable>

#include "task.h"

struct Unit {};

template <class T>
class TaskWithResult : public Task {
public:
    explicit TaskWithResult(std::function<T()> fn) : fn_(std::move(fn)) {
    }

    void Run() override {
        try {
            if constexpr (std::is_void_v<T>) {
                fn_();
                SetResult(Unit{});
            } else {
                SetResult(fn_());
            }
        } catch (...) {
            SetException(std::current_exception());
            throw;
        }
    }

    T Get() {
        std::unique_lock lock{task_lock_};

        result_cv_.wait(lock, [this] {
            auto state = GetState();
            return state == TaskState::kSuccess || state == TaskState::kFail;
        });
        if (exception_ != nullptr) {
            std::rethrow_exception(exception_);
        }
        return *result_;
    }

    bool Ready() const {
        std::lock_guard lock{task_lock_};
        auto state = GetState();
        return state == TaskState::kSuccess || state == TaskState::kFail;
    }

    void SetResult(T value) {
        {
            std::lock_guard lock{task_lock_};
            result_ = std::move(value);
        }
        Finish(TaskState::kSuccess, {});
        result_cv_.notify_all();
    }

    void SetException(std::exception_ptr ex) {
        Finish(TaskState::kFail, ex);
        result_cv_.notify_all();
    }
    virtual ~TaskWithResult() = default;

private:
    std::function<T()> fn_;

    std::condition_variable result_cv_;

    std::optional<T> result_;
};

template <class T>
using TaskWithResultPtr = std::shared_ptr<TaskWithResult<T>>;