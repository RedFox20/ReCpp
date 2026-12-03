#include <rpp/tests.h>
#include "parallel_threads.h"
#include <rpp/thread_pool.h>
#include <rpp/async.h>
#include <rpp/semaphore.h>
#include <rpp/timer.h> // performance measurement
#include <rpp/threads.h> // thread naming
#include <rpp/paths.h> // rpp::module_path
#include <rpp/strview.h> // rpp::strview
#include <rpp/scope_guard.h> // scope_guard
#include <atomic>
#include <cstdlib> // std::exit
#include <memory> // shared_ptr
#include <string> // std::string
#include <thread>  // hardware_concurrency
#include <unordered_set>
#include <vector> // std::vector
#if _MSC_VER
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN 1
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX 1
    #endif
    #include <windows.h> // CreateProcessA
#elif !__EMSCRIPTEN__
    #include <cerrno> // errno, ENOEXEC
    #include <sys/wait.h> // waitpid
    #include <unistd.h> // fork, execle, alarm
    extern char** environ; // NOLINT(readability-redundant-declaration) macOS does not declare it in unistd.h
#endif
#if __linux__
    #include <sys/resource.h> // setrlimit, RLIMIT_NPROC
#endif
#if __APPLE__
    #include <TargetConditionals.h> // TARGET_OS_IPHONE
#endif
using namespace rpp;

namespace rpp
{
    inline rpp::string_buffer& operator<<(rpp::string_buffer& sb, rpp::wait_result wr)
    {
        sb << (wr == wait_result::finished ? "finished" : "timeout");
        return sb;
    }
}

namespace
{
    // Gates shared with the worker so the tests can inspect future readiness while task
    // cleanup is deliberately suspended.
    struct worker_cleanup_state
    {
        static constexpr int MARKER = 0xC1EA;
        static constexpr int RESULT = 4242;
        static constexpr rpp::Duration TIMEOUT = rpp::seconds(1);

        std::atomic_int marker { 0 };
        rpp::semaphore cleanup_started;
        rpp::semaphore allow_cleanup;
        rpp::semaphore cleanup_finished;
    };

    // @tparam R return type of the task, so the void and non-void rpp::async paths
    //         can be exercised by the same marker.
    template<class R = void>
    struct worker_cleanup_marker_task
    {
        std::shared_ptr<worker_cleanup_state> state;
        bool should_throw = false;
        bool owns_cleanup = true;
        bool has_run = false;

        explicit worker_cleanup_marker_task(std::shared_ptr<worker_cleanup_state> state,
                                            bool should_throw = false) noexcept
            : state{std::move(state)}, should_throw{should_throw}
        {
        }

        worker_cleanup_marker_task(const worker_cleanup_marker_task&) = delete;
        worker_cleanup_marker_task& operator=(const worker_cleanup_marker_task&) = delete;
        worker_cleanup_marker_task& operator=(worker_cleanup_marker_task&&) = delete;

        // The source must keep sharing the state after the move to expose delayed cleanup.
        worker_cleanup_marker_task(worker_cleanup_marker_task&& other) noexcept
            : state{other.state} // NOLINT(performance-move-constructor-init)
            , should_throw{other.should_throw}
            , owns_cleanup{other.owns_cleanup && !other.has_run}
            , has_run{other.has_run}
        {
            // Before execution, moves transfer cleanup ownership normally. A move AFTER the
            // task ran deliberately leaves ownership behind, which is what catches a cleanup
            // that only destroys a moved-to temporary and leaves the original husk alive.
            if (owns_cleanup)
                other.owns_cleanup = false;
        // the analyzer cannot follow the promise state across this deliberate half-move
        } // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks)

        ~worker_cleanup_marker_task() noexcept
        {
            if (!owns_cleanup)
                return;
            state->cleanup_started.notify();
            // bounded: an aborted test must never strand this pool worker forever
            (void)state->allow_cleanup.wait(worker_cleanup_state::TIMEOUT);
            state->marker.store(worker_cleanup_state::MARKER, std::memory_order_release);
            state->cleanup_finished.notify();
        }

        R operator()()
        {
            has_run = true;
            if (should_throw)
                throw std::runtime_error("task failed");
            if constexpr (!std::is_void_v<R>)
                return R(worker_cleanup_state::RESULT);
        }
    };

    // Copying into the promise succeeds, but moving the result out of the future throws.
    struct throwing_move_result
    {
        throwing_move_result() = default;
        throwing_move_result(const throwing_move_result&) = default;
        throwing_move_result& operator=(const throwing_move_result&) = default;
        throwing_move_result& operator=(throwing_move_result&&) = default;
        // This type exists to verify that a result move can fail.
        // NOLINTNEXTLINE(performance-noexcept-move-constructor)
        [[noreturn]] throwing_move_result(throwing_move_result&& other)
        {
            (void)other;
            throw std::runtime_error("move ctor failed");
        }
    };

    struct copy_throws_move_succeeds_result
    {
        int value = worker_cleanup_state::RESULT;

        explicit copy_throws_move_succeeds_result(int initial_value) noexcept
            : value{initial_value}
        {
        }
        copy_throws_move_succeeds_result(const copy_throws_move_succeeds_result& other)
        {
            (void)other;
            throw std::runtime_error("copy ctor failed");
        }
        // A potentially throwing move must still be preferred over the failing copy.
        // NOLINTNEXTLINE(performance-noexcept-move-constructor)
        copy_throws_move_succeeds_result(copy_throws_move_succeeds_result&& other) noexcept(false)
            : value{other.value}
        {
        }
    };
}


TestImpl(test_threadpool)
{
    TestInit(test_threadpool)
    {
        print_info("global_max_parallelism: %d\n", thread_pool::global_max_parallelism());
    }

    TestCleanup()
    {
        // wait the pool out before reporting, so a task that is merely slow is not called dangling
        if (thread_pool::global().wait_until_idle(rpp::seconds(1)) == wait_result::timeout)
            print_error("Dangling tasks detected: %d\n", thread_pool::global().active_tasks());
        thread_pool::global().clear_idle_tasks();
    }

    TestCaseSetup()
    {
        // reset to default
        thread_pool::set_global_max_parallelism(num_physical_cores());
    }

    static int count_parallel_for_thread_ids(int numIterations)
    {
        rpp::mutex m;
        std::unordered_set<rpp::uint64> ids;
        parallel_for(0, numIterations, 0, [&](int start, int end)
        {
            (void)start; (void)end;
            rpp::sleep_ms(1);
            { rpp::lock_guard lock{m};
                ids.insert(rpp::get_thread_id());
            }
        });
        rpp::lock_guard lock{m};
        return (int)ids.size();
    }

#if !__EMSCRIPTEN__ // no pthread_getname_np
    TestCase(basic_thread_utils)
    {
        rpp::set_this_thread_name("TestThread");
        print_info("Current thread name: '%s' (expected: 'TestThread')\n", rpp::get_this_thread_name().c_str());
        AssertThat(rpp::get_this_thread_name(), "TestThread");

        rpp::set_this_thread_name("AnotherName");
        print_info("Current thread name: '%s' (expected: 'AnotherName')\n", rpp::get_this_thread_name().c_str());
        AssertThat(rpp::get_this_thread_name(), "AnotherName");
    }
#endif

    // A container caps CPU with a cgroup quota or an affinity mask, and hardware_concurrency()
    // sees neither. Runs on every platform, because the cap is simply absent on most.
    TestCase(num_physical_cores_respects_a_container_cap)
    {
        const int cores = rpp::num_physical_cores();
        print_info("num_physical_cores: %d, hardware_concurrency: %u\n",
                   cores, std::thread::hardware_concurrency());
        AssertGreaterOrEqual(cores, 1);
        AssertLessOrEqual(cores, (int)std::thread::hardware_concurrency());
    }

    TestCase(parallel_for_should_not_exceed_max_parallelism)
    {
        AssertThat(count_parallel_for_thread_ids(1), 1);
        AssertThat(count_parallel_for_thread_ids(128),
                   thread_pool::global_max_parallelism());
    }

    TestCase(generic_task)
    {
        semaphore sync;
        std::string s = "Data";
        rpp::task_delegate<void()> fun = [x=s, &s, &sync]()
        {
            //printf("generic_task: %s\n", x.c_str());
            s = "completed";
            sync.notify();
        };
        parallel_task([f=std::move(fun)]()
        {
            f();
        });

        sync.wait();
        AssertThat(s, "completed");
    }

    TestCase(parallel_for_max_range_size)
    {
        constexpr int len = 32;
        thread_pool pool{/*max_parallelism*/4};
        rpp::Timer t;
        for (int range_size : { 8, 2, 1 })
        {
            // a worker assertion cannot fail the case, so the callbacks count and the case thread asserts
            std::atomic_int chunks { 0 }, wrong_sizes { 0 };
            std::atomic<uint64_t> visited { 0 };
            pool.parallel_for(0, len, range_size, [&](int start, int end) {
                ++chunks;
                if (end - start != range_size) ++wrong_sizes;
                for (int i = start; i < end; ++i) visited |= 1ull << i;
            });
            AssertThat(chunks.load(), len / range_size);
            AssertThat(wrong_sizes.load(), 0);
            AssertThat(visited.load(), (1ull << len) - 1);
        }
        AssertLessOrEqual(t.elapsed(), 0.2);
    }

    TestCase(parallel_for_max_range_size_unaligned)
    {
        auto numbers = std::vector<int>(17);
        int* ptr = numbers.data();
        int  len = (int)numbers.size();
        for (int i = 0; i < len; ++i)
            ptr[i] = i;
        
        thread_pool pool{/*max_parallelism*/4};
        rpp::Timer t;

        // [0,8); [8,16); [16,17)
        pool.parallel_for(0, len, 8, [&](int start, int end) {
            if      (start == 0)  { AssertThat(end-start, 8); AssertThat(end, 8); }
            else if (start == 8)  { AssertThat(end-start, 8); AssertThat(end, 16); }
            else if (start == 16) { AssertThat(end-start, 1); AssertThat(end, 17); }
            else AssertMsg(false, "invalid parallel_for range: [%d, %d)", start, end);
        });

        double elapsed = t.elapsed();
        AssertLessOrEqual(elapsed, 0.06);

        AssertEqual(pool.idle_tasks(), 3);
    }

    TestCase(parallel_for_performance)
    {
    #if YOCTO_LINUX || MIPS || RPP_ANDROID
        constexpr int COUNT = 81'234'567 / 10;
        constexpr int64 EXPECTED_SUM = 32995264630240LL;
    #else
        constexpr int COUNT = 81'234'567 / 10;
        constexpr int64 EXPECTED_SUM = 32995264630240LL;
    #endif

        auto numbers = std::vector<int>(COUNT);
        int* ptr = numbers.data();
        int len = (int)numbers.size();

        // Continuous Integration machines are virtualized,
        // so the parallelism are shared between VM's which can lead to invalid test results
        // Attempt to detect this and limit the number of tasks
        const int default_parallelism = rpp::num_physical_cores();
        thread_pool::set_global_max_parallelism(default_parallelism);
        if (default_parallelism > 8)
        {
            print_info("Limiting Max Parallelism to 8\n");
            thread_pool::set_global_max_parallelism(8);
        }

        print_info("PFOR pre-validation loop\n");
        parallel_for(0, len, 0, [&](int start, int end) {
            for (int i = start; i < end; ++i)
                ptr[i] = i;
        });

        print_info("PFOR validation loop\n");
        rpp::Timer t0;
        for (int i = 0; i < len; ++i) {
            AssertThat(ptr[i], i);
        }
        print_info("PFOR validation elapsed: %.3fms\n", t0.elapsed_millis());
        //#pragma loop(hint_parallel(0))
        //for (int i = 0; i < len; ++i)
        //    ptr[i] = rand() % 32768;
        //concurrency::parallel_for(0, len, [&](int index) {
        //    ptr[index] = index;
        //});

        print_info("PFOR perf loop\n");
        Timer timer1;

        std::atomic_int64_t sum { 0 };
        parallel_for(0, len, 0, [&](int start, int end) {
            int64 isum = 0;
            for (int i = start; i < end; ++i)
                isum += ptr[i];
            sum += isum; // only touch atomic int once
        });
        //#pragma loop(hint_parallel(0))
        //for (int i = 0; i < len; ++i)
        //    sum += ptr[i];
        //concurrency::parallel_for(size_t(0), numbers.size(), [&](int index) {
        //    sum += ptr[index];
        //});
        double parallel_elapsed = timer1.elapsed();
        print_info("ParallelFor  elapsed: %.4fs  result: %lld\n", parallel_elapsed, (int64)sum);
        AssertThat((int64)sum, EXPECTED_SUM);

        Timer timer2;
        int64 sum2 = 0;
        for (int i = 0; i < len; ++i)
            sum2 += ptr[i];
        double serial_elapsed = timer2.elapsed();

        print_info("Singlethread elapsed: %.4fs  result: %lld\n", serial_elapsed, sum2);
        AssertThat(sum2, EXPECTED_SUM);

        const int parallelism = thread_pool::global_max_parallelism();
        print_info("Test System # Max Parallelism: %d\n", parallelism);
        if (parallelism == 1)
        {
            // System has no parallelism at all, so there is going to be significant overhead!
            AssertLessOrEqual(parallel_elapsed, serial_elapsed+0.06);
        }
        else if (parallelism <= 2)
        {
            // a low-parallelism system keeps the overhead small, but a sanitizer instruments
            // every access and outgrows this budget, so the bound does not run there
            #if !RPP_SANITIZERS
                AssertLessOrEqual(parallel_elapsed, serial_elapsed+0.005);
            #endif
        }
        else
        {
            // no point running this under ASAN/TSAN/UBSAN or wasm workers, it will most likely always fail
            #if !RPP_SANITIZERS && !__EMSCRIPTEN__
                // num_physical_cores() reports the host cores, not the cores a container gets,
                // so the pool oversubscribes and parallel_for loses to serial. See issue #60.
                if (!is_ci_machine())
                    AssertLessOrEqual(parallel_elapsed, serial_elapsed + 0.001);
                else
                    print_info("CI machine: skipped the parallel-against-serial bound\n");
            #endif
        }

        print_info("Global Thread Pool idle tasks: %d\n", thread_pool::global().idle_tasks());
        print_info("Global Thread Pool active tasks: %d\n", thread_pool::global().active_tasks());
        thread_pool::set_global_max_parallelism(default_parallelism);
    }

    TestCase(parallel_foreach)
    {
        auto numbers = std::vector<int>(1337);
        parallel_foreach(numbers, [](int& n) {
            n = 1;
        });

        int checksum = 0;
        for (int i : numbers) checksum += i;
        AssertThat(checksum, 1337);
    }

    TestCaseExpectedEx(parallel_task_exception, std::logic_error)
    {
        int times_launched = 0; // this makes sure the threadpool loop doesn't retrigger our task
        auto task = rpp::parallel_task([&]() {
            AssertThat(times_launched, 0);
            ++times_launched;
            throw std::logic_error("aaargh!");
        });
        task.wait(); // @note this should rethrow
    }

    TestCase(parallel_task_reentrance)
    {
        int times_launched = 0;
        auto task = rpp::parallel_task([&] {
            ++times_launched;
            rpp::sleep_ms(5);
        });
        task.wait();
        AssertThat(times_launched, 1);

        task = rpp::parallel_task([&] {
            ++times_launched;
            rpp::sleep_ms(5);
        });
        task.wait();
        AssertThat(times_launched, 2);
    }

    // a running task wakes the waiter, and so does a task which a kill cancels before it starts
    TestCase(wait_until_started_returns_for_a_running_or_a_cancelled_task)
    {
        rpp::semaphore_once_flag release;
        rpp::pool_task_handle running = rpp::parallel_task([&] { release.wait(); });
        running.wait_until_started();
        AssertTrue(running.is_running());
        release.notify();
        running.wait();

        rpp::pool_task_handle cancelled { nullptr };
        {
            rpp::pool_worker worker;
            rpp::task_delegate<void()> task = [] {};
            AssertTrue(worker.run_generic(task, &cancelled));
        }
        cancelled.wait_until_started();
        AssertTrue(cancelled.is_finished());
        rpp::pool_task_handle{nullptr}.wait_until_started();
    }

    // a detached worker would run its task on the freed pool, see BUGS.md C39
    TestCase(pool_destructor_waits_for_the_running_task)
    {
        rpp::semaphore_once_flag release;
        std::atomic_bool finished { false };
        std::thread releaser;
        {
            rpp::thread_pool pool { 1 };
            rpp::pool_task_handle task = pool.parallel_task([&] {
                release.wait();
                finished = true;
            });
            task.wait_until_started();
            releaser = std::thread{[&] {
                rpp::sleep_ms(5);
                release.notify();
            }};
        } // the destructor starts before the releaser wakes
        AssertTrue(finished);
        releaser.join();
    }

// these targets cannot start a child process, and qemu-user does not pass its Android sysroot to one
#if !__EMSCRIPTEN__ && !TARGET_OS_IPHONE && !RPP_ANDROID
    /// Runs one case of this binary in a child process. @returns its exit code, or -1 when it did not exit
    static int run_case_in_a_child(const char* case_filter)
    {
        const std::string exe = rpp::module_path();
    #if _MSC_VER
        std::string command_line = "\"" + exe + "\" " + case_filter;
        STARTUPINFOA startup { sizeof(startup) };
        PROCESS_INFORMATION process {};
        if (!CreateProcessA(exe.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
            return -1;
        CloseHandle(process.hThread);
        DWORD exit_code = 0;
        // a hang guard, which only a child that hangs in exit() reaches
        if (WaitForSingleObject(process.hProcess, 1000) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &exit_code);
        else
            exit_code = DWORD(-1);
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hProcess);
        return int(exit_code);
    #else
        char** child_env = environ;
    #if RPP_TSAN
        // TSAN sleeps in exit() while another thread runs, and the hang guard must not read that sleep as a hang
        const char* options = getenv("TSAN_OPTIONS");
        std::string tsan_options = std::string{"TSAN_OPTIONS="} + (options ? options : "") + ":atexit_sleep_ms=0";
        std::vector<char*> env;
        for (char** var = environ; *var; ++var)
        {
            if (!rpp::strview{*var}.starts_with("TSAN_OPTIONS="))
                env.push_back(*var);
        }
        env.push_back(tsan_options.data());
        env.push_back(nullptr);
        child_env = env.data();
    #endif
        const pid_t child = fork();
        if (child == 0)
        {
            alarm(1); // a hang guard, which only a child that hangs in exit() reaches
            execle(exe.c_str(), exe.c_str(), case_filter, nullptr, child_env);
            _exit(errno == ENOEXEC ? 126 : 127); // ENOEXEC: the host kernel cannot run this binary format
        }
        int status = 0;
        if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status))
            return -1;
        return WEXITSTATUS(status);
    #endif
    }

    // exit() destroys the statics, and the global pool must not wait there for a task, see BUGS.md C40
    TestCase(exit_does_not_wait_for_a_running_global_task)
    {
        const int exit_code = run_case_in_a_child("test_threadpool.global_task_still_runs_at_exit");
        if (exit_code == 126) // qemu-user without binfmt_misc cannot start an aarch64 child
        {
            print_warning("SKIP: the child process did not start\n");
            return;
        }
        AssertThat(exit_code, 0);
    }

    // the child process of exit_does_not_wait_for_a_running_global_task
    TestCaseNoAutorun(global_task_still_runs_at_exit)
    {
        // never freed, because the task still waits on it after exit() destroys the statics
        auto* never_released = new rpp::semaphore_once_flag{};
        rpp::pool_task_handle task = rpp::parallel_task([never_released] { never_released->wait(); });
        task.wait_until_started();
        std::exit(0);
    }

// only Linux counts each thread against RLIMIT_NPROC, so only there a child can make the OS refuse a thread
#if __linux__
    // the OS refuses each pool thread, so each future rethrows the error and the program goes on
    TestCase(async_fails_its_future_when_the_os_refuses_a_thread)
    {
        const int exit_code = run_case_in_a_child("test_threadpool.async_without_threads");
        if (exit_code == 126 || exit_code == 3) // qemu-user cannot start the child, or RLIMIT_NPROC does not limit root
            print_warning("SKIP: the child did not start, or RLIMIT_NPROC does not limit root\n");
        else
            AssertThat(exit_code, 0);
    }

    // the child process of async_fails_its_future_when_the_os_refuses_a_thread
    TestCaseNoAutorun(async_without_threads)
    {
        if (geteuid() == 0)
            std::exit(3);
        rpp::promise<int> input;
        rpp::future<int> first = input.get_future().then([](int value) { return value + 1; });
        rpp::future<int> second = first.then([](int value) { return value + 1; }, [](const std::runtime_error&) { return 0; });
        rlimit saved {};
        getrlimit(RLIMIT_NPROC, &saved);
        rlimit none = saved;
        none.rlim_cur = 0;
        AssertThat(setrlimit(RLIMIT_NPROC, &none), 0);
        scope_guard([&] { setrlimit(RLIMIT_NPROC, &saved); }); // LeakSanitizer starts a thread at exit

        AssertThrows(rpp::async([] { return 1; }).get(), std::runtime_error);
        input.set_value(1); // a step which ran on this thread would recover through the handler of `second`
        AssertThrows(second.get(), std::runtime_error);
    }
#endif // __linux__
#endif

    // a task accepted just before the destructor may never start, and its waiters must still wake
    TestCase(destroying_a_worker_releases_a_task_it_never_started)
    {
        for (int i = 0; i < 20; ++i)
        {
            rpp::pool_task_handle handle { nullptr };
            {
                rpp::pool_worker worker;
                rpp::task_delegate<void()> task = [] {};
                AssertTrue(worker.run_generic(task, &handle));
            }
            AssertTrue(handle.is_finished());
        }
    }

    // kill() from the task of the same worker must not wait for that task
    TestCase(kill_from_a_task_of_the_same_worker_returns_at_once)
    {
        rpp::pool_worker worker;
        std::string first;
        for (int i = 0; i < 20; ++i) // each submit follows the last finish at once, so it races the runner
        {
            rpp::pool_task_handle handle { nullptr };
            rpp::task_delegate<void()> task = [&] { (void)worker.kill(0); };
            AssertTrue(worker.run_generic(task, &handle));
            AssertThat(handle.wait(rpp::millis(1000)), rpp::wait_result::finished);
            if (i == 0) first = handle.worker_name();
            AssertThat(handle.worker_name(), first); // a resurrected runner takes a new name
        }
    }

    // a task which calls kill() while the destructor waits for it must not detach its runner
    TestCase(kill_from_a_task_during_the_destructor_keeps_the_runner)
    {
        rpp::semaphore_once_flag release;
        rpp::wait_result result = rpp::wait_result::finished;
        std::thread releaser;
        auto worker = std::make_unique<rpp::pool_worker>();
        rpp::task_delegate<void()> task = [&, w = worker.get()] {
            release.wait();
            result = w->kill(0); // finished means it detached its own runner
        };
        rpp::pool_task_handle handle { nullptr };
        AssertTrue(worker->run_generic(task, &handle));
        handle.wait_until_started();
        releaser = std::thread{[&] {
            rpp::sleep_ms(5);
            release.notify();
        }};
        worker.reset(); // the destructor starts before the releaser wakes
        releaser.join();
        AssertThat(result, rpp::wait_result::timeout);
    }

    // a task may still query its pool while the destructor waits for that task
    TestCase(a_task_can_query_its_pool_during_the_destructor)
    {
        rpp::semaphore_once_flag release;
        std::thread releaser;
        int active = -1;
        {
            rpp::thread_pool pool { 1 };
            rpp::pool_task_handle task = pool.parallel_task([&] {
                release.wait();
                active = pool.active_tasks();
            });
            task.wait_until_started();
            releaser = std::thread{[&] {
                rpp::sleep_ms(5);
                release.notify();
            }};
        } // the destructor starts before the releaser wakes
        releaser.join();
        AssertNotEqual(active, -1);
    }

    // a cancelled task destroys its captures outside the worker lock, so a capture may still query the worker
    TestCase(a_cancelled_task_destroys_its_captures_outside_the_lock)
    {
        for (int i = 0; i < 20; ++i)
        {
            rpp::pool_worker worker;
            auto query_worker_then_delete = [&worker](int* p) {
                (void)worker.running();
                delete p;
            };
            std::shared_ptr<int> probe { new int{0}, query_worker_then_delete };
            rpp::task_delegate<void()> task = [probe] {};
            probe.reset(); // the task holds the last reference
            AssertTrue(worker.run_generic(task, nullptr));
            (void)worker.kill(0);
        }
    }

    // a submit which races the idle timeout must not join the runner under its lock
    // the window spans a few instructions, so the case takes many short rounds to hit it
    TestCase(a_submit_racing_the_idle_timeout_does_not_hang)
    {
        rpp::pool_worker worker { 0.00001f };
        for (int i = 0; i < 200; ++i)
        {
            rpp::pool_task_handle handle { nullptr };
            rpp::task_delegate<void()> task = [] {};
            while (!worker.run_generic(task, &handle)) rpp::yield();
            AssertThat(handle.wait(rpp::millis(1000)), rpp::wait_result::finished);
            rpp::sleep_us(10); // only the idle timer reaches the idle exit, so the next submit lands near it
        }
    }

    // a range which a kill cancelled must not run when the next task brings the worker back
    TestCase(a_cancelled_range_never_runs_after_a_resurrection)
    {
        for (int i = 0; i < 20; ++i)
        {
            rpp::pool_worker worker;
            auto body = [](int, int) {};
            auto range = rpp::action<int, int>::from_function<decltype(body), &decltype(body)::operator()>(&body);
            AssertTrue(worker.run_range(0, 1, range, nullptr));
            (void)worker.kill(0);
            bool ran = false;
            rpp::pool_task_handle handle { nullptr };
            rpp::task_delegate<void()> task = [&] { ran = true; };
            AssertTrue(worker.run_generic(task, &handle));
            AssertThat(handle.wait(rpp::millis(1000)), rpp::wait_result::finished);
            AssertTrue(ran);
        }
    }

    TestCase(parallel_task_resurrection)
    {
        thread_pool::global().max_task_idle_time(0.05f);
        thread_pool::global().clear_idle_tasks();
        AssertThat(thread_pool::global().active_tasks(), 0);

        std::atomic_int times_launched {0};
        rpp::parallel_task([&] {
            times_launched += 1; 
        }).wait(rpp::Duration::from_millis(1000));
        AssertThat((int)times_launched, 1);

        print_info("Waiting for pool tasks to die naturally...\n");

        rpp::sleep_ms(100);

        print_info("Attempting pool task resurrection\n");
        rpp::parallel_task([&] { 
            times_launched += 1; 
        }).wait(rpp::Duration::from_millis(1000));
        AssertThat((int)times_launched, 2);

        // restore default
        thread_pool::global().max_task_idle_time();
    }

    TestCase(parallel_task_nested_nodeadlocks)
    {
        rpp::Timer t;
        std::atomic_int times_launched {0};

        auto func = [&]() {
            times_launched += 1;
            std::vector<pool_task_handle> subtasks {
                parallel_task([&]() { times_launched += 1; }),
                parallel_task([&]() { times_launched += 1; }),
                parallel_task([&]() { times_launched += 1; }),
                parallel_task([&]() { times_launched += 1; }),
                parallel_task([&]() { times_launched += 1; }),
            };

            for (auto& task : subtasks)
                AssertThat(task.wait(rpp::Duration::from_millis(5000)), wait_result::finished);
        };
        std::vector<pool_task_handle> main_tasks = {
            parallel_task(func),
            parallel_task(func),
            parallel_task(func),
            parallel_task(func),
        };

        // TODO: this test is failing, run some stress tests
        for (auto& task : main_tasks)
            AssertThat(task.wait(rpp::Duration::from_millis(5000)), wait_result::finished);

        int64 elapsed_ms = t.elapsed_ms();
        if (elapsed_ms >= 5000)
        {
            AssertFailed("a deadlock occurred - wait took: %lldms\n", elapsed_ms);
        }

        int expected = 4 * 6;
        AssertThat((int)times_launched, expected);
    }

    TestCase(pool_task_handle_copy_race_stress)
    {
        // Stress test for pool_task_handle concurrent copy + cleanup.
        //
        // Simulates a realistic scenario:
        //   Main thread:   Creates new task handles, "works" briefly, then calls
        //                  signal_finish_and_cleanup() — mimicking the worker thread
        //                  finishing a task.
        //   Waiter thread: Repeatedly copies the shared handle and calls wait()
        //                  on the copy — mimicking client code waiting for completion.
        //
        // The race window:
        //   Waiter:  pool_task_handle copy{shared}       // load ptr + inc_ref
        //   Main:    shared.signal_finish_and_cleanup()  // exchange→null, signal, dec_ref
        //   Main:    shared = new handle                 // old state now only held by copy
        //
        // Without proper strong-ref in wait(), the state could be freed
        // while the waiter is still accessing it.

        constexpr int ITERATIONS = 1'000;
        std::atomic_bool stop{false};
        std::atomic_int waits_finished{0};
        std::atomic_int waits_timeout{0};

        pool_task_handle shared{nullptr};

        // Waiter thread: copies shared handle and waits for completion
        std::thread waiter([&]() {
            while (!stop.load(std::memory_order_relaxed)) {
                // The wait here does a strong ref copy
                // which simulates the copy constructor's load + inc_ref sequence
                // use a lower wait period here to increase contention
                auto wait_result = shared.wait(rpp::Duration::from_micros(20), std::nothrow);
                if (wait_result == wait_result::finished) {
                    waits_finished.fetch_add(1, std::memory_order_relaxed);
                } else if (wait_result == wait_result::timeout) {
                    waits_timeout.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });

        for (int i = 0; i < ITERATIONS; ++i) {
            // Create a fresh task handle (refcount=1)
            shared = pool_task_handle{static_cast<pool_worker*>(nullptr)};
            // Small delay to give waiter a chance to copy
            rpp::sleep_us(100);
            // Simulate worker finishing: signal + cleanup (exchange→null, dec_ref)
            // Race: waiter may be between get() and inc_ref() in copy constructor
            shared.signal_finish_and_cleanup();
        }

        stop.store(true, std::memory_order_release);
        waiter.join();

        print_info("copy_race_stress: waits finished=%d, timeouts=%d  (%d iterations)\n",
                   (int)waits_finished, (int)waits_timeout, ITERATIONS);
        // Test passes if no crash, use-after-free, or sanitizer error occurred
    }

    TestCase(pool_task_handle_inc_ref_uaf_race)
    {
        // Reliably reproduces the load-then-increment UAF in pool_task_handle.
        //
        // === The Race ===
        //
        //   Copier (N threads):   p = other.ptr.load()         // (1) atomic load of raw ptr
        //                         --- race window ---
        //                         p->ref_count.fetch_add(1)    // (2) inc_ref: UB if p is freed
        //
        //   Destroyer (main):     ptr.exchange(nullptr)        // nulls shared.ptr atomically
        //                         ref_count.fetch_sub(1) → 0   // dec_ref: last reference gone
        //                         delete p                     // p freed ← copier still has it!
        //
        // (1) and (2) are individually atomic, but NOT atomic together.
        // Between them, the destroyer can run fully (exchange + dec_ref → 0 + delete).
        // When the copier resumes at (2), it reads/writes freed memory:
        //   - ASAN reports: heap-use-after-free (WRITE of size 4 on ref_count field)
        //   - Assertion fires: inc_ref sees old_refs==0
        //
        constexpr int ITERATIONS = 1'000;
        constexpr int N_COPIERS  = 4;

        std::atomic_bool stop{false};
        pool_task_handle shared{nullptr};

        // All threads start simultaneously for maximum initial contention
        rpp::semaphore started;
        rpp::semaphore_once_flag go; // its notify wakes every copier at once

        parallel_threads copiers { N_COPIERS, [&]() {
            started.notify();
            go.wait(); // synchronize start with main + other copiers
            while (!stop.load(std::memory_order_relaxed))
            {
                pool_task_handle copy{shared}; // THE RACING OPERATION: load + inc_ref // NOLINT(performance-unnecessary-copy-initialization)
                (void)copy;                    // drop ref immediately → dec_ref
            }
        }};

        for (int t = 0; t < N_COPIERS; ++t)
            started.wait();
        go.notify(); // release all copiers at once

        for (int i = 0; i < ITERATIONS; ++i)
        {
            // Fresh handle: refcount=1 owned by shared
            shared = pool_task_handle{static_cast<pool_worker*>(nullptr)};
            // yield once — enough for a copier to load ptr but not yet inc_ref
            std::this_thread::yield();
            // Immediately destroy: exchange→null, dec_ref → 0, delete
            // Races with any copier that loaded ptr but hasn't called inc_ref yet
            shared.signal_finish_and_cleanup();
        }

        stop.store(true, std::memory_order_release);
        copiers.join();

        print_info("inc_ref_uaf_race: completed %d iterations with %d copier threads\n",
                   ITERATIONS, N_COPIERS);
        // Test passes if no assertion, crash, or ASAN error occurs
    }

    // Rapid submit-wait cycles from 4 threads simultaneously.
    // Stresses the signal_finish_and_cleanup → set_current_task_and_unlock → is_running
    // path that caused the RadioMicrohard deadlock (pool worker stuck on finished.m mutex).
    // Timeout detection: if any worker gets stuck, the wait() calls will hang.
    TestCase(rapid_task_cycle_stress)
    {
        constexpr int TASKS_PER_THREAD = 500;
        std::atomic_int completed{0};
        rpp::semaphore started;
        rpp::semaphore_once_flag go; // its notify wakes every submitter at once

        auto submitter = [&] {
            started.notify();
            go.wait();
            for (int i = 0; i < TASKS_PER_THREAD; ++i)
                rpp::parallel_task([&] { completed += 1; }).wait();
        };
        std::thread t1{submitter}, t2{submitter}, t3{submitter}, t4{submitter}; // NOLINT(readability-isolate-declaration)
        for (int t = 0; t < 4; ++t)
            started.wait();
        go.notify();
        t1.join(); t2.join(); t3.join(); t4.join();

        AssertThat((int)completed, 4 * TASKS_PER_THREAD);
    }

    // Nested rpp::async().get(), the exact pattern from the RadioMicrohard deadlock.
    // Outer pool worker blocks on inner future, requiring the pool to spawn/reuse
    // a different worker. Tests 2-deep and 3-deep nesting.
    TestCase(nested_async_get_no_deadlock)
    {
        rpp::Timer t;

        // 2-deep: outer task blocks waiting for inner task
        for (int i = 0; i < 100; ++i)
        {
            int r = rpp::async([]() -> int {
                return rpp::async([]() -> int { return 42; }).get();
            }).get();
            AssertThat(r, 42);
        }

        // 3-deep: requires 3 concurrent workers minimum
        for (int i = 0; i < 50; ++i)
        {
            int r = rpp::async([]() -> int {
                return rpp::async([]() -> int {
                    return rpp::async([]() -> int { return 99; }).get();
                }).get();
            }).get();
            AssertThat(r, 99);
        }

        if (t.elapsed_ms() >= 10'000)
            AssertFailed("nested rpp::async deadlock, took %lldms\n", t.elapsed_ms());
    }

    TestCase(pool_task_handle_fire_and_forget_race)
    {
        // Tests the rpp::async fire-and-forget pattern where
        // the pool_task_handle temporary is destroyed on the main thread
        // while the worker thread may still be in signal_finish_and_cleanup.
        //
        // The race window in dec_ref: main thread's fetch_sub vs
        // worker thread's operator delete at the same address (ref_count).
        // Fixed by __tsan_acquire annotation before delete.

        constexpr int ITERATIONS = 200;
        std::atomic_int completed{0};

        for (int i = 0; i < ITERATIONS; ++i)
        {
            auto future = rpp::async([&completed]() noexcept -> int {
                completed.fetch_add(1, std::memory_order_relaxed);
                return 0;
            });
            (void)future.get();
        }

        print_info("fire_and_forget_race: %d/%d iterations completed\n",
                   (int)completed, ITERATIONS);
        AssertThat((int)completed, ITERATIONS);
    }

    TestCase(wait_until_idle_on_an_idle_pool)
    {
        thread_pool pool{4};
        AssertThat(pool.wait_until_idle(rpp::seconds(1)), wait_result::finished);
    }

    TestCase(wait_until_idle_waits_for_a_running_task)
    {
        thread_pool pool{4};
        rpp::semaphore release;
        std::atomic_bool task_done { false };

        pool.parallel_task_detached([&] {
            release.wait(); // hold the worker until this test lets go
            task_done = true;
        });

        // the task cannot finish while it is parked, so the pool must report busy
        AssertThat(pool.wait_until_idle(rpp::millis(50)), wait_result::timeout);
        AssertFalse(task_done.load());

        release.notify();
        AssertThat(pool.wait_until_idle(rpp::seconds(1)), wait_result::finished);
        AssertTrue(task_done.load());
    }

    TestCase(wait_until_idle_waits_for_parallel_for)
    {
        thread_pool pool{2};
        rpp::semaphore started;
        rpp::semaphore release;

        std::thread parallel_for_thread{[&] {
            pool.parallel_for(0, 2, 1, [&](int, int) {
                started.notify();
                release.wait();
            });
        }};

        started.wait();
        started.wait();
        wait_result while_parallel_for_runs = pool.wait_until_idle(rpp::millis(50));

        release.notify();
        release.notify();
        parallel_for_thread.join();

        AssertThat(while_parallel_for_runs, wait_result::timeout);
        AssertThat(pool.wait_until_idle(rpp::seconds(1)), wait_result::finished);
    }

    // Regression: run_test_func drains the pool between cases, and that only prevents the
    // cross-case use-after-free if "idle" also means the worker already destroyed the task
    // delegate. A task stays running until after that destruction, so this pins it.
    TestCase(wait_until_idle_covers_task_delegate_destruction)
    {
        std::shared_ptr<worker_cleanup_state> state = std::make_shared<worker_cleanup_state>();

        thread_pool pool{4};
        pool.parallel_task_detached(worker_cleanup_marker_task<>{state});

        state->cleanup_started.wait();
        AssertThat(pool.wait_until_idle(rpp::millis(50)), wait_result::timeout);
        AssertThat((int)state->marker.load(std::memory_order_acquire), 0);

        state->allow_cleanup.notify();
        state->cleanup_finished.wait();
        AssertThat(pool.wait_until_idle(worker_cleanup_state::TIMEOUT), wait_result::finished);
        AssertThat((int)state->marker.load(std::memory_order_acquire), worker_cleanup_state::MARKER);
    }

    TestCase(async_future_not_ready_before_worker_cleanup)
    {
        std::shared_ptr<worker_cleanup_state> state = std::make_shared<worker_cleanup_state>();
        rpp::future<> future = rpp::async(worker_cleanup_marker_task<>{state});

        state->cleanup_started.wait();
        const bool future_was_ready_during_cleanup = future.await_ready();

        state->allow_cleanup.notify();
        state->cleanup_finished.wait();
        future.get();

        AssertThat((int)state->marker.load(std::memory_order_acquire), worker_cleanup_state::MARKER);
        AssertThat(future_was_ready_during_cleanup, false);
    }

    // a value result and an exception also wait until the worker destroys the task
    TestCase(async_nonvoid_future_not_ready_before_worker_cleanup)
    {
        std::shared_ptr<worker_cleanup_state> state = std::make_shared<worker_cleanup_state>();
        rpp::future<int> future = rpp::async(worker_cleanup_marker_task<int>{state});

        state->cleanup_started.wait();
        const bool future_was_ready_during_cleanup = future.await_ready();

        state->allow_cleanup.notify();
        state->cleanup_finished.wait();

        AssertThat(future_was_ready_during_cleanup, false);
        AssertThat(future.get(), worker_cleanup_state::RESULT);
    }

    // the catch handler is the third copy of the sequence, and the exception must still
    // reach the caller after the task was destroyed
    TestCase(async_throwing_task_destroyed_before_future_ready)
    {
        std::shared_ptr<worker_cleanup_state> state = std::make_shared<worker_cleanup_state>();
        rpp::future<> future = rpp::async(worker_cleanup_marker_task<>{state, /*should_throw*/true});

        state->cleanup_started.wait();
        const bool future_was_ready_during_cleanup = future.await_ready();

        state->allow_cleanup.notify();
        state->cleanup_finished.wait();

        AssertThat(future_was_ready_during_cleanup, false);
        AssertThrows(future.get(), std::runtime_error);
    }

    TestCase(async_exception_state_cleanup_race)
    {
        thread_pool& pool = thread_pool::global();
        AssertThat(pool.wait_until_idle(rpp::seconds(1)), wait_result::finished);
        pool.clear_idle_tasks();

        // the exception must reach the caller every time, with no deadlock and no race
        for (int iteration = 0; iteration != 20; ++iteration)
        {
            rpp::future<> future = rpp::async([] {
                throw std::runtime_error("task failed");
            });
            AssertThrows(future.get(), std::runtime_error);
        }
        // no worker count assert: get() returns before the worker clears its running flag,
        // so the next iteration can find it busy and the pool adds a second worker
        AssertThat(pool.wait_until_idle(rpp::seconds(1)), wait_result::finished);
    }

    // the worker must free the future state safely after the waiter released it
    TestCase(pool_task_frees_the_promise_after_the_waiter_released)
    {
        rpp::promise<void> promise;
        rpp::future<> future = promise.get_future();

        // the worker publishes the value, then keeps the promise until the waiter is gone
        pool_task_handle task = rpp::parallel_task([p = std::move(promise)]() mutable
        {
            p.set_value();
            rpp::sleep_ms(50);
        }); // the worker destroys the delegate here, and the promise dies with it

        future.get(); // the waiter releases its reference before the worker releases its own
        AssertThat(task.wait(rpp::seconds(1)), wait_result::finished);
    }

    // A copyable result with a throwing move must still be published successfully. The
    // subsequent move out of the future propagates that exception to the caller.
    TestCase(async_survives_a_throwing_result_move_ctor)
    {
        rpp::future<throwing_move_result> future = rpp::async([]{ return throwing_move_result{}; });
        AssertThrows(future.get(), std::runtime_error);
    }

    TestCase(async_moves_a_result_when_copy_throws)
    {
        rpp::future<copy_throws_move_succeeds_result> future = rpp::async([] {
            return copy_throws_move_succeeds_result{worker_cleanup_state::RESULT};
        });
        AssertThat(future.get().value, worker_cleanup_state::RESULT);
    }
};
