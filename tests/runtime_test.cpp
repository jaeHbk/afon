#include "taskstead/runtime.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

class test_failure : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

void require(bool condition, const char* expression, const char* file, int line) {
  if (!condition) {
    throw test_failure(std::string(file) + ":" + std::to_string(line) +
                       ": requirement failed: " + expression);
  }
}

#define REQUIRE(expression) require((expression), #expression, __FILE__, __LINE__)

template <class Exception, class Function>
void require_throws(Function&& function) {
  try {
    std::forward<Function>(function)();
  } catch (const Exception&) {
    return;
  } catch (const std::exception& error) {
    throw test_failure(std::string("unexpected exception: ") + error.what());
  } catch (...) {
    throw test_failure("unexpected non-standard exception");
  }

  throw test_failure("expected exception was not thrown");
}

void submits_values_void_and_move_only_callables() {
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 8});
  std::atomic<bool> void_task_ran = false;

  auto value = runtime.submit([] { return 42; });
  auto no_value = runtime.submit([&] { void_task_ran.store(true); });
  auto move_only =
      runtime.submit([number = std::make_unique<int>(9)] { return *number; });

  REQUIRE(value.get() == 42);
  no_value.get();
  REQUIRE(void_task_ran.load());
  REQUIRE(move_only.get() == 9);

  runtime.shutdown(taskstead::shutdown_mode::drain);
  const auto stats = runtime.stats();
  REQUIRE(stats.accepted == 3);
  REQUIRE(stats.completed == 3);
  REQUIRE(stats.failed == 0);
}

void propagates_task_exceptions() {
  taskstead::runtime runtime({.workers = 1, .queue_capacity = 4});
  auto result =
      runtime.submit([]() -> int { throw std::domain_error("invalid work"); });

  require_throws<std::domain_error>([&] { static_cast<void>(result.get()); });
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(runtime.stats().failed == 1);
}

void accepts_concurrent_producers() {
  constexpr std::size_t producer_count = 8;
  constexpr std::size_t tasks_per_producer = 100;

  taskstead::runtime runtime({.workers = 4, .queue_capacity = 32});
  std::vector<std::vector<std::future<std::size_t>>> results(producer_count);
  std::vector<std::thread> producers;

  for (std::size_t producer = 0; producer < producer_count; ++producer) {
    producers.emplace_back([&, producer] {
      auto& producer_results = results[producer];
      producer_results.reserve(tasks_per_producer);
      for (std::size_t task = 0; task < tasks_per_producer; ++task) {
        producer_results.push_back(runtime.submit([producer, task, tasks_per_producer] {
          return producer * tasks_per_producer + task;
        }));
      }
    });
  }

  for (auto& producer : producers) {
    producer.join();
  }

  std::size_t sum = 0;
  for (auto& producer_results : results) {
    for (auto& result : producer_results) {
      sum += result.get();
    }
  }

  runtime.shutdown(taskstead::shutdown_mode::drain);

  constexpr std::size_t task_count = producer_count * tasks_per_producer;
  REQUIRE(sum == (task_count - 1) * task_count / 2);
  REQUIRE(runtime.stats().completed == task_count);
}

void reject_policy_reports_overload() {
  taskstead::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = taskstead::admission_policy::reject,
  });

  std::promise<void> started;
  auto started_signal = started.get_future();
  std::promise<void> release;
  auto release_signal = release.get_future().share();

  auto running = runtime.submit([&] {
    started.set_value();
    release_signal.wait();
  });
  started_signal.wait();

  auto queued = runtime.submit([] { return 2; });
  require_throws<taskstead::overload_error>(
      [&] { static_cast<void>(runtime.submit([] { return 3; })); });

  release.set_value();
  running.get();
  REQUIRE(queued.get() == 2);
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void block_policy_applies_backpressure() {
  taskstead::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = taskstead::admission_policy::block,
  });

  std::promise<void> started;
  auto started_signal = started.get_future();
  std::promise<void> release;
  auto release_signal = release.get_future().share();

  auto running = runtime.submit([&] {
    started.set_value();
    release_signal.wait();
  });
  started_signal.wait();
  auto queued = runtime.submit([] { return 2; });

  auto blocked_submission =
      std::async(std::launch::async, [&] { return runtime.submit([] { return 3; }); });

  const bool was_blocked =
      blocked_submission.wait_for(30ms) == std::future_status::timeout;
  release.set_value();

  auto admitted = blocked_submission.get();
  running.get();
  REQUIRE(queued.get() == 2);
  REQUIRE(admitted.get() == 3);
  REQUIRE(was_blocked);

  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void cancel_pending_settles_all_futures() {
  taskstead::runtime runtime({.workers = 1, .queue_capacity = 4});
  std::promise<void> started;
  auto started_signal = started.get_future();
  std::atomic<bool> queued_task_ran = false;

  auto running = runtime.submit([&](std::stop_token stop) {
    started.set_value();
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(1ms);
    }
    throw taskstead::task_cancelled{};
  });

  started_signal.wait();
  auto queued_one = runtime.submit([&] { queued_task_ran.store(true); });
  auto queued_two = runtime.submit([&] { queued_task_ran.store(true); });

  runtime.shutdown(taskstead::shutdown_mode::cancel_pending);

  require_throws<taskstead::task_cancelled>([&] { running.get(); });
  require_throws<taskstead::task_cancelled>([&] { queued_one.get(); });
  require_throws<taskstead::task_cancelled>([&] { queued_two.get(); });
  REQUIRE(!queued_task_ran.load());
  REQUIRE(runtime.stats().cancelled == 3);
}

void drain_finishes_work_and_rejects_new_tasks() {
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 4});
  auto first = runtime.submit([] { return 1; });
  auto second = runtime.submit([] { return 2; });

  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(first.get() == 1);
  REQUIRE(second.get() == 2);
  require_throws<taskstead::runtime_stopped>(
      [&] { static_cast<void>(runtime.submit([] {})); });

  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void nested_submission_executes_without_pool_deadlock() {
  taskstead::runtime runtime({.workers = 1, .queue_capacity = 1});

  auto outer = runtime.submit([&] {
    auto inner = runtime.submit([] { return 21; });
    return inner.get() * 2;
  });

  REQUIRE(outer.wait_for(1s) == std::future_status::ready);
  REQUIRE(outer.get() == 42);
  runtime.shutdown(taskstead::shutdown_mode::drain);
  REQUIRE(runtime.stats().completed == 2);
}

void structured_scope_joins_children() {
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 8});

  const auto result = runtime.run([](taskstead::scope& work) {
    auto left = work.spawn([] { return 20; });
    auto right = work.spawn([] { return 22; });
    return left.get() + right.get();
  });

  REQUIRE(result == 42);
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void scope_failure_cancels_siblings() {
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 8});
  std::promise<void> sibling_started;
  auto sibling_started_signal = sibling_started.get_future().share();
  std::atomic<bool> sibling_observed_stop = false;

  require_throws<std::domain_error>([&] {
    runtime.run([&](taskstead::scope& work) {
      auto sibling = work.spawn([&](std::stop_token stop) {
        sibling_started.set_value();
        while (!stop.stop_requested()) {
          std::this_thread::sleep_for(1ms);
        }
        sibling_observed_stop.store(true);
        throw taskstead::task_cancelled{};
      });

      auto failing = work.spawn([&] {
        sibling_started_signal.wait();
        throw std::domain_error("child failed");
      });

      static_cast<void>(sibling);
      static_cast<void>(failing);
    });
  });

  REQUIRE(sibling_observed_stop.load());
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void bulk_operations_preserve_order_and_join() {
  taskstead::runtime runtime({.workers = 4, .queue_capacity = 8});
  std::vector<int> input(20);
  std::iota(input.begin(), input.end(), 1);

  const auto squares = runtime.parallel_map(input, [](int value) {
    std::this_thread::sleep_for(std::chrono::milliseconds((value % 3) * 2));
    return value * value;
  });

  REQUIRE(squares.size() == input.size());
  for (std::size_t index = 0; index < input.size(); ++index) {
    REQUIRE(squares[index] == input[index] * input[index]);
  }

  std::atomic<int> sum = 0;
  runtime.parallel_for_each(input, [&](int value) { sum.fetch_add(value); });
  REQUIRE(sum.load() == 210);

  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void validates_configuration_and_reports_dimensions() {
  require_throws<std::invalid_argument>(
      [] { taskstead::runtime invalid({.workers = 1, .queue_capacity = 0}); });

  taskstead::runtime runtime({.workers = 3, .queue_capacity = 17});
  REQUIRE(runtime.worker_count() == 3);
  REQUIRE(runtime.queue_capacity() == 17);
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void shutdown_from_worker_is_rejected() {
  taskstead::runtime runtime({.workers = 1, .queue_capacity = 2});
  auto result =
      runtime.submit([&] { runtime.shutdown(taskstead::shutdown_mode::drain); });

  require_throws<taskstead::shutdown_from_worker>([&] { result.get(); });
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

struct test_case {
  const char* name;
  void (*function)();
};

}  // namespace

int main() {
  const std::vector<test_case> tests = {
      {"submits values, void, and move-only callables",
       submits_values_void_and_move_only_callables},
      {"propagates task exceptions", propagates_task_exceptions},
      {"accepts concurrent producers", accepts_concurrent_producers},
      {"reject policy reports overload", reject_policy_reports_overload},
      {"block policy applies backpressure", block_policy_applies_backpressure},
      {"cancel pending settles all futures", cancel_pending_settles_all_futures},
      {"drain finishes work and rejects new tasks",
       drain_finishes_work_and_rejects_new_tasks},
      {"nested submission avoids pool deadlock",
       nested_submission_executes_without_pool_deadlock},
      {"structured scope joins children", structured_scope_joins_children},
      {"scope failure cancels siblings", scope_failure_cancels_siblings},
      {"bulk operations preserve order and join",
       bulk_operations_preserve_order_and_join},
      {"validates configuration and reports dimensions",
       validates_configuration_and_reports_dimensions},
      {"shutdown from worker is rejected", shutdown_from_worker_is_rejected},
  };

  std::size_t failures = 0;
  for (const auto& test : tests) {
    try {
      test.function();
      std::cout << "[PASS] " << test.name << '\n';
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "[FAIL] " << test.name << ": " << error.what() << '\n';
    } catch (...) {
      ++failures;
      std::cerr << "[FAIL] " << test.name << ": unknown exception\n";
    }
  }

  std::cout << tests.size() - failures << "/" << tests.size() << " tests passed\n";
  return failures == 0 ? 0 : 1;
}
