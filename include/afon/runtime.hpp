#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <stop_token>
#include <type_traits>
#include <utility>
#include <vector>

namespace afon {

enum class admission_policy {
  block,
  reject,
};

enum class shutdown_mode {
  drain,
  cancel_pending,
};

struct runtime_options {
  std::size_t workers = 0;
  std::size_t queue_capacity = 1024;
  admission_policy admission = admission_policy::block;
};

struct runtime_stats {
  std::uint64_t accepted = 0;
  std::uint64_t completed = 0;
  std::uint64_t failed = 0;
  std::uint64_t cancelled = 0;
  std::size_t queued = 0;
  std::size_t active = 0;
  std::size_t peak_queued = 0;
  std::size_t peak_active = 0;
};

class runtime_stopped : public std::runtime_error {
 public:
  runtime_stopped() : std::runtime_error("afon runtime is stopped") {}
};

class overload_error : public std::runtime_error {
 public:
  overload_error() : std::runtime_error("afon queue is full") {}
};

class admission_timeout : public std::runtime_error {
 public:
  admission_timeout()
      : std::runtime_error("afon task admission timed out") {}
};

class task_cancelled : public std::runtime_error {
 public:
  task_cancelled() : std::runtime_error("afon task was cancelled") {}
};

class scope_closed : public std::logic_error {
 public:
  scope_closed() : std::logic_error("afon scope is closed") {}
};

class scope_deadline_exceeded : public std::runtime_error {
 public:
  scope_deadline_exceeded()
      : std::runtime_error("afon scope deadline expired") {}
};

class shutdown_from_worker : public std::logic_error {
 public:
  shutdown_from_worker()
      : std::logic_error(
            "afon runtime cannot be shut down from one of its workers") {}
};

namespace detail {

enum class task_outcome {
  completed,
  failed,
  cancelled,
};

using task_observer = std::function<void(task_outcome, std::exception_ptr)>;

template <bool AcceptsStopToken, class F, class... Args>
struct invocation_result_impl;

template <class F, class... Args>
struct invocation_result_impl<true, F, Args...> {
  using type = std::invoke_result_t<F&, std::stop_token, Args...>;
};

template <class F, class... Args>
struct invocation_result_impl<false, F, Args...> {
  using type = std::invoke_result_t<F&, Args...>;
};

template <class F, class... Args>
inline constexpr bool accepts_stop_token_v =
    std::is_invocable_v<F&, std::stop_token, Args...>;

template <class F, class... Args>
using invocation_result_t =
    typename invocation_result_impl<accepts_stop_token_v<F, Args...>, F, Args...>::type;

template <class F, class... Args>
decltype(auto) invoke_with_stop(F& function, std::stop_token stop,
                                Args&&... arguments) {
  if constexpr (accepts_stop_token_v<F, Args...>) {
    return std::invoke(function, stop, std::forward<Args>(arguments)...);
  } else {
    return std::invoke(function, std::forward<Args>(arguments)...);
  }
}

class task_base {
 public:
  virtual ~task_base() = default;

  virtual auto run(std::stop_token stop) noexcept -> task_outcome = 0;
  virtual auto cancel() noexcept -> task_outcome = 0;
};

template <class F, class R>
class task_model final : public task_base {
 public:
  template <class G>
  explicit task_model(G&& function, task_observer observer)
      : function_(std::forward<G>(function)), observer_(std::move(observer)) {}

  auto get_future() -> std::future<R> { return promise_.get_future(); }

  auto run(std::stop_token stop) noexcept -> task_outcome override {
    if (stop.stop_requested()) {
      return settle_cancelled();
    }

    try {
      if constexpr (std::is_void_v<R>) {
        invoke_with_stop(function_, stop);
        promise_.set_value();
      } else {
        promise_.set_value(invoke_with_stop(function_, stop));
      }

      notify(task_outcome::completed, nullptr);
      return task_outcome::completed;
    } catch (const task_cancelled&) {
      return settle_exception(task_outcome::cancelled, std::current_exception());
    } catch (...) {
      return settle_exception(task_outcome::failed, std::current_exception());
    }
  }

  auto cancel() noexcept -> task_outcome override { return settle_cancelled(); }

 private:
  auto settle_cancelled() noexcept -> task_outcome {
    return settle_exception(task_outcome::cancelled,
                            std::make_exception_ptr(task_cancelled{}));
  }

  auto settle_exception(task_outcome outcome, std::exception_ptr error) noexcept
      -> task_outcome {
    try {
      promise_.set_exception(error);
    } catch (...) {
      // The runtime owns each task exclusively, so this is only defensive.
    }

    notify(outcome, error);
    return outcome;
  }

  void notify(task_outcome outcome, std::exception_ptr error) noexcept {
    if (!observer_) {
      return;
    }

    try {
      observer_(outcome, std::move(error));
    } catch (...) {
      // Observers maintain bookkeeping and must not break worker threads.
    }
  }

  F function_;
  std::promise<R> promise_;
  task_observer observer_;
};

class scope_state {
 public:
  scope_state();
  ~scope_state();

  scope_state(const scope_state&) = delete;
  auto operator=(const scope_state&) -> scope_state& = delete;

  void begin_task();
  void abort_submission() noexcept;
  void finish(task_outcome outcome, std::exception_ptr error) noexcept;
  void request_stop() noexcept;
  void set_deadline(
      std::chrono::steady_clock::time_point deadline) noexcept;
  void expire_deadline() noexcept;
  [[nodiscard]] auto token() const noexcept -> std::stop_token;
  void close_and_wait();
  void close_and_wait_noexcept() noexcept;

 private:
  struct impl;
  std::unique_ptr<impl> impl_;
};

class scope_deadline {
 public:
  scope_deadline(std::shared_ptr<scope_state> state,
                 std::chrono::steady_clock::time_point deadline);
  ~scope_deadline();

  scope_deadline(const scope_deadline&) = delete;
  auto operator=(const scope_deadline&) -> scope_deadline& = delete;

 private:
  struct impl;
  std::unique_ptr<impl> impl_;
};

}  // namespace detail

class runtime;

class scope final {
 public:
  ~scope();

  scope(const scope&) = delete;
  auto operator=(const scope&) -> scope& = delete;

  template <class F>
  [[nodiscard]] auto spawn(F&& function);

  void request_stop() noexcept;
  [[nodiscard]] auto stop_token() const noexcept -> std::stop_token;

 private:
  friend class runtime;

  explicit scope(runtime& owner);
  void wait();
  void cancel_and_wait_noexcept() noexcept;

  runtime* owner_;
  std::shared_ptr<detail::scope_state> state_;
};

class runtime final {
 public:
  explicit runtime(runtime_options options = {});
  ~runtime();

  runtime(const runtime&) = delete;
  auto operator=(const runtime&) -> runtime& = delete;
  runtime(runtime&&) = delete;
  auto operator=(runtime&&) -> runtime& = delete;

  template <class F>
  [[nodiscard]] auto submit(F&& function);

  template <class F>
  [[nodiscard]] auto submit_for(std::chrono::steady_clock::duration timeout,
                                F&& function);

  template <class F>
  [[nodiscard]] auto submit_until(
      std::chrono::steady_clock::time_point deadline, F&& function);

  template <class F>
  decltype(auto) run(F&& body);

  template <class F>
  decltype(auto) run_until(std::chrono::steady_clock::time_point deadline,
                           F&& body);

  template <std::ranges::input_range Range, class Mapper>
  [[nodiscard]] auto parallel_map(Range&& input, Mapper&& mapper);

  template <std::ranges::input_range Range, class Function>
  void parallel_for_each(Range&& input, Function&& function);

  void shutdown(shutdown_mode mode = shutdown_mode::drain);

  [[nodiscard]] auto stats() const -> runtime_stats;
  [[nodiscard]] auto worker_count() const noexcept -> std::size_t;
  [[nodiscard]] auto queue_capacity() const noexcept -> std::size_t;

 private:
  friend class scope;

  struct impl;

  template <class F>
  [[nodiscard]] auto submit_task(F&& function, detail::task_observer observer);

  template <class F>
  [[nodiscard]] auto submit_task_until(
      std::chrono::steady_clock::time_point deadline, F&& function,
      detail::task_observer observer);

  template <class F, class EnqueueFunction>
  [[nodiscard]] auto submit_task_with(F&& function,
                                      detail::task_observer observer,
                                      EnqueueFunction&& enqueue_function);

  void enqueue(std::unique_ptr<detail::task_base> task);
  void enqueue_until(std::unique_ptr<detail::task_base> task,
                     std::chrono::steady_clock::time_point deadline);
  [[nodiscard]] auto bulk_window_size() const noexcept -> std::size_t;

  template <class F>
  decltype(auto) run_scope(scope& work, F&& body);

  std::unique_ptr<impl> impl_;
};

template <class F>
auto runtime::submit(F&& function) {
  return submit_task(std::forward<F>(function), {});
}

template <class F>
auto runtime::submit_task(F&& function, detail::task_observer observer) {
  return submit_task_with(
      std::forward<F>(function), std::move(observer),
      [this](std::unique_ptr<detail::task_base> task) {
        enqueue(std::move(task));
      });
}

template <class F>
auto runtime::submit_for(std::chrono::steady_clock::duration timeout,
                         F&& function) {
  const auto now = std::chrono::steady_clock::now();
  const auto remaining = std::chrono::steady_clock::time_point::max() - now;
  const auto deadline =
      timeout <= std::chrono::steady_clock::duration::zero()
          ? now
          : timeout >= remaining
                ? std::chrono::steady_clock::time_point::max()
                : now + timeout;
  return submit_until(deadline, std::forward<F>(function));
}

template <class F>
auto runtime::submit_until(std::chrono::steady_clock::time_point deadline,
                           F&& function) {
  return submit_task_until(deadline, std::forward<F>(function), {});
}

template <class F>
auto runtime::submit_task_until(std::chrono::steady_clock::time_point deadline,
                                F&& function,
                                detail::task_observer observer) {
  return submit_task_with(
      std::forward<F>(function), std::move(observer),
      [this, deadline](std::unique_ptr<detail::task_base> task) {
        enqueue_until(std::move(task), deadline);
      });
}

template <class F, class EnqueueFunction>
auto runtime::submit_task_with(F&& function, detail::task_observer observer,
                               EnqueueFunction&& enqueue_function) {
  using function_type = std::decay_t<F>;

  static_assert(std::is_move_constructible_v<function_type>,
                "submitted callables must be move constructible");
  static_assert(std::is_invocable_v<function_type&> ||
                    std::is_invocable_v<function_type&, std::stop_token>,
                "submitted callables must accept either no arguments or a stop_token");

  using result_type = detail::invocation_result_t<function_type>;
  static_assert(!std::is_reference_v<result_type>,
                "submitted callables must return void or an owned value");

  auto task = std::make_unique<detail::task_model<function_type, result_type>>(
      std::forward<F>(function), std::move(observer));
  auto result = task->get_future();
  std::invoke(std::forward<EnqueueFunction>(enqueue_function), std::move(task));
  return result;
}

template <class F>
auto scope::spawn(F&& function) {
  using function_type = std::decay_t<F>;

  static_assert(std::is_invocable_v<function_type&> ||
                    std::is_invocable_v<function_type&, std::stop_token>,
                "scoped callables must accept either no arguments or a stop_token");

  using result_type = detail::invocation_result_t<function_type>;
  static_assert(!std::is_reference_v<result_type>,
                "scoped callables must return void or an owned value");

  state_->begin_task();

  try {
    auto state = state_;
    auto wrapped = [state, function = function_type(std::forward<F>(function))](
                       std::stop_token runtime_stop) mutable -> result_type {
      auto propagate_stop = [state]() noexcept { state->request_stop(); };
      std::stop_callback<decltype(propagate_stop)> callback(runtime_stop,
                                                            std::move(propagate_stop));

      const auto group_stop = state->token();
      if (group_stop.stop_requested()) {
        throw task_cancelled{};
      }

      if constexpr (std::is_void_v<result_type>) {
        detail::invoke_with_stop(function, group_stop);
        return;
      } else {
        return detail::invoke_with_stop(function, group_stop);
      }
    };

    auto observer = [state](detail::task_outcome outcome,
                            std::exception_ptr error) noexcept {
      state->finish(outcome, std::move(error));
    };

    return owner_->submit_task(std::move(wrapped), std::move(observer));
  } catch (...) {
    state_->abort_submission();
    throw;
  }
}

template <class F>
decltype(auto) runtime::run(F&& body) {
  scope work(*this);
  return run_scope(work, std::forward<F>(body));
}

template <class F>
decltype(auto) runtime::run_until(
    std::chrono::steady_clock::time_point deadline, F&& body) {
  scope work(*this);
  detail::scope_deadline deadline_timer(work.state_, deadline);
  return run_scope(work, std::forward<F>(body));
}

template <class F>
decltype(auto) runtime::run_scope(scope& work, F&& body) {
  using body_type = std::decay_t<F>;
  static_assert(std::is_invocable_v<body_type&, scope&>,
                "scoped execution expects a callable accepting afon::scope&");

  using result_type = std::invoke_result_t<body_type&, scope&>;
  static_assert(!std::is_reference_v<result_type>,
                "scoped execution bodies must return void or an owned value");

  body_type callable(std::forward<F>(body));

  if constexpr (std::is_void_v<result_type>) {
    try {
      std::invoke(callable, work);
      work.wait();
      return;
    } catch (...) {
      work.request_stop();
      work.cancel_and_wait_noexcept();
      throw;
    }
  } else {
    try {
      result_type result = std::invoke(callable, work);
      work.wait();
      return result;
    } catch (...) {
      work.request_stop();
      work.cancel_and_wait_noexcept();
      throw;
    }
  }
}

template <std::ranges::input_range Range, class Mapper>
auto runtime::parallel_map(Range&& input, Mapper&& mapper) {
  using item_type = std::ranges::range_value_t<Range>;
  using mapper_type = std::decay_t<Mapper>;

  static_assert(std::is_copy_constructible_v<mapper_type>,
                "parallel_map requires a copy-constructible mapper");
  static_assert(std::is_invocable_v<mapper_type&, item_type&&> ||
                    std::is_invocable_v<mapper_type&, std::stop_token, item_type&&>,
                "parallel_map mapper must accept an item and optional stop_token");

  using result_type = detail::invocation_result_t<mapper_type, item_type&&>;
  static_assert(!std::is_void_v<result_type>,
                "use parallel_for_each for a void-returning operation");
  static_assert(!std::is_reference_v<result_type>,
                "parallel_map must produce owned values");

  mapper_type prototype(std::forward<Mapper>(mapper));

  return run([&](scope& work) {
    const auto window_size = bulk_window_size();
    std::vector<std::future<result_type>> futures;

    std::vector<result_type> results;
    if constexpr (std::ranges::sized_range<Range>) {
      const auto input_size =
          static_cast<std::size_t>(std::ranges::size(input));
      futures.reserve(std::min(window_size, input_size));
      results.reserve(input_size);
    }

    auto collect_batch = [&] {
      for (auto& future : futures) {
        results.push_back(future.get());
      }
      futures.clear();
    };

    for (auto&& source : input) {
      item_type item(std::forward<decltype(source)>(source));
      futures.push_back(work.spawn([function = prototype, value = std::move(item)](
                                       std::stop_token stop) mutable -> result_type {
        return detail::invoke_with_stop(function, stop, std::move(value));
      }));

      if (futures.size() == window_size) {
        collect_batch();
      }
    }

    collect_batch();
    return results;
  });
}

template <std::ranges::input_range Range, class Function>
void runtime::parallel_for_each(Range&& input, Function&& function) {
  using item_type = std::ranges::range_value_t<Range>;
  using function_type = std::decay_t<Function>;

  static_assert(std::is_copy_constructible_v<function_type>,
                "parallel_for_each requires a copy-constructible callable");
  static_assert(
      std::is_invocable_v<function_type&, item_type&&> ||
          std::is_invocable_v<function_type&, std::stop_token, item_type&&>,
      "parallel_for_each callable must accept an item and optional stop_token");

  using result_type = detail::invocation_result_t<function_type, item_type&&>;
  static_assert(std::is_void_v<result_type>,
                "parallel_for_each operations must return void");

  function_type prototype(std::forward<Function>(function));

  run([&](scope& work) {
    const auto window_size = bulk_window_size();
    std::vector<std::future<void>> futures;
    if constexpr (std::ranges::sized_range<Range>) {
      futures.reserve(std::min(
          window_size, static_cast<std::size_t>(std::ranges::size(input))));
    }

    auto join_batch = [&] {
      for (auto& future : futures) {
        future.get();
      }
      futures.clear();
    };

    for (auto&& source : input) {
      item_type item(std::forward<decltype(source)>(source));
      futures.push_back(work.spawn([operation = prototype, value = std::move(item)](
                                       std::stop_token stop) mutable {
        detail::invoke_with_stop(operation, stop, std::move(value));
      }));

      if (futures.size() == window_size) {
        join_batch();
      }
    }

    join_batch();
  });
}

}  // namespace afon
