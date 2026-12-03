/**
 * Chainable and coroutine compatible futures, which own their shared state
 * Copyright (c) 2026, Jorma Rebane
 * Distributed under MIT Software License
 */
#include "async.h"
#include "thread_pool.h" // rpp::thread_pool::try_parallel_task_detached
#include <utility> // std::exchange

namespace rpp::fut
{
    // each result a step publishes nests the next step one level deeper, so a longer chain continues after the stack unwinds
    static constexpr int MAX_NESTED_STEPS = 32;

    // the steps this thread runs inside each other. A thread outside the pool runs none
    static thread_local int nested_steps = 0;

    // a step which the depth cap postponed, so the pool task runs it after the stack unwinds
    static thread_local continuation* deferred = nullptr;

    static void run_step(continuation* c) noexcept
    {
        ++nested_steps;
        c->run();
        delete c;
        --nested_steps;
    }

    void continuation::run_pool_task() noexcept
    {
        for (continuation* c = this; c; c = std::exchange(deferred, nullptr))
            run_step(c);
    }

    // out of line, so the delegate and its stack frame stay off the inline path of try_start_on_pool
    static NOINLINE bool start_pool_task(continuation* c) noexcept
    {
        return thread_pool::global().try_parallel_task_detached(rpp::delegate<void()>{c, &continuation::run_pool_task});
    }

    bool continuation::try_start_on_pool(bool may_run_here) noexcept
    {
        if (may_run_here && nested_steps < MAX_NESTED_STEPS)
            run_step(this);
        else if (may_run_here && !deferred)
            deferred = this;
        else
            return start_pool_task(this);
        return true;
    }

    void continuation::start_on_pool(bool may_run_here) noexcept
    {
        if (!try_start_on_pool(may_run_here))
            std::terminate(); // this step has no future to take the error
    }
}
