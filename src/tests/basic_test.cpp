#include "executor.h"
#include "common.h"
#include "utils.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <latch>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_template_test_macros.hpp>

using namespace std::chrono_literals;

TEST("Destructor") {
    MakeThreadPoolExecutor(N);
}

TEST("StartStop") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    pool->Stop();
}

TEST("StartStop2Wait") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    pool->Stop();
    pool->Stop();
    pool->WaitStop();
}

TEST("RunSimpleTask") {
    auto pool = MakeThreadPoolExecutor(N);
    auto task = std::make_shared<SimpleTestTask>();

    pool->Start();
    pool->Submit(task);
    pool->WaitIdle();

    CHECK(task->Entered());
    CHECK(task->Exited());
}

TEST("DontRunAfterStop") {
    auto pool = MakeThreadPoolExecutor(N);
    auto task = std::make_shared<SimpleTestTask>();

    pool->Start();
    pool->Stop();
    pool->Submit(task);
    pool->WaitIdle();

    CHECK_FALSE(task->Entered());
    CHECK_FALSE(task->Exited());
}

TEST("RunBeforeStop") {
    auto pool = MakeThreadPoolExecutor(N);
    auto task = std::make_shared<SimpleTestTask>();

    pool->Start();
    pool->Submit(task);

    // task starts execution
    task->enter.wait(0);

    pool->Stop();
    pool->WaitIdle();

    CHECK(task->Entered());
    CHECK(task->Exited());
}

TEST("WaitIdle") {
    auto pool = MakeThreadPoolExecutor(N);
    auto task = std::make_shared<SleepTask<10>>();

    pool->Start();
    pool->Submit(task);

    CPUTimer timer;
    pool->WaitIdle();
    auto elapsed = timer.GetTimes().wall_time;

    CHECK(task->Entered());
    CHECK(task->Exited());
    CHECK(elapsed >= 10ms);
}

TEST("RunMany") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    std::atomic counter{0};
    for (size_t i = 0; i < 20; ++i) {
        pool->Submit(std::make_shared<GenericTask>([&counter] {
            std::this_thread::sleep_for(1ms);
            counter.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    pool->WaitIdle();
    pool->Stop();

    CHECK(counter.load() == 20);
}

TEST("MultiWait") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    for (size_t i = 0; i < 3; ++i) {
        bool done = false;

        auto task = std::make_shared<GenericTask>([&done] {
            std::this_thread::sleep_for(1ms);
            done = true;
        });

        pool->Submit(task);
        pool->WaitIdle();

        CHECK(done);
    }

    pool->Stop();
}

TEST("RunFailedTask") {
    auto pool = MakeThreadPoolExecutor(N);
    auto task = std::make_shared<FailedTask>();

    pool->Start();
    pool->Submit(task);
    pool->WaitIdle();

    CHECK(task->Entered());
    CHECK_FALSE(task->Exited());

    auto error = task->GetError();
    CHECK_THROWS_AS(std::rethrow_exception(error), TaskException);
}

TEST("RunRecursiveTask") {
    auto pool = MakeThreadPoolExecutor(N);
    auto task = std::make_shared<RecursiveTask<1>>(100u, pool.get());

    pool->Start();
    pool->Submit(task);
    pool->WaitIdle();

    CHECK(task->Entered());
    CHECK(task->Exited());
}

TEST("NoDeadlockWhenSubmittingFromTaskBody") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<RecursiveTask<10>>(5u, pool.get());

    pool->Submit(task);
    pool->WaitIdle();
    CHECK(task->Entered());
    CHECK(task->Exited());
}

TEST("CancelBeforeSubmit") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto cancelled_task = std::make_shared<SleepTask<1000>>();
    CHECK_FALSE(cancelled_task->Entered());

    cancelled_task->Cancel();
    CHECK_FALSE(cancelled_task->Entered());

    pool->Submit(cancelled_task);
    pool->WaitIdle();
    pool->Stop();

    CHECK_FALSE(cancelled_task->Exited());
}

TEST("Cancellation") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    std::vector<std::shared_ptr<SleepTask<10>>> tasks;

    for (auto i = 0; i < 100; ++i) {
        auto &task = tasks.emplace_back(std::make_shared<SleepTask<10>>());
        pool->Submit(task);
    }

    std::this_thread::sleep_for(10ms);

    for (auto &t : tasks) {
        t->Cancel();
    }

    pool->WaitIdle();

    auto task_executed =
        std::find_if(tasks.begin(), tasks.end(), [](auto t) { return t->Exited(); });

    auto task_cancelled =
        std::find_if(tasks.begin(), tasks.end(), [](auto t) { return !t->Entered(); });

    CHECK(task_executed != tasks.end());
    CHECK(task_cancelled != tasks.end());
}

TEST("CancelSingleTask") {
    auto pool = MakeThreadPoolExecutor(N);
    std::latch running(N), cancel(1);
    pool->Start();
    auto cancelled_task = std::make_shared<SleepTask<1000>>();

    for (auto i = 0u; i < N; ++i) {
        pool->Submit(std::make_shared<GenericTask>([&running, &cancel] {
            running.arrive_and_wait();
            cancel.wait();
        }));
    }
    running.wait();

    CPUTimer timer;
    pool->Submit(cancelled_task);
    cancelled_task->Cancel();
    cancel.count_down();
    pool->WaitIdle();
    auto elapsed = timer.GetTimes().wall_time;

    CHECK_FALSE(cancelled_task->Entered());
    CHECK_FALSE(cancelled_task->Exited());
    CHECK(elapsed < 200ms);
}

TEST("DecisionMaking") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto heavy_task = std::make_shared<SleepTask<1000>>();
    std::atomic_flag heavy_submitted;

    std::latch sync(N);
    for (auto i = 0u; i < N; ++i) {
        pool->Submit(std::make_shared<GenericTask>([&sync, &heavy_task, &heavy_submitted] {
            sync.arrive_and_wait();
            heavy_submitted.wait(0, std::memory_order_acquire);
            heavy_task->Cancel();
        }));
    }
    sync.wait();

    pool->Submit(heavy_task);
    heavy_submitted.test_and_set(std::memory_order_release);
    heavy_submitted.notify_all();

    CPUTimer timer;
    pool->WaitIdle();
    auto elapsed = timer.GetTimes().wall_time;

    CHECK_FALSE(heavy_task->Entered());
    CHECK_FALSE(heavy_task->Exited());
    CHECK(elapsed < N * 1ms + 1ms);
}
