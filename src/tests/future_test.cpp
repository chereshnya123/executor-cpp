#include "executor.h"
#include "common.h"

#include <thread>
#include <chrono>
#include <atomic>
#include <ranges>
#include <numeric>
#include <random>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>
#include <catch2/matchers/catch_matchers_range_equals.hpp>

using namespace std::chrono_literals;
using Catch::Matchers::RangeEquals;

namespace {

[[maybe_unused]] auto Now() {
    return std::chrono::steady_clock::now();
}

[[maybe_unused]] auto SysNow() {
    return std::chrono::system_clock::now();
}

#ifdef TEST
#undef TEST
#endif
#define TEST(name) TEMPLATE_TEST_CASE_SIG(name, "", ((uint32_t N), N), 2, 8, 32)

}  // namespace

TEST("InvokeVoid") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto x = 0;
    auto future = pool->Invoke<Unit>([&] {
        x = 42;
        return Unit{};
    });

    future->Get();
    CHECK(x == 42);
}

TEST("InvokeString") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future = pool->Invoke<std::string>([] { return "Hello World"; });
    STATIC_REQUIRE(std::is_same_v<decltype(future->Get()), std::string>);

    CHECK(future->Get() == std::string{"Hello World"});
}

TEST("InvokeException") {
    static constexpr auto kMessage = "Test";

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future = pool->Invoke<Unit>([]() -> Unit { throw std::logic_error{kMessage}; });

    CHECK_THROWS_MATCHES(future->Get(), std::logic_error, Catch::Matchers::Message(kMessage));
}

TEST("Then") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future_a = pool->Invoke<std::string>([] { return "Foo Bar"; });

    auto future_b = pool->Then<Unit>(future_a, [future_a] {
        CHECK(future_a->Ready());
        CHECK(future_a->Get() == "Foo Bar");
        return Unit{};
    });

    future_b->Get();
    CHECK(future_b->Ready());
}

TEST("ThenCanCancel") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future = pool->Invoke<int>([&] {
        std::this_thread::sleep_for(5ms);
        return 1;
    });
    auto res_future = pool->Then<Unit>(future, [] {
        FAIL("Future was started");
        return Unit{};
    });
    std::this_thread::sleep_for(1ms);
    res_future->Cancel();
    pool->WaitIdle();

    CHECK_FALSE(res_future->Ready());
    CHECK(future->Ready());
}

TEST("ThenIsNonBlocking") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = Now();

    auto future_a = pool->Invoke<std::string>([] {
        std::this_thread::sleep_for(10ms);
        return "Foo Bar";
    });

    auto future_b = pool->Then<Unit>(future_a, [] {
        FAIL_CHECK("Task was started");
        return Unit{};
    });

    std::this_thread::sleep_for(1ms);
    auto duration = Now() - start;
    CHECK(duration < 10ms);
}

TEST("ThenChain") {
    static constexpr auto kN = 100;

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    std::vector futures = {pool->Invoke<int>([] { return 1; })};
    for (auto i = 1; i < kN; ++i) {
        auto prev = futures.back();
        futures.push_back(pool->Then<int>(prev, [i, prev] {
            CHECK(prev->Ready());
            auto result = prev->Get();
            CHECK(result == i);
            return result + 1;
        }));
    }

    auto result = futures.back()->Get();
    CHECK(result == kN);
}

TEST("WhenAll") {
    static constexpr auto kRange = std::views::iota(0ul, 100ul);

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    std::atomic<size_t> count = 0;

    std::vector<TaskWithResultPtr<size_t>> all;
    all.reserve(kRange.size());
    auto start = Now();
    for (auto i : kRange) {
        all.emplace_back(pool->Invoke<size_t>([&count, i] {
            std::this_thread::sleep_for(10us);
            count.fetch_add(1, std::memory_order_relaxed);
            return i;
        }));
    }

    auto results = pool->WhenAll(all)->Get();
    auto duration = Now() - start;

    CHECK(count.load() == kRange.size());
    CHECK(std::ranges::equal(results, kRange));
    CHECK(duration < 8ms);
}

TEST("WhenAllCanCancel") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(10ms);
        return 1;
    });
    auto res_future = pool->WhenAll(std::vector{future});
    std::this_thread::sleep_for(2ms);
    res_future->Cancel();
    pool->WaitIdle();
    CHECK(future->Ready());
    CHECK_FALSE(res_future->Ready());
}

TEST("WhenAllCanCancelManyFutures") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    std::vector<std::shared_ptr<TaskWithResult<int>>> futures;
    for (auto i = 0; i < 100'000; ++i) {
        futures.push_back(pool->Invoke<int>([] {
            std::this_thread::sleep_for(1ms);
            return 1;
        }));
    }

    auto res_future = pool->WhenAll(futures);
    std::this_thread::sleep_for(1ms);
    for (auto& t : futures) {
        t->Cancel();
    }

    pool->WaitIdle();
    CHECK_FALSE(res_future->Ready());
}

TEST("WhenAllBeforeEnd") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = Now();

    auto future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(10ms);
        return 1;
    });
    auto res_future = pool->WhenAll(std::vector{std::move(future)});

    auto result = res_future->Get();
    auto duration = Now() - start;
    CHECK_THAT(result, Catch::Matchers::Equals(std::vector{1}));
    CHECK(duration > 10ms);
}

TEST("WhenAllWithThen") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future = pool->WhenAll(std::vector{pool->Invoke<int>([] { return 1; }),
                                            pool->Invoke<int>([] { return 2; }),
                                            pool->Invoke<int>([] { return 3; })});

    auto sum_future = pool->Then<int>(future, [future] {
        CHECK(future->Ready());
        auto results = future->Get();
        CHECK(results.size() == 3);
        auto sum = std::reduce(results.begin(), results.end());
        CHECK(sum == 6);
        return sum;
    });

    auto second_future = pool->WhenAll(std::vector{pool->Invoke<int>([] { return 4; }), sum_future,
                                                   pool->Invoke<int>([] { return 5; })});
    auto results = second_future->Get();
    CHECK(results == std::vector{4, 6, 5});
}

TEST("WhenAny") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = Now();

    auto first_future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(5ms);
        return 1;
    });
    auto second_future = pool->Invoke<int>([] { return 2; });
    auto res_future = pool->WhenAny(std::vector{second_future, first_future});

    auto result = res_future->Get();
    auto duration = Now() - start;
    CHECK(result == 2);
    CHECK(duration < 5ms);
}

TEST("WhenAnyCanCancel") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(5ms);
        return 1;
    });
    auto res_future = pool->WhenAny(std::vector{future});
    std::this_thread::sleep_for(1ms);
    res_future->Cancel();
    pool->WaitIdle();
    CHECK(future->Ready());
    CHECK_FALSE(res_future->Ready());
}

TEST("WhenAnyBeforeEnd") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = Now();

    auto future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(10ms);
        return 1;
    });
    auto res_future = pool->WhenAny(std::vector{std::move(future)});

    auto result = res_future->Get();
    auto duration = Now() - start;
    CHECK(result == 1);
    CHECK(duration > 10ms);
}

TEST("WhenAllWhenAny") {
    static constexpr auto kRange = std::views::iota(0, 100);

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    std::vector<std::vector<std::shared_ptr<TaskWithResult<int>>>> futures(kRange.size());
    std::vector<int> indexes;
    for (auto i : kRange) {
        for (auto j = 0; j < 10; ++j) {
            indexes.push_back(i);
        }
    }
    std::mt19937 gen{42};
    std::ranges::shuffle(indexes, gen);

    for (auto i : indexes) {
        futures[i].push_back(pool->Invoke<int>([i] { return i; }));
    }
    std::ranges::shuffle(futures, gen);

    std::vector<std::shared_ptr<TaskWithResult<int>>> when_all;
    for (auto& when_first : futures) {
        when_all.push_back(pool->WhenAny(std::move(when_first)));
    }

    auto result = pool->WhenAll(std::move(when_all))->Get();
    std::ranges::sort(result);
    CHECK_THAT(result, RangeEquals(kRange));
}

TEST("WhenAnyWhenAll") {
    static constexpr auto kRange = std::views::iota(0, 100);
    static constexpr auto kNumElements = 10;

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    std::vector<std::vector<std::shared_ptr<TaskWithResult<int>>>> futures(kRange.size());
    std::vector<int> indexes;
    for (auto i : kRange) {
        for (auto j = 0; j < kNumElements; ++j) {
            indexes.push_back(i);
        }
    }
    std::mt19937 gen{42};
    std::ranges::shuffle(indexes, gen);

    for (auto i : indexes) {
        futures[i].push_back(pool->Invoke<int>([i] { return i; }));
    }
    std::ranges::shuffle(futures, gen);

    std::vector<std::shared_ptr<TaskWithResult<std::vector<int>>>> when_first;
    for (auto& when_all : futures) {
        when_first.push_back(pool->WhenAll(std::move(when_all)));
    }

    auto result = pool->WhenAny(std::move(when_first))->Get();
    REQUIRE(result.size() == kNumElements);
    REQUIRE(std::ranges::count(result, result.front()) == kNumElements);
}

TEST("WhenAnyWithThen") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = Now();

    auto first_future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(10ms);
        return 1;
    });
    auto second_future = pool->Invoke<int>([] {
        std::this_thread::sleep_for(5ms);
        return 2;
    });

    auto future = pool->WhenAny(std::vector{first_future, second_future});
    auto res_future = pool->Then<int>(future, [future, first_future, second_future] {
        CHECK_FALSE(first_future->Ready());
        CHECK(second_future->Ready());
        CHECK(future->Ready());
        return future->Get();
    });

    auto result = res_future->Get();
    auto duration = Now() - start;
    CHECK(result == 2);
    CHECK(duration > 5ms);
    CHECK(duration < 10ms);
}

TEST("WhenAllBeforeDeadline") {
    STATIC_CHECK(N > 1);
    static constexpr auto kN = N - 1;

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = SysNow();

    std::vector<TaskWithResultPtr<int>> all;
    for (auto i = 0u; i < kN; i++) {
        all.push_back(pool->Invoke<int>([i] { return i; }));
    }

    auto slow_future = pool->Invoke<Unit>([] {
        std::this_thread::sleep_for(10ms);
        return Unit{};
    });

    for (auto i = 0u; i < kN; i++) {
        all.push_back(pool->Then<int>(slow_future, [i] { return kN + i; }));
    }

    auto result = pool->WhenAllBeforeDeadline(std::move(all), start + 5ms)->Get();
    auto duration = SysNow() - start;

    std::ranges::sort(result);
    CHECK_THAT(result, RangeEquals(std::views::iota(0u, kN)));
    CHECK(duration < 10ms);
    CHECK(duration > 5ms);
}

TEST("WhenAllBeforeDeadlineEmpty") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = SysNow();

    auto slow_future = pool->Invoke<Unit>([] {
        std::this_thread::sleep_for(10ms);
        return Unit{};
    });
    std::vector futures = {std::move(slow_future)};

    auto result = pool->WhenAllBeforeDeadline(std::move(futures), start + 2ms)->Get();
    auto duration = SysNow() - start;

    CHECK(result.empty());
    CHECK(duration < 5ms);
}

TEST("WhenAllBeforeDeadlineOne") {
    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();

    std::atomic_flag ready;
    auto start = SysNow();

    auto slow_future = pool->Invoke<Unit>([&ready] {
        ready.wait(0);
        std::this_thread::sleep_for(5ms);
        return Unit{};
    });
    std::vector futures = {std::move(slow_future)};

    auto future = pool->WhenAllBeforeDeadline(std::move(futures), TimePoint::max());
    ready.test_and_set();
    ready.notify_one();
    auto result = future->Get();
    auto duration = SysNow() - start;

    CHECK(result.size() == 1);
    CHECK(duration < 10ms);
    CHECK(duration > 5ms);
}

TEST("WhenAllBeforeDeadlineWaitHalf") {
    STATIC_CHECK(N > 1);
    static constexpr auto kStep = 10ms;
    static constexpr auto kWaitUntilIndex = N / 2;
    static constexpr auto kWaitDuration = kWaitUntilIndex * kStep - kStep / 2;

    auto pool = MakeThreadPoolExecutor(N);
    pool->Start();
    auto start = SysNow();

    std::vector<TaskWithResultPtr<int>> all;
    for (auto i : std::views::iota(0u, N) | std::views::reverse) {
        all.push_back(pool->Invoke<int>([i, start] {
            std::this_thread::sleep_until(start + i * kStep);
            return i;
        }));
    }
    std::this_thread::sleep_until(start + kStep / 2);

    auto result = pool->WhenAllBeforeDeadline(std::move(all), start + kWaitDuration)->Get();
    std::ranges::sort(result);
    CHECK_THAT(result, RangeEquals(std::views::iota(0u, kWaitUntilIndex)));
}
