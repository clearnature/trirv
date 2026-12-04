# C++ 前端架构（Route B：cfront 式 C++→C 转译器）

> 版本管理：0.0.1 → 0.0.2 → ... → 0.0.100 → 0.1.0 → ...
> 每个增量版本 = 一个可编译可验证的功能点。
> 语言：前端用 **C** 写（cfront-3 同构）。**0.1.13 勘察**：trirv_cc 当前
> 缺宏/文件级 static/unsigned long/__attribute__/setjmp/stdio——这是
> 自举能力清单（0.1.15–0.1.18 逐项补齐），**自举主路线仍是 trirv_cc**；
> tri-tcc 仅作第二编译器差分对照（不替代）。
> 现状：v0.0.8 起 Python 原型按五层模块落地（cpp/src/），**C 移植=逐层直译**
> ——本文件的层/类型模型即 Python 原型的验收规格。

## 一、总体分层

```
.cpp 源文件
    │
    ▼
┌──────────────┐
│  cpp_lexer.c │  词法：C 超集 token（+ ::, class, template, new, delete, try…）
└──────┬───────┘
       ▼ Token 流
┌──────────────┐
│ cpp_parser.c │  语法：C++ 声明/表达式 → AST（类/模板/重载/命名空间）
└──────┬───────┘
       ▼ AST
┌──────────────┐
│ cpp_sema.c   │  语义：符号表（作用域链）/ 重载决议 / 类型检查 / 模板实例化
└──────┬───────┘
       ▼ 标注 AST
┌──────────────┐
│ cpp_lower.c  │  降级：C++ 构造 → C 构造（类→struct/方法→fn/虚→vtbl/new→malloc）
└──────┬───────┘
       ▼ C 源码（trirv_cc 可编译）
┌──────────────┐
│ cpp_emit.c   │  发射：带 Itanium 修饰名的 C 源码 + vtable 常量数组
└──────┬───────┘
       ▼
trirv_cc → .trv → TriRV 双 VM
```

## 二、目录结构（每文件 ≤ 300 行）

> 行数规则约束 **C 移植产物**（本节文件名即 .c/.h 布局）。Python 原型
> （cpp/src/*.py）同层同序但粒度更粗（parser≈470/sema≈400 行）——
> C 移植时按层重切达标；AST 定义届时独立成 ast.h 共享头。

```
cpp/src/
├── cpp_lexer.c        # 词法（Token/关键字/操作符/字符串/数字）
├── cpp_lexer.h
├── cpp_parser.c       # 语法（递归下降；class/namespace/template 声明）
├── cpp_parser.h
├── cpp_sema.c         # 语义（作用域/重载决议/类型推导/模板实例化）
├── cpp_sema.h
├── cpp_lower.c        # 降级（class→struct / 方法→fn / 虚→vtbl / new→malloc）
├── cpp_lower.h
├── cpp_mangle.c       # Itanium 名字修饰（_Z 前缀系）
├── cpp_mangle.h
├── cpp_emit.c         # C 源码发射（struct + fn + vtable 初始化）
└── cpp_emit.h
```

## 三、类型系统（cpp_types + cpp_sema.c）

**ADT 纪律（v0.0.9，参照 sov-math 强类型化）**：类型=构造子集合，非法组合
在构造层不可表达（`data Trit = T0|T1|T2` 精神；`toTritIndex` 投影跨边界
→ `.kind` 投影仅供 lower/mangle 边界，库内一律保持 CType 类型）：

```
TInt(is_const) / TChar / TBool          基本型（const 可）
TVoid()                                 const void 不可表达（无 is_const 形参）
TClass(name, is_const)                  匿名类不可表达（newtype 隔离）
TRef(pointee)                           ref-of-ref 不可表达（C++ 禁）；
                                        is_const = pointee 派生 property，
                                        顶层 const 不可赋值（setter 拒绝）
```

C 移植=tagged union + 构造函数强制不变式（ctype_ref() 拒绝 ref pointee、
ctype_void() 无 const 形参——Python TypeError_ 对应 C 侧 assert+abort）：

```c
typedef enum { TY_VOID, TY_INT, TY_CHAR, TY_CLASS, TY_REF } TypeKind;
typedef struct CType {
    TypeKind kind;
    char *name;             /* TY_CLASS 专用（匿名不可表达） */
    struct CType *pointee;  /* TY_REF 专用（非 CType 即 abort） */
    int is_const;           /* TY_REF 无此槽位——读 = pointee.is_const */
} CType;
/* 构造器即不变式守卫：ctype_ref(pointee) 断言 pointee->kind != TY_REF */
```

Python 原型（cpp_types.py）中对应实现：

typedef struct ClassInfo {
    char *name;
    char *base;             /* 基类名（单继承，NULL=无） */
    int size;               /* sizeof（tryte） */
    Member *members;        /* 数据成员 */
    Method *methods;        /* 成员函数（含隐式 this） */
    int has_vtable;         /* 有虚函数 → 需 vtable */
} ClassInfo;
```

## 四、降级规则（cpp_lower.c）

| C++ 构造 | 降级 C | 备注 |
|---|---|---|
| `class X { int a; }` | `struct X { int a; };` | |
| `X::X() : a(0) {}` | `void X_ctor(struct X *this_) { this_->a = 0; }` | |
| `void X::f() {}` | `void _ZN1X1fEv(struct X *this_) {}` | 全 Itanium（零参也修饰） |
| `int X::get() const {}` | `int _ZNK1X3getEv(const struct X *this_)` | **K 位 + const this 原样传递** |
| `int X::g(int x)` | `int _ZN1X1gEi(struct X *this_, int x)` | 基本类型形参原样 |
| `int X::d(Y o)` | `int _ZN1X1dE1Y(struct X *this_, struct Y *o_)` | 对象形参→指针（sema 记 ref 形态） |
| `int& X::r()` | `int* _ZN1X1rEv(struct X *this_)`（`return &(this_->m)`） | 引用返回→指针 |
| `void X::b(int& r)` | `void _ZN1X1bERi(struct X *this_, int *r)`（body `(*r)`） | R/RK 由 Type 驱动 |
| `void X::c(const int& r)` | `void _ZN1X1cERKi(struct X *this_, const int *r)` | RK = const T& |
| `obj.f()` | `_ZN1X1fEv(&obj)` | |
| `a.d(b)` | `_ZN1X1dE1Y(&a, &b)` | 对象实参 &（bind 注记：sema 决策） |
| `a.b(v)` | `_ZN1X1bERi(&a, &v)` | 引用实参 &（bind=addr） |
| `a.b2(a.r())` | `_ZN1X2b2ERi(&a, _ZN1X1rEv(&a))` | **REF→REF 指针转发（无 &）** |
| `x.r() = 99` | `*(_ZN1X1rEv(&x)) = 99` | VALUE 语境写穿解引用 |
| `f()`（方法内裸调） | `_ZN1X1fEv(this_)` | 隐式 this（sema AST 预改写） |
| const 方法内 `((B*)this_)` | **`((const struct B *)this_)`** | cast 带同款 const——唯一自证点 |
| `class D : public B` | `struct D { struct B __base; ... };` | 首成员=upcast |
| `B::B()` 调用 | `B_ctor((struct B *)this_)` | 基类构造转发 |
| `g(42)`（**非 const** REF 绑临时量） | **编译期拒绝 N8** | C++ 法：非常量左值引用不延寿，永久拒绝 |
| `g(42)`（**const T&** 绑临时量） | `const int __tmp0 = 42; g(&__tmp0);` | 0.0.10 物化延寿（调用者作用域具名临时量） |
| `const int& r = 42;` | `const int __tmp6 = 5; const int *r = &(__tmp6);` | 引用局部延寿：临时量生命周期=作用域 |
| `int x = f();`（调用初始化） | `int x; x = f(...);` | 两步发射（trirv_cc INITLIST 限制的化解，I1 撤销） |
| `int f(int a, int b = 10)` | 调用点补全：`f(&m, 1, 10)`（默认表达式在调用者语境求值） | mangling 不含默认值；默认限常量表达式 |
| `Math m;`（全默认 ctor） | `struct Math m; Math_ctor(&m, 7);` | 全默认构造兼任无参构造 |
| `virtual void f()` | vtable 槽位 + `(*this_->__vtbl->f)(this_)` | v2 |
| `Box* p = new Box(5);` | `struct Box *p = malloc(sizeof(struct Box)); Box_ctor(p, 5);` | 0.0.15：§四 规划行落地；指针穿透 `p->get()` 直传 |
| `delete p;`（有 ~X） | `X_dtor(p); free(p);` | 0.0.19：dtor 对接（X_dtor 约定名，C1/D1 之分=虚基进场再切） |
| `int g = 5;`（全局） | `int g = 5;` 直发 | 0.0.19：全局变量=dtor 可观测通道（跨函数可见） |
| `delete p` | `X_dtor(p); free(p);` | |
| `namespace geo { … }` | 结构体扁平 `struct geo_Box`；函数全 Itanium 嵌套 `_ZN3geo4areaEii` | 0.0.13：ns 内裸名解析（sema 注册期规范化），外部必须限定；嵌套 ns/using=拒绝 |
| `extern "C" { int f(int); }` | 裸名 `int f(int a);`（不 mangle） | 0.0.14：原型直出对接 C 符号；形参限基本型 |
| `int add(int,int)` 自由函数 | `int _Z3addii(int a, int b)` | 0.0.12 透传：引用/物化/默认全通道同享 |
| `int f(Box& b)` 自由函数对象引用 | `int _Z1fR3Box(struct Box *b)` | 接收者指针形态（sema 引用穿透） |
| `int operator+(const T& r)` | `_ZN3TplERK T…`（成员）/ `_ZplRK…RK…`（自由） | 0.0.16：算子表编码 pl/eq 无长度前缀；成员优先自由兜底；限数值结果 |
| `return Vec(x + r.x, …)` | `struct Vec __tmp0; Vec_ctor(&__tmp0, …); return __tmp0;` | 0.0.17：显式构造表达式→栈物化+按值返回（无结构体赋值依赖） |
| `f(Vec(6, 7))` | `struct Vec __tmp1; Vec_ctor(&__tmp1, 6, 7); f(&(__tmp1));` | 0.0.17：对象临时量物化（0.0.16 E0 解除） |
| `int add(int,int)` 重载 | `_Z3addii`（Itanium mangling） | |

## 五、Itanium 名字修饰（cpp_mangle）

```
_ZN[K]<len(Class)><Class><len(meth)><meth>E<params>
_Z3addii        → add(int, int)（自由函数重载=后续版本）
_ZN1X3fooEv     → X::foo()（零参 → v）
_ZNK1X3getEv    → X::get() const（K=this 限定进签名）
_ZN1X1bERi      → X::b(int&)（R=T&）
_ZN1X1cERKi     → X::c(const int&)（RK=const T&）
_ZN1X1dE1Y      → X::d(Y)（类→<len>Name）
_ZN1XC1Ev       → X::X() complete ctor（现约定 X_ctor，虚基/dtor 进场切 ABI）
_ZN1XC2Ev       → X::X() base ctor
```

## 六、版本路线（0.0.x 增量）

| 版本 | 特性 | 状态 |
|---|---|---|
| 0.0.1 | class + 成员变量 + 方法（this→指针）+ 构造 | PoC 已验证 |
| 0.0.2 | + 单继承 + 基类构造/方法 upcast | PoC 已验证 |
| 0.0.3 | + enum 支持（trirv_cc 编译器层） | ✓ 已验证 |
| 0.0.4 | + 引用返回（int&→int*，test04）+ 方法参数（值/对象形参，test02 dot=11） | ✓ 已验证（transpiler v0.0.3） |
| 0.0.5 | + 引用形参（int& n → int* n，body 自动 *n，实参自动 &，test05=25） | ✓ 已验证（transpiler v0.0.5） |
| 0.0.6 | + const 方法 `f() const` + const 形参（限定符剥离，test06=19） | ✓ 已验证（transpiler v0.0.6） |
| 0.0.7 | + 方法重载（Itanium mangling 前身——零参不修饰，K 位缺失） | ✓ 已验证（transpiler v0.0.7，被 0.0.8 取代） |
| 0.0.8 | **sema 重构（正则三遍退役）**：五层模块 cpp/src/ + `Type{kind: VALUE\|REF, is_const}` + N8（引用绑临时量拒绝）+ const 原样传递（cast 带同款 const：`(const struct B *)this_`）+ 全 Itanium（零参 `_ZN…Ev`、const 方法 `_ZNK…`、`T&`→R / `const T&`→RK）+ 隐式 this 调用 + K1/K2 const 规则 | ✓ 已验证（e2e 20 项：8 行为 + 2 N8 拒绝，双 VM） |
| 0.0.9 | **类型层 ADT 化（参照 sov-math）**：cpp_types 构造子集合——ref-of-ref / const void / ref 顶层 const / 匿名类 构造层不可表达；.kind 投影仅供 lower/mangle 边界；SemaError 证据携带（GADT MathError 精神）；e2e +7 ADT 不变式机检（27 项） | ✓ 已验证（transpiler v0.0.9） |
| 0.0.10 | **生命周期扩展**：const T& 绑临时量→调用者作用域具名物化（sema bind='mat' 通道 + 后序改写器逐语句 hoists，声明序=依赖序）；引用局部声明 `const int& r = 42` 延寿；VALUE 返回值/嵌套物化；调用初始化两步发射（I1 撤销）。已知偏差：循环条件物化=单次求值（子集文档化）。非 const T& 绑临时量保持 N8 永久拒绝 | ✓ 已验证（e2e 29 项：9 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.11 | **默认参数**：调用点文本补全（默认表达式=调用者语境求值）+ 全默认 ctor 兼任无参构造 + 后缀规则/常量表达式限制/非 const REF 与对象形参默认拒绝 + 同 mangling 重定义守卫 + 重载歧义检测。mangling 不含默认值（Itanium 口径） | ✓ 已验证（e2e 31 项：10 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.12 | **自由函数透传**：`_Z<len>name<params>` mangling + FreeCall 解析（默认/物化/引用转发全通道同享）+ 对象引用形参 + 方法内裸调自由函数（隐式 this 判定集=本类链方法名，不误绑）+ 引用穿透接收者（ref→pointee 查类）+ 自由函数重载/歧义/重定义守卫 | ✓ 已验证（e2e 33 项：12 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.13 | **命名空间**：`::` 限定名 parser 拼接（复用全通道）+ sema 注册期短名→限定键规范化（ns 内裸名解析/外部必须限定=C++ 作用域法则）+ mangle 逐组件编码（_ZN3geo3Box3getEv）+ C 结构体扁平名（geo_Box）+ 同名类异 ns 共存 + ns 内裸调自由函数 | ✓ 已验证（e2e 35 项：13 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.14 | **extern "C"**：块/单声明两形态；mangle=裸名直出（C 链接面）；形参/返回限基本型（引用/对象=指针 ABI，后续版本）；无体声明=原型直出（对接既有 C 符号的钥匙）；C 链接无重载（同名=E0） | ✓ 已验证（e2e 37 项：14 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.15 | **new/delete**：`new X(args)`→malloc+ctor（§四 规划行）；`delete p`→free（无 dtor 语法=仅回收存储）；TPtr 指针类型层（ptr-of-ptr/ptr-of-ref 构造层拒绝；mangle P 前缀）；`->` 指针穿透接收者；指针形参=拒绝（引用同语义）；test15 需链 cc/trirv_libc.trvo（malloc/free） | ✓ 已验证（e2e 39 项：15 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.16 | **操作符重载**：operator+/==（限算术数值结果——对象返回+显式构造表达式=0.0.17）；成员（1 参）/自由（2 参）两形态；sema Bin→调用节点就地转换（e.call，Type/bind 全通道复用）；Itanium 算子表编码 pl/eq（无长度前缀）；对象临时量绑定=E0（0.0.17 物化） | ✓ 已验证（e2e 41 项：16 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.17 | **显式构造表达式 + 对象临时量物化**：`Vec(x,y)`（FreeCall+类名→ctor 调用，栈临时+取址）；`return Vec(...)` 物化后按值返回（operator 对象返回面补完）；解除 0.0.16 对象临时量 E0。**勘误（0.0.18）**：本版「结构体赋值缺失实证」是探针误判——250=506 mod 256（POSIX 8 位 exit 通道，v0.0.7 已入册的 ABI），trirv_cc 结构体赋值一直可用 | ✓ 已验证（e2e 43 项，双 VM） |
| 0.0.18 | **调用结果对象绑定（E0 解除）**：类右值一律 bind='mat'（结构体赋值形态 `struct Vec tn; tn = call;`）+ 接收者右值物化（`(c+b)+c` 的 `(c+b)`）；**编译器侧零改动**——0.0.18 实际工作面=解除误判 E0+更正记录 | ✓ 已验证（e2e 45 项：19 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.19 | **~X dtor + 全局变量**：`~X() { body }`（至多一个，无参）→ `X_dtor`（约定名）；`delete p` 对接 `X_dtor(p); free(p);`；全局变量通道（带初始化/跨函数可见，探针 16 ✓）=dtor 可观测；gscope 作用域根（方法/自由函数/main 全接线） | ✓ 已验证（e2e 47 项：19 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.20 | **static 成员**：类内声明 `static int count;` + 类外定义 `int Counter::count = 0;`（C++ 法）→ 全局 `Counter_count`；static 方法（无 this，is_static 守卫：引用非静态成员/this=E0）→ `_ZN7Counter5totalEv`（static 与成员同编码，Itanium 口径）；双调用形态 `Counter::total()`（限定）/ `a.total()`（经实例省 receiver） | ✓ 已验证（e2e 49 项：21 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.21 | **前向声明 + 指针成员/形参解锁**：`class B;`（不完整类型，注册期 incomplete 标记+完整定义填充）→ `B* p` 成员（decl_class 成员类型渲染）+ `f(B* q)` 指针形参（0.0.15 守卫解除）+ `&lvalue` 一元取址（指针实参面，&lvalue→TPtr）+ 指针成员穿透 `peer->get()`（member_obj/recv_expr/form_is_ptr 三通道）；类型渲染 type_c TPtr `struct B *` | ✓ 已验证（e2e 51 项：23 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.22 | **嵌套类 + friend no-op**：`class Outer { class Inner {…}; }`——键 `Outer::Inner`（ns 机制同构：限定键/组件 mangle `_ZN5Outer5Inner3getEv`/扁平结构体 `Outer_Inner` 全复用）+ 外层体内裸名可见（resolve 回退 cur_cls 键）+ friend 解析为语义 no-op（子集无访问控制强制，诚实注明） | ✓ 已验证（e2e 53 项：25 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.23 | **指针/算子面收尾**：一元 `*` 解引用（读+写穿——对象左值，结构体赋值通道；int 语义写=非法 C++ 由混算 E0 拦）+ 算子表扩 operator-（mi）/<（lt）/>（gt）/!=（ne） | ✓ 已验证（e2e 55 项：27 行为 + 1 N8 + 7 ADT，双 VM） |
| 0.0.24 | **虚函数 vtable 预研**：探针矩阵（fn-ptr 间接调用/赋槽/void* 槽/前向声明死路）+ virtual 解析/is_virtual/vslots 槽序/override 遮蔽/隐式虚继承入册 + 虚调用暂 E0（详见 docs/VIRTUAL-VTABLE-PREFLIGHT.md） | ✓ 预研完成 |
| 0.0.25 | **trirv_cc pointee 缓冲覆写修复**（v3 零开销：eval 后 pointee 与 member_find 相邻，bt=struct 表持有串；golden 165.9s≈基线） | ✓ 已验证 |
| 0.0.26 | **虚函数切片落地（四根因连环修）**：①pointee 覆写 ②共享槽布局（vtbl 槽归根类子对象位 0，上转型零调整）③类型套用拆链 `(*(struct Root_v **)recv)->slot(…)` ④发射序修复（方法先于 ctor——fn-ptr 前向引用=地址 0）。test24 四形态（指针虚分派/describe 二级分派/基指针 upcast/override 槽位复用）=59 双 VM | ✓ 已验证（e2e 57 项） |
| 0.0.27 | **纯虚函数/抽象类**（TDD：test27 先红后绿）：`= 0` 解析（无体 MethodDecl）；纯虚槽照常占 vtbl 位（签名取声明）但 ctor 不赋值（NULL）+ 纯虚声明不发射 C 函数；抽象类实例化（new/栈对象）sema E0——合法程序 NULL 槽不可达（C++ 法）；override 后全槽赋派生 impl 具体化 | ✓ 已验证（e2e 59 项：30 行为 + 2 拒绝 + 7 ADT，双 VM） |
| 0.0.28 | **访问控制强制**（TDD：test28b/c/d 先「错误接受」RED → 实现 → E0 GREEN）：class 默认 private/struct 默认 public + label 切换记录（member_access/static_access/MethodDecl.access）；四个拦截点（Id 裸成员/Id 限定静态/Member obj.member/MethodCall）；可见性矩阵（private 仅自身/protected 沿基链派生/public 任意）。偏差文档化：protected 经基指针未细分、friend 授权未实现、ctor/dtor 访问不强制 | ✓ 已验证（e2e 69 项：31 行为 + 5 拒绝 + 7 ADT，双 VM） |
| 0.0.29 | **拷贝构造/拷贝赋值**（TDD：test29 先红后绿）：`X y = x;` 拷贝初始化（CopyInit 节点）——隐式=两步结构体赋值（p18c 通道）/用户 `X(const X&)`=X_ctor_copy 调用（重载 C 层唯一名约定）/CtorExpr 零拷贝 elision；用户 `operator=`（Itanium aS）经 Assign e.call 直通（void 形态子集——X&+\*this 链式=后续）；类型不匹配 E0；拷贝 ctor 不参与 X(args) 匹配（C++ 法）。**潜伏 bug 修复**：ctor 体检查曾错挂 init-args 循环内（无 init-list 的 ctor 体从未被检查——既有测试全带 init-list 掩盖） | ✓ 已验证（e2e 71 项：32 行为 + 6 拒绝 + 7 ADT，双 VM） |
| 0.0.30 | **operator new/delete + explicit**（TDD：test30 先红后绿）：`static void* operator new(size_t)` → `X_new(int)` 约定名（隐式静态，size_t=int 别名）+ `new X(args)` 分配器接管（`X_new(sizeof)` 替代 malloc）+ `operator delete` → `X_delete` 接管 free（dtor 先于回收）；`explicit` ctor 记录 + CopyInit 隐式转换通道（单参非拷贝 ctor→`X_ctor(&y, v)`，explicit=E0 拒绝，直接构造不受限）；extern "C" 指针形态放宽（0.0.14 原基本型限制——void* 分配器对接=合法 C ABI 面） | ✓ 已验证（e2e 77 项：34 行为 + 7 拒绝 + 7 ADT，双 VM） |
| 0.0.31 | **命名 cast**（TDD：test31 先红后绿，Phase A 收官）：四关键字词法 + `<T>(expr)` 解析（NamedCast 节点）→ C cast 直发 `(T)(expr)`；sema 边界——static=数值↔数值+ptr↔ptr（上行 upcast 零调整）/reinterpret=ptr↔num+ptr↔ptr（数值↔数值 E0 指向 static）/const=仅 const 性变更/dynamic=E0（0.0.33）；配套 TPtr VarDecl 通用指针渲染（`const int *cp`——原仅 New 路径）+ void 局部路由（void* 指针声明） | ✓ 已验证（e2e 83 项：36 行为 + 9 拒绝 + 7 ADT，双 VM） |
| 0.0.32 | **RTTI·typeinfo + typeid**（TDD：test32 先红后绿）：vtbl 扩展 `__ti` 首槽（0.0.26 共享槽布局直接复用）+ 每类全局 `char X_ti[] = "key"`（有虚类随 vtbl / 非虚类独立发射，去重守卫）；ctor 期 `X_vt.__ti = X_ti`；`typeid(对象)` 有虚类=动态 ti（基指针穿越取派生——多态可观测）/非虚类=静态 ti 直发；`typeid(类名)`=静态 ti（Id 类名回退通道：未声明标识符终端路径新增类引用解析）；指针同一性比较。坑：8 位 exit 截断三犯（1101→77）——测试位权重改 1/2/4/8/16 | ✓ 已验证（e2e 89 项：38 行为 + 10 拒绝 + 7 ADT，双 VM） |
| 0.0.33 | **RTTI·dynamic_cast**（TDD：test33 先红后绿，Phase B 收官）：上行/同类=直达恒真（共享槽零调整）；下行=运行期 ti 同一性检查（`__dc_N(obj, dyn)` helper——可接受集=target ∪ 编译期枚举 descendants，null 守卫首行，注册表后置发射避开前向引用）；无关类型=编译期 E0（sema 静态可判）；test31c 拒绝契约转正（0.0.33 落地后 dynamic_cast 可用） | ✓ 已验证（e2e 93 项：41 行为 + 11 拒绝 + 7 ADT，双 VM） |
| 0.0.34 | **异常探针+决策**：setjmp/longjmp 支持（trirv_cc/musl_tri）vs 表驱动 unwinding；cpprt_tri 运行时设计文档 | 规划 |
| 0.0.35 | **异常·throw/catch 基础**（TDD：test35 先红后绿；方案 C 检查点展开落地——0.0.34 决策）：`throw v` → `__throw_int(v)` **+ 立即 return**（本帧展开起点）；try 体语句守卫 `if (!__ex_active)` + **VarDecl 声明提升**（decl/uses 作用域割裂防御）+ 循环条件增补（AST 级 `cond && !__ex_active`）；`catch(int e)` 单类型匹配（__ex_ti==1）+ 未捕获上浮（`return 0`/`return;` 按 ret_void）；EH 序言自含发射（EH_FLAG 门控，无需独立 .trvo）。限 int 抛出/捕获（对象=0.0.38）；bare rethrow/catch(...)/多 catch=0.0.36 | ✓ 已验证（e2e 95 项：43 行为 + 12 拒绝 + 7 ADT，双 VM） |
| 0.0.36 | **异常·多 catch / rethrow / catch(...) / 函数级上浮**（TDD：test36 先红后绿）：多 catch=`__ex_ti` 链（int=1/char=2）if/else-if；未匹配 else=**fall-through 无 return**（外层 try catch 接续——0.0.35 的 return 0 会截断外层）；catch arm 清位**后置**（`__ex_rth` 标记条件化——bare rethrow/new throw 替换语义）+ bare rethrow=`__ex_rth=1`（须在 catch 内=CUR_CATCH 计数 E0）；catch(...)=if(1) 化（bare 块不可接 else——trirv_cc 解析实证）；**函数级上浮**=非 try 调用点后 `if (__ex_active) { ret }`（EH_FLAG+TRYD 双门控；main=terminate 134 / 非 main 按签名转发）——0.0.35「沉默继续」偏差消除 | ✓ 已验证（e2e 101 项：47 行为 + 13 拒绝 + 7 ADT，双 VM） |
| 0.0.37 | **异常·RAII 栈展开**（TDD：test37 先红后绿）：sema `fn_dtors` 清单（CtorStmt/CopyInit 且类有 dtor → (var, key) 追踪；Try 体 body_dtors 子清单）；lower 三发射面——函数尾统一 dtor（构造逆序；粒度偏差文档化：块退出=后续版本）/检查点 `_eh_ret` 前插 so_far 逆序（`__dtors_so_far__` 运行时追踪——未声明对象防御）/Return 全分支前插 so_far 逆序；Throw TRYD 分型（体内=fall-through 守卫跳过→catch 检查接住；函数级=即返上浮）。期望值三次修正实录（23→18→8——函数级粒度时序：r3 dtor 于 main 尾触发在 b 读取之后） | ✓ 已验证（e2e 105 项：49 行为 + 13 拒绝 + 7 ADT，双 VM） |
| 0.0.38 | **异常×继承**（TDD：test38 先红后绿，Phase C 收官）：`throw obj` 类左值 → `__throw_obj(&obj, sizeof, X_tiid)` 拷入 `__ex_buf` 全局缓冲（检查点展开=thrower 帧即返→须拷贝；**tiid 值语义**——`int X_tiid = N*11` 全局唯一值，零指针转换，`(int)&X_ti` 地址转换 trirv_cc 盲区实证后弃用）；`catch(ExBase& e)` 类引用 → `__cm_N(__ex_ti)` 可接受集=target∪descendants（0.0.33 `__dc_N` 同模式，CM registry 后置发射）+ 形参=`(struct X*)__ex_obj`（引用→指针，共享槽零调整）；基本型 ti（1/2）与类 tiid（11/22…）不相交；catch 体 `__eh_suppress__` 键停用函数级上浮检查点（active=处理中异常，清位在 arm 末）；catch 按值/throw 类右值=E0 子集文档化 | ✓ 已验证（e2e 107 项：51 行为 + 13 拒绝 + 7 ADT，双 VM） |
| 0.0.39 | **模板·函数模板**（TDD：test39 先红后绿，Phase D 首任务）：parser `FuncTemplate{tvar, decl}`（MethodDecl 形态，T 复用类通道 tcls("T")）+ parse_tu 六元组（+templates）；sema `templates`/`instantiated` 双表——FreeCall 推导分支（args 逐个 check → 首实参去 ref 即 T → 其余实参同 T 一致性检查，不一致=E0，先拒后实例化）；`instantiate`=deepcopy 模板体 + `_subst`（ret/params/VarDecl/Try 四通道 T→concrete）+ 按具体类型重 check（cur_method=实例，fn_dtors 独立收集）+ 注册 funcs/funcs_list；单态化名 `{name}__{type}` 约定式（tmax__int/tmax__char——每类型一实例，二次调用复用缓存）；模板体不发射（仅实例发射）。修正实录：MethodDecl 返回类型字段 `.ret`（_subst 初版误写 .ty）；main 为语句 list 不可挂属性（lower_main 自有 scope list 收集 main 尾 dtor——0.0.37 机制自洽）。`tmax<int>(...)` 显式实参的 `>` vs 大于歧义消解探针=0.0.40 前置（0.0.39 推导调用无 <> 形态，未触发） | ✓ 已验证（e2e 107 项全绿：38 行为用例×双 VM + 12 拒绝用例×2 检查 + 7 ADT） |
| 0.0.40 | **模板·显式实参/多类型参数**（TDD：test40 先红后绿）：**`<>` 歧义消解探针先行**——`tmax<int>(3,5)` 实证 `[ParseError] 意外的 'int'`（Bin 路径误吃 `<`）→ parser `_try_tcall`（primary ID 后 `<类型序列>(` 形态=模板实参，`static_cast<int>(x)` 同形态先例；失配游标复原回退 Bin 比较层）；`templatedef` 多 typename 循环（`FuncTemplate.tvars` 列表）；sema 显式实参路径（`e.targs` 数≠类型参数数=E0，无部分显式/空 `<>`）+ **推导泛化**——param i 类型 Tj ← arg i（去 ref）按参数位定位，同 Tj 多参数不一致=E0（「实参类型不一致」子串保留供 test39b），默认实参不参与推导，无法推导=E0；单态化名 `{name}__{t1}__{t2}…`（类名 `::`→`_` 平化）；`tsum__int__char(int a, char b)` 多类型实例实证。e2e 111 项全绿（39 行为×双 VM + 13 拒绝×2 + 7 ADT） | ✓ 已验证 |
| 0.0.41 | **模板·类模板（单参数）+ 成员外联定义**（TDD：test41 先红后绿）：探针实证 `template<typename T> class` → `不支持的类型 'class'`（templatedef 只认函数形态）+ `>>` 单 token（嵌套实参=子集边界文档化）。parser：ClassTemplate 节点（tvars+decl+ext_methods/ext_ctors）、templatedef 三分支（类模板/ctor 外联 `Box<T>::Box(...)`/方法外联 `T Box<T>::get(...)`，外联限 tvars 恒等映射——具体实参外联=ParseError）、`_try_tspec`（`Box<int>`→`Box__int` 平化，parse_type/语句级共四形态 var;/var(args);/var=expr;/成员）、**ctor/方法声明形态**（类体 `Box(T x);`/`T get();` 分号结尾无体——外联定义配套，lower_ctors/sema 双守卫）。sema：**惰性实例化挂 resolve_class_name**（平化名前缀匹配模板名+基本型反解；Box__int 首次引用→deepcopy+_subst_class+外联并入=**体并入类内声明**（C++ 法，重复 mangling 实证后修）+ClassInfo 构建（Phase C 复刻 `_fill_class_info`）+方法体重 check（`_check_class_body`）+decls_list 就地注入→lower 零改动）。降级形态：`struct Box__int { int v; }`+`_ZN8Box__int3getEv`——实例类全走既有 mangling/emit 通道。修正实录：**peek() 三元组比较恒假第三次复发**（`== ("PUNCT", "<")` 三处——警示录升级）；_subst 声明形态 None body 守卫 ×2 | ✓ 已验证（e2e 115 项全绿：40 行为×双 VM + 14 拒绝×2 + 7 ADT） |
| 0.0.42 | **模板·多参数/默认参数/全特化**（TDD：test42 先红后绿，**Phase D 4/4 收官**）：①多参数类模板**探针实证免费**（0.0.41 机制泛化——`Pair<int,char>`→`Pair__int__char` 一次通过，test 为回归覆盖）；②默认模板参数 `typename U = char`（templatedef tvar_dfls [(名, Type|None)]；`_try_class_inst` 尾部缺省位补齐——**非默认位缺失=E0** test42b；函数模板显式实参同补齐 `tsum<int>`）；③全特化 `template<> class Desc<int> {...}`（空 typename 头；特化须在主模板后 ParseError；specializations 字典 flat 名直查——`_instantiate_spec` deepcopy 无替换；特化体内联方法/ctor，函数模板特化=子集边界）。偏差文档化：默认补齐实例名不展开默认段（`Box2<int>` 补 U=char→`Box2__int`，与显式 `Box2<int,char>`=双实例非错）。修正实录：特化声明分支三元组比较 bug（第 4 处——自查即改未入册为 bug） | ✓ 已验证（e2e 119 项全绿：41 行为×双 VM + 15 拒绝×2 + 7 ADT） |
| 0.0.43 | **多继承·布局：base 偏移表 + this 调整**（TDD：test43 先红后绿，Phase E 首任务）：解析 `: public A, public B` 多基类（`ClassDecl.bases` 全列表+`base`=位 0 别名兼容）；**布局=嵌套子对象顺次嵌入**（`struct C { struct A __base; struct B __base1; int c; }`——位 0 保 `__base` 名=0.0.26 共享槽零迁移，附加基类 `__base{i}`；嵌套 struct 即偏移表，C 编译器天然处理）；ctor 多基类 init（位 0=`(struct A*)this_` 零调整/附加=`&this_->__base1` 子对象取址）；**上转型偏移**=sema `_note_upcast`（Assign/VarDecl-init 两通道；`Un&.up_base=i` 标注；位 0 不标注=零调整；复杂接收形态=Id/This 限定 E0）→ lower 发射 `&obj.__base1`；**方法接收者调整**=MethodCall `recv_base` 标注（声明类≠接收者类且非位 0 且非虚）→ `&(obj.__base1)`；this_recv 多基偏移；成员/方法查找链多基 DFS 声明序（派生遮蔽=先序先得；**两分支同名=E0 二义** test43b）。修正实录：**单参 SemaError 潜伏 ×7**（错误路径全 crash 而非诚实报错——P35 顺藤挖出，全改双参）。虚分派/dynamic_cast 多基面=0.0.44 | ✓ 已验证（e2e 123 项全绿：42 行为×双 VM + 16 拒绝×2 + 7 ADT） |
| 0.0.44 | **多继承·分派**（TDD：test44 先红后绿，**Phase E 2/2 收官**）：探针实证三缺陷——`__base1.__vtbl` 悬空/单表无法承载双基分派/覆写 impl this 形态不匹配（C 无负偏移+地址转换=trirv_cc 盲区）。设计：**`__owner` 完整对象回指槽**（虚根类 struct=`{__vtbl; __owner}`——thunk this 回调通道，cfront 式天然解）+ **per-base vtable**（派生类为每个虚根子对象各设一表：位 0=`D_vt` 主实现直填零调整；位 i>0=`D_vt{i}`（基表形态 `{base}_v`）+ **thunk** `{D}_th{i}_{slot}(struct {base}*)→主实现(this_->__owner)`）；ctor 全虚子对象表/owner 设定；vslots=多基并集（位 0 子树全序→位 1 新槽；**同名虚槽=E0** test44b）；typeinfo 跟派生（各表 `__ti=D_ti`）；**虚调用根=接收者静态类型**（P50 修正——多基下 sig_owner 根≠接收者子对象根）。修正实录：cast 优先级塌陷（`(struct VA *)this_->__vtbl` 解析为 `this_->__vtbl` 先行——recv 加外层括号）；**虚根类自身表设定丢失**（vset 重写 bkeys=[] 循环零次——e2e 无纯虚根直接虚调用用例未抓到，test44 RED 抓到）。dynamic_cast/typeinfo 多基面=子集边界（位 0 基指针下转型保持现状语义；位>0 基/跨基=E0 文档化） | ✓ 已验证（e2e 127 项全绿：43 行为×双 VM + 17 拒绝×2 + 7 ADT） |
| 0.1.0 | **完整子集里程碑**（2026-11-28）：**五带全收官**——A 类语义 0.0.27–31 / B RTTI 0.0.32–33 / C 异常 0.0.34–38 / D 模板 0.0.39–42 / E 多继承 0.0.43–44；集成回归 test45 五带混合（模板×类/异常穿虚分派/typeid 动态穿基指针/dynamic_cast 下转/多继承 RAII dtor g_log 可观测）**173 双 VM 一次通过**；子集边界文档化入 README（字符字面量/块级 dtor 粒度/dc 多基面/嵌套类模板实参/函数模板特化/多基同名虚槽/模板元编程）。修正实录：虚分派根三易其稿——**终规则=持有槽名的虚根**（sig_owner=覆写实现者非原声明者，root_of(D)=VA 错表；接收者另做子对象调整 &recv.__base{i}，位 0 基址恒等零调整）——0.0.44 的「接收者静态类型根」为误判（D 值调 VB 槽拿 VA 根表），test45 集成用例一次挖出 | ✓ 已验证（e2e 129 项全绿：44 行为×双 VM + 17 拒绝×2 + 7 ADT） |
| **0.1.0a** | **0.0.x 冻结前回审**（tools/audit_probe.py 模糊探测 40 用例：error-path 崩溃狩猎+极限边界）：**P0 已修 3**——F1 `class A : public A` 无限循环（_root_of 环防御+sema E0）/ F2 `raise X if c else None` 条件表达式 raise 陷阱→`raise None` TypeError crash（**自由函数默认实参自 0.0.11 起从未工作**）/ F3 `f<int>(1)` 非模板函数 targs 静默忽略→按普通调用编译（子集泄漏）；**P1 规格级待决 3**——const 局部写端到端漏检（「交 C 编译器」承诺失效：trirv_cc 接受 `const int x=1; x=2;`）/ `__ex_buf[72]` 无容量检查（>8 int 成员对象 throw=静默内存破坏——溢出幸存实证）/ 超大字面量静默截断（99999999999→255）；**P2 诚实化 3**——深嵌套 RecursionError ×3（C 移植必须显式深度限制）/ 空 TU 通过（无 main）/ 错误路径覆盖 ~13%（127 raise 点 vs 20 REJECT）。硬编码清单冻结为常量：tiid×11、ti=1/2、buf 72、terminate 134、exit 0xFF、stride 9、__base{i}、{name}__{type}。e2e 135 项（+3 REJECT） | ✓ 已验证 |
| **0.1.0b** | **回审迭代 2–4**（tools/audit_iter.py：迭代 2=语义组合/方言边界 36 用例、迭代 3=类型漏洞 21 用例、迭代 4=语料变异模糊 414 次）：**F4** `try` 无 catch 误收→ParseError（+**三元组比较死条件第 5 处清理**——`peek()==("KW","catch")` 恒假靠 or 分支兜住）；**F6** 指针↔整数隐式转换**双向漏检**（`int* p=5`/`int x=p` 静默错编——0.0.31 只查显式 reinterpret_cast，零指针 0 豁免）→E0；**F7** 自由函数签名未定义类静默注册（裸 T→体内算子解析 KeyError crash——**诚实于声明处** build_funcs 检查）；**F5** test37 注释矛盾（推荐 `+=` 但复合赋值未实现——修正注释+边界清单）。已知偏差确认：private ctor 不强制（0.0.28 已文档化）、`+=` 缺口（文档已对齐）。e2e 141 项（+3 REJECT）；迭代 4 变异 414 次 0 异常 | ✓ 已验证 |
| **0.1.1** | **P1/P2 修复落地——0.0.x 冻结前收尾**（TDD：test47a–e 先红后绿）：**G1 const 对象写 K3**（拍板第 2 条修订：**「const 交 C 编译器」承诺失效实证**——trirv_cc 接受 `const int x=1; x=2;`，检查由前端承担；Id 直写/const ref 穿写/const 对象成员写三通道）；**G2 throw 尺寸 E0**（`_class_size` 公式与 trirv_cc sizeof **逐项实证对齐**——每成员一律一槽 9 tryte（char/int/指针同——AB=9/AM=27 实证）、嵌套类/基子对象=递归、虚根头部 __vtbl+__owner=18、空类=0；9-int 对象=81>72 → E0，8-int=72 恰满通过 test47e 边界双向锁定）；**G3 字面量 45-trit 值域**（<3^45；勘误回审 P1③：99999999999→255 实为 exit 通道截断**非值损坏**——真边界=3^45 溢出）；**G4 深度限制诚实化**（块 >150/括号 >45/同层链 >200——**阈值校准实证**：每层括号走完整优先级栈 ~18 帧，80×18>Python 栈限；解析层封顶→sema/lower 递归自然受限）；**G5 空 TU 拒绝**（缺 main→ParseError）+ **回审模糊入册门禁**（tests/trirv_cpp_audit.py：probe 40+iter2/3 57 用例，74 套第 74 套；iter4 变异 414 次保留为工具）。探测终态：**诚实 23/通过 18/崩溃 0/挂死 0/误收 0**。e2e 151 项（46 行为×双 VM + 27 拒绝×2 + 7 ADT） | ✓ 已验证（门禁 74 套全绿） |
| **0.1.1a** | **cc 双编译器回审**（tools/audit_cc.py：错误路径/边界 44 用例×2 + 语义差分四路 24 组 cc×tcc×双 VM）：**C1 已修**——字面量 >3^45 词法层拒绝（回审实证：超域字面量双编译器静默损坏**且互不一致** 132 vs 255；cpp G3 已挡 cpp 通道，直发 C 通道补齐）；**C2 已修**——goto 未定义标签编译期校验（per-function 标签集收集+校验；回审实证：`JAL zero, 未定义标签` 跳进未知指令区**挂死 halted=False**，tri-tcc 一直拒绝）；语义差分 23/24 四路恒等（含三值位运算 AND=min/OR=max/XOR=(a+b) mod 3、负除截断 -7/2=-3、wrap、char 符号性——双编译器语义共识良好）；**能力不对称文档化**：static 局部变量（cc 拒/tcc 收=唯一分歧）、redecl/break-outside/cc 宽松 tcc 严格、除零双编译器一致静默=0（trap 缺失文档化）、char 243 wrap=0 一致；cc silent 大面（空文件/深嵌套/未终止注释 ~29 项）=寄存器式编译器检查深度已知差异（tri-tcc 44 项诚实=tcc 血统）。门禁 +1 套=75（tests/trirv_cc_audit.py） | ✓ 已验证（门禁 75 套全绿） |
| **0.1.1b** | **除零 trap 拍板落地**（0.1.1a 遗留决策）：DIV/DIVU/REM/REMU 除零 → **exit 136 + halted**（POSIX SIGFPE 128+8 惯例，8 位 exit 通道内；用户级定义故障与 terminate 134 同通道——非 CSR take_trap：特权陷阱需 mtvec 向量，非用户面）。双 VM 指令层实施（PyVM 4 分支 + C VM switch 3 case + threaded 4 标签——8 站点全覆盖）；**divmod_word helper 契约不变**（b=0→0 为内部调用者 fallback——trirv_div_verify 20 万随机钉住的是 helper 纯函数）；FDIV 不动（浮点面 9.4–9.6 自有语义）。验证：**双编译器×双 VM 四路全 136**（变量/模/字面量/无符号四形态——双编译器均不常量折叠 `7/0` 实证，运行时 DIV 通道）；门禁 75 套全绿零回归（divmod 验证/随机差分/双引擎四路全过）；test48 入册钉住（e2e 153 项）。坑实录：C VM 构建须 `-I.`（trirv_float.h 在仓库根——vm/ 目录直接 gcc 找不到头；二进制 mtime 验真防假绿） | ✓ 已验证（门禁 75 套全绿） |
| **0.1.1c** | **cc silent 大面诚实化——C 端遗留清零**：六补丁——F8a 可执行 .trv 必须有 main（.trvo 豁免）/ F8b 未终止块注释 / F8d break-continue 出循环 / F8e 零长数组 / F8f 解析深度帽 20000（**实证 50000 括号 segv**——包装式计数防平级累加，stmt/expr 双帽分开）/ ~~F8c 局部重声明报错~~**回退**（同名=槽复用是扁平局部模型的**块级遮蔽实现**——test35-38/45/time 全依赖，同块重声明与跨块遮蔽无块作用域不可区分——偏差文档化，块作用域=0.1.x+ 面）。合法项甄别不改：嵌套注释（C 不嵌套=合法）/ `(struct 未声明*)0`（不完整类型 cast 合法）/ `typedef A A`（C11 同型重定义）/ 字面量 1e20<3^45 / char wrap（已文档化）/ 除零（已 trap）。终态：cc honest **14→24**/44，差分 23/24 恒等保持，门禁 75 套全绿（**F8c 首轮误伤回归实证——cpp 5 FAIL+time 14 FAIL 连坐，回退即复**） | ✓ 已验证 |
| **0.1.x** | **C 移植（原型冻结为规格，逐层直译 ≤300 行/文件）** | **下一个** ||
| **0.1.0** | **完整子集里程碑**：多继承落地 + 全带集成回归（虚基类/菱形继承=0.2.0+） | 里程碑 |
| 0.1.x | **C 移植**：五层 .c/.h（≤300 行/文件）——Python 原型冻结为规格，逐层直译 | 0.1.0 后启动 |

## 七、验证策略

1. 每个 0.0.x 版本 = 一个可编译可运行的增量
2. 契约：C++ 源 + 期望 C 输出 + trirv_cc 编译 + 双 VM exit 对拍
3. 集成验证：musl C++ 头文件子集解析（struct/class 声明）
4. Z3 对接：Z3 产 DIMACS + assignment → TriRV cnf_verify_assign 独立校验

## 八、不做的（明确边界）

| 特性 | 理由 |
|---|---|
| C++23 全集 | 人年级工程 |
| 模板元编程（TMP）/变参模板/概念 | 图灵完备子语言，不必要 |
| ~~异常~~ / ~~RTTI~~ | **2026-11-28 拍板废止——纳入范围**（0.0.32–0.0.38 带；困难已解决：vtable/malloc/dtor/全局面全部就位） |
| 多继承虚继承（菱形） | ABI 复杂度爆炸（0.2.0+ 再评估） |
| operator overloading 全集 | 限算术/比较即可（operator[]/()/-> 按需评估） |
| STL 兼容 | 用三值原生数据结构替代 |
| 协程/模块/多线程/freestanding 外运行时 | 与 TriRV 定位冲突 |

## 九、与 trirv_cc 的关系

trirv_cc 原样编译降级 C——**C++ 前端不修改 trirv_cc**。
C++ 前端 = 独立的预处理层（.cpp → .c），trirv_cc 只看到合法 C。

## 十、0.1.x C 移植架构（2026-11-28 定稿）

**验收主武器：差分恒等**（L1）——每层完成后，C 移植层输出 vs Python
原型层输出恒等比对（74 个语料=46 正例+28 反例为差分语料）。最终端到端：tricpp
产物 C 与 transpiler.py 产物 C 逐字节恒等 + 双 VM 期望值全绿。

### 十.一 原子分解表

| 版本 | 内容 | 差分验收 |
|---|---|---|
| 0.1.2 | tricpp 骨架 + types ADT（tagged union+构造不变式） | selftest-types | ✓ 已验证（cpp/c/{cpp_types.h,cpp_types.c,tricpp.c}；ADT 不变式 7 项 C 镜像——匿名类/ref-of-ref abort 经 fork 验证；门禁第 76 套套件内动态构建 L8） |
| 0.1.3 | lexer.c（token 流） | 74 语料 token 流恒等 vs cpp_lexer.py | ✓ 已验证（141 行 ≤300；差分 **88/88 恒等一次通过**——74 语料+14 探针[PUNCTS 最长前缀/字符串转义/块注释跨行/错误行号/NUL 字节]；显式长度遍历+`strchr` NUL 陷阱守卫+≥0x80 字母近似已文档化；L8 全量 glob 构建——types 套件连坐修正） |
| 0.1.4 | ast.h + parser 表达式/语句 | parse 结果恒等 |
| 0.1.5 | parser 声明/类/成员 | 同上 |
| 0.1.6 | parser 模板/EH/cast（全 TU 解析完） | 同上 |
| **0.1.4c 合并** | **（2026-11-28 计划修订）0.1.4–6 三版合并一次交付**——通用槽 tagged union AST（cfront 式）+ 全语法解析器六文件（ast.h/ast.c/parser.c/type.c/class.c/method.c/tmpl.c/stmt.c/expr.c ~1500 行）+ **setjmp 恢复栈**（L3 试探语义——_try_tcall/_try_tspec 的 ParseError 回退对应物；p_parse_type 错误出口统一走 parse_err 入栈）+ **入口硬编码常量表**；parse 差分 **75/75 恒等一次通过**（70 ok + 5 双拒；空实参守卫/测试47c 值域/测试42 特化 expect(">") 均实测挖出） | ✓ 已验证（门禁 78 套全绿；L8 重演——lexer/types 套件构建 glob 修正） |
| **0.1.5 S2c** | **（2026-11-28 追加交付）sema 检查核心集成**：cpp_sema_stmt.c（check_stmt 全分支——VarDecl N8/ref 规则/CtorStmt 歧义+RAII fn_dtors/Throw CUR_CATCH+类左值/Try catch 类型限/CopyInit 转换 ctor+explicit 拒绝+user_copy 左值限/DeleteStmt/If/While/For/Block/Return R1/K1）+ cpp_sema_expr.c（check_expr 全分支——This/static 无 this/Id 四态 var-member-static-class/Member ref-ptr 穿透+arrow 限/MethodCall 多基 DFS+recv_base 标注+K2/FreeCall 显式构造+typeid 四态/Assign ptr_int-const_obj-upcast 三守卫/Bin 算子子集/Un 解引用）+ check_args（bind 五态 ref-addr-deref-value-mat）。Node 扩展：sty/lval/ref_kind/bind/sig/sig_owner/recv_base/ti 面/dtor_key/mname。语义勘误：CType 无 lval（属 Node——三处误用实证修正）| ✓ 已验证（门禁 78 套全绿） |
| **0.1.5 S3** | **（2026-11-28 追加交付）模板实例化全套**：ast_deep_copy（通用递归深拷贝——ty 复用 ctype_copy；items 链逐元素截 next 防环）+ sema_instantiate_func（deepcopy 模板体→tvars/concs 逐对 subst→约定名 mname→重 check→funcs 注册缓存复用）+ subst_stmt/expr（VarDecl.ty/CtorStmt.cls/New.cls/全表达式遍历 tvar→concrete）+ FreeCall 模板分支（显式实参 targs/按参数位推导）。test39/40 parse+build 全通过 | ✓ 已验证（72a5f20 已推） |
| **0.1.5 S1 WIP** | **（2026-11-28 断点）sema S1 落地**：cpp_sema.h（Sema 态/ClassInfo）+ cpp_sema_build.c（Phase A 键注册 key 存 s2/Phase B 基类解析【NK_BASE 混链采集修正——成员 side 曾被当基类实证】/Phase C 构建【strdup 勘误——snprintf 写 char* 指针曾 segv】）+ build_funcs（F7 签名检查）+ tricpp selftest-build。**test45 parse 挂死已修**——根因=**ch_tail 链表自环**（外联定义的 TCLASS 节点三次尾插 templates 链——ct->next=ct 自环挂死，sample 栈实证 ch_tail+52；Python list append 同对象引用无环故原型无此问题——**链表幂等尾插**（尾遍历遇自身即返回）修正，Python list 语义的 C 链表等价物）。parse 差分套件回归门禁。S2-S6（canon/check/模板/lower/emit）待移植 | ⏳ WIP（parse 面已治愈） |
| ~~0.1.7–0.1.12~~ | **（2026-11-29 作废重排）** 原 sema/lower/mangle 分解已在 0.1.6 P0–P9 提前交付（46/46 字节恒等、双 VM exit 恒等）；**新 0.1.7–0.1.12 = 诊断/容量/契约/覆盖/规模/收口硬化**，见 `cpp/c/HARDENING-PLAN.md` 与 §十.五 | 见硬化计划 |

### 十.二 教训转规格（回审七条，移植时强制）

- **L1 差分恒等=验收主武器**：层内输出 vs Python 同层输出逐字节比对
- **L2 错误面 TDD**：127 诊断点映射表随 ast.h 定稿；每层完成时 REJECT
  语料（27 文件）跑诊断类别恒等——错误路径不再是 13% 盲区
- **L3 API 诱错根治**：token 访问器 `tok_kind()/tok_val()` 显式字段
  访问，禁裸元组位置比较（peek 三元组同坑 5 次的根治）
- **L4 就地注入显式化**：模板实例注入=显式指针表参数（inst_funcs/
  inst_classes），禁别名突变（funcs_list/decls_list 教训）
- **L5 helper/指令层契约分离**：纯函数 helper（divmod 型）与指令级
  语义（trap 型）分契约各自测试（0.1.1b 教训）
- **L6 深度帽包装式**：解析深度计数=包装函数 ++/--（泄漏式计数平级
  累加误拒——F8f 首版教训）；帽值 20000（50000 括号 segv 实证）
- **L7 硬编码常量单头**：constants.h 集中（TIID_STEP=11、
  TRAP_DIVZERO=136、TERMINATE=134、TRYTE_SLOT=9、EX_BUF=72、
  PARSE_DEPTH=20000、BASE_SLOT_PREFIX="__base"、MONO_SEP="__"）
- **L8 产物路径唯一化**：门禁套件内动态构建 tricpp（无 bin 缓存——
  build.sh 产 cc/ 而门禁用 cc/bin/ 的假阴性教训）

### 十.三 构建与门禁

- `cpp/c/*.c|*.h` ≤300 行/文件；构建=门禁套件内 `gcc -std=gnu11 -O2`
  产物落 tmp/（L8）
- 套件：trirv_cpp_cport_types.py（0.1.2 起）→ 后续每层追加差分套件
- 诊断：SemaError/ParseError 对应 exit 2 + stderr（类别码恒等，
  文案不要求逐字节）

### 十.四 lower 移植实施计划（2026-11-29 勘误与重排）

**勘误**：规划期逐文件核实发现 0.1.5 S2c「check_expr 全分支」实况只覆盖
11 个节点种类；`ClassInfo.methods/ctors` 从未赋值（方法/ctor 查找、隐式
this、chain_impl、is_abstract 全走空链）、`sema_find_free_func` 为空桩、
`sema_check_all` 只声明未定义、NK_NAMEDCAST 分支缺失、operator=/binop
绑定缺失、默认实参补全是死代码、check_args 把 bind 写进 f2（与 up_base
碰撞）、物化通道 `_mat_*`/hoists 缺失、fn_dtors 不落节点、类模板实例化
未移植（S3 仅函数模板）。**lower 的输入不齐，直接写 lower 必重演
「编译过、产物不存在」**——这是 0.1.6 此前 0% 的结构性根因之一（另一
部分=会话上下文耗尽与无验收声明）。

**重排**：0.1.6 拆为 P0–P9 十步（P0/P1=sema 注记补齐与物化通道；
P2–P9=lower 本体，按语料特性闸门推进，每步可推送可中断）。
**执行清单（参考物行号锚定/函数映射/验收命令/风险表）**：
`cpp/c/LOWER-PORT-PLAN.md`。每步 DoD=字节恒等或 exit 恒等实测数字
+ 门禁不回归 + `verify:` 行对账，不接受无产物声明。

**P0 已交付（2026-11-29）**：sema 注记补齐 A——ClassInfo.methods/ctors
落链、find_free_func/check_defaults 实体化、sema_check_all 编排、
NamedCast+dc_kind、operator=/binop 绑定、默认实参补全、bind→Node.bind、
up_base 专用字段、fn_dtors/main_dtors 落节点、类模板注册（实例化=P8）。
新增 `selftest-check`/`selftest-check-dump` + tests/_sema_dump.py +
trirv_cpp_cport_sema.py（**43 PASS/0 DIFF**；SKIP=28 反例+3 类模板）；
check 接受/拒绝 **71/74**；ASAN 74 语料 0 崩溃；门禁 **79 套全绿**。
规划外修复 10 项（main 体丢弃/token kind 指针比较/优先级表 NULL 截断/
多基序二次反转/ctor 名与静态分配器标志/类体链截断/NULL 基类段错误/
多基二义漏拒/限定名切分/模板默认补全），详见计划附录 C。
**P1 已交付（2026-11-29）**：物化通道 `_mat_body/_mat_stmt/_mat_expr`
（cpp_sema_mat.c，227 行）双通道落 `Node.hoists`；sema 注记差分在
双侧启用物化下仍 **43 PASS/0 DIFF**；ASAN 74 语料 0 崩溃。
**P2 已交付（2026-11-29）**：lower 基座全链（emit/arena/meta/expr/call/
stmt/tu 七文件）+ tricpp `input.cpp output.c` 主形态；验收语料
test01/06/11/13/14/21/48 **7/7 字节恒等**（tools/lower_diff.sh），
ASAN 转译 0 错误；门禁 79 套全绿。
**P3/P4 已交付（2026-11-29）**：P3 七语料由 P2 基座覆盖（7/7）；
P4 new/CopyInit/Delete/生命周期 **10/10 字节恒等**；累计全量正例
**28/46** 字节恒等（余=P5–P9 特性）。
**0.1.7 首批已交付（2026-11-29）**：C 端变异模糊器入册
（`tools/audit_cport_fuzz.py`，300 例确定性变异，ASAN；门禁第 82 套）；
覆盖率报告 `cpp/c/COVERAGE.md`（`tools/coverage_cport.py` 生成，
74 语料运行面，行覆盖 **81.8%**=3952/4830）；门禁标签/语料口径陈旧
项修正（lexer 88/parse 74/sema 46；63→74 语料）。
**P5–P9 已交付（2026-11-29）**：虚分派/vtable/thunk（P5）、RTTI
typeid+dynamic_cast（P6）、异常检查点展开（P7）、类模板惰性实例化
（P8）、多继承 up_base/thunk（P9）。**0.1.6 收口实测：lower_diff
46/46 逐字节恒等；gate_diff 46 PASS/0 FAIL/28 SKIP；cport e2e
46 PASS/0 FAIL；ASAN 全量 0 错误**；门禁 81 套（新增 lower/e2e）。

### 十.五 0.1.7+ 硬化架构（2026-11-29 定稿）

0.1.6 功能面收口后，0.1.7 起不新增语言功能，按原子版本做硬化
（0.1.7→0.1.12 连续排，不跳 0.2）。执行清单与缺口实证见
`cpp/c/HARDENING-PLAN.md`；核心决策：

- **D1 容量=动态容器**：Sema 五容器/ClassInfo mems·statics·vslots/
  Scope.vars 全部动态扩容（实测：65 成员类曾 SIGBUS、65 局部/形参
  被静默截断报未声明；静态上限不可接受）。ClassInfo 内嵌数组改堆块，
  增长只在 build/check 发布前。
- **D2 诊断类名对齐**：C stderr 统一 `[SemaError]/[ParseError]/
  [LexError]` 前缀 + SemaError 码逐字对齐；文案内容仍不逐字节。
- **D3 版本原子性**：每版红测试先行→实现→46/46 与 gate/e2e 零回归
  →ASAN/模糊→`verify:` 实测→推送。
- **D4 版本映射**：0.1.7 诊断收口；0.1.8 容量与内存安全；0.1.9
  驱动/IO 契约；0.1.10 覆盖与单测；0.1.11 规模/性能/终审模糊；
  0.1.12 0.1.x 收口（功能冻结；自举/三进制原生运行从 0.1.13 起另开自举带）。
- **0.1.15 已交付（2026-11-29）**：trirv_cc 预处理器（对象/函数宏、
  ifdef/#if、include/-I、头保护）；套件 14/14；门禁 90 套。
- **0.1.7 已交付（2026-11-29）**：诊断类前缀（`[SemaError]/[ParseError]/
  [LexError]`）+ test41b 文案补类名 + `trirv_cpp_cport_reject.py`
  **74 PASS/0 FAIL**（类+码逐条）；门禁 83 套；46/46 零回归。
- **0.1.8 已交付（2026-11-29）**：D1 动态容器落地（cpp_sema_vec.c：
  Sema 五容器/ClassInfo mems·statics·vslots/Scope.vars）；消除
  65 成员类 SIGBUS 与容量静默截断；容量套件 **12 PASS/0 FAIL**
  （与原型逐字节恒等）；模糊 N=500 全 0 异常；行覆盖 82.0%；
  门禁 84 套；46/46 零回归。
- **0.1.9 已交付（2026-11-29）**：CLI/IO 契约套件 12 项全绿；
  `--version/--help`（cpp_constants.h 单头）；usage/退出码/空文件/
  NUL/input==output/成功静默全部锁定；门禁 85 套。

### 十.六 0.1.13+ 自举路线（2026-11-29 立项勘察）

L0 宿主构建（0.1.12 完成）→ L1 **trirv_cc + trirv_libc/stdio** 构建
tricpp.trv → L2 VM 自译校验（46 语料字节恒等）→ L3 自托管（可顺延
0.1.21+）。**2026-11-29 终态**：L1 构建（60.5K 指令，VM
`--version` → `tricpp 0.1.9`，types 7/0，units 15/0）与 L2 全量自译
（46 正例逐字节恒等 + 28 反例类/码一致，`tests/trirv_selfhost_l2.py`）
均绿；仅 tri-tcc 第二列对照顺延。运行面根因：嵌套调用实参暂存互踩/
成员 ++ 当值当地址/switch cond 临时被覆盖/相邻字符串拼接/标志位
`& | ~` 在三值方言中是 TAND/TOR/TNOT（改用 FBIT/FSET/FCLR）。
实测结论：trirv_cc 当前缺 #define/文件级 static/unsigned long/
__attribute__/setjmp/stdio——**是自举能力清单，不是路线否定**；tri-tcc
除 `__int128` 外最小构造全通过，libc 缺 setjmp/longjmp/strtok_r/abort；
VM 文件 syscall 齐备。决策：**主路线=trirv_cc 自举**（0.1.15–0.1.18
补能力）；tri-tcc 仅第二编译器差分对照；去 setjmp（显式错误传播）+
去 __int128（上限算法）+ 最小 libc 补齐。原子分解 0.1.13–0.1.20 见
`cpp/c/SELFHOST-PLAN.md`。

**0.1.20 终态（2026-11-29）**：L3 自举冒烟已闭——宿主 trirv_cc 编自身得
stage1 TRV，VM 上的 stage1 编译样例与宿主产物逐字节一致并正确运行；
`tests/trirv_selfhost_l3.py` 入册。收口时清掉的自举根因：
- **块作用域**：`LocVar` 每函数扁平表（首声明赢）→ scope 树；
  同名异型 `q` 截断导致 `memcpy` 巨量循环的 0.1.20 挂死根因。
  cpp lowering 同步根修：try 体生成独立 C 块，RAII 存储声明提升到函数
  前导；`findloc` 作用域外回退/同块重声明容忍已删除，后端恢复严格 C；
- **局部 static**：提取为唯一 BSS 全局（`__static_<fn>_<seq>`），
  不再退化成自动变量；
- **octet 容器**：`put_u32` 的 `&/>>` 是 TAND/÷3^k → 纯除法；guest
  `fputc/fwrite` 经 `write8` 两 tryte 编码；C/PyVM `write8` 支持 fd≥3；
- **分配器**：切分后未把分配块头改成 `need`，free 跨过 rest 合并成环；
  `enc_word` 负数直接 `/243` 截断，全局 `-1` 编错；VM 内存 64 MiB；
- **汇编**：标签线性查找 O(n²) → 哈希（注意本征方言 `&` 不是位与，
  取模用 `%`）；指令流批量写；`asm_line` 字段复制已删除（stage2 失败
  真因是全局负数初值 `COMPACT_MODE=-1` 编错，不是活动指针）。
- **长分支弛豫反条件**：`d->fu^1` 依赖二进制 XOR，但本征方言 `^` 是
  逐 trit XOR（1⊕1=2）。宿主 gcc 编出的 stage1 行为正确，自举后的
  stage2 把 14 条弛豫 BNE 编成 BLT → `putf` 越界。改为算术成对反转
  （偶数 +1 / 奇数 −1）后，stage1 与 stage2 **逐字节固定点一致**
  （339659 B / 76524 指令），stage2 编 t42 与宿主逐字节一致。
**0.1.21 深度/栈安全（2026-11-30）**：语料差分（stage0 与 stage1 对同一
C 语料各产 .trvo 逐字节比较）挖出两类静默错码并根修：
- lexer 字符串字面量 `malloc(1024)` 无界写入（20KB 字面量 stage0 rc=133）
  → 倍增扩容 + 1 MiB 帽，超帽诚实报错；
- guest 栈仅 256 KiB，400 层括号/500 项链式表达式越过堆基踩 TOKS/AST
  （乱码 token、duplicate main、空产物）→ 栈 ~16 MiB（`heap_base=1<<24`）、
  堆 ~48 MiB（stage2 编译自身需 >32 MiB）；C/PyVM 在 `sp ≥ heap_base-64K`
  时 exit 135 诚实停机；`AST_DEPTH_MAX=4320`（离散数学库全息维度：2×12×36×5 =
  3^6×6−54；其中规范群 G=(F₃,+)³⋊F₃^*，3 阶因子是加法群 (F₃,+)
  而非乘法群，F₃^*={±1} 仅 2 阶、以取负作用；见
  `Sovereign.Algebra.Holographic.4320D` 与
  `HolographicSpace.theorem-maximality-4320`；非 2^12 二进制口径）
  四处包装帽 + 解析后显式栈 DFS 总闸（左深链迭代解析、递归遍历必须总闸）。
固定点保持：stage1≡stage2（343566 B / 77427 指令）；`trirv_cc_deep.py`
8/8、语料差分 600 例 0 差异/0 错误、malloc e2e 16/16。
**0.1.29 hermetic**：自举编译器重建运行库 `.trvo`（stage0≡stage1≡stage2h
逐字节），stage2h 再编自身得 stage3h；self2h≡self3h（343566 B）+
样例/拒绝 PASS——从 stage1 起不再用宿主编译器。
**L1′ 第二列（0.1.31 语义可用）**：tri-tcc 构建 tricpp 223,035 B，
`--version`/types 7/0/units 15/0 全过；ABI 探针
`sizeof(int/long/llong/short/char/ptr)=9/9/9/9/1/9`（short≡int）与
trirv_cc 逐项一致；**L2 46 正例逐字节恒等 / 28 反例类码一致 / 0 FAIL**。
根因修复：9-tryte varargs 内建（gen_va_start/va_arg + 序言 spill）、
`VT_LLOCAL` 恰好一次取址（原双 LW 导致指针成员多解一层）、
源码级 short→int。套件 `tests/trirv_selfhost_l2_tcc.py`。
**0.1.32 通用后端三个 spike 面关闭**：T1 struct 按值传参/sret、
T2 >8 栈参数与变参参数块（t6）、T3 45-trit 字面量（侧表+VT_BIGLIT+
运行时物化，超域/常量上下文明确拒绝）；`tests/trirv_tcc_abi_e2e.py`
27/27、差分模糊 64 例（本地 100+100）0 分歧；tricpp 234,119 B，
L2 仍 46/28/0。0.1.33 再收 T4（位域/_BitInt 明确拒绝）、T5（语料
84，第二列 56/28/0）、T6a（tri-tcc 从源码双构建 tricpp+运行库逐字节
一致，无 trirv_cc 产物）；T6b guest tri-tcc 自举 blocked（见文档）。
0.1.34：RAII 同名对象唯一存储名（test60），并根修 trirv_cc
`eval(N_DEREF)` 对 struct/数组误 load 首字段 → `struct S b=*p` 丢高
偏移字段；语料 85（57+28），双列 57/28/0，deref 套件 2/2。
0.1.35：块级 RAII 析构（作用域链）+ return 先求值后析构；顺带修值类
形参成员访问/指针成员接收者/catch 内再抛；语料 86（58+28），双列
58/28/0，可比正例与 clang++ oracle 一致。
0.1.36：guest 二进制读——read8 fd≥3 文件通道（双 VM）、fgetc 解码
0..255、fread8 2-tryte/octet 扩展；ABI 见 `docs/trirv-octet-read-abi.md`。
0.1.37：四类过收转负（const 方法 K2、先用后声明 E0、不完整类型 E0、
无关 static_cast E0）；语料 90（57+33），oracle 修正后 0 REAL_DIFF。
0.1.38：trirv_cc switch/case 常量通道根修——N_CASE 增存 45-trit
`numw`，分发用 `load_imm128` 物化，禁止 `(int)` 窄化；修 2^31 编译
失败（IMM7 overflow）与 2^63..2^64 静默不匹配。新套件
`trirv_cc_case_const.py` 11/11、双列能力差异 `trirv_tcc_case_biglit.py` 5/5。
0.1.39：数组尺寸 45-trit 解析 + 对象上限——维度只接受正整数字面量，
单对象 ≤3^14=4,782,969 trytes，`ty_bytes` 逐维乘积检查；修 2^31/2^63
静默小帧、2^64 误报 zero-size、3^45−1 运行期栈溢出。
`trirv_cc_array_size.py` 17/17（含 typedef 数组）。
0.1.40：L0–L7 oracle 全面化——strict L1–L5（exit+stdout / 4×校验和 /
生成 C 交宿主 clang / 负例对齐 / -O2/-Os+UBSan）、L6 语义变异模糊、
L7 trirv_cc vs tri-tcc 运行时 57/57 一致；顺带修生成 C 按值类实参、
ctor 原型、`__tri_new/__tri_delete` 分配 ABI、return 后死代码。
详见 `docs/TCC-SECOND-COLUMN.md` 与 `docs/TCC-BACKEND-PLAN.md`。
guest 二进制读顺延。

### 十.七 四档扩充：第一档-1（2026-12-05）

口径：C++ 语言支持完全运行在纯三进制 VM 语义之上（与 ADR-43 二进制兼容层正交）。
两套实现同步演进：Python 原型（`cpp/src`）与纯 C 移植（`cpp/c`），验收=降级 C
逐字节恒等 + clang++ oracle 运行一致 + trirv_cc ≡ tri-tcc + VM 自译恒等。

新增/变更（C 移植）：

| 文件 | 内容 |
|---|---|
| `cpp_ast.h` | NKind 追加 `NK_COND=37 NK_INCDEC=38 NK_SWITCH=39 NK_CASEARM=40 NK_BREAK=41 NK_CONT=42`（通用槽：Cond=a/b/c；IncDec=s+a+f1(后缀)；Switch=a+items；CaseArm=a(label,NULL=default)+items） |
| `cpp_parser_stmt2.c` | `p_op_assign`（复合赋值 → NK_ASSIGN，`s`=运算符不带 `=`）、`p_switchstmt`、`p_ctrl_stmt`（break/continue） |
| `cpp_sema_expr2.c` | `sema_check_assign_op` / `sema_check_cond` / `sema_check_incdec` / `sema_const_int`（常量折叠，±2^40 帽） / `sema_check_switch`（查重=回看前序臂，无 case 数上限，与 Python set 查重同口径） |
| `cpp_lower_switch.c` | `l_switch_stmt`：每臂 `case <折叠值>: { 语句 臂作用域析构 }`，臂 ctx 的 `break_at` 为边界 |

同步改动要点（两实现均改）：

- 降级 `body_scope`：**非块体一律包 C 块**（降级文本常是多条 C 语句）；
  赋值类表达式在表达式位加括号，语句位由 ExprStmt 去掉。
- sema：非块体子句、for-init 各自成作用域；`loop_depth`/`switch_depth` 管
  break/continue 合法域。
- `tests/_sema_dump.py` 的 KIND 表与 C dump 同步（新节点 kind 值、`ASG op=`/
  `COND`/`INCDEC`/switch `ARM lb=` 行格式）。
- 字符字面量值域 0..242（char 在两后端的可表示范围，实测）；多字符/未闭合/
  超域分别诊断。

回验（2026-12-05 收口）：

- 语料 68 正例 / 51 反例（clang++ oracle 逐例一致；L1′ tri-tcc 第二列 68 字节恒等 /
  51 类码一致；L2 自译同口径；e2e 219 项；strict oracle L1–L5 119 语料 0 未分类）。
- L6 语义变异模糊 REAL_DIFF 3→0：差分挖出 trirv_cc **复合赋值左值地址求值两次**
  （`*getp() += 5` 调两次），连同其扩展契约二次挖出 trirv_cc 既有缺陷 4 项
  （调用点活跃临时 ≥8 冲掉 a0 返回值 / VLA 维度表达式不在预遍历内 / `int v[2 * n]`
  错拒 / `_Complex` 其余上下文静默错编）——全部根修并各有契约，见
  `docs/TRIRV-COMPLETE-FUNCTIONALITY.md` P10 #8–#12。
- C 移植约束补录：`p_primary_body` 的 CHAR 字面量值不得用 libc `strtol`（guest
  运行库白名单外；tri-tcc 第二列与自举链接会 unresolved），改手工十进制转数。
- 全量门禁 164/164。

### 十.八 四档扩充：第二档 + EH 两段式重做（2026-12-05）

子对象生命周期（基类 + 成员初始化列表 + 逆序析构 + 构造中途异常展开）与第二档
隐式特殊成员合成合并为同一轮——两者共享同一张规范初始化清单，分开做会让 sema
与 lower 写两套状态机。EH 降级同时重做为两段式，关闭第一档探针实测的 A–F 六类
静默错编（`docs/EXCEPTION-DESIGN.md`）。设计契约五条见该文档「子对象生命周期契约」。

新增文件（C 移植）：

| 文件 | 内容 |
|---|---|
| `cpp_sema_special.c` | `sema_build_init_plan`（规范化初始化清单：每 ctor 一份全展开、已排序的步骤链，步骤复用 `NK_INIT`——`f1`=基类/成员/标量、`items`=默认实参补全后的实参链（浅拷贝包装）、`sig`=子对象 ctor）；`sema_synthesize_special`（无用户 ctor → 合成 0 参 `CtorDecl`；无用户 dtor 而基类/类成员需析构 → 合成空体 `DtorDecl`，对类做不动点）；`ctor_usable` / `sema_check_ctor_sig`（隐式默认 ctor 删除判定，使用处 E0） |
| `cpp_lower_ctor.c` | ctor 重载命名（首个非拷贝 `<T>_ctor`、其余 `<T>_ctor<n>`、`_ctor_copy`）；`l_emit_ctors` 消费清单 + `__init_stage` 逆序台阶展开 + `<T>_ctor_body` 分离；`l_emit_dtor` 包装器（入口暂存在飞状态并清零 → 体按无异常执行 → 异常逃逸 `exit(134)` → 恢复 → 逆序子对象析构）；基类子对象路径 `_base_path`/`_base_hop` |
| `cpp_lower_eh_stmt.c` | `l_eh_stmt` 语句分派器（ExprStmt/VarDecl/CtorStmt/CopyInit/Throw/Delete/Return/If/While/For/Switch/Break/Cont/Try）；`eh_try`（handler 入口快照）；`l_eh_hoist_pre`（new 任意表达式位的 ctor 抛出清理） |

重做/变更：

| 文件 | 内容 |
|---|---|
| `cpp_lower_eh.c` | 重写为帧 + 表达式求值核心：语句帧 = 替换表（调用节点 → 临时量）+ 临时量声明，`LowerCtx.sub_lo/decl_lo` 为帧起点；`l_eh_eval`（调用 / `&&`、`\|\|` / `?:` / 通用子节点按求值序逐个求入临时量）、`l_eh_effect_stmt`、`l_eh_ckpt` |
| `cpp_lower_stmt.c` | `l_stmt` 语句帧包装（非 EH 走 `hoist_pre`+`l_stmt1`；EH 压栈 → `l_eh_stmt`，未处理回退）；`l_ret_stmt`（return 先求值后析构）；构造标志经 `n->raii_flag` 传递 |
| `cpp_lower_tu.c` | `ho_walk`（Try 体与臂体 `intry=1`）；自由函数前向声明段；RAII 构造标志 `int flag = 0;`（**必须初始化**，见下）；`l_eh_reset_tu` / ctor 命名表 |
| `cpp_ast.h` / `cpp_sema.h` / `cpp_lower.h` | `Node.init_plan/implicit/deleted/mat_throw/raii_flag`；`LowerCtx.guard/handler/sub_lo/decl_lo`；`EhSub` |
| `cpp_sema_mat.c` | 物化补 Try 体/臂体、`new` 任意表达式位（Assign/Bin/Un/Cond/Member/实参/Delete/Return）、类右值 throw、`*this`、`&ref` |
| `cpp_parser_class.c` | 类体内 `T& f()` / `T* f()` 返回类型的方法定义 |

Python 原型对应：`cpp_sema.py` 的 `_find_ctor` / `_ctor_usable` / `_build_init_plan` /
`_synthesize_special_members`，`cpp_lower.py` 的 EH 块（`eh_eval` / `eh_stmt` / `eh_try`）、
`_init_stair` / `_init_step_text`、`lower_dtor` 包装器。

降级形态要点（两实现逐字节一致）：

- **含调用的语句两段式**：各调用按求值序求入临时量 `__eh_tN`（各带守卫）→
  提交语句（已无调用）在守卫下执行。抛出点之后无任何副作用。
- **析构包装器**（EH TU 内恒为分离形态）：析构体在展开期必须无条件运行——入口
  守卫会把展开路径上的析构体整体跳过（test78 实证）。包装器是唯一出口，
  异常逃逸出析构体 = `exit(134)`（clang++ 实测：有无外层在飞异常皆然）。
- **`__init_stage` 台阶**：仅当存在非平凡子对象时发射；每个非平凡子对象构造在
  独立守卫内完成并递增，检查点处逆序析构已构造完成者，绝不调用本类 `~T()` 体。
- **构造标志初始化**：`int __raiiok_n_x = 0;`。构造抛出时标志从未被赋值；VM 上
  未初始化栈恰为 0 只是碰巧，宿主实测 test79 对半构造对象多调一次 `~D()`。

C 移植约束补录：自举走 amalgam（unity include），各 `.c` 的 `static` 函数/变量/
typedef/宏不得跨文件重名（本轮 `tu_ckey_of`、`join_params` 两处重名在 L1 才暴露，
已改 `ctor_ckey_of` / `ctor_join_params`）；`lo_printf` 实参里不得调用有编号副作用
的函数（C 实参求值序未定义，须先落局部变量再与 Python 求值序逐字对齐）。

回验（2026-12-05 收口）：

- 语料 77 正例 / 53 反例（clang++ oracle 逐例一致；L1′ tri-tcc 第二列与 L2 自译
  77 字节恒等 / 53 类码一致；L7 77/0；e2e 241 项；strict oracle L1–L5 130 语料
  0 未分类；L6 模糊 REAL_DIFF 0）。
- **第三个证伪面**：降级 C 在宿主 clang 上编译运行（strict L3 层；本轮另做全正例
  扫描）——73/77 与 clang++ 一致，余为宿主 ABI/EH 布局差异 2 + malloc 声明冲突 1。
  本轮 4 个新缺陷中 3 个由它首次暴露（自由函数无前向声明、void ctor `return 0;`、
  RAII 构造标志未初始化——trirv_cc 宽松且 VM 栈恰为 0，此前均不可见）。
  `GEN_FAIL` 名单 8→1。
- 探针面（开发期，`tmp/` 不入库）：x1–x33（29 例）29/29、y 系 40/42（数组、虚析构
  两条为既有边界）、z 系 8/8、w 系 13/15（外联定义、多声明两条为既有边界）、
  s 系 22/22。
