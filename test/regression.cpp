#include "bLua.h"
#include "check.h"
#include <cstring>
#include <limits>
#include <ostream>
#include <sstream>
#include <functional>
#include <unordered_map>
#include <array>
#include <optional>

namespace {
struct Lua {
    lua_State *L = luaL_newstate();
    Lua() { CHECK(L); luaL_openlibs(L); }
    ~Lua() { lua_close(L); }
    operator lua_State *() const { return L; }
};
void script(lua_State *L, const char *text) {
    const int top = lua_gettop(L);
    int rc = luaL_dostring(L, text);
    if (rc) {
        std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "Lua error";
        lua_settop(L, top); throw std::runtime_error(error);
    }
    CHECK(lua_gettop(L) == top);
}
template<typename F> void rejected(lua_State *L, F f, const char *message) {
    const int top = lua_gettop(L);
    bool caught = false;
    try { f(); } catch (const std::exception &e) {
        caught = true; CHECK(std::string(e.what()).find(message) != std::string::npos);
    }
    CHECK(caught); CHECK(lua_gettop(L) == top);
}
struct Obj {
    static inline int destroyed = 0;
    int value = 7;
    const int readonly = 11;
    ~Obj() { ++destroyed; }
    int get() const { return value; }
    void set(int v) { value = v; }
    Obj *self() { return this; }
};
struct Other { int value = 1; };
int deletes_a = 0, deletes_b = 0;
void del_a(Obj *p) { ++deletes_a; delete p; }
void del_b(Obj *p) { ++deletes_b; delete p; }
void test_states(bool reverse) {
    auto a = luaL_newstate(); auto b = luaL_newstate(); CHECK(a && b);
    luaL_openlibs(a); luaL_openlibs(b);
    deletes_a = deletes_b = 0;
    {
        std::string transient = "First";
        bLua::set_type_name<Obj>(a, transient.c_str());
        bLua::reg_class_with_deleter<Obj>(a, del_a);
        transient.assign(1000, 'x');
    }
    bLua::reg_class_with_deleter<Obj>(b, del_b, "Second");
    CHECK(std::strcmp(bLua::get_type_name<Obj>(a), "First") == 0);
    CHECK(std::strcmp(bLua::get_type_name<Obj>(b), "Second") == 0);
    for (auto state : {a, b}) {
        bLua::reg_class_func(state, "get", &Obj::get);
        bLua::push(state, new Obj); lua_setglobal(state, "obj");
        script(state, "assert(obj:get() == 7)");
    }
    if (reverse) { lua_close(b); CHECK(deletes_b == 1 && deletes_a == 0); lua_close(a); }
    else { lua_close(a); CHECK(deletes_a == 1 && deletes_b == 0); lua_close(b); }
    CHECK(deletes_a == 1 && deletes_b == 1);
}
void test_ownership() {
    Lua s; auto L = s.L; const int before = Obj::destroyed;
    bLua::reg_class<Obj>(L, "Obj");
    bLua::reg_class<Obj>(L, "Obj"); // identical registrations are idempotent
    rejected(L, [&] { bLua::reg_class_non_owning<Obj>(L, "Obj"); }, "conflicting");
    rejected(L, [&] { bLua::set_type_name<Obj>(L, "Renamed"); }, "rename");
    rejected(L, [&] { bLua::reg_class<Other>(L, "Obj"); }, "name already");
    bLua::reg_class<Other>(L, "Other");
    bLua::reg_class_func(L, "get", &Obj::get);
    bLua::reg_class_func(L, "self", &Obj::self);
    lua_pushcfunction(L, +[](lua_State *s) -> int {
        lua_newuserdata(s, sizeof(bLua::internal::userdata<Obj>));
        return 1;
    });
    lua_setglobal(L, "foreign_userdata");
    bLua::reg_property(L, "value", &Obj::value);
    bLua::reg_property(L, "readonly", &Obj::readonly);
    bLua::reg_property(L, "func", &Obj::get, &Obj::set);
    auto p = new Obj;
    bLua::push(L, p); lua_setglobal(L, "o");
    bLua::push(L, p); lua_getglobal(L, "o"); CHECK(lua_rawequal(L, -1, -2)); lua_pop(L, 2);
    rejected(L, [&] { bLua::push(L, p, bLua::ownership::non_owning); }, "ownership");
    rejected(L, [&] { bLua::push(L, reinterpret_cast<Other *>(p)); }, "different type");
    script(L, R"(
        assert(o:self() == o)
        o:set_func(33); assert(o:get_value() == 33)
        assert(o:get_readonly() == 11 and o.set_readonly == nil)
        local gc = getmetatable(o).__gc
        gc({}); gc(io.stdout); gc(foreign_userdata()) -- foreign userdata, including same-sized, is harmless
        gc(o); gc(o)
        assert(not pcall(function() return o:get() end))
        assert(not pcall(function() return o:get_value() end))
        assert(not pcall(function() o:set_value(2) end))
        o = nil; collectgarbage('collect'); collectgarbage('collect')
    )");
    CHECK(Obj::destroyed == before + 1);
    {
        Obj external;
        bLua::push(L, &external, bLua::ownership::non_owning); lua_setglobal(L, "external");
        script(L, "assert(external:self()==external); external=nil; collectgarbage('collect')");
        CHECK(Obj::destroyed == before + 1);
    }
    CHECK(Obj::destroyed == before + 2);
    // Non-owning class defaults are honored by push(L,p), not just explicit overrides.
    Lua borrowed;
    bLua::reg_class_non_owning<Obj>(borrowed, "Borrowed");
    {
        Obj stack;
        bLua::push(borrowed, &stack); lua_setglobal(borrowed, "stack");
        bLua::reg_class_func(borrowed, "get", &Obj::get);
        script(borrowed, "assert(stack:get()==7); getmetatable(stack).__gc(stack); assert(not pcall(function() stack:get() end)); stack=nil; collectgarbage('collect')");
        CHECK(Obj::destroyed == before + 2);
    }
    CHECK(Obj::destroyed == before + 3);
    bLua::reg_constructor<Obj>(borrowed, "make");
    bLua::reg_class_func(borrowed, "self", &Obj::self);
    script(borrowed, "do local created=make(); assert(created:self()==created) end; collectgarbage('collect')");
    CHECK(Obj::destroyed == before + 4); // constructors always own their new object
    rejected(L, [&] { bLua::push(L, reinterpret_cast<Lua *>(L)); }, "register class");
}
int f1(int x) { return x + 1; }
int f2(int a, int b) { return a + b; }
double same_arity(double x) { return x; }
int throw_nonstd() { throw 42; }
int guards = 0;
struct Guard { Guard() { ++guards; } ~Guard() { --guards; } };
int throwing(std::string) { Guard g; throw std::runtime_error("native boom"); }
struct ThrowCtor { explicit ThrowCtor(int) { throw std::runtime_error("constructor boom"); } };
void test_errors() {
    Lua s; auto L = s.L;
    bLua::reg_global_func(L, "throwing", throwing);
    bLua::reg_global_func(L, "throw_nonstd", throw_nonstd);
    bLua::reg_global_func(L, "f1", f1);
    bLua::reg_class<ThrowCtor>(L, "ThrowCtor");
    bLua::reg_constructor<ThrowCtor, int>(L, "ThrowCtor_new");
    script(L, R"(
        local ok,err=pcall(function() throwing('arg') end)
        assert(not ok and err:find('native boom'))
        ok,err=pcall(throw_nonstd)
        assert(not ok and err:find('unknown C++ exception',1,true))
        ok,err=pcall(function() ThrowCtor_new(1) end)
        assert(not ok and err:find('constructor boom'))
        assert(not pcall(function() f1('not number') end))
        assert(not pcall(function() f1(1.5) end))
        function good() return 12, 'hello' end
        function wrong() return 12, {} end
        function wrong_object() return {} end
        function many(...) return select('#',...) end
        function nil_object() return nil end
        function raises() error({reason='not a string'}) end
        function nothing() end
        function lua_boom() error('lua boom') end
        path={inner={good=good,wrong=wrong}}
    )");
    CHECK(guards == 0);
    int count = 0;
    auto many_error = bLua::call_lua_global_func(L, "many", std::tie(count),
        1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30);
    CHECK(!many_error && count == 30);
    int number = -1; std::string text = "old";
    lua_pushinteger(L, 987); // caller stack sentinel survives all successes and failures
    const int top = lua_gettop(L);
    auto err = bLua::call_lua_global_func(L, "good", std::tie(number, text));
    CHECK(!err && number == 12 && text == "hello"); CHECK(lua_gettop(L) == top);
    number = -1; text = "old";
    err = bLua::call_lua_global_func(L, "wrong", std::tie(number, text));
    CHECK(err && number == -1 && text == "old"); CHECK(lua_gettop(L) == top);
    Obj *obj = nullptr;
    err = bLua::call_lua_global_func(L, "wrong_object", std::tie(obj));
    CHECK(err && obj == nullptr); CHECK(lua_gettop(L) == top);
    err = bLua::call_lua_global_func(L, "nil_object", std::tie(obj)); CHECK(!err && !obj);
    for (const char *name : {"missing", "lua_boom", "raises", "nothing"}) {
        err = bLua::call_lua_global_func(L, name, std::tie(number));
        CHECK(err); CHECK(lua_gettop(L) == top);
    }
    err = bLua::call_lua_table_func(L, {"path", "inner"}, "good", std::tie(number, text)); CHECK(!err);
    err = bLua::call_lua_table_func(L, {"path", "inner"}, "wrong", std::tie(number, text)); CHECK(err);
    err = bLua::call_lua_table_func(L, {}, "good", std::tie()); CHECK(err);
    err = bLua::call_lua_table_func(L, {"missing"}, "good", std::tie()); CHECK(err);
    CHECK(lua_gettop(L) == top);
    for (const char *debug : {"nil", "{}", "{traceback=false}", "{traceback=function() return {} end}"}) {
        const std::string code = std::string("debug=") + debug;
        script(L, code.c_str());
        err = bLua::call_lua_global_func(L, "good", std::tie(number, text)); CHECK(!err);
        err = bLua::call_lua_global_func(L, "lua_boom", std::tie()); CHECK(err);
        CHECK(lua_gettop(L) == top);
    }
    script(L, "debug=nil");
    err = bLua::call_lua_global_func(L, "throwing", std::tie(number), std::string("abc"));
    CHECK(err && err->find("native boom") != std::string::npos); CHECK(guards == 0);
    lua_pop(L, 1);
    // No openlibs/debug at all, still usable for plain scripts.
    auto bare = luaL_newstate(); CHECK(bare);
    CHECK(luaL_dostring(bare, "function f() return 5 end") == 0);
    err = bLua::call_lua_global_func(bare, "f", std::tie(number)); CHECK(!err && number == 5);
    lua_close(bare);
}
void test_containers_overloads() {
    Lua s; auto L = s.L;
    bLua::reg_global_overload(L, "over", f1, f2);
    rejected(L, [&] { bLua::reg_global_overload(L, "over", f1, same_arity); }, "duplicate overload");
    script(L, "assert(over(1)==2 and over(2,3)==5); assert(not pcall(function() over() end))");
    script(L, "mixed={ [1]=10, ['1']=11, word=20 }; numeric={ [1]=10, [2]=20 }; strings={a=1,b=2}");
    lua_getglobal(L, "mixed");
    rejected(L, [&] { (void)bLua::to_map<std::string,int>(L,-1); }, "string expected");
    // Validation failed without mutating the source key or leaking stack entries.
    int count=0; lua_pushnil(L);
    while (lua_next(L,-2)) { ++count; lua_pop(L,1); }
    CHECK(count == 3); lua_pop(L,1);
    lua_getglobal(L, "numeric");
    auto map = bLua::to_map<int,int>(L,-1); CHECK(map.size()==2 && map.at(1)==10 && map.at(2)==20);
    auto vec = bLua::to_vector<int>(L,-1); CHECK(vec == std::vector<int>({10,20})); lua_pop(L,1);
    lua_getglobal(L, "strings");
    auto smap=bLua::to_map<std::string,int>(L,-1); CHECK(smap.at("a")==1); lua_pop(L,1);
    bLua::push(L,std::vector<std::vector<int>>{{1,2},{3}});
    auto nested=bLua::to_vector<std::vector<int>>(L,-1); CHECK(nested[1][0]==3); lua_pop(L,1);
    bLua::push(L,std::map<int,std::vector<int>>{{2,{3,4}}});
    auto nestedmap=bLua::to_map<int,std::vector<int>>(L,-1); CHECK(nestedmap.at(2)[1]==4); lua_pop(L,1);
    bLua::push(L,std::vector<bool>{true,false});
    auto booleans=bLua::to_vector<bool>(L,-1); CHECK(booleans[0] && !booleans[1]); lua_pop(L,1);
    lua_pushboolean(L,1); rejected(L,[&]{(void)bLua::to_vector<int>(L,-1);},"table expected"); lua_pop(L,1);
    script(L,"function echo(x) return x end");
    std::vector<std::vector<int>> result;
    auto err=bLua::call_lua_global_func(L,"echo",std::tie(result),nested); CHECK(!err && result==nested);
#if LUA_VERSION_NUM >= 503
    std::int64_t large=0;
    err=bLua::call_lua_global_func(L,"echo",std::tie(large),std::int64_t(9007199254740993LL));
    CHECK(!err && large==9007199254740993LL);
#endif
    CHECK(lua_gettop(L)==0);
}
}

struct Base {
    int b = 1;
    virtual ~Base() = default;
    int get_b() const { return b; }
};
struct Derived : Base {
    int d = 2;
    int get_d() const { return d; }
};
struct ValueObj {
    int x = 0;
    int get() const { return x; }
};
int take_derived(Derived *d) { return d->d; }
struct Methods {
    int v = 0;
    Methods() = default;
    explicit Methods(int x) : v(x) {}
    int add() const { return v; }
    int add(int x) const { return v + x; }
    std::tuple<int, std::string> pair() const { return {v, "ok"}; }
};
int need_int(int x) { return x + 1; }
int read_const(const Obj *p) { return p ? p->value : -1; }
const Obj *as_const(Obj *p) { return p; }
int use_shared(std::shared_ptr<Obj> p) { return p ? p->value : -1; }
std::shared_ptr<Obj> ident_shared(std::shared_ptr<Obj> p) { return p; }
int takes_obj(Obj *p) { return p->value; }
std::tuple<int, std::string> make_pair() { return {4, "hi"}; }
void test_dx() {
    Lua s; auto L = s.L;
    const int before = Obj::destroyed;
    bLua::reg_class<Obj>(L, "Obj");
    bLua::reg_class<Other>(L, "Other");
    bLua::reg_class_func(L, "get", &Obj::get);
    bLua::reg_class_func(L, "set", &Obj::set);
    bLua::reg_property(L, "value", &Obj::value);
    bLua::reg_global_func(L, "need_int", need_int);
    bLua::reg_global_func(L, "read_const", read_const);
    bLua::reg_global_func(L, "as_const", as_const);
    bLua::reg_global_func(L, "use_shared", use_shared);
    bLua::reg_global_func(L, "ident_shared", ident_shared);
    bLua::reg_global_func(L, "takes_obj", takes_obj);
    bLua::reg_global_func(L, "make_pair", make_pair);

    script(L, R"(
        function good() return 12, 'hello' end
        function wrong() return 12, {} end
        path={inner={good=good}}
    )");
    int number = 0; std::string text;
    auto err = bLua::call_lua_global_func(L, "missing_fn", std::tie(number));
    CHECK(err && err->find("no function 'missing_fn'") != std::string::npos);
    err = bLua::call_lua_table_func(L, {"missing_tbl"}, "good", std::tie(number));
    CHECK(err && err->find("no table 'missing_tbl'") != std::string::npos);
    err = bLua::call_lua_table_func(L, {"path", "inner"}, "nope", std::tie(number));
    CHECK(err && err->find("no function 'path.inner.nope'") != std::string::npos);
    number = -1; text = "old";
    err = bLua::call_lua_global_func(L, "wrong", std::tie(number, text));
    CHECK(err && err->find("return 2") != std::string::npos);
    CHECK(number == -1 && text == "old");
    script(L, R"(
        local ok, err = pcall(function() need_int('x') end)
        assert(not ok and err:find('argument 1') and err:find('number expected'))
    )");
    auto p = new Obj;
    p->value = 8;
    bLua::push(L, p);
    lua_setglobal(L, "o");
    script(L, R"(
        local ok, err = pcall(function() o:set('x') end)
        assert(not ok and err:find('argument 2') and err:find('number expected'))
        assert(read_const(o) == 8)
        assert(as_const(o) == o)
        assert(o.value == 8)
        o.value = 9
        assert(o:get() == 9 and o:get_value() == 9)
    )");

    {
        auto unique = std::make_unique<Obj>();
        unique->value = 21;
        bLua::push(L, std::move(unique));
        CHECK(!unique);
        lua_setglobal(L, "owned");
        script(L, "assert(takes_obj(owned)==21); owned=nil; collectgarbage('collect'); collectgarbage('collect')");
        CHECK(Obj::destroyed == before + 1);
    }
    {
        auto shared = std::make_shared<Obj>();
        shared->value = 22;
        std::weak_ptr<Obj> weak = shared;
        bLua::push(L, shared);
        shared.reset();
        CHECK(!weak.expired());
        lua_setglobal(L, "shared");
        script(L, "assert(use_shared(shared)==22); shared=ident_shared(shared); shared=nil; collectgarbage('collect'); collectgarbage('collect')");
        CHECK(weak.expired());
        CHECK(Obj::destroyed == before + 2);
    }
    {
        ValueObj src{15};
        bLua::reg_class<ValueObj>(L, "ValueObj");
        bLua::reg_class_func(L, "get", &ValueObj::get);
        bLua::push(L, src); // copy, Lua-owned
        lua_setglobal(L, "vo");
        src.x = 99;
        script(L, "assert(vo:get()==15); vo=nil; collectgarbage('collect'); collectgarbage('collect')");
    }

    bLua::reg_class<Base>(L, "Base");
    bLua::reg_class<Derived>(L, "Derived");
    bLua::reg_base<Derived, Base>(L);
    bLua::reg_base<Derived, Base>(L); // idempotent
    bLua::reg_class_func(L, "get_b", &Base::get_b);
    bLua::reg_class_func(L, "get_d", &Derived::get_d);
    auto *derived = new Derived;
    derived->b = 10; derived->d = 20;
    bLua::push(L, derived);
    lua_setglobal(L, "derived");
    script(L, "assert(derived:get_d()==20 and derived:get_b()==10)");
    bLua::push(L, static_cast<Base *>(derived));
    lua_getglobal(L, "derived");
    CHECK(lua_rawequal(L, -1, -2));
    lua_pop(L, 2);
    rejected(L, [&] { bLua::push(L, reinterpret_cast<Other *>(derived)); }, "different type");
    auto *base_only = new Base;
    bLua::push(L, base_only);
    lua_setglobal(L, "base");
    bLua::reg_global_func(L, "take_derived", take_derived);
    script(L, "assert(base:get_b()==1); assert(not pcall(function() return base:get_d() end))");
    script(L, "assert(take_derived(derived)==20)");
    script(L, "assert(not pcall(function() return take_derived(base) end))");

    bLua::reg_class<Methods>(L, "Methods");
    bLua::reg_constructor<Methods>(L);
    bLua::reg_constructor<Methods, int>(L);
    bLua::reg_class_overload(L, "add",
        static_cast<int (Methods::*)() const>(&Methods::add),
        static_cast<int (Methods::*)(int) const>(&Methods::add));
    bLua::reg_class_func(L, "pair", &Methods::pair);
    bLua::reg_property(L, "v", &Methods::v);
    script(L, R"(
        local c = Methods()
        assert(c.v == 0)
        c.v = 4
        assert(c.v == 4 and c:get_v() == 4)
        local c2 = Methods(3)
        assert(c2:add() == 3 and c2:add(5) == 8)
        local x, y = c2:pair()
        assert(x == 3 and y == 'ok')
        local a, b = make_pair()
        assert(a == 4 and b == 'hi')
        local ok, err = pcall(function() c2.missing = 1 end)
        assert(not ok and err:find('no writable property'))
        ok, err = pcall(function() c2:add(1,2) end)
        assert(not ok and err:find('no overload matches argument count'))
    )");

    if (sizeof(lua_Integer) > sizeof(int)) {
        lua_newtable(L);
        const lua_Integer big = static_cast<lua_Integer>(std::numeric_limits<int>::max()) + 1;
        lua_pushinteger(L, 99);
        bLua::internal::rawseti_idx(L, -2, big);
        bLua::internal::rawgeti_idx(L, -1, big);
        CHECK(lua_tointeger(L, -1) == 99);
        lua_pop(L, 2);
        std::map<lua_Integer, int> wide{{big, 42}, {1, 7}};
        bLua::push_map(L, wide);
        auto back = bLua::to_map<lua_Integer, int>(L, -1);
        CHECK(back.at(big) == 42 && back.at(1) == 7);
        lua_pop(L, 1);
    }
    script(L, "derived=nil; base=nil; o=nil; collectgarbage('collect'); collectgarbage('collect')");
}


struct Grand {
    int g = 1;
    int get_g() const { return g; }
    virtual ~Grand() = default;
};
struct Mid : Grand {
    int m = 2;
    int get_m() const { return m; }
};
struct Leaf : Mid {
    int l = 3;
    int get_l() const { return l; }
};
int take_grand(Grand *p) { return p ? p->get_g() : -1; }
int take_mid(Mid *p) { return p ? p->get_m() : -1; }

struct EqObj {
    int x = 0;
    bool operator==(const EqObj &o) const { return x == o.x; }
    bool operator<(const EqObj &o) const { return x < o.x; }
};
std::ostream &operator<<(std::ostream &os, const EqObj &o) { return os << "EqObj(" << o.x << ")"; }

struct Statics {
    static int twice(int x) { return x * 2; }
    int value = 0;
};

std::optional<int> opt_id(std::optional<int> v) { return v; }
std::optional<std::string> opt_str(std::optional<std::string> v) { return v; }

void test_iteration_followups() {
    // 1) Multi-level inheritance, both reg_base orders.
    {
        Lua s; auto L = s.L;
        bLua::reg_class<Grand>(L, "Grand");
        bLua::reg_class<Mid>(L, "Mid");
        bLua::reg_class<Leaf>(L, "Leaf");
        bLua::reg_base<Mid, Grand>(L);
        bLua::reg_base<Leaf, Mid>(L);
        bLua::reg_class_func(L, "get_g", &Grand::get_g);
        bLua::reg_class_func(L, "get_m", &Mid::get_m);
        bLua::reg_class_func(L, "get_l", &Leaf::get_l);
        bLua::reg_global_func(L, "take_grand", take_grand);
        bLua::reg_global_func(L, "take_mid", take_mid);
        auto *leaf = new Leaf;
        leaf->g = 11; leaf->m = 22; leaf->l = 33;
        bLua::push(L, leaf);
        lua_setglobal(L, "leaf");
        script(L, R"(
            assert(leaf:get_l()==33)
            assert(leaf:get_m()==22)
            assert(leaf:get_g()==11)
            assert(take_mid(leaf)==22)
            assert(take_grand(leaf)==11)
        )");
        bLua::push(L, static_cast<Grand *>(leaf));
        lua_getglobal(L, "leaf");
        CHECK(lua_rawequal(L, -1, -2));
        lua_pop(L, 2);
        script(L, "leaf=nil; collectgarbage('collect'); collectgarbage('collect')");
    }
    {
        Lua s; auto L = s.L;
        bLua::reg_class<Grand>(L, "Grand");
        bLua::reg_class<Mid>(L, "Mid");
        bLua::reg_class<Leaf>(L, "Leaf");
        // Reverse order: derived link before ancestor link.
        bLua::reg_base<Leaf, Mid>(L);
        bLua::reg_base<Mid, Grand>(L);
        bLua::reg_class_func(L, "get_g", &Grand::get_g);
        bLua::reg_class_func(L, "get_m", &Mid::get_m);
        bLua::reg_class_func(L, "get_l", &Leaf::get_l);
        bLua::reg_global_func(L, "take_grand", take_grand);
        auto *leaf = new Leaf;
        leaf->g = 7; leaf->m = 8; leaf->l = 9;
        bLua::push(L, leaf);
        lua_setglobal(L, "leaf");
        script(L, R"(
            assert(type(leaf.get_g)=='function')
            assert(leaf:get_g()==7)
            assert(leaf:get_m()==8)
            assert(take_grand(leaf)==7)
        )");
        // Methods registered on an ancestor after reg_base remain visible.
        bLua::reg_property(L, "g", &Grand::g);
        script(L, "assert(leaf.g==7); leaf.g=70; assert(leaf:get_g()==70)");
        script(L, "leaf=nil; collectgarbage('collect'); collectgarbage('collect')");
    }

    // 2) Non-const reference parameters are rejected at compile time.
    // (Runtime stand-in: const reference still works.)
    {
        Lua s; auto L = s.L;
        bLua::reg_global_func(L, "len", +[](const std::string &s) { return static_cast<int>(s.size()); });
        script(L, "assert(len('abcd')==4)");
    }

    // 3) Lambdas and std::function
    {
        Lua s; auto L = s.L;
        int capture = 5;
        bLua::reg_global_func(L, "add_cap", [capture](int x) { return x + capture; });
        std::function<int(int,int)> sum = [](int a, int b) { return a + b; };
        bLua::reg_global_func(L, "sum", sum);
        script(L, "assert(add_cap(3)==8 and sum(2,9)==11)");
    }

    // 4) optional
    {
        Lua s; auto L = s.L;
        bLua::reg_global_func(L, "opt_id", opt_id);
        bLua::reg_global_func(L, "opt_str", opt_str);
        script(L, R"(
            assert(opt_id(nil)==nil)
            assert(opt_id(4)==4)
            assert(opt_str(nil)==nil)
            assert(opt_str('z')=='z')
        )");
        std::optional<int> out;
        auto err = bLua::call_lua_global_func(L, "opt_id", std::tie(out), std::optional<int>{});
        CHECK(!err && !out);
        err = bLua::call_lua_global_func(L, "opt_id", std::tie(out), std::optional<int>{42});
        CHECK(!err && out && *out == 42);
    }

    // 5) unordered_map + array
    {
        Lua s; auto L = s.L;
        std::unordered_map<std::string, int> um{{"a", 1}, {"b", 2}};
        bLua::push(L, um);
        auto back = bLua::to_unordered_map<std::string, int>(L, -1);
        CHECK(back.at("a") == 1 && back.at("b") == 2);
        lua_pop(L, 1);
        std::array<int, 3> arr{4, 5, 6};
        bLua::push(L, arr);
        auto arr_back = bLua::to_array<int, 3>(L, -1);
        CHECK(arr_back[0] == 4 && arr_back[2] == 6);
        lua_pop(L, 1);
        script(L, "function echo(x) return x end");
        std::array<int, 2> round{};
        auto err = bLua::call_lua_global_func(L, "echo", std::tie(round), std::array<int, 2>{9, 8});
        CHECK(!err && round[0] == 9 && round[1] == 8);
        lua_newtable(L);
        lua_pushinteger(L, 1); lua_rawseti(L, -2, 1);
        rejected(L, [&] { (void)bLua::to_array<int, 2>(L, -1); }, "array size mismatch");
        lua_pop(L, 1);
    }

    // 6) Static member registration + __eq / __tostring / __lt
    {
        Lua s; auto L = s.L;
        bLua::reg_class<Statics>(L, "Statics");
        bLua::reg_class_func<Statics>(L, "twice", &Statics::twice);
        bLua::reg_property(L, "value", &Statics::value);
        bLua::reg_constructor<Statics>(L);
        script(L, "local s=Statics(); assert(s:twice(21)==42)");

        bLua::reg_class<EqObj>(L, "EqObj");
        bLua::reg_property(L, "x", &EqObj::x);
        auto *a = new EqObj{3};
        auto *b = new EqObj{3};
        auto *c = new EqObj{4};
        bLua::push(L, a); lua_setglobal(L, "a");
        bLua::push(L, b); lua_setglobal(L, "b");
        bLua::push(L, c); lua_setglobal(L, "c");
        script(L, R"(
            assert(a == b)
            assert(a ~= c)
            assert(a < c)
            assert(tostring(a) == 'EqObj(3)')
        )");
        script(L, "a=nil; b=nil; c=nil; collectgarbage('collect'); collectgarbage('collect')");
    }
}

void step(const char *name) {
    std::fprintf(stderr, "[regression] %s\n", name);
    std::fflush(stderr);
}
int main() {
    try {
        step("states"); test_states(false); test_states(true);
        step("ownership"); test_ownership();
        step("errors"); test_errors();
        step("containers"); test_containers_overloads();
        step("dx"); test_dx();
        step("followups"); test_iteration_followups();
        step("done");
        std::puts("All lifetime/error/container regressions passed");
        std::fflush(stdout); std::fflush(stderr);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr,"%s\n",e.what()); std::fflush(stderr); return 1;
    } catch (...) {
        std::fprintf(stderr,"unknown exception in regressions\n"); std::fflush(stderr); return 1;
    }
}

