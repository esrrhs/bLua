# bLua

[<img src="https://img.shields.io/github/license/esrrhs/bLua">](https://github.com/esrrhs/bLua)
[<img src="https://img.shields.io/github/languages/top/esrrhs/bLua">](https://github.com/esrrhs/bLua)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/bLua/c-cpp.yml?branch=master">](https://github.com/esrrhs/bLua/actions)

> **A lightweight, header-only C++17 binding library for Lua.**

[English](README.md) | [Chinese](README_CN.md)

---

## Overview
A header-only C++ and Lua glue/bridge library (`b` stands for bridge). Built on modern C++17, **bLua** provides a small, non-intrusive interface for seamless interoperability between C++ and Lua.

## Features
* **Modern C++17**: Leverages fold expressions and template metaprogramming for compact bindings.
* **Header-only**: Single header file `bLua.h` with no extra libraries to build—just drop it into your project and use.
* **Member Function Support**: Easily binds regular functions, member functions, and `const` member functions.
* **Rich Type Support**: Built-in support for `std::string_view`, `std::string`, primitive types, custom user classes, plus `std::vector` / `std::map` / `std::unordered_map` / `std::array` / `std::optional` helpers.
* **Non-intrusive**: No need to inherit from any base class or decorate classes with intrusive macros.
* **Configurable ownership**: Owning / non-owning / custom deleter so Lua `__gc` does not free C++-owned pointers.
* **Stable type names**: User-provided metatable names (demangled `typeid` fallback on GCC/Clang).
* **API DX**: `__call` constructors, field properties, enums, arity-based overloads, lambdas/`std::function`, class statics, auto `__eq`/`__lt`/`__tostring`, and C++ `std::tuple` / `std::pair` multi-return.
* **Value objects and smart pointers**: Copy-in class values, `const T*` borrows, move-only `std::unique_ptr`, and `std::shared_ptr` sharing.
* **Inheritance**: transitive `reg_base<Derived, Base>` (order-independent method lookup) so a derived pointer can be used where a base is expected.
* **Modern CMake**: First-class support for `find_package(bLua)`, `FetchContent`, and CTest unit testing.

## Lua version matrix

| Runtime | Status | Notes |
|---------|--------|-------|
| Lua 5.4 | Supported (CI) | Primary target |
| Lua 5.3 | Supported (CI) | |
| Lua 5.2 | Supported (CI) | Version-neutral getter wrappers |
| Lua 5.1 / LuaJIT | Supported (CI) | Private compatibility helpers; no Lua API macro overrides |

## Usage

### 1. Lua Calling C++
Register a class and its member functions (supports global functions, member functions, const member functions, etc.):

```cpp
#include "bLua.h"

// Register global functions
bLua::reg_global_func(L, "newA", newA);
bLua::reg_global_func(L, "printA", printA);

// Register class with a stable name (recommended); default ownership is owning (delete on __gc)
bLua::reg_class<A>(L, "A");
bLua::reg_class_func(L, "get_this", &A::get_this);
bLua::reg_class_func(L, "get_int", &A::get_int);
bLua::reg_class_func(L, "get_int_const", &A::get_int_const);
bLua::reg_class_func(L, "set_int", &A::set_int);
bLua::reg_class_func(L, "get_string", &A::get_string);
bLua::reg_class_func(L, "set_string", &A::set_string);

// Non-owning (C++ keeps ownership; __gc does not delete)
// bLua::reg_class_non_owning<A>(L, "A");
// Custom deleter:
// bLua::reg_class_with_deleter<A>(L, my_free_A, "A");

// Constructor / property / enum / overload
bLua::reg_constructor<A, int>(L, "A_new");      // also enables A(1) via __call
bLua::reg_property(L, "a", &A::m_a);           // a.a field plus get_a / set_a
bLua::reg_enum<Color>(L, "Color", {{"Red", Color::Red}, {"Green", Color::Green}});
bLua::reg_global_overload(L, "add", add1, add2); // dispatch by argument count
// bLua::reg_class_overload(L, "add", static_cast<int(A::*)() const>(&A::add),
//                                  static_cast<int(A::*)(int) const>(&A::add));
// bLua::reg_base<Derived, Base>(L);            // after both classes are registered
// bLua::push(L, std::make_unique<A>(1));       // move ownership into Lua
// bLua::push(L, std::make_shared<A>(1));       // share ownership with Lua
```

Then invoke them in Lua:

```lua
local a = newA()          -- or A() / A(1) after reg_constructor
a:set_int(123)
print("a:get_int() ", a:get_int())
a.a = 10                   -- field property
print("a.a", a.a)
a:set_string("abc")
print("a:get_string() ", a:get_string())
```

### Ownership and registration contracts

```cpp
bLua::reg_class<A>(L, "A");                    // copied, state-local name
bLua::push(L, cpp_owned, bLua::ownership::non_owning);
// Names now require the state; replaces the former process-global API:
bLua::set_type_name<B>(L, "B");                // before registration
bLua::reg_class<B>(L);
const char* name = bLua::get_type_name<B>(L);    // borrowed until state closes / name changes
```

* Each Lua state has independent names and default ownership/deleters. The wrapper's
  destruction policy is fixed at creation, independent of subsequent registrations elsewhere.
* Identical class registrations are idempotent. Renaming/reconfiguring a registered class,
  or registering another type with the same name, throws `std::runtime_error`.
* Within one state, the same address and type reuse one live userdata. An explicit
  `push(L, ptr, ownership)` with conflicting ownership is rejected, never silently adopted.
  Implicit pushes/returned pointers reuse an existing wrapper's policy; class defaults apply
  only to new wrappers. Unrelated types at the same address are rejected. After `reg_base<Derived, Base>`,
  a derived pointer may be used where a base is expected, and base methods/properties are visible
  on derived objects; implicit downcasts are not performed.
* Constructors always return Lua-owned objects, even for a non-owning class default.
  Custom deleters must match the allocation and must not throw; each wrapper calls its captured
  deleter at most once. Repeated `__gc` is harmless; methods/properties reject finalized objects.
* Borrowed C++ objects must outlive every Lua reference. This is not a weak pointer to C++:
  external destruction cannot be detected automatically. Never give multiple Lua states owning
  wrappers for the same C++ allocation. Raw pointers returned to C++ are borrowed; keep a Lua
  reference rooted while using them. `const char*` / `string_view` results also borrow Lua storage.
* Registration/stack helpers called directly from C++ throw on validation errors. Do not invoke
  them from an unguarded C callback and let C++ exceptions cross Lua. Normal registered callbacks
  translate native exceptions to Lua errors after C++ temporaries have unwound.

### Errors and type conversion

`call_lua_global_func` / `call_lua_table_func` return an error string for Lua execution,
missing functions/tables, native exceptions, and result/argument conversion failures.
Lookup failures include the function or table path (`no function 'foo'`, `no table 'bar' in path '...'`).
Conversion failures include a position prefix (`argument 2:`, `return 1:`, `element 3:`). The
caller's Lua stack is restored. Result values are converted before updating outputs, so a
conversion failure does not partially overwrite them. Debug/traceback is optional; arbitrary
Lua error objects get a safe fallback message. Function/path lookup uses raw table keys,
not `__index` metamethods. Assignment/allocation failures in user-defined C++ result types are
not a transactional guarantee.

Numbers, booleans and strings are checked rather than silently coerced. Integer conversions
reject fractions/range overflow; values pushed as integers must fit `lua_Integer`. Lua 5.1/5.2
and LuaJIT number precision still depends on their runtime build (usually double).
Missing numeric/string results are errors, not zero/empty defaults. Nullable class pointers and
`const char*` accept `nil`; C++ callbacks receiving null pointers must handle them.

The protected boundary covers ordinary Lua errors and C++ exceptions, **not recoverable Lua
allocator exhaustion**, arbitrary host callbacks that call `lua_error` across live C++ RAII,
or hostile metatable/registry modification. Use a Lua library built as C with its normal
protected-call ABI, C++ exceptions enabled, and trusted host callbacks/deleters. Lua OOM can
longjmp over C++ temporaries during allocations; treat it as fatal rather than resume execution.

### Overload / property scope

`reg_global_overload` and `reg_class_overload` dispatch by argument count only (class methods
include `self`) and reject duplicate arities before replacing the binding. Same-arity, type-based
overload resolution is not implemented; use distinct Lua names or an explicit `static_cast` when
selecting a C++ overloaded function.

Non-const lvalue reference parameters (`T&`) are **rejected at compile time** because argument
conversion decays to a temporary copy and mutations would be lost. Prefer by-value, `const T&`,
or a pointer to a registered object. Capturing lambdas and `std::function` can be registered with
`reg_global_func` / `reg_class_func<T>`. Static member functions use `reg_class_func<T>(L, name,
&T::static_fn)`; colon calls drop the leading `self`.

When a registered class is equality-comparable, less-than comparable, or streamable with
`operator<<`, `reg_class` installs `__eq`, `__lt`, and/or `__tostring` automatically. Arithmetic
metamethods are not auto-installed.
`reg_property` still creates `get_name`/`set_name` methods and also installs Lua field accessors
through `__index` / `__newindex`. Const data members are getter-only; const getter functions can
be paired with a setter. `reg_constructor` still registers an optional named global and also
makes the registered type name a callable class table (`A(1)`). Additional named constructors
with the same arity reuse the existing `__call` slot.

Registered C++ functions may return `std::tuple` or `std::pair` to produce multiple Lua results.

### Inheritance, values, and smart pointers

Call `reg_base<Derived, Base>(L)` after both classes are registered and **before** objects are
pushed, so identity-cache aliases can be recorded. Upcasts are **transitive**: for `A ← B ← C`,
`reg_base<B,A>` and `reg_base<C,B>` (in either order) are enough for `C*` to be used as `A*` and
for `A`'s methods/properties to resolve on `C` objects, including methods registered on an
ancestor after the derived `reg_base`. There is no implicit downcast: a standalone `Base*` is
rejected as `Derived*`. `reg_base` requires a unique, unambiguously `static_cast`-able public base;
virtual bases and ambiguous multiple inheritance are not supported. Unrelated types at the same
address are still rejected. Multiple distinct subobject addresses can be aliased when `static_cast`
adjusts the pointer.

Copy-constructible registered classes can be pushed and read by value: the push copies into a new
Lua-owned object; the get copies out of the userdata. `const T*` is always a non-owning borrow
and cannot be Lua-owned. `std::unique_ptr<T>` must be moved into Lua (`push(L, std::move(p))` or
returned from a registered function); Lua then owns the object. It cannot be recovered as a
`unique_ptr` (that would steal from Lua). `std::shared_ptr<T>` copies the control block into the
wrapper; `lua_to_native` / parameters recover a `shared_ptr<T>` only from an exact-type
shared-backed userdata, not from a raw/unique wrapper or a derived `shared_ptr`. Do not mix a
unique or raw-owning wrapper with a `shared_ptr` at the same address. As with other owning
wrappers, do not give multiple Lua states owning references to the same allocation.

Sequence containers use `lua_Integer` indices (`lua_rawgeti` / `lua_rawseti` on Lua 5.3+; a
`lua_pushinteger` + `lua_rawget` / `lua_rawset` fallback on 5.1/5.2 when the index does not fit
`int`). `lua_createtable` hints are clamped to `int` because that is what the Lua API accepts.

### 2. Containers
```cpp
std::vector<int> v = bLua::to_vector<int>(L, index);
bLua::push_vector(L, v);

std::map<std::string, int> m = bLua::to_map<std::string, int>(L, index);
bLua::push_map(L, m);

std::unordered_map<std::string, int> um = bLua::to_unordered_map<std::string, int>(L, index);
bLua::push_unordered_map(L, um);

std::array<int, 3> a = bLua::to_array<int, 3>(L, index); // length must be exactly 3
bLua::push_array(L, a);

std::optional<int> o;           // nil ↔ nullopt, number ↔ value
bLua::push(L, std::optional<int>{7});
```
Conversions support nested vectors/maps and the supported scalar/pointer/optional types. Vectors
and arrays read Lua's 1-based sequence (`rawlen`); arrays require an exact length match. Holes and
non-sequence fields are not a dense-array contract. Maps / unordered_maps preserve `lua_next`'s
key. Key types are strict: numeric keys work with `map<int, V>`; `map<string, V>` rejects
numeric/mixed keys rather than stringifying them. Failures restore the stack. Empty tables convert
to empty containers.

### 3. C++ Calling Lua
#### Call Global Function
```cpp
int output_int = 0;
std::string output_str;
uint64_t output_int64 = 0;

int input_int = 123;
std::string input_str = "test";

auto err = bLua::call_lua_global_func(L, "global_func_name",
    std::tie(output_int, output_str, output_int64),
    input_int, input_str);

if (err) {
    printf("ret error: %s\n", err.value().c_str());
} else {
    printf("%d %s %llu\n", output_int, output_str.c_str(), output_int64);
}
```

#### Call Nested Table Function
```lua
function _G.test.func.test(a, b)
    return a - b
end
```
```cpp
auto err = bLua::call_lua_table_func(L, {"_G", "test", "func"}, "test",
    std::tie(output_int),
    input_int, input_int2);
```

For complete examples, refer to [test/test.cpp](test/test.cpp) and [test/test.lua](test/test.lua). See also [CHANGELOG.md](CHANGELOG.md).

## Integration

### Option 1: Direct Header Inclusion
Copy `bLua.h` into your project directory and `#include "bLua.h"`.

### Option 2: CMake FetchContent
```cmake
include(FetchContent)
FetchContent_Declare(
    bLua
    GIT_REPOSITORY https://github.com/esrrhs/bLua.git
    GIT_TAG master
)
FetchContent_MakeAvailable(bLua)

target_link_libraries(your_target PRIVATE bLua::bLua)
```

### Option 3: CMake find_package
After installing, use it directly in `CMakeLists.txt`:
```cmake
find_package(bLua REQUIRED)
target_link_libraries(your_target PRIVATE bLua::bLua)
```

The installed bLua prefix may be moved. Lua is an **external dependency**, not bundled with
bLua: the consumer must independently discover an ABI-compatible Lua installation (and the
same runtime family/version its host uses). Set `LUA_INCLUDE_DIR` / `LUA_LIBRARY` when needed,
especially for LuaJIT or machines with multiple versions. Exported bLua targets reference
`Lua::Lua`, not the producer's Lua paths; `find_dependency(Lua)` resolves them on the consumer.

## Build & Test
Build and run tests using modern CMake:
```bash
# Configure
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build test executable
cmake --build build

# Run unit tests
ctest --test-dir build --output-on-failure

# Debug with test-only ASan/UBSan (GCC/Clang)
cmake -B build/sanitize -DCMAKE_BUILD_TYPE=Debug -DBLUA_ENABLE_SANITIZERS=ON
cmake --build build/sanitize
ctest --test-dir build/sanitize --output-on-failure
```

The CTest suite includes integration, regressions, intentional C++/Lua failure-exit checks,
and install → move prefix → separate `find_package` consumer build/run. Checks remain enabled
in Release. CI config covers GCC/Clang × Lua 5.1–5.4, LuaJIT, macOS, Windows, and Linux Debug /
ASan+UBSan. Windows builds pinned official Lua 5.4.7 sources with MSVC; LuaJIT foreign unwinding is preserved.
This describes the workflow configuration, not proof that unpushed CI has run.

---

## Related Projects
* [Lua Family Bucket](https://github.com/esrrhs/lua-family-bucket)
