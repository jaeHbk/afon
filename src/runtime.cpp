#include "afon/runtime.hpp"

#include <algorithm>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace {

thread_local const void* current_runtime = nullptr;

enum class lifecycle {
  running,
  draining,
  cancelling,
  stopped,
};

using deadline_key =
    std::pair<std::chrono::steady_clock::time_point, std::uint64_t>;

class deadline_scheduler {
 public:
  deadline_scheduler() : worker_([this] { run(); }) {}

  ~deadline_scheduler() {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
      ++revision_;
    }
    changed_.notify_all();
    worker_.join();
  }

  deadline_scheduler(const deadline_scheduler&) = delete;
  auto operator=(const deadline_scheduler&) -> deadline_scheduler& = delete;

  static auto instance() -> deadline_scheduler& {
    static deadline_scheduler scheduler;
    return scheduler;
  }

  [[nodiscard]] auto schedule(
      std::weak_ptr<afon::detail::scope_state> state,
      std::chrono::steady_clock::time_point deadline) -> deadline_key {
    std::lock_guard lock(mutex_);
    const deadline_key key{deadline, next_sequence_++};
    deadlines_.emplace(key, std::move(state));
    ++revision_;
    changed_.notify_all();
    return key;
  }

  void cancel(const deadline_key& key) noexcept {
    {
      std::lock_guard lock(mutex_);
      if (deadlines_.erase(key) == 0) {
        return;
      }
      ++revision_;
    }
    changed_.notify_all();
  }

 private:
  void run() noexcept {
    std::unique_lock lock(mutex_);

    while (!stopping_) {
      if (deadlines_.empty()) {
        changed_.wait(lock, [this] {
          return stopping_ || !deadlines_.empty();
        });
        continue;
      }

      const auto next_deadline = deadlines_.begin()->first.first;
      const auto observed_revision = revision_;
      const bool schedule_changed = changed_.wait_until(
          lock, next_deadline, [this, observed_revision] {
            return stopping_ || revision_ != observed_revision;
          });
      if (schedule_changed) {
        continue;
      }

      const auto now = std::chrono::steady_clock::now();
      std::vector<std::weak_ptr<afon::detail::scope_state>> expired;
      while (!deadlines_.empty() &&
             deadlines_.begin()->first.first <= now) {
        expired.push_back(std::move(deadlines_.begin()->second));
        deadlines_.erase(deadlines_.begin());
      }

      lock.unlock();
      for (auto& weak_state : expired) {
        if (auto state = weak_state.lock()) {
          state->expire_deadline();
        }
      }
      lock.lock();
    }
  }

  std::mutex mutex_;
  std::condition_variable changed_;
  std::map<deadline_key, std::weak_ptr<afon::detail::scope_state>> deadlines_;
  std::uint64_t next_sequence_ = 0;
  std::uint64_t revision_ = 0;
  bool stopping_ = false;
  std::thread worker_;
};

}  // namespace

namespace afon {

struct detail::scope_state::impl {
  mutable std::mutex mutex;
  std::condition_variable finished;
  std::size_t pending = 0;
  bool accepting = true;
  bool settled = false;
  bool deadline_expired = false;
  std::optional<std::chrono::steady_clock::time_point> deadline;
  std::stop_source stop_source;
  std::exception_ptr first_error;
  std::exception_ptr first_failure;
};

detail::scope_state::scope_state() : impl_(std::make_unique<impl>()) {}

detail::scope_state::~scope_state() = default;

void detail::scope_state::begin_task() {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->accepting) {
    throw scope_closed{};
  }
  ++impl_->pending;
}

void detail::scope_state::abort_submission() noexcept {
  {
    std::lock_guard lock(impl_->mutex);
    if (impl_->pending > 0) {
      --impl_->pending;
    }
  }
  impl_->finished.notify_all();
}

void detail::scope_state::finish(task_outcome outcome,
                                 std::exception_ptr error) noexcept {
  bool request_stop = false;

  {
    std::lock_guard lock(impl_->mutex);

    if (outcome == task_outcome::failed && !impl_->first_failure) {
      impl_->first_failure =
          error ? error : std::make_exception_ptr(task_cancelled{});
    }
    if (outcome != task_outcome::completed && !impl_->first_error) {
      impl_->first_error =
          error ? error : std::make_exception_ptr(task_cancelled{});
    }

    request_stop = outcome != task_outcome::completed;
    if (impl_->pending > 0) {
      --impl_->pending;
    }
  }

  if (request_stop) {
    impl_->stop_source.request_stop();
  }
  impl_->finished.notify_all();
}

void detail::scope_state::request_stop() noexcept { impl_->stop_source.request_stop(); }

void detail::scope_state::set_deadline(
    std::chrono::steady_clock::time_point deadline) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->deadline = deadline;
}

void detail::scope_state::expire_deadline() noexcept {
  bool request_stop = false;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->settled && !impl_->deadline_expired) {
      impl_->deadline_expired = true;
      request_stop = true;
    }
  }

  if (request_stop) {
    impl_->stop_source.request_stop();
  }
}

auto detail::scope_state::token() const noexcept -> std::stop_token {
  return impl_->stop_source.get_token();
}

void detail::scope_state::close_and_wait() {
  std::exception_ptr error;
  bool deadline_expired = false;

  {
    std::unique_lock lock(impl_->mutex);
    impl_->accepting = false;
    impl_->finished.wait(lock, [this] { return impl_->pending == 0; });
    if (!impl_->deadline_expired && impl_->deadline &&
        std::chrono::steady_clock::now() >= *impl_->deadline) {
      impl_->deadline_expired = true;
    }
    impl_->settled = true;
    deadline_expired = impl_->deadline_expired;
    error = deadline_expired && impl_->first_failure
                ? impl_->first_failure
                : impl_->first_error;
  }

  if (deadline_expired && !error) {
    throw scope_deadline_exceeded{};
  }
  if (deadline_expired && error) {
    try {
      std::rethrow_exception(error);
    } catch (const task_cancelled&) {
      throw scope_deadline_exceeded{};
    }
  }
  if (error) {
    std::rethrow_exception(error);
  }
}

void detail::scope_state::close_and_wait_noexcept() noexcept {
  try {
    close_and_wait();
  } catch (...) {
  }
}

struct detail::scope_deadline::impl {
  impl(std::shared_ptr<scope_state> requested_state,
       std::chrono::steady_clock::time_point deadline)
      : state(std::move(requested_state)) {
    state->set_deadline(deadline);
    if (std::chrono::steady_clock::now() >= deadline) {
      state->expire_deadline();
      return;
    }

    scheduler = &deadline_scheduler::instance();
    ticket = scheduler->schedule(state, deadline);
  }

  ~impl() {
    if (ticket) {
      scheduler->cancel(*ticket);
    }
  }

  std::shared_ptr<scope_state> state;
  deadline_scheduler* scheduler = nullptr;
  std::optional<deadline_key> ticket;
};

detail::scope_deadline::scope_deadline(
    std::shared_ptr<scope_state> state,
    std::chrono::steady_clock::time_point deadline)
    : impl_(std::make_unique<impl>(std::move(state), deadline)) {}

detail::scope_deadline::~scope_deadline() = default;

struct runtime::impl {
  explicit impl(runtime_options requested)
      : options(requested), workers_count(resolve_worker_count(requested.workers)) {
    if (options.queue_capacity == 0) {
      throw std::invalid_argument("afon queue_capacity must be greater than zero");
    }

    start_workers();
  }

  ~impl() {
    if (state != lifecycle::stopped) {
      try {
        shutdown(shutdown_mode::cancel_pending);
      } catch (...) {
        std::terminate();
      }
    }
  }

  static auto resolve_worker_count(std::size_t requested) noexcept -> std::size_t {
    if (requested != 0) {
      return requested;
    }

    return std::max<std::size_t>(1, std::thread::hardware_concurrency());
  }

  void start_workers() {
    workers.reserve(workers_count);

    try {
      for (std::size_t index = 0; index < workers_count; ++index) {
        workers.emplace_back([this] { worker_loop(); });
      }
    } catch (...) {
      {
        std::lock_guard lock(mutex);
        state = lifecycle::cancelling;
      }
      stop_source.request_stop();
      work_available.notify_all();

      for (auto& worker : workers) {
        if (worker.joinable()) {
          worker.join();
        }
      }
      state = lifecycle::stopped;
      throw;
    }
  }

  void enqueue(std::unique_ptr<detail::task_base> task) {
    enqueue_impl(std::move(task), nullptr);
  }

  void enqueue_until(std::unique_ptr<detail::task_base> task,
                     std::chrono::steady_clock::time_point deadline) {
    enqueue_impl(std::move(task), &deadline);
  }

  void enqueue_impl(
      std::unique_ptr<detail::task_base> task,
      const std::chrono::steady_clock::time_point* admission_deadline) {
    bool execute_inline = false;

    {
      std::unique_lock lock(mutex);
      ensure_running();

      if (current_runtime == this) {
        ++accepted;
        ++active;
        peak_active = std::max(peak_active, active);
        execute_inline = true;
      } else {
        if (options.admission == admission_policy::reject &&
            queue.size() >= options.queue_capacity) {
          throw overload_error{};
        }

        if (admission_deadline != nullptr &&
            std::chrono::steady_clock::now() >= *admission_deadline) {
          throw admission_timeout{};
        }

        const auto has_capacity_or_stopped = [this] {
          return state != lifecycle::running ||
                 queue.size() < options.queue_capacity;
        };

        if (admission_deadline == nullptr) {
          space_available.wait(lock, has_capacity_or_stopped);
        } else {
          space_available.wait_until(lock, *admission_deadline,
                                     has_capacity_or_stopped);
        }
        ensure_running();

        if (admission_deadline != nullptr &&
            std::chrono::steady_clock::now() >= *admission_deadline) {
          throw admission_timeout{};
        }

        ++accepted;
        queue.push_back(std::move(task));
        peak_queued = std::max(peak_queued, queue.size());
      }
    }

    if (execute_inline) {
      finish_active(task->run(stop_source.get_token()));
    } else {
      work_available.notify_one();
    }
  }

  void ensure_running() const {
    if (state != lifecycle::running) {
      throw runtime_stopped{};
    }
  }

  void worker_loop() noexcept {
    current_runtime = this;

    while (true) {
      std::unique_ptr<detail::task_base> task;

      {
        std::unique_lock lock(mutex);
        work_available.wait(
            lock, [this] { return state != lifecycle::running || !queue.empty(); });

        if (queue.empty()) {
          break;
        }

        task = std::move(queue.front());
        queue.pop_front();
        ++active;
        peak_active = std::max(peak_active, active);
      }

      space_available.notify_one();
      finish_active(task->run(stop_source.get_token()));
    }

    current_runtime = nullptr;
  }

  void finish_active(detail::task_outcome outcome) noexcept {
    {
      std::lock_guard lock(mutex);
      if (active > 0) {
        --active;
      }

      switch (outcome) {
        case detail::task_outcome::completed:
          ++completed;
          break;
        case detail::task_outcome::failed:
          ++failed;
          break;
        case detail::task_outcome::cancelled:
          ++cancelled;
          break;
      }
    }

    work_finished.notify_all();
  }

  void shutdown(shutdown_mode mode) {
    if (current_runtime == this) {
      throw shutdown_from_worker{};
    }

    std::unique_lock shutdown_lock(shutdown_mutex);
    std::deque<std::unique_ptr<detail::task_base>> pending;
    bool request_stop = false;

    {
      std::lock_guard lock(mutex);

      if (state == lifecycle::stopped) {
        return;
      }

      if (state == lifecycle::running) {
        state =
            mode == shutdown_mode::drain ? lifecycle::draining : lifecycle::cancelling;
      } else if (state == lifecycle::draining &&
                 mode == shutdown_mode::cancel_pending) {
        state = lifecycle::cancelling;
      }

      if (state == lifecycle::cancelling) {
        request_stop = true;
        pending.swap(queue);
      }
    }

    if (request_stop) {
      stop_source.request_stop();
    }

    for (auto& task : pending) {
      task->cancel();
      std::lock_guard lock(mutex);
      ++cancelled;
    }

    space_available.notify_all();
    work_available.notify_all();

    for (auto& worker : workers) {
      if (worker.joinable()) {
        worker.join();
      }
    }

    {
      std::lock_guard lock(mutex);
      state = lifecycle::stopped;
    }

    space_available.notify_all();
    work_finished.notify_all();
  }

  auto snapshot() const -> runtime_stats {
    std::lock_guard lock(mutex);
    return runtime_stats{
        .accepted = accepted,
        .completed = completed,
        .failed = failed,
        .cancelled = cancelled,
        .queued = queue.size(),
        .active = active,
        .peak_queued = peak_queued,
        .peak_active = peak_active,
    };
  }

  runtime_options options;
  std::size_t workers_count;

  mutable std::mutex mutex;
  std::condition_variable work_available;
  std::condition_variable space_available;
  std::condition_variable work_finished;
  std::deque<std::unique_ptr<detail::task_base>> queue;
  lifecycle state = lifecycle::running;
  std::stop_source stop_source;
  std::vector<std::thread> workers;

  std::uint64_t accepted = 0;
  std::uint64_t completed = 0;
  std::uint64_t failed = 0;
  std::uint64_t cancelled = 0;
  std::size_t active = 0;
  std::size_t peak_queued = 0;
  std::size_t peak_active = 0;

  std::mutex shutdown_mutex;
};

scope::scope(runtime& owner)
    : owner_(&owner), state_(std::make_shared<detail::scope_state>()) {}

scope::~scope() { state_->close_and_wait_noexcept(); }

void scope::request_stop() noexcept { state_->request_stop(); }

auto scope::stop_token() const noexcept -> std::stop_token { return state_->token(); }

void scope::wait() { state_->close_and_wait(); }

void scope::cancel_and_wait_noexcept() noexcept {
  state_->request_stop();
  state_->close_and_wait_noexcept();
}

runtime::runtime(runtime_options options) : impl_(std::make_unique<impl>(options)) {}

runtime::~runtime() {
  try {
    impl_->shutdown(shutdown_mode::cancel_pending);
  } catch (...) {
    std::terminate();
  }
}

void runtime::enqueue(std::unique_ptr<detail::task_base> task) {
  impl_->enqueue(std::move(task));
}

void runtime::enqueue_until(
    std::unique_ptr<detail::task_base> task,
    std::chrono::steady_clock::time_point deadline) {
  impl_->enqueue_until(std::move(task), deadline);
}

auto runtime::bulk_window_size() const noexcept -> std::size_t {
  const auto workers = worker_count();
  const auto capacity = queue_capacity();
  if (capacity > std::numeric_limits<std::size_t>::max() - workers) {
    return std::numeric_limits<std::size_t>::max();
  }
  return workers + capacity;
}

void runtime::shutdown(shutdown_mode mode) { impl_->shutdown(mode); }

auto runtime::stats() const -> runtime_stats { return impl_->snapshot(); }

auto runtime::worker_count() const noexcept -> std::size_t {
  return impl_->workers_count;
}

auto runtime::queue_capacity() const noexcept -> std::size_t {
  return impl_->options.queue_capacity;
}

}  // namespace afon
