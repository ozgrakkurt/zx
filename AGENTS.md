# AGENTS.md

This file is for coding agents working in the `zx` repository. It is the single source of documentation for the project; there is no separate README.

## What this project is

`zx` is a base library for server software (databases, web servers) plus one consumer entry, `compression`. It is deliberately non-portable:

- Freestanding C++23: no libc, no C++ standard library, no headers, no external code. The only macros are the build system's `-D` definitions: `ZX_DEV` and `ZX_DEBUG_INFO`.
- One statically linked ELF per target; the program entry point (`_start`) comes from `zx` itself.
- `x86_64-linux` only, compiled with `-march=native`. The code assumes modern AMD (Zen 4 / `znver4` class, AVX-512) and a recent kernel.
- Linux ABIs are mirrored by hand from kernel headers (`sys`, `io_uring`, `statx`, `perf_event`, `signal`, `ucontext`). The library provides definitions and thin syscall wrappers, not portable abstractions.
- Built with [zxbs](../zxbs), which uses C++ modules and content-hash caching. `zxbs` is on `PATH`; its source is in `../zxbs`, `../zxbs/README.md` documents the CLI and project layout, and `../zxbs/AGENTS.md` covers changing the build system itself.

Current size: ~20k lines.

## Ground rules

- The human owns version control. Do not run any `git` command (including read-only ones unless asked) and do not touch `.git`. Leave changes in the working tree.
- Do not add external dependencies, new top-level tooling (Makefile, CMake, CI), or new entries without asking. There are zero external dependencies today and that is intentional. There is no package manifest, no CI config, and no build script other than `zxbs`.
- Experimental code in `src/` is fine when the task is exploratory; the human decides what is kept. Do not assume agent-written code will be committed.
- Only change what the task needs. Treat unfamiliar uncommitted changes as user work.
- Never hand-edit `build/` (out, cache, fuzz corpora) and do not run `zxbs clean` unless the task is about it. Builds recreate it automatically.
- `zxbs` rejects symlinks anywhere in the source tree or under `build/` (including the cache and fuzz directories); never add one.
- Comments explain *why* and record non-obvious invariants. No commented-out code, no TODO lists.

## Commands

Run from the repository root. `zxbs` flags must come *before* the subcommand; unknown or duplicate flags panic.

```bash
zxbs build                       # build everything (dev mode, debug info, -O0)
zxbs test                        # build everything and run all tests (successful runs cached)
zxbs run compression:noz_bench   # build everything and run one binary target
zxbs --fuzz test                 # build everything, run all tests and fuzz targets (fuzz never cached)
zxbs fmt                         # clang-format every .cc/.cppm (LLVM style, 4 spaces; .s and deps untouched)
zxbs clean                       # delete build/out, build/cache, build/fuzz
```

`build` and `test` take no arguments; there is no per-test or per-entry filter. To exercise a single test, run its built executable directly (it skips `ZX_TEST`/`ZX_PARENT_PID` handling when they are unset). Fuzz targets are only run by `zxbs --fuzz test`, with `ZX_FUZZ=1` in their environment to mark the run as a fuzz run; `--fuzz-secs=<seconds>` (requires `--fuzz`) sets the `ZX_FUZZ_SECS` hint, default 2, and does not enforce it. The repository has one fuzz target, `zx:dummy` (`src/zx/fuzz/dummy.cc`), a deliberately crashing demo target.

Other configurations:

```bash
# release-like: disables ZX_DEV and ZX_DEBUG_INFO
zxbs --no-dev-mode --no-debug-info --opt-level=2 test

# annotated assembly next to library/binary/test/fuzz .cc objects
# (module objects excluded; source annotations require debug info)
zxbs --opt-level=2 --no-dev-mode --emit-asm build

# build-time profile, written to build/out/time_trace.json (chrome://tracing / Perfetto)
zxbs clean
zxbs --time-trace test
```

Notes:

- A build-directory lock is held for `build`/`test`/`run`/`clean` (not `fmt`), so never run two builds or tests concurrently in this repository.
- `zxbs` caches successful test runs by content hash; fuzz runs are never cached. A cached test does not run again until its inputs change; to force a rerun without editing inputs, run `zxbs clean`.
- `zxbs` sets `ZX_PARENT_PID` for every test, fuzz target and binary it runs, and additionally sets `ZX_TEST=1` for tests.
- The default build is `-O0` with `ZX_DEV` and `ZX_DEBUG_INFO`. Anything performance-related must be measured with `--opt-level=2` (and usually `--no-dev-mode`).

## Layout

```text
src/<entry>/
  deps                  # optional; newline-separated direct entry dependencies
  mod/<entry>.cppm      # required root module: export module <entry>; export import :...
  mod/<name>.cppm       # export module <entry>:<name>;
  lib/*.cc              # archived into lib<entry>.a
  asm/*.s               # assembled and archived into lib<entry>.a
  bin/*.cc              # executables, run with zxbs run <entry>:<name>
  test/*.cc             # test executables, run by zxbs test
  fuzz/*.cc             # fuzz targets, run by zxbs --fuzz test
```

- Entries today: `zx` (no `deps` file, no binaries) and `compression` (`deps` = `zx`).
- `deps` lists each direct dependency once; duplicate entries and self-dependencies are rejected.
- Every executable of an entry links the entry's archive plus every archive in its dependency chain. This is how `_start`, the libc shims, and the panic handler reach every test, fuzz target and binary. A new entry must depend on `zx`; only `zx` supplies `_start` and the libc shims today.
- Import rules: `.cppm` may `import :sibling;` and `import <direct-dep-entry>;` but never its own root module. `.cc` may `import <own-entry>;` and `import <direct-dep-entry>;`. Importing a transitive dependency or another entry's submodule (`B:submodule`) is rejected by the build.
- Entry, file and module names must be lowercase (`[a-z][a-z0-9_]*`) with exactly one `.` before the extension. The root module must import every submodule of its entry; adding a `.cppm` without updating the root module fails the scan stage.
- `lib/*.cc` files are either ordinary translation units (`import zx;`) or module implementation units (`module zx;`) that define functions declared in a module out of line (see `lib/panic.cc`, `lib/start.cc`, `lib/thread.cc`, `lib/fuzz.cc`).

## Module map

| Module | Responsibility |
| --- | --- |
| `zx:def` | Fixed-width types `u8`..`u256`, `i8`..`i256`, `f16/f32/f64`, min/max constants, C ABI types `u8_c`..`i64_c`. |
| `zx:assert` | `assert`, `assert_dev` (compiled only under `ZX_DEV`), `assert_with_trace`. |
| `zx:panic` | `panic()` and the `panic_handler` declaration. |
| `zx:backtrace` | Frame-pointer `Backtrace` capture, 32 frames; capture is compiled out unless `ZX_DEBUG_INFO`. |
| `zx:alloc` | `Alloc`: bump allocator over `SliceMut<u8>`; alignment, `create`, `copy_from`, `resize`, dev-mode poisoning. |
| `zx:page_alloc` | Whole-page `mmap` allocation: `alloc_4kb`, `alloc_huge_2mb`, `alloc_huge_1gb`, `free`. |
| `zx:arith` | Wrapping/saturating/checked arithmetic and conversions for `u8..u64`/`i8..i64`, `bool*` overflow aggregation, `is_pow_two`, `align_up`, `div_ceil`, `rand_mulshift_mod_*`. |
| `zx:slice` | `Slice<T>`, `SliceMut<T>`, `CString`; checked operations return `*Status` enums, `_unsafe` variants skip checks, mem* helpers. |
| `zx:vec` | `v128_*`, `v256_*`, `v512_*` clang vector typedefs. |
| `zx:fmt` | `Fmt`: non-allocating formatter into a byte slice, `bool*` overflow flag. |
| `zx:fuzz` | Fuzz target interface and helpers: `fuzz::Input` raw knob bytes via `next()`, `fuzz::Params` callbacks, crash/state persistence, and state serialization helpers. |
| `zx:libc` | Freestanding `memcpy`, `memset`, `memcmp`, `strlen`, all `__attribute__((no_builtin))`. |
| `zx:cursor` | `Cursor` (read) and `WriteCursor` (write) over byte buffers. |
| `zx:list` | Fixed-capacity `List<T>` (push/pop) over a preallocated slice. |
| `zx:leb128` | LEB128 encode/decode for `u64`/`i64`. |
| `zx:parse_int` | Decimal `u64`/`i64` parsing with a status enum. |
| `zx:env` | Environment variable lookup in an `envp` array. |
| `zx:rapidhash_v3` | rapidhash v3 (`hash(Slice<u8>, seed)`). |
| `zx:xoshiro256` | xoshiro256++ PRNG (`next`, `fill`). |
| `zx:syscall` | Raw `syscall0`..`syscall6` inline asm. |
| `zx:sys` | Linux syscall wrappers with one `*Status` enum each, `errno_`, `NR_*`, and syscall-adjacent kernel constants (mmap, open, read/write, sigaction, statx, getdents64/dirent, io_uring, perf_event ioctl/read-format, ...). |
| `zx:io` | Whole-buffer/file helpers over fds (`read_all`, `write_all`, `read_file`, `write_file`), exclusive file locking (`lock_file`), and `eprint_lossy` for lossy STDERR messages. |
| `zx:io_uring` | `io_uring` ABI structs, opcodes and flags only; callers build rings directly. |
| `zx:statx` | `statx(2)` structs and flags. |
| `zx:signal` | Signal numbers, `SigSet`, `SigAction`, `SigInfo`, alternate-stack `Stack`, `signum_to_name`. |
| `zx:ucontext` | `ucontext_t`/`mcontext_t` layout used by signal handlers. |
| `zx:thread` | `clone(2)`-based threads (`thread::spawn`, noreturn `thread_fn`), guard-page stacks, per-thread signal stacks. |
| `zx:time` | TSC-based `TimeInfo`, `Timer`, `CycleCounter` (calibrated via `perf_event_open`). |
| `zx:perf_event` | `perf_event_open` ABI structs and enums (`PerfEventAttr`, `PerfEventMmapPage`, `PerfEventTypeId`, `PerfEventHwId`). |
| `zx:perf_record` | `Recorder`: hardware counter and `getrusage` deltas sampled with `init`/`lap`/`deinit`; `Measurements`. |
| `zx:tmp_file` | `O_TMPFILE` helper. |
| `zx:elf` | Minimal ELF parser for the running executable. |
| `zx:elf_debug_line` | DWARF `.debug_line` parser used to map addresses to `file:line`. |

Out-of-line implementations live in `lib/panic.cc`, `lib/start.cc` (`zx_start_setup_`), `lib/thread.cc` (`zx_setup_thread_`), `lib/libc.cc` (ABI shims), and `lib/fuzz.cc` (the fuzz engine: `fuzz::entry`, `fuzz::save_crashing_input_`, `ZX_FUZZ_SECS` loop, per-iteration watchdog, sanitizer-coverage callbacks). `lib/fuzz.cc` is compiled and archived in every build. Assembly: `asm/start.s` (`_start`) and `asm/thread.s` (`zx_spawn_thread_`).

## Runtime model

- `_start` (`asm/start.s`) clears `rbp`, saves `argc`/`argv`/`envp` in `r15`/`r14`/`r13`, calls `zx_start_setup_(argc, argv, envp)`, then `main(argc, argv, envp)`, then `exit_group(main_return)`.
- `main` may ignore trailing parameters; `int main()`, `int main(void)` and `i32_c main(i32_c, i8_c **, i8_c **)` all work.
- `zx_start_setup_` (`lib/start.cc`) runs `.init_array` (needed for sanitizer-coverage globals in `--fuzz` builds) and then:
  - If `ZX_PARENT_PID` is present, parses it, sets `PR_SET_PDEATHSIG` to `SIGKILL`, and exits with `1` if `getppid()` no longer matches. A missing variable skips this setup; a malformed value asserts.
  - Under `ZX_DEBUG_INFO`, installs handlers for `SIGSEGV`/`SIGBUS`/`SIGILL`/`SIGFPE` on a dedicated signal stack. Those handlers enter `panic_handler`.
  - If `ZX_TEST` is present, requires it to be exactly `1` (otherwise prints a message and calls `panic_handler`), installs a `SIGVTALRM` handler without an alternate stack, and arms `ITIMER_VIRTUAL` for 0.5 s of user CPU time. This is how `zxbs` enforces the test time limit; fuzz targets and binaries do not receive `ZX_TEST`.
- Fuzz targets define their own `main` that fills `fuzz::Params` (`make_input`, `target`, and `envp`) and calls `fuzz::entry(params)`, which is `[[noreturn]]`; `lib/fuzz.cc` supplies no `main`. The engine requires `ZX_FUZZ=1`, an absolute `ZX_FUZZ_PATH`, and `ZX_FUZZ_SECS` (0 exits immediately, otherwise the run budget). It takes an exclusive `flock` on `<ZX_FUZZ_PATH>/lock` for the lifetime of the process and fails if another process holds the lock. It loads the persisted input at `<ZX_FUZZ_PATH>/<16-hex rapidhash of /proc/self/exe>` or starts from zeros when absent; a corrupt/unreadable state file is a hard error. It re-runs valid saved crashing inputs from `<ZX_FUZZ_PATH>/crash` before the main loop. It installs a 1 s user-CPU `ITIMER_VIRTUAL` heartbeat: each iteration sets a flag, the handler clears it, and a heartbeat that finds it already clear panics with a trace because one iteration spanned two heartbeats. Each iteration calls `make_input`, then `target` with `ENABLE_COVERAGE` set, then randomly mutates one of the knobs read in that iteration. On normal exit it writes stats and saves the current input plus checksum to a temporary file, then atomically replaces `<ZX_FUZZ_PATH>/<self-exe-hash>` with it. Sanitizer-coverage callbacks check `ENABLE_COVERAGE` so coverage generated while constructing inputs can be excluded, but they do not record coverage yet.
- `panic_handler` (`lib/panic.cc`) first disarms `ITIMER_VIRTUAL` so the test or fuzz watchdog cannot re-enter it, then prints error and panic traces by parsing the executable's own ELF plus DWARF line tables, and exits via `exit_group(1)` or `128 + signum` (`ZX_DEBUG_INFO` only; without it, it prints a message and exits).
- The only libc symbols provided are `memcpy`, `memset`, `memcmp`, `strlen`. `zxbs` runs the linker directly (`ld.lld` by default, selectable with `--linker`) with `-z defs`; if an optimization starts emitting another libc call (for example `memmove`), the link fails.

## Language and style rules

Allowed: structs, methods, templates, `constexpr`, designated initializers, `enum class`, compiler builtins, inline asm, `__attribute__`. Not used, and not acceptable without discussion: `auto`, `class`, inheritance, virtual functions, lambdas, operator overloading, exceptions, RTTI, `new`/`delete`, references, `std::` anything, `goto`.

- Every function defined in a `.cppm` must be `inline`; modules do not allow cross-translation-unit inlining otherwise. Out-of-line definitions belong in `lib/*.cc` as `module <entry>;` units.
- Access members explicitly: `this->m_field`. Data members of structs with methods are `m_`-prefixed. Types are `PascalCase`, functions/variables are `snake_case`, constants are `SCREAMING_SNAKE_CASE`, enumerators are `PascalCase` with `Ok = 0` first. Status/error enums are `[[nodiscard]]`.
- Names ending in `_` are private to the module that implements them (helpers, constants). In `.cc` files, use `static` or an anonymous namespace for file-local helpers.
- Arguments are passed by pointer, never by reference: write `T const *` when the callee only reads and `T *` when it writes, not `T const &`/`T &`.
- `_Nullable` marks a pointer parameter for which passing `nullptr` is valid, supported behavior, such as `Backtrace *_Nullable err_bt` disabling trace collection. A null check that rejects null with an error does not make a parameter nullable; leave it unannotated and document the error in the status enum. Do not pass null through unannotated pointers.
- The compiler runs with `-std=c++23 -march=native -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow -Wswitch-default -Wvla -Wmissing-field-initializers -Wmissing-designated-field-initializers -Wimplicit-fallthrough -Wundef -Wpointer-bool-conversion -Wbool-operation`. Consequences:
  - every narrowing/widening conversion needs an explicit cast; use `zx:arith` conversion helpers instead of ad-hoc casts where possible;
  - every `switch` needs a `default` even when all enumerators are handled (map it to `UnexpectedErr` or `panic()`); by style, brace each case body;
  - initialize every struct field with a designated initializer.
- Signed overflow wraps (`-fwrapv`) and strict aliasing is off, but do not rely on that: use the `zx:arith` helpers for arithmetic where overflow or type punning matters.
- Mark error branches `[[unlikely]]`; keep the success path straight-line.
- `zx::u8`..`u256`, `i8`..`i256`, `f16/f32/f64` are clang `_BitInt`/`_Float16` types and do **not** undergo integer promotion, so `u8 + u8` wraps at 8 bits. The `*_c` types (`u8_c`, `i32_c`, ...) are C types used at ABI boundaries: `main` parameters, libc shims, syscalls, kernel structs.
- Integer literals are `int` by default. When a value must be a bit-int type (bit flags above 31 bits, `1 << 63`, template arguments), use clang's `__wbu` (unsigned) / `__wb` (signed) suffix: `0x80000000__wbu`, `1__wbu`, or spell the type: `u64{1} << 63`.
- Do not write wrappers for whole families of builtins or intrinsics. Use what you need directly.

## Error handling

- Every fallible operation gets a `[[nodiscard]] enum class <Name>Status : u8_c` with `Ok = 0` first and operation-specific failure values (syscall wrappers map `errno` variants into these).
- Fallible functions take a `Backtrace *_Nullable err_bt` parameter first (the exceptions are `assert_with_trace`, which takes the condition first, and `panic_handler`, which takes its optional `err_trace` last). Call `Backtrace::collect(err_bt)` at the point where *this* function decides an error (bad argument, bounds violation, unexpected syscall result). Do not collect when merely returning a status you got from a callee; the callee already did. Passing `nullptr` is always valid.
- Arithmetic and formatting report overflow through `bool *overflow` instead of a status enum, so callers can aggregate several operations and check once. Never ignore the flag.
- `_unsafe` suffix: the function assumes its preconditions. It checks and panics in `ZX_DEV` builds and does no checking with `--no-dev-mode`. Only call an `_unsafe` function when the precondition is locally proven; prefer it in hot paths over re-checking.
- Reachable programmer errors panic; recoverable conditions return statuses. The panic path must not itself panic, allocate heavily, or recurse. It also runs from signal handlers on an alternate stack (see the `IMPORTANT` comments in `panic.cppm`, `assert.cppm`, and `lib/start.cc`).
- Never swallow a status silently: propagate it or at least `assert_dev(Status::Ok == status)`.

## Memory

- All memory comes from `page_alloc` (`mmap` with `MAP_PRIVATE|MAP_ANONYMOUS|MAP_POPULATE|MAP_LOCKED`), then from arena `Alloc` instances over slices of it. No `malloc`, no `new`, no per-object `mmap`.
- `MAP_LOCKED` requires an adequate `RLIMIT_MEMLOCK` (huge pages more so). Tests that need large buffers take a plain unlocked `sys::mmap` instead (see `test/io.cc`) so they pass on machines with a low limit.
- Under `ZX_DEV`, `Alloc::init`/`reset`/`resize` poison memory with `0xaa` to expose uninitialized reads. Do not rely on zeroed memory; `memset` explicitly.
- `Alloc` is not thread-safe and never frees individual allocations; arena lifetimes are explicit and typically whole-program. `page_alloc::free` releases whole mappings only.
- Stacks are 1 MiB with 4 KiB guard pages (`thread::setup_stack`). Large stack buffers exist in the panic path and tests; do not add big arrays to library code.

## Concurrency and signals

- Threads are raw `clone(2)` via `thread::spawn`. The thread function type is `noreturn`: a thread must run until process exit. There is no TLS, so no `thread_local`, no libc state.
- Under `ZX_DEBUG_INFO`, every thread installs its own alternate signal stack in `zx_setup_thread_`. Signal handlers must avoid any path that can panic or assert; the panic handlers collect a trace and enter `panic_handler`, and the `ZX_TEST` timeout handler and the `--fuzz` per-iteration watchdog print their message and call `panic_handler` with a trace from the interrupted context.
- `panic_handler` admits exactly one thread through an atomic guard. A re-entrant panic from the same thread force-exits the process; a panic from another thread warns and exits that thread. Keep panic handling single-owner and non-recursive.
- The library has no mutex/condition-variable primitives; use `__atomic_*` builtins when coordination is needed.

## SIMD and assembly

- Vector types live in `zx:vec` (`v128_*`, `v256_*`, `v512_*` `vector_size` typedefs).
- For AVX2 and below, prefer clang builtins (`__builtin_ia32_*`, `__builtin_elementwise_*`) and vector operators. To translate an `immintrin.h` intrinsic, read the corresponding header in llvm-project and inline what it does; do not build an immintrin wrapper layer.
- For AVX-512, prefer inline asm; clang's builtins produce worse code.
- Standalone assembly belongs in `asm/*.s`: plain assembly, no preprocessor, no module imports, but it receives the build definitions (`ZX_DEV` and `ZX_DEBUG_INFO`); `--fuzz` adds no assembly flags. Symbols called from C++ are declared `extern "C"` in the owning module (for example `zx_spawn_thread_`). End every file with `.section .note.GNU-stack,"",@progbits` and keep the `#`-comment style plus `.type`/`.size` directives.

## Tests

- `test/<name>.cc` is a plain executable; success means exit status `0`. The kernel-supplied `argc/argv/envp` reach `main` through `_start`, and `zxbs` logs a failing test's `stderr`.
- `zxbs` runs tests with `ZX_TEST=1`, so `zx_start_setup_` arms a 0.5 s user-CPU `ITIMER_VIRTUAL`. A test that burns more than that exits through `panic_handler` after printing a timeout message. Keep tests well below the budget.
- Tests must be deterministic: successful runs are cached by content hash, and a nondeterministic test produces confusing stale results. Use `Xoshiro256` with fixed seeds, never wall-clock time, PIDs, ASLR addresses, or uninitialized memory.
- Use `assert`/`assert_dev` for invariants and `assert_with_trace(status == Expected, &err_bt)` for fallible calls, with `Backtrace err_bt = Backtrace::init();` initialized first.
- After a `[[noreturn]]` call (for example `sys::exit_group(0)`), a `return 1;` sentinel documents that reaching it is a failure (see `test/sys_exit_group.cc`).
- Keep tests instant and self-cleaning. Use `tmp_file` or `/tmp` for files and remove them. Tests must not need root unless justified; io_uring, perf_event and `MAP_LOCKED` all have environment requirements.
- There is no `printf`: format into a buffer with `Fmt` and write it with `sys::write`/`io::write_all` (see `test/read_argv.cc`).
- Extend the existing test of a module (for example `arith.cc`) instead of creating a file per function.

## Fuzz targets

- The fuzz engine lives in `zx:fuzz` and `lib/fuzz.cc`: it calls `make_input` and `target` over the current raw knob-byte input, randomly mutates one of the knobs read each iteration (random byte value; there are no per-knob limits), saves crashing inputs, and persists the current input plus checksum per executable under `ZX_FUZZ_PATH` on normal exit. Coverage collection is still a stub: callbacks check `ENABLE_COVERAGE` but do not record coverage yet.
- zxbs supports fuzz targets as `.cc` files under `<entry>/fuzz/`. The repository currently has `src/zx/fuzz/dummy.cc`, a deliberately crashing demo target.
- A fuzz target defines a `main` that fills `fuzz::Params` (`make_input`, `target`, `usr_ctx`, `argc`/`argv`/`envp`) and calls `fuzz::entry(params)`. Fuzz targets link in normal builds too (they are only run by `--fuzz`). Input construction is meant to stay outside the coverage signal; only `target` runs with `ENABLE_COVERAGE` set. The target reads raw knob bytes with `fuzz::Input::next()` (one byte in `[0, 256)`, advancing the read offset) and maps them to its own range; one input is `fuzz_::FUZZ_INPUT_SIZE` (4096) bytes, and reading past it asserts. Fuzz targets must not spawn threads: `ENABLE_COVERAGE` uses acquire loads and release stores, `FUZZ_INPUT`/`FUZZ_PATH` use release stores, and the timeout handler clears the watchdog flag with an acq-rel exchange. The atomics are needed because the panic path (coverage callbacks and crash-input saving) and the timeout handler touch these values from signal context, where plain access is undefined.
- Fuzz executables are built by `build`, `test`, and `run`, but only executed by `test` with `--fuzz`. Fuzz runs are never cached.
- `--fuzz` is a separate build configuration that only enables clang sanitizer coverage for C++ sources (`trace-pc-guard`, `trace-cmp`, `trace-div`, `indirect-calls`, `stack-depth` with a stack-depth callback minimum of 16); it defines no macro and adds no assembly flags. There is no `ZX_FUZZ` compile-time macro: a fuzz run is distinguished at run time by the `ZX_FUZZ=1` environment variable.
- The project has no compiler runtime, so `lib/fuzz.cc` provides the matching callbacks (`__sanitizer_cov_trace_pc_guard_init`, `__sanitizer_cov_trace_pc_guard`, `__sanitizer_cov_trace_cmp1/2/4/8`, `__sanitizer_cov_trace_const_cmp1/2/4/8`, `__sanitizer_cov_trace_switch`, `__sanitizer_cov_trace_div4/8`, `__sanitizer_cov_trace_pc_indir`, `__sanitizer_cov_stack_depth`); extend them when adding instrumentation kinds.
- Each fuzz target runs with `ZX_FUZZ=1`, `ZX_FUZZ_PATH` (a persistent per-target directory at `build/fuzz/<entry>/<target>`), `ZX_FUZZ_SECS` (a hint in seconds from `--fuzz-secs`, default 2, not enforced by `zxbs`), and `ZX_PARENT_PID`. It does not receive `ZX_TEST`, so the 0.5 s test timeout does not apply; the engine installs its own 1 s heartbeat watchdog. The engine holds an exclusive lock on `<ZX_FUZZ_PATH>/lock` while it runs. State files in that directory are named by the 16-hex-digit `rapidhash` of `/proc/self/exe`; old hashes are not removed automatically.
- `zxbs clean` deletes `build/fuzz`.

## How-tos

### Add a module to `zx`

1. Create `mod/<name>.cppm` with `export module zx:<name>;` and `import :def;`-style sibling imports.
2. Add `export import :<name>;` to `mod/zx.cppm`; the build rejects a root module that misses a submodule.
3. Define everything `inline`; give private helpers a trailing `_`.
4. Add `test/<name>.cc` (or extend an existing test) and run `zxbs test`.

### Add a syscall or kernel struct

- Put ABI structs and enums in the matching module (`sys`, `perf_event`, `io_uring`, `statx`, `signal`, ...), copying values from kernel headers. Put syscall wrappers and their small request/flag constants in `sys.cppm` (for example perf ioctl requests and `read_format` bits); keep subsystem opcode/flag sets in their own module. Keep the header-dump command as a comment.
- In `sys.cppm`, add the `NR_*` constant, a `[[nodiscard]]` `*Status` enum, and the wrapper using `syscallN` + `errno_`. Set out-parameters to the same failure sentinel your neighbors use (often `U64_MAX`).
- Call `Backtrace::collect(err_bt)` in each failure case; `default:` maps to `UnexpectedErr`.
- Add a test. If it needs privileges, specific hardware, or a recent kernel, say so in a comment.

### Add an entry

- `src/<entry>/mod/<entry>.cppm` as the root module (re-exporting its submodules), optional `lib/`, `asm/`, `bin/`, `test/`, `fuzz/`, and a `deps` file listing direct dependencies (at least `zx`) one per line.
- Executables cannot link without `zx` (it supplies `_start` and the libc shims), so keep that dependency explicit.
- Use a lowercase name and let `zxbs build` validate layout, names, and imports.

### Add a binary or benchmark

- `bin/<name>.cc` with `main`; run it with `zxbs run <entry>:<name> [args]`.
- Benchmarks print to stdout/stderr and use `CycleCounter`/`Timer`. Measure with `--opt-level=2 --no-dev-mode`; `zxbs` defaults to `-O0`. See `compression:noz_bench`.

### Replace a libc call the compiler emits

- Implement the function in `zx:libc` with `__attribute__((no_builtin))`, add an `extern "C"` `no_builtin` shim in `lib/libc.cc`, and verify `zxbs build` links (undefined symbols are rejected).

## Verification checklist

Before finishing, confirm:

- `zxbs fmt` was run and the reflowed diff was reviewed.
- `zxbs build` and `zxbs test` pass.
- If `#ifdef ZX_DEV` or `#ifdef ZX_DEBUG_INFO` code changed, `zxbs --no-dev-mode --no-debug-info --opt-level=2 build` passes (and tests pass if behavior differs); the disabled configuration is not compiled by default.
- If the fuzz engine (`lib/fuzz.cc`, `zx:fuzz`) or a fuzz target changed (currently `src/zx/fuzz/dummy.cc`, a deliberately crashing demo target), `zxbs --fuzz build` links and the engine's behavior is verified (use `--fuzz-secs=0` to skip fuzzing iterations, or `zxbs --fuzz test` for non-crashing targets); the engine is compiled in normal builds too, so `zxbs build` and `zxbs test` must still pass.
- New or renamed module: root module updated, tests updated.
- New syscall or ABI struct: layout `static_assert`s or a test cover the sizes/offsets, the status enum collects backtraces, and behavior is documented.
- No `build/` edits, no git operations, no unrelated changes.
