---
name: recpp-review
description: Review a ReCpp change against the project rules. It checks proven tests, speed, platform coverage, lifetimes, comments, STE wording, one statement per line and the build gates. Runs in the recpp-reviewer subagent. Also invocable as /recpp-review.
---

# recpp-review

Review a ReCpp change. Report every rule it breaks, with the file, the line, the
rule id, and the smallest fix. Do not rewrite the change during the review.

Run the review in the `recpp-reviewer` subagent. The subagent reads this file and
returns the findings. Use the main session only to apply the fixes the review asks
for.

## Why these rules exist

ReCpp replaces the slow and inflexible parts of the standard library. A user who
pays for a heavy or slow ReCpp path gains nothing, and uses `std::` directly. Every
rule below protects that one claim: lighter and faster than the alternative.

Read a slow cleanup, a slow sync, or a multi-second wait as a design defect in the
library, not as a timeout to tune. Report it as a defect and name the path.

## Input

Default target: the working tree and the branch.

```bash
git status --short
git diff                  # unstaged
git diff --cached         # staged
git diff master...HEAD    # the whole branch
```

A path, a commit range, or a PR number replaces the default.

## Rules

Cite one rule id per finding.

### R1. Every new feature and every bug fix carries a test

Tests live in `tests/`. A new public symbol also needs a README.md row and a run
of `python3 update_doc_linerefs.py`.

- Block a `src/rpp/` change which adds behavior and touches no test file.
- One test case must fail without the change. Say which case that is.
- A bug fix needs a case which replicates the bug, not a case which repeats an
  existing path.

**"It fails without the fix" is a measurement, not a claim.** A case which nobody
reverted is not a regression test. It is a case which happens to pass.

- Revert the fix hunk alone, not the whole change. Run the case. Record the rate:
  `3/3`, or `5/5 under ASAN`. Put that rate in the commit message.
- One run proves nothing for a race or a lifetime case. Run it at least three times.
- Read the failure text. A case which fails for the wrong reason pins nothing, and
  it still passes the revert.
- A revert which leaves every new case green means the change has no test. Two
  shapes cause that. The case reached a different code path than the one the fix
  touched. Or the premise the case rests on is false, so the assertion never
  depended on the fix at all.
- Block a change whose diff moves a behavior no case reaches. Name the function.
- A check through the API under test can share its bug. Add a second check through an
  independent path, such as the raw bytes under `bit_array::isSet()`.

### R2. Tests stay fast

The whole suite runs 512 cases in about 4.3 seconds, and 5.5 seconds under TSAN.
Protect that number.

- A case over 100ms needs a reason in the review. A case over 500ms is a defect.
- Make a slow case fast, and keep it in the default run. `TestCaseNoAutorun` is only for a case
  which needs gigabytes of memory or a 32-bit target,
  or for the body of a child-process case. Measure the hit rate after you shrink a race case.
- Sleeps in this repo are 1ms to 10ms. `rpp::sleep_ms(50)` and above needs a
  reason. Never put a sleep inside a loop.
- **A timeout the case expects to elapse is 5ms or 10ms.** That covers every
  `delay()`, `wait_readable()`, `recv()`, `connect()` and `accept()` timeout, every `poll()`
  and every `wait_pop()` a case waits out. A longer value needs a written reason in
  the case, and a hard cap is one second. A wall wait slows the whole suite and
  proves nothing more than a short one.
- A timeout the case never expects to elapse is a hang guard. It also takes one
  second at most, and the comment says what releases it.
- Wait on an event, not on the clock: `rpp::semaphore`, `future.get()`,
  `task.wait()`, `pool.wait_until_idle()`. Each one returns as soon as the work
  ends.
- A timeout is an upper bound, not a cost, but it is also the price of a hang.
  One second is the cap for a synchronization wait, which is a hard cap on a
  thread or a task which must finish. Keep every timing wait as small as it can be.
- A deadline under test is not a synchronization wait. When the case exists to
  prove the work lands inside the deadline, a widened bound hides the defect and
  the case passes in silence. Such a bound only shrinks.
- Reuse a timing value the file already uses. Do not invent one. When three
  sibling rounds wait 50 ms, the fourth waits 50 ms.
- Never widen a bound to make a case pass. First show the measurement which
  proves the old value is wrong. A load you invented is not that measurement.
- Rank the fix: remove the race first, correct an unprovable assertion second,
  change a number last.
- Use the ReCpp timing API. Do not add `std::chrono`, `std::this_thread::sleep_for`,
  or `std::this_thread::yield` to source or tests.
- Build a duration with `rpp::millis()`, `rpp::micros()`, `rpp::nanos()` or `rpp::seconds()`.
  New code never calls `rpp::Duration::from_millis()` or another `from_*()` factory.
- An assertion on a pool worker does not fail the case. `test::assert_failed()`
  records into a thread-local which only the case thread owns, so off that thread it
  prints and returns. Keep the `AssertFailed`, because it prints the file and the
  line from any thread and that pinpoints the failure. Also set an `std::atomic_bool`
  which the case thread reads after the join, so the case fails as well.
- A bound whose purpose is the bound cannot be widened. Take `test::best_of_3()` of
  the measurement instead. A spike only inflates a sample, so the smallest one is
  the honest cost and the bound stays where it was.
- `TimePoint::monotonic_now()` and `system_now()` agree to about 100ns, because
  `timepoint.cpp` shifts the monotonic clocks onto the realtime epoch. A case which
  expects the two to diverge measures nothing. Warp an offset instead.

### R3. Every change works on every target

Targets: Windows MSVC 2019 to 2026, Android NDK r27 to r29, Yocto AArch64
(i.MX8M+, Xilinx Zynq UltraScale+, Ambarella CV25), Ubuntu g++ 13 to 15 and
clang++ 18 to 21, iOS and macOS Apple Clang, Raspberry Pi, MIPSEL g++ 11.
`config.h` also carries `RPP_FREERTOS`, `RPP_BARE_METAL`, and `RPP_CORTEX_M_ARCH`.
CI runs a Cortex-M4 on FreeRTOS under QEMU. There, `uint32_t` is an `unsigned long`, which is
never `rpp::uint32`. So a word which a CAS updates through an `rpp::uint32` is an `rpp::atomic_uint32` from `atomic.h`.

- A platform API needs a guard from `config.h`: `_MSC_VER`, `RPP_MSVC_WIN`,
  `RPP_ANDROID`, `__APPLE__`, `YOCTO_LINUX`, `MIPS`, `RASPI`, `RPP_ENABLE_UNICODE`,
  `RPP_BARE_METAL`. Do not invent a new macro name.
- Prefer the ReCpp abstraction over the platform call: `rpp::TimePoint`,
  `rpp::Duration`, `rpp::mutex`, `rpp::semaphore`, `rpp::file_io`, `rpp::paths`,
  `rpp::threads`.
- C++20 is the floor, so a C++20 feature needs no guard. A C++23 or C++26 feature
  in a header needs an `RPP_HAS_CXX23` or `RPP_HAS_CXX26` guard.
- The old targets have a small libc. Check every new libc call against Bionic,
  Yocto, and MIPSEL. Unicode paths are off on macOS, MIPSEL, Yocto, and Raspberry Pi.
- No new third party dependency.
- Includes come before imports. A header never contains an `import`.
- A feature needs a case on each platform it runs on. A Linux-only case for a path which
  Windows also takes is incomplete, so a FIFO case needs a named pipe twin on Windows.
- Never turn a case off on one platform without a written reason. A case which skips MSVC
  is a suspect until the reason is in the code.

### R4. A comment is one line, and two lines at most

- The comment states WHAT the code wants to do, or WHY a line is subtle.
- No history. A chat session, an agent name, a date, and a "was broken before"
  story all go stale. `BUGS.md` holds that record.
- One `see BUGS.md C15` pointer is allowed. The entry there carries the story.
- No constants in a comment. A `10s`, a `50ms`, or a `4096` in prose goes stale on
  the first tune. The code holds the value, and the comment holds the reason. A
  trailing comment breaks this most often, because the literal sits on the same line.
- A platform fact is not a tunable constant. A 15.6ms Windows timer granularity
  belongs in the comment, because no line of this code sets it.
- A comment is a complete sentence. A clause which breaks off mid thought is a
  defect, not brevity.
- Do not paraphrase the code below the comment.
- No defense. Never defend, justify or overexplain a design decision. State the
  reason in one short sentence.
- A lock-free or memory-order line needs the race it stops, in one line.
- Never delete a comment which carries a why. Rewrite it.

```cpp
// bad: 5 lines of chronicle
// Regression for BUGS.md C15: the worker drops the LAST reference to the state.
// It does that after the waiter consumed the future. libc++ hides that refcount
// inside libc++.so, so TSAN reports the delete as a race. tests/main.cpp
// suppresses it. This case forces the order on demand.

// good: what the case pins
// the worker frees the future state after the waiter released it, see BUGS.md C15
```

A name carries a constant better than a comment does.

```cpp
// bad: the number rots as soon as somebody tunes the wait
task.wait(rpp::seconds(10)); // symbolizing a TSAN report is slow, so wait up to 10s

// good: the code states the value, the comment states the reason
task.wait(TSAN_REPORT_TIMEOUT); // symbolizing a TSAN report on the worker is slow
```

### R5. Prose follows STE

`.claude/skills/ste-writing/SKILL.md` governs comments, doxygen, README.md,
commit text, and every `LogError()` and `ThrowErr()` string. Apply the strict mode
to log strings and to any comment on a workaround.

### R6. The code matches the file it lands in

`.clang-format` and `.clang-tidy` are the reference. Read the file around the
change before you judge it.

- Allman braces, 4 space indent, indented namespace, `PointerAlignment: Left`.
- Public API gets a `/**` doxygen block or a one-line `///`. State what it returns.
- Keep `noexcept` on the API which the neighbors mark `noexcept`.
- **A method is always `snake_case`.** This one is locked. No exception.
- A type is `snake_case`, like `rpp::concurrent_queue<T>`. Some older types use
  CapitalCase, like `rpp::TimePoint`. Follow the file you edit.
- **Every field goes to the top of the class or the struct**, before the
  constructors and before the methods. Public and private fields alike.
- A field carries no prefix and no suffix. `m_head` and `head_` are both wrong.
  Change the name instead when it collides with a parameter.
- CapitalCase fields such as `concurrent_queue::Head` and `thread_pool::Workers`
  read better than any prefix, and many files use them. Keep them, and match the
  file you edit. A new file prefers `snake_case` with a distinct name.
- Name a type once. Do not add a second name for a thing which already has one.
- A parameter keeps a descriptive name such as `filename`, never `f`. A namespace says what it holds, such as
  `rpp::views`, never `detail`.
- Do not fold explicit repeated code into a template helper which the compiler may not inline. Verbose and
  explicit code beats an extra layer, as in the `binary_stream` byte writes.
- `auto` only when the initializer already names the type.
- No cast or conversion which the expression does not need, such as `std::string{name}` beside a `std::string`.
- Never wrap right after `=`. Keep `type name = expression` on one line.
- Use the ReCpp tool which exists. `rpp::unlock_guard` replaces an `unlock()` and `lock()` pair,
  the `RPP_BUILTIN_*` macros replace a libc call, and `strview` replaces `std::string::find`.
  Search `src/rpp/` before you write a helper.
- A destructor tears down what it owns explicitly, at the line it chooses, as `workers.clear()`
  in `~thread_pool()`. Do not leave that order to the implicit member destructors.
- A function which returns -1 as an expected result returns a signed type, such as `int64`.
- Write a size in its unit, and name it: `constexpr int max_capacity = 512 * 1024 * 1024;`,
  not `1 << 30`.
- A public macro exists on every compiler. A macro which MSVC lacks is a wart in the API.
- Do not add a fallback for an old or rare API, such as `std::ostream` output, unless the
  owner asks for it.

### R7. One statement per line, then a short file

A packed line costs the reader more than the scroll it saves. Readable lines come
first, and a short file comes second. The column limit is 130.

- One statement per line, but no padding. Keep a single blank line between
  functions, and none after an opening brace.
- Never fold a block of statements onto one line, as in `if (x) { a(); return b; }`.
- A lambda with two statements or more spans several lines.
- A `for` header only iterates. Never read input or do the work in it, as in
  `for (int n; (n = read(buf, size)) > 0;) len += n;`. Write the read as a statement.
- An assignment never sits inside a condition or a ternary. A ternary picks a value,
  so `return p ? (buffer = p) : nullptr;` becomes an `if` and a `return`.
- One declaration per line. `cpu_set_t all, one;` takes two lines.
- Report each packed line as WARN, and fix it in the same change.
- A single statement `if` needs no braces. `readability-braces-around-statements`
  is off on purpose.
- Do not put one argument per line when the call fits on one line.
- Do not split a short guard clause over three lines.
- **Two peer branches take `if` and `else`.** A guard clause rejects input and
  returns. It does not choose between two paths which both do work. Never trade the
  `else` for an early return to save lines, and never ask an author to. This rule
  outranks the vertical height it costs. See `docs/CODE_STYLE.md`.

### R8. A line which does not fit needs a local variable

The fix for a 140 column line is a named local, not a wrap.

```cpp
// bad
AssertThat(pool.wait_until_idle(rpp::seconds(1)) == wait_result::finished && pool.total_tasks() == 1, true);

// good
const wait_result idle = pool.wait_until_idle(rpp::seconds(1));
AssertThat(idle, wait_result::finished);
AssertThat(pool.total_tasks(), 1);
```

### R9. The gates

Run every gate which the change can reach. Report the exact command and the
result. A gate which does not run is a gate which failed.

```bash
# 0. the check_includes gates, first, because they cost a second and stop a GCC build.
#    selftest runs the scan over crafted sources. The tree conforms, so a scan which
#    reports nothing passes import-order whether or not it still detects anything.
tools/check_includes.py selftest --check
tools/check_includes.py import-order --check
# the prose hooks share one rule module, so its selftest guards all three of them
.claude/hooks/prose_rules.py --selftest
# 1. Linux GCC
CXX23=1 mama gcc build test="nogdb -vv"
# 2. Linux Clang, plus the clang-tidy pass which AGENTS.md requires
CXX23=1 mama clang build test="nogdb -vv"
CXX23=1 mama clang build clang-tidy test="nogdb -vv"
# 3. Android NDK, aarch64 under QEMU
CXX23=1 mama android verbose build with_tests && ./run_android_tests -vv
# 4. Windows MSVC, see the mirror steps below
# 4b. Cortex-M4 on FreeRTOS under QEMU, for a change to a header or to a bare-metal path, see docs/BUILD.md
cmake -S tests/cortex_m -B build-cortex-m -G Ninja && cmake --build build-cortex-m --target run_tests
# 5. the branch carries no merge commit, so this prints nothing
git log --merges --oneline origin/master..HEAD
```

The PR body names `Fixes #n` once for each issue the PR finishes, so the merge closes it. Report
an issue which the PR fixes but does not name as blocking.

mama builds each compiler and sanitizer into its own directory, such as
`packages/ReCpp/linux`, `linux-clang`, `linux-tsan`, and `linux-clang-tsan`. A
switch keeps the other directory, so it rebuilds nothing there, and it never mixes
sanitized objects with regular ones. Only the first build of a new combination is
a full one.

#### Windows from WSL

The Windows checkout is a separate clone. Treat it as somebody else's tree.

1. Find the mirrors and pick the one which shares the remote:
   ```bash
   find /mnt/c/Projects -maxdepth 5 -type d -name ReCpp
   git -C <mirror> remote get-url origin   # https://github.com/RedFox20/ReCpp.git
   ```
2. Read its state before you touch it:
   ```bash
   git -C <mirror> rev-parse --abbrev-ref HEAD
   git -C <mirror> status --short
   ```
3. A dirty mirror stops the gate. Report it and ask the owner. Never discard that
   work.
4. Move the branch with git, which refuses to overwrite dirty files:
   ```bash
   git -C <mirror> fetch <downstream-checkout>/packages/ReCpp/ReCpp <branch>
   git -C <mirror> checkout -B <branch> FETCH_HEAD
   ```
5. Build and test through PowerShell. `mama.exe` sits on the Windows PATH, at
   `C:\Python313\Scripts\mama.exe` on this machine:
   ```bash
   powershell.exe -NoProfile -Command "cd <windows-mirror>\packages\ReCpp\ReCpp; \$env:CXX20='1'; mama windows verbose build with_tests jobs=4"
   powershell.exe -NoProfile -Command "cd <windows-mirror>\packages\ReCpp\ReCpp; .\bin\RppTests.exe nogdb -vv"
   ```
6. Forbidden in the mirror: `rm -rf`, `cp -r` over it, `git checkout -f`,
   `git reset --hard`, `git clean`.

### R9b. A closed BUGS.md entry is two sentences

`BUGS.md` loads into every session, so every extra line costs every agent.

- An entry you close shrinks to exactly two sentences. The first names the bug.
  The second names the fix. Each one stays under the 25 word cap in R5.
- Two long sentences are not compliance. A comma splice which piles four clauses
  into one sentence carries the same noise the rule removes.
- Git holds the investigation, the disproved theories, and the measurements. Do
  not carry them forward.
- An open entry keeps what an investigation needs, and no more.
- Check every `file.cpp:123` citation against the file before you commit. A line
  reference moves with the next edit. Name the function when the line adds nothing.

### R10. TSAN is a suggestion, not a gate

A TSAN run is welcome. A TSAN report never blocks the change on its own.

- TSAN reports false positives. An uninstrumented `libc++.so` hides the
  `std::promise` refcount, and every such delete looks like a race. See BUGS.md C15.
- Do not fix a TSAN report inside a review. Every past automated attempt grew
  dozens of lines around a simple cause.

### R11. A TSAN report is deferred work

1. Write the report into `BUGS.md` with the two stacks and the thread names.
2. Analyze it later, on its own. Name the missing happens-before edge.
3. Write the regression test FIRST. It must replicate the report on demand.
4. Then fix it in 3 to 5 lines. A larger fix needs the owner to agree first.
5. A rewrite of the pool, the future, the delegate, or the test framework is
   forbidden as a race fix.

**A red CI job is not always this change.** Read the failure before you touch code.

- Search `BUGS.md` for the two stacks and the two line numbers. A match means the
  job hit a known defect. Add the sighting to that entry and name it in the reply.
- Two red jobs in one run can have two different causes. Read both logs. Never
  assume the second job failed for the reason the first one did.
- A TSAN warning sets exit code 66 on its own, so every case can pass while the job
  reports failure. Read the case count before you call it a test failure.
- Green on the next commit is evidence about the rate, not proof the defect is
  gone. Record the sighting either way.

### R12. Every `#include` comes before every `import`

A hard rule with no exception. Report a violation as blocking, whatever else the
change does well.

```bash
tools/check_includes.py import-order --check
```

Two shapes fail it:

1. An `#include` after an `import`, in any `.cpp`, test or `.cppm`. A module makes
   the declarations of its own included headers reachable in the importing file. A
   std header parsed after the import re-declares them, and GCC 14 stops with about
   a thousand redefinition errors.
2. An `import` inside a header. A header cannot control where a consumer includes
   it, so it cannot hold the order. Only a `.cpp`, a test or a `.cppm` imports.

Clang accepts both shapes, so a clang-only run proves nothing here. Read the gate
output, and never conclude from a green clang build.

### R13. A borrowed pointer never crosses a callback

A class which holds a raw `T*` it does not own must not keep that pointer across a
call into user code. The callback can detach the object and free it, and the code
after the call then reads freed memory.

- Load the pointer where the call which needs it sits. Do not load it once and
  reuse it after a `process_event()`, a delegate, a resumed coroutine, or a hook.
- **A thread argument does not cover reentrancy.** "Only the owner thread frees
  this" is false when the owner thread is the one running the callback. Ask which
  thread runs the callback before you accept such an argument, in a review or in
  your own comment.
- When a whole wait needs the value, snapshot the value and not the pointer.
  `event_loop::time_frame` is that shape. A deadline belongs to the clock which
  built it, so the snapshot keeps both together.
- A reader count tells an owner when the readers are gone. It does not keep the
  object alive, and it is not a hazard pointer. A second count per generation does
  not fix it, because a reader picks its count before it loads the pointer. See
  BUGS.md B26.

Report a retained borrowed pointer as blocking. ASAN catches it, so the case which
proves it runs under ASAN and reports the rate, per R1.

### R14. A library change bumps the version

A change to `src/`, `CMakeLists.txt`, or `mamafile.py` which alters the built library
bumps `self.version` in `mamafile.py`. AGENTS.md Versioning names the level to bump.
Report a missing bump, or a bump below that level, as blocking. An API break needs MINOR, not MAJOR.
An addition which no existing binary uses is PATCH. Never ask for MINOR for a new type, overload or specialization.
Report an ABI break as blocking when another open PR also breaks the ABI. Move both into one changeset.

### R15. A view never outlives its string

A non-owning view that outlives the string or buffer it points into reads freed
memory. Report each one as CRITICAL, also on an unchanged line that the change
calls or moves.

- A view is an `rpp::strview`, `rpp::ustrview`, any `std::basic_string_view`
  (`std::string_view`, `std::u16string_view`, `std::wstring_view`), a `std::span`,
  or a pointer from `.c_str()` or `.data()`.
- A temporary is any `std::basic_string` from `a + b`, `"x"_sv + s`,
  `rpp::format`, `to_string`, `to_ustring`, a by-value return or
  `std::string{...}`. A temporary object (`Bar{}`, `f()`) and a local buffer
  whose scope ends are also temporaries. The `substr` of a view returns a view, so
  it makes no temporary owner.
- It dangles when the view lives past the full expression. A static, member or
  local view from a temporary dangles, and so does a returned view of a local.
  The same applies to a lambda capture, a stored view, and a view that the callee
  keeps. Real case in krattcam:
  `static rpp::strview DIR = rpp::temp_dir() + "krattcam/conf/"_sv;`.
- A temporary passed straight to a view parameter is safe only when the callee
  keeps no copy. Read the callee.
- A reference or view of a temporary or of its member is CRITICAL also where C++
  extends the lifetime: `const Foo& foo = Bar{}.member;`. No lint follows it, and
  a later accessor dangles in silence. Safe: a member of a named object
  (`Bar bar{}; const Foo& foo = bar.member;`) or of `this`.
- The fix is a named owner of the original type that lives as long as every use
  of the view. The owner is the matching `std::basic_string`, a `std::vector`, an
  array or the object.

### R16. No heavy std header, and no std algorithm which ReCpp replaces

A heavy std header slows the build of every file which includes it. Each `std::sort` call
instantiates a large template, and the binary grows with every call site.

- Never include `<algorithm>`, `<functional>`, `<chrono>`, `<regex>`, `<future>`, `<filesystem>`,
  `<random>`, `<format>`, `<iomanip>`, `<fstream>`, `<locale>`, `<sstream>`, `<ranges>`, `<bitset>`,
  `<iostream>`, `<charconv>`, `<numeric>`, `<mutex>` or `<condition_variable>`. The rule holds in tests too,
  and `tools/check_includes.py banned --check` fails CI on each one.
  On g++ 13 `<algorithm>` adds 8.8k preprocessed lines and `<functional>` 11k to a file which already has
  `<vector>` and `<string>`. `<utility>` adds 100, so it stays allowed.
- Name the replacement in the finding. A range-for loop is always an accepted replacement.

  | std | ReCpp |
  |-----|-------|
  | `std::sort(b, e)`, `std::stable_sort`, `std::ranges::sort` | `rpp::sort(v)`, `rpp::sort(v, less)`, or `rpp::insertion_sort(ptr, n, less)` from `sort.h` |
  | `std::find(b, e, x)` | `rpp::contains(v, x)` for a bool, `rpp::find(v, x)` for a pointer, `rpp::index_of(v, x)` for an index |
  | `std::find_if`, `std::any_of`, `std::all_of`, `std::none_of` | `rpp::find_if`, `rpp::any_of`, `rpp::all_of`, `rpp::none_of` from `collections.h` |
  | `std::count_if`, `std::count` | `rpp::count_if(v, pred)`, `rpp::count(v, x)` |
  | `std::equal` | `rpp::equal(a, b)`, which also compares the sizes. A prefix or a predicate: a range-for loop |
  | `std::unique` and `erase` | `rpp::erase_duplicates(v)` on a short vector. It erases every repeat, adjacent or not, in O(n²) |
  | `std::lower_bound`, `std::binary_search` | `rpp::lower_bound(v, x)`, which returns an index. A comparator: a range-for loop |
  | `std::upper_bound` and the other `<algorithm>` names | a range-for loop |
  | `std::remove_if` and `erase` | `rpp::erase_if(v, pred)`, `rpp::erase_first_if`, `rpp::erase_item` |
  | `std::min_element`, `std::max_element` | `rpp::find_smallest(v, selector)`, `rpp::find_largest(v, selector)` |
  | `std::accumulate` | `rpp::sum_all(v)` |
  | `std::fill`, `std::reverse`, `std::is_sorted` | `rpp::fill(v, x)`, `rpp::reverse(v)`, `rpp::is_sorted(v)` or `rpp::is_sorted(v, less)` |
  | `std::copy` | `rpp::append(v, other)` for two vectors, else a range-for loop |
  | `std::iota`, `std::for_each` | a range-for loop |
  | `std::mutex`, `std::lock_guard`, `std::unique_lock`, `std::condition_variable` | `rpp::mutex`, `rpp::lock_guard`, `rpp::unique_lock` from `mutex.h`, `rpp::condition_variable` |
  | `std::min`, `std::max`, `std::clamp`, `std::abs` | `rpp::min`, `rpp::max` and `rpp::abs` from `minmax.h`, `rpp::clamp` from `math.h` |
  | `std::function`, `std::bind`, `std::invoke` | `rpp::delegate<R(Args...)>`, `rpp::delegate<Sig>{this, &C::method}` |
  | `std::less`, `std::greater`, `std::ref` | a lambda, a small comparison struct, or a pointer |
  | `std::hash` from `<functional>` | a hash struct with `operator()` as a template argument, or a `std::hash` specialization. `<unordered_map>` and `<string>` already declare `std::hash` |
  | `std::bitset<N>` | `rpp::bitset<N>` from `bitutils.h` |
  | `std::chrono` | `rpp::TimePoint`, `rpp::Duration` and `rpp::millis()` from `timepoint.h` |

- A test which needs one more helper writes it in the test file.
- An include which nothing in the file uses is a defect, whatever its size.

### R17. A change never makes a path slower

ReCpp exists to be lighter and faster than `std::`, so a slower path is a defect even when
the result is right.

- Never add a field to `rpp::socket`. Keep new state in the OS socket options, or in a local of the call.
- Every change carries an A/B measurement. One benchmark driver links against the old and the new code, and the PR
  shows the best of several runs for each case. Block a `src/` change whose PR shows no such numbers.
- Never add an allocation or a copy which the code did not make before. Two callers which
  share a read loop share a helper which takes the growth strategy, as `read_until_eof()`
  does for `read_all()` and `read_text()`. Never build a `std::string` and copy it again.
- A bit count known at compile time uses `rpp::bitset<N>`, which keeps the bits inline. `rpp::bit_array`
  allocates, so use it only for a bit count known at run time.
- A cleanup which makes a path slower, or hides what it does, is a defect. Keep the explicit
  code, as in `vec.cpp` and the `binary_stream` byte writes.
- Order a condition cheap first. Test a plain flag before a thread id, a system call or a
  lock, as in `if (!destroying && std::this_thread::get_id() == th.get_id())`.
- Guard a call on a hot path with the cheap check its caller can make, such as the `e` or
  `E` test before `parse_exponent()`.
- A Debug build counts. Copy a few bytes with `RPP_BUILTIN_MEMCPY` or direct writes, and
  search with `RPP_BUILTIN_MEMCHR`. Never call libc for a small copy.
- glibc is not the only target. Measure a speed claim on MSVC and in a Debug build too.
- A file-static helper on a hot path in a `.cpp` is `FINLINE`.
- Choose a buffer size by measurement. Try the next size up, and keep the smaller one when
  the larger gains nothing. The comment says why, without the number.
- Do not slow the common path to guard an absurd argument, such as a range of `INT_MAX`
  elements. Document the limit instead.

### R18. The global pool is never destroyed

README.md "Lifetime and Shutdown" holds the pool lifetime rules. BUGS.md C39 and C40 hold the two defects they stop.

- Block a change which makes `thread_pool::global()` a static `thread_pool` object, or which destroys it at exit. `exit()` then waits for a running task.
- Block a change which makes `~thread_pool()` or `~pool_worker()` detach a running worker. The worker then runs on a freed pool.
- A shutdown change runs `exit_does_not_wait_for_a_running_global_task` and `pool_destructor_waits_for_the_running_task`.

## Report format

Order the findings by severity. Keep one line per finding where possible.

```
CRITICAL R15 src/rpp/x.cpp:12  static strview of temporary_dir() + "x" dangles
BLOCK  R1  tests/            no test covers thread_pool::steal_task()
BLOCK  R3  src/rpp/paths.cpp:88   readlink() has no guard, Windows and CV25 fail
WARN   R7  tests/test_future.cpp:120  6 blank lines, 3 one-argument-per-line calls
NOTE   R10 test_future        TSAN reports 1 race, deferred to BUGS.md B12

Gates: gcc PASS 512/512 5.5s | clang PASS | clang-tidy PASS | android NOT RUN | windows SKIP (mirror dirty)
Verdict: BLOCK, 3 findings
```

- `CRITICAL` breaks R15. It comes first, and the verdict is BLOCK.
- `BLOCK` breaks R1, R2, R3, R8, R9, R12, R13, R14, R16, or R18.
- `WARN` breaks R4, R5, R6, or R7.
- `NOTE` records a TSAN report or deferred work.
- A clean review says `Verdict: PASS` and lists the gates.

## Self-lint before you report

1. Does every finding name a file, a line, and a rule?
2. Does every finding carry the smallest fix, in one sentence?
3. Did you run every gate the change can reach, and report the ones you skipped?
4. Did you avoid proposing a rewrite?
5. Is the report itself STE, with no sentence over 25 words?
6. Did you check the R1 revert, and not take the author's word for it?
7. Did the tree move under you? The author commits while you read. Re-read the
   files you cite, and say which commit each finding applies to.
