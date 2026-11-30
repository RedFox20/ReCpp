#include "tests.h"
#include "mutex.h"
#include "proc_utils.h"
#include "thread_pool.h"
#include "timepoint.h"
#include <memory>
#include <unordered_set>
#include <cstdarg>
#include <cstdlib> // getenv
#include <cassert>
#include <time.h> // clock_gettime

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN 1
#  include <Windows.h>
#  include <conio.h> // _kbhit
#elif RPP_ANDROID
#  include <unistd.h> // usleep
#  include <android/log.h>
// #  include <linux/memfd.h>
#elif RPP_BARE_METAL
#  if RPP_FREERTOS
#    include <FreeRTOS.h>
#    include <task.h>
#  endif
#  if RPP_CORTEX_M_ARCH
#    include RPP_CORTEX_M_DEVICE_H // SystemCoreClock
#    include RPP_CORTEX_M_CORE_H
#  endif
#else
#  include <unistd.h>
#  include <termios.h>
#endif
#if __APPLE__
#  include <TargetConditionals.h>
#endif
#if !_WIN32 && !RPP_BARE_METAL // mmap, shm_open
#  include <sys/mman.h>
#  include <fcntl.h>
#endif
#if __EMSCRIPTEN__
#  include <emscripten/em_js.h>
// a browser has no `process`, so only node reports a platform here
EM_JS(int, rpp_test_host_is_win32, (), {
    return typeof process !== 'undefined' && process.platform === 'win32';
});
#endif

namespace rpp
{
    using namespace std::string_literals;

    ///////////////////////////////////////////////////////////////////////////


    struct mapped_state
    {
        std::vector<test_info> global_tests;
        TestVerbosity verbosity = TestVerbosity::Summary;
        bool repeat = false;
    };

    /**
     * Utility for memory mapping a global rpp::test state,
     * so the tests can be run across dll/so/dylib boundaries.
     */
    template<class T> class shared_memory_view
    {
        struct shared
        {
            T stored_object {};
            int initialized {}; // MMAP will also set this to 0
        };
        shared* shared_mem = nullptr;
    #if _MSC_VER
        HANDLE handle = INVALID_HANDLE_VALUE;
    #else
        int shm_fd = 0;
    #endif
    public:
        T& get()
        {
            if (!shared_mem)
            {
            #if _MSC_VER
                std::string name = "Local\\RppTestsState_"s + rpp::to_string(GetCurrentProcessId());
                handle = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
                if (!handle)
                {
                    handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                               0, sizeof(shared), name.c_str());
                    if (handle == nullptr)
                    {
                        char error[1024];
                        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, nullptr,
                                       GetLastError(), 0, error, 1024, nullptr);
                        fprintf(stderr, "CreateFileMapping failed: %s\n", error);
                        fflush(stderr);
                        std::terminate();
                    }
                }
                shared_mem = (shared*)MapViewOfFile(handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(shared));
            #elif RPP_ANDROID
                // @todo Properly implement Process-Wide shared variables
                shared_mem = new shared();
                shared_mem->initialized = 1;
                return shared_mem->stored_object;
            #elif RPP_BARE_METAL || __EMSCRIPTEN__
                // no shared memory on bare-metal or in the browser, so a zeroed static buffer stands in for the mapping
                // raw storage has no static destructor, so only unmap() destroys T
                alignas(shared) static char local_shared[sizeof(shared)];
                shared_mem = reinterpret_cast<shared*>(local_shared);
            #else
                std::string name = "/rpp_tests_state_"s + rpp::to_string(getpid());
                #if RPP_ANDROID
                    // shm_fd = open(name.c_str(), O_RDWR);
                    // if (shm_fd == -1) {
                    //     shm_fd = memfd_create(name.c_str(), MFD_ALLOW_SEALING | MFD_CLOEXEC);
                    //     if (shm_fd == -1) {
                    //         fprintf(stderr, "memfd_create failed: %s\n", strerror(errno));
                    //         fflush(stderr);
                    //     }
                    // }
                #else
                    shm_fd = shm_open(name.c_str(), O_CREAT | O_RDWR, S_IRUSR | S_IWUSR);
                    if (shm_fd == -1) fprintf(stderr, "shm_open failed: %s\n", strerror(errno));
                #endif
                assert(shm_fd != -1);
                int fterr = ftruncate(shm_fd, sizeof(shared));
                if (fterr != 0) {
                    fprintf(stderr, "ftruncate(%d,%d) failed: %s\n",
                                    shm_fd, (int)sizeof(shared), strerror(errno));
                    fflush(stderr);
                }
                shared_mem = (shared*)mmap(nullptr, sizeof(shared),
                                      PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
            #endif
                assert(shared_mem != nullptr);
                if (!shared_mem->initialized)
                {
                    shared_mem->initialized = true;
                    new (&shared_mem->stored_object) T();
                }
            }
            return shared_mem->stored_object;
        }
        void unmap()
        {
            if (!shared_mem)
                return;
            if (shared_mem->initialized)
            {
                shared_mem->initialized = false;
                shared_mem->stored_object.~T();
            }
            #if _MSC_VER
                UnmapViewOfFile(shared_mem);
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
            #elif RPP_ANDROID
                delete shared_mem;
            #elif RPP_BARE_METAL || __EMSCRIPTEN__
                // nothing to unmap on bare-metal
            #else // _WIN32
                munmap(shared_mem, sizeof(shared));
                close(shm_fd);
                shm_fd = 0;
            #endif
            shared_mem = nullptr;
        }
    };

    static shared_memory_view<mapped_state>& get_mapped_state()
    {
        static shared_memory_view<mapped_state> s;
        return s;
    }

    static mapped_state& state()
    {
        return get_mapped_state().get();
    }

    void register_test(strview name, test_factory factory, bool autorun)
    {
        state().global_tests.emplace_back(test_info{ name, factory, {}, true, autorun }); // NOLINT(modernize-use-emplace)
    }

    ///////////////////////////////////////////////////////////////////////////

    struct test_failure
    {
        rpp::strview testname; // major test name
        rpp::strview testcase; // failed case name
        std::string message;
        rpp::strview file;
        int line;
    };

    struct test_results
    {
        // uptop Test suites
        int tests_run = 0;
        int tests_failed = 0;
        int asserts_failed = 0;

        // individual TestCase
        int test_cases_run = 0;
        int test_cases_passed = 0;
        int test_cases_failed = 0;

        std::vector<test_failure*> failures;
        rpp::Duration elapsed_time;
        std::shared_ptr<rpp::mutex> mutex = std::make_shared<rpp::mutex>();

        ~test_results()
        {
            for (test_failure* f : failures) delete f;
        }
    };

    struct message
    {
        uint32_t start_index;
        uint16_t len;
        uint8_t type;
    };

    struct test::test_func
    {
        strview name;
        rpp::mutex mutex;
        test_func_type func { nullptr };
        coro_func_type coro_func { nullptr };
        size_t expectedExType = 0;
        rpp::Duration elapsed_time;
        bool is_coro = false;
        bool autorun = true;
        bool did_run = false;
        bool success = false;
    private:
        rpp::string_buffer message_buf;
        std::vector<message> messages;
    public:
        size_t num_messages() const noexcept { return messages.size(); }
        const message& get_message(size_t i) const noexcept { return messages[i]; }
        rpp::strview get_message_text(const message& m) const
        {
            const char* start = message_buf.data() + m.start_index;
            return { start, start + m.len };
        }
        void append_message(int type, const char* msg, int len)
        {
            rpp::lock_guard lock{ mutex };
            message m;
            m.start_index = message_buf.size(); // we start at current stringbuf pos
            m.len = (uint16_t)len;
            m.type = (uint8_t)type;
            messages.push_back(m);
            message_buf.append(msg, len); // push the string data
        }
    };

    struct test::test_impl
    {
        std::vector<test_func*> test_functions;
        test_results* current_results = nullptr;
        test_func* current_func = nullptr;
        rpp::Duration elapsed_time;
        int title_length = 80;

        ~test_impl()
        {
            for (test_func* fn : test_functions) delete fn;
        }
    };


    ///////////////////////////////////////////////////////////////////////////

    // current test func is thread-local, so that tests could be run in parallel
    static thread_local test::test_func* tl_current_test_func;
    static thread_local test* tl_current_test;

    test::test(strview name) : name{ name }
    {
        impl = new test_impl();
    }
    test::~test() noexcept
    {
        delete impl;
    }

    enum ConsoleColor : uint8_t { Default, Green, Yellow, Red, };

    static void console(ConsoleColor color, const char* str, int len)
    {
    #if RPP_ANDROID
        (void)len;
        int priority = 0;
        switch (color) {
            case Default: priority = ANDROID_LOG_DEBUG; break;
            case Green:   priority = ANDROID_LOG_INFO;  break;
            case Yellow:  priority = ANDROID_LOG_WARN;  break;
            case Red:     priority = ANDROID_LOG_ERROR; break;
        }

        // android log_write appends a newline, but our testing API requires an explicit newline
        // so we need to strip the newline if it's present
        char* buf = (char*)alloca(len);
        memcpy(buf, str, len-1); // copy without newline
        buf[len-1] = '\0'; // null-terminate
        __android_log_write(priority, "rpp", buf);
    #else
        FILE* cout = color == Red ? stderr : stdout;
        static constexpr rpp::strview colors[] = {
            "\x1b[0m",  // clears all formatting
            "\x1b[32m", // green
            "\x1b[33m", // yellow
            "\x1b[31m", // red
        };
        // perform a double copy to avoid having to mutex lock
        rpp::strview c1 = colors[color];
        constexpr rpp::strview c2 = colors[Default];
        size_t total_len = c1.len + len + c2.len;
        char* buf = (char*)alloca(total_len);
        memcpy(buf, c1.str, c1.len);
        memcpy(buf + c1.len, str, len);
        memcpy(buf + c1.len + len, c2.str, c2.len);

    #if _MSC_VER
        // windows: configure code page as UTF-8, so any UTF-8 characters are printed correctly
        static bool have_configured_mode;
        if (!have_configured_mode)
        {
            have_configured_mode = true;
            SetConsoleOutputCP(CP_UTF8);
        }
    #endif
        fwrite(buf, total_len, 1, cout);
        fflush(cout); // flush needed for proper sync with unix-like shells
    #endif
    }

    #define safe_vsnprintf_msg_len(fmt) \
        char msg[8192]; \
        va_list ap; \
        va_start(ap, fmt); \
        int len = vsnprintf(msg, sizeof(msg), fmt, ap); \
        va_end(ap); \
        if (len < 0 || len >= (int)sizeof(msg)) { \
            len = (int)sizeof(msg) - 1; \
            msg[len] = '\0'; \
        }

    static void consolef(ConsoleColor color, const char* fmt, ...)
    {
        safe_vsnprintf_msg_len(fmt); // NOLINT(clang-analyzer-valist.Uninitialized)
        console(color, msg, len);
    }

    // only show immediate message if TestLabel-level verbosity
    #define LogTestLabel(expr) \
        if (state().verbosity >= TestVerbosity::TestLabels) { expr; }

    void test::assert_failed(rpp::source_loc loc, PRINTF_FMTSTR const char* fmt, ...)
    {
        const char* file = loc.file_name();
        const char* filename = file + int(strview{ file }.rfindany("\\/") - file) + 1;
        safe_vsnprintf_msg_len(fmt); // NOLINT(clang-analyzer-valist.Uninitialized)
        LogTestLabel(consolef(Red, "FAILED ASSERTION %12s:%d    %s\n", filename, loc.line(), msg));

        if (auto* test = tl_current_test)
        {
            if (test->impl && test->impl->current_results)
                test->add_assert_failure(filename, loc.line(), msg, len);
        }
        else
        {
            // if we don't have a current test, just print the error and continue
            // this can happen if an assertion fails in a different thread
            //   -- this is difficult to handle, so we just print the error and hope for the best
            if (state().verbosity < TestVerbosity::TestLabels)
                consolef(Red, "FAILED ASSERTION %12s:%d    %s\n", filename, loc.line(), msg);
        }
    }

    void test::assert_failed_custom(PRINTF_FMTSTR const char* fmt, ...)
    {
        safe_vsnprintf_msg_len(fmt); // NOLINT(clang-analyzer-valist.Uninitialized)
        LogTestLabel(console(Red, msg, len));

        if (auto* test = tl_current_test)
        {
            if (test->impl && test->impl->current_results)
                test->add_assert_failure("", 0, msg, len);
        }
        else 
        {
            // probably asserting from another thread, print if not already printed by caller
            // because we can't show a summary of test results
            if (state().verbosity < TestVerbosity::TestLabels)
                console(Red, msg, len);
        }
    }

    void test::add_assert_failure(const char* file, int line, const char* msg, int len)
    {
        test_failure* fail = new test_failure{};
        fail->testname = name;
        fail->testcase = impl->current_func->name;
        fail->message = std::string{msg,msg+len};
        fail->file = rpp::strview{file};
        fail->line = line;
        {
            rpp::lock_guard lock{*impl->current_results->mutex};
            impl->current_results->asserts_failed++;
            impl->current_results->failures.push_back(fail);
        }
    }

    void test::add_message(int type, const char* msg, int len)
    {
        if (auto* func = tl_current_test_func)
            func->append_message(type, msg, len);
    }

    void test::print_error(PRINTF_FMTSTR const char* fmt, ...)
    {
        safe_vsnprintf_msg_len(fmt); // NOLINT(clang-analyzer-valist.Uninitialized)
        if (state().verbosity >= TestVerbosity::TestLabels) { 
            console(Red, msg, len);
        }
        add_message(2, msg, len);
    }

    void test::print_warning(PRINTF_FMTSTR const char* fmt, ...)
    {
        safe_vsnprintf_msg_len(fmt); // NOLINT(clang-analyzer-valist.Uninitialized)
        if (state().verbosity >= TestVerbosity::AllMessages) { 
            console(Yellow, msg, len);
        }
        add_message(1, msg, len);
    }

    void test::print_info(PRINTF_FMTSTR const char* fmt, ...)
    {
        safe_vsnprintf_msg_len(fmt); // NOLINT(clang-analyzer-valist.Uninitialized)
        if (state().verbosity >= TestVerbosity::AllMessages) { 
            console(Default, msg, len);
        }
        add_message(0, msg, len);
    }

    static ConsoleColor SeverityToColor(LogSeverity severity)
    {
        switch (severity) {
            default: return Default;
            case LogSeverity::LogSeverityWarn: return Yellow;
            case LogSeverity::LogSeverityError: return Red;
        }
    }

    void test::log_adapter(LogSeverity severity, const char* err, int len)
    {
        LogTestLabel(console(SeverityToColor(severity), err, len));
    }

    bool test::run_init()
    {
        tl_current_test = this;
        test_func init;
        init.name = "init";
        impl->current_func = &init;
        try
        {
            init_test();
            impl->current_func = nullptr;
            return true;
        }
        catch (const std::exception& e)
        {
            assert_failed_custom("FAILED with EXCEPTION in [%s]::TestInit(): %s\n", name.str, e.what());
            tl_current_test = nullptr;
            impl->current_func = nullptr;
            return false;
        }
    }

    void test::run_cleanup()
    {
        test_func cleanup;
        cleanup.name = "cleanup";
        impl->current_func = &cleanup;
        try
        {
            cleanup_test();
        }
        catch (const std::exception& e)
        {
            assert_failed_custom("FAILED with EXCEPTION in [%s]::TestCleanup(): %s\n", name.str, e.what());
        }
        impl->current_func = nullptr;
        tl_current_test = nullptr;
    }

    static const char* get_time_str(const rpp::Duration& time) noexcept
    {
        static thread_local char buffer[128];
        rpp::int64 time_ns = time.nsec;
        if (time_ns < 1000ll) // less than 1us, display as 999ns
        {
            snprintf(buffer, sizeof(buffer), "%dns", (int)time_ns);
        }
        else if (time_ns < 1'000'000ll) // less than 1ms, display as 999us
        {
            snprintf(buffer, sizeof(buffer), "%dus", (int)(time_ns / 1'000ll));
        }
        else if (time_ns < 50'000'000ll) // less than 50ms, display as 49.99ms
        {
            snprintf(buffer, sizeof(buffer), "%.2fms", double(time_ns) / 1'000'000.0);
        }
        else if (time_ns < 1'000'000'000ll) // less than 1sec, display as 899.9ms
        {
            snprintf(buffer, sizeof(buffer), "%.1fms", double(time_ns) / 1'000'000.0);
        }
        else if (time_ns < 60'000'000'000ll) // less than 1min, display as 59.91s
        {
            snprintf(buffer, sizeof(buffer), "%.2fs", double(time_ns) / 1'000'000'000.0);
        }
        else // over 1 min, display as 120m 59s
        {
            int minutes = (int)(time_ns / 60'000'000'000ll);
            int seconds = (int)((time_ns % 60'000'000'000ll) / 1'000'000'000ll);
            snprintf(buffer, sizeof(buffer), "%dm %ds", minutes, seconds);
        }
        return buffer;
    }

    bool test::run_test(test_results& results, const std::vector<strview>& case_filters)
    {
        TestVerbosity verb = state().verbosity;
        impl->current_results = &results;

        suite_results suite_total {};
        auto run_suite = [this,&suite_total](strview methodFilter)
        {
            auto t1 = rpp::TimePoint::monotonic_now();
            suite_results r = run_test_suite(methodFilter);
            auto t2 = rpp::TimePoint::monotonic_now();
            impl->elapsed_time += (t2 - t1);

            suite_total.num_test_cases_run    += r.num_test_cases_run;
            suite_total.num_test_cases_passed += r.num_test_cases_passed;
            suite_total.num_test_cases_failed += r.num_test_cases_failed;
        };

        if (!case_filters.empty())
        {
            std::string method_filter = case_filters.size() == 1
                                      ? std::string(case_filters.front())
                                      : rpp::format("(%zu)filters", case_filters.size());
            print_test_suite_title(verb, method_filter);
            for (const strview& filter : case_filters)
                run_suite(filter);
        }
        else
        {
            print_test_suite_title(verb, {});
            run_suite({});
        }

        impl->current_results = nullptr;
        results.test_cases_run    += suite_total.num_test_cases_run;
        results.test_cases_passed += suite_total.num_test_cases_passed;
        results.test_cases_failed += suite_total.num_test_cases_failed;
        print_test_suite_summary(verb, suite_total);
        return suite_total.num_test_cases_run > 0 && suite_total.all_success();
    }

    test::suite_results test::run_test_suite(strview methodFilter)
    {
        suite_results r {};
        run_init();
        if (methodFilter)
        {
            for (test_func* fn : impl->test_functions)
            {
                if (fn->name.find(methodFilter))
                {
                    if (run_test_func(*fn)) ++r.num_test_cases_passed;
                    else                    ++r.num_test_cases_failed;
                    ++r.num_test_cases_run;
                }
            }
            if (r.num_test_cases_run == 0)
            {
                consolef(Yellow, "No tests matching '%.*s' in %s\n", methodFilter.len, methodFilter.str, name.str);
            }
        }
        else
        {
            for (test_func* fn : impl->test_functions)
            {
                if (fn->autorun)
                {
                    if (run_test_func(*fn)) ++r.num_test_cases_passed;
                    else                    ++r.num_test_cases_failed;
                    ++r.num_test_cases_run;
                }
            }
            if (r.num_test_cases_run == 0)
            {
                consolef(Yellow, "No autorun tests discovered in %s\n", name.str);
            }
        }
        run_cleanup();
        return r;
    }

    void test::print_test_suite_title(TestVerbosity verb, strview methodFilter)
    {
        if (verb >= TestVerbosity::TestLabels)
        {
            char title[256];
            int len = methodFilter
                ? snprintf(title, sizeof(title), "--------  running '%s.%.*s'  --------\n", name.str, methodFilter.len, methodFilter.str)
                : snprintf(title, sizeof(title), "--------  running '%s'  --------\n", name.str);
            if (len < 0 || len >= (int)sizeof(title)) {
                len = (int)sizeof(title) - 1;
                title[len] = '\0';
            }
            console(Yellow, title, len);
            impl->title_length = len; // store the title length for later use in printing the closing "-------" line
        }
    }

    void test::print_test_suite_summary(TestVerbosity verb, const suite_results& r)
    {
        if (verb >= TestVerbosity::Summary)
        {
            if (r.all_success())
            {
                char run[64]; snprintf(run, sizeof(run), "%d/%d", r.num_test_cases_passed, r.num_test_cases_run);
                consolef(Green, "TEST %-32s  %-5s  [OK] %s\n", name.str, run, get_time_str(impl->elapsed_time));
            }
            else
            {
                char run[64]; snprintf(run, sizeof(run), "%d/%d", r.num_test_cases_failed, r.num_test_cases_run);
                consolef(Red,   "TEST %-32s  %-5s  [FAILED] %s\n", name.str, run, get_time_str(impl->elapsed_time));
            }
        }

        if (verb >= TestVerbosity::TestLabels)
        {
            char summary[256];
            int summary_len = impl->title_length - 1;
            if (summary_len < 0)
                summary_len = 0;
            else if (summary_len > (int)sizeof(summary) - 2)
                summary_len = (int)sizeof(summary) - 2;
            memset(summary, '-', (size_t)summary_len);
            summary[summary_len++] = '\n';
            summary[summary_len++] = '\n';
            summary[summary_len] = '\0';
            console(Yellow, summary, summary_len); // "-------------\n\n"
        }
        else if (verb >= TestVerbosity::Summary && !r.all_success())
        {
            for (test_func* fn : impl->test_functions)
            {
                if (!fn->did_run || fn->success)
                    continue;
                consolef(Red, "FAIL %s::%s\n", name.str, fn->name.str);
                for (size_t i = 0; i < fn->num_messages(); ++i)
                {
                    const message& m = fn->get_message(i);
                    rpp::strview msg = fn->get_message_text(m);
                    ConsoleColor c = Default;
                    if      (m.type == 1) c = Yellow;
                    else if (m.type == 2) c = Red;
                    console(c, msg.str, msg.len);
                }
            }
        }
    }

    bool test::run_test_func(test_func& test)
    {
        TestVerbosity verb = state().verbosity;
        if (verb >= TestVerbosity::TestLabels)
        {
            consolef(Yellow, "%s::%s\n", name.str, test.name.str);
        }

        test.success = false;
        test.did_run = true;
        tl_current_test_func = impl->current_func = &test;
        int before = impl->current_results->asserts_failed;
        auto t1 = rpp::TimePoint::monotonic_now();
        decltype(t1) t2;
        try
        {
            test_case_setup();
            if (test.is_coro)
            {
                #if _MSC_VER
                    test_coro coro = (reinterpret_cast<dummy*>(this)->*test.coro_func.dfunc)();
                #else
                    test_coro coro = test.coro_func.mfunc(this);
                #endif
                run_coro_test(coro);
            }
            else
            {
                #if _MSC_VER
                    (reinterpret_cast<dummy*>(this)->*test.func.dfunc)();
                #else
                    test.func.mfunc(this);
                #endif
            }
            test_case_cleanup();
            t2 = rpp::TimePoint::monotonic_now();
            if (test.expectedExType) // we expected an exception, but none happened?!
            {
                assert_failed_custom("FAILED with expected EXCEPTION NOT THROWN in %s::%s\n",
                                     name.str, test.name.str);
            }
        }
        catch (const std::exception& e)
        {
            test_case_cleanup();
            t2 = rpp::TimePoint::monotonic_now();
            if (test.expectedExType && test.expectedExType == typeid(e).hash_code())
            {
                if (verb >= TestVerbosity::AllMessages)
                {
                    consolef(Yellow, "Caught Expected Exception in %s::%s\n",
                                     name.str, test.name.str);
                }
            }
            else
            {
                assert_failed_custom("FAILED with EXCEPTION in %s::%s:\n  %s\n",
                                     name.str, test.name.str, e.what());
            }
        }

        tl_current_test_func = impl->current_func = nullptr;
        test.elapsed_time = t2 - t1;

        int totalFailures = impl->current_results->asserts_failed - before;
        test.success = totalFailures <= 0;

        if (verb >= TestVerbosity::TestLabels)
        {
            if (test.success)
                consolef(Green, "%s::%s OK %s\n", name.str, test.name.str, get_time_str(test.elapsed_time));
            else
                consolef(Red, "%s::%s FAILED %s\n", name.str, test.name.str, get_time_str(test.elapsed_time));
        }


        // NOTE TO CLAUDE AND CODEX -- THIS IS A BAND-AID, NOT THE ACTUAL FIX
        // DO NOT UNCOMMENT OR ADD ANOTHER WAIT UNTIL IDLE HERE !
        // // A detached pool task outlives the case that started it, and the worker destroys the
        // // task delegate only after the case released its future. Drain here, so no case frees
        // // memory that the next case has already reallocated.
        // // @see test_threadpool::wait_until_idle_covers_task_delegate_destruction
        // rpp::thread_pool& pool = rpp::thread_pool::global();
        // if (pool.wait_until_idle(rpp::seconds(1)) == rpp::wait_result::timeout)
        //     consolef(Yellow, "%s::%s left %d pool task(s) running\n",
        //              name.str, test.name.str, pool.active_tasks());

        return test.success;
    }

    void test::sleep(int millis)
    {
#if _WIN32
        Sleep(millis);
#elif RPP_ANDROID
        usleep(useconds_t(millis) * 1000);
#elif RPP_FREERTOS
        vTaskDelay(millis / portTICK_PERIOD_MS);
#elif RPP_CORTEX_M_ARCH
        spin_sleep_for_ms(uint64_t(millis));
#else
        usleep(millis * 1000);
#endif
    }

    bool test::is_ci_machine() noexcept
    {
        static const bool ci = std::getenv("CIRCLECI") != nullptr
                            || std::getenv("CI") != nullptr;
        return ci;
    }

    bool test::has_coarse_timer() noexcept
    {
    #if __EMSCRIPTEN__ // native Windows raises the tick with timeBeginPeriod(1), node never does
        static const bool coarse = rpp_test_host_is_win32() != 0;
        return coarse;
    #else
        return false;
    #endif
    }

    void test::spin_sleep_for(double seconds, bool full_spin) noexcept
    {
        spin_sleep_for_us(static_cast<uint64_t>(seconds * 1'000'000.0), full_spin);
    }

    void test::spin_sleep_for_ms(uint64_t milliseconds, bool full_spin) noexcept
    {
        spin_sleep_for_us(milliseconds * 1000ull, full_spin);
    }

#if !RPP_CORTEX_M_ARCH
    // the OS clock, so the spin never measures itself with the rpp::TimePoint under test
    static uint64_t os_monotonic_ns() noexcept
    {
    #ifdef _WIN32
        static const int64_t freq = []
        {
            LARGE_INTEGER f;
            QueryPerformanceFrequency(&f);
            return f.QuadPart;
        }();
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return uint64_t(t.QuadPart / freq) * 1'000'000'000ull + uint64_t(t.QuadPart % freq) * 1'000'000'000ull / uint64_t(freq);
    #else
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return uint64_t(t.tv_sec) * 1'000'000'000ull + uint64_t(t.tv_nsec);
    #endif
    }
#endif

    void test::spin_sleep_for_us(uint64_t microseconds, bool full_spin) noexcept
    {
#if RPP_CORTEX_M_ARCH
        (void)full_spin; // always full spin on Cortex-M
        const uint32_t cpu_freq_mhz = SystemCoreClock / 1'000'000u;
#  ifdef DWT
        // the cycle counter runs only after a debugger or this code enables it
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        const uint32_t start_cycles = DWT->CYCCNT;
        const uint32_t wait_cycles = static_cast<uint32_t>(microseconds * cpu_freq_mhz);
        if (DWT->CYCCNT != start_cycles) // QEMU and a core with no cycle counter read a stopped counter
        {
            while ((DWT->CYCCNT - start_cycles) < wait_cycles)
            {
            }
            return;
        }
#  endif
        uint32_t loops = microseconds * (cpu_freq_mhz / 2);

        // an iteration takes no fewer cycles than the divisor above, so the spin never ends early
        asm volatile(
            ".syntax unified        \n"  // GCC reads Thumb-1 inline asm as divided syntax
            "1: subs %[l], %[l], #1 \n"  // Decrement loop
            "   bcs  1b             \n"  // Branch until the count passes zero, so a zero count ends at once
            : [l] "+r" (loops)
            :
            : "cc"
        );
#else
        const uint64_t end_ns = os_monotonic_ns() + microseconds * 1000ull;
        while (true)
        {
            const uint64_t now_ns = os_monotonic_ns();
            if (now_ns >= end_ns)
                break;

            // if we have more than win32 timeslice + suspend remaining, it's safe to sleep the thread
            constexpr unsigned int suspend_ms = 5;
            if (!full_spin && (end_ns - now_ns) > (16 + suspend_ms) * 1'000'000ull)
            {
                rpp::sleep_ms(suspend_ms);
            }
        }
#endif
    }

    void test::cleanup_all_tests()
    {
        get_mapped_state().unmap();
    }

    void test::set_verbosity(TestVerbosity verbosity)
    {
        state().verbosity = verbosity;
    }

    int test::add_test_func(strview name, test_func_type fn, 
                            size_t expectedExHash, bool autorun)
    {
        test_func* func = new test_func{};
        func->name = name;
        func->func = fn;
        func->expectedExType = expectedExHash;
        func->autorun = autorun;
        impl->test_functions.push_back(func);
        return static_cast<int>(impl->test_functions.size()) - 1;
    }

    int test::add_coro_test_func(strview name, coro_func_type fn,
                                 size_t expectedExHash, bool autorun)
    {
        test_func* func = new test_func{};
        func->name = name;
        func->coro_func = fn;
        func->is_coro = true;
        func->expectedExType = expectedExHash;
        func->autorun = autorun;
        impl->test_functions.push_back(func);
        return static_cast<int>(impl->test_functions.size()) - 1;
    }

    static void set_test_defaults()
    {
        for (test_info& t : state().global_tests)
        {
            if (!t.auto_run)
                t.test_enabled = false;
        }
    }

    static void enable_disable_tests(std::unordered_set<strview>& enabled,
                                     std::unordered_set<strview>& disabled)
    {
        TestVerbosity verb = state().verbosity;

        if (enabled.empty() && disabled.empty())
        {
            consolef(Red, "  No matching tests found for provided arguments!\n");
            for (test_info& t : state().global_tests) // disable all tests to trigger test report warnings
                t.test_enabled = false;
        }
        else if (!disabled.empty())
        {
            for (test_info& t : state().global_tests)
            {
                if (t.auto_run) { // only consider disabling auto_run tests
                    t.test_enabled = !disabled.contains(t.name);
                    if (!t.test_enabled && verb >= TestVerbosity::TestLabels)
                    {
                        consolef(Red, "  Disabled %s\n", t.name.to_cstr());
                    }
                }
            }
        }
        else if (!enabled.empty())
        {
            for (test_info& t : state().global_tests) // enable whatever was requested
            {
                t.test_enabled = enabled.contains(t.name);
                if (t.test_enabled && verb >= TestVerbosity::TestLabels)
                {
                    consolef(Green, "  Enabled %s\n", t.name.to_cstr());
                }
            }
        }
    }

    static void print_help()
    {
        consolef(Default, "Usage: test_runner [options] [testname] [testname.testcase]\n");
        consolef(Default, "Options:\n");
        consolef(Default, "  -h, --help        Print this help message\n");
        consolef(Default, "  -v, -vv           Increase verbosity level [none:0 default:1 -v:2 -vv:3]\n");
        consolef(Default, "  --verbosity=3     Set verbosity level [default:1(Summary) 2(Labels) 3(All)]\n");
        consolef(Default, "  -r, --repeat      Repeat tests until a failure occurs\n");
        consolef(Default, "  testname           Run test suite (loose match)\n");
        consolef(Default, "  -testname          Exclude test suite (loose match)\n");
        consolef(Default, "  test:testname      Run test suite (exact match)\n");
        consolef(Default, "  -test:testname     Exclude test suite (exact match)\n");
        consolef(Default, "  testname.testcase  Run a specific test case\n");
        consolef(Default, "  -testname.testcase Exclude a specific test case\n");
        consolef(Default, "  testname::testcase  Run a specific test case\n");
        consolef(Default, "  -testname::testcase Exclude a specific test case\n");
        consolef(Default, "  *                  Run all tests\n");
        consolef(Default, "  testname.*         Run all test cases in a suite\n");
        consolef(Default, "  testname -testname.testcase  Run all tests except a specific case\n");
    }

    // parses for any flags and removes the from the args vector
    static void parse_flags(std::vector<strview>& args)
    {
        for (auto it = args.begin(); it != args.end(); )
        {
            if (*it == "-h" || *it == "--help")
            {
                print_help();
                std::exit(0);
            }
            else if (it->starts_with("--verbosity"))
            {
                if (*it == "--verbosity") // --verbosity 3
                {
                    it = args.erase(it);
                    if (it == args.end()) break;
                    state().verbosity = (TestVerbosity)it->to_int();
                    it = args.erase(it);
                }
                else // --verbosity=3
                {
                    state().verbosity = (TestVerbosity)it->skip_after('=').to_int();
                    it = args.erase(it);
                }
            }
            else if (*it == "-v" || *it == "-vv")
            {
                // Summary is the default, so -v will bump it once, -vv will be super verbose
                state().verbosity = *it == "-v" ? TestVerbosity::TestLabels
                                                : TestVerbosity::AllMessages;
                it = args.erase(it);
            }
            else if (*it == "-r" || *it == "--repeat")
            {
                state().repeat = true;
                it = args.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    /**
     * Valid test arguments:
     * "test:mytest"  enables test with exact match
     * "-test:mytest" disables test with exact match
     * "mytest"     enables test with loose match
     * "-mytest"    disables test with loose match
     * "mytest.mycasefilter"  enables specific test.case*
     * "-mytest.mycasefilter" disable specific test.case*
     * "mytest::mycasefilter"  enables specific test.case*
     * "-mytest::mycasefilter" disable specific test.case*
     * "test:mytest.mycasefilter"  enables specific test.case with exact test match
     * "-test:mytest.mycasefilter" disable specific test.case with exact test match
     * "*" match all tests  
     * "mytest.*" match mytest and all cases
     * "math -math.numeric" enable all math tests except numeric 
     */
    static void select_tests_from_args(const std::vector<strview>& args)
    {
        // if arg is provided, we assume they are:
        // test:mytest or mytest or -test:mytest or -mytest
        // OR to run a specific test:  mytest.specifictest
        std::unordered_set<strview> enabled, disabled; // NOLINT
        for (strview arg : args)
        {
            strview testName = arg; // default is only test name
            strview specific;
            if (const char* doubleColon = arg.find("::"))
            {
                testName = strview{arg.str, doubleColon};
                specific = strview{doubleColon + 2, arg.end()}; // +2 to skip "::"
            }
            else if (const char* firstDot = arg.find('.'))
            {
                testName = strview{arg.str, firstDot};
                specific = strview{firstDot + 1, arg.end()}; // +1 to skip "."
            }

            bool disableTest = false;
            if (testName[0] == '-')
            {
                disableTest = true;
                testName.chomp_first();
            }

            const bool exactMatch = testName.starts_with("test:");
            const bool specificTest = specific.len > 0;
            testName = exactMatch ? testName.skip_after(':') : testName;
            LogTestLabel(
                if    (specificTest) consolef(Yellow, "Filtering specific tests '%.*s::*%.*s*'\n", testName.len, testName.str, specific.len, specific.str);
                else if (exactMatch) consolef(Yellow, "Filtering exact  tests '%.*s'\n", testName.len, testName.str);
                else                 consolef(Yellow, "Filtering substr tests '%.*s'\n", testName.len, testName.str);
            );

            bool match = false;
            for (test_info& t : state().global_tests)
            {
                if ((exactMatch && t.name.equalsi(testName)) ||
                    (!exactMatch && t.name.containsi(testName)))
                {
                    t.case_filters.push_back(specific);
                    if (disableTest) disabled.insert(t.name);
                    else              enabled.insert(t.name);
                    match = true;
                }
            }
            if (!match) {
                consolef(Red, "  No matching test for '%.*s'\n", testName.len, testName.str);
            }
        }
        enable_disable_tests(enabled, disabled);
    }

    static void enable_all_autorun_tests()
    {
        TestVerbosity verb = state().verbosity;
        if (verb >= TestVerbosity::TestLabels)
        {
            consolef(Green, "Running all AutoRun tests\n");
        }

        for (test_info& t : state().global_tests)
        {
            if (!t.auto_run && !t.test_enabled && verb >= TestVerbosity::AllMessages)
            {
                consolef(Yellow, "  Disabled NoAutoRun %s\n", t.name.to_cstr());
            }
        }
    }

    void run_all_marked_tests(test_results& results)
    {
        auto t1 = rpp::TimePoint::monotonic_now();
        for (test_info& t : state().global_tests)
        {
            if (t.test_enabled)
            {
                auto test = t.factory(t.name);
                if (!test->run_test(results, t.case_filters))
                {
                    results.tests_failed++;
                }
                results.tests_run++;
            }
        }

        auto t2 = rpp::TimePoint::monotonic_now();
        results.elapsed_time = t2 - t1;
    }

    static int print_final_summary(const test_results& results)
    {
        int numTests = results.tests_run;
        int failed = results.asserts_failed;
        if (failed > 0)
        {
            if (numTests == 1)
                consolef(Red, "\nWARNING: Test failed with %d assertions in %d/%d test cases! %s\n",
                              failed, results.test_cases_failed, results.test_cases_run, get_time_str(results.elapsed_time));
            else
                consolef(Red, "\nWARNING: %d/%d tests failed with %d assertions in %d/%d test cases! %s\n",
                               results.tests_failed, numTests, failed,
                               results.test_cases_failed, results.test_cases_run, get_time_str(results.elapsed_time));
            for (const test_failure* f : results.failures)
            {
                if (f->line) consolef(Red, "    %s:%d  %s::%s:  %s\n", f->file.data(), f->line, f->testname.data(), f->testcase.data(), f->message.data());
                else         consolef(Red, "    %s::%s: %s\n", f->testname.data(), f->testcase.data(), f->message.data());
            }
            consolef(Default, "\n");
            return failed;
        }
        if (numTests <= 0)
        {
            consolef(Yellow, "\nNOTE: No test suites were run! (out of %d available)\n\n", (int)state().global_tests.size());
            return 1;
        }
        if (numTests == 1)
        {
            consolef(Green, "\nSUCCESS: Test passed %d/%d test cases! %s\n\n",
                     results.test_cases_passed, results.test_cases_run, get_time_str(results.elapsed_time));
        }
        else
        {
            consolef(Green, "\nSUCCESS: All %d test suites with %d/%d test cases passed! %s\n\n",
                     numTests, results.test_cases_passed, results.test_cases_run, get_time_str(results.elapsed_time));
        }

    #if !RPP_BARE_METAL // a bare metal build has no thread pool and no process memory info
        // do final cleanup to sanity check memory usage
        rpp::thread_pool::global().clear_idle_tasks();
        rpp::string_buffer san;
        #if RPP_SANITIZERS
            #if RPP_ASAN
                san.write("+ASAN");
            #endif
            #if RPP_TSAN
                san.write("+TSAN");
            #endif
            #if RPP_UBSAN
                san.write("+UBSAN");
            #endif
        #endif
        rpp::proc_mem_info info = proc_current_mem_used();
        consolef(Default, "Memory used PHYS:%.2fMB VIRT:%.2fMB %s\n",
                 info.physical_mem_mb(), info.virtual_size_mb(), san.c_str());
    #endif
        return 0;
    }

    int test::run_tests(strview testNamePatterns)
    {
        char* patterns[128] = { nullptr };
        int npatterns = 0;
        patterns[npatterns++] = (char*)"";

        strview pattern;
        while (testNamePatterns.next_skip_empty(pattern, " \t"))
        {
            if (npatterns >= 128) LogError("Too many test patterns");
            else patterns[npatterns++] = (char*)pattern.data();
        }
        return run_tests(npatterns, patterns);
    }

    int test::run_tests(const char** testNamePatterns, int numPatterns)
    {
        char* patterns[128] = { nullptr };
        int npatterns = 0;
        patterns[npatterns++] = (char*)"";

        for (int i = 0; i < numPatterns; ++i)
        {
            if (npatterns >= 128) LogError("Too many test patterns");
            else patterns[numPatterns++] = (char*)testNamePatterns[i];
        }
        return run_tests(npatterns, patterns);
    }

    int test::run_tests()
    {
        char empty[1] = "";
        char* argv[1] = { empty };
        return run_tests(1, argv);
    }

    int test::run_tests(int argc, char* argv[])
    {
        #if RPP_MSVC_WIN && _CRTDBG_MAP_ALLOC
            _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF);
            _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_DEBUG);
        #endif
        #if RPP_GCC // for GCC, set a verbose terminate() handler
            std::set_terminate(__gnu_cxx::__verbose_terminate_handler);
        #endif

        // filter out invalid empty arguments
        std::vector<strview> args;
        for (int iarg = 1; iarg < argc; ++iarg)
        {
            strview arg = strview{argv[iarg]}.trim();
            if (arg) args.emplace_back(arg);
        }

        set_test_defaults();
        parse_flags(args);

        if (!args.empty())
            select_tests_from_args(args);
        else
            enable_all_autorun_tests();

        test_results results{};
        int returnCode = -1;
        try
        {
            while (true)
            {
                run_all_marked_tests(results);
                returnCode = print_final_summary(results);
                if (returnCode == 0 && state().repeat)
                {
                    // cleanup all state and go for another loop
                    results = {};
                    continue;
                }
                break;
            }
        }
        catch (const std::exception& e)
        {
            consolef(Red, "Unhandled exception while running tests: %s\n", e.what());
            return 1;
        }

        #if _WIN32 && _MSC_VER
            #if _CRTDBG_MAP_ALLOC
                _CrtDumpMemoryLeaks();
            #endif
        #endif
        return returnCode;
    }

} // namespace rpp

