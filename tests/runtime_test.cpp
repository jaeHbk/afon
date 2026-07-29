#include "afon/runtime.hpp"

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

template <class BulkOperation>
void require_bounded_bulk_operation(BulkOperation&& bulk_operation) {
  constexpr std::size_t worker_count = 2;
  constexpr std::size_t queue_capacity = 2;
  constexpr std::size_t window_size = worker_count + queue_capacity;

  afon::runtime runtime({
      .workers = worker_count,
      .queue_capacity = queue_capacity,
  });
  std::vector<std::size_t> input(window_size * 4);
  std::iota(input.begin(), input.end(), 0);

  std::promise<void> first_started;
  auto first_started_signal = first_started.get_future();
  std::promise<void> release_first;
  auto release_first_signal = release_first.get_future().share();
  std::atomic<std::size_t> started_count = 0;
  std::promise<void> first_window_started;
  auto first_window_started_signal = first_window_started.get_future();
  std::promise<void> next_window_started;
  auto next_window_started_signal = next_window_started.get_future();

  auto operation = std::async(std::launch::async, [&] {
    auto gate = [&](std::size_t value) {
      const auto count = started_count.fetch_add(1) + 1;
      if (count == window_size) {
        first_window_started.set_value();
      } else if (count == window_size + 1) {
        next_window_started.set_value();
      }

      if (value == 0) {
        first_started.set_value();
        release_first_signal.wait();
      }
    };

    std::forward<BulkOperation>(bulk_operation)(runtime, input, gate);
  });

  first_started_signal.wait();
  first_window_started_signal.wait();
  const bool stayed_in_first_window =
      next_window_started_signal.wait_for(30ms) == std::future_status::timeout;

  release_first.set_value();
  operation.get();
  runtime.shutdown(afon::shutdown_mode::drain);

  REQUIRE(stayed_in_first_window);
  REQUIRE(started_count.load() == input.size());
}

void submits_values_void_and_move_only_callables() {
  afon::runtime runtime({.workers = 2, .queue_capacity = 8});
  std::atomic<bool> void_task_ran = false;

  auto value = runtime.submit([] { return 42; });
  auto no_value = runtime.submit([&] { void_task_ran.store(true); });
  auto move_only =
      runtime.submit([number = std::make_unique<int>(9)] { return *number; });

  REQUIRE(value.get() == 42);
  no_value.get();
  REQUIRE(void_task_ran.load());
  REQUIRE(move_only.get() == 9);

  runtime.shutdown(afon::shutdown_mode::drain);
  const auto stats = runtime.stats();
  REQUIRE(stats.accepted == 3);
  REQUIRE(stats.completed == 3);
  REQUIRE(stats.failed == 0);
}

void propagates_task_exceptions() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 4});
  auto result =
      runtime.submit([]() -> int { throw std::domain_error("invalid work"); });

  require_throws<std::domain_error>([&] { static_cast<void>(result.get()); });
  runtime.shutdown(afon::shutdown_mode::drain);

  REQUIRE(runtime.stats().failed == 1);
}

void accepts_concurrent_producers() {
  constexpr std::size_t producer_count = 8;
  constexpr std::size_t tasks_per_producer = 100;

  afon::runtime runtime({.workers = 4, .queue_capacity = 32});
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

  runtime.shutdown(afon::shutdown_mode::drain);

  constexpr std::size_t task_count = producer_count * tasks_per_producer;
  REQUIRE(sum == (task_count - 1) * task_count / 2);
  REQUIRE(runtime.stats().completed == task_count);
}

void reject_policy_reports_overload() {
  afon::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = afon::admission_policy::reject,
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
  require_throws<afon::overload_error>(
      [&] { static_cast<void>(runtime.submit([] { return 3; })); });

  release.set_value();
  running.get();
  REQUIRE(queued.get() == 2);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void block_policy_applies_backpressure() {
  afon::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = afon::admission_policy::block,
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

  runtime.shutdown(afon::shutdown_mode::drain);
}

void timed_admission_accepts_capacity_before_deadline() {
  afon::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = afon::admission_policy::block,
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

  auto timed_submission = std::async(std::launch::async, [&] {
    return runtime.submit_for(5s, [] { return 3; });
  });
  const bool waited_for_capacity =
      timed_submission.wait_for(30ms) == std::future_status::timeout;

  release.set_value();
  auto admitted = timed_submission.get();
  running.get();
  REQUIRE(queued.get() == 2);
  REQUIRE(admitted.get() == 3);
  runtime.shutdown(afon::shutdown_mode::drain);

  REQUIRE(waited_for_capacity);
  REQUIRE(runtime.stats().accepted == 3);
}

void timed_admission_expires_without_accepting_work() {
  afon::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = afon::admission_policy::block,
  });
  std::promise<void> started;
  auto started_signal = started.get_future();
  std::promise<void> release;
  auto release_signal = release.get_future().share();
  std::atomic<bool> timed_task_ran = false;

  auto running = runtime.submit([&] {
    started.set_value();
    release_signal.wait();
  });
  started_signal.wait();
  auto queued = runtime.submit([] {});

  auto timed_submission = std::async(std::launch::async, [&] {
    try {
      auto result = runtime.submit_for(30ms, [&] { timed_task_ran.store(true); });
      result.get();
      return false;
    } catch (const afon::admission_timeout&) {
      return true;
    }
  });

  const bool completed_at_deadline =
      timed_submission.wait_for(1s) == std::future_status::ready;
  release.set_value();
  const bool timed_out = timed_submission.get();
  running.get();
  queued.get();
  runtime.shutdown(afon::shutdown_mode::drain);

  REQUIRE(completed_at_deadline);
  REQUIRE(timed_out);
  REQUIRE(!timed_task_ran.load());
  REQUIRE(runtime.stats().accepted == 2);
}

void shutdown_interrupts_timed_admission() {
  afon::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = afon::admission_policy::block,
  });
  std::promise<void> started;
  auto started_signal = started.get_future();

  auto running = runtime.submit([&](std::stop_token stop) {
    started.set_value();
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(1ms);
    }
    throw afon::task_cancelled{};
  });
  started_signal.wait();
  auto queued = runtime.submit([] {});

  auto waiting_producer = std::async(std::launch::async, [&] {
    try {
      static_cast<void>(runtime.submit_for(5s, [] {}));
      return false;
    } catch (const afon::runtime_stopped&) {
      return true;
    }
  });
  const bool producer_waited =
      waiting_producer.wait_for(30ms) == std::future_status::timeout;

  runtime.shutdown(afon::shutdown_mode::cancel_pending);

  REQUIRE(producer_waited);
  REQUIRE(waiting_producer.get());
  require_throws<afon::task_cancelled>([&] { running.get(); });
  require_throws<afon::task_cancelled>([&] { queued.get(); });
}

void timed_nested_submission_executes_inline() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 1});

  auto outer = runtime.submit([&] {
    auto inner = runtime.submit_for(0ns, [] { return 21; });
    return inner.get() * 2;
  });

  REQUIRE(outer.get() == 42);
  runtime.shutdown(afon::shutdown_mode::drain);
  REQUIRE(runtime.stats().accepted == 2);
  REQUIRE(runtime.stats().peak_active == 2);
}

void absolute_admission_deadlines_are_enforced() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 1});

  auto accepted = runtime.submit_until(
      std::chrono::steady_clock::now() + 1s, [] { return 42; });
  REQUIRE(accepted.get() == 42);

  bool timed_out = false;
  try {
    static_cast<void>(runtime.submit_until(
        std::chrono::steady_clock::now() - 1ms, [] {}));
  } catch (const afon::admission_timeout&) {
    timed_out = true;
  }

  runtime.shutdown(afon::shutdown_mode::drain);
  REQUIRE(timed_out);
  REQUIRE(runtime.stats().accepted == 1);
}

void reject_policy_precedes_timed_waiting() {
  afon::runtime runtime({
      .workers = 1,
      .queue_capacity = 1,
      .admission = afon::admission_policy::reject,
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
  auto queued = runtime.submit([] {});

  bool overloaded = false;
  try {
    static_cast<void>(runtime.submit_until(
        std::chrono::steady_clock::now() + 5s, [] {}));
  } catch (const afon::overload_error&) {
    overloaded = true;
  }

  release.set_value();
  running.get();
  queued.get();
  runtime.shutdown(afon::shutdown_mode::drain);
  REQUIRE(overloaded);
}

void cancel_pending_settles_all_futures() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 4});
  std::promise<void> started;
  auto started_signal = started.get_future();
  std::atomic<bool> queued_task_ran = false;

  auto running = runtime.submit([&](std::stop_token stop) {
    started.set_value();
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(1ms);
    }
    throw afon::task_cancelled{};
  });

  started_signal.wait();
  auto queued_one = runtime.submit([&] { queued_task_ran.store(true); });
  auto queued_two = runtime.submit([&] { queued_task_ran.store(true); });

  runtime.shutdown(afon::shutdown_mode::cancel_pending);

  require_throws<afon::task_cancelled>([&] { running.get(); });
  require_throws<afon::task_cancelled>([&] { queued_one.get(); });
  require_throws<afon::task_cancelled>([&] { queued_two.get(); });
  REQUIRE(!queued_task_ran.load());
  REQUIRE(runtime.stats().cancelled == 3);
}

void drain_finishes_work_and_rejects_new_tasks() {
  afon::runtime runtime({.workers = 2, .queue_capacity = 4});
  auto first = runtime.submit([] { return 1; });
  auto second = runtime.submit([] { return 2; });

  runtime.shutdown(afon::shutdown_mode::drain);

  REQUIRE(first.get() == 1);
  REQUIRE(second.get() == 2);
  require_throws<afon::runtime_stopped>(
      [&] { static_cast<void>(runtime.submit([] {})); });

  runtime.shutdown(afon::shutdown_mode::drain);
}

void nested_submission_executes_without_pool_deadlock() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 1});

  auto outer = runtime.submit([&] {
    auto inner = runtime.submit([] { return 21; });
    return inner.get() * 2;
  });

  REQUIRE(outer.wait_for(1s) == std::future_status::ready);
  REQUIRE(outer.get() == 42);
  runtime.shutdown(afon::shutdown_mode::drain);
  REQUIRE(runtime.stats().completed == 2);
  REQUIRE(runtime.stats().peak_active == 2);
}

void structured_scope_joins_children() {
  afon::runtime runtime({.workers = 2, .queue_capacity = 8});

  const auto result = runtime.run([](afon::scope& work) {
    auto left = work.spawn([] { return 20; });
    auto right = work.spawn([] { return 22; });
    return left.get() + right.get();
  });

  REQUIRE(result == 42);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void scope_failure_cancels_siblings() {
  afon::runtime runtime({.workers = 2, .queue_capacity = 8});
  std::promise<void> sibling_started;
  auto sibling_started_signal = sibling_started.get_future().share();
  std::atomic<bool> sibling_observed_stop = false;

  require_throws<std::domain_error>([&] {
    runtime.run([&](afon::scope& work) {
      auto sibling = work.spawn([&](std::stop_token stop) {
        sibling_started.set_value();
        while (!stop.stop_requested()) {
          std::this_thread::sleep_for(1ms);
        }
        sibling_observed_stop.store(true);
        throw afon::task_cancelled{};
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
  runtime.shutdown(afon::shutdown_mode::drain);
}

void scope_deadline_requests_stop() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 2});
  std::promise<void> child_started;
  auto child_started_signal = child_started.get_future();
  std::atomic<bool> stop_observed = false;

  require_throws<afon::scope_deadline_exceeded>([&] {
    runtime.run_until(std::chrono::steady_clock::now() + 20ms,
                      [&](afon::scope& work) {
      auto child = work.spawn([&](std::stop_token stop) {
        child_started.set_value();
        while (!stop.stop_requested()) {
          std::this_thread::yield();
        }
        stop_observed.store(true);
        throw afon::task_cancelled{};
      });
      child_started_signal.wait();
      static_cast<void>(child);
    });
  });

  REQUIRE(stop_observed.load());
  runtime.shutdown(afon::shutdown_mode::drain);
}

void scope_deadline_allows_fast_work() {
  afon::runtime runtime({.workers = 2, .queue_capacity = 4});

  const auto result = runtime.run_until(
      std::chrono::steady_clock::now() + 1s, [](afon::scope& work) {
        auto left = work.spawn([] { return 20; });
        auto right = work.spawn([] { return 22; });
        return left.get() + right.get();
      });

  REQUIRE(result == 42);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void expired_scope_deadline_stops_before_body_runs() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 1});
  bool body_observed_stop = false;

  require_throws<afon::scope_deadline_exceeded>([&] {
    runtime.run_until(std::chrono::steady_clock::now(),
                      [&](afon::scope& work) {
      body_observed_stop = work.stop_token().stop_requested();
    });
  });

  REQUIRE(body_observed_stop);
  REQUIRE(runtime.stats().accepted == 0);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void scope_deadline_applies_to_uncooperative_body_work() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 1});

  require_throws<afon::scope_deadline_exceeded>([&] {
    runtime.run_until(std::chrono::steady_clock::now() + 10ms,
                      [](afon::scope&) {
      std::this_thread::sleep_for(30ms);
    });
  });

  REQUIRE(runtime.stats().accepted == 0);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void scope_deadline_joins_cancelled_children() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 2});
  std::promise<void> stop_observed;
  auto stop_observed_signal = stop_observed.get_future();
  std::promise<void> release_cleanup;
  auto release_cleanup_signal = release_cleanup.get_future().share();

  auto operation = std::async(std::launch::async, [&] {
    runtime.run_until(std::chrono::steady_clock::now() + 20ms,
                      [&](afon::scope& work) {
      auto child = work.spawn([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
          std::this_thread::yield();
        }
        stop_observed.set_value();
        release_cleanup_signal.wait();
        throw afon::task_cancelled{};
      });
      static_cast<void>(child);
    });
  });

  const bool observed =
      stop_observed_signal.wait_for(2s) == std::future_status::ready;
  const bool remained_joined =
      observed && operation.wait_for(30ms) == std::future_status::timeout;
  release_cleanup.set_value();

  bool reported_deadline = false;
  try {
    operation.get();
  } catch (const afon::scope_deadline_exceeded&) {
    reported_deadline = true;
  }

  REQUIRE(observed);
  REQUIRE(remained_joined);
  REQUIRE(reported_deadline);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void child_failure_precedes_scope_deadline() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 2});
  std::promise<void> child_started;
  auto child_started_signal = child_started.get_future();

  require_throws<std::domain_error>([&] {
    runtime.run_until(std::chrono::steady_clock::now() + 20ms,
                      [&](afon::scope& work) {
      auto child = work.spawn([&](std::stop_token stop) {
        child_started.set_value();
        while (!stop.stop_requested()) {
          std::this_thread::yield();
        }
        throw std::domain_error("child failed during cancellation");
      });
      child_started_signal.wait();
      static_cast<void>(child);
    });
  });

  runtime.shutdown(afon::shutdown_mode::drain);
}

void body_failure_precedes_child_failure_and_scope_deadline() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 2});
  std::promise<void> child_observed_stop;
  auto child_observed_stop_signal = child_observed_stop.get_future();

  require_throws<std::invalid_argument>([&] {
    runtime.run_until(std::chrono::steady_clock::now() + 20ms,
                      [&](afon::scope& work) {
      auto child = work.spawn([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
          std::this_thread::yield();
        }
        child_observed_stop.set_value();
        throw std::domain_error("child failed during cancellation");
      });
      static_cast<void>(child);

      if (child_observed_stop_signal.wait_for(2s) !=
          std::future_status::ready) {
        throw std::runtime_error("child did not observe deadline");
      }
      throw std::invalid_argument("body failed");
    });
  });

  runtime.shutdown(afon::shutdown_mode::drain);
}

void bulk_operations_preserve_order_and_join() {
  afon::runtime runtime({.workers = 4, .queue_capacity = 8});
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

  runtime.shutdown(afon::shutdown_mode::drain);
}

void runtime_stats_record_high_water_marks() {
  afon::runtime runtime({.workers = 3, .queue_capacity = 4});
  std::vector<std::promise<void>> started(3);
  std::vector<std::future<void>> started_signals;
  for (auto& signal : started) {
    started_signals.push_back(signal.get_future());
  }

  std::promise<void> release;
  auto release_signal = release.get_future().share();
  std::vector<std::future<void>> running;

  for (std::size_t index = 0; index < 3; ++index) {
    running.push_back(runtime.submit([&, index] {
      started[index].set_value();
      release_signal.wait();
    }));
    started_signals[index].wait();
  }

  auto queued_one = runtime.submit([] {});
  auto queued_two = runtime.submit([] {});

  const auto saturated = runtime.stats();

  release.set_value();
  for (auto& result : running) {
    result.get();
  }
  queued_one.get();
  queued_two.get();
  runtime.shutdown(afon::shutdown_mode::drain);

  const auto drained = runtime.stats();
  REQUIRE(saturated.active == 3);
  REQUIRE(saturated.queued == 2);
  REQUIRE(saturated.peak_active == 3);
  REQUIRE(saturated.peak_queued == 2);
  REQUIRE(drained.active == 0);
  REQUIRE(drained.queued == 0);
  REQUIRE(drained.peak_active == 3);
  REQUIRE(drained.peak_queued == 2);
}

void bulk_operations_bound_in_flight_batches() {
  require_bounded_bulk_operation([](afon::runtime& runtime,
                                    const std::vector<std::size_t>& input,
                                    auto&& gate) {
    const auto output = runtime.parallel_map(input, [&](std::size_t value) {
      gate(value);
      return value * 2;
    });
    REQUIRE(output.size() == input.size());
    for (std::size_t index = 0; index < input.size(); ++index) {
      REQUIRE(output[index] == input[index] * 2);
    }
  });

  require_bounded_bulk_operation([](afon::runtime& runtime,
                                    const std::vector<std::size_t>& input,
                                    auto&& gate) {
    runtime.parallel_for_each(input, [&](std::size_t value) { gate(value); });
  });
}

void validates_configuration_and_reports_dimensions() {
  require_throws<std::invalid_argument>(
      [] { afon::runtime invalid({.workers = 1, .queue_capacity = 0}); });

  afon::runtime runtime({.workers = 3, .queue_capacity = 17});
  REQUIRE(runtime.worker_count() == 3);
  REQUIRE(runtime.queue_capacity() == 17);
  runtime.shutdown(afon::shutdown_mode::drain);
}

void shutdown_from_worker_is_rejected() {
  afon::runtime runtime({.workers = 1, .queue_capacity = 2});
  auto result =
      runtime.submit([&] { runtime.shutdown(afon::shutdown_mode::drain); });

  require_throws<afon::shutdown_from_worker>([&] { result.get(); });
  runtime.shutdown(afon::shutdown_mode::drain);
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
      {"timed admission accepts capacity before deadline",
       timed_admission_accepts_capacity_before_deadline},
      {"timed admission expires without accepting work",
       timed_admission_expires_without_accepting_work},
      {"shutdown interrupts timed admission",
       shutdown_interrupts_timed_admission},
      {"timed nested submission executes inline",
       timed_nested_submission_executes_inline},
      {"absolute admission deadlines are enforced",
       absolute_admission_deadlines_are_enforced},
      {"reject policy precedes timed waiting",
       reject_policy_precedes_timed_waiting},
      {"cancel pending settles all futures", cancel_pending_settles_all_futures},
      {"drain finishes work and rejects new tasks",
       drain_finishes_work_and_rejects_new_tasks},
      {"nested submission avoids pool deadlock",
       nested_submission_executes_without_pool_deadlock},
      {"structured scope joins children", structured_scope_joins_children},
      {"scope failure cancels siblings", scope_failure_cancels_siblings},
      {"scope deadline requests stop", scope_deadline_requests_stop},
      {"scope deadline allows fast work", scope_deadline_allows_fast_work},
      {"expired scope deadline stops before body runs",
       expired_scope_deadline_stops_before_body_runs},
      {"scope deadline applies to uncooperative body work",
       scope_deadline_applies_to_uncooperative_body_work},
      {"scope deadline joins cancelled children",
       scope_deadline_joins_cancelled_children},
      {"child failure precedes scope deadline",
       child_failure_precedes_scope_deadline},
      {"body failure precedes child failure and scope deadline",
       body_failure_precedes_child_failure_and_scope_deadline},
      {"bulk operations preserve order and join",
       bulk_operations_preserve_order_and_join},
      {"runtime stats record high-water marks",
       runtime_stats_record_high_water_marks},
      {"bulk operations bound in-flight batches",
       bulk_operations_bound_in_flight_batches},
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
