# Support Tiers 规范真源（Gate 门禁层 vs 平台支持级）

> 定稿：2026-12-30（用户拍板）。本文件是两套命名的唯一真源；数据均来自仓内现场实测
> （SH c758855..工作树，2026-12-30），此后每次 Tier 相关改动须同步更新本文件。
> 纪律：两套命名严禁混用——**Gate Tier 0/1/2** 管"合入前跑多重的检查"；
> **Support Tier 3/2/1** 管"某条技术线成熟度与可承诺保障"（对标 Rust/RISC-V 生态口径）。

## 0. 现场账面基准（2026-12-30 实测）

| 项 | 值 | 证据 |
|---|---|---|
| 注册套件（唯一） | **312** | run_all_tests.py SUITES 去重（曾重复注册 `bchar_libc.py` 一行，已删；历史读数 313 为含重复计数） |
| Gate Tier 0 | **14** 命名锁 | `TIER0_SCRIPTS`（run_all_tests.py:501）；元锁 `tier0_lock.py` 注册于全集/T1（校验在 import 期 + T1 执行），不计入 T0 运行成员 |
| Gate Tier 1 | **303** = 全集 − 排除 9 | `TIER1_SCRIPTS`（:578 派生）；最近全量 295 PASS / 8 FAIL |
| Gate Tier 2 | 全集 312 + EXCLUSIVE 串行尾 | ≡ `TRV_GATE_FULL=1 sh tools/ci_local.sh` |
| 排除集（9） | cc_deep / cc_deep_heavy / lsan_audit / mdiff / selfhost_heap / **selfhost_l3** / tools/adiff / w41_streaming_memory / w41d_phase_arena | 重型自编译、共享 master、ASan 长尾 |
| 字长口径 | **trit-40**：XLEN=40、MOD=3^40=0xa8b8b452291fe821、HALF=6078832729528464400、word=8 tryte、TF40=1+10+29 bias 29524 | isa/isa.py:9-11（逐位断言）；ADR-01-v2-trit40.md |
| 不变量 | 20-trit 定长指令 / 32 GPR / 102 opcode 不变 | ADR-01 v2 |
| EH 口径 | `-fno-exceptions` 默认拒绝已冻结（EH_ARCHIVED 锁 17 条，hir_fallback 439/0 实测）；`-fexceptions`（Itanium .eh_frame）为未来 [默认开关] 反向 | docs/M6-pending.md:12 |
| DIV/0 退出码 | 136 | vm/c/vm.c:1812-1821 |
| 联调口径 | base-243 word **8B**、2b/t **10B**、乘法器 8×19b；监视帧 12B→10B 为跨仓 R2 独立批（未完成） | ADR-01-v2-trit40.md:14-15,54 |

## 1. 表 1：合入门禁层（Gate Tier 0 / 1 / 2）实况表

| 层级 | 触发时机 | 入口 | 数量 | 排除项及理由 | 实测墙钟 | 失败后果 | 棘轮 |
|---|---|---|---|---|---|---|---|
| Tier 0 | 每次 commit（gate hook） | `python3 tests/run_all_tests.py --tier 0 --jobs 16` | 14 锁（全部 slow=False；含 unsafe_block_lock 等，清单见 TIER0_SCRIPTS） | 无 | **12.3s**（契约 ≤30s） | 阻塞 | `TIER0_SCRIPTS` 硬表 + tier0_lock.py --red 自证 |
| Tier 1 | 合入前必跑 | `--tier 1` | 303 | 9 项长尾（见上） | 设计 2–5min；**冷缓存实测 6–8min**（超标根因=tri-tcc mtime 陈旧重链，已修，见 §4-P0） | 阻塞 | `TIER1_SCRIPTS` 派生表 |
| Tier 2 | 夜间/发布 | `--tier 2` ≡ `TRV_GATE_FULL=1 sh tools/ci_local.sh` | 全集 + EXCLUSIVE 串行尾（w41_streaming_memory、w41d 毒化自编译 2×~150s、selfhost_l3 1800s 超时档） | 无 | ≥30min（未单独实测本轮） | 阻塞 | 同上 |

**嵌套机检**：`tests/tier0_lock.py`（T0 成员表契约：已注册、slow=False、--tier 0 覆盖、不重复）+
`tier_problems()`（TIER0⊆TIER1⊆全集、T1∩排除=∅、排除∪T1=全集无孤儿）。2026-12-30 实测：
`14⊆303⊆312`、交集=∅、闭合=True——**无漏网脚本**（不注册即触发孤儿判据）。

## 2. 表 2：门禁脚本"纯 C 化"剥离清单（二分类：必进 stage 自编译闭环 / 留宿主机）

| 脚本群 | Gate Tier | 当前实现 | 风险 | 决策 |
|---|---|---|---|---|
| tier0_lock / *_lock 语义锚群（14 项中承担语义判据者） | 0 | 文本锚 + re | 正则误检 | **必进 stage 闭环**：单遍 C 词法器重写（P1 排期） |
| TF40 raw 判据器（26 个 import struct 中的语义判据者） | 1 | struct 位型重算 | 判据本体若留 Python 则 stage 无法自证 | **必进 stage 闭环**：纯 C 精确有理数→TF40 编码器 |
| 纯宿主机 struct 测试夹具（其余 import struct） | 1/2 | 测试数据构造 | 无 | **留 Python** |
| run_all_tests.py / ci_local.sh / coverage_gate / diffid / adiff / mdiff / lsan_audit / L3 驱动 | 0–2 | 调度/汇总/报表 | 无 | **留 Python**（不进自举闭环） |
| _build_cache.py（编译器/seed 缓存） | 0–2 调度 | 内容哈希 + subprocess | 缓存键漏上游（本轮实证 tri-tcc mtime 陈旧假绿） | 键判据已改**内容哈希**（selfhost_l2_tcc.tcc_fresh，import 期强制）；C 化延后 |

现场计数：tests/+tools 共 362 个 .py；`import re` 96 个、`import struct` 26 个。

## 3. 表 3：平台支持级别（Support Tier 3 / 2 / 1）定义与当前定级

三档承诺：**S3**=实验/Bring-up（允许局部失败，不承诺跨仓可用）；**S2**=Guaranteed to
Build（核心目标强制构建通过）；**S1**=Guaranteed to Work 内部基线（全量门禁零已知违约 +
冻结 ABI/帧格式，任一回归阻塞合入）。

| # | 业务线 | 定级 | 现有实证（2026-12-30 实测） | 距下一档缺口（可机检退出判据） |
|---|---|---|---|---|
| 1 | trirv_cc 纯 C 路径（含 L3 自举） | **S2** | L1 rc=0、L2 0 FAIL、tier0 14/0、T1 295/303、tri_tcc_e2e 376/0 | `--tier 1` rc=0（余 8 见 §5-P0）+ selfhost_l3 回归绿 → S1 |
| 2 | trirv_cc C++ 子集 | **S3** | cpp_ir_dual 1061/0、gate_negative 105/0 | 独立 C++ 语料压测绿 + `-fno-exceptions`/`-fexceptions` 开关口径冻结 → S2 |
| 3 | M6 语言特性（C23/C++ 实用子集） | **S2** | cc_complex 16/0、atomic 28/0、packed 12/0、nested 23/0、threeway 17/0 | 覆盖锚点扩至 C23 实用子集矩阵全绿（随线 1 进 S1） |
| 4 | 纯 C 最小自举工具链 | **S2** | crt_e2e 29/0、musl_e2e 51/0、realloc 白盒 19/0、PyVM 黄金模拟器 | 纯 C 判据器进 stage 闭环（§2 第一二行）→ S1 |
| 5 | 大型语料压测 | **S3** | c99_corpus 194/24XFAIL/2 UNEXPECTED；c-testsuite 00200 在修；llvm 阶梯未启动 | 2 UNEXPECTED 清零 → S2；llvm-tblgen 阶梯独立立项 |
| 6 | trirv_soc 软核与板级 | **S3** | 仅设计文档（RTL 参数表已交付） | ADR-01 v2 对齐单签署 + RTL 对照冻结向量可构建 → S2；跨仓端到端开板 → S1（排在线 1 P0 清零后，R3 禁跨口径） |

**binary_int 方言**：**S3**（用户裁决 2026-12-30）。fcvt_roundtrip exit=101 修复并绿后升 S2；
与原生 trit-40 主干升 S1 解耦（除非真实阻塞 seed40/selfhost_l3）。

## 4. 表 4：违规、棘轮与变更豁免规则

| 规则 | 内容 |
|---|---|
| R1 | 禁止私自放宽棘轮阈值——**上限禁抬高、下限（如 MIN_FNS）禁下调**；调整必须附"重推导依据 + 实测命令输出" |
| R2 | 禁止在纯重构/字长迁移 commit 夹带语义改动（本轮实证反例：tinycc Makefile 陈旧 .o 假绿/假红——哈希判据已修） |
| R3 | 禁止 trit-40 / trit-45（或任何未定态产物）跨口径联调 |
| R4 | 字长迁移 golden/diffid 变更：独立分支/独立 commit 逐项标注"预期字长变化重算" vs "逻辑语义差异"（合规实例：hir_dual_sha.json / hir_general_c_sha.json 独立重冻，复跑两遍稳定绿 + 能红自证） |
| R5 | XFAIL 必须附基线同败证据指针（合规实例：93_bitint / 8 例 binint 均"45 基线 HEAD 102f1f67 同点失败"） |
| R6 | tri-tcc 新鲜度按内容哈希判据（tcc_fresh，import 期强制），mtime 判据废止 |

## 5. 表 5：缺口补齐优先级

| 级 | 目标 | 前置 | 改动范围 | 验收命令与判据 |
|---|---|---|---|---|
| **P0-1** | guest 链接器 strlen 调用点缺陷（seed OOM）——**独立立项头号 P0**（用户裁决，严禁与 binint 窄化合并） | 无 | tinycc/tri-link 调用点级 | `trirv_vm seed40.trv -- h.c -o o.trv` exit=0 → 解阻 selfhost_l3/T6b/Mini-Selfhost/guest_float_const |
| **P0-2** | tests/_build_cache.py 依赖键漏源（已修：tcc_fresh 内容哈希 import 期强制） | 无 | tests/selfhost_l2_tcc.py | tcc_hermetic/multi_tu/abi_e2e rc=0（已实测） |
| **P0-3** | binary_int long double rodata 编码（fcvt_roundtrip exit=101） | 无 | tinycc rodata 写入路径 | float_vm_cvt 5/5 |
| **P0-4** | Tier1 余 8：B1.0 576 项差分、c-testsuite 00200、ISA 锁 J 子项、W2.2 前置 tier1 口径等 | 部分依赖 P0-1 | 见任务树 A1/D2/E1 | `--tier 1` rc=0 → 线 1 达 S1 |
| **P1** | Support Tiers 真源落 docs（本文件）+ W1.6 MIN_FNS 969 差额逐项归因（预期清理 vs 异常丢失；确认无异常丢失后单 commit 零余量重冻至 1281） | 用户已裁决 | tests/hir_general_c.py | 归因清单 + 重冻后 221/0 |
| **P1** | 语义判据 .py 纯 C 化（§2 二分类的"必进"集合） | 无 | stage 闭环 | stage 自编译包含判据器 |
| **P1** | 监视帧 10B 跨仓 R2：立即签署 ADR-01 v2 对齐单；RTL 仓独立分支对照冻结向量（80'h55555555555555555552→10B 大端）推进；跨仓端到端联调排在 trirv_cc P0 清零后 | 无（双仓并行备战） | trirv_soc 仓 | 冻结向量编码比对绿 |
| **P2** | cc_float_guard NEG 面抽迁（仍适用 TF40 的边界负例迁入现行 TF40 负测集；套件本体已按自述契约拆除，Git 历史+ADR 一行备注留痕） | 无 | tests/ | TF40 负测集含迁入项且 rc=0 |
| **P2** | llvm-tblgen 阶梯、开板 | P1-R2 | 跨仓 | 独立立项 |

## 6. 悬决项处置记录（2026-12-30 用户裁决，已生效）

1. cc_float_guard：彻底拆除，不保留僵尸套件；有效 NEG 迁 P2。✅ 已执行拆除
2. binary_int：暂定 **S3**，与原生主干升 S1 解耦。✅ 本文件 §3
3. A1：独立立项头号 P0。✅ 本文件 §5-P0-1
4. W1.6 MIN_FNS：暂缓改阈值，先 969 项逐项归因。✅ 本文件 §5-P1
5. 监视帧 10B：对齐单先行、联调延后。✅ 本文件 §5-P1
