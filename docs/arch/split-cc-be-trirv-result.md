# SPLIT-CC SPLIT-2b 结果：be_triv 连续片段迁入 `cc/cg/`（2026-12-25）

状态：**已完成并通过定向验收；已推送 `fc98343`（`origin/cpp-frontend`）；C2 / 308 全量留里程碑；hermetic 默认关未跑**。
前置：[`split-cc-be-trirv-boundary.md`](split-cc-be-trirv-boundary.md)（SPLIT-2a）、Commit 1
`0ec806a`（probe `stage_deps` 递归落位 + Tier 0 fixture）；基线 `cc/cc.c` 20,955 行
`e98fbe4ab03b0bcc`（SPLIT-1b `868a26f` 之后）。未改 `cc/hir.h`、`cc/hir.c`、HIR 私有编码/ABI；
未夹带 P0 / 顺手消债 / 顺手格式化；未拆 SPLIT-2c (`be_codegen`)。

## 1. 落地方式（用户裁决方案 A：保 golden out + 禁多段 #ifdef）

`.trvo` 的函数/字符串顺序 = 源码解析顺序；单文件重排会改 `S:cc/cc.c` golden out
（实测 a77de… → 6bedf…，已弃）。按「物理连续区间各自成文件、原位单次 `#include`」落地，
预处理后 token 顺序与原 `cc/cc.c` 100% 等价，无多段 `#ifdef`、零宏拼接、static 可见性不变：

| 新文件 | 原 `cc/cc.c` 区段 | 行数 / 顶层函数 | 内容 |
|---|---:|---:|---|
| `cc/cg/trirv_isa.h` | 35–482 | 464 行 / 28（含头注释） | ISA 常量、`AsmState ASM`、`p3/putf/enc*`、TC、`ITAB/REGTAB/FRTAB`、操作数 helper |
| `cc/cg/be_asm.c` | 17527–18019 | 517 行 / 14（含 prelude） | `LinkState LINK`、`lt_at`/标签哈希/别名、`asm_line` |
| `cc/cg/be_obj.c` | 18737–19009 | 296 行 / 12（含 prelude） | `PG_*`/`sym_*`/记录编码/`rlx_decide_pass` |
| `cc/cg/be_obj_write.c` | 19774–20212 | 464 行 / 3（含 prelude） | `assemble_all`、`tc_getf`、`write_trv2` |
| `cc/cg/be_asm_obj_view.h` | — | 441 行（仅独立 lint 只读视图） | `selfhost_std_lock` A 独立编译 `be_*` 时暴露 `Node`/`CG`/`SYM`/`LinkState`/`PG` 的只读视图；unity 构建不包含，不改真实状态定义/布局/接口 |

- `cc/cc.c` 改为 4 处原位 `#include`：`cg/trirv_isa.h`（顶部）、`cg/be_asm.c`（17527 处）、
  `cg/be_obj.c`（18737 处）、`cg/be_obj_write.c`（19774 处）；三处 `be_*` include 用
  `TRV_BE_ASM_OBJ_UNITY` 区分 unity/独立编译。`cc/cc.c` **20,955 → 19,313 行**，
  sha256_16 `ff2d811214bba6e1`。
- **TVO 不迁**（14 函数 / 417 行留 `cc/cc.c`）；defer/lower/relabel/peephole、float/declit、
  字符串布局、driver/main 均原地保留（不拆 2c/3/5）。迁移源行 1,653 行 / 57 函数
  （448 + 493 + 273 + 439；加 prelude/注释后新文件 1,741 行）。
- 三个新 `.c` 均以 `clang-format off` 保留存量排版并纳入 `tools/clang_format_files.txt`；
  独立编译通过 clang/gcc `-std=c23 -pedantic -Wall -Wextra -Werror`（`-I cc -I cc/cg`），
  且 `selfhost_std_lock` A 自动发现并独立编译（无 pragma 外的跨模块函数声明进入 unity 源面）。

## 2. 迁移零新增对账（v2 扫描器）

`tests/unsafe_block_lock.py` 扫描面扩为 **47 文件**（cc 11 单元 + `cpp/c/*.c` 36；
不含仅独立 lint 的 view 头）：
- 模式类 **35 / 198 / 175 = 408 / 408**（零余量基线不动）；
- `--inventory` 按 `(category, normalized_line, count)`：**362 行**，与迁前快照
  `tmp/inv_pre2.tsv` **diff 0 行**（`tmp/inv_post_2b.tsv`）；
- `--red` **46 PASS / 0 FAIL**。

## 3. 验收读数（2026-12-25 主树当前改动）

| 门禁 | 读数 |
|---|---|
| `hir_general_c` | **217/0**（106 golden 全匹配；`S:cc/cc.c` 仅 `src` e98fbe4a… → **ff2d811214bba6e1**，**out a77de651…逐字节保持**；双轨 106/106；VM 探针通过） |
| `selfhost_l3` | 固定点 **PASS**（stage2≡stage1）；stage1 电池 29/0、stage2 电池 29/0、oracle 23/0；hermetic 未跑（默认关） |
| 自举 master | key `c447e684463d48aae1d94c8e`；stage1 `1,284,919 B` sha256 `064dc0cece639094…`；fixed true；steps **60,288,113,073**；walls 487.25s / vm_wall 483.79s |
| `selfhost_heap` | **17/0**；峰值 **14,265,216 = 28.3794%**（base 16,777,216，容量 50,266,112；parsed=lowered=compiled=final=peak=31,042,432；较 SPLIT-1b 14,280,453 **−15,237 / −0.0303 点**，growth 0） |
| 相位/计数（`heap_phase_probe --tag split2b --big 8192`） | phase probe（--tag split2b --big 8192）：parse/lower/concat/preasm/postasm/release/prewrite/end brk=**31,044,637**（growth 0）；**ext 口径** = `SYM.EXT_POOL.live/peak`（持久 `Arena` 的当前存活/历史峰值对齐分配量，单位 tryte；不是 `brk`/`Arena.held` 的额外堆分配）：parse **134,478/134,478** → lower **141,498/141,498**（本 run parse→lower **+7,020**）；跨提交同相位 parse 133,758→134,478、lower 140,778→141,498（各 **+720**）；postasm maxhole 98,919；`rlx_mark2`（`trirv_isa.h:135/139`）2 次 realloc req 11,664→17,496 均 **grew=0**（margin_min 44,442 / 26,928；大请求表 43 站点/2,418 事件，brk 增长 63 次合计 11,015,982）；行号对账全过 |
| `DIAG_ASM` | 宿主诊断（scratch 副本插桩 `assemble_all`）：outer=0 **rounds=6** idx=296,942 **NRLX=1517** NLAB=23,039 NREC=307,203（与 G4-0 基线一致，无 6→8 悬崖） |
| `diffid` | **rc=0**：输入 42、基线接受 41（拒 `declit_whitebox.c`）、目标文件 41 同 / 0 异、最终链接接受 4 同 / 0 异、ASan/UBSan 0；自编译输入 `1,284,919 B` sha `064dc0ce…`（基线=候选） |
| `selfhost_std_lock` | **234/0**（三新 `.c` 独立 A-lint + L 拼接 + D 覆盖 + 账本本笔） |
| `unsafe_block_lock` | **31/0**（`--red` **46/0**）；模式 **35/198/175=408**；扫描面 47 文件；清单 diff 0 |
| 独立编译 / 格式 | `be_asm.c`、`be_obj.c`、`be_obj_write.c`：clang/gcc `-std=c23 -pedantic -Wall -Wextra -Werror` 通过；`clang-format --dry-run --Werror` 5 新文件通过 |
| 锚点/构建套件 | `cc_itab_lock` 84/0（--red 102/0）；`cc_relax_fixpoint` 80/0（--red 3/3）；`cc_trampo` 15/0（--red 3/3）；`w41b_hash_slabs` 1/0（--red 10/0）；`w41c_offchk_lh` 1/0（--red 4/0）；`w51b_postasm_reclaim` 6/0（--red 12/0）；`w41_streaming_memory` 18/0（--red 12/0）；`w41d_phase_arena` 23/0（--red 7/0；C2 自编译未跑按默认 SKIP）；`selfhost_build` PASS；`test_script_paths` 18/0；`cc_ownership_lock` 44/0（--red）；`safety_rails` 4/0；`hir_pass_gate_lock` 8/0（--red）；`cc_fparse_edge` 69/0；`cc_float_guard` 59/59；`cc_hir_l3` 23/0；`cc_hir_verify_lock` 34/0；`emitf_text_lock` 5/0；`musl_boundary_lock` 8/0；`w52_diag_kernel` 3/0；`cc_host_matrix` 15/0；`w53_driver_p0` 16/0；`w53_driver_p1` 17/0；`w53_hir_oracle` 8/0；`c11_c23_cc` 40/0；`cc_type_unit` 16/0；`type_coverage` 8/0；`cc_vmt_param` 36/0；`--tier 0` 14/0 |
| `tools/gate_fast.sh` | 首次 `split2b`：①–⑤ 全绿，⑥ 仅既有 `cpp/c/cpp_ir_stmt.c` 3 处 clang-format 23.1.5 告警红（非 SPLIT-2b 改动，未顺手格式化）；后续独立小单纯格式化后重跑 `fixred` **①–⑥ 全绿**（type 16/0+8/0、vmt 36/0、diffid rc0、heap 17/0、hir_spec 14/0、hir_verify 34/0、ownership 22/0、格式 14 文件通过；722s；日志 `tmp/gate_fast_fixred.log`） |
| 未跑 | **C2**（中间片；按极简门禁）、**308 全量**（里程碑/推送前）、**hermetic**（默认关）、`tests/run_all_tests.py` 全量；已推 `fc98343` |

## 4. 结论

- SPLIT-2b 已按方案 A 完成：ISA/编码前缀 + 汇编/对象/弛豫/writer 物理迁入 `cc/cg/`，TVO 与
  中间未迁段原样留 `cc/cc.c`；自编译产物（`.trvo`/stage1/stage2）、golden out、diffid 字节、
  固定点、rounds 均与迁前一致；堆峰值下降 15,237 tryte（28.3794%）。
- 未动 `cc/hir.h`/`cc/hir.c`/HIR 私有编码/ABI；未做 P0 修复/消债；未拆 SPLIT-2c；未推送。
- 后续：`SPLIT-2c` 前的地基（`Node`/`SymState`/`CgState` 共享声明与 52 import / 89 export 拆分）
  待用户拍板再启动；C2 / 全量由里程碑或推送门禁补跑。
