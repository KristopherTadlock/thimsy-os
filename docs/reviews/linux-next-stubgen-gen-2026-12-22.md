# Adversarial review: `nano/test/host/stubgen/gen.py`

Queue base `373eaef6` (537 lines). Byte-identical at
current `linux-next` tip `3f3bc53d`, so every finding
stands at tip. Review only; no fixes.

Evidence: full read of the file, its callers
(`nano/cmake/stubgen.cmake`, `nano/cmake/run_nm.cmake`,
the headless rules in `nano/test/host/Makefile`),
`selftest.sh` and its testdata, the `StubGen` tests in
`tools/nano-tree/tests/test_nano_stubs.py`, and
`include_census.py`'s use of `dropped_definitions` and
`blank`. Behaviour claims were probe-verified against a
base extract with synthetic inputs, plus small g++/nm
compiles for the linkage, vtable, `noexcept(false)`,
thread-local and constructor shapes. Deduped against
PR #160: the test_nano_stubs review (the canned-nm
dialect, scope/generate assertions, the operator pin),
the test_nano_headless review (that suite exercises the
saved-nm path only), the glstub glue review (the other
generator's output), and the nano-sources/CMake reviews
(build-graph depends) — cited where they interact, not
re-raised.

Verdict: the design is right — stubs are made from the
link's own undefined symbols each build, nothing is
committed, a missing or ambiguous declaration is an
error rather than a guess, and the common NanoMenu
shape (qualified methods, const/noexcept, static data,
free functions in a namespace) is handled exactly, as
the selftest shows. The weaknesses are identity: at
every stage — which symbols are missing, which dropped
definition selects them, which declaration supplies the
return type — the match is by a coarser name than the
linker uses, so the generator can stub a symbol the
dropped files never defined (masking a real missing
definition behind an inert stub that logs once), refuse
or mis-generate ordinary C++ shapes the dropped
firmware files can grow on the next nano-144 sync, and
report success for links that still cannot close.

## Medium-high

1. **Selection is tail-matching, so a dropped name
   stubs every same-tailed missing symbol.**
   `Symbol.ends_with` accepts any dropped qualified
   name that is a `::`-suffix of the missing symbol's
   name, and `dropped_definitions` records no
   signature. Probe-verified: a dropped free function
   `tick` selects `a::tick()` and `a::C::tick()`; a
   dropped `C::f` selects both `x::C::f()` and
   `y::C::f()`; every overload and const/ref variant
   of a dropped name is stubbed whether or not the
   dropped file defines that overload; a dropped
   variable selects a missing function of the same
   name and vice versa. The tail match exists so a
   definition written without its outer namespace
   still matches, but the free-function case has no
   scope left to check. The failure mode is the bad
   direction for a stub generator: a symbol that is
   missing because its real definition was lost,
   renamed or never ported gets an inert stub and the
   link closes, where an undefined-symbol error would
   have named it. `--scope` is the same shape one
   level up — a plain string prefix with no scope
   boundary (`android::Nano` selects
   `android::NanoOther::f()` as well as
   `android::NanoMenu::f()`, probe-verified; an empty
   `--scope ''` selects everything) — though no
   current caller passes `--scope`.

2. **The declaration is matched by bare name and
   arity, not by scope or parameter types.**
   `find_decls` searches every decl file for the
   symbol's last component with the same parameter
   count (variadic aside); parameter types from the
   demangled name are never compared, the owner's
   namespace is never checked, and nested-class
   methods leak into the outer class's region.
   Probe-verified consequences: three same-arity
   overloads `int f(int)`, `float f(float)`,
   `void f(int) noexcept` make `C::f(float)` either
   "ambiguous return type" (a false build failure the
   demangled parameters could have resolved) or, when
   the returns agree, `noexcept` is taken from *any*
   matching declaration, so the wrong overload's
   exception spec is generated. A same-named class in
   another namespace, a nested class's method, and a
   free function all supply declarations for each
   other; when they agree on the return spelling the
   only remaining choice — which header to include —
   is `sorted(headers)[0]`, a lexicographic accident
   that can include a header which does not declare
   the qualified symbol at all (probe: a data symbol
   `b::s` included the header declaring `a::C::s`).
   Return-type spelling is then resolved in the
   generated scope, not the declaration's, so an
   unqualified `String` from another namespace is a
   different type or no type, with the same mangled
   name either way. Owner detection has the mirror
   hole: `owner` is the last scope if any class of
   that name exists anywhere in the decl files, so a
   free function `foo::bar()` in namespace `foo`
   becomes a member definition when an unrelated
   `class foo` exists (probe-verified; it compiles,
   defines the member, and the free function stays
   undefined), while a method of a union, a typedef'd
   class or a class whose header is outside `--decls`
   is generated as a free function in a namespace of
   the class's name — which happens to mangle the
   same only while it is not const/ref-qualified.

3. **`dropped_definitions` misses ordinary definition
   shapes, and invents others.** Misses, all
   probe-verified: ref- and volatile-qualified
   methods (`void C::f() & {}`, `void C::f() volatile
   {}` — the demangled symbols `C::f() &` parse fine,
   they are simply never selected, so the link fails
   with no hint that stubgen was the gap),
   trailing-return definitions (`auto C::f() -> int
   {}`), a default argument with a brace init
   (`void h(std::pair<int,int> p = {1,2}) {}`), and
   variables in most of their spellings: brace- and
   paren-initialised (`int g{0};`, `int g(0);`), all
   but the last declarator of `int a, b;`, a pointer
   to const (`const int* p;` — external linkage,
   dropped by the blanket `const` exclusion), a
   template type mentioning const
   (`std::vector<const int*> v;`), an `extern`
   definition with an initializer, and an out-of-line
   `const int C::cs = 1;`. Inventions, also
   probe-verified: definitions inside `#if 0` are
   recorded (and declarations inside `#if 0` are
   searched — finding 6), a macro invocation
   `DEFINE_F(made) {}` records `DEFINE_F`, a
   conversion operator records `int`, and a
   function-try-block records `catch`. The misses
   cost a link error; the inventions cost the masking
   of finding 1, for a symbol the dropped file does
   not define in this configuration at all. These are
   the shapes firmware files grow between syncs, and
   `include_census.py` consumes the same function to
   decide the [dropped-linux] split, so a miss there
   also mis-reasons the split.

4. **"Missing" is computed over names, not symbols.**
   `parse_nm` folds every defined kind except
   `w`/`v`/`?` into one defined set, including local
   symbols: probe-verified, `U helper()` in one
   object and a file-local `t helper()` in another
   yields no missing symbol, although the local
   definition cannot satisfy the reference. The same
   folding makes an archive member that the linker
   will never pull count as both a definition and a
   source of undefined symbols, so a decl ambiguity
   in a symbol the final link does not need can fail
   the build, and a definition in an unpulled member
   can suppress a needed stub. Lines that do not
   match `NM_LINE` are silently skipped, so a
   truncated, wrong-tool or empty nm file is a
   successful run with zero stubs (probe-verified:
   empty `--nm` exits 0); nothing checks that the
   listing parsed at all, that `--from`/`--scope`
   selected anything, or that a `--from` file defined
   anything. Clone and version suffixes
   (`f() [clone .isra.0]`, `@@VERS`) do not parse as
   the function they clone, and two ABI-tag spellings
   of one symbol (`f()` and `f()[abi:cxx11]`, both
   stripped to the same `Symbol`) generate the body
   twice (probe-verified), which does not compile.

5. **Generated bodies do not always compile, or do
   not define the symbol that was missing.**
   `extern "C"` is the reachable case today:
   `DrasticGpu3d.cpp` (dropped at base) defines
   `extern "C" void gpu3dPresenterTimerBegin()` and
   `DrasticRunner.h` declares it in the single-
   declaration form; `find_decls` reads that
   declaration's return type as `" " void`
   (probe-verified), and even from the block form the
   generated definition is a C++-mangled
   `auto gpu3dPresenterTimerBegin() -> void`, which
   does not define the C symbol. The same family:
   a trailing-return declaration generates
   `-> auto`; a `decltype(...)` return is skipped as
   no declaration; `noexcept(false)` is read by
   substring and generated as `noexcept`, which the
   compiler rejects against the declaration
   (probe-verified, destructor included); a nested
   `noexcept(noexcept(g()))`, a `throw()` spec, a
   `requires` clause, an asm label or a nested-paren
   `__attribute__` makes the declaration invisible.
   Data stubs are `decltype(q) q{};` for every shape:
   a reference (`extern int& r;`), an unknown-bound
   array (`extern int a[];`), a thread-local (the
   generated definition contradicts the thread-local
   declaration, probe-verified) and an inline
   variable (redefinition) all generate text that
   does not compile, while `static constexpr` and
   `extern … = …` declarations are not recognised as
   data declarations at all. A constructor stub is
   `C::C() {}` with no member initializers, which
   does not compile for reference/const members
   (probe-verified) and leaves POD members
   uninitialized where it does; constructors,
   destructors and variables also get no
   `NANOSTUB_ONCE`, so the docstring's "every stub
   logs once" is not true of the stubs most likely to
   be reached silently.

6. **Vtables, typeinfo and guard variables are
   skipped silently, including when they are the
   only thing missing.** `SKIP_PREFIXES` removes them
   from the missing set before selection, with no
   diagnostic even when the class is a dropped one.
   That is not always covered by stubbing the
   members: if core constructs a polymorphic dropped
   class but never calls its key function, the key
   function is not undefined in the nm input, is not
   stubbed, and no TU emits the vtable — while the
   generated constructor stub itself references
   `vtable for C` (probe-verified with g++: core +
   ctor/dtor stubs still leave `_ZTV1V` undefined).
   `dynamic_cast`/`typeid` against a dropped class
   likewise needs typeinfo that member stubs only
   emit if the key function happens to be among them.
   The generator exits 0 in all of these; the first
   sign is the link error it exists to prevent.

## Medium

7. **The lexer is one dialect.** `blank` does not
   know raw strings (their contents are blanked only
   up to the first quote pairing, leaving the rest to
   be scanned as code), digit separators pair up as
   char literals (`1'000'000` blanks `'000'`), and
   preprocessor conditionals are emptied line-wise
   while both branches' declarations and definitions
   remain visible — so `#if 0` and the untaken `#else`
   arm participate in findings 2 and 3, and a
   declaration produced by a macro is invisible.
   `load_decl_files` walks a directory for
   `.h`/`.hh`/`.hpp` only (`.hxx`, `.inl`, `.tpp`
   declarations are never found; an explicitly named
   `.hxx` file is then treated as a non-header),
   does not follow symlinked directories, deduplicates
   by path spelling rather than identity, and lets
   one unreadable header fail the whole run. Every
   header under `--decls nano` is read — 482 at base,
   test fixtures and compat stubs included — so a
   same-named declaration in a fixture competes with
   the real one under finding 2, and the generated
   file includes the chosen headers in alphabetical
   order in one TU, whether or not they are
   self-contained or order-independent; the headers
   that define the return/parameter types are not
   included unless they also held the declaration,
   and a free function whose declaration was found
   only in a source gets no include at all.

8. **Zero is not always a safe value, and the
   reference zero is shared.** `Zero<T&>` returns a
   reference to one static object for every call, so
   a caller that writes through it changes what the
   next caller reads, across threads without
   synchronisation; `Zero<T&&>` hands out an xvalue
   to the same static repeatedly. `Zero<T>` needs an
   accessible default constructor and a complete
   type, so an abstract, non-default-constructible
   or forward-declared return type fails to compile
   in the stub TU rather than being reported as an
   un-stubbable symbol, and a throwing default
   constructor inside a `noexcept` stub terminates.
   An enum return value-initialises to a zero that
   may not be an enumerator. None of this is checked
   against the declaration that was found.

9. **Output and failure handling leave stale or
   partial results looking current.** On a generation
   error `main` returns 1 without touching `--out`,
   so a previous `dropped-stubs.cpp` stays in the
   build directory indistinguishable from a fresh one
   to anything that does not check the command's exit
   status. The write itself is outside the `try`, so
   an unwritable `--out` is a traceback, and it goes
   through a fixed `<out>.new` name with no fsync, so
   two concurrent runs for the same output clobber
   each other's temp file. With neither `--from` nor
   `--scope` the run succeeds with zero stubs
   (CMake guards its own empty-FROM case; the
   generator does not), and writing to stdout can die
   on a broken pipe with a traceback after partial
   output.

## Medium-low

10. **Cost is quadratic in the small numbers.**
    `generate` re-scans every decl file for every
    selected symbol, and `class_bodies` re-runs its
    regex over every file per symbol; with 482
    headers under `nano/` and a few hundred stubs
    that is the whole header tree re-read from memory
    per symbol (synthetic probe: 482 files, 100
    symbols, ~2 s; the real tree's headers are larger
    and `NanoMenu.h` alone is 6,629 lines). It runs
    whenever an archive changes, and the build graph
    does not list the decl headers as depends, so the
    expensive path is also the one whose inputs are
    least tracked. Include paths are emitted with
    only `os.sep` normalised, so a quote or backslash
    in a header path breaks the generated `#include`.

## Gaps

Static review plus the probes above; the generator was
not run over the real link (no nano-headless/CMake
build here, relay resources red), so which of these
shapes the current dropped set actually trips —
beyond the `extern "C"` definitions and declaration
named in finding 5, which are in the tree at base but
not currently undefined in the host link — is by
construction from the code and the dropped files'
shapes, not observed. Archive-pull and vtable
behaviour are from the Itanium ABI and the g++ probe,
not a device or Android link; `nm` dialects other
than GNU `nm -C` (llvm-nm, Mach-O, COFF) were not
presented. Timing is the synthetic probe in finding
10, not a measured build.
