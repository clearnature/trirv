# X1-T1 只读验证（2026-12-19；与聚合体 ABI 批并行，不改代码）

## 一、「T1 预计 0 新节点」的验证结论：**成立**

节点表现值（`cc/hir.h` 枚举实数）：**HirOp 值节点 19 + HirStmtOp 语句节点 21 = 40 种**
（此前手记「37」把 H_CTX_* 上下文枚举与 HirConv/HirBinOp/HirCmpOp 辅助枚举混入了值节点
计数；40 的口径 = 纯节点种类，不含辅助枚举）。

T1（继承）的全部形态到既有节点的映射：

| T1 形态 | 既有节点 | 缺什么 |
|---|---|---|
| `this_` 传参（方法第一形参） | `H_LOCAL`（形参槽） | 无 |
| 基类子对象偏移（`Dog : Animal` 的 `legs` 在 offset 0 / `tail` 在 9） | `H_MEMBER`（u.slot=偏移，与 T0b 的 `p->x` 同一节点——**偏移值由生产者按类布局算好写进 slot，节点不新增**） | 无 |
| 基类构造链调用（`Dog(d) : Animal(4), tail(t)` → `Animal_ctor(this_, 4)`） | `H_CALL`（直接调用，实参含 `this_` 的 H_LOCAL） | 无 |
| 方法继承（`d.get_legs()` → `_ZN6Animal8get_legsEv(this_)`） | `H_CALL`（`this_` 作实参） | 无 |
| 局部聚合体声明 + 成员读写 | `H_FRAME`/`H_MEMBER`（聚合体 ABI 批 A/B 已落） | 无 |
| 按值传/返聚合体（构造函数/方法收发聚合体） | `HirCall.sret_buf` + `H_S_COPY`（批 A/B 已接线） | 无 |

生产者侧的缺口（不是节点缺口）：`cpp_ir_gate.c` / `cpp_ir_stmt.c` 拒「基类或虚表」——
T1 的生产者放行 = gate/stmt 里按类布局把基类子对象偏移算进 H_MEMBER 的 slot、把基类
构造链展开为显式调用序列。**映射节点全部在表内，0 新增。**

## 二、T1p/T2 节点需求评估（触发线盯防）

| 级 | 新节点需求 | 节点表影响 |
|---|---|---|
| **T1p**（模板，7 文件/34 函数） | **0**（实例化发生在 sema，降级 C 与 T0 同构——模板类/函数在 C++ 前端展开成与手写等价的 IR 序列） | 40 不变 |
| **T2**（虚函数，6 文件/47 函数） | **0**（虚表 = 全局函数指针数组 → `HirInit.sym`+加数；`__dc_N`/`__cm_N` RTTI 辅助全局同走 GLOB 行；虚调 `(*(Base_v**)bp)->run(bp,0)` → `H_LOAD`+`H_CALL` 间接调用——**全部既有节点可表达**） | 40 不变 |

**触发线结论：40 离「膨胀到 40+ 且大量重复语义」的触发条件差 0——已触线。**但重复语义
检查：T1/T1p/T2 均不需要新节点，节点表不膨胀（40 维持），触发条件的「且大量重复语义」
半条不满足 → **不重构**。下一下沿是 T3 异常展开（`H_S_UNWIND`/`H_S_CATCH`，
RFC-M4-01 已受理未实现，+2 = 42），届时才到「40+」区间。

## 三、T1 语料实测（gate 现状；2026-12-19 修订）

探针实测：test03/09/28/31 四文件被生产者 gate 拒——「基类或虚表」（继承属 T1 形态，不在
T0 面，拒绝正确）。**test28d 是 E0 负例**（`D2::steal` 访问基类 private——sema 访问控制
拒绝，两轨皆拒，rc=2），**不属于「全 IR」正例集**——原记载把它与正例并列有误。
test45_integration 虽含 T1 继承（`class Thr : public Base`）但主体是 T2/T3 形态（虚调用/
异常脚手架）。

**T1 实现批的正例集 = test03 / test09 / test28 / test31**（28d 作为负例保持拒绝契约）。

## 四、勘误（2026-12-19 复核）：test28_access 无「gate 误伤」

原记载「test28_access 无继承/无虚表（单类 + 访问控制注释），gate 的类关键词匹配把整个
文件一并拒」**前提错误**：实测 `cpp/tests/test28_access.cpp` 第 10 行起含真继承
（`class Gadget : public Widget`，且 Gadget::check 调用 `Widget::read`）——gate 的
`ir_class`（cpp_ir_emit.c）本就是**逐类判**（`ci->nbases > 0 || ci->nvslots > 0`），
该文件的拒绝正确（继承属 T1 形态，不在 T0 面）。「gate 逐类扫描修正」任务撤销。

## 五、结论

- **T1「0 新节点」主张成立**——节点映射全部在表内，生产者缺口是布局计算与 gate 放行。
- **T1p/T2 也 0 新节点**——触发条件「40+ 且重复语义」的膨胀半条不触发，不重构。
- T1 实现批（生产者 `__base` 子对象布局 + 基类构造链显式上转 + gate 放行
  nbases>0 && nvslots==0）在聚合体 ABI 批 C 收官（段 29）之后开工；
  「gate 逐类扫描修正」已勘误撤销（§四——gate 本就逐类判）。

## 六、T1 实现批设计（2026-12-19 段 29 后勘察；只读实测锚定）

C 文本路径（字节恒等镜像目标）的三个实测形态：

| 形态 | C 文本 | HIR 节点 |
|---|---|---|
| 派生类布局 | `struct Dog { struct Animal __base; int tail; };`（具名子对象在前） | STRUCT 行**平铺字段**（`legs:int:0`、`tail:int:9`——偏移等价、尺寸同） |
| 方法体成员访问 | `Dog::get_tail` 的 `this_->tail` | `H_MEMBER`（u.slot=平铺偏移 9——**基类成员偏移要跨过 __base 累计**） |
| 调用点隐式上转 | `_ZN6Animal8get_legsEv(&__raii_1_d)`（`&d` 直作 `Animal*`，零调整） | `H_LOCAL`/`H_FRAME` 聚合槽地址规则（批 A 已落） |
| 基类构造链 | `Box31_ctor(this_,x){ Base31_ctor((struct Base31*)this_, x); this_->v = x; }` | `H_CALL`（被调 `Base31_ctor`，实参 `H_FRAME(this_槽)`） |

**生产者接线点**：
1. `ir_member_offset`（cpp_ir_emit.c:144）——基类成员偏移累计：`__base` 尺寸 + 自身
   成员偏移（单基）；`ir_class` 的「基类或虚表」拒改条件 `nvslots > 0`（T2 才拒）。
2. 基类方法调用（`d.get_legs()` → `Animal::get_legs`）：接收者实参 = 派生对象地址
   （零调整上转）；方法解析走 sema 的继承查找（C 文本已证可行）。
3. 基类构造链：ctor 降级的语句链头插 `Base_ctor((Base*)this_, …)`——被调名 = 基类
   mangled/flat 名，实参 = `H_FRAME(this_)`（子对象地址 = 对象地址，单基零偏移）。
4. `ir_fn_begin` 的 sret/按值形参放行对基类/派生类一致（批 C 已落，无新项）。

**红锁**：`hir_dual` 加 `inherit_member`（基类成员偏移）与 `inherit_ctor_chain`（构造链）
两例；`cpp_ir_dual` 的 test03/09/28/31 迁 MODULES（PIN 31→35 文件）。
**验收**：`x1_preflight` 510 → +N/513；两轨逐字节相同。
