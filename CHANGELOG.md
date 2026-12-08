# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

Prepared for a possible **v1.1.0** cut. Tagging and a GitHub Release are **not** created by this
change and still need explicit approval.

### Added
- Transitive inheritance: `reg_base` records ancestor upcasts and keeps method/property lookup
  independent of registration order (including methods registered on an ancestor after linking).
  Multi-level chains such as `A ← B ← C` work without an explicit `reg_base<C, A>`.
- Callable registration: capturing lambdas and `std::function` can be registered as globals or
  as class statics via `reg_class_func<T>(...)`.
- `std::optional<T>` conversions (`nil` ↔ `nullopt`, value ↔ `T`) for arguments and returns.
- `std::unordered_map` and fixed-size `std::array` ↔ Lua table conversions (array length must match).
- Class static methods: `reg_class_func<T>(L, name, &T::static_fn)`; colon calls drop `self`.
- Automatic `__eq` / `__lt` / `__tostring` when the C++ type supports `==`, `<`, or `operator<<`.
  Arithmetic metamethods are not installed (left out to keep operator binding explicit and small).
- Richer errors: missing Lua functions/tables include the path or name (`no function 'foo'`,
  `no table 'bar' in path '...'`); conversion failures include a position prefix
  (`argument 2:`, `return 1:`, `element 3:`).
- Value objects and smart pointers: copy-constructible registered classes can be pushed/read by
  value (Lua owns the copy); `const T*` is a non-owning borrow; `std::unique_ptr<T>` can be moved
  into Lua but not recovered; `std::shared_ptr<T>` shares the control block and can be recovered
  only from exact-type shared-backed userdata.
- Inheritance: `reg_base<Derived, Base>` lets a derived pointer be used where a base is expected,
  without weakening unrelated same-address type checks or adding implicit downcasts. Base methods
  and properties are looked up on derived objects after `reg_base`.
- Lua-side DX: `reg_class_overload` (arity-only, including `self`); `__call` constructors on the
  registered type name (`A(1)`); field properties via `__index` / `__newindex` in addition to
  `get_` / `set_` methods; C++ `std::tuple` / `std::pair` multi-return.
- Sequence container indices use `lua_Integer` (`lua_rawgeti` / `lua_rawseti` on Lua 5.3+; a
  pushinteger + rawget/rawset fallback on 5.1/5.2 when the index does not fit `int`).
  `lua_createtable` hints are clamped to `int`.

### Changed
- CMake `project(bLua VERSION 1.1.0)`; `find_package(bLua 1.0)` still matches under
  `SameMajorVersion`.
- README / README_CN: Lua 5.1, 5.2, and LuaJIT are listed as Supported (CI), matching already-green
  remote jobs; document the new APIs and lifetime rules.

### Fixed
- Non-const lvalue reference parameters are rejected at compile time instead of silently mutating
  a decayed temporary copy. Const references and values remain supported.
- Conversion-error context is stored in the Lua registry rather than `thread_local`, so LuaJIT
  (shared library) still reports native `std::exception` messages through `call_lua_*` instead of
  "unknown C++ exception".
- Callbacks no longer `lua_call` from inside the C++ exception boundary; Lua errors are caught
  with `lua_pcall` and rethrown as C++ so MSVC does not abort with `0xC0000409` when `luaL_error`
  would otherwise longjmp through a `try` block.
- `pcall_checked` no longer compares against `LUA_OK`, which is absent in Lua 5.1; it treats a
  non-zero `lua_pcall` result as failure, matching the other protected-call sites.

### CI follow-up
- Permit LuaJIT's foreign unwinder through callback boundaries while still translating typed
  native C++ exceptions, including non-`std::exception` throws; do not mark the boundary noexcept.
- Linux LuaJIT CI builds a pinned LuaJIT 2.1 shared library from source instead of
  `apt-get install libluajit-5.1-dev`, after Ubuntu universe mirrors returned 503s.
  Official Lua 5.x jobs retry `apt-get` on the same class of transient fetch errors.
- Windows CI builds pinned official Lua 5.4.7 sources (lua/lua commit used by `test/lua-runtime`)
  with MSVC, not a vcpkg Lua port or an unbounded lua.org download; all regression/relocation
  tests remain enabled.

### Safety / contract changes after PR #2
- Class registration data and copied type names are now state-local. `set_type_name<T>` /
  `get_type_name<T>` require `lua_State*`; captured userdata deleters no longer depend on mutable globals.
- Identical registrations are idempotent; conflicting registrations/names, explicit ownership
  changes and same-address/different-type wrappers are rejected. Implicit pointer returns reuse
  the existing wrapper policy. GC validates the type, invalidates before deletion, is idempotent,
  and methods/properties reject destroyed wrappers. Constructors always own their allocation.
- Strict scalar/container validation replaces silent coercion and missing-result defaults.
  Numeric `map<string,V>` keys are rejected; iteration keeps the original key intact.
  Generic nested vector/map conversions and const data-member getters are supported.
- C++ exceptions are translated at callback boundaries after unwinding. C++→Lua calls protect
  lookup/execution/conversion, work without debug/traceback, restore the stack and convert
  results before updating outputs. Lua OOM and hostile host longjmp/registry tampering remain
  outside the recoverable-error contract; borrowed pointers still require external lifetime care.
- Duplicate-arity overloads fail before replacing an existing binding (dispatch remains arity-only).
- Release checks no longer disappear under NDEBUG. Added independent state/GC/error/container
  regressions, deliberate C++/Lua failure-exit tests, Debug/ASan/UBSan configuration, and a
  moved-prefix installed `find_package` consumer test.
- Private Lua compatibility helpers avoid void-return getter assumptions in Lua 5.2 and avoid
  redefining public Lua macros. Linux CI explicitly selects Lua 5.1–5.4 plus existing LuaJIT jobs;
  macOS/Windows jobs are retained. Workflow changes are not claims of completed remote CI.
- Installed exports use a consumer-resolved `Lua::Lua` target, not producer Lua paths. Lua remains
  an external ABI-compatible dependency; moving bLua does not bundle or relocate Lua itself.

### Added
- Configurable object ownership: `ownership::owning` / `ownership::non_owning`, `reg_class_non_owning`, `reg_class_with_deleter`, and `push(L, ptr, ownership)` so non-Lua-owned pointers are not deleted by `__gc`.
- Stable type names: pass a name to `reg_class` / `set_type_name(L, ...)`, with demangled `typeid` fallback (GCC/Clang via `__cxa_demangle`).
- Container helpers: `std::vector` / `std::map` ↔ Lua table via `push_vector` / `to_vector` / `push_map` / `to_map` and matching `native_to_lua` / `lua_to_native` specializations for common element types.
- API DX: `reg_constructor`, `reg_property` (data member or getter/setter), `reg_enum`, and `reg_global_overload` (dispatch by argument count).
- Stronger tests: type errors, GC/ownership, custom deleter, nullptr string, multi-return edge cases, containers, ctor/property/enum/overload.
- CI: Windows (pinned official Lua 5.4.7 / MSVC via `test/lua-runtime`) and Linux LuaJIT jobs; existing Linux (GCC/Clang × Lua 5.1–5.4) and macOS jobs retained.
- Docs: Lua version compatibility matrix in README / README_CN.

### Fixed
- `native_to_lua(const char*)` / `char*`: push `nil` explicitly when the pointer is null (`lua_pushstring` also accepts null; this makes the contract explicit).
- Removed unused `<iostream>` include from `bLua.h`.

### Notes for maintainers
- Tagging / GitHub Release for this work still needs explicit approval; this file is prepared for a future `v1.1.0` (or similar) cut.

## [1.0.0] - prior

- Header-only C++17 Lua bridge with class/global binding, CMake package export, and basic CI.
