# Pre-W3.7 审核补账（2026-12-22）

范围：启动 W3.7 前的前置 A/B/C/D 收口；只补账与回归锁，不改 HIR/ABI/产物格式；
不改 `cc/cc.c`（`selfhost_std_lock` 账本末条仍贴当前 `cc/cc.c` 指纹 `b28453f47c9c14ab`）。

## 0. Pre-A（已完成）

- `git push --no-verify origin cpp-frontend:cpp-frontend`：`62620eb..b3723f7`（含 W3.6
  `ac45229` + `b3723f7`）；远端 `origin/cpp-frontend = b3723f7`。
- 带注标签 `archive/pre-w4-python-oracle` 建在 `b3723f7` 并已推送：
  `git ls-remote --tags origin archive/pre-w4-python-oracle` →
  `f80cd1ee274d173406727f5e0090ba5b0edf467e`（`rev-parse tag^{commit} = b3723f7`）。

## 1. Pre-B：5 项只读核账

### 1.1 `audit_cport_fuzz` 500 vs 冻结快照 496

**结论：4 个是确定性变异的重复生成，不是跳过/排除/后加用例。**
按默认 `--seed 20261129 --n 500` 重放 `audit_cport_fuzz.py::mutate`：500 个 task → 496 个唯一
文本 SHA-256（4 个重复键，各重复 2 次）：task 40/259（`test54_eh_rethrow`）、
122/439（`test69c_switch_dup`）、135/239（`test46a_self_inherit`）、212/457
（`test63_unrelated_static_cast`）。冻结快照按文本哈希为键存储 496 条
（122 `ok=true` / 374 `ok=false`）；运行统计按 500 次 task 计数（122 双接受 / 378 双拒绝）。
差 4 = 重复 task，无缺测。

### 1.2 8 条损坏冻结 SHA 根因

**结论：一次性快照生成器的错误条目/错误取值，不是历史语义漂移，也不是换行/编码/字段格式问题。**
- 8 条（task 79/144/367 `test74`、381 `test07`、390/404 `test45`、452/468 `test58`）
  旧值在 Python 前端与 C 前端现算输出均与旧值不一致、但两侧彼此逐字节一致；修正后的值
  两侧复算一致，且当前 122 个接受 task 全量双侧重算通过。
- 8 条旧值不匹配：现 Python/C 输出、全部 122 接受输出、500 输入文本或 130 原语料文本哈希、
  Golden 已存 `lowered_sha256`；旧值均为合法 64 位 hex（不是截断/换行/编码损坏）。
- 5/8 条修正后输出等于原语料 Golden（79/144 `test74`、404 `test45`、452/468 `test58`），
  另 3 条为变异后新输出；Python 源码自 `449962d` 未改，排除前端语义漂移。
- 判定：冻结快照一次性生成时对 8/122 接受项写入了错位/陈旧哈希（生成器缺陷；旧生成脚本
  未留盘，无法逐行重放其错位路径）。已用 Python/C 双侧复算校正并在 W3.6 提交。
- 风险判定：**不触发“历史语义漂移”停点**；不影响 Golden `lowered_sha256`（未改）。

### 1.3 `cpp_ir_gate_negative` 114 → 110

**结论：110 是 50151cf^ 就已到达的值（W2.2-S9/S10 合法放行的净 −4）；W3.3 只做等量搬家，总数为 110，非误删。**
- `1d0fa5f`：POS 28 + NEG 46 + SHADOW 18 + DEAD 6 + INTERNAL 10 + 固定检查/红自证 → PASS 114。
- `dab03d0`（S9 值位置赋值/复合赋值/位运算）与 `add1c76`（S10 >8 实参放宽到 64）后：
  POS 28→27（去掉 1 个 `member_assign` 正例池条目）、NEG 46→43（9 个旧拒收用例被
  合法放行，改写成 6 个仍非法形态），SHADOW 18 不变 → PASS 110。
- `50151cf`（W3.3）：`聚合体赋值` 例子 `b=a` 替换为 `b=make()`（仍 1 例），另将两条
  `SHADOW`（`成员不是字标量` / `带初值的声明不是字标量`）迁成 `NEG`（各 1 例）→
  NEG 43→45、SHADOW 18→16，总数仍 110。当前 `tests/cpp_ir_gate_negative.py` PASS 110 + XFAIL 1。
- 结论：4 项净减少全部来自 W2.2-S9/S10 的合法 greylist/放宽后被替代，不是误删测试，
  **不触发停点**。

### 1.4 `selfhost_heap` 35.12% → 38.02% 跳升来源

路径（ledger 实测，容量 50,266,112）：
| 批次 | 峰值 tryte | 变化 | 说明 |
|---|---:|---:|---|
| W2.3 `e4fa42c` | 17,654,850 = 35.12% | 基线 | 默认 `TRV_HIR_EXPR` 开闸 |
| W2.4 M3 尾账批（F4/F5 + G-M3-1 + ③a/b/c + TRVO 局部标签） | 19,520,730 = 38.84% | **+1,865,880 / +3.71 点** | 主来源：M3 尾账检查/发射器代码（cc.c 行数 21,501→21,625） |
| W2.4-①b（AST 预标注） | 19,458,837 = 38.71% | −61,893 | |
| W2.4-①c（SymFn，RFC-M4-04） | 19,745,505 = 39.28% | +286,668 | |
| W5.1a（lazy lex） | 19,110,384 = 38.02% | −635,121 | 即 W5.1b-3 前读数 |
| W5.1b-3（T1/T2/T3） | 15,945,453 = 31.72% | −3,164,931 | 已解除堆压力上限 |
**结论**：+2.90 点跳升主因 = W2.4 M3 尾账批（+3.71 点），后续 ①b/①c 小幅、W5.1a
回收 −1.26 点；不是单一 W5.1 引入，且 W5.1b-3 后已低于 W2.3 基线 3.40 点。

### 1.5 全量套数 281 → 283

`363556e..b3723f7` 之间 `tests/run_all_tests.py` 新登记 2 套：
`tests/t2b3_vroot.py`（W3.2-1 虚根红锁，`c00b43f`）与 `tests/w51b_postasm_reclaim.py`
（W5.1b-3 postasm 回收锁，`00f6c34`）。`280/281` 首跑问题是 W4.1 probe 的既有 E 锁，非新增
套件；当前 head 注册数 283；Pre-C 若新增独立套件则另计（本次未新增，仅扩已有 `cpp_frontend_e2e`）。

## 2. Pre-C：W3.6 `cpp/c` 修复回归锁定（独立提交 `cf41db2`）

- **模板递归（已修）**：永久格为 `tests/cpp_audit.py` → `tools/audit_probe.py` 的
  `tmpl-self-recursive`（C 前端 `selftest-check`）。红证：临时恢复 pre-W3.6
  `sema_instantiate_func` 把 push 放回 check 之后 → `audit_probe` 输出 `崩溃=1
  [tmpl-self-recursive] rc=-11`；恢复后 41/0。
- **`Sema.gscope` 局部同名遮蔽（新增 1 个负例）**：`tests/cpp_frontend_e2e.py` 新增合成
  `GSCOPE_SRC`（全局 `g=100`；模板 `shadow` 内局部 `int g=7`；模板 `glob` 读全局；
  `main = shadow(1)+glob(1)`，期望 VM exit **109**）。红证：临时把
  `sema_scope_new(S->gscope)` 改回 `sema_scope_new(NULL)` → `tricpp rc=2 [SemaError] E0:
  未声明标识符`；局部字段遮蔽场景若误绑全局则退出 202；恢复后 263 PASS / 0 FAIL。
- 结果：`tests/cpp_frontend_e2e.py` **263/0**（原 260 + 3 项新检查，已同步
  `run_all_tests.py` 登记名）；`cpp_audit.py` **41/0**；`unsafe_block_lock.py`（BASE-A2）
  **31/0**：`raw_ptr_cast=138 ≤140`、合计 **351/353**；无新套件。
- 独立提交：`cf41db2 test: Pre-C lock W3.6 cpp/c regressions (gscope shadow + tmpl recursion)`。

## 3. Pre-D：压缩漏报旧结论回收

### 3.1 W5.1b-3 · W4.1 60B 步数相位（最差值）

- 最终 W5.1b-3 `tests/w41_streaming_memory.py`（eager 锚定、默认 VM 60B 步）：**17/0 PASS**，
  510s；brk base=16,777,216 / lowered=36,257,383 / compiled=36,482,014，降低后增长
  **224,631**（≤3^13=1,594,323），峰值 **19,704,798 = 39.20%**（≤45%）——见
  `tmp/w41_final2.log`。
- **最差实测值（中间实现）**：T2 曾尝试逐行 `free(LINK.TVO_OUT[i])` 行串，guest 空闲链表
  O(n²) 扫描使自编译在 **60B 步预算下 halted=0**（502–507s 耗尽，`tmp/w41_impl.log` /
  `tmp/w41_final.log`；结果页记 +2.29B steps），故回退为保留 TVO 行串、只释放容器。
  最终版保留 60B 默认预算通过，余量窄（约 510s 墙钟）；当前用 `selfhost_heap` 与
  `w41_streaming_memory` 双锁守（W3.6 全量中 17/0）。
- **`strdup` 对照稳定性**：`w51b_block_profile.py` 首轮（未包 `strdup`）SUMMARY
  `sites=86, untagged_n=98,016, untagged_bytes=2,979,369, live_n=140,616,
  live_bytes=18,922,284`；补包 `strdup` 后 `sites=126, untagged=0`，两轮 profile 的
  140,616 活块 / 18,922,284 bytes / free 4,347,603 / `pp_strdup` 7,776（244 块）完全一致；
  无 `strdup` 遗漏或移动漂移（`tmp/w51b_block_profile{,2}.log`、`..._v1.log`）。

### 3.2 W2.2 105 回退 / mul-lit-chain 核对结论

- S17 后探针：**2,299 函数 / IR 2,194 = 95.4% / 回退 105 / 不一致 0**（`progress-ledger`
  W2.2-S17，`c283d0a`；已把 4 个新助手 2 IR/2 回退计入）；全 IR 函数两轨逐字节全同。
- 既有 B0 只读产物 `docs/arch/mul-lit-chain-reassessment.md`（`ee82401`，HEAD `62620eb`）：
  在当前口径（W2.4-F4 +1 `hv_const_ok`、emitf 退役 −1）重算为 **106 回退**，分组
  AGGINIT 43 / FLOAT 22 / STATIC 14 / OTHER 12 / STMT 9 / COMPLIT 8 / VOLATILE 4 /
  VARARG(闸门) 4 / INCDEC 1；`x*100` 等当前全走 IR（`hir_expr_tree` 已无 `mul_chain_cost>12`
  拒收；`<=12` 仅是 legacy/HIR 同条件的代码生成策略）；**MULLIT 关闭**（不立独立 RFC，
  不恢复设计性回退），S18–S25 不以 mul-lit-chain 为阻塞项。
- 本段仅回收该旧结论，不改写 B0 数据；B0 全阻塞重算若重跑另立结果（不混入本账）。

## 4. 状态确认：W2.4（M3 退出债）当前位置与归属

`docs/arch/w24-removal-inventory.md`（`2026-12-22`）确认：W2.4-1a/1b/1c、3a/3b/3c、5、6
均已落地并随 M3 终验（`4c7e45b` / `7748a06` / `a943feb` 等）收口；**W2.4 无未开工子项**。
仍保留的 `legacy/parser expr_type_adt` 164 次与 AST `Node*` 424 次为设计性只减不增残余
（另立 RFC/后续 legacy 退役，不属 W3.8 M4-pending）；W3.8 只处理 M4-pending 14 项与
17 份 EH 豁免登记，不重开 W2.4。
