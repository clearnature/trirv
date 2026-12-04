# TriRV C++ 前端异常设计决策（0.0.34 探针定夺；2026-12-05 两段式完备化）

> 状态：**方案 C 检查点展开**（探针矩阵 P1–P5 全绿，2026-11-28）；
> **2026-12-05 两段式降级重做 + 子对象生命周期契约**——此前「实测缺口」节的
> A–F 六类已全部关闭（clang++ oracle 对拍），语料 test77–test87 入册。

## 探针矩阵（tmp/exprobe/，手写 C → trirv_cc → 双 VM）

| 探针 | 验证面 | 结果 |
|---|---|---|
| P1 | throw→上浮→就地 catch（检查点协议） | ✓ 42 |
| P2 | 匹配失败多帧上浮 | ✓ 42 |
| P3 | 无抛出零异常路径不误触 | ✓ 42 |
| P4 | 嵌套 try 内层不匹配外层接住 | ✓ 20 |
| P5 | 循环内多次 throw/catch | ✓ 6 |

方案 A（setjmp/longjmp）未探即否决：其前提=寄存器级非局部跳转原语
（编译器内建或汇编），而方案 C 的前提（全局跨函数可见 / 提前 return /
ti 比较）全部已被 0.0.19/0.0.32 既有面覆盖——**无需探针即可判优**。
方案 B（表驱动 landing pad）复杂度不可控，否决。

## 定夺：方案 C = 检查点展开（check-point unwinding）

异常传播完全用**结构化 C**表达，零 goto/setjmp/表。核心状态：全局
`__ex_active`（1 ⇔ 有异常在飞）/ `__ex_obj` / `__ex_ti` / `__ex_sz` /
`__ex_buf[72]`。

```
throw v       →  __throw(v, ti)                      （设置全局 active/obj/ti）
throw obj     →  __throw_obj(&obj, sizeof(obj), ti)  （对象副本入 __ex_buf）
```

- **守卫区**（try 体 / catch 臂体内）：每条有效果的语句入口守卫
  `if (!__ex_active) { stmt }`——异常在飞时其后语句全部跳过，控制流「落」
  到 try 尾的分派。
- **函数级**（守卫区外）：每条可抛语句之后是传播检查点
  `if (__ex_active) { <活跃对象逆序析构> return; }`。
- **可抛点只有调用**（含 ctor/dtor、算子重载）。含调用的语句**两段式**：各调用
  按求值序逐个求入临时量（各带守卫）→ 提交语句（已无调用）在守卫下执行。
  抛出点之后没有任何副作用：后续实参/右操作数的调用、赋值、除零、解引用
  都不会发生。`&&`/`||`/`?:` 含调用时改写为条件语句；循环条件含调用时改写为
  `while (1) { 求条件入临时量; if (!c) break; 体 }`。
- **进入 handler**：快照被处理异常（int 值或类对象副本）并清 `__ex_active`——
  臂内是「正常执行」的新上下文；bare rethrow = 重新抛出快照。
- **RAII 构造标志**：守卫区内构造的对象带运行时标志 `int __raiiok_n_x = 0;`
  （**必须初始化**——构造抛出时标志从未被赋值；VM 上未初始化栈恰为 0 只是碰巧，
  宿主实测 test79 对半构造对象多调一次 `~D()`）；析构序列
  `if (flag) { X_dtor(&x); flag = 0; }`。构造调用与 `flag = 1` 分属两个守卫：
  构造自身抛出（守卫判定之后才置 `__ex_active`）时标志不置位。
- **terminate**：main 未捕获 = `return 134`；异常逃逸出析构体 = `exit(134)`。
  134 = 128 + SIGABRT，与 clang++/libc++abi 实测一致。

## 析构与展开（2026-12-05）

析构函数**在任何语境下都必须运行其函数体**——包括栈展开期间。入口守卫
`if (!__ex_active)` 会让展开路径上的析构体被整体跳过（test78 实证：基类
ctor 抛出后，已构造基类体内含调用的 `~A()` 根本不执行；此前探针未暴露是因为
旧探针的析构体不含调用，不触发守卫）。因此 EH TU 内析构恒为「包装器 + 体」：

```c
void T_dtor(struct T *this_) {
    int __nw = __ex_active;      /* 入口：暂存在飞状态 */
    __ex_active = 0;             /* 体按"无异常"执行（体内守卫/检查点照常） */
    T_dtor_body(this_);
    if (__ex_active) { exit(134); }   /* 异常逃逸出析构体 = terminate */
    __ex_active = __nw;          /* 恢复在飞状态 */
    M2_dtor(&this_->m2); M1_dtor(&this_->m1); B_dtor(...);   /* 逆序子对象 */
}
```

| 情形 | clang++ 实测 | 本实现 |
|---|---|---|
| 展开期析构，体正常完成 | 体执行，异常继续传播 | 同 |
| 展开期析构，体内再抛 | terminate（134） | 同（`exit(134)`） |
| 正常析构，体内抛出（即便外层有 try） | terminate（134），子对象不析构 | 同 |
| 体内 throw 被体内 try 捕获 | 正常 | 同 |

## 子对象生命周期契约（五条，2026-12-05 落地）

1. **规范化初始化清单在 sema 排序**：每个 ctor 一份全展开、已排序的步骤表
   （`ctor.init_plan`，步骤 = 基类 / 类类型成员 / 标量成员赋值）。顺序 =
   基类按类头基类列表序（多继承严格左→右，未写出补默认构造）→ 非静态成员按
   类内声明序（**忽略初始化列表书写序**）→ 构造体 `{...}` 为最后阶段。
   lower 只消费、不重排、不解析 ctor。用户 ctor 的子对象 ctor 无命中/歧义 =
   声明处 E0；类类型成员绑定目标类 ctor（取代此前 `this_->b = x` 的标量赋值）。
2. **构造异常展开三段边界**：只析构「已构造完成」的子对象，**绝不调用本类
   `~T()` 顶层函数体**。实现 = 局部进度计数 `int __init_stage = 0;` + 每完成一个
   非平凡子对象在独立守卫内递增 + 检查点处 `if (__init_stage >= N) dtor_N(...);`
   逆序台阶（与零 goto 检查点模型同构）；构造体拆为 `<T>_ctor_body`，体内
   `return;` = 正常完成。
3. **隐式特殊成员触发条件**：隐式默认 ctor 仅当类未声明任何用户 ctor（含拷贝
   ctor）才合成；任一基类/类类型成员无可用无参 ctor → 记 `deleted`、使用处
   E0（lower 不发射）。隐式非平凡析构：未声明 `~T()` 但至少一个直接基类/非静态
   成员有析构 → sema 合成空体 `DtorDecl`（对类做不动点），外部 RAII/delete/
   外层类统一调 `T_dtor`。
4. **成员数组与嵌套类成员**：`T arr[N]`（T 非平凡）构造按 `0..N-1` 循环调
   `T_ctor(&this_->arr[i])`、元素 i 抛出先逆序析构 `i-1..0`；析构 `N-1..0`
   逆序循环。**数组整体尚未支持**（前置缺口），本条为预留契约。
5. **py→c 对拍与自译守卫**：C 侧不依赖哈希遍历序生成子对象链，严格走
   `ClassInfo` 线性成员数组；新增节点挂编译单元 Arena；字符串/数字转换继续
   避开 `strtol`/`isxdigit` 等宿主 libc。降级 C 字节恒等（L2 自译 77 正例
   字节恒等 / 53 反例类码一致，trirv_cc 与 tri-tcc 双列一致）。

## 运行时（自含发射，无需独立 .trvo）

TU 含 throw/try 时发射序言（EH_FLAG 门控）：
```c
int __ex_active = 0;
int __ex_obj = 0;
int __ex_ti = 0;
int __ex_sz = 0;       /* 类异常对象字节数（int 异常=0） */
char __ex_buf[72];
void __throw(int v, int ti);
void __throw_obj(void *p, int sz, int ti);
void __ex_snap(char *d);     /* handler 入口快照 */
void exit(int code);         /* 析构包装器的 terminate 出口 */
```

## 版本映射

- 0.0.35 throw/catch 基础：throw int / try / catch(int e) 单 catch +
  语句守卫 + 循环条件增补 + 未捕获上浮（return 0/return;）+ 序言自含发射
- 0.0.36 多 catch / rethrow（`throw;`）/ catch(...) / 函数级上浮补全
- 0.0.37 RAII 栈展开：检查点 dtor 序列
- 0.0.38 异常×继承：catch 基类引用匹配派生 throw（typeinfo 链复用）
- 2026-12-05 两段式完备化：守卫区递归守卫、效果语句两段化、handler 入口快照、
  类异常右值 throw、`new` 任意表达式位 + ctor 抛出清理；子对象生命周期 +
  隐式特殊成员合成；析构包装器（展开期无条件运行 / 逃逸即 terminate）；
  自由函数前向声明；ctor/dtor 上浮 `return;`；RAII 构造标志初始化。

## 对拍基准（2026-12-05）

- **VM**：语料 130（正 77 / 反 53）；strict oracle L1–L5 未分类 0
  （L1 75 same / L2 70 same / L3 73 same / L4 44 agree / L5 75 same）。
- **宿主**：降级 C 在宿主 clang 上编译运行，独立于 VM 与 trirv_cc。本轮 4 个
  缺陷（展开期析构体被跳过、自由函数无前向声明 + void ctor `return 0;`、
  RAII 构造标志未初始化）中有 3 个由它首次暴露；现 73/77 与 clang++ 一致，
  2 条为宿主 ABI/EH 布局差异（`__ex_buf` 按宿主 int 宽度拷贝），1 条宿主
  malloc 声明冲突（`GEN_FAIL` 仅余 `test31_casts`）。

## 此前实测缺口（2026-12-05 第一档探针，已关闭）

第一档探针顺带实测出 30 例形态差异（clang++ `-std=c++17 -O0` 同源程序 exit
比对，trirv_cc 与 tri-tcc 两后端结果一致——错在前端降级）：

| 类 | 形态 | 根因 | 关闭方式 |
|---|---|---|---|
| A | catch 臂内 `return` 后，调用方还有 try | 臂退出才清 `__ex_active`，全局 active 带回调用方 | handler 入口快照并清全局态 |
| B | 臂内 `throw;` 之后的语句 | 臂体语句无守卫 | 守卫区含臂体，递归守卫 |
| C | try 体内嵌套语句里抛出 | 守卫只包顶层语句 | 守卫区递归 + 语句两段式 |
| D | try 体内 `return f();` 且 f 抛出 | return 在守卫内照常执行 | return 求值入临时量后再提交 |
| E | 未捕获的 `throw;` | 同 A | 同 A |
| F | Python 原型与 C 移植降级不一致 | 作用域拼接方式不同 | 统一语句帧模型，py==c 字节恒等 |
