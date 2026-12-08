#pragma once

#if defined(__has_include)
  #if __has_include(<lua.hpp>)
    #include <lua.hpp>
  #elif __has_include(<lua.h>)
    extern "C" {
    #include <lua.h>
    #include <lualib.h>
    #include <lauxlib.h>
    }
  #else
    extern "C" {
    #include "lua.h"
    #include "lualib.h"
    #include "lauxlib.h"
    }
  #endif
#else
  extern "C" {
  #include "lua.h"
  #include "lualib.h"
  #include "lauxlib.h"
  }
#endif

#include <typeinfo>
#include <type_traits>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <map>
#include <unordered_map>
#include <array>
#include <optional>
#include <stdexcept>
#include <memory>
#include <functional>
#include <initializer_list>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <limits>
#include <cmath>
#include <sstream>
#include <ostream>

#if defined(__GNUG__) && !defined(_MSC_VER)
#include <cxxabi.h>
#endif

namespace bLua {
    enum class ownership { owning, non_owning };

    namespace internal {
        inline void ensure_stack(lua_State *L, int n) {
            if (!lua_checkstack(L, n)) throw std::runtime_error("Lua stack capacity exhausted");
        }
        inline int absindex(lua_State *L, int i) {
            return i > 0 || i <= LUA_REGISTRYINDEX ? i : lua_gettop(L) + i + 1;
        }
        inline size_t rawlen(lua_State *L, int i) {
#if LUA_VERSION_NUM < 502
            return lua_objlen(L, i);
#else
            return lua_rawlen(L, i);
#endif
        }
        inline void rawgetp(lua_State *L, int i, const void *p) {
            ensure_stack(L, 2);
            i = absindex(L, i);
            lua_pushlightuserdata(L, const_cast<void *>(p));
            lua_rawget(L, i);
        }
        inline void rawsetp(lua_State *L, int i, const void *p) {
            ensure_stack(L, 2);
            i = absindex(L, i);
            lua_pushlightuserdata(L, const_cast<void *>(p));
            lua_insert(L, -2);
            lua_rawset(L, i);
        }
        inline void rawfield(lua_State *L, int i, const char *name) {
            ensure_stack(L, 2);
            i = absindex(L, i);
            lua_pushstring(L, name);
            lua_rawget(L, i);
        }
        inline int table_hint(size_t n) {
            constexpr size_t cap = static_cast<size_t>(std::numeric_limits<int>::max());
            return n > cap ? std::numeric_limits<int>::max() : static_cast<int>(n);
        }
        inline void rawgeti_idx(lua_State *L, int i, lua_Integer n) {
            ensure_stack(L, 2);
            i = absindex(L, i);
#if LUA_VERSION_NUM >= 503
            lua_rawgeti(L, i, n);
#else
            if (n >= static_cast<lua_Integer>(std::numeric_limits<int>::min()) &&
                n <= static_cast<lua_Integer>(std::numeric_limits<int>::max())) {
                lua_rawgeti(L, i, static_cast<int>(n));
            } else {
                lua_pushinteger(L, n);
                lua_rawget(L, i);
            }
#endif
        }
        inline void rawseti_idx(lua_State *L, int i, lua_Integer n) {
            ensure_stack(L, 2);
            i = absindex(L, i);
#if LUA_VERSION_NUM >= 503
            lua_rawseti(L, i, n);
#else
            if (n >= static_cast<lua_Integer>(std::numeric_limits<int>::min()) &&
                n <= static_cast<lua_Integer>(std::numeric_limits<int>::max())) {
                lua_rawseti(L, i, static_cast<int>(n));
            } else {
                lua_pushinteger(L, n);
                lua_insert(L, -2);
                lua_rawset(L, i);
            }
#endif
        }
        inline void globals(lua_State *L) {
#if LUA_VERSION_NUM < 502
            lua_pushvalue(L, LUA_GLOBALSINDEX);
#else
            lua_pushglobaltable(L);
#endif
        }
        struct stack_guard {
            lua_State *L;
            int top;
            explicit stack_guard(lua_State *s) : L(s), top(lua_gettop(s)) {}
            ~stack_guard() { lua_settop(L, top); }
            stack_guard(const stack_guard &) = delete;
            stack_guard &operator=(const stack_guard &) = delete;
        };
        // Conversion context lives in the Lua registry, not thread_local: LuaJIT's
        // shared-library foreign DWARF unwinder mis-handles TLS access around the
        // C++ exception -> luaL_error boundary (errors become "unknown C++ exception").
        inline char conv_key;
        struct conv_scope;
        inline conv_scope *load_scope(lua_State *L) {
            if (!L) return nullptr;
            const int top = lua_gettop(L);
            lua_pushlightuserdata(L, &conv_key);
            lua_rawget(L, LUA_REGISTRYINDEX);
            auto *p = lua_type(L, -1) == LUA_TLIGHTUSERDATA
                ? static_cast<conv_scope *>(lua_touserdata(L, -1)) : nullptr;
            lua_settop(L, top);
            return p;
        }
        inline void store_scope(lua_State *L, conv_scope *s) {
            if (!L) return;
            lua_pushlightuserdata(L, &conv_key);
            if (s) lua_pushlightuserdata(L, s);
            else lua_pushnil(L);
            lua_rawset(L, LUA_REGISTRYINDEX);
        }
        struct conv_scope {
            lua_State *L;
            const char *kind;
            int index;
            conv_scope *prev;
            conv_scope(lua_State *state, const char *k, int i)
                : L(state), kind(k), index(i), prev(load_scope(state)) {
                store_scope(L, this);
            }
            ~conv_scope() { store_scope(L, prev); }
            conv_scope(const conv_scope &) = delete;
            conv_scope &operator=(const conv_scope &) = delete;
        };
        inline std::string conv_prefix(lua_State *L) {
            std::vector<const conv_scope *> stack;
            for (auto *c = load_scope(L); c; c = c->prev) stack.push_back(c);
            std::string pre;
            for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                if (!pre.empty()) pre += ": ";
                pre += (*it)->kind;
                if ((*it)->index > 0) {
                    pre += ' ';
                    pre += std::to_string((*it)->index);
                }
            }
            return pre;
        }
        [[noreturn]] inline void fail(lua_State *L, const std::string &s) {
            auto pre = conv_prefix(L);
            throw std::runtime_error(pre.empty() ? s : pre + ": " + s);
        }
        [[noreturn]] inline void fail(lua_State *L, const char *s) { fail(L, std::string(s ? s : "")); }

        // Never luaL_error while an exception / argument tuple is alive. All validation
        // below throws C++; only this outermost callback converts it to a Lua error.
        template<int (*Fn)(lua_State *)>
        int boundary(lua_State *L) {
            char error[1024];
            try { return Fn(L); }
            catch (const std::exception &e) { std::snprintf(error, sizeof(error), "%s", e.what()); }
            catch (...) {
#if defined(__GNUG__) && !defined(_MSC_VER)
                // LuaJIT uses foreign DWARF exceptions for Lua errors on ELF targets.
                // Do not consume them (or terminate at a noexcept boundary): let Lua's
                // protected call catch its own unwinder. Native C++ exceptions have a type.
                if (abi::__cxa_current_exception_type() == nullptr) throw;
#endif
                std::snprintf(error, sizeof(error), "unknown C++ exception");
            }
            return luaL_error(L, "%s", error);
        }

        template<typename T> inline char type_key;
        template<typename T> inline char meta_key;
        template<typename T> inline char table_key;
        template<typename T> inline char class_table_key;
        template<typename T> inline char getters_key;
        template<typename T> inline char setters_key;
        inline char parents_key;
        inline char cache_key;
        inline char type_map_key;
        enum class hold : unsigned char { none, shared };
        using cast_fn = void *(*)(void *);

        template<typename T> const std::string &fallback_name() {
            static const std::string name = [] {
#if defined(__GNUG__) && !defined(_MSC_VER)
                int status = 0;
                std::unique_ptr<char, decltype(&std::free)> demangled(
                    abi::__cxa_demangle(typeid(T).name(), nullptr, nullptr, &status), &std::free);
                if (status == 0 && demangled) return std::string(demangled.get());
#endif
                return std::string(typeid(T).name());
            }();
            return name;
        }
        template<typename T> void delete_object(T *p) { delete p; }
        struct class_state_hdr {
            std::string name;
            ownership own = ownership::owning;
            bool registered = false;
            struct upcast {
                const void *derived_table = nullptr;
                const void *derived_type = nullptr;
                std::vector<cast_fn> steps;
            };
            struct base_alias {
                const void *base_type = nullptr;
                const void *base_table = nullptr;
                std::vector<cast_fn> steps;
            };
            std::vector<upcast> upcasts;   // types that derive from this
            std::vector<base_alias> bases; // bases of this (transitive)
        };
        template<typename T> struct class_state : class_state_hdr {
            class_state() { name = fallback_name<T>(); }
            void (*deleter)(T *) = &delete_object<T>;
        };
        inline void *apply_cast(const std::vector<cast_fn> &steps, void *p) {
            for (auto fn : steps) p = fn(p);
            return p;
        }
        inline bool same_steps(const std::vector<cast_fn> &a, const std::vector<cast_fn> &b) {
            return a == b;
        }
        template<typename T> int free_state(lua_State *L) {
            // Private metatable, not exposed through any object.
            static_cast<class_state<T> *>(lua_touserdata(L, 1))->~class_state<T>();
            return 0;
        }
        inline void ensure_type_map(lua_State *L) {
            rawgetp(L, LUA_REGISTRYINDEX, &type_map_key);
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_newtable(L);
                lua_pushvalue(L, -1);
                rawsetp(L, LUA_REGISTRYINDEX, &type_map_key);
            }
        }
        inline void publish_type(lua_State *L, const void *type, class_state_hdr *hdr) {
            ensure_type_map(L);
            lua_pushlightuserdata(L, const_cast<void *>(type));
            lua_pushlightuserdata(L, hdr);
            lua_rawset(L, -3);
            lua_pop(L, 1);
        }
        inline class_state_hdr *find_type(lua_State *L, const void *type) {
            stack_guard guard(L);
            ensure_type_map(L);
            lua_pushlightuserdata(L, const_cast<void *>(type));
            lua_rawget(L, -2);
            if (lua_type(L, -1) != LUA_TLIGHTUSERDATA) return nullptr;
            return static_cast<class_state_hdr *>(lua_touserdata(L, -1));
        }
        template<typename T> class_state<T> &state(lua_State *L) {
            stack_guard guard(L);
            ensure_stack(L, 8);
            rawgetp(L, LUA_REGISTRYINDEX, &meta_key<T>);
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                auto p = static_cast<class_state<T> *>(lua_newuserdata(L, sizeof(class_state<T>)));
                new (p) class_state<T>();
                lua_newtable(L);
                lua_pushcfunction(L, free_state<T>);
                lua_setfield(L, -2, "__gc");
                lua_setmetatable(L, -2);
                lua_pushvalue(L, -1);
                rawsetp(L, LUA_REGISTRYINDEX, &meta_key<T>);
                publish_type(L, &type_key<T>, p);
            }
            return *static_cast<class_state<T> *>(lua_touserdata(L, -1));
        }
        template<typename T> void push_metatable(lua_State *L) {
            rawgetp(L, LUA_REGISTRYINDEX, &table_key<T>);
            if (!lua_istable(L, -1)) { lua_pop(L, 1); fail(L, "class is not registered"); }
        }
        struct userdata_base {
            const void *type;
            void *ptr;
            bool alive;
            bool owning;
            hold extra_kind;
            void *extra;
            void (*drop_extra)(void *);
        };
        template<typename T> struct userdata {
            userdata_base base;
            void (*const deleter)(T *); // fixed when this wrapper is created
        };
        template<typename H> void drop_holder(void *e) { delete static_cast<H *>(e); }
        inline void clear_extra(userdata_base *ud) {
            if (ud->drop_extra && ud->extra) ud->drop_extra(ud->extra);
            ud->extra = nullptr;
            ud->drop_extra = nullptr;
            ud->extra_kind = hold::none;
        }
        template<typename T> userdata<T> *test_object(lua_State *L, int i) {
            ensure_stack(L, 3);
            i = absindex(L, i);
            if (lua_type(L, i) != LUA_TUSERDATA || rawlen(L, i) != sizeof(userdata<T>)) return nullptr;
            stack_guard guard(L);
            if (!lua_getmetatable(L, i)) return nullptr;
            rawgetp(L, LUA_REGISTRYINDEX, &table_key<T>);
            if (!lua_rawequal(L, -1, -2)) return nullptr;
            // Do not interpret foreign userdata's bytes before validating its metatable.
            auto ud = static_cast<userdata<T> *>(lua_touserdata(L, i));
            return ud->base.type == &type_key<T> ? ud : nullptr;
        }
        // Validate the metatable against a known derived type before reading bytes.
        template<typename T> T *try_upcast_ptr(lua_State *L, int i) {
            ensure_stack(L, 4);
            i = absindex(L, i);
            if (lua_type(L, i) != LUA_TUSERDATA) return nullptr;
            if (!lua_getmetatable(L, i)) return nullptr;
            const auto &meta = state<T>(L);
            for (const auto &u : meta.upcasts) {
                rawgetp(L, LUA_REGISTRYINDEX, u.derived_table);
                const bool match = lua_rawequal(L, -1, -2);
                lua_pop(L, 1);
                if (!match) continue;
                lua_pop(L, 1);
                auto ud = static_cast<userdata_base *>(lua_touserdata(L, i));
                if (!ud || ud->type != u.derived_type) return nullptr;
                if (!ud->alive || !ud->ptr) fail(L, "object has been destroyed");
                return static_cast<T *>(apply_cast(u.steps, ud->ptr));
            }
            lua_pop(L, 1);
            return nullptr;
        }
        template<typename T> T *check_t(lua_State *L, int i) {
            if (auto ud = test_object<T>(L, i)) {
                if (!ud->base.alive || !ud->base.ptr) fail(L, "object has been destroyed");
                return static_cast<T *>(ud->base.ptr);
            }
            if (auto *p = try_upcast_ptr<T>(L, i)) return p;
            auto &meta = state<T>(L);
            if (!meta.registered) fail(L, "wrong userdata type (or class is not registered)");
            fail(L, std::string("expected ") + meta.name + " (or derived)");
        }
        template<typename T, typename = void> struct has_eq_op : std::false_type {};
        template<typename T> struct has_eq_op<T, std::void_t<decltype(
            std::declval<const T &>() == std::declval<const T &>())>> : std::true_type {};
        template<typename T, typename = void> struct has_lt_op : std::false_type {};
        template<typename T> struct has_lt_op<T, std::void_t<decltype(
            std::declval<const T &>() < std::declval<const T &>())>> : std::true_type {};
        template<typename T, typename = void> struct has_ostream_op : std::false_type {};
        template<typename T> struct has_ostream_op<T, std::void_t<decltype(
            std::declval<std::ostream &>() << std::declval<const T &>())>> : std::true_type {};

        template<typename T> int metamethod_eq(lua_State *L) {
            auto *a = test_object<T>(L, 1);
            auto *b = test_object<T>(L, 2);
            if (!a || !b || !a->base.alive || !b->base.alive || !a->base.ptr || !b->base.ptr) {
                lua_pushboolean(L, 0);
                return 1;
            }
            lua_pushboolean(L, (*static_cast<T *>(a->base.ptr) == *static_cast<T *>(b->base.ptr)) ? 1 : 0);
            return 1;
        }
        template<typename T> int metamethod_lt(lua_State *L) {
            auto *a = test_object<T>(L, 1);
            auto *b = test_object<T>(L, 2);
            if (!a || !b || !a->base.alive || !b->base.alive || !a->base.ptr || !b->base.ptr)
                fail(L, "cannot compare destroyed or mismatched userdata");
            lua_pushboolean(L, (*static_cast<T *>(a->base.ptr) < *static_cast<T *>(b->base.ptr)) ? 1 : 0);
            return 1;
        }
        template<typename T> int metamethod_tostring(lua_State *L) {
            auto *p = check_t<T>(L, 1);
            std::ostringstream os;
            os << *p;
            const auto s = os.str();
            lua_pushlstring(L, s.data(), s.size());
            return 1;
        }
        template<typename T> void install_ops(lua_State *L) {
            // Metatable is on top of the stack.
            if constexpr (has_eq_op<T>::value) {
                lua_pushcfunction(L, boundary<metamethod_eq<T>>);
                lua_setfield(L, -2, "__eq");
            }
            if constexpr (has_lt_op<T>::value) {
                lua_pushcfunction(L, boundary<metamethod_lt<T>>);
                lua_setfield(L, -2, "__lt");
            }
            if constexpr (has_ostream_op<T>::value) {
                lua_pushcfunction(L, boundary<metamethod_tostring<T>>);
                lua_setfield(L, -2, "__tostring");
            }
        }

        template<typename T> int free_class(lua_State *L) {
            auto ud = test_object<T>(L, 1);
            if (!ud) return 0;
            auto p = static_cast<T *>(ud->base.ptr);
            const bool alive = ud->base.alive;
            ud->base.ptr = nullptr;
            ud->base.alive = false; // invalidate before any possibly re-entrant deleter
            if (alive && ud->base.owning && p && ud->deleter) ud->deleter(p);
            clear_extra(&ud->base);
            return 0;
        }
        template<typename T> void alias_bases(lua_State *L, T *p, int cache_idx, int ud_idx) {
            cache_idx = absindex(L, cache_idx);
            ud_idx = absindex(L, ud_idx);
            for (const auto &b : state<T>(L).bases) {
                void *addr = apply_cast(b.steps, static_cast<void *>(p));
                lua_pushvalue(L, ud_idx);
                rawsetp(L, cache_idx, addr);
            }
        }
        template<typename T> bool reuse_cached(lua_State *L, T *p, ownership own, void (*del)(T *), bool reuse_policy) {
            if (auto ud = test_object<T>(L, -1)) {
                if (ud->base.alive) {
                    if (!reuse_policy && (ud->base.owning != (own == ownership::owning) || ud->deleter != del))
                        fail(L, "pointer ownership/deleter conflict");
                    lua_remove(L, -2);
                    return true;
                }
                return false;
            }
            if (try_upcast_ptr<T>(L, -1) == p) {
                auto hdr = static_cast<userdata_base *>(lua_touserdata(L, -1));
                if (!hdr || !hdr->alive) fail(L, "object has been destroyed");
                const bool cached_owning = hdr->owning;
                if (!reuse_policy && cached_owning != (own == ownership::owning))
                    fail(L, "pointer ownership/deleter conflict");
                lua_remove(L, -2);
                return true;
            }
            if (!lua_isnil(L, -1)) fail(L, "pointer is already exposed with a different type");
            return false;
        }
        template<typename T> void push_ptr(lua_State *L, T *p, ownership own, bool reuse_policy = false) {
            using U = std::remove_const_t<T>;
            if constexpr (std::is_const_v<T>) {
                if (own == ownership::owning) fail(L, "const pointers cannot be Lua-owned");
                push_ptr<U>(L, const_cast<U *>(p), ownership::non_owning, reuse_policy);
                return;
            } else {
                if (!p) { lua_pushnil(L); return; }
                auto &meta = state<T>(L);
                if (!meta.registered) fail(L, "register class before pushing its objects");
                auto del = own == ownership::owning ? meta.deleter : nullptr;
                const int top = lua_gettop(L);
                ensure_stack(L, 8);
                try {
                    rawgetp(L, LUA_REGISTRYINDEX, &cache_key);
                    if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        lua_newtable(L);
                        lua_newtable(L);
                        lua_pushliteral(L, "v"); lua_setfield(L, -2, "__mode");
                        lua_setmetatable(L, -2);
                        lua_pushvalue(L, -1); rawsetp(L, LUA_REGISTRYINDEX, &cache_key);
                    }
                    rawgetp(L, -1, p);
                    if (reuse_cached<T>(L, p, own, del, reuse_policy)) return;
                    lua_pop(L, 1);
                    auto ud = static_cast<userdata<T> *>(lua_newuserdata(L, sizeof(userdata<T>)));
                    new (ud) userdata<T>{{&type_key<T>, p, true, own == ownership::owning, hold::none, nullptr, nullptr}, del};
                    push_metatable<T>(L); lua_setmetatable(L, -2);
                    lua_pushvalue(L, -1); rawsetp(L, -3, p);
                    alias_bases<T>(L, p, -2, -1);
                    lua_remove(L, -2);
                } catch (...) { lua_settop(L, top); throw; }
            }
        }
        template<typename T> void push_shared(lua_State *L, const std::shared_ptr<T> &holder) {
            if (!holder) { lua_pushnil(L); return; }
            T *p = holder.get();
            auto &meta = state<T>(L);
            if (!meta.registered) fail(L, "register class before pushing its objects");
            const int top = lua_gettop(L);
            ensure_stack(L, 8);
            try {
                rawgetp(L, LUA_REGISTRYINDEX, &cache_key);
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_newtable(L);
                    lua_newtable(L);
                    lua_pushliteral(L, "v"); lua_setfield(L, -2, "__mode");
                    lua_setmetatable(L, -2);
                    lua_pushvalue(L, -1); rawsetp(L, LUA_REGISTRYINDEX, &cache_key);
                }
                rawgetp(L, -1, p);
                if (auto ud = test_object<T>(L, -1)) {
                    if (!ud->base.alive) fail(L, "object has been destroyed");
                    if (ud->base.extra_kind != hold::shared || !ud->base.extra)
                        fail(L, "pointer ownership/deleter conflict");
                    *static_cast<std::shared_ptr<T> *>(ud->base.extra) = holder;
                    lua_remove(L, -2);
                    return;
                }
                if (!lua_isnil(L, -1)) fail(L, "pointer is already exposed with a different type");
                lua_pop(L, 1);
                auto ud = static_cast<userdata<T> *>(lua_newuserdata(L, sizeof(userdata<T>)));
                new (ud) userdata<T>{{&type_key<T>, p, true, true, hold::shared,
                    new std::shared_ptr<T>(holder), &drop_holder<std::shared_ptr<T>>}, nullptr};
                push_metatable<T>(L); lua_setmetatable(L, -2);
                lua_pushvalue(L, -1); rawsetp(L, -3, p);
                alias_bases<T>(L, p, -2, -1);
                lua_remove(L, -2);
            } catch (...) { lua_settop(L, top); throw; }
        }
        template<typename T> void push_unique(lua_State *L, std::unique_ptr<T> holder) {
            if (!holder) { lua_pushnil(L); return; }
            T *p = holder.release();
            try {
                push_ptr(L, p, ownership::owning, false);
            } catch (...) {
                holder.reset(p);
                throw;
            }
        }

        template<typename T, typename Enable = void> struct converter;
        template<typename T> T lua_to_native(lua_State *L, int i) { return converter<T>::get(L, i); }
        template<typename T> void native_to_lua(lua_State *L, const T &v) { converter<std::decay_t<T>>::push(L, v); }
        template<typename T> void native_to_lua(lua_State *L, T *v, ownership own) { push_ptr(L, v, own); }

        template<typename T> struct converter<T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>>> {
            static T get(lua_State *L, int i) {
                if (lua_type(L, i) != LUA_TNUMBER) fail(L, "number expected");
#if LUA_VERSION_NUM >= 503
                if (lua_isinteger(L, i)) {
                    const lua_Integer n = lua_tointeger(L, i);
                    if constexpr (std::is_unsigned_v<T>) {
                        if (n < 0 || static_cast<lua_Unsigned>(n) > std::numeric_limits<T>::max()) fail(L, "integer out of range");
                    } else {
                        if (n < std::numeric_limits<T>::lowest() || n > std::numeric_limits<T>::max()) fail(L, "integer out of range");
                    }
                    return static_cast<T>(n);
                }
#endif
                const lua_Number n = lua_tonumber(L, i);
                // Avoid undefined out-of-range floating-to-integer conversions, including NaN.
                const long double value = static_cast<long double>(n);
                const long double limit = std::ldexp(1.0L, std::numeric_limits<T>::digits);
                const long double lower = std::is_signed_v<T> ? -limit : 0.0L;
                if (!(value >= lower && value < limit)) fail(L, "integer out of range");
                if (std::trunc(n) != n) fail(L, "integer expected");
                return static_cast<T>(n);
            }
            static void push(lua_State *L, T v) {
                if constexpr (std::is_unsigned_v<T>) {
                    if (v > static_cast<std::make_unsigned_t<lua_Integer>>(std::numeric_limits<lua_Integer>::max()))
                        fail(L, "integer does not fit lua_Integer");
                } else if constexpr (sizeof(T) > sizeof(lua_Integer)) {
                    if (v < std::numeric_limits<lua_Integer>::lowest() || v > std::numeric_limits<lua_Integer>::max())
                        fail(L, "integer does not fit lua_Integer");
                }
                lua_pushinteger(L, static_cast<lua_Integer>(v));
            }
        };
        template<typename T> struct converter<T, std::enable_if_t<std::is_floating_point_v<T>>> {
            static T get(lua_State *L, int i) {
                if (lua_type(L, i) != LUA_TNUMBER) fail(L, "number expected");
                return static_cast<T>(lua_tonumber(L, i));
            }
            static void push(lua_State *L, T v) { lua_pushnumber(L, static_cast<lua_Number>(v)); }
        };
        template<> struct converter<bool> {
            static bool get(lua_State *L, int i) {
                if (lua_type(L, i) != LUA_TBOOLEAN) fail(L, "boolean expected");
                return lua_toboolean(L, i) != 0;
            }
            static void push(lua_State *L, bool v) { lua_pushboolean(L, v); }
        };
        template<> struct converter<std::string> {
            static std::string get(lua_State *L, int i) {
                if (lua_type(L, i) != LUA_TSTRING) fail(L, "string expected");
                size_t n = 0; const char *s = lua_tolstring(L, i, &n);
                return std::string(s, n);
            }
            static void push(lua_State *L, const std::string &s) { lua_pushlstring(L, s.data(), s.size()); }
        };
        template<> struct converter<std::string_view> {
            static std::string_view get(lua_State *L, int i) {
                if (lua_type(L, i) != LUA_TSTRING) fail(L, "string expected");
                size_t n = 0; const char *s = lua_tolstring(L, i, &n);
                return std::string_view(s, n);
            }
            static void push(lua_State *L, std::string_view s) { lua_pushlstring(L, s.empty() ? "" : s.data(), s.size()); }
        };
        template<> struct converter<const char *> {
            static const char *get(lua_State *L, int i) {
                if (lua_isnil(L, i)) return nullptr;
                if (lua_type(L, i) != LUA_TSTRING) fail(L, "string or nil expected");
                return lua_tostring(L, i);
            }
            static void push(lua_State *L, const char *s) { if (s) lua_pushstring(L, s); else lua_pushnil(L); }
        };
        template<> struct converter<char *> {
            static void push(lua_State *L, const char *s) { converter<const char *>::push(L, s); }
        };
        template<> struct converter<std::nullptr_t> {
            static void push(lua_State *L, std::nullptr_t) { lua_pushnil(L); }
        };
        template<typename T> struct converter<T *, std::enable_if_t<!std::is_same_v<std::remove_cv_t<T>, char>>> {
            static T *get(lua_State *L, int i) {
                using U = std::remove_const_t<T>;
                if (lua_isnil(L, i)) return nullptr;
                return check_t<U>(L, i);
            }
            static void push(lua_State *L, T *p) {
                using U = std::remove_const_t<T>;
                if constexpr (std::is_const_v<T>)
                    push_ptr(L, const_cast<U *>(p), ownership::non_owning, true);
                else
                    push_ptr(L, p, state<U>(L).own, true);
            }
        };
        template<typename T> struct is_unique_ptr : std::false_type {};
        template<typename T, typename D> struct is_unique_ptr<std::unique_ptr<T, D>> : std::true_type {};
        template<typename T> struct is_shared_ptr : std::false_type {};
        template<typename T> struct is_shared_ptr<std::shared_ptr<T>> : std::true_type {};
        template<typename T> struct is_std_vector : std::false_type {};
        template<typename T, typename A> struct is_std_vector<std::vector<T, A>> : std::true_type {};
        template<typename T> struct is_std_map : std::false_type {};
        template<typename K, typename V, typename C, typename A> struct is_std_map<std::map<K, V, C, A>> : std::true_type {};
        template<typename T> struct is_std_unordered_map : std::false_type {};
        template<typename K, typename V, typename H, typename E, typename A>
        struct is_std_unordered_map<std::unordered_map<K, V, H, E, A>> : std::true_type {};
        template<typename T> struct is_std_array : std::false_type {};
        template<typename T, size_t N> struct is_std_array<std::array<T, N>> : std::true_type {};
        template<typename T> struct is_tuple_like : std::false_type {};
        template<typename... Ts> struct is_tuple_like<std::tuple<Ts...>> : std::true_type {};
        template<typename A, typename B> struct is_tuple_like<std::pair<A, B>> : std::true_type {};
        template<typename T> struct is_optional : std::false_type {};
        template<typename T> struct is_optional<std::optional<T>> : std::true_type {};
        template<typename T, typename = void> struct has_call_op : std::false_type {};
        template<typename T> struct has_call_op<T, std::void_t<decltype(&T::operator())>> : std::true_type {};
        template<typename T> constexpr bool is_user_class_v =
            std::is_class_v<T> && std::is_copy_constructible_v<T> &&
            !std::is_same_v<T, std::string> && !std::is_same_v<T, std::string_view> &&
            !is_unique_ptr<T>::value && !is_shared_ptr<T>::value &&
            !is_std_vector<T>::value && !is_std_map<T>::value && !is_std_unordered_map<T>::value &&
            !is_std_array<T>::value && !is_tuple_like<T>::value && !is_optional<T>::value &&
            !has_call_op<T>::value;
        template<typename T> struct converter<std::unique_ptr<T>> {
            static std::unique_ptr<T> get(lua_State *L, int) {
                fail(L, "unique_ptr can only be moved into Lua, not recovered");
                return {};
            }
            static void push(lua_State *L, const std::unique_ptr<T> &) {
                fail(L, "unique_ptr must be moved into Lua");
            }
        };
        template<typename T> void native_to_lua(lua_State *L, std::unique_ptr<T> &&v) { push_unique(L, std::move(v)); }
        template<typename T> struct converter<std::shared_ptr<T>> {
            static std::shared_ptr<T> get(lua_State *L, int i) {
                if (lua_isnil(L, i)) return {};
                auto ud = test_object<T>(L, i);
                if (!ud) fail(L, std::string("expected shared_ptr-backed ") + state<T>(L).name);
                if (!ud->base.alive || !ud->base.ptr) fail(L, "object has been destroyed");
                if (ud->base.extra_kind != hold::shared || !ud->base.extra)
                    fail(L, "userdata is not shared_ptr-backed");
                return *static_cast<std::shared_ptr<T> *>(ud->base.extra);
            }
            static void push(lua_State *L, const std::shared_ptr<T> &p) { push_shared(L, p); }
        };
        template<typename T> struct converter<T, std::enable_if_t<is_user_class_v<T>>> {
            static T get(lua_State *L, int i) { return *check_t<T>(L, i); }
            static void push(lua_State *L, const T &v) {
                auto p = std::make_unique<T>(v);
                push_unique(L, std::move(p));
            }
        };
        template<typename E> struct converter<E, std::enable_if_t<std::is_enum_v<E>>> {
            using U = std::underlying_type_t<E>;
            static E get(lua_State *L, int i) { return static_cast<E>(converter<U>::get(L, i)); }
            static void push(lua_State *L, E v) { converter<U>::push(L, static_cast<U>(v)); }
        };
        template<typename T> struct converter<std::vector<T>> {
            static std::vector<T> get(lua_State *L, int i) {
                stack_guard guard(L); ensure_stack(L, 4); i = absindex(L, i);
                if (!lua_istable(L, i)) fail(L, "table expected for vector");
                std::vector<T> result; const size_t n = rawlen(L, i); result.reserve(n);
                for (size_t k = 1; k <= n; ++k) {
                    const lua_Integer idx = static_cast<lua_Integer>(k);
                    conv_scope scope(L, "element", idx > 0 && idx <= std::numeric_limits<int>::max()
                                             ? static_cast<int>(idx) : 0);
                    rawgeti_idx(L, i, idx);
                    result.push_back(lua_to_native<T>(L, -1)); lua_pop(L, 1);
                }
                return result;
            }
            static void push(lua_State *L, const std::vector<T> &v) {
                const int top = lua_gettop(L);
                ensure_stack(L, 4);
                try {
                    lua_createtable(L, table_hint(v.size()), 0);
                    for (size_t k = 0; k < v.size(); ++k) {
                        if constexpr (std::is_same_v<T, bool>) native_to_lua(L, static_cast<bool>(v[k]));
                        else native_to_lua(L, v[k]);
                        rawseti_idx(L, -2, static_cast<lua_Integer>(k + 1));
                    }
                } catch (...) { lua_settop(L, top); throw; }
            }
        };
        template<typename K, typename V> struct converter<std::map<K, V>> {
            static std::map<K, V> get(lua_State *L, int i) {
                stack_guard guard(L); ensure_stack(L, 4); i = absindex(L, i);
                if (!lua_istable(L, i)) fail(L, "table expected for map");
                std::map<K, V> result;
                lua_pushnil(L);
                while (lua_next(L, i)) {
                    // Preserve lua_next's original key even if a converter manipulates its slot.
                    lua_pushvalue(L, -2);
                    K key; V value;
                    { conv_scope scope(L, "map key", 0); key = lua_to_native<K>(L, -1); }
                    lua_pop(L, 1);
                    { conv_scope scope(L, "map value", 0); value = lua_to_native<V>(L, -1); }
                    if (!result.emplace(std::move(key), std::move(value)).second) fail(L, "duplicate converted map key");
                    lua_pop(L, 1);
                }
                return result;
            }
            static void push(lua_State *L, const std::map<K, V> &m) {
                const int top = lua_gettop(L);
                ensure_stack(L, 4);
                try {
                    lua_createtable(L, 0, table_hint(m.size()));
                    for (const auto &kv : m) {
                        native_to_lua(L, kv.first);
                        if (lua_isnil(L, -1)) fail(L, "nil map key");
                        if (lua_type(L, -1) == LUA_TNUMBER && std::isnan(lua_tonumber(L, -1))) fail(L, "NaN map key");
                        native_to_lua(L, kv.second); lua_rawset(L, -3);
                    }
                } catch (...) { lua_settop(L, top); throw; }
            }
        };
        template<typename T> struct converter<std::optional<T>> {
            static std::optional<T> get(lua_State *L, int i) {
                if (lua_isnoneornil(L, i)) return std::nullopt;
                return lua_to_native<T>(L, i);
            }
            static void push(lua_State *L, const std::optional<T> &v) {
                if (!v) lua_pushnil(L);
                else native_to_lua(L, *v);
            }
        };
        template<typename K, typename V> struct converter<std::unordered_map<K, V>> {
            static std::unordered_map<K, V> get(lua_State *L, int i) {
                stack_guard guard(L); ensure_stack(L, 4); i = absindex(L, i);
                if (!lua_istable(L, i)) fail(L, "table expected for unordered_map");
                std::unordered_map<K, V> result;
                lua_pushnil(L);
                while (lua_next(L, i)) {
                    lua_pushvalue(L, -2);
                    K key; V value;
                    { conv_scope scope(L, "map key", 0); key = lua_to_native<K>(L, -1); }
                    lua_pop(L, 1);
                    { conv_scope scope(L, "map value", 0); value = lua_to_native<V>(L, -1); }
                    if (!result.emplace(std::move(key), std::move(value)).second) fail(L, "duplicate converted map key");
                    lua_pop(L, 1);
                }
                return result;
            }
            static void push(lua_State *L, const std::unordered_map<K, V> &m) {
                const int top = lua_gettop(L);
                ensure_stack(L, 4);
                try {
                    lua_createtable(L, 0, table_hint(m.size()));
                    for (const auto &kv : m) {
                        native_to_lua(L, kv.first);
                        if (lua_isnil(L, -1)) fail(L, "nil map key");
                        if (lua_type(L, -1) == LUA_TNUMBER && std::isnan(lua_tonumber(L, -1))) fail(L, "NaN map key");
                        native_to_lua(L, kv.second); lua_rawset(L, -3);
                    }
                } catch (...) { lua_settop(L, top); throw; }
            }
        };
        template<typename T, size_t N> struct converter<std::array<T, N>> {
            static std::array<T, N> get(lua_State *L, int i) {
                stack_guard guard(L); ensure_stack(L, 4); i = absindex(L, i);
                if (!lua_istable(L, i)) fail(L, "table expected for array");
                if (rawlen(L, i) != N) fail(L, "array size mismatch");
                std::array<T, N> result{};
                for (size_t k = 0; k < N; ++k) {
                    const lua_Integer idx = static_cast<lua_Integer>(k + 1);
                    conv_scope scope(L, "element", idx > 0 && idx <= std::numeric_limits<int>::max()
                                             ? static_cast<int>(idx) : 0);
                    rawgeti_idx(L, i, idx);
                    result[k] = lua_to_native<T>(L, -1); lua_pop(L, 1);
                }
                return result;
            }
            static void push(lua_State *L, const std::array<T, N> &v) {
                const int top = lua_gettop(L);
                ensure_stack(L, 4);
                try {
                    lua_createtable(L, table_hint(N), 0);
                    for (size_t k = 0; k < N; ++k) {
                        if constexpr (std::is_same_v<T, bool>) native_to_lua(L, static_cast<bool>(v[k]));
                        else native_to_lua(L, v[k]);
                        rawseti_idx(L, -2, static_cast<lua_Integer>(k + 1));
                    }
                } catch (...) { lua_settop(L, top); throw; }
            }
        };

        template<typename... A> struct arg_pack {
            static constexpr bool has_non_const_lref =
                ((std::is_lvalue_reference_v<A> && !std::is_const_v<std::remove_reference_t<A>>) || ...);
        };
        template<> struct arg_pack<> { static constexpr bool has_non_const_lref = false; };

        template<typename F, typename Enable = void> struct function_traits;
        template<typename R, typename... A> struct function_traits<R (*)(A...)> {
            using result = R; using args = std::tuple<std::decay_t<A>...>;
            using raw_args = arg_pack<A...>;
            static constexpr int offset = 1;
            static constexpr bool is_member = false;
        };
        template<typename T, typename R, typename... A> struct function_traits<R (T::*)(A...)> {
            using result = R; using args = std::tuple<std::decay_t<A>...>; using object = T;
            using raw_args = arg_pack<A...>;
            static constexpr int offset = 2;
            static constexpr bool is_member = true;
        };
        template<typename T, typename R, typename... A> struct function_traits<R (T::*)(A...) const>
            : function_traits<R (T::*)(A...)> {};
        // Lambdas / functors / std::function: treat operator() as a free callable (no Lua self).
        template<typename F>
        struct function_traits<F, std::enable_if_t<std::is_class_v<std::decay_t<F>> && has_call_op<std::decay_t<F>>::value>> {
        private:
            using call_ptr = decltype(&std::decay_t<F>::operator());
            using underlying = function_traits<call_ptr>;
        public:
            using result = typename underlying::result;
            using args = typename underlying::args;
            using raw_args = typename underlying::raw_args;
            static constexpr int offset = 1;
            static constexpr bool is_member = false;
        };
        template<typename Traits> inline void reject_non_const_refs() {
            static_assert(!Traits::raw_args::has_non_const_lref,
                "bLua rejects non-const lvalue reference parameters (they would silently bind to a temporary copy). "
                "Pass by value, const reference, or pointer to a registered object instead.");
        }
        template<typename Tuple, size_t... I> Tuple read_args([[maybe_unused]] lua_State *L, [[maybe_unused]] int offset, std::index_sequence<I...>) {
            return Tuple{[&] {
                conv_scope scope(L, "argument", offset + static_cast<int>(I));
                return lua_to_native<std::tuple_element_t<I, Tuple>>(L, offset + static_cast<int>(I));
            }()...};
        }
        template<typename Tuple> int push_result(lua_State *L, Tuple &&value) {
            if constexpr (is_tuple_like<std::decay_t<Tuple>>::value) {
                return std::apply([&](auto &&...xs) {
                    (native_to_lua(L, std::forward<decltype(xs)>(xs)), ...);
                    return static_cast<int>(sizeof...(xs));
                }, std::forward<Tuple>(value));
            } else {
                native_to_lua(L, std::forward<Tuple>(value));
                return 1;
            }
        }
        template<typename F> int call_function(lua_State *L) {
            using traits = function_traits<F>; using args_type = typename traits::args;
            reject_non_const_refs<traits>();
            auto &func = *static_cast<F *>(lua_touserdata(L, lua_upvalueindex(1)));
            auto args = read_args<args_type>(L, traits::offset, std::make_index_sequence<std::tuple_size_v<args_type>>{});
            auto invoke = [&](auto &...a) -> decltype(auto) {
                if constexpr (traits::is_member) return std::invoke(func, check_t<typename traits::object>(L, 1), a...);
                else return std::invoke(func, a...);
            };
            if constexpr (std::is_void_v<typename traits::result>) { std::apply(invoke, args); return 0; }
            else { return push_result(L, std::apply(invoke, args)); }
        }
        template<typename F> int destroy_function(lua_State *L) {
            static_cast<F *>(lua_touserdata(L, 1))->~F();
            return 0;
        }
        template<typename F> void push_function(lua_State *L, F func) {
            using traits = function_traits<F>;
            reject_non_const_refs<traits>();
            if constexpr (std::is_pointer_v<F>) {
                if (func == nullptr) fail(L, "null native function");
            }
            ensure_stack(L, 3);
            auto mem = static_cast<F *>(lua_newuserdata(L, sizeof(F))); new (mem) F(std::move(func));
            lua_newtable(L);
            lua_pushcfunction(L, destroy_function<F>);
            lua_setfield(L, -2, "__gc");
            lua_setmetatable(L, -2);
            lua_pushcclosure(L, boundary<call_function<F>>, 1);
        }
        template<typename T, typename... A> int construct(lua_State *L) {
            int offset = 1;
            rawgetp(L, LUA_REGISTRYINDEX, &class_table_key<T>);
            if (lua_istable(L, -1) && lua_rawequal(L, 1, -1)) offset = 2;
            lua_pop(L, 1);
            using tuple = std::tuple<std::decay_t<A>...>;
            auto args = read_args<tuple>(L, offset, std::index_sequence_for<A...>{});
            auto obj = std::apply([](auto &...a) { return std::make_unique<T>(a...); }, args);
            push_ptr(L, obj.get(), ownership::owning); obj.release(); return 1;
        }
        // parents table layout: { base_mt, base_getters, base_setters, ... } most-derived first.
        // Lua is built as C, so luaL_error longjmps. Never lua_call from inside a
        // boundary try-block: catch the error with lua_pcall and rethrow as C++ so
        // the boundary can convert it after unwinding (MSVC 0xC0000409 otherwise).
        inline void raise_lua_error(lua_State *L) {
            if (lua_type(L, -1) == LUA_TSTRING) {
                std::string msg = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua error";
                lua_pop(L, 1);
                fail(L, msg);
            }
            lua_pop(L, 1);
            fail(L, "Lua error (non-string error object)");
        }
        inline void pcall_checked(lua_State *L, int nargs, int nresults) {
            // Lua 5.1 has no LUA_OK; success is 0 on every supported version.
            if (lua_pcall(L, nargs, nresults, 0)) raise_lua_error(L);
        }
        // Drop a leading self when a static/free function is invoked with colon syntax.
        template<typename T, typename F> int call_static_on_class(lua_State *L) {
            if (lua_gettop(L) >= 1) {
                if (test_object<T>(L, 1) || try_upcast_ptr<T>(L, 1)) lua_remove(L, 1);
            }
            lua_pushvalue(L, lua_upvalueindex(1));
            lua_insert(L, 1);
            const int nargs = lua_gettop(L) - 1;
            pcall_checked(L, nargs, LUA_MULTRET);
            return lua_gettop(L);
        }
        template<typename T, typename F> void push_static_class_function(lua_State *L, F func) {
            push_function(L, std::move(func));
            lua_pushcclosure(L, boundary<call_static_on_class<T, F>>, 1);
        }
        inline bool index_method(lua_State *L, int table) {
            lua_pushvalue(L, 2);
            lua_rawget(L, table);
            if (!lua_isnil(L, -1)) return true;
            lua_pop(L, 1);
            return false;
        }
        inline bool index_getter(lua_State *L, int table) {
            lua_pushvalue(L, 2);
            lua_rawget(L, table);
            if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
            lua_pushvalue(L, 1);
            pcall_checked(L, 1, 1);
            return true;
        }
        // Walk direct parents only; each parent metatable recursively owns its ancestors.
        // That keeps method lookup independent of reg_base registration order.
        inline bool lookup_parents_index(lua_State *L, int mt_idx) {
            mt_idx = absindex(L, mt_idx);
            const int top0 = lua_gettop(L);
            rawgetp(L, mt_idx, &parents_key);
            if (!lua_istable(L, -1)) { lua_settop(L, top0); return false; }
            const int parents = lua_gettop(L);
            const size_t n = rawlen(L, parents);
            for (size_t i = 1; i + 2 <= n; i += 3) {
                rawgeti_idx(L, parents, static_cast<lua_Integer>(i));
                const int base_mt = lua_gettop(L);
                if (index_method(L, base_mt)) {
                    lua_replace(L, parents);
                    lua_settop(L, parents);
                    return true;
                }
                rawgeti_idx(L, parents, static_cast<lua_Integer>(i + 1));
                if (index_getter(L, lua_gettop(L))) {
                    lua_replace(L, parents);
                    lua_settop(L, parents);
                    return true;
                }
                lua_pop(L, 1);
                if (lookup_parents_index(L, base_mt)) {
                    lua_replace(L, parents);
                    lua_settop(L, parents);
                    return true;
                }
                lua_pop(L, 1);
            }
            lua_settop(L, top0);
            return false;
        }
        inline int class_index(lua_State *L) {
            if (index_method(L, lua_upvalueindex(1))) return 1;
            if (index_getter(L, lua_upvalueindex(2))) return 1;
            if (lookup_parents_index(L, lua_upvalueindex(1))) return 1;
            lua_pushnil(L);
            return 1;
        }
        inline bool newindex_setter(lua_State *L, int table) {
            lua_pushvalue(L, 2);
            lua_rawget(L, table);
            if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
            lua_pushvalue(L, 1);
            lua_pushvalue(L, 3);
            pcall_checked(L, 2, 0);
            return true;
        }
        inline bool lookup_parents_newindex(lua_State *L, int mt_idx) {
            mt_idx = absindex(L, mt_idx);
            rawgetp(L, mt_idx, &parents_key);
            if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
            const int parents = lua_gettop(L);
            const size_t n = rawlen(L, parents);
            for (size_t i = 1; i + 2 <= n; i += 3) {
                rawgeti_idx(L, parents, static_cast<lua_Integer>(i)); // base mt
                const int base_mt = lua_gettop(L);
                rawgeti_idx(L, parents, static_cast<lua_Integer>(i + 2)); // setters
                const bool got = newindex_setter(L, lua_gettop(L));
                lua_pop(L, 1); // setters table or residue
                if (got) { lua_settop(L, parents - 1); return true; }
                if (lookup_parents_newindex(L, base_mt)) { lua_settop(L, parents - 1); return true; }
                lua_pop(L, 1); // base mt
            }
            lua_pop(L, 1);
            return false;
        }
        inline int class_newindex(lua_State *L) {
            if (newindex_setter(L, lua_upvalueindex(1))) return 0;
            if (lookup_parents_newindex(L, lua_upvalueindex(2))) return 0;
            const char *key = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : "?";
            fail(L, std::string("no writable property '") + (key ? key : "?") + "'");
        }
        template<typename T, typename M> int get_property(lua_State *L) {
            auto member = *static_cast<M T::**>(lua_touserdata(L, lua_upvalueindex(1)));
            native_to_lua(L, check_t<T>(L, 1)->*member); return 1;
        }
        template<typename T, typename M> int set_property(lua_State *L) {
            auto member = *static_cast<M T::**>(lua_touserdata(L, lua_upvalueindex(1)));
            auto obj = check_t<T>(L, 1);
            obj->*member = lua_to_native<std::decay_t<M>>(L, 2); return 0;
        }
        inline int dispatch(lua_State *L) {
            const int n = lua_gettop(L);
            lua_rawgeti(L, lua_upvalueindex(1), n);
            if (!lua_isfunction(L, -1)) fail(L, std::string("no overload matches argument count ") + std::to_string(n));
            lua_insert(L, 1); pcall_checked(L, n, LUA_MULTRET); return lua_gettop(L);
        }
        inline void push_traceback(lua_State *L) {
            globals(L); rawfield(L, -1, "debug"); lua_remove(L, -2);
            if (lua_istable(L, -1)) { rawfield(L, -1, "traceback"); lua_remove(L, -2); }
            if (!lua_isfunction(L, -1)) { lua_pop(L, 1); lua_pushnil(L); }
        }
        template<typename Rets, typename Args> struct call_context {
            const std::vector<std::string> *tables;
            const char *name;
            Rets &rets;
            const Args &args;
        };
        template<typename Tuple, size_t... I> auto read_results([[maybe_unused]] lua_State *L, std::index_sequence<I...>) {
            return std::tuple<std::decay_t<std::tuple_element_t<I, Tuple>>...>{
                [&] {
                    conv_scope scope(L, "return", static_cast<int>(I) + 1);
                    return lua_to_native<std::decay_t<std::tuple_element_t<I, Tuple>>>(
                        L, -static_cast<int>(sizeof...(I)) + static_cast<int>(I));
                }()...};
        }
        template<typename Rets, typename Args> int perform_call(lua_State *L) {
            auto &ctx = *static_cast<call_context<Rets, Args> *>(lua_touserdata(L, 1));
            lua_settop(L, 0);
            ensure_stack(L, static_cast<int>(std::tuple_size_v<Args> + std::tuple_size_v<Rets> + 8));
            push_traceback(L); const int handler = lua_isfunction(L, 1) ? 1 : 0;
            globals(L);
            if (ctx.tables) {
                if (ctx.tables->empty()) fail(L, "no tables");
                std::string path;
                for (const auto &name : *ctx.tables) {
                    rawfield(L, -1, name.c_str()); lua_remove(L, -2);
                    if (!path.empty()) path += '.';
                    path += name;
                    if (!lua_istable(L, -1)) fail(L, "no table '" + name + "' in path '" + path + "'");
                }
            }
            rawfield(L, -1, ctx.name); lua_remove(L, -2);
            if (!lua_isfunction(L, -1)) {
                std::string who = ctx.name ? ctx.name : "";
                if (ctx.tables && !ctx.tables->empty()) {
                    std::string path;
                    for (const auto &t : *ctx.tables) {
                        if (!path.empty()) path += '.';
                        path += t;
                    }
                    fail(L, "no function '" + path + "." + who + "'");
                }
                fail(L, "no function '" + who + "'");
            }
            std::apply([&](const auto &...a) { (native_to_lua(L, a), ...); }, ctx.args);
            // Only trivial locals cross Lua's error longjmp. Argument / result validation
            // uses C++ exceptions, not luaL_check*; user function errors stay in lua_pcall.
            if (lua_pcall(L, static_cast<int>(std::tuple_size_v<Args>), static_cast<int>(std::tuple_size_v<Rets>), handler))
                raise_lua_error(L);
            auto values = read_results<Rets>(L, std::make_index_sequence<std::tuple_size_v<Rets>>{});
            ctx.rets = std::move(values);
            return 0;
        }
        template<typename... R, typename... A>
        std::optional<std::string> call(lua_State *L, const std::vector<std::string> *tables, const char *name,
                                        std::tuple<R &...> &rets, const A &...args) {
            stack_guard guard(L);
            auto tuple = std::tie(args...);
            call_context<std::tuple<R &...>, decltype(tuple)> ctx{tables, name, rets, tuple};
            lua_pushcfunction(L, (boundary<perform_call<std::tuple<R &...>, decltype(tuple)>>));
            lua_pushlightuserdata(L, &ctx);
            if (lua_pcall(L, 1, 0, 0)) {
                if (lua_type(L, -1) == LUA_TSTRING) return std::string(lua_tostring(L, -1));
                return std::string("Lua error (non-string error object)");
            }
            return std::nullopt;
        }
    }

    template<typename T> void reg_class(lua_State *L, const char *name = nullptr,
                                        ownership own = ownership::owning, void (*deleter)(T *) = nullptr) {
        internal::stack_guard guard(L);
        auto &meta = internal::state<T>(L);
        std::string wanted = name ? name : meta.name;
        if (wanted.empty()) internal::fail(L, "empty type name");
        auto del = deleter ? deleter : &internal::delete_object<T>;
        if (meta.registered) {
            if (meta.name != wanted || meta.own != own || meta.deleter != del)
                internal::fail(L, "conflicting class registration");
            return;
        }
        lua_pushstring(L, wanted.c_str()); lua_rawget(L, LUA_REGISTRYINDEX);
        if (!lua_isnil(L, -1)) internal::fail(L, "type name already registered");
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushcfunction(L, (internal::boundary<internal::free_class<T>>)); lua_setfield(L, -2, "__gc");
        lua_pushlstring(L, wanted.data(), wanted.size()); lua_setfield(L, -2, "__name");
        lua_newtable(L); internal::rawsetp(L, LUA_REGISTRYINDEX, &internal::getters_key<T>);
        lua_newtable(L); internal::rawsetp(L, LUA_REGISTRYINDEX, &internal::setters_key<T>);
        lua_newtable(L); internal::rawsetp(L, -2, &internal::parents_key);
        lua_pushvalue(L, -1);
        internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::getters_key<T>);
        lua_pushcclosure(L, internal::boundary<internal::class_index>, 2);
        lua_setfield(L, -2, "__index");
        internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::setters_key<T>);
        lua_pushvalue(L, -2);
        lua_pushcclosure(L, internal::boundary<internal::class_newindex>, 2);
        lua_setfield(L, -2, "__newindex");
        internal::install_ops<T>(L);
        lua_pushvalue(L, -1); internal::rawsetp(L, LUA_REGISTRYINDEX, &internal::table_key<T>);
        lua_pushstring(L, wanted.c_str()); lua_pushvalue(L, -2); lua_rawset(L, LUA_REGISTRYINDEX);
        meta.name = std::move(wanted); meta.own = own; meta.deleter = del; meta.registered = true;
    }
    template<typename T> void reg_class_non_owning(lua_State *L, const char *name = nullptr) {
        reg_class<T>(L, name, ownership::non_owning);
    }
    template<typename T> void reg_class_with_deleter(lua_State *L, void (*deleter)(T *), const char *name = nullptr) {
        reg_class<T>(L, name, ownership::owning, deleter);
    }
    // Names are state-local and copied. Changing a live registration is forbidden.
    template<typename T> void set_type_name(lua_State *L, const char *name) {
        if (!name || !*name) internal::fail(L, "empty type name");
        auto &meta = internal::state<T>(L);
        if (meta.registered && meta.name != name) internal::fail(L, "cannot rename registered class");
        meta.name = name;
    }
    template<typename T> const char *get_type_name(lua_State *L) { return internal::state<T>(L).name.c_str(); }
    template<typename Derived, typename Base> void reg_base(lua_State *L) {
        static_assert(std::is_base_of_v<Base, Derived> && !std::is_same_v<Base, Derived>,
                      "reg_base requires a unique public base");
        if (!internal::state<Derived>(L).registered || !internal::state<Base>(L).registered)
            internal::fail(L, "register both classes before reg_base");
        auto to_base = +[](void *p) -> void * {
            return static_cast<Base *>(static_cast<Derived *>(p));
        };
        auto &base = internal::state<Base>(L);
        auto &derived = internal::state<Derived>(L);
        auto already_upcast = [&](const internal::class_state_hdr &hdr, const void *dtype) {
            for (const auto &u : hdr.upcasts) if (u.derived_type == dtype) return true;
            return false;
        };
        auto already_base = [&](const internal::class_state_hdr &hdr, const void *btype) {
            for (const auto &b : hdr.bases) if (b.base_type == btype) return true;
            return false;
        };
        auto add_upcast = [&](internal::class_state_hdr &hdr, const void *dtable, const void *dtype,
                              std::vector<internal::cast_fn> steps) {
            if (already_upcast(hdr, dtype)) return;
            hdr.upcasts.push_back({dtable, dtype, std::move(steps)});
        };
        auto add_base_alias = [&](internal::class_state_hdr &hdr, const void *btype, const void *btable,
                                  std::vector<internal::cast_fn> steps) {
            if (already_base(hdr, btype)) return;
            hdr.bases.push_back({btype, btable, std::move(steps)});
        };

        if (!already_upcast(base, &internal::type_key<Derived>)) {
            add_upcast(base, &internal::table_key<Derived>, &internal::type_key<Derived>, {to_base});
            add_base_alias(derived, &internal::type_key<Base>, &internal::table_key<Base>, {to_base});

            // Derived also reaches every ancestor already known on Base.
            for (const auto &blink : base.bases) {
                std::vector<internal::cast_fn> steps{to_base};
                steps.insert(steps.end(), blink.steps.begin(), blink.steps.end());
                add_base_alias(derived, blink.base_type, blink.base_table, steps);
                if (auto *ancestor = internal::find_type(L, blink.base_type)) {
                    add_upcast(*ancestor, &internal::table_key<Derived>, &internal::type_key<Derived>, steps);
                }
            }

            // Types already registered as deriving from Derived also gain Base (+ Base's ancestors).
            // Copy the child list first: add_upcast may reallocate derived.upcasts.
            auto children = derived.upcasts;
            for (const auto &child : children) {
                std::vector<internal::cast_fn> to_base_steps = child.steps;
                to_base_steps.push_back(to_base);
                add_upcast(base, child.derived_table, child.derived_type, to_base_steps);
                if (auto *child_hdr = internal::find_type(L, child.derived_type)) {
                    add_base_alias(*child_hdr, &internal::type_key<Base>, &internal::table_key<Base>, to_base_steps);
                    for (const auto &blink : base.bases) {
                        std::vector<internal::cast_fn> steps = child.steps;
                        steps.push_back(to_base);
                        steps.insert(steps.end(), blink.steps.begin(), blink.steps.end());
                        add_base_alias(*child_hdr, blink.base_type, blink.base_table, steps);
                        if (auto *ancestor = internal::find_type(L, blink.base_type)) {
                            add_upcast(*ancestor, child.derived_table, child.derived_type, steps);
                        }
                    }
                }
            }
        }

        // Parents table stores direct bases only; class_index walks them recursively.
        internal::stack_guard guard(L);
        internal::push_metatable<Derived>(L);
        internal::rawgetp(L, -1, &internal::parents_key);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            internal::rawsetp(L, -3, &internal::parents_key);
        }
        auto already_parent = [&]() {
            const size_t n = internal::rawlen(L, -1);
            for (size_t i = 1; i <= n; i += 3) {
                internal::rawgeti_idx(L, -1, static_cast<lua_Integer>(i));
                internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::table_key<Base>);
                const bool match = lua_rawequal(L, -1, -2);
                lua_pop(L, 2);
                if (match) return true;
            }
            return false;
        };
        if (!already_parent()) {
            const int parents = lua_gettop(L);
            internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::table_key<Base>);
            lua_rawseti(L, parents, static_cast<int>(internal::rawlen(L, parents) + 1));
            internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::getters_key<Base>);
            lua_rawseti(L, parents, static_cast<int>(internal::rawlen(L, parents) + 1));
            internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::setters_key<Base>);
            lua_rawseti(L, parents, static_cast<int>(internal::rawlen(L, parents) + 1));
        }
    }

    template<typename T> void push(lua_State *L, const T &v) { internal::native_to_lua(L, v); }
    template<typename T> void push(lua_State *L, T *v, ownership own) { internal::push_ptr(L, v, own); }
    template<typename T> void push(lua_State *L, std::unique_ptr<T> v) { internal::push_unique(L, std::move(v)); }
    template<typename T> void push(lua_State *L, const std::shared_ptr<T> &v) { internal::push_shared(L, v); }
    template<typename T> void push_vector(lua_State *L, const std::vector<T> &v) { push(L, v); }
    template<typename T> std::vector<T> to_vector(lua_State *L, int i) { return internal::lua_to_native<std::vector<T>>(L, i); }
    template<typename K, typename V> void push_map(lua_State *L, const std::map<K, V> &m) { push(L, m); }
    template<typename K, typename V> std::map<K, V> to_map(lua_State *L, int i) { return internal::lua_to_native<std::map<K, V>>(L, i); }
    template<typename K, typename V> void push_unordered_map(lua_State *L, const std::unordered_map<K, V> &m) { push(L, m); }
    template<typename K, typename V> std::unordered_map<K, V> to_unordered_map(lua_State *L, int i) {
        return internal::lua_to_native<std::unordered_map<K, V>>(L, i);
    }
    template<typename T, size_t N> void push_array(lua_State *L, const std::array<T, N> &a) { push(L, a); }
    template<typename T, size_t N> std::array<T, N> to_array(lua_State *L, int i) {
        return internal::lua_to_native<std::array<T, N>>(L, i);
    }
    template<typename F> void reg_global_func(lua_State *L, const char *name, F func) {
        internal::push_function(L, func); lua_setglobal(L, name);
    }
    template<typename F, typename... Fs> void reg_global_overload(lua_State *L, const char *name, F f, Fs...fs) {
        internal::stack_guard guard(L);
        lua_newtable(L);
        auto add = [&](auto func) {
            using args = typename internal::function_traits<decltype(func)>::args;
            constexpr int n = static_cast<int>(std::tuple_size_v<args>);
            lua_rawgeti(L, -1, n);
            const bool duplicate = !lua_isnil(L, -1); lua_pop(L, 1);
            if (duplicate) internal::fail(L, "duplicate overload arity");
            internal::push_function(L, func); lua_rawseti(L, -2, n);
        };
        add(f); (add(fs), ...);
        lua_pushcclosure(L, internal::boundary<internal::dispatch>, 1); lua_setglobal(L, name);
    }
    // Member function: class type is deduced from the pointer-to-member.
    template<typename F, std::enable_if_t<std::is_member_function_pointer_v<F>, int> = 0>
    void reg_class_func(lua_State *L, const char *name, F func) {
        using T = typename internal::function_traits<F>::object;
        internal::stack_guard guard(L); internal::push_metatable<T>(L);
        internal::push_function(L, func); lua_setfield(L, -2, name);
    }
    // Static / free function (or lambda / std::function) installed on class T's method table.
    // Colon calls (obj:name(...)) drop the leading self; dot calls pass arguments as-is.
    // If the callable itself wants a T*/T argument, pass it explicitly.
    template<typename T, typename F, std::enable_if_t<!std::is_member_function_pointer_v<F>, int> = 0>
    void reg_class_func(lua_State *L, const char *name, F func) {
        if (!internal::state<T>(L).registered) internal::fail(L, "class is not registered");
        internal::stack_guard guard(L); internal::push_metatable<T>(L);
        internal::push_static_class_function<T>(L, std::move(func)); lua_setfield(L, -2, name);
    }
    template<typename F, typename... Fs> void reg_class_overload(lua_State *L, const char *name, F f, Fs...fs) {
        using T = typename internal::function_traits<F>::object;
        internal::stack_guard guard(L); internal::push_metatable<T>(L);
        lua_newtable(L);
        auto add = [&](auto func) {
            using U = typename internal::function_traits<decltype(func)>::object;
            static_assert(std::is_same_v<U, T>, "overload methods must belong to the same class");
            using args = typename internal::function_traits<decltype(func)>::args;
            constexpr int n = static_cast<int>(std::tuple_size_v<args> + 1);
            lua_rawgeti(L, -1, n);
            const bool duplicate = !lua_isnil(L, -1); lua_pop(L, 1);
            if (duplicate) internal::fail(L, "duplicate overload arity");
            internal::push_function(L, func); lua_rawseti(L, -2, n);
        };
        add(f); (add(fs), ...);
        lua_pushcclosure(L, internal::boundary<internal::dispatch>, 1); lua_setfield(L, -2, name);
    }
    template<typename T> void ensure_class_table(lua_State *L, const char *global_name) {
        internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::class_table_key<T>);
        if (lua_istable(L, -1)) return;
        lua_pop(L, 1);
        lua_newtable(L);
        lua_newtable(L);
        lua_newtable(L);
        lua_pushcclosure(L, internal::boundary<internal::dispatch>, 1);
        lua_setfield(L, -2, "__call");
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        internal::rawsetp(L, LUA_REGISTRYINDEX, &internal::class_table_key<T>);
        if (global_name && *global_name) {
            lua_pushvalue(L, -1);
            lua_setglobal(L, global_name);
        }
    }
    template<typename T, typename... A> void reg_constructor(lua_State *L, const char *name = nullptr) {
        if (!internal::state<T>(L).registered) internal::fail(L, "register class before constructor");
        internal::stack_guard guard(L);
        if (name && *name) {
            lua_pushcfunction(L, (internal::boundary<internal::construct<T, A...>>));
            lua_setglobal(L, name);
        }
        ensure_class_table<T>(L, internal::state<T>(L).name.c_str());
        if (!lua_getmetatable(L, -1)) internal::fail(L, "missing class table metatable");
        lua_getfield(L, -1, "__call");
        if (!lua_isfunction(L, -1)) internal::fail(L, "missing class table __call");
        lua_getupvalue(L, -1, 1);
        constexpr int n = static_cast<int>(sizeof...(A) + 1);
        lua_rawgeti(L, -1, n);
        const bool occupied = lua_isfunction(L, -1); lua_pop(L, 1);
        if (!occupied) {
            lua_pushcfunction(L, (internal::boundary<internal::construct<T, A...>>));
            lua_rawseti(L, -2, n);
        }
    }
    template<typename T, typename M> void reg_property(lua_State *L, const char *name, M T::*member) {
        internal::stack_guard guard(L); internal::push_metatable<T>(L);
        using member_type = M T::*;
        auto make = [&](lua_CFunction fn) {
            auto mem = static_cast<member_type *>(lua_newuserdata(L, sizeof(member_type))); new (mem) member_type(member);
            lua_pushcclosure(L, fn, 1);
        };
        auto add_method = [&](const char *prefix, lua_CFunction fn) {
            std::string method = std::string(prefix) + name;
            make(fn); lua_setfield(L, -2, method.c_str());
        };
        add_method("get_", internal::boundary<internal::get_property<T, M>>);
        make(internal::boundary<internal::get_property<T, M>>);
        internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::getters_key<T>);
        lua_pushvalue(L, -2); lua_setfield(L, -2, name); lua_pop(L, 2);
        if constexpr (!std::is_const_v<M>) {
            add_method("set_", internal::boundary<internal::set_property<T, M>>);
            make(internal::boundary<internal::set_property<T, M>>);
            internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::setters_key<T>);
            lua_pushvalue(L, -2); lua_setfield(L, -2, name); lua_pop(L, 2);
        }
    }
    template<typename T, typename R> void reg_property(lua_State *L, const char *name, R(T::*getter)() const) {
        const std::string method = std::string("get_") + name; reg_class_func(L, method.c_str(), getter);
        internal::stack_guard guard(L);
        internal::push_function(L, getter);
        internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::getters_key<T>);
        if (!lua_istable(L, -1)) internal::fail(L, "class is not registered");
        lua_pushvalue(L, -2); lua_setfield(L, -2, name);
    }
    template<typename T, typename R, typename A> void reg_property(lua_State *L, const char *name,
                                                                   R(T::*getter)() const, void(T::*setter)(A)) {
        reg_property(L, name, getter);
        const std::string method = std::string("set_") + name; reg_class_func(L, method.c_str(), setter);
        internal::stack_guard guard(L);
        internal::push_function(L, setter);
        internal::rawgetp(L, LUA_REGISTRYINDEX, &internal::setters_key<T>);
        if (!lua_istable(L, -1)) internal::fail(L, "class is not registered");
        lua_pushvalue(L, -2); lua_setfield(L, -2, name);
    }
    template<typename E> void reg_enum(lua_State *L, const char *name, std::initializer_list<std::pair<const char *, E>> values) {
        static_assert(std::is_enum_v<E> || std::is_integral_v<E>, "enum or integer required");
        lua_newtable(L);
        for (const auto &kv : values) { lua_pushinteger(L, static_cast<lua_Integer>(kv.second)); lua_setfield(L, -2, kv.first); }
        lua_setglobal(L, name);
    }
    template<typename... R, typename... A> std::optional<std::string> call_lua_global_func(
        lua_State *L, const char *name, std::tuple<R &...> &&rets, const A &...args) {
        return internal::call(L, nullptr, name, rets, args...);
    }
    template<typename... R, typename... A> std::optional<std::string> call_lua_table_func(
        lua_State *L, const std::vector<std::string> &tables, const char *name, std::tuple<R &...> &&rets, const A &...args) {
        return internal::call(L, &tables, name, rets, args...);
    }
}
