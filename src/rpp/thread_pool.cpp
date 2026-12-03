#include "thread_pool.h"
#include "timer.h"
#include "debugging.h"

#include <cassert>
#include <csignal>
#include <cmath> // round
#include <new> // placement new
#include <system_error> // std::system_error
#if __APPLE__ || __linux__
# include <pthread.h>
#endif

#define POOL_TASK_DEBUG 0
#define POOL_TASK_RPPLOG 0

namespace rpp
{
    ///////////////////////////////////////////////////////////////////////////////

    static pool_trace_provider TraceProvider;

#if POOL_TASK_DEBUG
#  if POOL_TASK_RPPLOG
#    define TaskDebug(fmt, ...) LogWarning(fmt, ##__VA_ARGS__)
#    define UnhandledEx(fmt, ...) LogWarning(fmt, ##__VA_ARGS__)
#  else
#    define TaskDebug(fmt, ...) do { \
        fprintf(stdout, "%s $ " fmt "\n", \
            rpp::TimePoint::now().time_of_day().to_string().c_str(), ##__VA_ARGS__); \
    } while(0)
#    define UnhandledEx(fmt, ...) do { \
        fprintf(stdout, "pool_task::unhandled_exception $ " fmt "\n", ##__VA_ARGS__); \
        fflush(stderr); \
    } while(0)
#  endif
#  define InTaskDebug(...) __VA_ARGS__
#else
#  define TaskDebug(fmt, ...) do {} while(0) // do nothing
#  define UnhandledEx(fmt, ...) do {} while(0) // do nothing
#  define InTaskDebug(...)   // do nothing
#endif


    ///////////////////////////////////////////////////////////////////////////////

    const char* pool_task_handle::worker_name() const noexcept
    {
        if (auto strong = get())
            if (auto* w = strong->worker)
                return w->name;
        return "none";
    }

    wait_result pool_task_handle::wait(rpp::Duration timeout) const
    {
        std::exception_ptr err;
        wait_result result = wait(timeout, std::nothrow, &err);
        if (err) std::rethrow_exception(err);
        return result;
    }

    wait_result pool_task_handle::wait(rpp::Duration timeout,
                                       [[maybe_unused]] std::nothrow_t nothrow,
                                       std::exception_ptr* outErr) const noexcept
    {
        wait_result result = wait_result::finished;
        // A strong ref is needed here, otherwise the task could be destroyed
        // while we attempt to wait on it.
        if (auto strong = get())
        {
            // only a notified wait orders the read of `error` after the worker wrote it
            if (strong->finished.wait(timeout) == rpp::semaphore::timeout)
                result = wait_result::timeout;
            else if (outErr != nullptr && !*outErr)
                *outErr = strong->error;
        }
        return result;
    }

    wait_result pool_task_handle::wait() const
    {
        std::exception_ptr err;
        wait_result result = wait(std::nothrow, &err);
        if (err) std::rethrow_exception(err);
        return result;
    }

    wait_result pool_task_handle::wait([[maybe_unused]] std::nothrow_t nothrow,
                                       std::exception_ptr* outErr) const noexcept
    {
        wait_result result = wait_result::finished;
        if (auto strong = get())
        {
            strong->finished.wait();
            if (outErr != nullptr && !*outErr)
                *outErr = strong->error;
        }
        return result;
    }

    void pool_task_handle::wait_until_started() const noexcept
    {
        if (auto strong = get())
            strong->started.wait();
    }

    void pool_task_handle::signal_finish_and_cleanup() noexcept
    {
        if (auto strong = take()) // takes ownership and nulls this handle
        {
            strong->started.notify_all(); // a cancelled task never started, and its waiters wake here
            strong->finished.notify_all();
            // cleanup (decref) at the end of this scope:
        }
    }

    ///////////////////////////////////////////////////////////////////////////////

    pool_worker::pool_worker() = default;

    pool_worker::pool_worker(float max_idle_seconds)
        : max_idle_timeout(rpp::seconds_f(max_idle_seconds))
    {
    }

    pool_worker::~pool_worker() noexcept
    {
        { // only lock briefly and set the flag, then enter the kill wait
            auto lock = new_task_flag.spin_lock();
            destroying = true;
        }
        if (std::this_thread::get_id() == th.get_id()) // exit() on the runner thread, which cannot wait for itself
            th.detach();
        else
            kill(0/*0=no timeout*/);
    }

    void pool_worker::max_idle_time(float max_idle_seconds) noexcept
    {
        auto lock = new_task_flag.spin_lock();
        max_idle_timeout = rpp::seconds_f(max_idle_seconds);
    }

    bool pool_worker::run_range(int start, int end, const action<int, int>& newTask, pool_task_handle* out) noexcept
    {
        auto lock = new_task_flag.spin_lock();
        // we always need to double-check if a task is already running
        if (current_task.is_running())
        {
            TaskDebug("%s task already running", name);
            return false;
        }
        if (destroying)
        {
            TaskDebug("%s pool is beying destroyed", name);
            return false;
        }
        if (!start_thread())
            std::terminate(); // parallel_for has no future to take the error

        range_task  = newTask;
        range_start = start;
        range_end   = end;
        // >>> no `this` state modification after this point !!!
        set_current_task_and_unlock(lock, out);

        if (auto tracer = TraceProvider) // WARNING: this can be VERY slow
        {
            std::string trace = tracer(); // run the trace specifically in this scope and unlocked
            auto lock = new_task_flag.spin_lock();
            if (auto strong = current_task.get()) // in theory this could fail if task cancelled instantly due to shutdown
                strong->trace = std::move(trace);
        }
        return true;
    }

    // NOLINTBEGIN(clang-analyzer-cplusplus.Move)
    bool pool_worker::run_generic(task_delegate<void()>& newTask, pool_task_handle* out) noexcept
    {
        auto lock = new_task_flag.spin_lock();
        if (current_task.is_running())
        {
            TaskDebug("%s task already running", name);
            return false;
        }
        if (destroying)
        {
            TaskDebug("%s pool is beying destroyed", name);
            return false;
        }
        if (!start_thread())
            return false;

        generic_task = std::move(newTask);
        // >>> no `this` state modification after this point !!!
        set_current_task_and_unlock(lock, out);

        if (auto tracer = TraceProvider) // WARNING: this can be VERY slow
        {
            std::string trace = tracer(); // run the trace specifically in this scope and unlocked
            auto lock = new_task_flag.spin_lock();
            if (auto strong = current_task.get()) // in theory this could fail if task cancelled instantly due to shutdown
                strong->trace = std::move(trace);
        }
        return true;
    }
    // NOLINTEND(clang-analyzer-cplusplus.Move)

    bool pool_worker::start_thread() noexcept
    {
        if (!killed)
            return true;
        TaskDebug("%s resurrecting", name);
        (void)join_or_detach(wait_result::finished);
        try { th = std::thread{[this] { run(); }}; }
        catch (const std::system_error&) { return false; }
        killed = false;
        return true;
    }

    pool_task_handle pool_worker::running_task() const noexcept
    {
        auto lock = new_task_flag.spin_lock(); // same lifetime rule as running()
        if (!current_task.is_running())
            return pool_task_handle{nullptr};
        return current_task;
    }

    void pool_worker::set_current_task_and_unlock(lock_t& lock, pool_task_handle* out) noexcept
    {
        if (out)
        {
            auto task = pool_task_handle{this}; // refcount 1
            current_task = task;                // copy: refcount 2
            *out = std::move(task);             // move into caller, still refcount 2
        }
        else
        {
            current_task = pool_task_handle{this}; // move-assign, refcount stays 1
        }
        new_task_flag.notify_all(lock);

        if (lock.owns_lock())
            lock.unlock();
        // NOTE: after this unlock, another thread could start cancelling this task
    }

    wait_result pool_worker::kill(int timeoutMillis) noexcept
    {
        // a task cannot kill its own runner, which would wait for itself or detach under the destructor
        if (std::this_thread::get_id() == th.get_id())
            return wait_result::timeout;
        if (killed) {
            return join_or_detach(wait_result::finished);
        }

        // Take a strong ref to current_task while holding the lock,
        // so we can safely wait on it after releasing the lock
        pool_task_handle task_to_wait{nullptr};

        new_task_flag.notify_all([&] {
            TaskDebug("%s set killed", name);
            killed = true;
            task_to_wait = current_task; // copy the handle to wait on after we release the lock
        });

        // 0 waits without a timeout, because a detached runner would outlive this worker, see BUGS.md C39
        if (timeoutMillis <= 0) return join_or_detach(task_to_wait.wait(std::nothrow));
        wait_result result = task_to_wait.wait(rpp::millis(timeoutMillis), std::nothrow);
        return join_or_detach(result);
    }

    wait_result pool_worker::join_or_detach(wait_result result) noexcept
    {
        if (th.joinable())
        {
            // NOLINTBEGIN(bugprone-branch-clone)
            if (result == wait_result::timeout)
            {
                TaskDebug("%s detaching", name);
                th.detach();
            }
            // can't join if we're on the same thread as the task itself
            // (can happen during exit())
            else if (std::this_thread::get_id() == th.get_id())
            {
                TaskDebug("%s detaching in same thread", name);
                th.detach();
            }
            else // finished
            {
                TaskDebug("%s joining", name);
                InTaskDebug(rpp::Timer t);
                th.join();
            #if POOL_TASK_DEBUG
                double elapsed_ms = t.elapsed_millis();
                TaskDebug("%s joining took: %.3fms", name, elapsed_ms);
                if (elapsed_ms >= 2.0) LogError("%s joining took excessively long", name);
            #endif
            }
            // NOLINTEND(bugprone-branch-clone)
        }
        return result;
    }

    void pool_worker::run() noexcept
    {
        static std::atomic_int pool_task_id;
        int this_task_id = ++pool_task_id;
        snprintf(name, sizeof(name), "rpp_task_%d", this_task_id);
        set_this_thread_name(name);
        TaskDebug("%s thread start", name);

        rpp::task_delegate<void()> generic; // keep it top level to avoid errant dtors
        for (;;)
        {
            bool threw = false;
            try
            {
                // consume the Tasks atomically
                rpp::action<int, int> range;
                {
                    InTaskDebug(rpp::Timer t);
                    TaskDebug("%s wait_for_new_job", name);
                    auto lock = new_task_flag.spin_lock();
                    if (!wait_for_new_job(lock)) {
                        TaskDebug("%s wait_for_new_job stopped (%s)", name, killed ? "killed" : "timeout");
                        killed = true;
                        range_task = {}; // a task accepted before the kill never runs, so clear it and wake its waiters
                        generic = std::move(generic_task);
                        // its captures may lock this worker, and its unsignaled task keeps every submit out meanwhile
                        if (generic)
                        {
                            rpp::unlock_guard unlocked { lock };
                            generic.reset();
                        }
                        current_task.signal_finish_and_cleanup();
                        return;
                    }
                    TaskDebug("%s wait_for_new_job elapsed: %.3fms", name, t.elapsed_millis());
                    // copy the new task state
                    range = range_task;
                    range_task = {};
                    generic = std::move(generic_task); // this should swap()
                    if (auto strong = current_task.get())
                        strong->started.notify_all();
                }
                InTaskDebug(rpp::Timer task_timer);
                if (range)
                {
                    TaskDebug("%s (RANGE[%d,%d))", name, range_start, range_end);
                    range(range_start, range_end);
                    TaskDebug("%s (RANGE[%d,%d)) elapsed %.3fms",
                              name, range_start, range_end, task_timer.elapsed_millis());
                }
                else if (generic)
                {
                    TaskDebug("%s (GENERIC)", name);
                    generic(); // CAN throw!

                    // release functor immediately to reduce chance of a race condition
                    // after we signal_finished()
                    generic.reset();
                    TaskDebug("%s (GENERIC) elapsed %.3fms",
                              name, task_timer.elapsed_millis());
                }
                else
                {
                    TaskDebug("%s (empty_task)", name);
                }

                // non-exceptional cleanup path:
                {
                    auto lock = new_task_flag.spin_lock();
                    // WARNING: this is a critical section for thread-safety
                    //          any waiting future on another thread will resume after this statement
                    //          so any modification to the task state would cause a race
                    current_task.signal_finish_and_cleanup();
                }
            }
            // prevent failures that would terminate the thread
            // always manually reset the generic task before signal_finished() is called
            catch (const std::exception& e) { threw = true; generic.reset(); unhandled_exception(e.what()); }
            catch (const char* e)           { threw = true; generic.reset(); unhandled_exception(e);        }
            catch (...)                     { threw = true; generic.reset(); unhandled_exception("");       }
            // signal after the catch block, so __cxa_end_catch never frees the exception after the waiter woke, see BUGS.md C38
            if (threw) { auto lock = new_task_flag.spin_lock(); current_task.signal_finish_and_cleanup(); }
        }
    }

    void pool_worker::unhandled_exception(const char* what) noexcept
    {
        auto lock = new_task_flag.spin_lock();
        if (auto strong = current_task.get())
        {
        #if POOL_TASK_DEBUG
            if (strong->trace.empty())
                UnhandledEx("%s", what);
            else
                UnhandledEx("%s\nTask Start Trace:\n%s", what, strong->trace.c_str());
        #else
            (void)what;
        #endif // POOL_TASK_DEBUG
            strong->error = std::current_exception();
        }
    }

    bool pool_worker::wait_for_new_job(lock_t& lock) noexcept
    {
        for (;;) // loop until new job, or killed
        {
            // wait for new task flag before checking anything else
            if (max_idle_timeout.nsec > 0)
            {
                if (new_task_flag.wait(lock, max_idle_timeout) == rpp::semaphore::timeout)
                    return false; // timed out, we should kill the thread
            }
            else
            {
                // infinite wait for new task or kill signal
                new_task_flag.wait(lock);
            }

            // now that semaphore count is decremented, it's safe to check for killed
            // or current task
            if (killed || destroying)
                return false;
            if (current_task.is_running())
                return true;
        }
    }

    ///////////////////////////////////////////////////////////////////////////////

    thread_pool& thread_pool::global()
    {
        // never destroyed, because exit() would wait for a task which runs past the statics, see BUGS.md C40
        alignas(thread_pool) static unsigned char storage[sizeof(thread_pool)];
        static thread_pool* globalPool = new (storage) thread_pool{};
        return *globalPool;
    }

    void thread_pool::set_task_tracer(pool_trace_provider trace_provider)
    {
        rpp::lock_guard lock{ TasksMutex };
        TraceProvider = trace_provider;
    }

    thread_pool::thread_pool()
    {
        set_max_parallelism(num_physical_cores());
    }

    thread_pool::thread_pool(int max_parallelism)
    {
        set_max_parallelism(max_parallelism);
    }

    thread_pool::~thread_pool() noexcept
    {
        // the workers wait for their tasks after the unlock, because a running task may still call active_tasks()
        std::vector<worker_ptr> workers;
        {
            rpp::lock_guard lock{TasksMutex};
            workers.swap(Workers);
        }
        workers.clear();
    }
    
    void thread_pool::set_max_parallelism(int max_parallelism) noexcept
    {
        MaxParallelism = max_parallelism > 0 ? max_parallelism : 0;
    }
    
    void thread_pool::set_global_max_parallelism(int max_parallelism)
    {
        global().set_max_parallelism(max_parallelism);
    }

    int thread_pool::global_max_parallelism()
    {
        return (int)global().MaxParallelism;
    }

    int thread_pool::active_tasks() noexcept
    {
        rpp::lock_guard lock{TasksMutex};
        int active = 0;
        for (auto& task : Workers) 
            if (task->running()) ++active;
        return active;
    }

    wait_result thread_pool::wait_until_idle(rpp::Duration timeout) noexcept
    {
        rpp::TimePoint end = rpp::TimePoint::monotonic_now() + timeout;
        for (;;)
        {
            // snapshot one busy task, then wait on it with every pool lock released
            pool_task_handle busy { nullptr };
            bool parallel_for_active = false;
            {
                rpp::lock_guard lock{TasksMutex};
                for (worker_ptr& worker : Workers)
                {
                    pool_task_handle task = worker->running_task();
                    if (task.is_running())
                    {
                        busy = std::move(task);
                        break;
                    }
                }
                parallel_for_active = ParallelForTasks.load(std::memory_order_acquire) > 0;
            }
            if (!busy.is_running() && !parallel_for_active)
                return wait_result::finished;

            rpp::Duration remaining = end - rpp::TimePoint::monotonic_now();
            if (remaining <= rpp::Duration::zero())
                return wait_result::timeout;

            if (busy.is_running())
                (void)busy.wait(remaining, std::nothrow);
            else // parallel_for_active
                rpp::sleep_ms(1); // yield aggressively
        }
    }

    int thread_pool::idle_tasks() noexcept
    {
        rpp::lock_guard lock{TasksMutex};
        int idle = 0;
        for (auto& task : Workers)
            if (!task->running()) ++idle;
        return idle;
    }

    int thread_pool::total_tasks() const noexcept
    {
        return static_cast<int>(Workers.size());
    }

    int thread_pool::clear_idle_tasks() noexcept
    {
        rpp::lock_guard lock{TasksMutex};
        int cleared = 0;
        for (size_t i = 0; i < Workers.size();)
        {
            if (!Workers[i]->running())
            {
                swap(Workers[i], Workers.back()); // erase_swap_last pattern
                Workers.pop_back();
                ++cleared;
            }
            else ++i;
        }
        return cleared;
    }

    void thread_pool::max_task_idle_time(float max_idle_seconds) noexcept
    {
        rpp::lock_guard lock{TasksMutex};
        TaskMaxIdleTime = max_idle_seconds;
        for (auto& task : Workers)
            task->max_idle_time(TaskMaxIdleTime);
    }

    #define AssertTerminate(success, msg) \
        if (!(success)) { \
            LogError(msg); \
            std::terminate(); \
        }

    thread_pool::parallel_for_task
    thread_pool::start_range_task(int range_start, int range_end,
                                  const action<int, int>& range_task) noexcept
    {
        {
            rpp::lock_guard lock{TasksMutex};
            for (int i = (int)Workers.size() - 1; i >= 0; --i)
            {
                auto& worker_ref = Workers[i];
                pool_worker* worker = worker_ref.get();
                if (!worker->running())
                {
                    pool_task_handle existing{nullptr};
                    if (worker->run_range(range_start, range_end, range_task, &existing))
                    {
                        worker_ptr t = std::move(worker_ref);
                        Workers.erase(Workers.begin()+i);
                        return parallel_for_task{ std::move(t), std::move(existing) };
                    }
                    // else: race condition (someone else held pointer to the task and restarted it)
                }
            }
        }

        // in this case we don't need any locking, because the task is not added to Pool
        auto w = std::make_unique<pool_worker>(TaskMaxIdleTime);
        pool_task_handle new_task{nullptr};
        bool started = w->run_range(range_start, range_end, range_task, &new_task);
        AssertTerminate(started, "brand new pool_task->run_range() failed");
        return parallel_for_task{ std::move(w), std::move(new_task) };
    }

    thread_pool::parallel_for_params::parallel_for_params(int range, int max_range_size, int max_parallelism) noexcept
    {
        max_tasks = max_parallelism; // maximum number of Tasks to use, 0 disables parallelism
        if (max_range_size <= 0)
        {
            // not more Tasks than range size, range is guaranteed to be > 0
            min_tasks = range < max_tasks ? range/*cannot be neg/zero*/ : max_tasks/*can be zero*/;
            if (min_tasks < 1) min_tasks = 1; // avoid zero div
            // spread the range over all available cores, with last task getting the remainder
            // floor ensures we don't overshoot chunk size and end up with fewer tasks than min_tasks
            // ex 11 / 4 --> 11/4 --> 2  (gives 6 tasks, last task gets remainder)
            // ex 128 / 18 --> 128/18 --> 7  (gives 19 tasks, clamped to 18 by max_tasks)
            // ex 128 / 36 --> 128/36 --> 3  (gives 43 tasks, clamped to 36 by max_tasks)
            max_length = range / min_tasks;
            if (max_length < 1) max_length = 1;
        }
        else
        {
            // user specified minLength, ex: 1, 10, 10000, guaranteed positive
            max_length = max_range_size;
            // see how many Tasks would be needed to satisfy task length
            // eg 50 / 1 => 50;  50 / 10 => 5;  50 / 10000 => 0.0025
            min_tasks = (int)ceilf((float)range / float(max_length));
            // clamp Tasks to number of physical cores
            // eg 50 => 4; 5 => 4; 1 => 1
            min_tasks = max_tasks < min_tasks ? max_tasks : min_tasks;
        }
    }

    // the spawn loop and the reuse loop share the task array, so splitting them hides the lifetime
    // NOLINTNEXTLINE(readability-function-cognitive-complexity)
    void thread_pool::parallel_for(int range_start, int range_end, int max_range_size,
                                   const action<int, int>& range_task)
    {
        if (range_start >= range_end)
            return; // discard negative/zero ranges

        parallel_for_params p { /*range*/(range_end - range_start), max_range_size, (int)MaxParallelism };
        // either the range is too small OR maxRangeSize calculated effective Tasks as 1
        // OR the number of physical cores is simply 1
        if (p.min_tasks <= 1)
        {
            TaskDebug("parallel_for parallelism disabled");
            range_task(range_start, range_end);
            return;
        }

        // exchange and compare to try and start a new parallel for call,
        // forbidding any NESTED calls to parallel_for() until this one is finished
        int active_calls = ParallelForTasks.fetch_add(1, std::memory_order_acquire);
        if (active_calls > 0)
        {
            LogError("parallel_for %d active calls detected, rearchitect your tasks! (running sequentially)",
                     active_calls+1);
            try {
                range_task(range_start, range_end);
                ParallelForTasks.fetch_sub(1, std::memory_order_release);
            } catch (...) {
                ParallelForTasks.fetch_sub(1, std::memory_order_release);
                throw;
            }
            return;
        }

        auto* active = static_cast<parallel_for_task*>(
            alloca(unsigned(p.max_tasks) * sizeof(parallel_for_task))
        );

        std::exception_ptr err;
        int spawned = 0; // actual number of spawned Tasks
        int next_wait = 0;

        for (int start = range_start; start < range_end; start += p.max_length)
        {
            int end = start + p.max_length;
            if (end > range_end) end = range_end; // clamp the last task

            // we have enough tasks to choose from
            if (spawned < p.max_tasks)
            {
                // placement new on stack
                TaskDebug("parallel_for spawning %d < %d max_tasks", spawned, p.max_tasks);
                new (&active[spawned]) parallel_for_task{start_range_task(start, end, range_task)};
                ++spawned;
            }
            else
            {
                // we need to wait for an available task to solve the remainder
                // in most cases this will only be a single wait
                for (;; ++next_wait) // loop forever
                {
                    if (next_wait >= spawned) next_wait = 0;

                    auto& wait = active[next_wait];
                    TaskDebug("parallel_for check_free %s", wait.task.worker_name());
                    // this 1ms wait is necessary, however it slightly slows down the loop
                    // during high contention, so we don't burn CPU trying to get a task
                    auto result = wait.task.wait(rpp::Duration::from_millis(1), std::nothrow, &err);
                    if (result == wait_result::finished)
                    {
                        // try to run next range on the same worker that just finished
                        InTaskDebug(rpp::Timer try_run);
                        TaskDebug("parallel_for check_free try_run %s", wait.task.worker_name());
                        pool_task_handle task{nullptr};
                        if (wait.worker->run_range(start, end, range_task, &task))
                        {
                            wait.task = std::move(task);
                            TaskDebug("parallel_for wait_for_task try_run success %.3fms", try_run.elapsed_millis());
                            break; // great!
                        }
                        else
                        {
                            TaskDebug("parallel_for wait_for_task try_run failed");
                        }
                        // boo! race condition, try again
                    }
                }
            }
        }

        if (spawned > p.max_tasks)
            ThrowErr("BUG: parallel_for spawned:%d > max_tasks:%d", spawned, p.max_tasks);

        // wait on all the spawned tasks to finish
        TaskDebug("parallel_for waiting on %d tasks", spawned);
        InTaskDebug(rpp::Timer wait_on_all);
        for (int i = 0; i < spawned; ++i)
        {
            active[i].task.wait(std::nothrow, &err);
        }
        TaskDebug("parallel_for wait_on_all %.3fms", wait_on_all.elapsed_millis());

        // and finally throw them back into the pool
        {
            rpp::lock_guard lock{TasksMutex};
            for (int i = 0; i < spawned; ++i)
            {
                Workers.emplace_back(std::move(active[i].worker));
                active[i].~parallel_for_task(); // manually clean up since we used alloca
            }
        }

        // cleanup: decrement the active parallel for call count, allowing nested calls to run
        ParallelForTasks.fetch_sub(1, std::memory_order_release);
        if (err) std::rethrow_exception(err);
    }

    // NOLINTBEGIN(clang-analyzer-cplusplus.Move)
    pool_task_handle thread_pool::parallel_task(task_delegate<void()>&& generic_task) noexcept
    {
        pool_task_handle out{nullptr};
        bool started = start_generic_task(std::move(generic_task), &out);
        AssertTerminate(started, "parallel_task() could not start a thread");
        return out;
    }

    void thread_pool::parallel_task_detached(task_delegate<void()>&& generic_task) noexcept
    {
        bool started = start_generic_task(std::move(generic_task), nullptr);
        AssertTerminate(started, "parallel_task_detached() could not start a thread");
    }

    bool thread_pool::try_parallel_task_detached(task_delegate<void()>&& generic_task) noexcept
    {
        return start_generic_task(std::move(generic_task), nullptr);
    }

    bool thread_pool::start_generic_task(task_delegate<void()>&& generic_task, pool_task_handle* out) noexcept
    {
        task_delegate<void()> gen_task { std::move(generic_task) };
        { rpp::lock_guard lock{TasksMutex};
            for (worker_ptr& t : Workers)
            {
                pool_worker* worker = t.get();
                if (!worker->running())
                {
                    if (worker->run_generic(gen_task, out))
                        return true;
                }
            }
        }

        auto w = std::make_unique<pool_worker>(TaskMaxIdleTime);
        if (!w->run_generic(gen_task, out))
            return false;

        rpp::lock_guard lock{TasksMutex};
        Workers.emplace_back(std::move(w));
        return true;
    }
    // NOLINTEND(clang-analyzer-cplusplus.Move)
}
