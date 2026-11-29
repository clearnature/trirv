# 0.1.6 lower 移植实施计划（参考物驱动·分步推进）

> 2026-11-29 定稿。参考物 = `cpp/src/cpp_lower.py`（1137 行，本次已逐行通读）
> + `cpp/src/cpp_sema.py` 中 lower 消费的注记面（行号锚定）。
> 本文是 0.1.6 的执行清单：**逐函数直译，不重新设计；每步有差分验收；
> 每步结束即可推送、可中断**。计划目标不是一口气写完，而是让每个会话
> 只背一个可验收的小步。

---

## 0. 定调与关键勘误

1. **不是从零开发**：Python lower 1137 行是唯一参考物，C 侧逐函数对应，
   行号锚定见 §2。任何偏离必须记「修正实录」并给出实证。
2. **lower 的输入在 C 端尚缺 12 项**（本次规划期逐文件核实，证据见 §1）。
   `0.1.5 S2c` 声称的「check_expr 全分支」实况只覆盖 11 个节点种类，
   `ClassInfo.methods/ctors` 从未赋值——方法/ctor 查找、隐式 this、
   `chain_impl`、`is_abstract` 目前全部走空链。**不先补齐这些注记，
   lower 写出来也只能编译、产不出正确 C**——这正是此前 0.1.6 反复
   「骨架落地、产物不存在」的结构性原因。
3. **验收主武器 = 差分恒等**（L1）：每步先比 `tricpp` 产物 C vs
   `transpiler.py` 产物 C 的**逐字节**差异；字节恒等不可达时以双 VM
   exit 恒等兜底，并记录偏差。不做「冒烟通过」式声明（tools/audit_claims.sh
   的 `verify:` 行必须写实测数字）。
4. **分步推进**：P0–P9 十步，每步规模 ≤ 一个会话可完成、可推送的体量。
   步与步之间以语料子集为闸门，前一步不绿不进下一步。

---

## 1. 现状勘误表（C sema 缺口，lower 的输入面）

| # | 缺口 | 证据（file:line） | 对 lower 的影响 |
|---|---|---|---|
| G1 | `ClassInfo.methods` / `ClassInfo.ctors` 从未赋值 | 写入点不存在；读取点 `cpp_sema_find.c:19,97,154`、`cpp_sema_stmt.c:39`、`cpp_sema_expr.c:258,281` | 方法/ctor 查找、隐式 this、`chain_impl`、`is_abstract` 全部空链；`lower_methods/lower_ctors` 无方法可发射 |
| G2 | `sema_find_free_func` 是空桩 | `cpp_sema_find.c:128-147`（空循环 + `(void)nargs; return hit;`） | 自由函数调用一律「无重载」；`lower_free_func` 的调用点不可达 |
| G3 | `sema_check_all` 只有声明没有定义 | 声明 `cpp_sema.h:73`；全目录无定义 | 没有「build→check→mat→产出」的总编排；tricpp 无法走完整前端 |
| G4 | `check_expr` 无 `NK_NAMEDCAST` 分支 | `cpp_sema_expr.c:131-397` 的 case 表；`default: sema_error("未知表达式")` | static/reinterpret/dynamic_cast 全不可用；`dc_kind` 注记缺失（Python `cpp_sema.py:1527-1580`） |
| G5 | 用户 `operator=` / 二元算子重载解析缺失 | `cpp_sema_expr.c:354-369`（ASSIGN 无 `e->call`）；`cpp_sema_expr.c:370-386`（BIN 注释「S3 完整」） | test16/17/18/23/29/30 的对象运算不可降级（Python `cpp_sema.py:1492-1512, 1587-1612`） |
| G6 | 默认实参补全是死代码（造了占位节点又丢弃） | `cpp_sema_expr.c:239-246` | 少实参调用无法补全 → lower 产物形参/实参数量不符，C 编译失败 |
| G7 | `check_args` 把 bind 写进 `f2`，`bind` 字段闲置 | `cpp_sema_expr.c:112-127`；字段定义 `cpp_ast.h:70` | `f2` 同时被 up_base / CopyInit.user_copy / DeleteStmt.op_delete 复用，注解互相覆盖；lower 读错 |
| G8 | 物化通道 `_mat_*` / `s.hoists` 完全缺失 | 全目录无 `__tmp` / hoists 生成；Python `cpp_sema.py:1766-1898` 为参考 | `hoist_pre` 四通道（const T& 临时/显式构造/调用结果对象/vtbl 指针）无输入；T 为对象/引用的表达式无法降级 |
| G9 | `fn_dtors` 只 push 不落节点；无 `main_dtors` | push `cpp_sema_find.c:168-174`；保存点不存在；`Sema` 无 main_dtors 字段 | RAII 函数尾/return 前逆序 dtor 不可发射（Python `cpp_sema.py:975-1020`） |
| G10 | `sema_check_defaults` 是空桩 | `cpp_sema_find.c:162-166` | 后缀规则/常量表达式限制不生效（test11/46b 边界漂移） |
| G11 | 类模板实例化完全缺失（S3 只移植了函数模板） | `cpp_sema_tmpl2.c:158` 仅 func 实例；无 `cls_insts`/`decls_list` 使用 | test41/42/45 不可用（Python `cpp_sema.py:148-395`：`_instantiate_spec/_tflat/_instantiate_class/_subst_class/_fill_class_info/_check_class_body`） |
| G12 | tricpp 无 `input.cpp output.c` 主形态；`cpp_lower.c` 存在静态缓冲别名缺陷 | `tricpp.c:90-93` 只打印 usage；`cpp_lower.c:49-65,96-160` 静态 buf 嵌套调用互相覆盖；`cpp_lower.c:224-231` 原样输出 `try/catch` 关键字 | 无转译能力；表达式嵌套一写就错 |

> 结论：P0/P1 是「补 lower 的输入」，P2 起才是 lower 本体。
> G11 放到 P8（模板步）与 lower 模板面一起做，避免过早拖长前段。

---

## 2. 参考物台账

### 2.1 Python lower 函数 → C 目标映射（行号=当前 HEAD 的 cpp_lower.py）

| Python 函数 | 行号 | 职责 | C 目标文件·函数 | 步 |
|---|---|---|---|---|
| `has_call` | 27-41 | 调用检测（两步发射判定） | emit·`l_has_call` | P2 |
| `obj_param_as_ref` | 44-47 | 对象值参→指针形 | emit·`l_obj_as_ref` | P2 |
| `flat` | 50-52 | `::`→`_` | emit·`l_flat` | P2 |
| `type_c` | 55-61 | 值类型→C 形（含 const/ptr） | emit·`l_type_c` | P2 |
| `decl_class` | 64-84 | class→struct（嵌套子对象布局） | tu·`l_decl_class` | P2 |
| `lower_tu` | 90-219 | TU 装配（structs/vtbl/TI/globals/funcs/main/DC+CM） | tu·`l_tu` | P2 起逐步 |
| `_alloc_expr` | 223-228 | new 分配形态（op new/malloc） | meta·`l_alloc_expr` | P4 |
| `_eh_ret` | 231-238 | 函数级上浮返回（含 so_far dtor） | stmt·`l_eh_ret` | P7（P4 只用 dtor 段） |
| `aug_try_body` | 241-245 | try 体循环条件增补 | stmt·`l_aug_try_body` | P7 |
| `_aug_stmt` | 248-263 | 增补递归 | stmt·`l_aug_stmt` | P7 |
| `_ctor_is_copy` | 266-272 | 拷贝 ctor 判定 | meta·`l_ctor_is_copy` | P4 |
| `lower_ctors` | 275-358 | ctor 发射（base_ctor/成员 init/vset/用户体） | tu·`l_ctors` | P2 基础→P4 全→P5 vset→P9 MI |
| `lower_free_func` | 361-374 | 自由函数（含原型直出） | tu·`l_free_func` | P2 |
| `_lower_is_ancestor` | 383-389 | 祖先判定 | meta·`l_is_ancestor` | P5/P6 |
| `_root_of` | 392-402 | 虚根上溯（环防御） | meta·`l_root_of` | P5 |
| `find_slot_decl` | 405-420 | 槽声明（纯虚签名） | meta·`l_slot_decl` | P5 |
| `_slot_impl_owner` | 423-441 | 槽 impl DFS（多基） | meta·`l_slot_impl_owner` | P5 |
| `_slot_impl_owner_info` | 444-455 | 上者内层 | meta·`l_slot_impl_owner_info` | P5 |
| `lower_thunks` | 458-488 | 位 i>0 thunk | tu·`l_thunks` | P5/P9 |
| `find_slot_impl` | 491-507 | 槽 impl（位 0 链） | meta·`l_slot_impl` | P5 |
| `lower_dtor` | 510-517 | 析构函数发射 | tu·`l_dtor` | P4 |
| `lower_methods` | 521-556 | 方法/静态方法/分配器 | tu·`l_methods` | P2 基础→P5 const/special |
| `render_ret` | 559-562 | 返回类型（ref→ptr） | emit·`l_render_ret` | P2 |
| `decl_param` | 565-568 | 形参（ref→ptr） | emit·`l_decl_param` | P2 |
| `stmts` / `stmt` | 572-578 | 语句串（hoist 前缀+主体） | stmt·`l_stmts`/`l_stmt` | P2 基础→P4 全 |
| `hoist_pre` | 581-619 | 物化四通道前缀 | stmt·`l_hoist_pre` | P2 框架→P4 全 |
| `_stmt` | 622-808 | 语句全分支 | stmt·`l_stmt1` | P2 子集→P4/P7 全 |
| `ret_stmt` | 811-822 | return（引用返回取址/转发） | stmt·`l_ret_stmt` | P2→P4 dtor |
| `expr` | 826-909 | 表达式全分支 | expr·`l_expr` | P2 子集→P3 全→P6 cast→P9 up_base |
| `this_member` | 912-917 | 裸成员（跨类 cast） | call·`l_this_member` | P3 |
| `this_recv` | 920-933 | this 接收者（多基偏移） | call·`l_this_recv` | P3/P9 |
| `member_obj` | 936-953 | 成员接收者形态 | call·`l_member_obj` | P3 |
| `form_is_ptr` | 956-966 | 接收者指针形态判定 | call·`l_form_is_ptr` | P3 |
| `call` | 969-1104 | 虚/静态/自由调用与 bind 实参 | call·`l_call` | P3→P5 虚→P9 MI |
| `recv_expr` | 1107-1126 | 接收者表达式 | call·`l_recv_expr` | P3 |
| `lower_main` | 1130-1137 | main 体+尾 dtor | tu·`l_main` | P2→P4 dtor |

### 2.2 lower 消费的 sema 注记（Python 落点 → C 现状 → 归属步）

| 注记 | Python 落点 | lower 消费点（Python 行） | C 现状 | 步 |
|---|---|---|---|---|
| `ClassInfo.methods/ctors` | `build_classes` 397-782 | `lower_methods/ctors/find_slot_*` | ❌ G1 | P0 |
| 方法解析/重载查找 | `find_method_owner` 等 | `call` 969-1104 | ❌ 空链（G1） | P0 |
| 自由函数查找 | `build_funcs` 784-861 | `call` 1069-1082 | ❌ G2 | P0 |
| `e.sty`（表达式类型） | `check_expr` 各分支 | `expr` 全篇（C 用 `sty`） | ✅ | — |
| `e.lval` | 同上 | `hoist_pre`/`member_obj` | ✅ | — |
| `ref_kind/owner`（Id/Member） | Id/Member 分支 | `expr` 831-851 | ✅（Member.static 有，Id 待查） | P3 核对 |
| `bind`（实参绑定五态） | `check_args` 1614-1645 | `call` 1020-1027 | ⚠ 写 f2（G7） | P0 |
| `sig/sig_owner` | METHODCALL 等 | `call` | ✅（G1 修后可用） | P0 |
| `recv_base` | METHODCALL 分支 | `call` 1085-1091 | ✅ | P3/P9 |
| `up_base` | `_note_upcast` 674-690 | `expr` Un& 901-905 | ⚠ 复用 f2（G7） | P0/P9 |
| `dc_kind` | 1536-1542 | NamedCast 853-873 | ❌ G4 | P0/P6 |
| `conv`（转换 ctor） | CopyInit 分支 | `_stmt` CopyInit 632 | ✅（s.conv） | P4 |
| `user_copy` | CopyInit 分支 | `_stmt` 635 | ✅（s.f2） | P4 |
| `dtor_key/op_delete` | DeleteStmt 分支 | `_stmt` 771-782 | ✅（s2/f2） | P4 |
| `throw_cls` | Throw 分支 | `_stmt` 687-697 | ✅ | P7 |
| `ti_kind/ti_class` | typeid 四态 | `expr` 878-884 | ✅（0/1 编码） | P6 |
| `fn_dtors`（函数级） | `check` 977-1021 | `lower_free_func/lower_methods` | ❌ G9 | P0 |
| `main_dtors` | `check` 1016-1021 | `lower_main` | ❌ G9 | P0/P4 |
| `hoists`（物化清单） | `_mat_*` 1766-1898 | `hoist_pre` 581-619 | ❌ G8 | P1 |
| `defaults` 补全后的 args | `check_expr` 多处 append | `expr/call` 直接遍历 args | ❌ G6 | P0 |
| 模板实例（类/函数） | `_instantiate_*` 148-211 | `lower_tu` 遍历 decls/funcs | ⚠ 仅函数模板（G11） | P8 |

### 2.3 C 端已就绪资产（可直接复用）

- `cpp_types.{h,c}`：CType ADT + 构造不变式（7 项自检）。
- `cpp_lexer.c` 89/89、`cpp_ast.*` + parser 六文件 75/75（差分恒等）。
- `cpp_mangle.{h,c}`：`mangle_method(cls, Node*)` / `mangle_function(Node*)`。
- `cpp_sema_build.c`：Phase A/B 已可用；Phase C 需补 methods/ctors（P0）。
- `cpp_sema_find.c`：多基 DFS 主体已在，只缺数据源。
- `cpp_sema_stmt.c` / `cpp_sema_expr.c`：分支骨架已在，按 §1 补缺。
- `cpp_sema_canon.c`：canon 三函数。
- `cpp_sema_tmpl2.c`：函数模板实例化（类模板 P8 补）。

---

## 3. 架构设计

### 3.1 文件切分（沿用 cpp/c ≤300 行/文件纪律）

| 文件 | 内容 | 预算 |
|---|---|---|
| `cpp_lower.h` | 公共 API（`lower_tu_run`）+ `LowerCtx`/`FnState` + 跨文件函数声明 | ~90 |
| `cpp_lower_emit.c` | arena、StringBuf、`emit/emitf`、`l_flat/l_type_c/l_render_ret/l_decl_param/l_has_call/l_obj_as_ref` | ~180 |
| `cpp_lower_meta.c` | `l_root_of/l_is_ancestor/l_slot_decl/l_slot_impl*/l_slot_impl_owner*/l_alloc_expr/l_ctor_is_copy` + DC/CM 注册表 + 类序 DFS | ~260 |
| `cpp_lower_expr.c` | `l_expr`（Num/StrLit/Id/This/Member/NamedCast/Assign/Bin/Un/New 断言/FreeCall typeid） | ~270 |
| `cpp_lower_call.c` | `l_call/l_recv_expr/l_member_obj/l_form_is_ptr/l_this_member/l_this_recv` | ~260 |
| `cpp_lower_stmt.c` | `l_stmts/l_stmt/l_stmt1/l_hoist_pre/l_ret_stmt/l_eh_ret/l_aug_*` | ~300 |
| `cpp_lower_tu.c` | `l_decl_class/l_tu/l_methods/l_ctors/l_dtor/l_free_func/l_thunks/l_main` + 装配 | ~300 |
| `tricpp.c`（扩） | `input.cpp output.c` 主形态；`selftest-check` / `selftest-hoists` 差分入口 | ~120 |

> 若 `cpp_lower_tu.c` 超 300 行，把 `l_ctors/l_dtor` 拆到 `cpp_lower_ctor.c`。

### 3.2 内存与字符串模型（修 G12 静态缓冲缺陷）

- **arena 分配器**（`lo_alloc/lo_strdup/lo_printf`）：单 TU、进程级释放；
  `l_expr/l_stmt` 一律返回 `char *`（arena 持有），**禁止 static 缓冲**。
  当前 `cpp_lower.c` 的 `static char buf[4096]` 在 `snprintf(fmt, ..., l_expr(a),
  l_expr(b))` 两个实参上会互相覆盖——必须整体替换，不修补。
- **StringBuf**（`sb_init/sb_add/sb_addf/sb_str`）复刻 Python `" ".join(...)`
  的合成语义：`l_stmts` 逐句 append 空格分隔。
- 所有格式化输出最终进 `l_tu` 的四个 StringBuf（structs/globals/funcs/main），
  再按 `cpp_emit.py:5-10` 规则装配：`"\n\n".join(structs+globals+funcs) +
  ("\n\n"+main) + "\n"`。

### 3.3 上下文（Python scope 元键的 C 映射）

Python lower 的 scope 是「名字→Type + 元键」的 dict；C 拆成：

```c
typedef struct FnState {          /* 跨 catch 浅拷贝共享（Python list 语义） */
    Node *fn_dtors;               /* 函数级 RAII 清单（sema P0 落节点） */
    Node *dtors_so_far;           /* 语句走查中已构造对象（push-front=逆序） */
    int tmpn;                     /* __tmpN 计数器（P1 在 sema；此处备用） */
} FnState;

typedef struct LowerCtx {
    Scope *sc;                    /* 名字→CType（复用 sema_sc_find） */
    const char *cls;              /* __cls__ */
    int is_const;                 /* __const__ */
    int ret_void;                 /* __ret_void__ */
    int terminate;                /* __terminate__（main） */
    int eh_suppress;              /* catch 体内停用检查点 */
    int tryd;                     /* TRYD（try 嵌套深度） */
    const char *recv_owner;       /* __recv_owner__ */
    Node *method;                 /* __method__ */
    FnState *fs;                  /* 共享可变段（浅拷贝只复制指针） */
} LowerCtx;
```

- 元键对照：`__cls__→cls`、`__const__→is_const`、`__ret_void__→ret_void`、
  `__terminate__→terminate`、`__eh_suppress__→eh_suppress`、`TRYD→tryd`、
  `__recv_owner__→recv_owner`、`__method__→method`、`__fn_dtors__→fs->fn_dtors`、
  `__dtors_so_far__→fs->dtors_so_far`。
- **浅拷贝语义**：Python `csc = dict(scope)` 复制键但共享 list 对象；C 用
  `LowerCtx csc = *ctx;` 复制标量 + 共享 `fs` 指针，语义等价（风险 R4）。

### 3.4 AST / Sema 字段扩展（P0 一次做完）

```c
/* cpp_ast.h Node 追加 */
Node *hoists;   /* P1：物化清单链（NK_INIT: s=临时名, a=源表达式） */
int   dc_kind;  /* P0：0=非动态 1=up/same 2=down */
int   up_base;  /* P0：上转型子对象序（0=无；迁移自 f2，解除复用碰撞） */

/* cpp_sema.h Sema 追加 */
Node *main_dtors;   /* P0：main 的 RAII 清单 */
int   tmpn;         /* P1：__tmpN 计数 */
```

`bind` 统一写 `Node.bind`（BIND_*），停用 `f2` 编码（G7）；
`up_base` 统一写 `Node.up_base`（G7）；`f2` 回归为各节点私有语义
（CopyInit.user_copy / DeleteStmt.op_delete / MethodCall.static 标记）。

### 3.5 全局量（单 TU 约定）

Python 的 `CLASSES_META[0]`→`GS`（已有）；`DC_HELPERS[0]`/`CM_HELPERS[0]`/
`DC_SEQ[0]` 改为 `cpp_lower_meta.c` 文件级静态（`l_dc_reg`/`l_cm_reg`/
`l_dc_seq`），由 `l_tu` 在开始时清零、结束时 flush（对应 Python
`lower_tu` 90-94 与 209-217 的注册/flush 时序）。

### 3.6 tricpp 主形态

```
tricpp input.cpp output.c     # 成功=0，前端错误=2（stderr 诊断码恒等）
tricpp selftest-check f.cpp   # 新增：check 全通 + 注解 TSV dump（P0）
tricpp selftest-hoists f.cpp  # 新增：hoists dump（P1）
```

主形态流水线：`cpp_parse_tu → sema_check_all → lower_tu_run → 写文件`。
错误路径沿用 `sema_error/parse_err`（exit 2），lower 内部只有断言/不变式
违反（abort），不产出用户级诊断（与 Python lower 的 AssertionError 对应）。

### 3.7 直译约定（Python→C 映射，写码前先背下来）

| Python | C |
|---|---|
| `e.ty`（sema 解析后） | `e->sty` |
| 声明处 `ty`（ret/params/VarDecl/NamedCast 目标） | `->ty` |
| `e.args` | `->items` 链 |
| `meth.name` | `->s` |
| `hasattr(e,'obj')`（调用形态） | `e->k == NK_METHODCALL` |
| `is_virtual/is_static/is_const/is_special` | `f1 & F_VIRTUAL/F_STATIC/F_CONST`；special=`f2==1 && s2` |
| `if x is not None: run`（列表推导） | 链式 for 遍历（空链自然零次） |
| `raise AssertionError`（lower 内部不变式） | `fprintf(stderr)+abort()`（`l_bug`） |
| `" ".join(parts)` | `sb` 追加空格 |

---

## 4. 分步计划（P0–P9）

> 每步 DoD 统一为：① 代码编译干净（`-Wall` 无新告警）；② 本步语料
> `tools/lower_diff.sh` 字节恒等或 `gate_diff` exit 恒等（写明数字）；
> ③ 全量门禁不回归；④ commit `verify:` 行写实测数字；⑤ 推送。
> 「通过」只以命令输出为准，不接受自述。

### P0（S2d）sema 注记补齐 A —— lower 的输入（~450 行）

参考：`cpp_sema.py` 的 `check` 928-1022、`build_classes` 397-782、
`build_funcs` 784-861、NamedCast 1527-1580、operator= 1492-1510、
`resolve_binop` 1587-1612、`check_args` 1614-1645、`check_defaults`
1916-1948、`rewrite_implicit_this` 1692-1764。

改动：
1. `phase_c` 补 `ci->methods`（NK_METHOD 链，声明序）与 `ci->ctors`
   （NK_CTOR 链，已核实 parser 的 `p_ctordef` 产 NK_CTOR，不与 methods
   混链），**指向原 AST 节点**（不拷贝）。
2. `sema_find_free_func` 实体化：扫描 `S->nfuncs` 数组，按 `name`/`s2`
   （ns）与实参数量（含默认后缀）匹配；修 `S->funcs[0]` 误当链的形态。
3. `sema_check_all` 定义：build_classes → build_funcs → build_templates →
   gscope/gdecls/sdefs 校验 → 每类 rewrite_implicit_this → ctor inits/
   bodies → methods（fn_dtors 保存到方法节点）→ dtor → free funcs（保存）→
   main（保存 `S->main_dtors`）→ mat（P1 接上）。
4. `check_expr` 补 `NK_NAMEDCAST`（static/reinterpret/dynamic 三型检查 +
   `dc_kind`/`up_base` 注记）。
5. ASSIGN 补用户 `operator=`（构造 MethodCall 存 `e->call`，Python
   1492-1510 逐行）；BIN 补 `resolve_binop`（成员 1 参→自由 2 参，存
   `e->call`）。
6. 默认实参补全：METHODCALL/NEW/CTORSTMT/FREECALL/typeid 各调用点按
   Python 行 766/852/1061/1326/1344/1353/1403/1436/1479 逐一补 append；
   `sema_check_defaults` 实体化（后缀规则 + 常量表达式 + 非 const 引用
   形参拒绝 + 对象形参拒绝）。
7. `check_args` 改写 `a->bind`（BIND_REF/ADDR/DEREF/VALUE/MAT）；
   `sema_note_upcast` 改写 `rhs->up_base`。
8. Node/Sema 字段扩展（§3.4）。
9. `tricpp selftest-check`：跑 `sema_check_all` + 注解 TSV dump。
10. 新增 `tests/_sema_dump.py`（Python 侧同格式 dump）+
    `tests/trirv_cpp_cport_sema.py`（差分套件）。

验收：
- 46 正例语料 `selftest-check` 全过；28 反例在 stderr 给出与 Python
  同类别码（E0/N8/K1/K2/K3/R1）。
- 10 个代表语料（01/04/07/16/17/19/24/29/36/41）注解 dump 与 Python 恒等。
- 已注册套件全绿；提交推送。

中断点：本步完成即可推送，不影响既有门禁（新增字段默认 0）。

### P1（S2e）物化通道 `_mat_*`（~160 行）——✅ 已交付（2026-11-29）

参考：`cpp_sema.py:1766-1898`（`_mat_body/_mat_stmt/_mat_expr`，逐行直译）。

改动：`Sema->_mat_body/_stmt/_expr`；`Node.hoists` 链（NK_INIT:
`s=__tmpN`, `a=源表达式`）；在 `sema_check_all` 末尾对 ctor/method/dtor/
free func/main 的体全量走一遍（Python 1006-1022 顺序）；`selftest-hoists`
dump + `tests/_sema_dump.py` 扩展。

必测五形态（Python 行号对照）：
- 引用局部右值初始化 → 物化（1814-1822）
- Return 的显式构造临时（1831-1837）
- New 类值形参 mat（1846-1854）
- 调用接收者右值物化（1855-1865）
- 实参 bind=mat → 物化 + 改 bind=addr（1872-1879）

验收：上述语料 hoists dump 恒等（`__tmpN` 序号与顺序一致）；
`test02/10/17/18/23` 的 hoist 段字节恒等留给 P4 验证。

**P1 实测**：sema 注记差分在“双侧启用物化”下 43 PASS / 0 DIFF
（hoists 名/次序/改写后 AST 全量比对）；ASAN 74 语料 0 崩溃。

### P2（S4a）lower 基座 + 主形态 + 骨架（~330 行）——✅ 已交付（2026-11-29）

参考：`cpp_lower.py` 27-268（emit/类型/decl_class/lower_tu 骨架/
lower_methods 基础/lower_free_func/lower_main）、572-620（stmts/stmt/
hoist_pre 框架）、622-670（VarDecl 基础）、826-909（expr 叶子/Bin/Un）。

改动：`cpp_lower.h/emit/meta(最小)/expr(子集)/stmt(子集)/tu` + tricpp
主形态。语句先支持：VarDecl（非 ref/ptr/new）、ExprStmt、Return、If、
While、For、Block；表达式先支持：Num/StrLit/Id（var）/This/Member/Bin/
Un/Assign（内置）、FreeCall（含原型）、MethodCall（静态非虚、单/多参）。
`l_methods` 直接按参考发射 `this_`/`const struct X *this_`/静态无 this；
`l_ctors/l_free_func/l_main` 出签名+体骨架。

验收（字节恒等）：`test01 test06 test11 test13 test14 test21 test48`。
若某语料需要 P3/P4 特性则移出本步，**不允许改参考实现迁就**。

**P2 实测**：7/7 语料**逐字节恒等**（tools/lower_diff.sh 7 PASS/0 FAIL）；
ASAN 转译 7/7 无内存错误且产物与原型一致；门禁 79 套全绿。
交付面：arena/emit 基座（cpp_lower_emit.c）、类序/拷贝 ctor（meta）、
expr/call 非虚路径、stmt 子集+hoist_pre 四通道、TU 装配（struct+TI/
tiid+globals/sdefs+methods/ctors/dtor/free/main）、tricpp input.cpp
output.c 主形态。未覆盖命中即 l_bug（P5 虚表/P7 EH/P8 模板），不静默错编。

### P3（S4b）表达式/调用/接收者全分支（~420 行）——✅ P2 基座已覆盖（2026-11-29）

参考：`cpp_lower.py` 826-909（expr 全量）、912-966（this_member/
this_recv/member_obj/form_is_ptr）、969-1104（call 非虚路径）、1107-1126
（recv_expr）、565-568（decl_param）。

内容：ref/ptr 局部与形参通道（`obj_param_as_ref`）、Id 四态
（var/member/static/class）、Member 的 `.`/`->` 与跨类 const cast、
Assign 的 `e->call` 直发、Bin/Un 的 `e->call`、bind 五态实参发射
（addr/`&(...)`、ref 转发、deref 值形、value）、引用返回的 `&(...)` 与
`*(...)` 自动解引用、静态方法无 receiver、自由函数调用。

验收：`test04 test05 test07 test12 test16 test20 test22` 字节恒等。

**P3 实测**：7/7 字节恒等——P2 基座已把 ref/ptr 通道、bind 五态、
静态/成员/自由调用、跨类 cast 一并实现，P3 无需新增代码（复跑为证）。

### P4（S4c）语句全分支 + 生命周期（~420 行）——✅ 已交付（2026-11-29）

参考：`cpp_lower.py` 581-619（hoist_pre 四通道全量）、622-808（CopyInit/
CtorStmt/DeleteStmt/ExprStmt/Return/If/While/For/Block 全量；Throw/Try
留 P7）、811-822（ret_stmt）、223-228（_alloc_expr）、266-272/275-358 的
ctor 部分、510-517（lower_dtor）、1130-1137（lower_main 尾 dtor）。

内容：hoist_pre 四通道（const T& 临时 / 显式构造栈物化 / 调用结果对象 /
vtbl 指针提升）；CopyInit 三形态（零拷贝 elision / conv 转换 / user_copy /
两步赋值）；VarDecl 的 ref 绑定、TPtr 完整渲染、`T* p = new` 两步；
CtorStmt 两步 + RAII 登记 + EH 检查点（无 EH 门控时为空）；DeleteStmt
（dtor/op_delete/free）；`fs->dtors_so_far` 在 Return/函数尾逆序发射。

验收：`test02 test08b test10 test15 test17 test18 test19 test23 test30`
字节恒等。

**P4 实测**：上述语料 + test29_copy **10/10 字节恒等**；全量正例
**28/46** 字节恒等（余=P5 虚分派 24/27/44、P6 RTTI 31c/32/33、
P7 EH 35/36/36c/37/38/47e、P8 模板 39/40/41/42/45、P9 多基 43）。
交付：l_alloc_expr（op new 接管）、hoist New 物化、`T* p = new`
两步、CopyInit 四形态（elision/conv/user_copy/两步赋值）、Delete
（dtor+op_delete/free）、VarDecl 先登记 scope（Python 顺序）。

### P5（S4d）虚分派 + vtable/TI/thunk（~350 行）——✅ 已交付（2026-11-29）

参考：`cpp_lower.py` 90-219（vtbl_c/TI/tiid 段 118-158、ctor vset
292-342、thunk 装配 195-196）、392-507（根/槽/impl 族）、458-488
（lower_thunks）、521-556（const 方法 this）、969-1104 的虚路径
（971-1053）。

内容：`struct X_v` 与表实例、`__ti`/`X_ti`/`X_tiid` 发射、ctor vset
（虚根自身/每基子对象/本类新槽）、thunk（位 i>0）、虚调用拆链
`(*(struct Root_v **)recv)->slot(...)`、根判定（持槽名的虚根）、
接收者静态类型根≠槽根的 `&recv.__base{i}` 调整（位 0 恒等）。

验收：`test03 test09 test24 test27 test28 test29` 字节恒等。

**P5 实测**：24/27/03/28 先行 4/4；全量推进至 **30/46** 字节恒等。

### P6（S4e）RTTI：typeid + 三 cast（~180 行）——✅ 已交付（2026-11-29）

参考：`cpp_lower.py` 852-884（NamedCast 的 dynamic 路径/typeid）、
209-217（DC/CM helper flush）、383-389/392-402（祖先/根）。

内容：`dc_kind` 发射（up/same 直 cast；down `__dc_N` helper + `__vtbl->__ti`
比较）、typeid static/dyn 两态、`__dc_N/__cm_N` helper 注册与后置 flush。

验收：`test31 test31c test32 test33` 字节恒等。

**P6 实测**：4/4 字节恒等；全量 31→33/46（helpers 发射序=funcs 段
main 前；dc_kind up/down、typeid static/dyn 四态全对齐）。

### P7（S4f）异常：throw/try/catch/上浮/RAII 检查点（~300 行）——✅ 已交付（2026-11-29）

参考：`cpp_lower.py` 231-263（_eh_ret/aug_try_body/_aug_stmt）、
682-770（Throw/Try 全量）、783-788（ExprStmt 检查点）、167-180
（EH prologue 发射）。

内容：`__ex_active/__ex_obj/__ex_ti/__ex_rth/__ex_buf/__throw/__throw_obj`
prologue；throw 三分型（类对象/bare rethrow/标量）；try 体语句守卫
`if (!__ex_active)` 与声明提升；catch 臂 int/char/类引用 + `__cm_N`
匹配 helper + catch(...) + rethrow 清位；函数级上浮检查点；main
未匹配 terminate 134；`TRYD` 嵌套语义。

验收：`test35 test36 test36c test37 test38 test47e` 字节恒等。

**P7 实测**：6/6 字节恒等（含 CM 聚合/helpers 顺序/try 体间距/
main 尾 dtor 的 bug-for-bug 对齐——参考实现 lower_main 收 None）。

### P8（S4g）模板：类模板 sema 移植 + lower 模板面（~500 行）——✅ 已交付（2026-11-29）

参考：`cpp_sema.py` 97-395（resolve_class_name 惰性钩子/_instantiate_spec/
_tflat/_instantiate_class/_subst_class/_fill_class_info/_check_class_body）、
`cpp_lower.py` 95-101（mname 赋值）、lower_tu 对实例 decls 的自然遍历。

内容：类模板实例化全套（deepcopy/subst/外联并入/ClassInfo 复刻/体重
check/decls_list 注入）；`_tflat` 反解；全特化；默认模板参数校验；
lower 侧确认实例类的 mname/mangling 与函数模板实例发射顺序。

验收：`test39 test40 test41 test42` 字节恒等（含 41b/42b 拒绝对齐）。

**P8 实测**：4/4 字节恒等。类模板惰性实例化全套落地
（cpp_sema_clinst.c + cpp_sema_clcheck.c：tflat/平化反解/默认模板
参数/全特化/外联并入/Phase C 复刻/体重 check/decls 注入）；函数模板
实例改由 S->funcs 发射。修 **ast_deep_copy c 槽链截断**（ctor 多
init 只剩首项）与 **decls 空头注入**（S->decls_list 赋值不回写 tu->a）。

### P9（S4h）多继承全量 + 集成 + 全量门禁（~250 行 + 收口）——✅ 已交付（2026-11-29）

参考：`cpp_lower.py` 275-358（多基 init/vset 位 i>0）、1001-1048
（虚路径接收者调整）、1085-1091（非虚 recv_base）、920-933（this_recv
偏移）、90-219（vtbl 位 i>0 表 + thunk）。

内容：补齐多基 ctor init（`&this_->__base{i}`）、per-base vtable 位 i>0、
thunk 全形态、非虚 recv_base、虚路径接收者根差调整、`up_base` 发射；
`test43b/44b` 拒绝路径对齐。

验收（0.1.6 收口）：

**P9 实测（全部达成）**：
- `tools/lower_diff.sh`：**46/46 正例逐字节恒等**（28 反例=SKIP）
- `tools/gate_diff.sh`：**46 PASS / 0 FAIL / 28 SKIP**（双 VM exit）
- `tests/trirv_cpp_cport_e2e.py`：**46 PASS / 0 FAIL / 28 SKIP**
- ASAN 全量转译 46/46：0 内存错误且产物与原型恒等
- gate_diff/e2e 补 libc trvo 链接面（new/delete 11 语料；两侧同面）
- 新增 trirv_cpp_cport_lower.py 套件（字节恒等入册门禁）

原始验收条目：
- `tools/lower_diff.sh`：**46/46 正例字节恒等**。
- `tools/gate_diff.sh`：74/74 全语料双 VM exit 恒等（28 拒绝=双 SKIP）。
- `tests/trirv_cpp_cport_e2e.py`：74 SKIP → 全 PASS（双管线）。
- `tests/trirv_cpp_audit.py` / `tools/audit_probe.py` 复跑：崩溃 0/挂死 0。
- 门禁全绿（当前 78 套 + 新增 sema/lower 差分套件）。
- ARCHITECTURE §十 行更新 + 推送。

---

## 5. 验收工具与门禁改动

1. **新增 `tools/lower_diff.sh`**：逐语料跑 `transpiler.py` 与
   `tricpp`，`diff` 两份 C 源；输出 `N byte-identical / M diff / K skip`。
   支持子集参数：`tools/lower_diff.sh test01 test06 ...`；无参数=46 正例全量。
   差异时落 `tmp/lower_diff/<tag>.py.c`、`.c.c`、`.diff`（仓库 tmp/ 纪律）。
2. **`tools/gate_diff.sh` 增 `--only tag,...`**：本步语料子集跑双 VM
   exit；全量形态不变。
3. **新增 `tests/_sema_dump.py`**（Python 注解 dump）+
   **`tests/trirv_cpp_cport_sema.py`**（dump 差分，P0 起入册）。
4. **新增 `tests/trirv_cpp_cport_lower.py`**：调 lower_diff 核心逻辑，
   P9 起入册门禁（46 正例字节恒等契约）。
5. **纪律**：提交信息含 `verify:` 实测行（如 `verify: lower_diff 7/7
   byte-identical; gate 78 suites green`）；`tools/audit_claims.sh`
   在提交前对账；任何一步不许写「骨架已落地」类无产物声明。

## 6. 风险表

| # | 风险 | 对策 |
|---|---|---|
| R1 | 静态缓冲别名（当前 cpp_lower.c 已病） | P2 起全部 `char*`+arena，禁 static 缓冲；审查 grep `static char` |
| R2 | `f2` 多语义复用（bind/up_base/user_copy/op_delete） | P0 迁移到 `bind`/`up_base` 专用字段 |
| R3 | Python list 追加 vs C 链尾插顺序 | 统一 push-front + 发射时不再反转（dtor 链）；L9 幂等尾插 |
| R4 | Python `dict(scope)` 浅拷贝共享 list | `LowerCtx` 标量值拷贝 + `FnState*` 共享指针 |
| R5 | `TRYD` 全局 vs 递归上下文 | 放 `LowerCtx.tryd`，catch 体发射时用减后值（Python 706-726 顺序） |
| R6 | hoists 后序顺序（内层先入=依赖序） | P1 dump 逐语句对齐 `__tmpN` 序号；P4 字节恒等复核 |
| R7 | 方法/ctor 链与 ClassDecl.items 双源 | Phase C 链直接指向原节点；lower 只用 ClassInfo 链 |
| R8 | 模板实例注入 decls 的时序（lower 前可见） | `_instantiate_class` 同步 append 到 `S->decls_list`（Python 160/210 语义） |
| R9 | trirv_cc 方言限制（链式箭头/初始化列表/const cast） | 严格遵守参考实现已实证形态（`((struct X*)this_)`/两步 ctor/拆链） |
| R10 | 300 行文件上限导致拆分点反复 | 按 §3.1 预拆；拆分不带逻辑改动 |

## 7. 首个会话执行单（P0，可直接照做）

1. `cpp_ast.h`：加 `Node.hoists/dc_kind/up_base`；`cpp_sema.h`：加
   `S->main_dtors`、`S->tmpn`。
2. `cpp_sema_build.c phase_c`：填 `ci->methods/ctors`（声明序，原指针）。
3. `cpp_sema_find.c`：`sema_find_free_func` 实体化；`sema_check_defaults` 实体化。
4. `cpp_sema_expr.c`：`check_args` 写 `bind`；补 `NK_NAMEDCAST`；
   ASSIGN 的 `operator=`；BIN 的 `resolve_binop`；各调用点默认实参补全。
5. `cpp_sema_stmt.c`：ctor inits 检查入口对齐 Python（928-1010 顺序）；
   `sema_check_all` 定义（新文件 `cpp_sema_check.c` 或 stmt 末尾）。
6. `cpp_sema_expr.c`：`sema_note_upcast` 写 `up_base`；`fn_dtors` 落节点、
   `main_dtors` 落 Sema。
7. `tricpp.c`：`selftest-check` 入口。
8. 新 `tests/_sema_dump.py` + `tests/trirv_cpp_cport_sema.py`。
9. 跑 46 正例 + 28 反例，对 10 代表语料 dump 差分；修到恒等。
10. `verify:` + 提交推送（P0 断点）。

---

## 附录 A：46 正例语料的步骤归属（字节恒等闸门）

| 步 | 语料 |
|---|---|
| P2 | test01 test06 test11 test13 test14 test21 test48 |
| P3 | test04 test05 test07 test12 test16 test20 test22 |
| P4 | test02 test08b test10 test15 test17 test18 test19 test23 test30 |
| P5 | test03 test09 test24 test27 test28 test29 |
| P6 | test31 test31c test32 test33 |
| P7 | test35 test36 test36c test37 test38 test47e |
| P8 | test39 test40 test41 test42 |
| P9 | test43 test44 test45（+ 全量复核 46/46；28 反例 exit 对齐） |

> 归属按当前语料特性扫描初判；执行中若发现某语料依赖后步特性，
> 允许顺延到下步，但**必须在提交信息记「顺延+原因」**，不许静默跳过。

## 附录 B：28 反例（诊断对齐归 0.1.7，P0 起逐步锁类别码）

test08a test27b test28b test28c test28d test29b test30b test31b test32b
test33b test35b test36b test39b test40b test41b test42b test43b test44b
test46a test46b test46c test46d test46e test46f test47a test47b test47c
test47d

## 附录 D：0.1.7 首批（2026-11-29）

- **C 端模糊器入册**：`tools/audit_cport_fuzz.py`（种子 20261129，默认
  300 例：截断/删行/复制行/改数字/换关键字/删片段；ASAN 构建 tricpp；
  判定=接受拒绝一致 + 双接受字节恒等 + 0 崩溃/0 挂死）。
  实测：双接受 85（字节恒等 85/85）、双拒绝 215、分歧/崩溃/字节差/
  挂死全 0。门禁第 82 套。
- **覆盖率报告**：`tools/coverage_cport.py` → `cpp/c/COVERAGE.md`；
  构建 gcc --coverage，运行面 74 语料（46 translate + 28 检查错误面）；
  行覆盖 **3952/4830 = 81.8%**（lower 各文件 74.8%–98.2%；
  tricpp 主入口 40.4%——selftest 分支未计入运行面，报告已注明口径）。
- **陈旧标签修正**：门禁显示名 lexer 88/parse 74/sema 46；
  ARCHITECTURE §十 语料口径 63→74（46 正例+28 反例）。
- **覆盖期挖出的真实 bug**：`cpp_lower_meta.c` 的 `DC_H/CM_H` 误声明为
  `char *[64][64]`（指针数组当字符缓冲）→ 改 `char[64][64]`；
  差分 46/46 与模糊复跑仍全绿。

## 附录 C：P0 完成回填（2026-11-29）

**验收实测**：`trirv_cpp_cport_sema` 43 PASS / 0 DIFF（SKIP 31=28 反例
+3 类模板）；check 接受/拒绝对齐 **71/74**（余 test41/42/45 类模板=P8）；
ASAN 74 语料 0 崩溃；门禁 79 套全绿（新增 sema 套件）。

**P0 规划外新挖出并修复的缺陷**（均有实证）：
- G13 main 体在 parse_tu 被丢弃（只记 has_main）→ `Node.main_body` 落地。
- G14 token kind 指针比较（`kind == (const char*)"KW"`）在 ASAN/独立
  编译下字符串不合并 → 全量改 `strcmp`（131 处；L3 教训同类延伸）。
- G15 优先级表 `BINLV[][3]` 截断 NULL 终止符（4 算子行越界、层级串味）
  → `[][5]`；ASAN 越界实证。
- G16 多基类序被类体 rev2 二次反转（C base=B,A）→ 前插序交给 rev2
  统一恢复声明序。
- G17 parser 未给 ctor 存类名、static operator new/delete 未置
  F_STATIC → 与 Python `is_static/sig` 对齐。
- G18 ClassInfo.methods/ctors 链复用 cd->items 的 next 会截断类体链
  → 浅拷贝包装节点（Python 同对象双列的 C 等价物）。
- G19 `name_in_visible` 对无基类类传 NULL 给 sema_find_class（rewrite
  首次真正启用后段错误）→ 空基类守卫。
- G20 多基成员查找只取首命中（test43b 二义漏拒）→ 全量收集>1=E0。
- G21 限定名 `Cls::static_member` 切分错误（strrchr 吃掉成员名）。
- G22 FreeCall 模板分支未补默认实参/未 check_args；模板显式实参数
  与推导一致性缺失（39b/40b 漏拒）→ 已补。

**拆分入册**：cpp_sema_op.c（guards/bind/默认实参/算子重载）/
cpp_sema_call.c（FreeCall/NamedCast 分支）/cpp_sema_rewrite.c（隐式
this）/cpp_sema_check.c（check 总编排）/cpp_sema_dump.c（注记投影），
全部 ≤300 行。
