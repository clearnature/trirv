# SPLIT-CC SPLIT-2c 只读设计：`be_codegen` 分片与共享声明头（2026-12-25）

状态：**SPLIT-2c 2c-0..2c-4 已全部落地并最终收口；C2 26/0、hermetic PASS、全量 308/0（537.6s）已确认并推送；未改 HIR/.trvo 语义**。
基线：`HEAD == origin/cpp-frontend == fc98343`（SPLIT-2b 方案 A 已推送）；`cc/cc.c`
**19,313 行**，sha256_16 `ff2d811214bba6e1`；`cc/cg/` 已有 `trirv_isa.h`、`be_asm.c`、
`be_obj.c`、`be_obj_write.c` 与仅独立 lint 的 `be_asm_obj_view.h`。前置：
[`split-cc-be-trirv-boundary.md`](split-cc-be-trirv-boundary.md)、
[`split-cc-be-trirv-result.md`](split-cc-be-trirv-result.md)。

> **盲区 1 已重核对**：SPLIT-2b 删除/替换 1,642 行后，2a 写的旧行号段
> `6418–16068` 作废；当前树对应 **`5972–15622`**（有效定义止 `15620`，末两行空行；
> 全部 2c 代码区 `5972–15620` = **9,649 行 / 324 函数**）。旧号到当前号在上段统一
> 偏移 **−446**（原 35–482 头部替换为 2 行 + 446 行差：−446）；**2c 落地时必须重新用
> marker grep 定位，禁止沿用旧号**。

## 一、当前 `cc/cc.c` 物理分段（`fc98343`，从实际行号重扫）

| 当前行号 | 块 | 行数 / 顶层函数 | 备注 |
|---|---:|---:|---|
| 1–43 | 头文件/unity include（含 `trirv_isa.h`@36、`lex/lex_pp.c`@39） | — | 非 2c 目标 |
| 44–5971 | 前端解析/类型/初值/hoist（含 44–417 Node/SymState/Global/TReloc 类型定义块；`SymState` 止 417，**`static SymState SYM`@418**） | 5,928 / 242 | 非 2c 目标 |
| **5972–6307** | **2c-1 `be_cg_state`**（`LocVar/VmtVar/RecBlock/CgState` 定义+宏；`vmt_var_of`/`gcl_lower_*`/`assign_glob_addrs`/`gen_glob_data`/`reloc_resolve`） | **336 / 6** | `static CgState CG` 在 6165，仍留 `cc.c` 以保 GLOB 输出序 |
| **6308–8563** | **2c-2 `be_cg_record_emit`**（REC/atom/slab/verify L1-L3/`rec_text`/`rec_from_line`/emit/regalloc/loc/scope/bitops/agg 护栏） | **2,256 / 148** | 含 8544–8561 对 S3/下游浮点发射的前置声明（见 §四） |
| **8564–11393** | **2c-3 `be_cg_eval`**（类型推导/左值/`eval*`/`gen_stmt*`/`collect_decls`/调用分析） | **2,830 / 83** | 末行 11393 为 `has_call`；11394 起 HIR 形状组 |
| **11394–15620** | **2c-4 `be_cg_hir`**（`hir_*` 形状与 tree check、`hr_*` HIR lowering/emit、`hr_build_slots`、`gen_tree_body_via_hir`、`gen_func`） | **4,227 / 87** | `gen_func` 位于 15336–15620；末两空行 15621–22 |
| 15623–17080 | HIR 模块消费者 + `gen_func_hir`（未迁，SPLIT-3） | 1,458 / 60 | 不在 2c 内；含 `hirl_is_rec` 定义 16839 |
| 17081–17083 | `be_asm.c` 原位 include | 3 | SPLIT-2b |
| 17085–17510 | TVO 对象导入/导出（未迁，留 `cc.c`） | 426 / 14 | `tvo_str_rename` 17094 … `tvo_import` 17338；与 2c 后段有跨段调用 |
| 17512–17799 | defer/lower/relabel/peephole（未迁，留/opt 后移） | 288 / 9 | `lower_function_now` 17618、`relabel_fns_order` 17693、`peephole` 17753 |
| 17801–17803 | `be_obj.c` 原位 include | 3 | SPLIT-2b |
| 17804–18567 | TF45/declit/浮点共享块（未迁，留/opt） | 764 / 45 | `#include "declit.c"` 17985；`emit_*_v/facq/frel` 定义 18186–18440 |
| 18568–18570 | `be_obj_write.c` 原位 include | 3 | SPLIT-2b |
| 18571–18632 | `strings_walk/collect/layout`（未迁，SPLIT-3/4） | 62 / 3 | |
| 18633–19313 | 能力闸门/工具/`cx_init`/`main`（driver，SPLIT-5） | 681 / 8 | `put_u32` 18644、`main` 18813 |

## 二、SPLIT-2c 拆成 4 个可独立验收的连续子片

原则沿用 SPLIT-2b 方案 A：**每个子片一个物理连续区间、原位置单次 `#include`、无多段
`#ifdef`、无宏拼接、保持静态可见性与解析序**；各片全部完成前，`cc/cc.c` 未迁代码与顺序
不变。每片文件放 `cc/cg/`，纳入 `unsafe_block_lock.SCAN_CC` / `clang_format_files.txt` /
`coverage_gate.SOURCES` / `selfhost_std_lock` L 拼接与 D / 相关锚点测试。

| 子片 | 当前行号段（含端点） | 行数 | 函数数 | 迁移到 | 唯一内容/边界 |
|---|---:|---:|---:|---|---|
| **2c-1** | 5972–6307 | 336 | 6 | `cc/cg/be_cg_state.c` | CG 状态类型/宏 + 全局布局 6 函数；`CG` 实例仍在原处（2c-0 后只搬类型/函数） |
| **2c-2** | 6308–8563 | 2,256 | 148 | `cc/cg/be_cg_record_emit.c` | 记录/原子/slab/校验/发射/寄存器分配/位运算/护栏；边界止于 `is_known_fn` 与前置声明 |
| **2c-3** | 8564–11393 | 2,830 | 83 | `cc/cg/be_cg_eval.c` | 类型/左值/`eval`/`gen_stmt`/`collect_decls`/调用面；边界止于 `has_call` |
| **2c-4** | 11394–15620 | 4,227 | 87 | `cc/cg/be_cg_hir.c` | HIR 形状检查/`hr_*` 发射/HIR 树 lowering/`gen_func`；末行 `gen_func` 闭括号 |
| **合计** | **5972–15620** | **9,649** | **324** | | 与 2a 预估 9,651/324 差 2 空行（15621–22，保留在 `cc.c`） |

**2c-0 后当前行号重锚（`cc/cc.c` 18,719 行，src `9d690c62c5efbd62`）**：
2c-1 `5592–5733`（6 函数；`be_cg_types.h` 在 5591 原位）、2c-2 `5735–7968`（148）、
2c-3 `7970–10798`（83）、2c-4 `10800–15026`（87）；HIR loader 从 15029 起。
后续每片实施前仍需按 marker 重跑 grep，勿沿用旧号。

**2c-1 后当前行号重锚（`cc/cc.c` 18,580 行，src `dc49ddda27385703`）**：
2c-2 `5596–7830`（148 函数，起 `M3-02` 注释）、2c-3 `7831–10660`（83 函数，起
`类型推导与左值寻址`）、2c-4 `10661–14889`（87 函数，起 `M3-06c` 形状组，止 `gen_func` 闭括号；
`X1-T0b` 模块消费者从 14890 起）。

**2c-2 后当前行号重锚（`cc/cc.c` 16,348 行，src `749d37eb334f4853`）**：
2c-3 `5599–8428`（83 函数，起 `类型推导与左值寻址`）、2c-4 `8429–12657`（87 函数，起
`M3-06c` 形状组，止 `gen_func` 闭括号；`X1-T0b` 模块消费者从 12658 起）。

**2c-3 后当前行号重锚（`cc/cc.c` 13,521 行，src `e47ef2d8d4fe739d`）**：
2c-4 `5602–9830`（87 函数，起 `M3-06c` 形状组，止 `gen_func` 闭括号；`X1-T0b` 模块消费者从
9831 起）。

**2c-4 后当前行号重锚（`cc/cc.c` 9,295 行，src `edcf997a23b914e3`）**：
2c 代码区（`be_cg_state`/`be_cg_record_emit`/`be_cg_eval`/`be_cg_hir`）已全部迁出；
`X1-T0b` 模块消费者（HIR loader 等）从 5605 起，后段 TVO/defer/peephole/float/strings/driver
按 SPLIT-3/4/5 留待后续。

### 2.1 每片范围与 marker（实现时重跑 grep，防止 2c-0 行号再漂移）

- **2c-1**：起点 marker `/* ===================== 寄存器式代码生成`；终点 marker
  `/* ===================== M3-02：定长指令记录缓冲` 前一行。函数 6：`vmt_var_of`、
  `gcl_lower_walk`、`gcl_lower_globals`、`assign_glob_addrs`、`gen_glob_data`、`reloc_resolve`。
- **2c-2**：起点 `/* ===================== M3-02：定长指令记录缓冲`；终点
  `/* ===================== 类型推导与左值寻址` 前一行。函数 148（`rec_*`、`atom_*`、
  `hir_l*`/`hir_verify_*`、`emit_*`、`lbl/newlbl`、`reg_*`、`loc_new`、`scope_new`、
  `load_imm*`、`emit_shl_k/shr_k`、`untyped_agg_*` 等）。
- **2c-3**：起点 `/* ===================== 类型推导与左值寻址`；终点
  `/* ---- M3-06c：双轨的形状组（F2-a）` 前一行。函数 83（`expr_type_*`、`eval*`、
  `gen_stmt*`、`gen_init_*`、`collect_decls`、`call_*`、`fnret_add`、`type_is_*` 等）。
- **2c-4**：起点 `/* ---- M3-06c：双轨的形状组（F2-a）`；终点 `gen_func` 的 `}`（当前 15620）。
  函数 87（上半 `hir_*` tree/形状/lower，中段 `hr_*` emit，尾部 `hr_build_slots`/
  `hr_slot_selftest`/`gen_tree_body_via_hir`/`gen_func`）。
- **无中间未迁缺口**：4 片在同一物理连续带内首尾相接；2c-1 前置是前端（结束 5971），
  2c-4 后紧接 HIR loader（15623–17080）。因此按方案 A 每片在原位置单次 `#include` 不需
  移动任何 TVO/defer/peephole/float 段；**但跨段前置声明/调用必须逐条保留**（§四）。

### 2.2 每片 import / export（去注释/字符串 token 引用统计；含静态扫描中的前置声明）

| 子片 | 外部导入（非 2c） | 跨子片导入 | 被本片外引用导出（cc.c/模块内） | 被 cc.c 2c 外调用导出 |
|---|---:|---:|---:|---:|
| 2c-1 | 10 | 2 | 5 | 4 |
| 2c-2 | 22 | 11 | 80 | 58 |
| 2c-3 | 33 | 33 | 55 | 23 |
| 2c-4 | 25 | 72 | 4 | 4 |

- **外部导入并集 54 个**：`alias_follow, align_effective, amp_reserved, at, bitint_pow2,
  cexpr_find, conv_classify, cur, emit_farith_v, emit_fcmp_v, emit_fcvt_raw, emit_fcvt_v,
  emit_fincdec, emit_flw_v, emit_fneg_raw, emit_fsw_v, emit_ftruth, enc_word, expect,
  ext_alloc, facq, find_inst, find_label, find_reg, float_conv_ok, frel, global_add,
  global_find, global_init_data, hirl_is_rec, init_item_whole, init_list_expand,
  init_str_check, is_char_array_t, is_char_t, is_narrow_int_type, is_ptr, nnew, pointee,
  ptype_find_adt, regname, slot_adt, struct_of, symfn_name, symfn_nparams,
  symfn_ptypes_adt, symfn_ret_adt, symfn_variadic, ty_align_of, ty_bytes, ty_print,
  type_apply_volatile, type_is_float_t, vol_param_of`。
- **2c-1** 导出：`assign_glob_addrs, gcl_lower_globals, gen_glob_data, reloc_resolve,
  vmt_var_of`（外部调用 4：前四个；`vmt_var_of` 被 2c-3 用）。
- **2c-2** 关键导出（80 个，含 cc.c 外 58）：`rec_*` 族、`atom_*`、`emit_*`、
  `lbl/newlbl`、`reg_*`、`loc_new`、`scope_new`、`load_imm*`、
  `hir_l1/l2/l3`/`hir_verify_*`/`hir_pass_gate`、`out_emit_line`、`too_deep` 等。
- **2c-3** 关键导出（55 个，含 cc.c 外 23）：`expr_type_adt, eval, eval_r, gen_stmt,
  gen_stmt_r, collect_decls, call_fn_type, call_ret_adt, call_param_adt, fnret_add,
  load_off, store_off, scalar_init_item, slot_int_t, is_*_t, type_is_*` 等。
- **2c-4** 导出：`gen_func, hr_emit_expr, hr_slot_selftest, hr_wide_of`（4 个全被外部
  HIR loader/`lower_function_now`/main 使用，保持原名以不破坏锚点）。

## 三、共享声明/状态头方案（消除 `be_asm_obj_view.h` 双份定义）

### 3.1 共享声明头（2c-0 实际落地：3 个位置锚定头 + 1 个 standalone 头）

**实现期发现的匿名结构体序号悬崖**：`.trvo` 里匿名 typedef 的名字 `struct __anonN`
由解析顺序分配；单头 `be_shared.h` 若把 `LocVar/VmtVar/RecBlock` 等匿名 typedef 从
原位置提前到文件顶部，会把后续 `__anonN` 整体偏移，实测 `S:cc/cc.c` out 从
`a77de651…` 变为 `993c8f30…`（必须保住 out，不能重冻）。因此 2c-0 采用**位置锚定的
共享声明头**（无重复定义、无 static 实例，各自原位 include）：

1. `cc/cg/be_shared.h`（`cc/cc.c:44` 原位，替代原 AST 块）：`NodeKind`、`NodePreSlim`、
   `NodeDeclExt/NodeFuncExt/NodeListExt/NodeCallExt`、`struct Node`、`_Static_assert`、
   `VmtEntry`、`SymEnt`、`Member`、`StructDef`、`Desg`、`VolParam`、`AlignDecl`、`Global`、
   `SVal`、`TReloc`、`InitStep`、`SymFn`、`SymState` + `GROW` 宏；**`static SymState SYM`@418
   留在 cc.c**。
2. `cc/cg/be_cg_types.h`（`cc/cc.c:5972` 原位，替代原 CgState 块 + 常量宏）：
   `LocVar`、`VmtVar`、`CMPD_ARENA_BYTES/TPOOL_CAP/CC_MAX/TRV_FVAL_*/ATOM_*/LBLSEQ_*`、
   `RecBlock`、`CgState`、`REC_*`/`TY_SRC_*`/`PG_SLOTS/PG_MAXC/PGW/TRV_TRAMPO_SLOTS` 宏；
   **`static CgState CG`@6165 留在 cc.c**。
3. `cc/cg/be_link_types.h`（`be_asm.c` 原 Label 位置；be_asm.c 于 cc.c:17081 原位 include）：
   `Label`、`LHash`、`LH_SLOTS/LHP`、`LinkState`；**`static LinkState LINK` 留 `be_asm.c`**。
4. `cc/cg/be_standalone.h`（仅 `#ifndef TRV_BE_ASM_OBJ_UNITY`）：只有 `extern` 状态/函数
   原型与宏开关（无任何 struct/typedef）；`be_asm.c` 用 `TRV_BE_VIEW_NO_LINK`、`be_obj.c`
   用 `TRV_BE_VIEW_NO_PG` 避免与各自 static 实例冲突；`be_shared/cg_types/link_types`
   在 standalone 分支被三模块按依赖顺序包含。
5. 原 `be_asm_obj_view.h` 的字段副本已全部删除；独立 lint 由 `be_standalone.h` + 三个
   真实类型头提供，`selfhost_std_lock` A 三模块独立编译通过（clang/gcc c23）。

### 3.2 删除 `be_asm_obj_view.h` 的时序

1. 2c-0（2c 代码第一小步）：加 `be_shared.h` + `be_cg_types.h` + `be_link_types.h` +
   `be_standalone.h`；`cc/cc.c` 与已有 `be_asm.c`/`be_obj.c`/`be_obj_write.c` 改为 include 新头；
2. 在**删除前**先加临时门禁 `tests/w53_view_drift_lock.py`（已先落 `79af95e`，正/红通过），
   确认当前视图与真实定义逐项一致；然后删除 `cc/cg/be_asm_obj_view.h`（并移除临时锁），
   移除其 `tools/clang_format_files.txt` 条目与 `selfhost_std_lock` D fixture 登记，保持新四头的清单注册；
3. 删除后该临时锁随之退役（或改成 `be_shared.h` 单一定义的总线锁）；`selfhost_std_lock`
   A 独立编译全部新 `.c`、`unsafe_block_lock` 扫描面加 `be_shared.h`（不加
  `be_standalone.h`，其不在 unity 编译面）并保持 408 清单 diff=0；`L` 拼接加入
  `be_shared.h`（原始定义只计一次）。

### 3.3 临时 view drift 门禁草图（`tests/w53_view_drift_lock.py`）

```python
#!/usr/bin/env python3
"""SPLIT-2c 过渡锁：be_asm_obj_view.h 的字段序列必须与真实定义一致；view 删除后退役。"""
import os, re, sys, _bootstrap
ROOT = _bootstrap._R
VIEW = os.path.join(ROOT, "cc/cg/be_asm_obj_view.h")
REAL = {  # 名字 -> (真实文件, 结构体名)（2c-0 后改为 be_shared.h；删除前先跑本锁）
    "Global":    ("cc/cc.c", "Global"),
    "SymState":  ("cc/cc.c", "SymState"),
    "CgState":   ("cc/cc.c", "CgState"),
    "LinkState": ("cc/cg/be_asm.c", "LinkState"),
}
def fields(path, name):
    src = re.sub(r"/\*.*?\*/|//[^\n]*", "", open(path, encoding="utf-8").read(), flags=re.S)
    m = re.search(r"typedef\s+struct(?:\s+\w+)?\s*\{([^{}]*)\}\s*" + re.escape(name) + r"\s*;", src)
    if not m: return None
    # 按顶层 ';' 切字段，压空白；比较字段声明序列（类型/名字/顺序）
    body = m.group(1)
    out = []
    for decl in body.split(";"):
        d = " ".join(decl.split())
        if d: out.append(d)
    return out
bad = []
for name, (rel, real_name) in REAL.items():
    v = fields(VIEW, name)
    r = fields(os.path.join(ROOT, rel), real_name)
    if v is None or r is None or v != r:
        bad.append(f"{name}: view {len(v or [])} fields != real {len(r or [])} fields")
print("W53_VIEW_DRIFT", "PASS" if not bad else "FAIL", "; ".join(bad))
if "--red" in sys.argv:  # 在临时副本改 view 加/删字段 → 必红；原样必绿
    tmp = VIEW + ".red"; open(tmp, "w").write(open(VIEW).read().replace("int size;", "int size; int extra;", 1))
    assert fields(tmp, "Global") != fields(os.path.join(ROOT, "cc/cc.c"), "Global")
    os.remove(tmp); print("W53_VIEW_DRIFT_RED PASS")
sys.exit(1 if bad else 0)
```

（草图按字段声明序列比较，注释/空白不误报；若真实定义含嵌套匿名 struct，可改用
`clang -Xclang -fdump-record-layouts` 或包围花括号解析补全。过渡期挂在 `--tier 0`/
受影响门禁；**view 删除后不得保留双定义**。）

## 四、未迁段夹缝与特殊前置声明（风险表）

| 夹缝 | 方向/内容 | 处理要求 |
|---|---|---|
| 2c 区 → 前端 44–5971 | 外部导入 54 个（Node/Type/parse_ext/float 设置等）；`SymState`/`Global` 类型在共享头 | 共享头只移类型/宏；`SYM` 实例仍在 418、`CG` 仍在 6165；不改前端函数序 |
| 2c-2 → 2c-3（向下游） | `load_mem/load_off/load_glob/store_off` 前向声明在 8544–8549 附近（S2 内） | 保留在原片；若拆文件后 S3 standalone 需声明，放 `be_standalone.h`（extern）或 S3 顶条件化，不给 unity 增加序变化 |
| 2c-2/S3/S4 → float/declit 17804–18567 | `facq/frel/emit_farith_v/emit_flw_v/emit_fsw_v/emit_fcvt_v/emit_fcmp_v/emit_fcvt_raw/emit_fneg_raw/emit_ftruth/emit_fincdec` 定义在 17804 之后；前置声明当前在 8551–8561（S2） | 前置声明原样保留；unity 定义在 cc.c 后段合法；各 `.c` 独立 lint 时在 `#ifndef TRV_BE_ASM_OBJ_UNITY` 用 `extern`（参照 `put_u32` 先例），**不改 unity 序** |
| 2c-4 → HIR loader 15623–17080 | `hirl_is_rec` 定义在 16839（loader 内）；S4 在 11469/13636 有两处前向原型 | 保留两处原型；standalone 需条件 `extern`；若 SPLIT-3 移 HIR loader，需同步共享声明/顺序（2c 本片不迁） |
| HIR loader → 2c-4/2c-2/2c-3 | `gen_func_hir` 调用 `hr_emit_expr`/`hr_wide_of`/`hr_slot_selftest`/`emit_*`/`loc_new`/`scope_new` 等；`lower_function_now` 调 `gen_func`/`gen_func_hir` | 保持 loader 在 2c 后原位；2c 导出名不可改；`lower_function_now` 留在 17512+ |
| 2c-2 ↔ TVO/defer/peephole/float/strings/driver | `cc.c` 2c 外调用 89 个导出（2c-1 4 / 2c-2 58 / 2c-3 23 / 2c-4 4）；TVO 17085+、defer/peep 17512+、float 17804+、strings 18571+、driver 18633+ 全依赖这些原型/静态定义 | 2c 模块 include 位置必须在这些段之前；不得顺手搬上述段；`be_obj.c` 也调用 `rec_getv/rec_text/rec_kind/rec_is_store`（2c-2）——be_obj 在 17801 之前已 include，顺序不变 |
| 2c-4 `gen_func` | 形状悬崖核心（帧/寄存器分配/字符串与指令序列）；`cc.c` 中 `lower_function_now` 和 `_start` 调用、`main` 外驱动 | `gen_func` 整函数留作 2c-4 尾；任何行数/数组/局部变量形状变化（如 `rr[32]`/`b[512]`）必须单独看 `DIAG_ASM rounds`、heap parsed/compiled、steps；`rounds` 目标 6 |

## 五、迁移零新增对账机制（每子片硬门禁）

参照 SPLIT-1b/2b：`tests/unsafe_block_lock.py` 使用 v2 单遍 C 词法扫描器，基线
`unbounded_strfmt=35 / fixed_char_buf=198 / raw_ptr_cast=175`（合计 **408**，零余量）。

每个子片（含 2c-0 共享头）执行：

1. `SCAN_CC` 加入该子片新 `.c`（共享头加入 `be_shared.h`；`be_standalone.h` 不入
   unity 扫描面）——**不能靠漏文件藏行**；
2. 迁前在父提交树生成：`python3 tests/unsafe_block_lock.py --inventory | LC_ALL=C sort > tmp/inv_pre_2cX.tsv`
3. 迁后在新树生成同命令到 `tmp/inv_post_2cX.tsv`；
4. 对 `(category, normalized_line, count)` **全表 `diff -u` 必须 0 行**，且三计数严格
   `35/198/175=408`（`unsafe_block_lock` 正常 + `--red`）；
5. **任意子片若 `unbounded` 出现新增（或任意类别计数变化）→ 立刻停手汇报**，不得改
   基线、不得延后登记、不得用新 prelude 注释/声明规避扫描；P0 延后不等于允许新迁移扩面；
6. 新旧文件同名内容逐字搬移（`// clang-format off`），prelude 只含必要 include/guard/
   standalone externs；任何新增模式行都要在提交前被对账表抓到；
7. 对每个子片同时冻结：`S:cc/cc.c` golden out **`a77de651…`**（仅允许 src 指纹变）、
   自编译产物 **`1,284,919 B / 064dc0ce…`**、`DIFFID` rc=0、`DIAG_ASM rounds=6`、
   `selfhost_heap` 峰值 <33% 且变化有归因（当前 14,265,216 = 28.3794%，growth 0，
   相位 probe 行号对账全过）。

## 六、每子片最小验收门禁与预计风险

### 共同门禁（每片必跑，红即停）

- `python3 tests/run_all_tests.py --tier 0`（14/0）
- `python3 tests/unsafe_block_lock.py`（31/0，408）+ `--red`（46/0）+ 上述 inventory diff 0
- `python3 tests/hir_general_c.py`（106 golden/217+；仅 `S:cc/cc.c` src 变，out a77de）
- `python3 tools/diffid.py <host> <asan>`（rc=0；41 对象同/0 异；4 链接同/0 异；ASan 0）
- `python3 tests/selfhost_l3.py`（固定点 PASS + 29/29 + 23/0；C2 本阶段不跑，记未跑）
- `python3 tests/selfhost_std_lock.py`（自动发现新 `.c` 独立 A-lint + L 拼接 + D）
- `python3 tests/selfhost_heap.py` + `tools/heap_phase_probe.py --big 8192`
  （<33%；峰值/ext/RLX/steps 有归因；`DIAG_ASM` rounds=6）
- 新增 `.c`：clang/gcc `-std=c23 -pedantic -Wall -Wextra -Werror` 独立编译 +
  `clang-format --dry-run --Werror`；`tests/test_script_paths.py`（18/0）
- 受影响锚点套件全绿（含 `--red`）；`safety_rails.py` 4/0 + `--red` 7/0（本轮已把
  `lex_pp.c`+`cc/cg/` 移出段加入其扫描面，基线 5 标签不变）。

### 分片专项与风险

| 子片 | 必跑专项（src 锚点/行为） | 主要风险 |
|---|---|---|
| **2c-0 共享头** | `w53_view_drift_lock.py`（正/红）、`selfhost_std_lock` D/L、`unsafe --inventory`、`hir_general_c`、`diffid`；`cc_ownership_lock --red` | 结构体布局/静态 assert、`static SYM/CG` 实例顺序与 GLOB 输出、类型字符串 L 棘轮、view 删除漏引用/清单 |
| **2c-1 state/global** | `w41d_phase_arena`（`reloc_resolve`/`PA_*`/`pg_*`? 相关段）、`cc_hir_l3`/`cc_hir_verify`、`hir_pass_gate_lock`、`cc_host_matrix`、`c11_c23_cc`、`cc_fparse_edge`、`cc_float_guard`、golden/diffid/L3/heap | 全局地址/字符串布局与 `assign_glob_addrs/gen_glob_data/reloc_resolve` 输出序；`CgState`/`CG` 时序；heap parsed/ext |
| **2c-2 record/emit** | `cc_itab_lock`、`cc_relax_fixpoint`、`cc_trampo`、`w41b_hash_slabs`、`w41c_offchk_lh`、`w41d_phase_arena`、`w51b_postasm_reclaim`、`emitf_text_lock`、`cc_hir_spec_lock`、`cc_hir_verify_lock`、`hir_pass_gate_lock`、`cc_ownership_lock`、`hir_ast_boundary_lock` | 记录/atom 分配与堆形状悬崖、`rounds`、错误诊断/行号、R-2 标签（迁移不可新增）、前向 float/S3 原型与独立 lint |
| **2c-3 eval** | `cc_float_guard`（59/59 + `--red`）、`cc_fparse_edge --red`（13/13）、`hir_pass_gate_lock`、`slot_walk_merge_lock`、`hir_type_annot_lock`、`w41d_phase_arena`、`cc_host_matrix`、`cc_fparse_edge`、`cc_ownership_lock` | 表达式/寄存器分配/初值与 `eval` 分支顺序、字符串表/输出字节、`emit_f*` 前置声明、`rounds`/heap |
| **2c-4 HIR/gen_func** | `hir_ast_boundary_lock`、`hir_backend_purity_lock`、`hir_pass_gate_lock`、`hir_dual`、`hir_general_c`、`cpp_ir_dual`、`hir_type_annot_lock`、`slot_walk_merge_lock`、`cc_hir_l3`、`cc_hir_verify_lock`、`w41d_phase_arena`、`w51b_postasm_reclaim`、`w53_driver_p0/p1`、`w53_hir_oracle`、`cc_fparse_edge`/`cc_float_guard` | 最大片（4,227 行/87 函数）：`gen_func` 帧/寄存器/槽/代码形状、`hr_*` 与 `hirl_is_rec` 跨 loader 前向、`hr` 纯度锁计数、HIR/双轨/C++ 产物字节 |

### 排期口径（钉死）

- **P0 (+5 unbounded)**、**C2**、**308 全量** 仍后置到 SPLIT-2c 完成后的统一收口点；
  2c 期间只跑上述定向门禁与 `--tier 0`，不把 P0 修复夹带进迁移。
- 每个子片独立 commit；若任一子片出现 golden out 变化、diffid 非 0、unsafe 清单
  diff 非 0（尤其 `unbounded` 增加）、heap/rounds 无法解释漂移、或 `safety_rails`
  真实护栏变弱 → **立即停手汇报，等待批准**。
- 本设计仅为只读方案；**下一步停在改动 `cc/cc.c` 之前等待用户批准 SPLIT-2c**。

## 七、2c-0 实施记录（2026-12-26）

- 实际落地头：`be_shared.h`（`cc.c:44`）、`be_cg_types.h`（`cc.c:5591`）、`be_link_types.h`
  （`be_asm.c` 原位）、`be_standalone.h`（仅 standalone extern）；**原因**：匿名 typedef
  `__anonN` 按解析序编号，单头提前 CgState/LinkState 会把 `S:cc/cc.c` golden out 从
  `a77de651…` 改成 `993c8f30…`；位置锚定后 out 保持 `a77de651…`。
- 先落 `79af95e`（`tests/w53_view_drift_lock.py`，字段序列 Global/SymState/CgState/LinkState
  全等 + `--red` 注入必红），随后删除 `be_asm_obj_view.h` 与临时锁。
- 迁移对账：`unsafe_block_lock` 扫描面 51 文件，`(category, normalized_line, count)` 362 行
  diff=0，模式 35/198/175=408；`--red` 46/0。
- 门禁：golden 217/0（仅 `S:cc/cc.c` src `ff2d8112…→9d690c62…`，out 同）；diffid rc0
  （41/41、4/4、ASan0、自编译 1,284,919 B/`064dc0ce…`）；L3 固定点 PASS 29/29+oracle23；
  heap 17/0 峰值 14,276,961=28.4028%（+11,745，growth 0）；master key `c1c6135d…`，
  steps 60,340,931,195；`DIAG_ASM` rounds=6/NRLX=1517；`selfhost_std_lock` 237/0；
  tier0 14/0；三新 `.c` clang/gcc c23 + clang-format 通过；其余锚点门禁已复跑。
- 未跑：C2 / 308 全量 / hermetic（仍后置）；未推送 2c-0 本地提交。

## 八、2c-1 实施记录（2026-12-26）

- `cc/cg/be_cg_state.c`（163 行）从 `cc/cc.c` 原位迁出 `static CgState CG` 与 6 个函数：
  `vmt_var_of`、`gcl_lower_walk`、`gcl_lower_globals`、`assign_glob_addrs`、`gen_glob_data`、
  `reloc_resolve`；`cc/cc.c` 18,719→18,580 行，src `dc49ddda27385703`；五项棘轮不变
  （15/0/8/0/15）。
- **第二次匿名 typedef 悬崖**：`be_cg_state.c` 只能含 `be_shared.h` + `be_cg_types.h`，
  不能含 `be_link_types.h`——否则 `Label/LHash/LinkState` 的匿名 typedef 被提前到 5592 行，
  `S:cc/cc.c` out 从 `a77de651…` 变为 `f8cec720…`；去掉该 include 后恢复 `a77de651…`。
  `cc.c` 在 include 点用 `#define TRV_BE_ASM_OBJ_UNITY 1` 包裹以跳过 standalone；
  `be_cg_state.c` 独立编译用 `TRV_BE_VIEW_NO_CG`/`TRV_BE_VIEW_NO_LINK` +
  `TRV_BE_VIEW_PROTOS_STATE`（13 个 extern + `GBASE`/`AMP_SHARED_SZ` fallback）。
- 清单/门禁同步：`unsafe_block_lock` 扫描面 52 文件；`selfhost_std_lock` D fixture/L 拼接加
  `be_cg_state.c`；`cc_gcl.py` 源拼接 + 变异按 owning 文件（`cc.c`/`be_cg_state.c`），flat-copy
  构建补 `-I d2`；`field_audit.py` 扫描面补 unity 模块（修 L7 误报 `Global.strinit` 僵尸）；
  `w51b_block_profile.py` 新文件 id 12；`cc_hir_verify_lock`/`cc_hir_spec_lock --red` 的 flat-copy
  构建补 `-I d`/`-I d2`；`golden` 仅更新 `S:cc/cc.c` src。
- 迁移对账：`unsafe_block_lock` 362 行清单 diff=0，模式 35/198/175=408；正 31/0、`--red` 46/0。
- 门禁：golden 217/0（record+normal；仅 `S:cc/cc.c` src `9d690c62…→dc49ddda…`，out
  `a77de651…` 逐字节不变）；diffid rc0（42 输入/41 接受/41 同 0 异；链接 4/4/0；ASan 0；
  自编译 1,284,919 B/`064dc0ce…`）；L3 固定点 PASS + stage1/stage2 29/0 + oracle 23/0；
  heap 17/0 峰值 14,280,480=28.4098%（+3,519，growth 0）；master key
  `4af51d00d3a8d5d059015784`，steps 60,346,030,936（+5,099,741/+0.00845%），walls 505.76s；
  相位 probe：parse brk 31,057,291、ext 134,658→141,678（+7,020）、postasm maxhole 92,106、
  大请求 11 站点/87 事件/grew 41/10,881,612、行号对账全过；`DIAG_ASM` rounds=6/idx=296,942/
  NRLX=1517/NLAB=23,039/NREC=307,203；`selfhost_std_lock` 239/0；tier0 14/0；clang/gcc c23
  独立编译与 clang-format 通过；w41d 23/0+red7/0、w41_streaming 18/0+red12/0、cc_gcl 48/0+
  red56/0、safety 4/0+red7/0、cc_itab 84/0、cc_relax 80/0+red3/3、cc_trampo 15/0+red3/3、
  HIR 锁正/红（verify 34/51、spec 14/18、pass_gate 7/8、l3 23/0）、w41b/w41c_off/w51b/w41c_atom、
  emitf/musl/test_script_paths/cc_host_matrix/c11_c23/w53_driver/fparse/float_guard/hir_ast/
  hir_purity/hir_type_annot/slot_walk/ownership/selfhost_build 均通过。
- 未跑：C2 / 308 全量 / hermetic（仍后置）；未推送 2c-1 本地提交。

## 九、2c-2 实施记录（2026-12-26）

- `cc/cg/be_cg_record_emit.c`（2,265 行）从 `cc/cc.c:5596–7830` 逐字迁出记录/原子/校验/发射/
  寄存器分配/位运算/聚合护栏段（148 函数）；`cc/cc.c` 18,580→16,348 行，src
  `749d37eb334f4853`；五项棘轮不变（15/0/8/0/15）。模块只含 `be_shared.h`/`be_cg_types.h`/
  `trirv_isa.h`（均已有 include guard，不改解析序），不含 `be_link_types.h`；unity include 点用
  `TRV_BE_ASM_OBJ_UNITY` 包裹；standalone 用 `TRV_BE_VIEW_NO_LINK`/`NO_ATOM` +
  `TRV_BE_VIEW_PROTOS_RECORD`（11 个 extern），clang/gcc c23 通过。
- 测试/工具同步：新增 `tests/_ccsrc.py`（按 `cc.c` 引号 include 原位展开 unity 源文本；
  单 hunk 快路径 + 多 hunk 行级 diff 把变异写回 owning 文件，并重置模块基线避免连续变异
  互相污染）；`cc_gcl`/`emitf_text_lock`/`slot_walk_merge_lock`/`hir_pass_gate_lock`/
  `cc_hir_l3`/`cc_hir_spec_lock`/`cc_hir_verify_lock` 与 float 源扫描测试改读 unity 视图；
  `unsafe_block_lock` 53 文件、`selfhost_std_lock` D/L、`safety_rails`、`coverage_gate`、
  `clang_format_files`、`field_audit`、`w51b_block_profile` id13 与各锚点模块清单同步。
- 迁移对账：`unsafe_block_lock` 362 行清单 diff=0，模式 35/198/175=408；正 31/0、`--red` 46/0。
- 门禁：golden 217/0（record+normal；仅 `S:cc/cc.c` src `dc49ddda…→749d37eb…`，out
  `a77de651…` 不变）；diffid rc0（42/41/41 同 0 异；链接 4/4/0；ASan 0；自编译 1,284,919 B/
  `064dc0ce…`）；L3 固定点 PASS + stage1/stage2 29/0 + oracle 23/0；heap 17/0 峰值
  14,287,635=28.4240%（+7,155，growth 0）；master key `ff0ff4efa45726262817cd01`，
  steps 60,345,826,536（−204,400/−0.00034%），walls 517.63s；相位 probe：parse brk 31,063,051、
  ext 134,838→141,858（+7,020）、postasm maxhole 92,106、大请求 11 站点/88 事件/grew 42/
  10,766,916、行号对账全过；`DIAG_ASM` rounds=6/idx=296,942/NRLX=1517/NLAB=23,039/NREC=307,203；
  `selfhost_std_lock` 241/0；tier0 14/0；w41d 23/0+red7/0、w41_streaming 18/0+red12/0、
  cc_gcl 48/0+red56/0、safety 4/0+red7/0、cc_itab 84/0、cc_relax 80/0+red3/3、cc_trampo
  15/0+red3/3、HIR 锁正/红（verify 34/51、spec 14/18、pass_gate 7/8、l3 23/35）、emitf 5/0、
  slot_walk PASS、w41b/w41c_off/w51b/w41c_atom、fparse 69/0+red13/13、float_guard 59/59、
  cc_host_matrix 15/0、c11_c23 40/0、hir_ast/hir_purity/hir_type_annot/ownership/selfhost_build
  均通过；float 源扫描测试正/红（arith 13/13、convert 58/6、type_sep 16/22、fmem 35/45、
  freg 22/30、fval 52/62、fcompound 9/9、ftruth 6/6、fneg 3/3）通过。
- 额外抽查：`cc_b4e_contract`/`cc_f2bool`/`cc_fcmp_emit` 的 `--red` 仍有既有红（`cc_f2bool`
  锚点计数 2、`cc_b4e` M6 锚点计数 2 在 2c-1 源码即已存在；未改其判据，留待独立处理）。
- 未跑：C2 / 308 全量 / hermetic（仍后置）；未推送 2c-2 本地提交。

## 十、2c-3 实施记录（2026-12-26）

- `cc/cg/be_cg_eval.c`（2,866 行）从 `cc/cc.c:5599–8428` 逐字迁出类型推导/左值寻址/eval/
  gen_stmt/collect_decls/调用分析段（83 函数）；`cc/cc.c` 16,348→13,521 行，src
  `e47ef2d8d4fe739d`；五项棘轮不变（15/0/8/0/15）。模块含 `be_shared.h`/`be_cg_types.h`/
  `trirv_isa.h`/`ctx.h`（均已有 include guard，不改解析序），不含 `be_link_types.h`；
  standalone 条件包含 `type.c` 取得完整 `Type` 定义，`TRV_BE_VIEW_PROTOS_EVAL` 64 个
  extern + `AST_DEPTH_MAX`/`CMPD_MAX_SITES`/`CONV_I2F`/`CONV_F2I`/`TRV_FLT_MARK` fallback；
  补 `eval_r`/`gen_stmt_r`/`gen_init_at`/`expr_type_adt`/`has_any_call` static 前向声明；
  clang/gcc c23 通过。
- 测试同步：`_ccsrc.py` 展开加 `be_cg_eval.c`；float 源扫描测试（b4e/f2bool/f2i/fcmp/
  fcompound/ftruth/fneg/float_literal/float_narrow_threeway 及 arith/convert/type_sep/fmem/
  freg/fval）改读 unity 视图并按 owning 文件变异；`cc_decl_mix`/`cc_alnd`/`w52_srcloc`/
  `w52_sourcemap`/`w52_lex_kernel`/`w51_token_stream`/`hir_type_annot_lock` 改读 unity 视图；
  `unsafe_block_lock` 54 文件、`selfhost_std_lock` D/L、`safety_rails`、`coverage_gate`、
  `clang_format_files`、`field_audit`、`w51b_block_profile` id14 与各锚点模块清单同步。
- 迁移对账：`unsafe_block_lock` 362 行清单 diff=0，模式 35/198/175=408；正 31/0、`--red` 46/0。
- 门禁：golden 217/0（record+normal；仅 `S:cc/cc.c` src `749d37eb…→e47ef2d8…`，out
  `a77de651…` 不变）；diffid rc0（42/41/41 同 0 异；链接 4/4/0；ASan 0；自编译 1,284,919 B/
  `064dc0ce…`）；L3 固定点 PASS + stage1/stage2 29/0 + oracle 23/0；heap 17/0 峰值
  14,314,500=28.4774%（+26,865）；master key `2608701de2f737e711dde715`，steps
  60,360,149,674（+14,323,138/+0.0237%），walls 566.59s；**降低后增长 17,514 tryte
  （0.03 点）**，门禁 E 阈值 1,594,323 内；相位 probe：parse brk 31,072,807、ext
  135,468→142,488（+7,020）、postasm maxhole 105,264、大请求 11 站点/89 事件/grew 43/
  10,615,896、行号对账全过；`DIAG_ASM` rounds=6/idx=296,942/NRLX=1517/NLAB=23,039/
  NREC=307,203；`selfhost_std_lock` 243/0；tier0 14/0；w41d 23/0+red7/0、w41_streaming
  18/0+red12/0、cc_gcl 48/0+red56/0、safety 4/0+red7/0、cc_itab 84/0+red102/0、cc_relax
  80/0+red3/3、cc_trampo 15/0+red3/3、HIR 锁正/红（verify 34/51、spec 14/18、pass_gate
  7/8、l3 23/35）、emitf 5/0、slot_walk PASS、w41b/w41c_off/w51b/w41c_atom、fparse
  69/0+red13/13、float_guard 59/59、cc_host_matrix 15/0、c11_c23 40/0、w53_driver p0/p1/
  oracle、hir_ast/hir_purity/hir_type_annot/ownership/selfhost_build/test_script_paths
  均通过；float 源扫描测试正/红（arith 13/13、convert 58/6、type_sep 16/22、fmem 35/45、
  freg 22/30、fval 52/62、f2i 16/3、fcompound 116/9、ftruth 34/6、fneg 24/3、literal
  13/21、narrow 23/2）通过。
- 额外抽查：`cc_b4e_contract`/`cc_f2bool`/`cc_fcmp_emit` 的 `--red` 仍有既有红（未改其
  判据，留待独立处理）。
- 未跑：C2 / 308 全量 / hermetic（仍后置）；未推送 2c-3 本地提交。

## 十一、2c-4 实施记录（2026-12-26）

- `cc/cg/be_cg_hir.c`（4,264 行）从 `cc/cc.c:5602–9830` 逐字迁出 HIR 形状/树检查、`hr_*`
  降低/发射、`gen_func` 段（87 函数）；`cc/cc.c` 13,521→9,295 行，src
  `edcf997a23b914e3`；五项棘轮不变（15/0/8/0/15）。模块含 `be_shared.h`/`be_cg_types.h`/
  `trirv_isa.h`/`hir.h`/`ctx.h`（均已有 include guard，不改解析序），不含 `be_link_types.h`；
  standalone 条件包含 `type.c` + `hir.c` 取得完整 `Type`/`HirCtx` 定义，`EVAL`+`HIR` 两组
  extern 补齐跨片依赖，`hirl_is_rec` 前向声明留待后段定义；clang/gcc c23 通过。
- 测试同步：`_ccsrc.py` 展开加 `be_cg_hir.c`；`hir_ast_boundary_lock`/`hir_backend_purity_lock`
  改读 unity 视图；`unsafe_block_lock` 55 文件、`selfhost_std_lock` D/L、`safety_rails`、
  `coverage_gate`、`clang_format_files`、`field_audit` 与各锚点模块清单同步。
- 迁移对账：`unsafe_block_lock` 362 行清单 diff=0，模式 35/198/175=408；正 31/0、`--red` 46/0。
- 门禁：golden 217/0（record+normal；仅 `S:cc/cc.c` src `e47ef2d8…→edcf997a…`，out
  `a77de651…` 不变）；diffid rc0（42/41/41 同 0 异；链接 4/4/0；ASan 0；自编译 1,284,919 B/
  `064dc0ce…`）；L3 固定点 PASS + stage1/stage2 29/0 + oracle 23/0；heap 17/0 峰值
  14,388,372=28.6244%（+73,872）；master key `3179be92e00021e04953c699`，steps
  60,370,417,969（+10,268,295/+0.0170%），walls 551.84s；**降低后增长 87,732 tryte
  （0.17 点）**，门禁 E 阈值 1,594,323 内；相位 probe：parse brk 31,079,242、ext
  135,648→142,668（+7,020）、postasm maxhole 95,814、大请求 11 站点/90 事件/grew 40/
  11,174,994、行号对账全过；`DIAG_ASM` rounds=6/idx=296,942/NRLX=1517/NLAB=23,039/
  NREC=307,203；`selfhost_std_lock` 245/0；tier0 14/0；w41d 23/0+red7/0、w41_streaming
  18/0+red12/0、cc_gcl 48/0+red56/0、safety 4/0+red7/0、cc_itab 84/0+red102/0、cc_relax
  80/0+red3/3、cc_trampo 15/0+red3/3、HIR 锁正/红（verify 34/51、spec 14/18、pass_gate
  7/8、l3 23/35）、emitf 5/0、slot_walk PASS、w41b/w41c_off/w51b/w41c_atom、hir_dual
  765/0、cpp_ir_dual 1061/0、fparse 69/0+red13/13、float_guard 59/59、cc_host_matrix 15/0、
  c11_c23 40/0、w53_driver p0/p1/oracle、hir_ast/hir_purity/hir_type_annot/ownership/
  selfhost_build/test_script_paths 均通过；float 源扫描测试正/红（arith 13/13、convert
  58/6、type_sep 16/22、fmem 35/45、freg 22/30、fval 52/62、f2i 16/3、fcompound 116/9、
  ftruth 34/6、fneg 24/3、literal 13/21、narrow 23/2）通过。
- 额外抽查：`cc_b4e_contract`/`cc_f2bool`/`cc_fcmp_emit` 的 `--red` 仍有既有红（未改其
  判据，留待独立处理）。
- 未跑：C2 / 308 全量 / hermetic（仍后置）；SPLIT-2c 四子片迁移完成但最终收口/推送未做。

## 十二、SPLIT-2c 最终收口（2026-12-26）

- **收口门禁实测**：
  - **C2 全量自编译**（`TRV_PA_SELF_COMPILE=1 python3 tests/w41d_phase_arena.py`，日志 `tmp/c2_2c_final.log`）：
    `W4.1d Phase Arena 锁：26 PASS / 0 FAIL`；毒化关 59,951,558,676 步、毒化开
    60,370,767,821 步，开销比 1.006992464，两次自编译 `.trv` 逐字节一致。
  - **hermetic 自举**（`TRV_L3_HERMETIC=1 python3 tests/selfhost_l3.py`，日志
    `tmp/hermetic_2c_final.log`）：`L3 hermetic：运行库 stage0≡stage1≡stage2h；
    self2h≡self3h 逐字节一致（1284919 B）+ 样例/拒绝 PASS`。
  - **全量门禁**（`TRV_GATE_FULL=1 sh tools/ci_local.sh`，日志 `tmp/full_gate_2c_final.log`）：
    `合计 308 套，用时 537.6s：PASS 308，FAIL 0，XFAIL 0，XPASS 0，TIMEOUT 0，MISS 0`；
    其中 `W4.1 细块视图行为锁 18/0`、`W4.1d Phase Arena 锁（默认口径）23/0`、`hir_dual 765/0`、
    `cpp_ir_dual 1061/0`、`selfhost_std_lock 245/0`、`unsafe_block_lock 31/0`。
- **全量首次运行暴露并修复的构建/测试路径漂移**（均与 SPLIT-1b/2c 搬迁相关，非语义回归）：
  - `beab850`：`cc/cc_backend.py` 补 `-I cc` 与宿主 `<stdckdint.h>` 转发头，并把 `DEPS`
    改为递归展开 unity include 闭包（旧列表只盯 `cc.c/type.c/type.h`，陈旧 `cc/trirv_cc`
    掩盖了 `cc/lex/lex_pp.c` 找不到 `wide.h` 的缺口）。
  - `d4b9b5b`：9 个套件的直接构建/源码扫描同步——`hir_selftest`、`cc_include_dotdot`、
    `cc_float_parse`、`cc_float_threeway`、`cc_const_eval`、`selfhost_compile`、
    `tcc_case_biglit`、`lex_escape`（guest 编译器补 `-I cc`）；`cc_float_parse`/
    `cc_float_threeway`/`cc_include_dotdot` 改读 `_ccsrc.read_unity`；
    `tools/hir_fallback_survey.py` 插桩前展开 unity 源并修复 `mask()` 行注释跨行状态；
    重生成 `cpp/c/SELFHOST-GAP-MATRIX.md`（37 行 / 0 RED）。
- **收口状态**：2c-0..2c-4 迁移提交 + 上述两笔修复 + 本笔账本/文档提交随
  `origin/cpp-frontend` 推送；golden out `a77de651…` 未变，`S:cc/cc.c` src
  `edcf997a23b914e3`、9,295 行；未改 `cc/hir.h`/`cc/hir.c`/HIR 私有编码/ABI；未夹带 P0。
