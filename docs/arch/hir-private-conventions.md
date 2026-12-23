# HIR 私有复用标记约定（C 前端内部，唯一权威表；不属 HIR 规范）

状态：**唯一权威表（2026-12-24 原地升级；S20-0 初建 / S22 增补 / Day1–2 增加生产者·消费者·边界·断言列）**
｜ 范围：`cc/cc.c` 中复用既有 `HirNode` 字段而不扩节点的私有编码。**不新建第二份私有编码文档**；
冻结时间线见 `hir-dialect.md` §七，`cc/hir.h` 仅单行指向本页。

## 一、硬规则

1. `cc/hir.h` v1 契约只定义 41 个节点、字段、T1–T12 及公开编码；本页值是 `cc/cc.c` 内部约定，
   **不是** HIR 规范/公共 ABI 的一部分。
2. **W5.2/W5.3 施工、S22/M6 方言层与后续新前端不得复用下表的私有 sub / `u.slot` 魔术值**
   （冻结值见 `hir-dialect.md` §七），也不得依赖其发射顺序；需要同类语义走规范扩展或新 RFC。
3. 修改任一私有编码的取值、发射顺序或字段复用，必须同步更新本页与对应红锁/账本；
   不得把私有编码写成公共节点语义。
4. `cc/hir.c` 的 T1–T12 仅做结构/域检查；本页私有约定在 `--hir` 文本生产面不作公共契约承诺。
   `hir_dual`/`cpp_ir_dual` 的约束锁检查本页存在要求列/冻结值且 `cc/hir.h` 指向本页。

## 二、登记表（唯一权威；生产者 → 消费者 → 边界 → 断言）

| 位置 | 私有编码 | 生产者（`cc/cc.c`） | 消费者（发射/校验） | 语义 / 边界 | 断言/锁 | 引入 |
|---|---|---|---|---|---|---|
| `H_S_COPY` | **`u.slot=1`（冻结）** | `hr_stmt` 声明聚拷贝（N_DECL） | `hr_emit_stmt` H_S_COPY 分支（先源后目标、无结果临时） | `u.slot=0` 赋值拷贝（先目标后源、有临时）；1 仅声明序，不得当公共标记 | `hir_dual`/`cpp_ir_dual` 约束锁；文本 --hir 不承诺 | S19 `4e0910f` |
| `H_S_COPY` | 赋值拷贝（默认 `u.slot=0`） | `hr_stmt`/`hr_emit_expr` 赋值 | 同 H_S_COPY 分支 | 与 S19 值 0/1 互斥；`ty` 决定字节数 | 同上 | ABI-1a |
| `H_S_STORE` | `sub=1` | `hr_addr` 派生地址（解引用地址来源） | `hr_emit_store_stmt` | 地址来自解引用值（否则局部/全局/成员地址分支） | 结构锁随 `H_S_STORE` 族 | F3-a-22 |
| `H_S_STORE` | `sub=2` | `gen_init_at` / `hr_init_build` | `hr_emit_store_stmt` | 标量直落绝对帧偏移（`u.slot=off`，`ty` 元素类型） | 初始化引擎锁；W5.2/W5.3 禁用值 | S17 `c283d0a` |
| `H_S_STORE` | `sub=3` | `hr_init_build` | 同上 | 整对象逐 byte 清零（`a=H_FRAME`） | 同上 | S17 |
| `H_S_STORE` | `sub=4` | `hr_init_build` | 同上 | char 数组串逐字符拷入（`b=H_SYM(__strocc_k)`，`u.slot=off`，`quals=串长`） | 同上 | S17 |
| `H_S_STORE` | `sub=5` | `hr_init_build` | 同上 | 聚合体整块拷贝到帧偏移（`b=源地址`，`ty=聚合`，`u.slot=off`） | 同上 | S17 |
| `H_S_STORE` | **`sub=6`（冻结）** | `hr_stmt` 直接 char 数组串声明（`N_DECL` `char a[N]="..."`） | `hr_emit_store_stmt`（同 sub=4 复制但 `CG.TDN=0` 归零水位） | 仅直接声明；嵌套初始化串仍 sub=4，保留 `gen_init_at` 水位行为 | `w41b`/双轨锁；S22 行锁 | S22 |
| `H_S_STORE` | `c!=NULL` | `hr_init_build`/`gen_init_at` | `hr_emit_store_stmt` | 声明初始化标记（普通赋值 `c=NULL`） | 结构锁 | S17 |
| `H_BIN` | **`sub=-1`（冻结）** | `hr_emit_expr` 三目值语境 | `hr_emit_expr` H_BIN 私有分支 | 值语境三目（`a=cond,b=then,c=els`，按地址/标量选） | 双轨/文本拒绝；值域锁 | F3-a-21（S19 前） |
| `H_BIN` | **`sub=-2`（冻结）** | `hr_emit_expr` 地址规范化（`&*p`/解引用） | 同上（只带 `a`，发 `rwcopy(eval(a))`） | 只携带 `a`；源/结果均 ptr | 同上；`hir.c` T1 校验 | F3-a-31（S19 前） |
| `H_BIN` | `sub=-3/-4/-105..-112` | `hr_emit_expr` 复合赋值 | 同上 | 语句/值位置复合赋值私有子码（`u.slot=__cmpd`，sub 映射算符） | 同上 | S9 `test66` |
| `H_BIN` | `sub=-5/-6` | `hr_emit_expr` 位运算 | 同上 | `TAND`/`TOR` 表达式子码 | 同上 | S9 |
| `H_BIN` | `sub=-7` | `hr_emit_expr` 值位置普通赋值 | 同上 | `a=左值地址,b=右值,ty=左值对象` | 同上 | S9 |
| `H_BIN` | **`sub=-9`（冻结）** | `hr_emit_expr` 复合字面量降级（S22） | `hr_emit_expr`（先 `b` 后 `a` 返回地址） | `a=H_FRAME` 合成临时槽地址（`off=SRET_BASE+cx->sret_off`），`b=H_S_SEQ` 零填+初始化链（`sub=2..5`），`ty` 表达式类型/数组退化 | S22 行锁；值域/双轨锁；仅 C 前端 | S22 |
| `H_CONST` | `sub=-1` | `hr_emit_expr` sizeof 折叠 | `hr_emit_expr` | `sizeof` 折叠常量（不走常量缓存快路径） | 同上 | F3-a-25 |
| `H_CONV` | `u.slot=1/2` | `hr_emit_expr`/声明转换 | `hr_emit_expr` 转换/TDN | 1=求值后水位（声明/调用转换）、2=浮点混合隐式 I2F | 同上 | S18 |
| `H_S_EVAL` | `sub=1/2` | `hr_stmt` 语句位置 `++/--` | `hr_emit_stmt` | 前置/后置 `++/--`（`u.slot=±1` 步长；弃值 `sub=0`） | 同上 | F3-a-18 |
| `H_S_RETURN` / `H_S_COPY` | 私有结果/顺序规则 | `hr_stmt`/`hr_emit_stmt` | 发射器 | 见 `cc.cc` 发射器注释；非公共 ABI 承诺 | 双轨逐字节锁 | — |

## 三、关联约束（冻结边界与锁）

- **冻结四组值（W5.2/W5.3 禁止复用）**：`H_S_COPY.u.slot=1`；`H_BIN.sub=-1/-2`；
  `H_BIN.sub=-9`；`H_S_STORE.sub=6`（完整值见 `hir-dialect.md` §七）。
- S19 `u.slot=1` 已进 `cc/cc.c` 发射器分支，**不进入** HIR 节点枚举/字段定义，`cc/hir.h` 41 节点不变。
- 新私有 sub 登记上限：≤2 个可登记说明；>2 或触及 `cc/hir.h`/`cc/hir.c` 必须停下评估 RFC
  （RFC-M4-07 边界）。
- 永久回退边界 `90_reject_complex.c:main`（`_Complex`）用于 `hir_default_gate.py` 最终探针，
  不得换为会被后续切片翻转的形态。
- 关联锁：`tests/hir_dual.py` / `tests/cpp_ir_dual.py` 的私有编码约束锁（本页列名/冻结值、
  `cc/hir.h` 单行指向）；缺口/篡改即 FAIL。
