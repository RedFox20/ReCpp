#pragma once
/**
 * Chainable and coroutine compatible futures, which own their shared state
 * Copyright (c) 2026, Jorma Rebane
 * Distributed under MIT Software License
 */
#include "config.h"
#include "future_types.h" // rpp::wait_result, rpp::coro_handle, rpp::suspend_never
#include "semaphore.h" // rpp::semaphore_once_flag
#include "delegate.h" // rpp::delegate, which an event loop runs
#include "traits.h" // rpp::task_return_t, rpp::first_arg_type
#include "debugging.h" // __assertion_failure, LogWarning
#include "timepoint.h" // rpp::Duration, rpp::TimePoint
#include <atomic>
#include <exception> // std::exception_ptr, std::terminate
#include <memory> // std::unique_ptr, std::construct_at, std::addressof
#include <stdexcept> // std::logic_error
#include <type_traits>
#include <utility> // std::move, std::forward, std::exchange
#include <vector>
// An exported compare of an exception_ptr with == or != crashes a gcc-14 importer, and <future> has one.
// So this header never reaches <future>, and it tests an exception_ptr as a bool. See BUGS.md B28

namespace rpp
{
    template<class T = void>
    class NODISCARD RPP_CORO_RETURN_TYPE RPP_CORO_LIFETIMEBOUND future;

    /// Matches an event loop which runs a posted delegate on its own thread, as rpp::event_loop does
    template<class Loop>
    concept IsEventLoop = requires(Loop& loop, rpp::delegate<void()>&& callback) { loop.post(std::move(callback)); };

    /// Matches `rpp::future<T>` by the return type of `get()`
    template<typename F>
    concept IsFuture = requires(F f) {
        requires std::is_same_v<F, rpp::future<decltype(f.get())>>;
    };

    /// Matches any type `IsFuture` rejects
    template<typename F>
    concept NotFuture = !IsFuture<F>;

    /// Matches a callable which takes no argument and returns a future
    template<typename F>
    concept IsFunctionReturningFuture = requires(F f)
    {
        requires IsFunction<F> && IsFuture<decltype(f())>;
    };

    /// Matches a callable which takes no argument and returns anything but a future
    template<typename F>
    concept IsFunctionNotReturningFuture = requires(F f)
    {
        requires IsFunction<F> && NotFuture<decltype(f())>;
    };

    namespace fut
    {
        /// A step which runs once, after the result it follows arrives
        struct continuation
        {
            virtual ~continuation() noexcept = default;

            /// Runs the step on this thread
            virtual void run() noexcept = 0;

            /// Takes ownership of the step, and runs it now or later on the thread which it belongs to
            virtual void start(bool may_run_here) noexcept { start_on_pool(may_run_here); }

            /// Runs the step here when `may_run_here`, which only a pool step sets, else as a new pool task
            RPPAPI void start_on_pool(bool may_run_here) noexcept;

            /// Same as start_on_pool(), but @returns false when the OS refuses the pool a thread, and the step never runs
            RPPAPI bool try_start_on_pool(bool may_run_here) noexcept;

            /// Runs the step as a pool task, then each step the depth cap postponed on this thread, and deletes each one
            /// A delegate which binds this method allocates nothing
            RPPAPI void run_pool_task() noexcept;
        };

        /// Runs `step` on a pool thread
        template<class Step>
        struct step_continuation final : continuation
        {
            Step step;
            explicit step_continuation(Step s) : step{std::move(s)} {}
            void run() noexcept override { step(); }
        };

        template<class Step>
        continuation* make_continuation(Step step)
        {
            return new step_continuation<Step>{std::move(step)};
        }

        /// Holds one T in place, which emplace() or `make()` builds, until reset() destroys it
        template<class T>
        struct holder
        {
            // a union member, so the owner decides when it ends
            union { std::remove_const_t<T> obj; }; // non-const, because libstdc++ 15 std::construct_at() rejects a const T*
            bool alive = false;

            holder() noexcept {}
            template<class Make> explicit holder(const Make& make) : obj(make()), alive{true} {}
            holder(const holder&) = delete;
            holder& operator=(const holder&) = delete;
            ~holder() noexcept { if (alive) obj.~T(); }

            /// Builds the object in place. A constructor which throws leaves the holder empty
            template<class... Args>
            void emplace(Args&&... args) { std::construct_at(std::addressof(obj), std::forward<Args>(args)...); alive = true; }

            /// Destroys the object, once
            void reset() noexcept { if (alive) { alive = false; obj.~T(); } }
        };

        /// The value of a future<void> is only the flag
        template<>
        struct holder<void>
        {
            bool alive = false;
            void emplace() noexcept { alive = true; }
        };

        /// The result which one promise publishes and one future collects
        template<class T>
        struct future_state
        {
            static constexpr int CLAIMED = 1; // one publisher owns the result
            static constexpr int READY = 2; // the result is out
            static constexpr int WAITER = 4; // a thread blocks on `done`
            static constexpr int FUTURE_REF = 1; // the reference of the one future
            static constexpr int RETRIEVED = 2; // get_future() gave the future, and this stays set
            static constexpr int PROMISE_REF = 4; // the reference of each promise copy

            rpp::semaphore_once_flag done; // wakes a thread which blocks on the result, only after it set WAITER
            std::atomic_int status { 0 };
            std::atomic_int refs { PROMISE_REF };
            std::atomic<void*> next { nullptr }; // the step which follows the result, or this state after the result is out
            std::exception_ptr error;
            holder<T> value;

            /// @returns true for the one publisher which may store the result
            bool claim() noexcept
            {
                // acq_rel pairs with unclaim(), so the next publisher sees what a failed store left behind
                return (status.fetch_or(CLAIMED, std::memory_order_acq_rel) & CLAIMED) == 0;
            }

            /// @returns true after a publisher claimed the result. A stale false only sends the caller to claim()
            bool claimed() const noexcept { return (status.load(std::memory_order_relaxed) & CLAIMED) != 0; }

            /// Frees the claim after a store which threw, so the result still takes a value or an exception
            void unclaim() noexcept { status.fetch_and(~CLAIMED, std::memory_order_release); }

            /// @returns true after the result arrived, without a block
            bool ready() const noexcept { return (status.load(std::memory_order_acquire) & READY) != 0; }

            /// @returns true when this thread must block on `done`, because the result has not arrived
            bool must_block() noexcept
            {
                // acq_rel pairs with finish(), so either finish() sees WAITER and wakes this thread, or this thread sees READY
                return !ready() && (status.fetch_or(WAITER, std::memory_order_acq_rel) & READY) == 0;
            }

            /// Drops the reference `ref`, and deletes the state after the last one
            void release(int ref) noexcept
            {
                // acq_rel, so the owner which deletes sees every write of the other owners
                if ((refs.fetch_sub(ref, std::memory_order_acq_rel) & ~RETRIEVED) == ref)
                    delete this;
            }

            /// Takes the reference of the one future. @returns false when a promise copy already gave it
            bool retrieve() noexcept
            {
                int old = PROMISE_REF; // the usual refs, so the first CAS needs no load. Relaxed, as the promise owns the state
                do { if (old & RETRIEVED) return false; }
                while (!refs.compare_exchange_weak(old, old + RETRIEVED + FUTURE_REF, std::memory_order_relaxed));
                return true;
            }

            /// @returns true after get_future() gave the future
            bool retrieved() const noexcept { return (refs.load(std::memory_order_relaxed) & RETRIEVED) != 0; }

            /// Drops a promise copy while another one remains. @returns false for the last copy, which keeps its reference
            bool drop_copy() noexcept
            {
                int old = refs.load(std::memory_order_relaxed);
                while (old >= 2 * PROMISE_REF) // a CAS, so two copies which end together never both skip the last copy
                    if (refs.compare_exchange_weak(old, old - PROMISE_REF, std::memory_order_acq_rel, std::memory_order_relaxed))
                        return true;
                return false;
            }

            /// Attaches the step which follows. @returns false when the result is already out, so `c` stays with the caller
            bool attach(continuation* c) noexcept
            {
                void* none = nullptr;
                // acq_rel pairs with finish(), so either finish() starts `c`, or this thread sees the result
                return next.compare_exchange_strong(none, c, std::memory_order_acq_rel, std::memory_order_acquire);
            }

            /// Wakes a waiter, then starts the step which follows, inline on this pool step when `inline_next`
            void finish(bool inline_next) noexcept
            {
                if ((status.fetch_or(READY, std::memory_order_acq_rel) & WAITER) != 0)
                    done.notify_all();
                if (void* c = next.exchange(this, std::memory_order_acq_rel))
                    static_cast<continuation*>(c)->start(inline_next);
            }

            /// Moves the result out and leaves no copy of the error, then drops the reference of the future. See BUGS.md C31
            T take()
            {
                struct release_on_exit { future_state* s; ~release_on_exit() noexcept { s->release(FUTURE_REF); } } ref { this };
                if constexpr (std::is_void_v<T>) { if (!error) return; }
                else if (value.alive) return std::move(value.obj);
                std::rethrow_exception(std::exchange(error, nullptr)); // libc++ 18 copies an exception_ptr on a move
            }
        };

        /// Starts `c` after the result of `s` arrives. An invalid future, or a result which is already out, starts it now
        /// @param may_run_here lets a result which is already out run `c` inline on this pool step
        template<class T>
        void start_after(future_state<T>* s, continuation* c, bool may_run_here = false) noexcept
        {
            if (!s || !s->attach(c))
                c->start(may_run_here);
        }
    }


    /// The producer half of an rpp::future, which publishes one value or one exception. Its copies share one state
    template<class T>
    class promise
    {
    protected:
        fut::future_state<T>* state = new fut::future_state<T>{};
        bool inline_next = false; // a caller may publish under a lock, so only a pool step runs the next step inline

    public:
        promise() = default;
        promise(promise&& p) noexcept : state{std::exchange(p.state, nullptr)}, inline_next{p.inline_next} {}

        /// Shares the state, so each copy can publish the result or give the one future
        promise(const promise& p) noexcept : state{p.state}, inline_next{p.inline_next}
        {
            if (state) state->refs.fetch_add(fut::future_state<T>::PROMISE_REF, std::memory_order_relaxed);
        }

        /// Abandons the state this promise holds, as the destructor does, then takes the state of `p`
        promise& operator=(promise&& p) noexcept
        {
            if (this != &p)
            {
                abandon();
                state = std::exchange(p.state, nullptr);
                inline_next = p.inline_next;
            }
            return *this;
        }

        /// Abandons the state this promise holds, as the destructor does, then shares the state of `p`
        promise& operator=(const promise& p) noexcept { return *this = promise{p}; }

        /// The last copy publishes the stored result, or a std::logic_error to a future which got none
        ~promise() noexcept { abandon(); }

        /// @returns the future which receives the result. Throws std::logic_error when this copy or another one gave it
        RPP_CORO_WRAPPER future<T> get_future()
        {
            if (!state || !state->retrieve()) throw std::logic_error{"rpp::promise has no future to give"};
            return future<T>{state};
        }

        /// Stores the value and wakes the waiter. Throws std::logic_error when a publisher came first, as std::promise does
        template<class... Args>
        void set_value(Args&&... args)
        {
            store(std::forward<Args>(args)...);
            publish();
        }

        /// Stores the exception which get() rethrows, and wakes the waiter. Throws std::logic_error as set_value() does
        void set_exception(std::exception_ptr e)
        {
            fut::future_state<T>& s = claim();
            s.error = std::exchange(e, nullptr); // libc++ 18 copies an exception_ptr on a move, see BUGS.md C32
            s.finish(inline_next);
        }

    protected:
        // two threads may race to publish, so only the one which claims the state stores the result
        fut::future_state<T>& claim()
        {
            if (!state || !state->claim()) throw std::logic_error{"rpp::promise already published its result, or it moved"};
            return *state;
        }

        /// Claims the state and stores the value, which nobody sees until publish()
        template<class... Args>
        void store(Args&&... args)
        {
            fut::future_state<T>& s = claim();
            try { s.value.emplace(std::forward<Args>(args)...); }
            catch (...) { s.unclaim(); throw; }
        }

        /// Wakes the waiter of the stored value, and starts the step which follows
        void publish() noexcept { state->finish(inline_next); }

        void abandon() noexcept
        {
            fut::future_state<T>* s = std::exchange(state, nullptr);
            if (!s) return;
            if (s->claimed()) { s->release(s->PROMISE_REF); return; } // a publisher came, so no copy publishes
            if (s->drop_copy()) return; // another copy remains, so the last one publishes
            if (s->claim()) // the last copy publishes the stored result, or the error below
            {
                if (s->retrieved() && !s->value.alive && !s->error)
                    s->error = std::make_exception_ptr(std::logic_error{"rpp::promise released its state with no result"});
                s->finish(inline_next);
            }
            s->release(s->PROMISE_REF);
        }
    };


    namespace fut
    {
        /// The promise of a step. On a pool step, it runs the next step inline when it publishes
        template<class T>
        struct step_promise : promise<T>
        {
            explicit step_promise(bool pool_step = true) { this->inline_next = pool_step; }
            using promise<T>::store;
            using promise<T>::publish;
            using promise<T>::inline_next;
        };

        /// The input of a step which follows no result, as the task of async() does
        struct no_input { void detach() noexcept {} };

        /// Runs its body on the result it follows, destroys the body, then publishes what the body returned
        template<class In, class R, class Body>
        struct step_node : continuation
        {
            In input; // the future this step follows
            step_promise<R> output;
            holder<Body> body; // built in place, so the step never moves it

            template<class Make>
            step_node(In in, step_promise<R>&& out, const Make& make)
                : input{std::move(in)}, output{std::move(out)}, body{make} {}

            // a step which never ran leaves its input unread, so no dropped error fails an assertion
            ~step_node() noexcept override { input.detach(); }

            void start(bool may_run_here) noexcept override
            {
                if (!this->try_start_on_pool(may_run_here))
                    fail_start();
            }

            // out of line, so the start of each step stays small
            NOINLINE void fail_start() noexcept
            {
                body.reset();
                output.inline_next = false; // the next step must not run on this thread, which may hold a lock
                output.set_exception(std::make_exception_ptr(std::runtime_error{"the OS refused a pool thread"}));
                delete this;
            }

            void run() noexcept override
            {
                std::exception_ptr error; // publishes after the catch ends, so this thread keeps no reference, see BUGS.md C32
                try
                {
                    if constexpr (std::is_void_v<R>) { body.obj(input); output.store(); }
                    else output.store(body.obj(input));
                }
                catch (...) { error = std::current_exception(); }
                body.reset(); // the owner of the step frees it late, so the body ends before the publish
                if (error) output.set_exception(std::exchange(error, nullptr));
                else output.publish();
            }
        };

        /// A step which runs on the thread of `loop`. Its promise starts the next step as a pool task
        template<class Loop, class In, class R, class Body>
        struct loop_step_node final : step_node<In, R, Body>
        {
            Loop* loop;

            template<class Make>
            loop_step_node(Loop& l, In in, step_promise<R>&& out, const Make& make)
                : step_node<In, R, Body>{std::move(in), std::move(out), make}, loop{&l} {}

            void start(bool /*may_run_here*/) noexcept override
            {
                // the delegate owns the step, so a loop which drops the delegate still ends the promise of the step
                loop->post([self=std::unique_ptr<continuation>{this}] { self->run(); });
            }
        };

        /// @returns a step after `in`, whose body `make()` builds in place, so the step never moves the body
        /// A `loop` runs the step on its own thread
        template<class In, class R, class Make, class... Loop>
        continuation* make_step(In in, step_promise<R>&& out, const Make& make, Loop&... loop)
        {
            using Body = std::invoke_result_t<const Make&>;
            if constexpr (sizeof...(Loop) == 0) return new step_node<In, R, Body>{std::move(in), std::move(out), make};
            else return new loop_step_node<Loop..., In, R, Body>{loop..., std::move(in), std::move(out), make};
        }

        // the analyzer skips the promise constructor of a coroutine frame, so it reads `state` as uninitialized
        // NOLINTBEGIN(clang-analyzer-core.CallAndMessage)

        /// Coroutine hooks of future<T>. ~promise() publishes after the locals end, but before the parameters do.
        /// So it keeps `inline_next` false, and the next step starts as a pool task outside the frame
        template<class T>
        struct coro_promise_base : promise<T>
        {
            RPP_CORO_WRAPPER future<T> get_return_object() { return this->get_future(); }
            rpp::suspend_never initial_suspend() const noexcept { return {}; }
            rpp::suspend_never final_suspend() const noexcept { return {}; }
            void unhandled_exception() noexcept { this->state->error = std::current_exception(); }
        };

        /// Stores the value of `co_return value`
        template<class T>
        struct coro_promise : coro_promise_base<T>
        {
            void return_value(const T& value) { this->state->value.emplace(value); }
            void return_value(T&& value) { this->state->value.emplace(std::move(value)); }
        };

        /// Stores the empty result of `co_return`
        template<>
        struct coro_promise<void> : coro_promise_base<void>
        {
            void return_void() noexcept { this->state->value.emplace(); }
        };
        // NOLINTEND(clang-analyzer-core.CallAndMessage)

        /// The result of `Task` on the value of a future<T>. It has no type when `Task` cannot take that value
        template<class T, class Task> struct step_result : std::invoke_result<Task&, T> {};
        template<class Task> struct step_result<void, Task> : std::invoke_result<Task&> {}; // a future<void> has no value

        /// The decayed result of a step
        template<class T, class Task>
        using next_t = std::decay_t<typename step_result<T, Task>::type>;

        /// Rethrows `e`, because no handler takes it
        template<class R>
        R handle(const std::exception_ptr& e) { std::rethrow_exception(e); }

        /// Passes `e` to the first handler whose argument type matches, as a chain of catch blocks does
        template<class R, class Handler, class... Rest>
        R handle(const std::exception_ptr& e, Handler& handler, Rest&... rest)
        {
            try { std::rethrow_exception(e); }
            catch (first_arg_type<Handler>& ex)
            {
                if constexpr (std::is_void_v<R>) (void)handler(ex);
                else return handler(ex);
            }
            catch (...) { return handle<R>(e, rest...); }
        }

        /// Passes `e` to the first handler which matches, and logs a warning when no handler takes it
        /// @note LogError() asserts in a debug build, which stops the program
        template<class... Handlers>
        void handle_or_log(const std::exception_ptr& e, Handlers&... handlers) noexcept
        {
            try { handle<void>(e, handlers...); }
            catch (const std::exception& ex) { LogWarning("continue_with() ignores an unhandled exception: %s", ex.what()); }
            catch (...) { LogWarning("continue_with() ignores an unhandled exception of an unknown type"); }
        }
    }


    /**
     * A chainable and awaitable result, which owns its shared state and never names a std future.
     *
     * Chain the steps on the thread pool:
     * @code
     *     rpp::async([=]{
     *         return downloadZipFile(url);
     *     }).then([=](std::string zipPath) {
     *         return extractContents(zipPath);
     *     }).continue_with([=](std::string extractedDir) {
     *         jobComplete(extractedDir);
     *     });
     * @endcode
     *
     * Or await each step in a coroutine. It publishes its result before its parameters end,
     * so `get()` can return before the destructor of a parameter runs:
     * @code
     *     rpp::future<void> downloadAndExtract(std::string url)
     *     {
     *         std::string zipPath = co_await rpp::async([=]{ return downloadZipFile(url); });
     *         std::string extractedDir = co_await rpp::async([=]{ return extractContents(zipPath); });
     *         jobComplete(extractedDir);
     *     }
     * @endcode
     *
     * Or run a step on the thread of an event loop. The loop runs its steps one at a time,
     * so the state they share needs no mutex:
     * @code
     *     rpp::async([=]{
     *         return downloadZipFile(url);
     *     }).continue_with(uiLoop, [=](std::string zipPath) {
     *         showDownloadedFile(zipPath); // runs on the thread of uiLoop
     *     });
     * @endcode
     */
    template<class T>
    class NODISCARD RPP_CORO_RETURN_TYPE future
    {
        fut::future_state<T>* state = nullptr;

        friend class promise<T>;
        template<class> friend class future;
        explicit future(fut::future_state<T>* s) noexcept : state{s} {}

    public:
        using value_type = T;
        using promise_type = fut::coro_promise<T>;

        future() noexcept = default;
        future(future&& f) noexcept : state{std::exchange(f.state, nullptr)} {}
        future& operator=(future&& f) noexcept
        {
            if (this != &f)
            {
                drop();
                state = std::exchange(f.state, nullptr);
            }
            return *this;
        }

        /// Collects a ready result, and a stored exception fails an assertion. An unready future terminates as unawaited
        ~future() noexcept { drop(); }

        /// @returns true while this future holds a state, which get() consumes
        bool valid() const noexcept { return state != nullptr; }

        /// @returns true when the result arrived, without a block
        bool await_ready() const noexcept { return state && state->ready(); }

        /// Blocks until the result arrives. Throws std::logic_error on an invalid future
        void wait() const
        {
            fut::future_state<T>& s = checked();
            if (s.must_block()) s.done.wait();
        }

        /// @returns wait_result::finished when the result arrives before the timeout
        wait_result wait_for(rpp::Duration timeout) const
        {
            fut::future_state<T>& s = checked();
            if (!s.must_block()) return wait_result::finished;
            return s.done.wait(timeout) == rpp::semaphore::notified ? wait_result::finished : wait_result::timeout;
        }

        /// @returns wait_result::finished when the result arrives before the deadline
        wait_result wait_until(const rpp::TimePoint& until) const
        {
            return wait_for(until - rpp::TimePoint::monotonic_now());
        }

        /// Blocks for the result and returns it, or rethrows its exception. The future is invalid afterwards
        T get()
        {
            wait();
            return std::exchange(state, nullptr)->take(); // invalid from here on, also when take() rethrows
        }

        /// Collects a finished result without a block. @returns false while the result has not arrived
        bool collect_ready(T* result = nullptr) { return await_ready() && collect_wait(result); }

        /// Blocks for the result, and stores it in `*result` when given. @returns false on an invalid future
        bool collect_wait(T* result = nullptr)
        {
            if (!valid()) return false;
            if constexpr (std::is_void_v<T>) get();
            else if (result) *result = get();
            else (void)get();
            return true;
        }

        /**
         * Continues with `task` after the result arrives. It takes the result, or no argument after a future<void>.
         * `task` runs inline on the pool thread of the step which published the result, else as a new pool task.
         * Each handler takes one exception type, and the first handler which matches recovers the chain.
         * @code
         *     rpp::async([=]{
         *         return loadScene(file);
         *     }).then([=](Scene scene) {
         *         return showScene(scene);
         *     }, [=](const scene_load_failed& e) {
         *         return showDefaultScene(); // recover
         *     });
         * @endcode
         * @returns a future which receives the result of `task`, or of the handler which recovered
         * @note The step moves a temporary `task` once, and each temporary handler once
         */
        template<typename Task, typename... Handlers> requires (!IsEventLoop<Task>)
        RPP_CORO_WRAPPER RPP_CORO_DISABLE_LIFETIMEBOUND
        auto then(Task task, Handlers... handlers) noexcept -> future<fut::next_t<T, Task>>
        {
            return add_step<fut::next_t<T, Task>>([&] { return recovering(std::move(task), std::move(handlers)...); });
        }

        /// Continues with `task` on the thread of `loop`, as the other then() does on the pool. `loop` must outlive the chain
        template<IsEventLoop Loop, typename Task, typename... Handlers>
        RPP_CORO_WRAPPER RPP_CORO_DISABLE_LIFETIMEBOUND
        auto then(Loop& loop RPP_LIFETIMEBOUND, Task task, Handlers... handlers) noexcept -> future<fut::next_t<T, Task>>
        {
            return add_step<fut::next_t<T, Task>>([&] { return recovering(std::move(task), std::move(handlers)...); }, loop);
        }

        /// Follows this future with `next`, and parks no thread. @returns a future which receives the result of `next`
        template<typename U>
        RPP_CORO_WRAPPER RPP_CORO_DISABLE_LIFETIMEBOUND auto then(future<U>&& next) noexcept -> future<U>
        {
            return forward_after(std::move(next), /*stop_on_error*/true);
        }

        /**
         * @brief Downcasts this future into a future<void>, which waits for the chain and drops the value
         * @code
         *     co_await rpp::async(operation1).then(operation2).then();
         * @endcode
         */
        RPP_CORO_WRAPPER RPP_CORO_DISABLE_LIFETIMEBOUND future<void> then() noexcept
        {
            if constexpr (std::is_void_v<T>) return std::move(*this);
            else return add_step<void>([] { return [](future& f) { (void)f.get(); }; });
        }

        /// Runs `task` with the result as then() does, and returns no future. This future is invalid afterwards
        /// @note An error which no handler takes goes to LogWarning(), because a failed task must not stop the program
        template<typename Task, typename... Handlers> requires (!IsEventLoop<Task>)
        void continue_with(Task task, Handlers... handlers) noexcept
        {
            add_step<void>([&] { return ignoring_result(std::move(task), std::move(handlers)...); }).detach();
        }

        /// Runs `task` with the result on the thread of `loop`, and returns no future. `loop` must outlive the chain
        template<IsEventLoop Loop, typename Task, typename... Handlers>
        void continue_with(Loop& loop, Task task, Handlers... handlers) noexcept
        {
            add_step<void>([&] { return ignoring_result(std::move(task), std::move(handlers)...); }, loop).detach();
        }

        /// Abandons the result, so the destructor does not terminate on it. Nobody sees the exception of the result
        void detach() noexcept { if (state) state->release(state->FUTURE_REF); state = nullptr; }

        /**
         * @brief Runs `task` after this future, so the chain runs in sequence. An invalid future starts `task` at once.
         * @returns this future, which receives the result of `task`. The chain drops the error of every earlier task
         * @code
         *     rpp::future<void> tasks;
         *     tasks.chain_async([&]{ task1(); }).chain_async([&]{ task2(); });
         *     tasks.get(); // waits for task2, which ran after task1
         * @endcode
         */
        template<typename Task>
        future& chain_async(Task task) noexcept
        {
            *this = add_step<T>([&] { return [task=std::move(task)](future& f) mutable -> T { f.detach(); return task(); }; });
            return *this;
        }

        /// Chains `next` after this future. An invalid future becomes `next`. @returns this future
        future& chain_async(future&& next) noexcept
        {
            if (valid()) *this = forward_after(std::move(next), /*stop_on_error*/false);
            else *this = std::move(next);
            return *this;
        }

        /// Resumes `cont` after the result arrives, as then() runs a task. @returns false when `cont` goes on at once
        bool await_suspend(rpp::coro_handle<> cont) noexcept
        {
            if (!valid()) return false; // resumes at once, so await_resume throws
            fut::continuation* resume = fut::make_continuation([cont] { cont.resume(); });
            if (state->attach(resume)) return true; // the publisher resumes `cont`, maybe before this line returns
            delete resume;
            return false; // the result arrived meanwhile
        }

        /// @returns the result, or rethrows its exception
        T await_resume() { return get(); }

    private:
        friend class event_loop; // attaches a continuation which resumes on the loop thread

        fut::future_state<T>& checked() const
        {
            if (!state) throw std::logic_error{"rpp::future is invalid, so it has no result"};
            return *state;
        }

        template<typename Task>
        decltype(auto) forward_to(Task& task)
        {
            if constexpr (std::is_void_v<T>) { get(); return task(); }
            else return task(get());
        }

        // the step of then(): passes the result to `task`, or the error to the first handler which matches
        template<typename Task, typename... Handlers>
        static auto recovering(Task&& task, Handlers&&... handlers)
        {
            using R = fut::next_t<T, Task>;
            return [task=std::forward<Task>(task), ...handlers=std::forward<Handlers>(handlers)](future& f) mutable -> R
            {
                try { return f.forward_to(task); }
                catch (...) { return fut::handle<R>(std::current_exception(), handlers...); }
            };
        }

        // the step of continue_with(): passes the result to `task`, drops what it returns, and logs an unhandled error
        template<typename Task, typename... Handlers>
        static auto ignoring_result(Task&& task, Handlers&&... handlers)
        {
            return [task=std::forward<Task>(task), ...handlers=std::forward<Handlers>(handlers)](future& f) mutable
            {
                try { (void)f.forward_to(task); }
                catch (...) { fut::handle_or_log(std::current_exception(), handlers...); }
            };
        }

        // after this result arrives, runs the body which `make()` builds. @returns a future of what the body returns
        // the body owns every value which `make` captures by reference, so the future borrows no argument
        template<class R, class Make, class... Loop>
        RPP_CORO_WRAPPER RPP_CORO_DISABLE_LIFETIMEBOUND future<R> add_step(Make make, Loop&... loop) noexcept
        {
            fut::step_promise<R> p { sizeof...(Loop) == 0 }; // a loop step starts the next step as a pool task
            future<R> next = p.get_future();
            fut::future_state<T>* s = state;
            fut::start_after(s, fut::make_step(std::move(*this), std::move(p), make, loop...));
            return next;
        }

        // after this result arrives, `next` publishes into the future this returns. `stop_on_error` lets an error end the chain
        template<class U>
        RPP_CORO_WRAPPER future<U> forward_after(future<U>&& next, bool stop_on_error) noexcept
        {
            fut::step_promise<U> p;
            future<U> result = p.get_future();
            fut::future_state<T>* s = state;
            auto step = [f=std::move(*this), n=std::move(next), p=std::move(p), stop_on_error]() mutable noexcept
            {
                std::exception_ptr error; // publishes after the catch ends, see BUGS.md C32
                try { (void)f.get(); }
                catch (...) { if (stop_on_error) error = std::current_exception(); }
                if (!error)
                {
                    fut::future_state<U>* ns = n.state; // a result of `n` which is already out publishes on this pool step
                    fut::start_after(ns, fut::make_step(std::move(n), std::move(p), [] {
                        return [](future<U>& in) -> U { return in.get(); };
                    }), true);
                }
                else
                {
                    n.detach(); // the chain fails with this error, so nobody awaits `next`
                    p.set_exception(std::exchange(error, nullptr));
                }
            };
            fut::start_after(s, fut::make_continuation(std::move(step)));
            return result;
        }

        void drop() noexcept
        {
            if (!state) return;
            if (state->ready())
            {
                try { (void)get(); }
                catch (const std::exception& e) { __assertion_failure("rpp::future<T> dropped an exception: %s", e.what()); }
                catch (...) { __assertion_failure("rpp::future<T> dropped an exception of an unknown type"); }
            }
            else
            {
                // fail fast: std::future blocks here in silence, and that hides the missing await
                __assertion_failure("nobody awaited this rpp::future<T> before it ended");
                std::terminate();
            }
        }
    };


    /**
     * Runs `task` on the rpp::thread_pool. The step moves a temporary `task` once.
     * @returns a future which receives the return value of `task`, or the exception it throws
     */
    template<typename Task>
    RPP_CORO_WRAPPER auto async(Task task) noexcept -> future<task_return_t<Task>>
    {
        using R = task_return_t<Task>;
        fut::step_promise<R> p;
        future<R> f = p.get_future();
        fut::make_step(fut::no_input{}, std::move(p), [&] {
            return [task=std::move(task)](fut::no_input&) mutable -> R { return task(); };
        })->start(false);
        return f;
    }

    /// @returns a future which already holds `value`
    template<typename T>
    RPP_CORO_WRAPPER future<T> ready_future(T value)
    {
        promise<T> p;
        p.set_value(std::move(value)); // publishes first, so a throwing move leaves no future to terminate on
        future<T> f = p.get_future();
        return f;
    }

    /// @returns a future<void> which already finished
    RPP_CORO_WRAPPER inline future<void> ready_future()
    {
        promise<void> p;
        future<void> f = p.get_future();
        p.set_value();
        return f;
    }

    /// @returns a future whose get() rethrows the exception `e` points at
    template<typename T>
    RPP_CORO_WRAPPER future<T> exceptional_future(std::exception_ptr e)
    {
        promise<T> p;
        future<T> f = p.get_future();
        p.set_exception(std::exchange(e, nullptr)); // the caller may destroy `e` late, see BUGS.md C32
        return f;
    }

    /// @returns a future whose get() throws `e`
    template<typename T, typename E>
    RPP_CORO_WRAPPER future<T> exceptional_future(E e)
    {
        return rpp::exceptional_future<T>(std::make_exception_ptr(std::move(e)));
    }

    /// Blocks until every future holds its result, and collects none of them
    template<typename T>
    void wait_all(const std::vector<future<T>>& futures)
    {
        for (const future<T>& f : futures)
            f.wait();
    }

    namespace fut
    {
        /// Collects every future, then rethrows the first exception, so the vector keeps no valid future
        template<class T, class Collect>
        void collect_all(std::vector<future<T>>& futures, const Collect& collect)
        {
            std::exception_ptr first;
            for (future<T>& f : futures)
            {
                try { collect(f); }
                catch (...) { if (!first) first = std::current_exception(); }
            }
            if (first) std::rethrow_exception(first);
        }
    }

    /// @returns every result in order. Collects every future, then rethrows the first exception
    template<typename T>
    std::vector<T> get_all(std::vector<future<T>>& futures)
    {
        std::vector<T> all;
        all.reserve(futures.size());
        fut::collect_all(futures, [&](future<T>& f) { all.emplace_back(f.get()); });
        return all;
    }

    /// Blocks until every future finishes. Collects every future, then rethrows the first exception
    inline void get_all(std::vector<future<void>>& futures)
    {
        fut::collect_all(futures, [](future<void>& f) { f.get(); });
    }

    /// Launches every task before collecting its result. Collects every future before rethrowing an exception
    template<typename U, typename Launcher>
        requires std::is_same_v<std::invoke_result_t<const Launcher&, U&>, future<void>>
    void run_tasks(std::vector<U>& items, const Launcher& launch)
    {
        std::vector<future<void>> futures;
        futures.reserve(items.size());
        try
        {
            for (U& item : items) futures.emplace_back(launch(item));
        }
        catch (...)
        {
            try { get_all(futures); } catch (...) {} // drain launched tasks before their borrowed items end
            throw;
        }
        get_all(futures);
    }
} // namespace rpp
