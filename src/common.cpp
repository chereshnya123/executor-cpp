#include "common.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_template_test_macros.hpp>

#include "executor.h"
#include "task.h"

void TestTask::Run() {
    int expected = 0;
    if (enter.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
        enter.notify_all();
        RunImpl();
        ++exit;
    } else {
        FAIL_CHECK("Seems like task body was run multiple times");
    }
}

bool TestTask::Entered() {
    return enter.load();
}

bool TestTask::Exited() {
    return exit.load();
}

void TestTask::RunImpl() {
}

void SimpleTestTask::RunImpl() {
    TestTask::RunImpl();
}

void FailedTask::RunImpl() {
    throw TaskException();
}

GenericTask::GenericTask(std::function<void()> &&routine) : routine_(std::move(routine)) {
}

void GenericTask::RunImpl() {
    routine_();
}
