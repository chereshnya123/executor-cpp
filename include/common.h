#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_template_test_macros.hpp>

#include "executor.h"
#include "task.h"

#define TEST(name) TEMPLATE_TEST_CASE_SIG(name, "", ((uint32_t N), N), 1, 2, 10)

struct TestTask : Task {
    void Run() override;

    bool Entered();

    bool Exited();

    virtual ~TestTask() = default;

    virtual void RunImpl() = 0;

    std::atomic<int> enter{0}, exit{0};
};

struct SimpleTestTask : TestTask {
    void RunImpl() override;
};

struct TaskException {};

struct FailedTask : TestTask {
    void RunImpl() override;
};

template <size_t fanout>
struct RecursiveTask : TestTask {
    RecursiveTask(uint32_t n, Executor *executor) : n_{n}, executor_{executor} {
    }

    void RunImpl() override {
        if (n_) {
            for (size_t i = 0; i < fanout; ++i) {
                executor_->Submit(std::make_shared<RecursiveTask>(n_ - 1, executor_));
            }
        }
    }

private:
    const uint32_t n_;
    Executor *const executor_;
};

template <size_t msec>
struct SleepTask : TestTask {
    void RunImpl() override {
        using namespace std::chrono_literals;
        std::this_thread::sleep_for(msec * 1ms);
    }
};

struct GenericTask : TestTask {
    GenericTask(std::function<void()> &&routine);

    void RunImpl() override;

private:
    std::function<void()> routine_;
};
