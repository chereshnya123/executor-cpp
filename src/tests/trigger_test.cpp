#include "executor.h"
#include "common.h"
#include "utils.h"

#include <algorithm>
#include <chrono>
#include <latch>
#include <memory>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_template_test_macros.hpp>

using namespace std::chrono_literals;

namespace {
auto Now() {
    return std::chrono::system_clock::now();
}
}  // namespace

TEST("TaskWithSingleTimeTrigger") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    std::atomic_flag done;

    auto task = std::make_shared<GenericTask>([&done] {
        done.test_and_set();
        done.notify_one();
    });

    auto start = Now();
    pool->SubmitAfter(start + 40ms, task);
    std::this_thread::sleep_for(20ms);
    CHECK_FALSE(task->Entered());

    done.wait(0);
    auto duration = Now() - start;
    CHECK(duration >= 40ms);
    CHECK(duration < 60ms);
}

TEST_CASE("CheckManyTimers") {
    static constexpr auto kNumThreads = 32;
    auto pool = MakeThreadPoolExecutor(kNumThreads);
    pool->Start();

    std::latch done(kNumThreads);
    std::vector<std::shared_ptr<GenericTask>> tasks;

    auto start = Now();
    auto last_submit = (start + 100ms + (kNumThreads - 1) * 1ms);

    for (auto i = 0; i < kNumThreads; ++i) {
        auto task = std::make_shared<GenericTask>([&done] {
            std::this_thread::sleep_for(200ms);
            done.count_down();
        });
        pool->SubmitAfter(start + 100ms + i * 1ms, task);
        tasks.push_back(std::move(task));
    }

    done.wait();
    auto last_signaled = Now() - last_submit;
    pool->WaitIdle();
    auto last_finihsed = Now() - last_submit;
    for (auto& t : tasks) {
        REQUIRE(t->Exited());
    }

    CHECK(last_signaled >= 200ms);
    CHECK(last_signaled < 210ms);
    CHECK(last_finihsed >= 200ms);
    CHECK(last_finihsed < 210ms);
}

TEST("TriggerOrder") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto task1 = std::make_shared<SimpleTestTask>();
    auto task2 = std::make_shared<SimpleTestTask>();

    auto start = Now();
    pool->SubmitAfter(start + 100ms, task2);
    pool->SubmitAfter(start + 5ms, task1);
    std::this_thread::sleep_until(start + 50ms);
    CHECK(task1->Exited());
    CHECK_FALSE(task2->Entered());

    std::this_thread::sleep_until(start + 110ms);
    CHECK(task2->Exited());
}

TEST("TaskTriggeredBeforeDependencyResolve") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto dep = std::make_shared<SimpleTestTask>();

    task->AddDependency(dep);
    pool->SubmitAfter(Now() + 40ms, task);
    std::this_thread::sleep_for(50ms);

    CHECK(task->Exited());
    pool->Submit(dep);
    pool->WaitIdle();
    CHECK(dep->Exited());
}

TEST("TaskTriggeredAfterDependencyResolve") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto dep = std::make_shared<SimpleTestTask>();

    task->AddDependency(dep);
    pool->SubmitAfter(TimePoint::max(), task);
    pool->Submit(dep);
    pool->WaitIdle();

    CHECK(dep->Exited());
    CHECK(task->Exited());
}

TEST_CASE("SimultaneousTriggers") {
    auto pool = MakeThreadPoolExecutor(2);
    pool->Start();
    std::latch done(2);
    auto task1 = std::make_shared<GenericTask>([&done] {
        std::this_thread::sleep_for(50ms);
        done.count_down();
    });
    auto task2 = std::make_shared<GenericTask>([&done] {
        std::this_thread::sleep_for(50ms);
        done.count_down();
    });

    auto deadline = Now() + 50ms;
    pool->SubmitAfter(deadline, task1);
    pool->SubmitAfter(deadline, task2);

    CPUTimer timer;
    done.wait();
    auto elapsed = timer.GetTimes().wall_time;

    CHECK(elapsed < 115ms);
}

TEST("TaskWithSingleTrigger") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    pool->SubmitAfter(trigger, task);
    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(trigger->Exited());
    CHECK(task->Exited());
}

TEST("FailedTrigger") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<FailedTask>();

    pool->SubmitAfter(trigger, task);
    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(trigger->Entered());
    CHECK_FALSE(trigger->Exited());
    CHECK(task->Exited());
}

TEST("CancelledTrigger") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    pool->SubmitAfter(trigger, task);
    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    trigger->Cancel();
    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK_FALSE(trigger->Entered());
    CHECK_FALSE(task->Entered());

    pool->Submit(task);
    pool->WaitIdle();
    CHECK(task->Exited());
}

TEST("CancelledTaskWithTrigger") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    pool->SubmitAfter(trigger, task);
    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    task->Cancel();
    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(trigger->Exited());
    CHECK_FALSE(task->Entered());
}

TEST("TaskWithSingleCompletedTrigger") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(trigger->Exited());
    pool->SubmitAfter(trigger, task);
    pool->WaitIdle();
    CHECK(task->Exited());
}

TEST("TwoTriggersWithOneCancelled") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger_a = std::make_shared<SimpleTestTask>();
    auto trigger_b = std::make_shared<SimpleTestTask>();

    pool->SubmitAfter(trigger_a, task);
    pool->SubmitAfter(trigger_b, task);
    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    trigger_a->Cancel();
    pool->Submit(trigger_a);
    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(trigger_b);
    pool->WaitIdle();
    CHECK(trigger_b->Exited());
    CHECK(task->Exited());
}

TEST("TaskWithTwoTriggers") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger_a = std::make_shared<SimpleTestTask>();
    auto trigger_b = std::make_shared<SimpleTestTask>();

    pool->SubmitAfter(trigger_a, task);
    pool->SubmitAfter(trigger_b, task);

    std::this_thread::sleep_for(1ms);
    CHECK_FALSE(task->Entered());
    CHECK_FALSE(trigger_a->Entered());
    CHECK_FALSE(trigger_b->Entered());

    pool->Submit(trigger_b);
    pool->WaitIdle();
    CHECK(task->Exited());
    CHECK(trigger_b->Exited());
    CHECK_FALSE(trigger_a->Entered());

    pool->Submit(trigger_a);
    pool->WaitIdle();
    CHECK(trigger_a->Exited());
}

TEST("TriggersMix") {
    auto pool = MakeThreadPoolExecutor(1);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    pool->SubmitAfter(trigger, task);
    pool->SubmitAfter(TimePoint::max(), task);

    std::this_thread::sleep_for(1ms);
    CHECK_FALSE(task->Entered());
    CHECK_FALSE(trigger->Entered());

    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(task->Exited());
    CHECK(trigger->Exited());
}

TEST("TriggerAndDependencies") {
    auto pool = MakeThreadPoolExecutor(1);
    pool->Start();

    auto task = std::make_shared<SimpleTestTask>();
    auto dep1 = std::make_shared<SimpleTestTask>();
    auto dep2 = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    task->AddDependency(dep1);
    task->AddDependency(dep2);
    pool->Submit(task);

    pool->SubmitAfter(trigger, dep2);

    pool->Submit(dep1);
    pool->WaitIdle();
    CHECK(dep1->Exited());
    CHECK_FALSE(dep2->Entered());
    CHECK_FALSE(task->Entered());

    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(dep2->Exited());
    CHECK(task->Exited());
}

TEST("TriggerOverrunDependencies") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto task = std::make_shared<SimpleTestTask>();
    auto dep1 = std::make_shared<SimpleTestTask>();
    auto dep2 = std::make_shared<SimpleTestTask>();
    auto trigger = std::make_shared<SimpleTestTask>();

    task->AddDependency(dep1);
    task->AddDependency(dep2);

    pool->SubmitAfter(trigger, task);

    pool->Submit(dep1);
    pool->WaitIdle();
    CHECK(dep1->Exited());
    CHECK_FALSE(dep2->Entered());
    CHECK_FALSE(task->Entered());

    pool->Submit(trigger);
    pool->WaitIdle();
    CHECK(trigger->Exited());
    CHECK(task->Exited());
    CHECK_FALSE(dep2->Entered());

    pool->Submit(dep2);
    pool->WaitIdle();
    CHECK(dep2->Exited());
}

TEST("TriggerChain") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    std::vector tasks = {std::make_shared<SimpleTestTask>()};

    for (auto i = 0; i < 100'000; ++i) {
        auto task = std::make_shared<SimpleTestTask>();
        pool->SubmitAfter(tasks.back(), task);
        tasks.emplace_back(std::move(task));
    }

    CHECK(std::all_of(tasks.cbegin(), tasks.cend(),
                      [](const auto& task) { return !task->Entered(); }));

    pool->Submit(tasks.front());

    pool->WaitIdle();

    CHECK(
        std::all_of(tasks.cbegin(), tasks.cend(), [](const auto& task) { return task->Exited(); }));
}
