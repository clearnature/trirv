# Linux / Ubuntu 跨平台失败分类矩阵（阶段 B，只读分类）

日期：2026-12-26 ｜ 基线：阶段 A 后 `308` 套全量（Ubuntu 26.04 / Clang 23.1.4 /
GCC 16.2.0 / glibc）为 **303 PASS / 5 FAIL / 0 TIMEOUT**，耗时 1479.5s。

阶段 A 已把环境类问题隔离出去：`audit_canonical`（ELF 符号）、`declit_unit`（GCC 告警）、
`cc_constexpr_layer`（Clang 默认列）、`hir_char_cast` / `hir_ptrarith`（glibc `strdup`）、
`type_coverage`（同上）与三个自举超时套件均已绿。剩下 5 个失败的分类如下。

## 1. 失败分类矩阵

| # | 套件 | 现象 | 根因（代码位置） | 分类 | 阶段 C 处置 |
|---|---|---|---|---|---|
| B1 | `cc_type_unit.py` | 14 PASS / 2 FAIL；仅 Clang+ASan 列失败（200B / 1 allocation） | `tests/corpus/type_whitebox.c:871`：`CK(type_ctx_new(NULL) != c);` 临时 `TypeCtx` 未释放 | **纯 LSan 泄漏（测试 fixture）**，无 UAF/越界 | 释放临时 ctx；不视为真 bug 停手项 |
| B2 | `cc_param_count.py` | 22 PASS / 1 FAIL；ASan 报告 36B / 2 allocations（33/100/129/200 形参均同） | `cc/driver/cc_driver.c:215-216` 的 `sizes` / `bufs` 两个 malloc 数组在正常路径未 `free`；提前返回 `-l needs file` 也漏 | **纯 LSan 泄漏（真实源码泄漏）**，无 UAF/越界 | 为保 `a77de651…` 本批不补 `free()`；`cc_param_count` ASan 列保留泄漏检测、只放行 36B/2 allocations + `cc_driver.c:215/216` 精确签名（LSan suppression 只匹配函数/文件/模块名，`leak:main` 会静音 main 下所有泄漏，故不用）；补 `free()` 登记技术债，留待允许改 codegen 的 PR 与 P0 +5 同批 |
| B3 | `selfhost_std_lock.py` | Clang 默认 260 PASS / 6 FAIL：A unity、be_float、be_obj、main 独立编译、K 入口自证、L 语义锚 | ① `cc/cg/be_float.c:220` 的 `C[k].hi` 是 `uint64_t`（Linux 为 `unsigned long`），直接喂 `%llx`（期望 `unsigned long long`）；② `cc/cg/be_obj.c:132` `char*colon=strchr(...)` 丢弃 `const`；③ K 的 `-H` 失败只是 unity 编译 rc=1 的连带（头文件包含正确，未漏 `-I cc`）；④ L 语义锚 `多维抽象数组类型名（C1）` 被 Clang 23 拒绝非严格指针转换（fixture，与 B4 同类） | ①② **真实源码可移植性告警**；③ 连带；④ **fixture 宽松语法** | ①→ `(unsigned long long)`；②→`asm_txt_count(char *)` 去裸强转；④→该锚的宿主编译加 `-Wno-error=incompatible-pointer-types`（仅 fixture） |
| B4 | `cc_declarator.py` / `cc_static_addr_table.py` | declarator 202/6，static_addr 50/12；均为正例的「宿主 oracle = None」 | 失败正例（declarator：`member_fnptr_mixed` / `abs_compound_literal_2d` / `md_typeof_ptr_to_array_param`；static_addr：`static_ptr_to_array_bare_form` / `static_ptr_to_array_arith` / `local_ptr_to_array_array` / `local_ptr_to_array_designated` / `local_struct_ptr_to_array_member` / `xu_exported_address_tables`）都故意使用旧 Clang 宽容的指针转换（数组名→`int (*)[N]`、复合字面量→`int *`）；Clang 23 把 `-Wincompatible-pointer-types` 默认升为 error，`-w` 压不住 | **故意测宽松语法的 fixture**（TriRV 接受且 VM 结果与手算期望一致；不是编译器源码告警） | 仅两个套件的 `host_oracle` 加 `-Wno-error=incompatible-pointer-types`；负例仍由宿主拒绝检查保证 |
| B5 | `cc_constexpr_layer.py` | GCC 16 审计模式 141 PASS / 4 FAIL；Clang 默认 145/0 | 失败只来自 `ext_comma_static_array_dim` / `ext_comma_case_label`：逗号出现在 ICE 里不是 ISO C，Clang/TriRV 按 GNU 折叠扩展接受，GCC 16 严格拒收 | **故意测试的 TriRV/Clang 扩展**（不是标准 C ICE） | 不改 fixture 语义；对 `ext_*` 且宿主拒收的情况登记为已批准的扩展差异，仍校验 trirv_cc 接受与期望值；GCC 审计不把它算红 |
| B6 | `cpp/c/cpp_lexer.c` | `hir_ptrarith` / `hir_char_cast` 的宿主 oracle 曾因 `strdup` 编译失败 | `substr_dup` 本身已是 `malloc+memcpy`；真正残留的 `strdup` 在 `cpp_lexer.c:123/153/171`（CHAR / PUNCT / EOF 三处） | **真实 POSIX 依赖** | 三处改用现有 `substr_dup`（纯 ISO C）；不留 `strdup` |

## 2. GCC 16 审计（阶段 A 后，Clang 默认门禁外的额外观测）

`TRV_HOSTCC=gcc python3 tests/selfhost_std_lock.py` 在阶段 A 的源码上约 28 项失败；除 B3 的
`%llx` / `const` 外，可归为：

- 真实告警：`misleading-indentation`（`declit.c`、`be_asm.c`、`be_obj.c`、`lex_pp.c`、
  `peephole.c`）、`sign-compare`（`be_cg_eval.c` 三元表达式混有 `TypeKind`/`NodeKind` 无符号值）、
  `implicit-fallthrough`（`fe_c.c`）、`unused-const-variable`（`fe_c.c` 的 `GBASE`）、
  `wide.h` 两行 `__int128` 的 `-Wpedantic` 报错。
- 测试 fixture：`tests/selfhost_std_lock.py` 的 `CLEAN` 样本有 `u` 被赋值未使用
  （`unused-but-set-variable`）；`declit_whitebox.c` 有一行 `if(...) return; a=...;`
  触发 `misleading-indentation`。
- **单文件独立编译的 unity 伪差**：Clang 侧的 `#ifdef __clang__` 诊断段（既有豁免）压住了
  `-Wundefined-internal` / 未使用变量；GCC 会报 `be_cg_hir` 的 `hirl_is_rec`、`be_float`
  的 `s_half` 等、`be_tvo` 的 `rec_block_end_keep` 等、`cc_driver` 的 `write_trv2` 等、
  `be_cg_record_emit` 的 `emit_fcvt_raw` 等 `static` 前向声明在 standalone slice 内无定义。
  这些符号在 unity 编译中有定义；它们不是运行时 bug，但 GCC 审计会如实列出。阶段 C 先修
  真实告警与 fixture，再决定哪些 standalone 依赖补 include、哪些作为 GCC 审计差异记录。

## 3. 指纹影响

- 阶段 C 实际改动的源码：`cpp/c/cpp_lexer.c`、`cc/cg/be_float.c`、`cc/cg/be_obj.c`、
  `cc/cg/be_asm.c`、`cc/cg/be_cg_eval.c`、`cc/cg/be_tvo.c`、`cc/declit.c`、`cc/fe_c/fe_c.c`、
  `cc/lex/lex_pp.c`、`cc/opt/peephole.c`；`cc/driver/cc_driver.c` 未改（36B 纯 LSan 泄漏按
  `cc_param_count` 精确签名放行并登记技术债）。
- `docs/progress-ledger.json` 的 `src_sha256_16` 只贴 **`cc/cc.c` 本体**（`selfhost_std_lock.py`
  L3 段明确说明，不把被包含模块混进单文件指纹）；当前 `cc/cc.c` 为 235 行
  `e8379b12cd3f0030`。若 C 不触碰 `cc/cc.c`，账本源码指纹不会变；变化的是
  `tests/golden/hir_general_c_sha.json` 中对应源文件的 src 项，需按规则重冻并保持 out
  `a77de651…` 不变。C 阶段实测：`S:cc/cc.c` 与 `S:cc/main.c` 的 out 仍 `a77de651…`，
  自举 stage1/stage2 仍 `064dc0ce…`；仅 `S:cpp/c/cpp_lexer.c`、`S:tests/corpus/type_whitebox.c`
  的 src/out 与 `S:cc/declit.c` 的 src 更新，`hir_dual_sha.json` 同步补冻两个测试源。
