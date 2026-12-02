# ReCpp Instructions for Agents

The single source of instructions for every coding agent. Codex reads it directly.
Claude Code loads it through `.claude/rules/recpp.md`, and Copilot through
`.github/copilot-instructions.md`.

ReCpp is a standalone repo. A `CLAUDE.md` in any parent directory does NOT apply,
and `.claude/settings.json` excludes those files.

## MANDATORY: always-on skills

`.claude/rules/` loads these every session. Do not wait to be asked. An agent
which cannot read `.claude/rules/` reads `.claude/skills/*/SKILL.md` instead.

| Skill | Governs |
|-------|---------|
| `ste-writing` | prose: docs, commit and PR text, comments, doxygen, `Log*` and `ThrowErr()` strings. Not code, identifiers, or commands |
| `output-style` | responses to the user: lead with the next action, drop preamble and pleasantries |
| `recpp-pre-review` | your own prose, before you report, before a commit message, before you call the reviewer |
| `recpp-review` | the rule ids, the gates, and the report format |

Read `recpp-review` BEFORE you edit and again after. Name the rule ids your change
touches before you touch a file. The `recpp-reviewer` subagent is a second opinion,
never your first read of the rules.

If a style rule collides with the rest of this file, **this file wins. The style
shapes what fits inside it.** The gates in `recpp-review` R9 are not negotiable for
brevity.

## Editing Workflow

Every change runs these steps in order. A later step never starts before the
one above it passes.

1. **Plan, and write the test first.** A bug needs a recipe which fails on demand,
   and the test must fail before the fix and pass after it. A new feature needs its
   test in the same change. A fix with no failing reproducer is a guess.
   **Prove the failure, do not assert it.** Revert the fix hunk alone, run the case
   three times or more, and record the rate. A case which passes against the broken
   code rests on a false premise, and it pins nothing. See `recpp-review` R1.
2. **Fix it, and make the tests pass.** Change the smallest thing which works.
   Remove the race first, correct an unprovable assertion second, change a number
   last. Bump `self.version` per [Versioning](#versioning).
3. **Document new API.** Run `python3 update_doc_linerefs.py` and
   `python3 update_doc_linerefs.py --check-undocumented`. Both must come back
   clean. A header README.md never mentions is a blind spot, and the check reports
   it. CI runs `--check`, which fails when a moved declaration left a stale line
   reference behind.
4. **Edit prose with the Edit or Write tool, never through the shell.** A hook lints
   the text before it lands, and it cannot see a shell redirect. This covers
   markdown, comments, doxygen, and log strings.
5. **Run `/ultrasimplify` on the branch.** Use the regular run, never `--lite`.
   Without the plugin, run it from the plugin cache, as its SKILL.md says. Ask
   the owner about each `Objection:` before you polish that code. Apply what it
   proves, and run the full suite again.
6. **Run the pre-review pass.** `recpp-pre-review` over every comment, doxygen
   block, log string, and markdown line you added. Cut each one to the shortest
   form which still carries the why.
7. **Never create a merge commit.** Rebase the branch onto master, and push it
   with `--force-with-lease`.
8. **Close each issue through the PR.** The PR body names `Fixes #n` once for each
   issue which the PR finishes, so the merge closes the issue. Never close it by hand.

## Review Feedback

A review comment is a hypothesis, not an instruction. A reviewer sees a diff, never
the whole call chain. So a finding can name a real risk and still get the remedy
wrong.

1. **Check the premise before you write the fix.** Read the code the comment names,
   and run the case it describes. Put the measurement in the reply, whether the
   finding stands or falls.
2. **The owner of this repository outranks a bot, and outranks a rule about line
   count.** When the owner asked for a shape, keep it. Decline the finding which
   asks you to undo it, and link the thread which asked.
3. **Answer every thread.** Reply with the commit and the measurement, then resolve
   the ones you fixed. Leave a declined finding open, because the owner decides.

## Development Requirements

1. **Unit tests are mandatory** — a test in `tests/` for every new feature and every
   bug fix.
2. **Keep the tests fast** — 512 cases in about 4.3 seconds, 5.5 under TSAN. Wait
   on an event, not on the clock. See `recpp-review` R2 for the timing rules.
3. **Validate with clang-tidy** — `CXX23=1 mama gcc build clang-tidy test="nogdb -vv"`.
   Fix every warning before you call the task complete.
4. **Read the whole failure** — keep at least 80 lines when you trim build output. A
   warning is not the error, and a stale binary is not a pass. Check that the build
   reported success before you trust a test result.
5. **Run the full test suite** — `CXX23=1 mama gcc build test="nogdb -vv"`, plus the
   Clang, Android, and Windows gates in `recpp-review` R9.
6. **TSAN is a suggestion, not a gate** — it reports false positives. Add `tsan`
   when you hunt a race, and write the report into `BUGS.md` instead of patching it
   on the spot. See R10 and R11.

## Code Style

Examples and rationale: [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md).

- **Prefer an explicit type when the type is not obvious.** Do not reach for `auto`
  merely to save typing. Use it when the initializer already makes the type plain.
- **One statement per line.** Never fold a block such as `if (x) { a(); return b; }` onto one
  line. A lambda with two statements or more spans several lines. See `recpp-review` R7.
- **A `for` header only iterates, and a ternary only picks a value.** Neither reads input or
  assigns. An assignment never sits inside a condition. See `recpp-review` R7.
- **Never add a field to `rpp::socket`.** Keep new state in the OS socket options, or in a local of the call. See R17.
- **Never make a path slower.** Add no allocation or copy which the code did not make before.
  Test a cheap flag before a thread id or a system call. Measure on MSVC and in Debug too. See R17.
- **A/B test every change for speed.** Link one benchmark driver against the old and the new code.
  Put the best of several runs for each case in the PR. See R17.
- **Use the ReCpp tool which exists**, such as `rpp::unlock_guard` or `RPP_BUILTIN_MEMCPY`. A destructor
  clears what it owns explicitly. Write a size in its unit, as `512 * 1024 * 1024`. See R6.
- **Cover each platform a feature runs on.** Never turn a case off on one platform without a written
  reason in the code. See `recpp-review` R3.
- **Never wrap immediately after `=`.** Keep `type name = expression` on one line
  and wrap inside the argument list.
- **Prefer explicit code to a helper layer.** Do not fold repeated code into a template
  helper which the compiler may not inline. Name a parameter `filename`, never `f`, and
  name a namespace for what it holds, never `detail`. See `recpp-review` R6.
- **Use the ReCpp timing and readiness API.** `future.await_ready()`, `rpp::yield()`,
  `rpp::Duration`, `rpp::TimePoint`, `rpp::millis()`. Never add `std::chrono` or a
  `std::this_thread` timing helper to source or tests.
- **Build a duration with `rpp::millis()`, `rpp::micros()`, `rpp::nanos()` or `rpp::seconds()`.**
  Never call `rpp::Duration::from_millis()` or another `from_*()` factory in new code.
- **Never include a heavy std header, and never call `std::sort`.** `<algorithm>` and `<functional>` are
  the usual ones. `recpp-review` R16 lists the headers and the ReCpp replacements.
- **Includes come before imports. Always.** A misplaced import gives about 960
  compile errors, never a link error.
- **A header never contains an `import`.** Only a `.cpp`, a test, or a `.cppm` does.
- **Include what you use.** Do not rely on a transitive include. Run
  `tools/check_includes.py all` before you commit a header change. Mark a
  re-export `#include "x.h" // re-export`, and never delete one to clear a finding.

## After Modifying a Header

1. `python3 update_doc_linerefs.py` fixes the README.md line numbers. `--dry-run`
   previews.
2. Add a README.md row for each new public function, type, or constant:
   `| [\`name(params)\`](src/rpp/header.h#L123) | Description |`. The display text must
   match the declaration, or `update_doc_linerefs.py` loses track of it.
3. `python3 update_doc_linerefs.py --check-undocumented` lists what README.md misses.

## Versioning

`self.version` in `mamafile.py` is a semver. It names the ReCpp artifactory package in
place of the commit, so two commits with one version share one package. A change which
alters the built library bumps the version. A change to docs or tests alone does not bump it.

Mama 0.14.13 and later treat a `MAJOR.MINOR` change as an ABI break, and rebuild each dependent package.
Only a PATCH bump keeps the ABI.

1. Bump PATCH when the ABI stays the same, such as a `.cpp` fix, a new function, a changed inline body, or a regenerated `.cppm` file.
   An addition is also PATCH, such as a new type, overload or template specialization. No existing binary uses it.
2. Bump MINOR only when a change breaks what an existing binary uses. That is a class layout, an inline signature,
   an existing template signature or layout, an ABI flag, or a removed symbol.
3. Bump MAJOR only for a new major release, such as the C++20 modules refactor in 2.0.0.

Put all pending ABI breaks into one changeset, so that one MINOR bump covers them. Each PR which breaks the ABI alone adds a MINOR bump and a rebuild of each dependent package.

## Reference

- Header index: [`docs/HEADERS.md`](docs/HEADERS.md)
- Build, sanitizers, clang-tidy: [`docs/BUILD.md`](docs/BUILD.md)
- Code style examples and rationale: [`docs/CODE_STYLE.md`](docs/CODE_STYLE.md)
- Modules migration plan: [`docs/MODULES_MIGRATION.md`](docs/MODULES_MIGRATION.md)
- The module future plan: [`docs/FUTURE_MIGRATION.md`](docs/FUTURE_MIGRATION.md)
