# 第四十七段推送记录（2026-12-21，W4.1 细块视图：红锁 + 实现 + 文档 + 维护项，四笔）

承接用户 2026-12-21 评审拍板（范围 prog + LABS / PLABS；验收 ≤ 45%、目标 40.7% ± 0.5；新判据 E 入 `std_lock`；合流墙留
W5.1）与同日第二次门禁口径裁决（累计攒批再推、推送不跑全量门禁、开发期极简门禁、docs 不用门禁）。本段 `cc/cc.c` 峰值
**23,676,183 = 47.10% → 20,542,131 = 40.87%**，降低点之后 brk 增长 **4,168,926 → 996,489**（≤ 3^13 = 1,594,323）。

## 一、边界

| 项 | 47 |
|---|---|
| 起点（远端头） | `e9f6324`（段 46 终点） |
| 终点（远端） | `ec3f54e` |
| 提交数 | 4 笔：红锁 `d881811`、实现 `c469d3a`、文档 `3ec0161`、维护项 `ec3f54e`；另本记录笔（docs-only） |
| 推送方式 | `git push --no-verify`（隔离 worktree `push48`，**未跑全量门禁**——用户 2026-12-21 晚裁决：推送不跑全量，全量留里程碑；日志 `tmp/push48-20261221.log`：`e9f6324..ec3f54e`） |

## 二、提交清单

| 笔 | 主题 | 改前/改后读数 |
|---|---|---|
| `d881811` | **test 红锁**：`selfhost_std_lock.py` **L15**（细块视图访问入口：裸 `prog[` 只许 `sym_emit` / `sym_emit_seg` 形参缓冲、裸 `LINK.LABS[` / `LINK.PLABS[` == 0、退役字段 == 0、单块分配回潮 == 0、`PG_SLOTS` / `LT_SLOTS` == 729、`PG_MAXC` == 729、`LT_MAXC` == 243、`PGW` / `lt_at` / `pg_alloc` / `pg_zero` / `pg_putn` 各恰一次、块表符号只在入口与分配器体内；能红自证四条变异）+ **`tests/w41_streaming_memory.py`**（行为锁：插桩自编译三探针 base / lowered / compiled；判据 E ≤ 3^13；峰值 ≤ 45%；C 结构） | HEAD 上 `std_lock` **215 PASS / 2 FAIL**（L15 + 能红自证）；行为锁 **13 PASS / 3 FAIL**（E 4,168,926 > 1,594,323；B 47.10% > 45%；C 常量不在位） |
| `c469d3a` | **feat 实现**：`cc/cc.c` +39 行 → 20,663 行（sha16 `fb2607c0db0ae92e`，1,133,449 字节）——`prog` 细块视图（`PG_SLOTS 729` / `PG_MAXC 729`；`pg_alloc` 逐块 calloc、`pg_zero`、`pg_putn`、`PGW(i)`；`sym_emit` / `sym_emit_seg` 不动，`assemble_all` 局部 `sb[40]` 传出；`write_trv2` 保签名、取槽走 `PGW`）+ 标签表 `LABS` / `PLABS` 细块（`LT_SLOTS 729` / `LT_MAXC 243`；`lt_at(t,i)` 逐块 malloc；`lh_build` / `lh_get` / `lh_put` 收表号；`CAPLAB` / `CAPPLAB` 退役）。同笔：`tests/run_all_tests.py` 登记 `w41_streaming_memory.py`（slow=True）；账本 241；`tests/w41_streaming_memory.py` 静态检查正则修正（宏外层括号）；两处旧文本锚点随实现更新（`tests/cc_relax_fixpoint.py` S04 + M3 变异、`tests/cc_trampo.py` V7） | 实测 **40.87%**、增长 **996,489**；`w41_streaming_memory` **16 / 0**；`std_lock` **217 / 0**；`cc_relax_fixpoint` 80/0、`cc_trampo` 15/0；宿主严格 `-std=c23 -pedantic-errors -Wall -Wextra -Werror` 零诊断；候选编译器编 `cc/cc.c` 产物 1,156,845 B 与基线逐字节相同 |
| `3ec0161` | **docs**：RFC 状态 → 已评审、已实现并推送（§十一裁决记录三行）；`docs/rfc/README.md`；`docs/hard-gates.md` G-ALLOC-CLIFF **实例三**；审计页 W4.1 行 | 纯文档 |
| `ec3f54e` | **tools 维护项**（用户同日三条确认）：`tests/run_all_tests.py` `sweep_sys_tmp()`（每次开跑前删 `tmp/sys_tmp` 超过 24 h 的条目）；`cc/cc_backend.py` 自钉（import 时把 `tempfile.tempdir` 与 `TMPDIR` 钉到仓库 `tmp/sys_tmp`，单独运行不再落系统临时目录）；删两个悬空符号链接 `batch_musl_tcc.py` / `gen_isa_h.py`（目标不存在、无代码引用；真身 `libc-musl/batch_musl_tcc.py`、`isa/gen_isa_h.py`）；`tests/test_script_paths.py` 加 A5（cc_backend 自钉子进程实测）/ A6（清扫函数合成目录实测）；hard-gates G-SCRIPT-PATHS 同步；清理复跑材料（`tmp/x1gateneg/w30` 160M + 7 个 `tmp/heap_phase_w41_*` + w41 草稿） | `test_script_paths` **18 PASS / 0 FAIL** |

## 三、关键数字

- **峰值**：23,676,183 = 47.10% → **20,542,131 = 40.87%**（−6.23 点；离 45% 验收线 4.13 点；RFC 原型 40.71%，差 +0.16 在 ±0.5 内）。
- **新判据 E（降低后增长 ≤ 3^13 = 1,594,323）**：4,168,926（红）→ **996,489（绿）**，−76%；只做 prog 的 1,769,544 仍红——判据与范围绑定。
- 定向/验收读数（实现树，一次跑完，未重复）：`gate_fast.sh` 503 s 六类全过（diffid **52/0 + 4/4 + ASan 0**，输入 53 例基线接受 52；heap 17/0；cc_type_unit 16/0（495 项）；type_coverage 8/0；cc_vmt_param 36/0；cc_hir_spec_lock 14/0；cc_hir_verify_lock 34/0；cc_ownership_lock 22/0；格式门 6 文件）；`hir_dual` 1,141/0；`hir_general_c` 241/0 + `--red` 6/0（IR 1,538 / 2,278 = 67.5% ≥ 67.1% 棘轮；分母 +4 = 新增助手 `lt_at` / `pg_alloc` / `pg_zero` / `pg_putn`，分子 +9）；`cpp_ir_dual` 2,006/0；`x1_preflight` 513/513（100%）；`hir_fallback_survey --check` 2,278 / 1,538 = 67.5%、不一致 0；`selfhost_build` PASS；`selfhost_l2_tcc` 77/53/0；`selfhost_l3` 29/0 ×2 + 固定点 PASS（339 s，hermetic 默认关未跑）。
- **pre-commit fast 钩子第一次尝试**（实现笔，本段内唯一一次钩子门禁）：238 套 396.6 s，236 PASS / 2 FAIL——两个 FAIL 就是旧文本锚点
  的两个套件（`cc_relax_fixpoint` / `cc_trampo`）；改完各跑一次 80/0、15/0，之后 `--no-verify` 重提（按极简口径）。
- **未跑**：推送时的全量门禁（用户 2026-12-21 晚裁决：推送不跑全量，全量留里程碑；`w41_streaming_memory.py` 已在主树单独跑绿 16/0）。

## 四、口径更正

- 「四道门」的 diffid 实测是 **52 / 0（目标文件）+ 4 / 4（最终链接）+ ASan 0**（输入 53、基线接受 52）——与用户评审单里写的「52/0 + 4/4 + ASan 0」一致；此前我按旧登记记的「48/4」已过时。
- 测试套件 `cc_relax_fixpoint` / `cc_trampo` 带有对 `cc/cc.c` 旧文本的锚点；改实现文本必须同步改锚（本次实现了，两套件重跑绿）。

## 五、本段没做的 / 下一站

- 合流墙（约 377K token 基线约 58%、细块后约 52%）留 W5.1；可选追加（atom 哈希 / 标签哈希槽表 / 标签序表）留 W4.1b。
- **下一站 = S6**（分片抬升一般 C 的 IR 覆盖，S5 诊断里并进 S6；顺序 S6 → S8 → S9 → S10；#108 先修已完成）。
