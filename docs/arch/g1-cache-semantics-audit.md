# G1 缓存 / 语义纪律常态核查（2026-12-22，只读）

范围：环境键、陈旧二进制、白名单、负例、ASan/UBSan、`diffid`、L3 常态核查。基线：固定提交 `c0e7561`
（源码批终点 `ce3325e`，与 `da97449` 同码）；不改 `cc.c`、不跑新的全量门禁（引用 2026-12-22 `push_w24c` 结果）。

## 1. 逐项证据

| 项 | 代码/命令锚点 | 本次核对结论 |
|---|---|---|
| **环境键** | `tests/_build_cache.py:220` `compile_env_key()`：只把 `TRV_HIR_EXPR`（`=0` vs 默认/`=1`）纳入键；`ensure_trvo` 键 = `cc_build_key` + `compile_env_key` + 源/`-I` 全部内容 + flags（:324）；`TRV_CC_HOST_FLAGS` 在 `cc_build_key` 经 `host_extra` 纳入（:221） | `TRV_HIR_EXPR=0` 与默认/1 键不同（`hir_default_gate` 13/0，门禁内 PASS）。**发现 G1-1**：`ensure_trvo` 不再看其它会改产物的环境开关，见 §2。 |
| **陈旧二进制** | `sync_cc_bin` 按「内容 = 当前依赖的规范构建」识别（`_build_cache.py:295`，不看 mtime）；`build_host_cc` / `build_cport` 内容寻址缓存；`tests/run_all_tests.py:_build_binaries` 对 `trirv_vm` 检查 `vm.c`/`float.h` mtime（:79-95） | `cc/bin/trirv_cc` 规范绑定、宿主 gcc 缓存键覆盖全部 unity 依赖；VM 仍按 mtime 判新旧。**发现 G1-2**：VM 判新旧不按内容哈希，mtime 被伪造就可能复用旧 VM（低概率，但属口径不对称）。 |
| **白名单** | `tests/hir_general_c.py`：白名单条目的两轨必须不同 + VM 值探针 + 回到相同即 XPASS 强制撤条；`tests/cpp_ir_dual.py` 同组约束；本次门禁 `W1.6` PASS（2220/2326，128 文件） | 白名单是「已知不等，不是全绿」：被 XPASS 抓回，不只靠汇总数。 |
| **负例** | `tests/cpp_ir_gate_negative.py`、`tests/cc_hir_verify_lock.py`、`tests/cpp_ir_dual` 负例与 `--red`；本次门禁 278/278 PASS（含这些套件） | 负例/变异红在门禁内；不把「正例全绿」当拒绝面覆盖。 |
| **ASan/UBSan** | `tools/diffid.py` 带 ASan/UBSan 列；`tests/cc_ownership_lock.py` 核门禁 ASan 兜底设施；`e09a60e` diffid：目标 52/52 + 链接 4/4 + ASan/UBSan 0 | 最近可复现 ASan 证据 = diffid 实测；本次**未重跑**全量 `--san`（只能写未测，不冒充）。 |
| **diffid** | `tools/diffid.py` 基线内容寻址、`BASE_COMMIT`；硬门禁 G-DIFFID（对象/最终链接/ASan 三列、故障注入 9/9） | 本轮 `e09a60e` 与门禁 `push_w24c` 之后已有 52/52+4/4+ASan 0 记录；基线不依赖 `tmp/` 遗留。 |
| **L3** | `tests/selfhost_l3.py`；门禁 `push_w24c`：`L3 自编译 + stage2 固定点` PASS（hermetic 默认关，未跑 hermetic 列） | 固定点通过；hermetic 开关默认关闭是显式口径，不混写为「hermetic 已验证」。 |

## 2. 发现（未改代码；留待裁决/后续小批）

- **G1-1（中）缓存环境键覆盖面不全**：`compile_env_key()` 只含 `TRV_HIR_EXPR`。`cc/cc.c` 里还有会改变产物/编码的
  `TRV_PEEP`、`TRV_FORMAT`、`TRV_COMPACT`、`TRV_MAP`、`TRV_UNRESOLVED`、`TRV_ASM_UNKNOWN`、`TRV_VERIFY*` 等开关；
  本次扫描的 `ensure_trvo` 调用点（16 个测试）在正常门禁环境中不带这些变量，且 `cc_trampo.py` 只在直接 `compile_with_map`/`compile_src`
  自己的 env 里用 `TRV_COMPACT`/`TRV_MAP`，不传给 `ensure_trvo`，所以**当前门禁未观察到复用错缓存**；
  但若用户在环境里设 `TRV_FORMAT`/`TRV_COMPACT`/`TRV_VERIFY` 再调 `ensure_trvo`，内容键不区分。
  建议后续把 `compile_env_key` 扩为这些输出相关开关的规范集合（并加 `--red` 键区分自证），或 `ensure_trvo` 显式拒绝未知输出开关。
- **G1-2（低）VM 二进制重建按 mtime**：`run_all_tests.py` 只看 `vm.c`/`float.h` 的 mtime，不是内容哈希；与
  `trirv_cc` 的内容绑定不对称。建议改内容键或复用 `sync_cc_bin` 模式；当前未发现错误产物（门禁重编正常）。

## 3. 本次未做 / 边界

- 未跑全量 `tests/run_all_tests.py --san`（只引用最近 diffid ASan/UBSan 0）；未跑 hermetic L3（默认关）。
- 未改 `tests/_build_cache.py` / `tests/run_all_tests.py` 的上述发现；G1 本轮定位为只读审计，不冒充已修。
- 与 `silent-miscompile-catalog.md` §6「语料内已测」口径一致：门禁全绿是语料内证据，不是任意环境/任意输入证明。
