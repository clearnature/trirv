# T2-b-3 虚根布局详细设计（方案 A：cfront 式前缀虚根）

状态：**2026-12-22 方案 A 已落地并验证（W3.2-1 红锁 → W3.2-2 模式 0 → W3.2-3 X1 镜像 → W3.2-4 门禁）** ｜ 范围：`DEF-VROOT-01` / 覆盖矩阵 #10
｜ 关联：[`w3.1-t2b3-vroot-layout-proposal.md`](w3.1-t2b3-vroot-layout-proposal.md)、[`x1-t2b-recon.md`](x1-t2b-recon.md) §五

## 1. 布局契约（写死）

对象形态（非多态位 0 基 + 派生类首次引入虚函数，链上第一个多态类 = 虚根 B）：

```text
struct B {
    struct B_v *__vtbl;   /* 偏移 0，9 tryte */
    struct B   *__owner;  /* 偏移 9，9 tryte；指向完整 B 对象（dynamic_cast/析构/owner 形用） */
    struct A    __base;   /* 偏移 18，9 tryte 对齐；A 原样，无头 */
    /* B 自身成员按现行 9 tryte 对齐顺序排 */
};
```

- **A 子对象固定偏移 18**（2 × 9 tryte）；对齐沿用 `abi/abi.json` 的 `member_align_default = 9`、9 tryte 步进；B 的
  `struct` 对齐 9，总尺寸按 9 向上取整。空基占位沿用 T2-b-1 的 9 tryte（不因虚根改成 0）。
- **B 派生类 C**：B 已是链上多态根，C 不再加头（沿用 T2-a/T2-b 既有「派生类无头、虚根有头」规则）；嵌套虚根仍按
  T2-b-2b 的 `X_vt<seq>` 规则处理（本次只承诺单链位 0 基；多基/嵌套组合如触发另行盘点）。
- **A 单独对象不变**：A 无虚函数，不因派生类使用 B 而获得 `__vtbl`/`__owner`。
- **上/下转**：`B* → A*` 加 18；`A* → B*` 仅在静态可判且目标完整对象为 B 时减 18；`dynamic_cast` 从多态 B 出发经
  现有 `__owner`/`__vtbl` 协议，不新增运行时展开器。引用/成员访问经 `sema_note_upcast` 与 `l_upcast_expr` 的
  既有路径调整，不新增 HIR 节点。

## 2. 与现有 C++ ABI 的关系（必须说明）

- 本布局**与本仓现有 C++ lowering ABI 一致**：T2-a 根类 `__vtbl`/`__owner` 在偏移 0、9 tryte 字宽、无 Itanium
  vtable 偏移/虚基偏移字段；T2-b-1/2a/2b 的多基 `__base` 嵌套、附加虚表 `X_vt<seq>`、owner 形 `__dc_N` 已按这套
  cfront 式约定落地并锁住（`cpp_mode0_golden`、`cpp_ir_dual`、`x1_preflight`）。
- 本方案**不是 Itanium C++ ABI 对齐**（Itanium 的 vptr/虚基偏移/VTT 布局与本仓不同）；本仓 `abi/abi.json` 只冻结
  C/标量 ABI，C++ 对象布局的权威当前是本研究与 recon/黄金锁。若未来要与宿主 Itanium C++ 二进制互操作，另立 RFC
  重定全部 C++ 对象布局，不在本批。
- `__vtbl`/`__owner` 均在 9 tryte 字边界（0、9）；B 的 A 子对象在 18（9 的倍数），满足 `member_align_default=9`；
  头 18 = 2×9 无额外 padding。

## 3. VTT / 虚表槽序

- B 的主虚表（`<B>_vt` / 槽对象）只按 **B 声明序**放槽（含 B 新增/覆写的虚函数）；A 非多态，无虚表、无附加表。
- B 的派生类若有多基 i>0，仍按 T2-b-2a/2b 的 `l_extra_vts` 直接基 seq=i、嵌套虚根从 `nbases` 起编号，位置在
  `X_vt` 之后、`X_ti` 之前；B 作为虚根的槽归属按现有 `sema_chain_impl`/`l_slot_impl_owner` 全基 DFS 决定。
- 构造函数：先 `__vtbl = &B_vt`、`__owner = this_`，再按既有顺序构造 `__base`（偏移 18）与成员；析构逆序先成员/基
  后头销毁（沿用现有 ctor/dtor 包装器）。
- **红锁先行**：先补 `cpp_mode0_golden` / `cpp_ir_dual` 的虚根正例与 `DEF-VROOT-01` 红锁（当前树未修必红）；
  test28/test31 既有继承用例必须**逐字节兼容**（现有根类/单继承布局不动），再实现模式 0 布局 + X1 镜像。
  红锁至少含：`B*` 上调 `A*` 成员读、`A` 侧字段偏移 18、虚调用 `f` 经 B 根、`typeid(*b)`、B 派生类 C 覆写 `f`、
  `B b; A a;` 对象尺寸/对齐断言；三面同值（VM / 宿主 clang++ / 宿主降级 C）+ X1″ 两轨 `.trv` 逐字节。

## 4. 实现落点与成本（估算，未实测）

| 侧 | 落点（文件级） | 预计 |
|---|---|---|
| `cpp/c` sema/布局 | `class_size_r` / `decl_class` 只对「首次引入虚槽且非多态位 0 基」插 18 头；字段偏移/尺寸/对齐与上转/下行 | 约 100–200 行 |
| `cpp/c` 降级 | `l_upcast_expr`/成员/ctor/dtor/`l_ctor_vset`/虚调用接收者与 `__owner` 路径按偏移 18 走 | 约 80–150 行 |
| `cpp/c` X1 镜像 | `cpp_ir_*` 的布局/`H_MEMBER` 偏移/`CONV NONE` 上转/STRUCT 行镜像（无新节点） | 约 70–120 行 |
| 锁/测试 | 红锁 + 黄金例 + 矩阵 + `--red` | 约 80–150 行 |
| 堆 | 净增按 ≤500 行估算；基线 38.71%，预算硬线 ≤48.5%，每批实测 `selfhost_heap`/`heap_phase_probe` | 未测，实现批入账 |

停手条件：任一既有 test28/31 字节变化、红锁未先红、堆越线、或需要改 `cc/hir.h`/ABI 节点 → 停报。

## 5. 不做 / 未决

- 不做多基/嵌套组合虚根的额外新布局（仅单链位 0 基首批；触发则另盘）。
- 不做 Itanium 兼容、不改 `abi/abi.json`、不加 HIR 节点；若需通知 M4 侧另立 RFC。
- 本页 §1–4 为 2026-12-22 方案 A 设计；实现已完成，结果见 §6（不改 `abi/abi.json`、不加 HIR 节点）。

## 6. W3.2 实现结果（2026-12-22）

- **红锁**：`tests/t2b3_vroot.py` 动代码前基线 **18 PASS / 27 FAIL**（mode 0 读垃圾 + X1 源头拒）；
  实现后 **45 PASS / 0 FAIL**：6 个虚根例 ×（mode 0 VM / X1 VM / 宿主 clang++ / 宿主降级 C / X1″ 两轨 `.trv` 逐字节）
  + 偏移 18 字段序/偏移/尺寸与 X1 `STRUCT B` 断言 + test28/test31 既有降级 C SHA-256 逐字节兼容与两轨 VM。
  额外手测（不进套件）：虚根下行 `dynamic_cast<C*>`、基类带参构造链，两轨均 exit 正确且逐字节相同。
- **代码面**：13 个 `cpp/c` 文件，净 **+85 行**（+140/−55；无新 HIR 节点/ABI/`abi/abi.json`/`cc/cc.c` 改动）。
  - 共享判定：`sema_vroot_of`（位 0 单链上首个多态类；多基链保持旧 `l_root_of` 口径）、`sema_vroot_head`
    （仅在 `nvslots>0` 且无多态基的单链类加 18 头）、`sema_path_shifted`（下标全 0 但跨虚根头也判定为有偏移）。
  - 模式 0：`class_size_r` / `decl_class` / `l_ctor_vset` 用同一 `sema_vroot_head`；`class_size_r` 与
    `l_ctor_vset` 给虚根加 `__vtbl`@0 / `__owner`@9；基接收者（构造、析构、继承成员/方法、`this`、上转、dynamic_cast owner）
    改走带起点的偏移判定与 `__base` 字段（基 0 在 18，仍生成 `&this_->__base`）。`sema_note_upcast` 对虚根路径记 up 注记。
  - X1：`ir_struct_fields` / `ir_own_start` / `ir_base_off` / `ir_struct_size` 与 `sema_vroot_head` 同账；
    `ir_subobj` / `ir_member_base` / `ir_recv_hop_to` / `ir_recv` 改 `sema_path_shifted`；`ir_ctor_vset` 虚根块、
    基构造实参、`ir_emit_dtor_fn` 基析构实参按偏移镜像；`ir_class` 撤虚根拒收（保留位 0 非虚多基的附加表覆盖判据）。
  - 测试：`tests/cpp_ir_dual.py` 虚根例由 `OUT_OF_SCOPE` 迁入 `SYNTH`（fns=4/nodes=44）；`tests/run_all_tests.py`
    登记 `t2b3_vroot.py`；`tools/prod_handwritten_scan.py` 同步审核表（删除已由 `ir_member_base` 取代的 CONV 条目）。
- **门禁实测**：`t2b3_vroot` 45/0；`cpp_mode0_golden` 793/0（134 例）；`cpp_ir_dual` 2062/0；
  `x1_preflight` 77 文件 513/513（两轨不等 0、回退 0）；`cpp_cport_lower` 77/0 + 53 反例、`cpp_cport_e2e` 76/0；
  `cpp_ir_gate_negative` 110/0（XFAIL 1）；`prod_handwritten_scan` 全部手搓点有审核；`selfhost_build` PASS；
  `selfhost_l2` 77 正例/53 反例 0 FAIL；`selfhost_std_lock` 217/0；`script_paths` 18/0。
  `cc/cc.c` 未改，`selfhost_heap` 保持 W5.1b-3 的 15,945,453 = 31.72%（不重跑该项）。
- **边界**：仅兑现单链位 0 基；多基/嵌套组合虚根另盘。T2-b-4（dynamic_cast 右值源）**未做 = 当前子集外开放项（M5/M6 追踪，不进 W3.8 14/14、M4 当前子集不含）**，不宣称 W3.2 全项完成。
