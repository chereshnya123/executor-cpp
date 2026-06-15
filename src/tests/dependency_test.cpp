#include "executor.h"
#include "common.h"
#include "utils.h"

#include <chrono>
#include <memory>
#include <latch>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_template_test_macros.hpp>

using namespace std::chrono_literals;

TEST("SelfDependency") {
    auto task = std::make_shared<SimpleTestTask>();
    CHECK_THROWS_AS(task->AddDependency(task), std::runtime_error);
}

TEST("TaskWithSingleDependency") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto dependency = std::make_shared<SimpleTestTask>();

    task->AddDependency(dependency);
    pool->Submit(task);

    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(dependency);
    pool->WaitIdle();
    CHECK(task->Entered());
    CHECK(dependency->Entered());
}

TEST("CancelledTaskWithSingleDependency") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto dependency = std::make_shared<SimpleTestTask>();

    task->AddDependency(dependency);
    pool->Submit(task);

    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());
    task->Cancel();

    pool->Submit(dependency);
    pool->WaitIdle();
    CHECK(dependency->Entered());
    CHECK_FALSE(task->Entered());
}

TEST("TaskWithSingleCompletedDependency") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto dependency = std::make_shared<SimpleTestTask>();

    task->AddDependency(dependency);
    pool->Submit(dependency);
    pool->WaitIdle();
    CHECK(dependency->Exited());

    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(task);
    pool->WaitIdle();
    CHECK(task->Exited());
}

TEST("FailurePropogatesToCancellation") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto task = std::make_shared<SimpleTestTask>();
    auto dependency = std::make_shared<FailedTask>();

    task->AddDependency(dependency);
    pool->Submit(task);

    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(dependency);
    pool->WaitIdle();
    CHECK_FALSE(dependency->Exited());
    CHECK_FALSE(task->Entered());
}

TEST("CancelledDependencyPropogation") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    std::latch running(N), cancelled(1);

    auto task = std::make_shared<SimpleTestTask>();
    std::vector<std::shared_ptr<GenericTask>> deps;

    for (auto i = 0; i < 100; ++i) {
        auto t = std::make_shared<GenericTask>([&running, &cancelled] {
            running.arrive_and_wait();
            cancelled.wait();
            std::this_thread::sleep_for(1ms);
        });

        deps.push_back(t);
        task->AddDependency(t);
        pool->Submit(t);
    }

    running.wait();

    pool->Submit(task);

    for (auto &d : deps) {
        d->Cancel();
    }
    CPUTimer timer;
    cancelled.count_down();

    pool->WaitIdle();
    auto elapsed = timer.GetTimes().wall_time;

    auto executed_task =
        std::find_if(deps.begin(), deps.end(), [](auto t) { return t->Entered(); });

    auto cancelled_task =
        std::find_if(deps.begin(), deps.end(), [](auto t) { return !t->Entered(); });

    CHECK(executed_task != deps.end());
    CHECK(cancelled_task != deps.end());
    CHECK_FALSE(task->Entered());
    CHECK(elapsed < 2.5ms);
}

TEST("FailedAndGeneralDependencies") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto task = std::make_shared<SimpleTestTask>();
    auto dep1 = std::make_shared<SimpleTestTask>();
    auto dep2 = std::make_shared<FailedTask>();

    task->AddDependency(dep1);
    task->AddDependency(dep2);
    pool->Submit(task);

    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(dep1);
    pool->Submit(dep2);
    pool->WaitIdle();

    CHECK(dep1->Exited());
    CHECK_FALSE(dep2->Exited());
    CHECK_FALSE(task->Entered());
}

TEST("MultipleDependencies") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto task = std::make_shared<SimpleTestTask>();
    auto dep1 = std::make_shared<SimpleTestTask>();
    auto dep2 = std::make_shared<SimpleTestTask>();

    task->AddDependency(dep1);
    task->AddDependency(dep2);
    pool->Submit(task);

    std::this_thread::sleep_for(3ms);
    CHECK_FALSE(task->Entered());

    pool->Submit(dep1);
    pool->WaitIdle();

    CHECK(dep1->Exited());
    CHECK_FALSE(task->Entered());

    pool->Submit(dep2);
    pool->WaitIdle();

    CHECK(dep2->Exited());
    CHECK(task->Entered());
    CHECK(task->Exited());
}

TEST("DependencyChain") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto task = std::make_shared<SleepTask<1>>();
    std::vector<std::shared_ptr<SleepTask<1>>> deps;

    deps.push_back(task);

    for (auto i = 0; i < 99; ++i) {
        auto next = std::make_shared<SleepTask<1>>();
        auto prev = deps.back();
        prev->AddDependency(next);
        deps.push_back(next);

        pool->Submit(prev);
    }

    std::this_thread::sleep_for(10ms);
    for (auto &t : deps) {
        CHECK_FALSE(t->Entered());
    }

    CPUTimer timer;
    pool->Submit(deps.back());
    pool->WaitIdle();

    auto elapsed = timer.GetTimes().wall_time;
    CHECK(task->Exited());
    CHECK(elapsed < 150ms);
}

TEST("Fan") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto first_task = std::make_shared<SimpleTestTask>();
    auto last_task = std::make_shared<SimpleTestTask>();

    for (auto i = 0; i < 20; ++i) {
        auto middle_task = std::make_shared<SimpleTestTask>();
        middle_task->AddDependency(first_task);
        last_task->AddDependency(middle_task);
        pool->Submit(middle_task);
    }

    pool->Submit(first_task);
    pool->Submit(last_task);
    pool->WaitIdle();
    CHECK(last_task->Exited());
}

TEST("CancelAfterDetroyOfExecutor") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto first = std::make_shared<SimpleTestTask>();
    auto second = std::make_shared<SimpleTestTask>();

    first->AddDependency(second);
    pool->Submit(first);
    pool->WaitIdle();
    CHECK_FALSE(first->Entered());

    pool->Stop();

    pool->Submit(second);
    pool->WaitIdle();
    CHECK_FALSE(first->Entered());
}

TEST("Diamond") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    auto a = std::make_shared<SimpleTestTask>();
    auto b = std::make_shared<SimpleTestTask>();
    auto c = std::make_shared<SimpleTestTask>();
    auto d = std::make_shared<SimpleTestTask>();

    b->AddDependency(a);
    c->AddDependency(a);
    d->AddDependency(b);
    d->AddDependency(c);

    pool->Submit(a);
    pool->Submit(b);
    pool->Submit(d);
    pool->WaitIdle();
    CHECK(a->Exited());
    CHECK(b->Exited());
    CHECK_FALSE(d->Entered());

    pool->Submit(c);
    pool->WaitIdle();
    CHECK(c->Exited());
    CHECK(d->Exited());
}
