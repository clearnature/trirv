# SPLIT-CC SPLIT-2a：be_trirv 只读边界盘点（2026-12-25）

状态：**只读盘点完成（2026-12-25 SPLIT-2a 快照）；后续 SPLIT-2b 已按方案 A 落地，见
[`split-cc-be-trirv-result.md`](split-cc-be-trirv-result.md)**。盘点快照：
`origin/cpp-frontend == HEAD == 88e586f`（备份已推）；`cc/cc.c` **20,955 行**，
sha256_16 `e98fbe4ab03b0bcc`；`cc/lex/lex_pp.c` 1,589 行（SPLIT-1b，`868a26f`；
扫描器加固 `88e586f`）。依据：[`rfc-w53-split-cc.md`](../rfc/rfc-w53-split-cc.md)、
[`w53-t14-trirv-cxx-splitcc.md`](w53-t14-trirv-cxx-splitcc.md)、
[`split-cc-lex-pp-boundary.md`](split-cc-lex-pp-boundary.md)。

## 一、结论摘要

- **不采用单文件 `be_trirv.c` 迁出**。候选后端带若按当前分段连续取 `cc/cc.c:6418–20274`
  为 **13,857 行 / 484 函数**；再算上早置的 ISA/编码前缀 `35–482` 为 **14,305 行 / 512 函数**
  （占现文件 68.3% 行、762 个顶层函数中的 67.2%）。该带不是纯后端：内含 HIR 模块装载器
  （1,458 行/60 函数）、TF45/declit 与浮点共享块（764 行/45 函数）、TVO/前端 lowering/peephole/
  字符串布局等混合块；整带仍 import 67 个区段外函数、跨 12 组状态。一次性搬走会把这些
  跨界耦合与全部锚点变更压在一笔里，风险高于 SPLIT-1b（1,558 行）。
- **建议拆成 2 个子片**，先做低耦合、形状悬崖集中的汇编/目标/写出片：
  1. **SPLIT-2b `be_asm_obj`（推荐先做）**：ISA/编码前缀 + 标签/`asm_line` + TVO + 程序/符号
     编码/弛豫 + `assemble_all`/`write_trv2`，合计 **2,053 行 / 71 函数**（不含 TVO 时为
     **1,636 行 / 57 函数**）。暂不夹带 `18450–18753`（defer/lower/relabel/peephole）、
     `19010–19773` 共享浮点块、`20212–20274` 字符串布局。
  2. **SPLIT-2c `be_codegen`（第二片，先做前置接口再动）**：`6418–16068` 代码生成/寄存器
     分配/记录/发射，**9,651 行 / 324 函数**。该片本身体量仍大且 52 import / 89 export、
     与前端共享 82 个 `CG` 字段与 37 个 `SYM` 字段；不应作为单笔盲搬，建议先完成
     `Node`/`SymState`/`CgState` 共享声明或再分内部小笔。
- 新文件放 **`cc/cg/`**（现有 `SUBSYSTEM_DIRS = ("ctx","lex","type","sema","hir","cg")` 已自动发现），
  不要新建 `cc/be_trirv/` 目录（否则还要改 `SUBSYSTEM_DIRS`/`CORE_SOURCES` 口径）。

## 二、行号/函数职责分区（`cc/cc.c` 20,955 行）

前缀/包含：`arena.c/type.c/hir.c`（27–29）、`ctx.c`（32）、`lex/lex_pp.c`（486）、
`declit.c`（19191）。下列行号均为当前快照（`88e586f`）。

| 区块 | 行号 | 行数 | 顶层函数 | 职责与代表函数 |
|---|---:|---:|---:|---|
| ISA/编码前缀 | 35–482 | 448 | 28 | `AsmState ASM`（79–124）、`p3/putf/enc*`、TC 压缩、`ITAB`/`REGTAB`/`FRTAB`、`asm_paren_reg/asm_imm_reg/regname` |
| 前端/AST/解析/类型/初值 | 490–6417 | 5,928 | 242 | `Node`/`SYM`（724–864）、parser/declarator/const_eval/init_encode；**不属本片** |
| Cg 状态与全局布局 | 6418–6753 | 336 | 6 | `LocVar/VmtVar`、`CgState CG`（6454–6611）、`vmt_var_of`、`gcl_lower_*`、`assign_glob_addrs`/`gen_glob_data`/`reloc_resolve` |
| 记录/验证/发射/基础分配 | 6754–8611 | 1,858 | 126 | record/atom/raw、`rec_text/rec_from_line`、`rec_block_*`/`rec_concat_blocks`、HIR record 验证 L1/L2/L3（7215–8006）、`emit_*`、`lbl`/`newlbl`、`pp_set`/regalloc/scope/loc/`load_imm*` |
| 位运算/聚合护栏 | 8612–9009 | 398 | 22 | `emit_shl_k/shr_k`、`collect_fn_consts`、`float_slot_node_need`、`untyped_agg_*` |
| 类型/eval/gen/HIR lowering | 9010–16068 | 7,059 | 170 | `expr_type_calc/adt`、`eval*`、`gen_stmt*`、`collect_decls`、`gen_func`（15782–16066）；`hir_*`/`hr_*`（11847–15751）与发射器重叠 |
| HIR 模块消费/装载 + `gen_func_hir` | 16069–17526 | 1,458 | 60 | `HIR_INPUT_MODE`、`hirl_*` 文本装载/形状检查、`hirl_main`、`gen_func_hir`（17292–17525） |
| 汇编/链接/混合 | 17527–19009 | 1,483 | 49 | `LinkState LINK`（17537–17598）、`lt_at`/`find_label`/`alias_*`、`asm_line`（17735–18019）、`tvo_*`（18030–18446）、`defer_*`/`lower_function_now`/`relabel_fns_order`、`peephole`、`pg_*`/`sym_*`/`rec_encode`/`rlx_decide_pass` |
| TF45/declit/浮点共享 | 19010–19773 | 764 | 45 | TriBn/TF45 编码、`#include "declit.c"`（19191）、`trv_dec_to_tf45`/`fparse_diag`、`s_fval`/`s_ival`、`emit_f*`、selftests |
| assemble_all/writer/字符串 | 19774–20274 | 501 | 6 | `assemble_all`（19774–20011）、`tc_getf`、`PA_WRITE`（20035）、`write_trv2`（20036–20212）、`strings_walk/collect/layout`（20212–20274） |
| 驱动/闸门/`main` | 20275–20955 | 681 | 8 | `put_u32`、AST release/深度、`cx_init`（20415–20453）、`main`（20455–20953） |

后端相关总带：`6418–20274` = **13,857 行 / 484 函数**；加 ISA 前缀 = **14,305 / 512**。
其中明确不属于 `be_trirv` 核心的混合块：HIR 装载器 `16069–17526`（建议随 SPLIT-3）、
共享浮点/declit`19010–19773`、驱动 `20275–20955`（SPLIT-5）、以及下面列出的
`18450–18753`/`20212–20274` 前端/优化/字符串函数。

## 三、推荐切法与理由

### 3.1 SPLIT-2b `be_asm_obj`（先做）

> **落地校正（2026-12-25）**：实际按用户裁决的方案 A 执行——为保 `.trvo` 解析序（golden out
> `a77de…` 不变）且禁用单文件多段 `#ifdef`，按物理连续区间拆为 `cc/cg/trirv_isa.h`（35–482）、
> `be_asm.c`（17527–18019）、`be_obj.c`（18737–19009）、`be_obj_write.c`（19774–20212），
> 四处原位单次 `#include`，**TVO（18030–18446）与中间未迁段原地留 `cc/cc.c`**。
> 详见 [`split-cc-be-trirv-result.md`](split-cc-be-trirv-result.md)；下面候选表/含 TVO 的 2,053 行
> 数字保留为 SPLIT-2a 快照与后续 `opt` 切片参考。

建议迁出以下函数级区段（路径 `cc/cg/be_asm.c`，配套内部头）：

| 区段 | 行号 | 行数 | 函数数 | 内容 |
|---|---:|---:|---:|---|
| ISA/编码前缀 | 35–482 | 448 | 28 | ISA 常量、`ASM`、编码器、指令/寄存器表、操作数 helper |
| 标签/`asm_line` | 17527–18019 | 493 | 14 | `lt_at`、哈希/标签、`alias_*`、`find_label`、`asm_line` |
| TVO 对象导入/导出 | 18030–18446 | 417 | 14 | `tvo_*`、`tvo_import`（可选；见下） |
| 程序块/符号/编码/弛豫 | 18754–19009 | 256 | 12 | `pg_*`、`sym_emit*`、`sym_parse*`、`asm_txt_count`、`rec_label_slot`、`rec_encode`、`rec_is_jump`、`rlx_decide_pass` |
| `assemble_all`/`write_trv2` | 19774–20212 | 439 | 3 | `assemble_all`、`tc_getf`、`write_trv2` |

- **含 TVO**：**2,053 行 / 71 函数**；外部函数 import 19、外部状态 4（`CG/SYM/CX/HIR_STR_BASE`）。
- **不含 TVO（更小首步）**：**1,636 行 / 57 函数**；外部函数 import 14、外部状态 3
  （`CG/SYM/HIR_STR_BASE`）。TVO 的 `global_add/global_find/nnew/struct_type_cb/symfn_*`
  都是前端接口；若首片要零前端耦合，可把 TVO 留到后续 `obj` 小笔。**推荐首片先按含 TVO
  的完整 `obj` 方案评估，若审批保守则先落不含 TVO 版本**。
- 理由：低层确定性强、AST 依赖少（去掉 TVO 后几乎不碰 `Node`）；`asm_line`/`assemble_all`/
  `rlx_mark2` 这些源码形状/堆悬崖集中于此，便于用 `diffid`+`selfhost_heap`+`DIAG_ASM`
  单独盯住；与 SPLIT-1b 同量级（约 1.6–2.1k 行）。
- **明确不随 2b 迁**：
  - `18450–18670` `defer_*`/`lower_function_now`/`relabel_fns_order`（前端流式下降；`lower_function_now`
    调用 `gen_func` 并做 AST 回收；应留到 2c/SPLIT-4 接口）；
  - `18671–18735` `peephole`（优化原型，归 SPLIT-3 `opt`）；
  - `19010–19773` 浮点/declit 共享块（`trv_dec_to_tf45` 是 lexer 依赖、`s_fval/s_ival`
    是静态初值依赖、`emit_f*` 是 codegen 依赖）；
  - `20212–20274` `strings_walk/collect/layout`（前端字符串布局，涉及 `Node`/`SYM.GLOBS`）；
  - `20275–20955` 驱动/`main`（SPLIT-5）。
- 该片跨段符号全表见 §四；锚点影响见 §五；验收门见 §六。

### 3.2 SPLIT-2c `be_codegen`（第二片，需前置）

- 范围建议 `6418–16068`（**9,651 行 / 324 函数**；若把 `gen_func_hir` 从 HIR 区拆出，需与
  SPLIT-3 共同审批，不在本片自动夹带）。
- 组成：`CgState`/全局布局 336 行 + record/emit/基础分配 1,858 + 位运算/护栏 398 +
  类型/eval/gen/HIR lowering 7,059。包含 `rec_*`、`atom_*`、`emit_*`、`eval*`、`gen_stmt*`、
  `gen_func`、`hr_*`/`hir_verify_*` 等。
- **为什么不能直接单文件搬**：需 `Node`（`cc/cc.c:490+`）、`SymState`（724–864）、
  `CgState`（6454–6611）等共享定义才能独立编译；2c 自身 import **52** 个区段外函数、
  export **89** 个函数，并与前端/驱动共享 `CG` 82 个、`SYM` 37 个多区字段（见 §四）。
- 建议：在 2b 稳定后，先单独做 **共享声明/状态接口**（不改变布局；或先只做
  `CgState`+`Node`/`SymState` 声明头），再把 2c 分两笔落：record/emit/regalloc 基础
  （约 `6418–9009`，扣除 HIR verify 交 SPLIT-3）与 eval/gen/lowering；不要一笔盲搬 9.6k 行。
- `16069–17526`（`hirl_*` 装载器 + `gen_func_hir`）建议随 SPLIT-3 `hir`；它是完整 HIR 文本
  消费者，且 `gen_func_hir` 依赖 `hirl_*` 的辅助函数，拆开会产生额外接口。

## 四、跨段符号（全部 / 按切片）

### 4.1 全局状态（定义位置、跨区共现）

- `ASM`（`AsmState`，79–124）— 15 个字段跨区（`ASM_FINAL`/`OUT_FMT_TRV2`/`RLX_*`/
  `UNDEF_LBLS`/`BADOP/BADREG` 等）；`2b` 若移动 ISA 前缀则一起移动，驱动 `cx_init`/main
  与 `lex_pp` 弱别名路径仍需可见。
- `CG`（`CgState`，6454–6611，`CG` 6611）— 原始字段名 121 个，**82 个跨区共现**：
  `LOC/NLOC/NSCOPE/CUR_SCOPE/TPOOL/TDN/TN/FDN/PP_POOL/USEDREG/CUR_FRAME/FUNC_*`,
  `REC_SLABS/RECF_SLABS/BLOCKS/FBLOCKS/NREC/NRAW/NATOM/ATOM_*`, `STRSEG/STRLEN/NSTR/STRBASE/
  STRSEG_START/GLOB_END/OCC_*/TVO_G*`, `LBL_SEQ_*`, `PEND_UNDEF_*`, `IS_TRVO`, `GOTOL/GOTOG` 等。
  2c 定义它，2b/浮点/前端/驱动都读写；这是最重的状态耦合点。
- `SYM`（`SymState`，724–864，`SYM` 864）— 87 个字段名，**37 个跨区共现**
  （`FNS/GLOBS/RELOC/NGLOB/NFN/NRELOC/PROTOS/PROTNP/EXT_POOL/VMT/VOLP` 等）；前端拥有，
  2b（`write_trv2` 遍历 `GLOBS`、`tvo_import` 写 `RELOC`）与 2c/驱动大量读取。
- `LINK`（`LinkState`，17537–17598，`LINK` 17598）— 34 个字段名，**10 个跨区**
  （`ALIAS_*`、`TVO_*`、`LBL_H/PL_H`、`NLAB/NPLAB`、`SYM*` 等）；2b 定义，驱动/2c 读取。
- `PA_LABEL`（17615，`Arena`）、`LT_BLK/LT_N`（17607–17608）、`PG_BLK/PG_N`（18751–18752）、
  `PA_WRITE`（20035）— 2b 自己所有，但 `main` 在 `cx_init`/`reloc_resolve`/write 结束处
  reset（`20828`、`20913`），需导出 `ASM`/`LINK`/`PA_LABEL`/`PA_WRITE`。
- 2c 内部/相关：`HIRV`/`HIRV_DG_*`、`hir_l1_checked`/`hir_stage_quiet`（record verify）、
  `HIR_INPUT_MODE`/`HIR_STR_BASE`/`HIR_TOTAL_NODES`/`HIR_RECS`/`HIR_STRS`/`HIR_STRUCTS`（HIR
  装载器）、`TRV_HIR_FN_TOTAL/IR`（X1 覆盖计数）、`declmix_partial`/`gcl_lowered`/`gcl_anon_seq`
  （前端统计，2c 读写）。其中 `HIR_STR_BASE` 被 2b `sym_parse_lbl` 读；`HIR_INPUT_MODE` 被
  `strings_layout`/main 用。
- 已抽出的 `CX`（`cc/ctx.h`，含 `diag/types`）、`LEX`/`PP`（`cc/lex/lex_pp.c`）按现有
  extern 接口使用。

### 4.2 SPLIT-2b 跨段函数（含 TVO）

**Import（19，区段外定义）**：`atom_hash_clear`, `atom_intern`, `atom_name`, `global_add`,
`global_find`, `nnew`, `rec_a`, `rec_b`, `rec_b0`, `rec_c`, `rec_getv`, `rec_is_load`,
`rec_is_store`, `rec_kind`, `rec_text`, `rec_view_drop_step`, `struct_type_cb`,
`symfn_add_ast`, `symfn_name`。
（不含 TVO 时为 14 个：去掉 `global_add`, `nnew`, `struct_type_cb`, `symfn_add_ast`,
`symfn_name`；保留 `global_find` 及 13 个 record/atom 接口。）

**Export（11+1，供区段外调用）**：`alias_add`（供 `lex_pp` 弱别名）、`alias_follow`,
`assemble_all`, `find_inst`, `find_label`, `find_reg`, `freg_selftest`, `rec_encode`,
`regname`, `tvo_export_line`, `tvo_import`, `write_trv2`。（不含 TVO 时去掉最后两个 TVO，
余 10 + `alias_add`）。

**导出状态**：`ASM`, `LINK`, `PA_LABEL`, `PA_WRITE`（以及随文件内的 `CgState` 等只读引用）。

### 4.3 SPLIT-2c 跨段函数（`6418–16068`）

**Import（52）**：`alias_follow`, `align_effective`, `amp_reserved`, `at`, `bitint_pow2`,
`cexpr_find`, `conv_classify`, `cur`, `emit_farith_v`, `emit_fcmp_v`, `emit_fcvt_raw`,
`emit_fincdec`, `emit_flw_v`, `emit_fneg_raw`, `emit_fsw_v`, `emit_ftruth`, `enc_word`,
`ext_alloc`, `facq`, `find_inst`, `find_label`, `find_reg`, `float_conv_ok`, `frel`,
`global_add`, `global_find`, `global_init_data`, `hirl_is_rec`, `init_item_whole`,
`init_list_expand`, `init_str_check`, `is_char_array_t`, `is_char_t`, `is_narrow_int_type`,
`is_ptr`, `nnew`, `pointee`, `ptype_find_adt`, `regname`, `slot_adt`, `struct_of`,
`symfn_name`, `symfn_nparams`, `symfn_ptypes_adt`, `symfn_ret_adt`, `symfn_variadic`,
`ty_align_of`, `ty_bytes`, `ty_print`, `type_apply_volatile`, `type_is_float_t`,
`vol_param_of`。

**Export（89）**：`addr_add_off`, `assign_glob_addrs`, `atom_hash_clear`, `atom_intern`,
`atom_name`, `call_fn_type`, `call_param_adt`, `cg_out_release`, `copy_words`,
`drop_jump_to_next`, `emit0`, `emit_branch`, `emit_flw`, `emit_frr`, `emit_fsw`, `emit_jal`,
`emit_jalr0`, `emit_label`, `emit_ldst`, `emit_ri`, `emit_rr`, `expr_type_adt`, `findloc_any`,
`float_truth_ok`, `fn_ret_adt`, `fnret_add`, `gcl_lower_globals`, `gen_func`, `gen_glob_data`,
`goto_check`, `hir_l1_selftest`, `hir_l2_selftest`, `hir_l3_selftest`, `hir_pass_gate`,
`hir_stage_selftest`, `hir_verify_report`, `hir_verify_stage`, `hr_emit_expr`,
`hr_slot_selftest`, `hr_wide_of`, `is_auto_t`, `is_float_arith_op`, `is_float_cmp_op`,
`is_known_fn`, `is_syscall_name`, `is_va_list_t`, `lbl`, `load_imm`, `load_imm128`, `load_off`,
`loc_new`, `newlbl`, `out_emit_line`, `pp_set`, `rec_a`, `rec_b`, `rec_b0`,
`rec_block_append_fblocks`, `rec_block_begin`, `rec_block_end`, `rec_block_end_keep`,
`rec_bpack`, `rec_c`, `rec_concat_blocks`, `rec_cpack`, `rec_finalize`, `rec_from_line`,
`rec_getv`, `rec_is_load`, `rec_is_store`, `rec_kind`, `rec_pack_ts`, `rec_push`, `rec_reset`,
`rec_text`, `rec_tsrc`, `rec_tsrc_selftest`, `rec_view_drop_step`, `reg_alloc_persistent`,
`reg_take`, `reloc_resolve`, `scalar_init_item`, `scope_new`, `slot_int_t`, `store_off`,
`syscall_no`, `tacq`, `type_is_arith_scalar`, `type_is_uint_t`。

**导入状态（11 组）**：`CG`（本片定义但同时被外侧用），`SYM`, `CX`, `HIRV`,
`TRV_HIR_FN_TOTAL`, `TRV_HIR_FN_IR`, `declmix_partial`, `gcl_anon_seq`, `gcl_lowered`,
`hir_l1_checked`, `hir_stage_quiet`。

### 4.4 static 可见性与 unity include 顺序

- 当前除 `main`（外链接）外，762 个函数与全部状态几乎都是文件级 `static`。迁出文件若仍走
  `cc/cc.c` unity，可在 `cc.c` 原位置 `#include "cg/be_asm.c"`；但 `selfhost_std_lock` 的 A
  要求每个新 `.c` 可独立编译，故跨模块函数/状态必须声明成 `extern`（可沿用
  `TRV_LEX_PP_UNITY` 条件声明模式），类型定义（`Node`, `SymState`, `CgState`, `LinkState`,
  `RecBlock` 等）必须进共享头或改用 accessor；否则独立 lint 无法通过。这是 2b 也不能省略
  的前置工作（2c 更重）。
- 顺序依赖（当前同 TU 依赖隐式前序）：
  - 前缀 `35–482` 的 `AsmState ASM`、编码器/表必须在 `asm_line` 与 `record` 前；
  - `6418–6753` 的 `CgState CG`/`LocVar` 在 record/emit/eval/gen 前；`Node`/`SymState` 在
    其前；`lex/pp` include 在 486（已独立），`ctx.c` 在 32；
  - `6754–8611` `rec_*`/`atom_*`/`emit_*` 必须在 `asm_link` 使用前可用（当前在 17527 前）；
  - `find_label`/`alias_follow` 在 17726/17711 定义、488/4969 有前向声明，且有 `rlx_*`
    在 147–174 的早置定义，形成跨段回引；
  - `19010–19773` 的 `trv_dec_to_tf45`（19192）依赖 `#include "declit.c"`（19191），其声明
    又被 `lex_pp.c` 早前向使用（`1327/1333`）；`s_fval/s_ival`（19554/19575）被 5501 的
    `init_encode` 前向调用；`emit_*_v` 被 9002 起的 codegen 使用；
  - `write_trv2`（20036）依赖 `CG`/`SYM`/`PA_WRITE`；`assemble_all`（19774）依赖
    `rec_getv`/`pg_*`/`sym_*`/`asm_line`/`rlx_*`/`LINK`；两函数被 main（20581/20912）调用。

## 五、源码锚点 / 门禁与脚本清单

以下为会因后端搬迁直接受影响的全量扫描面（按用途分组；*文件内锚点为快照*）：

### 5.1 构建、复制源、扫描与账本（必须同步）

| 脚本 | 当前依赖/锚点 | 搬迁影响 |
|---|---|---|
| `tests/_build_cache.py` | `CCSRC=cc/cc.c`；`CCDEPS=unity_deps(CCSRC)`；`build_host_cc`/`build_unified_driver` 均带 `-I cc`；键含 `CCDEPS` | unity include 自动带入新模块；新子目录需在 `-I cc` 下可解析；`cc/cg` 可直接用 |
| `tests/_selfhost_master.py` | `SRC=cc/cc.c`；`_copy_deps` 保持相对层级；stage 编译 `-I cpp/c/port -I rel(srcdir)`；哨兵锚 `MAIN_OPEN`/`PARSE_END_MARK`/`LOWER_MARK`/`END_MARK`/`EAGER_ANCHOR`（现全在 `cc.c` main 区） | 2b 若不动 main 的 `LOWER_MARK`/`write_trv2` **调用行**，哨兵仍在；SPLIT-5 改 main 必须同步本文件 |
| `tests/selfhost_std_lock.py` | `SUBSYSTEM_DIRS=(ctx,lex,type,sema,hir,cg)`；`CORE_SOURCES`；`INCLUDE_DIRS`；L 段把 `cc/cc.c + cc/lex/lex_pp.c` 拼接后做 ty/latch 检查；账本指纹仍只贴 `cc/cc.c` | 放 `cc/cg/` 可免改 `SUBSYSTEM_DIRS`；但 L 段必须追加迁出模块（否则 type/CG 等锚点丢失）；每片需新账本条目、`src_sha16` 仍贴 `cc/cc.c` |
| `tests/unsafe_block_lock.py` | `SCAN_CC` 7 文件（含 `cc/lex/lex_pp.c`），扫描面阈值 43；`BASE-A2 v2=35/198/175=408` 零余量 | 2b/2c 新 `.c` 必须加入 `SCAN_CC` 并保持 408；工具/文档 `unsafe-surface.md` 需列新文件 |
| `tests/test_script_paths.py` | 复制源不逃逸/不落仓库外；`unity_deps`/变体落位断言（SPLIT-1b 后 18/0） | 新目录/递归复制必须保持相对层级；`tools/heap_phase_probe.py`/`w51b_block_profile.py` 的 flat copy 已因此暴露（见下） |
| `tools/diffid.py` | 基线源码由 `base_files()` 在提交上现算 unity 闭包；构建带 `-I cc`；self 输入 `-I cc`；`--expect` 口径 | 新模块随 `#include` 自动进基线闭包；保证 2b/2c 后接受数与字节目标不变 |
| `tests/safety_rails.py` | `CCSRC`、`warning_count` `cc -std=gnu11 -O1 -fsyntax-only -I cc cc/cc.c`；`--red` 用 `in_tpool` 等文本锚（`--red` base 读 `CCSRC`） | 若 `in_tpool`/相关锚移入 `cc/cg`，`warning_count` 的 unity 仍可编译；`--red` 源文本扫描需拼接/改路径 |
| `tools/gate_fast.sh` | 硬编码 `R=/Users/.../trirv`、`cc/cc.c` sha/行数、gcc/clang `-std=gnu11 ... -I cc`；调用 diffid/heap/hir 锁 | 2b 不改构建入口；若 `cc/cg` 有独立文件，include 进 unity 即可，但脚本内 source/统计口径需在切片后同步 |
| `tools/heap_phase_probe.py` / `tools/w51b_block_profile.py` | `stage_deps` 只平铺入口目录依赖并丢子目录；stage 编译命令缺 `-I cc`（SPLIT-1b 实测 `fatal error: 'lex/lex_pp.c' file not found`；本轮用 scratch 副本 `tmp/run_heap_phase_diag.py` 验证） | **现存工具缺陷**：2b 前必须修（改递归层级 + `-I <comp>/cc` 或 `-I cc`），否则堆相位/块剖面无法为新模块工作；不在本轮文档改动内改工具 |
| `tools/ir_heap_probe.py` / `tools/hir_fallback_survey.py` | `ir_heap_probe` 按 `unity_deps` 相对路径复制并带 `-I cc`；`hir_fallback_survey` `PINC=-I cpp/c/port -I cc` 且 stage 处理相对路径 | 预期可随 unity 闭包工作；切片后需复跑确认 |

### 5.2 后端文本/函数锚点锁（搬迁后须把新模块纳入同一源码视图或更新路径）

- **汇编/ISA/记录/对象**：
  `tests/cc_itab_lock.py`（读 `ITAB`/`REGTAB`，核 `asm_line` 的 `EBREAK`/`FENCE` 分支、
  `freg` 行为）、`tests/cc_relax_fixpoint.py`（`lt_at` 标签位置/`assemble_all`/`rounds` 与源变异）、
  `tests/cc_trampo.py`（`write_trv2`/`sym_emit`/`rec_encode`/`emit_jal` 等）、
  `tests/w41b_hash_slabs.py`（`assemble_all`/`atom_*`/`rec_concat_blocks`/`rec_finalize`/
  `cg_out_release` 16 处锚）、`tests/w41c_atom_names.py`（atom 名块）、
  `tests/w41c_offchk_lh.py`（`write_trv2`/`OFF_CHK`/标签哈希）、
  `tests/w41d_phase_arena.py`（`assemble_all`/`lt_at`/`PA_LABEL/PA_WRITE`/`reloc_resolve`/
  `write_trv2`/`rec_block_end_keep` 23 处锚）、`tests/w51b_postasm_reclaim.py`（`assemble_all`/
  `rec_block_append_fblocks`/`rec_concat_blocks` 30 处锚）、`tests/w41_streaming_memory.py`
  （读 `cc_text` 的 `PG_SLOTS/LT_SLOTS=729`/`PGW`/`lt_at` 结构 + master 哨兵）、
  `tests/emitf_text_lock.py`（`emit_*`/`rec_from_line` 调用白名单）。
- **记录验证/HIR/发射边界**：
  `tests/cc_hir_l3.py`、`tests/cc_hir_spec_lock.py`（解析 `REC_SPEC[]`）、
  `tests/cc_hir_verify_lock.py`（26 处 `MUTATOR_REGISTRY`/`hir_verify_*`/`rec_*`/`peephole` 源变异）、
  `tests/hir_pass_gate_lock.py`（`hir_pass_chain/gate`/`HIRV_DG_PASS_PRE/POST`/`rec_concat_blocks`
  调用形态）、`tests/hir_ast_boundary_lock.py`（`hir_/hr_/hirl_` 的 `Node*` 允许表与定义扫描）、
  `tests/hir_backend_purity_lock.py`（`hr_emit_const .. hr_lower` 区间的 `Node*`/`expr_type_adt` 禁令）、
  `tests/slot_walk_merge_lock.py`（`float_slot_node_need`/`collect_fn_consts`/`untyped_agg_walk`/
  `gen_func` 形态）、`tests/hir_type_annot_lock.py`（`gen_func`/`gen_stmt`/`expr_type_adt` 位置）,
  `tests/cc_ownership_lock.py`（ownership 表对 `rec_block_end_keep` 等形态）。
- **行为套件的源码突变/审计（很多是 --red 锚）**：
  `tests/cc_alnd.py`, `cc_b4e_contract.py`, `cc_cmp_type.py`, `cc_cond_type.py`, `cc_decl_mix.py`,
  `cc_f2bool.py`, `cc_f2i_contract.py`, `cc_fcmp_emit.py`, `cc_fcompound.py`,
  `cc_float_arith.py`, `cc_float_convert.py`, `cc_float_guard.py`, `cc_float_literal.py`,
  `cc_float_narrow_threeway.py`, `cc_float_parse.py`, `cc_float_threeway.py`,
  `cc_float_type_sep.py`, `cc_fmem_move.py`, `cc_fneg.py`, `cc_fparse_edge.py`,
  `cc_freg_emit.py`, `cc_fstatic_init.py`, `cc_ftruth.py`, `cc_fval_domain.py`, `cc_gcl.py`,
  `cc_tf45_enc.py`, `w52_srcloc.py`。这些文件用 `CCSRC`/`CC_SRC` 读 `cc/cc.c` 做锚点断言、
  源变异编译或审计；搬到 `cc/cg/*.c` 后必须改成「模块清单拼接/按文件路径」视图，且变异体
  构建要带新 include 闭包（不能只 `open(cc/cc.c)`）。`tests/cc_fparse_edge.py` /
  `tests/cc_float_guard.py` 还各自维护 `CC_LEX_SRC`/`cc_source_paths()`，float 块若动需同步。
- **HIR 覆盖目标映射（按 `cc/cc.c:<fn>` 目标/编译输入）**：
  `_hir_probe.py`, `cc_big_const_mul.py`, `cc_bin_binding.py`, `cc_complex_nested.py`,
  `cc_f2i_contract.py`, `cc_fcmp_emit.py`, `hir_agginit.py`, `hir_enum_shadow.py`,
  `hir_enum_vla.py`, `hir_incdec_member.py`, `hir_other.py`, `hir_static.py`, `hir_stmt.py`,
  `hir_variadic_def.py`, `hir_general_c.py`（`@CCSRC@` 内嵌驱动）等；move 后函数归属文件会变，
  需更新目标映射/覆盖统计（若仍在 cc.c unity 内，则编译入口不变但归属检查需复核）。
- **其他提及 `cc/cc.c` 的脚本**（多为行为/语料入口，不是后端文本锚；切片后跑对应门禁确认）：
  `tests/cc_bin_binding.py`, `cc_include_dotdot.py`, `cc_tpack.py`, `cc_trvo_link.py`,
  `cc_trvo_param.py`, `cc_trampo.py`, `compact_e2e.py`, `musl_boundary_lock.py`,
  `run_all_tests.py`, `selfhost_l3.py`, `w52_diag_kernel.py`, `w52_lex_kernel.py`,
  `w52_sourcemap.py` 等。

> 说明：上表列出本轮扫描命中的 `cc/cc.c` 文本/函数/编译入口脚本；`tests/` 下仅执行行为
> 且不读源码的用例不在“源码锚点”清单。所有源码锚点锁在 2b 首次提交时须同时更新
> `selfhost_std_lock` 的 L 拼接、`unsafe_block_lock.SCAN_CC`、`clang_format_files.txt`。

## 六、源码形状悬崖与验收门

### 6.1 敏感位置（禁止顺手改形状）

- `cc/cc.c:376–386 asm_paren_reg` 的 `char rr[32]` 与 `451–465 asm_imm_reg` 的
  `char rr[32]`：与 S1.1 `asm_line` `rr[32]` 同类；S2.0c 已把 `asm_line` 的 hoist 撤回
  （`fixed_char_buf` 164，`DIAG_ASM rounds` 6）。搬迁时不得把局部 `rr`/`op`/`b1..b3`/`fixed`
  等 hoist 或跨函数共享；`asm_line`（17735–18019）的局部缓冲与分支顺序保持原样。
- `rlx_mark2`（153–171）：1.5× 几何扩容 `RLX_IDX`/`RLX_LV` 各一次；SPLIT-1b 后两份
  realloc 都触 brk（各 `17,514`，合计 `35,028` = `compiled−lowered`），见附录。移动时
  不要改分配顺序/容量公式；否则 `selfhost_heap` 会再漂。
- `assemble_all`（19774–20011）的弛豫定点循环与 `rec_encode`/`rlx_*` 顺序：`DIAG_ASM rounds`
  当前应为 **6**；任何 6→8 类变化按硬熔断停手。
- `write_trv2`（20036–20212）的 `PA_WRITE`/`OFF_CHK=32`/`TC` 压缩/`.trvo` 分支：输出字节
  恒等与堆悬崖回归重点。
- `main` 状态初始化（`cx_init` 20415–20453）和头文件 include 位置：`CG.TPOOL/TPOOL_CAP`
  等默认值依赖顺序；移动状态定义/初始化时保持 `cx_init` 字段顺序和 include 前序。

### 6.2 每子片最小验收（待代码批准后）

- `diffid` **rc=0**（输入集/接受数按当前登记；基线重建），`L3` 固定点 PASS（stage2≡stage1
  逐字节），`selfhost_heap` 峰值 <33% 且 `growth`/峰值变化有归因，`DIAG_ASM rounds=6`，
  `selfhost_std_lock` 全绿（新模块独立 A-lint + L 拼接 + 新账本条目），`unsafe_block_lock`
  零新增（408 基线不变），`hir_general_c` 重冻只含预期 `S:` 条目，`cc_fparse_edge`/
  `cc_float_guard`/`w52_diag_kernel` 若路径受影响同步重跑，目标套件 `w41b/w41c/w41d/
  w51b/relax/trampo/emitf/hir_*` 全绿。
- 2b 额外：`cc_itab_lock`、`cc_relax_fixpoint`、`cc_trampo`、`w41b_hash_slabs`、
  `w41c_atom_names`、`w41c_offchk_lh`、`w41d_phase_arena`、`w51b_postasm_reclaim`、
  `w41_streaming_memory`、`emitf_text_lock` 和 `cc_host_matrix`（若触及 vm/构建）逐项复跑；
  改 `cc/cc.c` 仍受 C2 预算约束（中间片可省 C2，但必须明写未跑）。
- 2c 额外：`hir_ast_boundary_lock`、`hir_backend_purity_lock`、`hir_pass_gate_lock`、
  `slot_walk_merge_lock`、`hir_type_annot_lock`、`cc_hir_*`、float/codegen 行为锁全套；
  由于 2c 体量大，建议每内部小笔都留可回滚的 `diffid`/堆/rounds 读数。

## 七、附：SPLIT-1b 堆增量定位（只读诊断）

用临时 scratch 副本（`tmp/run_heap_phase_diag.py`，修补 `heap_phase_probe.py` 在 SPLIT-1b 后的
递归落位与 `-I`，不改仓库 `tools/`）对 `4b13371`（移前）与当前树各跑同一相位探针；
两次均落 `tmp/`，行号对账全过。

### 7.1 `parsed +4,860`

- 两树相位探针的 `parse` 计数 `fn=1061 / glob=86 / str=0 / seg=1-2 /
  atom=23166-23328-33161 / occ=3083-4096` **逐项相同**；唯一变化的计数是 `ext`
  持久池 **133,578→133,758（+180 tryte）**，`maxhole` 306,342→306,603、`freesum`
  1,088,352→1,087,209、`preasm` 最大洞均 417,708（空闲洞几何小幅漂移）。
  探针布局下 parse brk 差 3,564；官方 `selfhost_heap` 同口径差 4,860
  （31,017,781→31,022,641）。
- 结论：`parsed +4,860` 是**源码形状/`EXT` 小量增长 + 分配器空闲洞重排**；
  没有新表/新池或按源码行数线性增长的缓冲，不是泄漏、不是某张表跨阈值翻倍
  （`ext` 仅 +180，`atom`/`seg`/`occ` 计数不变）。

### 7.2 `compiled−lowered`：`17,514→35,028`（`2 × 17,514`）

- 当前树相位探针 `parse→lower→concat→preasm` brk 不动（31,020,706 / 31,017,142），
  增长发生在 `assemble_all` 的弛豫标记阶段；大请求表里唯二 ≥8K 的 brk 增长点是
  `rlx_mark2` 的两处 realloc（`cc/cc.c:157` 的 `RLX_IDX` 与 `:161` 的 `RLX_LV`），
  均为 `11,664→17,496 tryte`（分配器记账后每次 `17,514`；`grew_sum` 各 `17,514`，
  合计 **35,028**）。`RLX_TRAMPO` 是同一 `nc`（1,944）的第三条 realloc，不在此
  大请求表内；容量 `1,296→1,944`（1.5× 几何扩容）。
- 移前/移后对照：移前官方 telemetry 的 growth **17,514**
  （`31,017,781→31,035,295`），移后 **35,028**（`31,022,641→31,057,669`），差值
  正好 **+17,514 = 同一对数组多一次 realloc 顶高 brk**（与相位探针两次 realloc
  各 +17,514 的站点归因一致；早先相位记录也记过“官方布局 postasm 仅余一次 RLX
  realloc”）。SPLIT-1b 拆出独立 `lex/lex_pp.c` 改变早期分配/空闲块形状，使第二份
  realloc 从复用洞变成顶高 brk；两处 realloc 调用点、容量公式、语义均未变。
- 结论：**正常 1.5× 几何扩容在形状变化下从 1 次触发变 2 次触发**；不是新增分配点、
  不是泄漏、不是 2× 容量公式。后续 2b/2c 搬移应保持 `rlx_mark2` 的数组顺序/容量公式，
  并把 `selfhost_heap` growth/峰值与 `DIAG_ASM rounds` 一并作为验收观察项。
