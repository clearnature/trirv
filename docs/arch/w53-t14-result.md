# W5.3 / G3 T1.4 结果：单轨 Typed-HIR + `-fno-exceptions`，legacy 全退役（2026-12-25）

状态：**T1.4 已执行完成并推送**：`f297d4c`（实现）+ `f68c537`（收尾清理），唯一一次全量
**308/0 PASS，593.9s**（日志 `tmp/t14_full_gate_308.log`），已 `git push` 至 `origin/cpp-frontend`
（`27dfacb..f68c537`，`HEAD==origin=f68c537`）；冷缓存 T5 实测另见
[`w53-t5-cold-cache-result.md`](w53-t5-cold-cache-result.md)。决策/边界 #4 显式豁免见
[`adr-no-exceptions-single-hir.md`](adr-no-exceptions-single-hir.md)；前置只读矩阵见
[`w53-g3-t14-prematrix.md`](w53-g3-t14-prematrix.md)；后续 `trirv-cxx`/SPLIT-CC 规划见
[`w53-t14-trirv-cxx-splitcc.md`](w53-t14-trirv-cxx-splitcc.md)。

## 1. 删除与归档（最终删除行数）

- **删除**：`cpp/c/cpp_lower_*.c` 12 个文件 **2,519 物理行**（= 2,514 行历史 legacy + T1.1
  增补的 5 行 `trirv_cpp_legacy_text_run` 入口包装；前置页旧记 2,514 为历史口径）+ `cpp/c/cpp_lower_legacy.h`
  **70 行** → 合计删除 **2,589 行**；`cpp_lower_tu.c` 中 `trirv_cpp_legacy_text_run` / `lower_tu_run`
  一并消失。`cpp/c/cpp_lower.h` 只保留共享 core 声明（清掉 legacy 注释后 138 行）。
- **归档 EH**：17 条 EH 正例源码 `git mv` 到 `tests/archive/eh/`；6 条内联 EH 合成例 + 2 条 EH
  catch-table 上限用例源码/旧手算进 `tests/archive/eh/mode0_golden_eh.json`；`README.md` 注明未来
  `EH-in-HIR` RFC 可直接当语义回归包。活跃门禁逐条断言 `带异常处理的 TU`、非零、无产物。
- **归档容量**：`params_65` 源码 → `tests/archive/capacity/params_65.cpp`（README 说明 HIR
  `IR_MAXPARAMS=32` 与消费者硬上限无法不改 `cc/cc.c` 绕过）。
- **归档 (b) 类**：`tests/archive/legacy/{tests,tools}/`：原 14 项（`cpp_byte_identity_wl.py`+白名单、
  `cpp_cross_backend.py`、`cpp_cport_lower.py`+`lower_diff.sh`+`lower_freeze.py`、`audit_cport_fuzz.py`、
  `audit_cpp_subset.py`、`coverage_cport.py`、`cpp_oracle_diff.py`、`cpp_oracle_strict.py`、`ir_coverage.py`、
  `oracle_coverage.py`、`routeb_golden.py`、`x1_fallback_classify.py`、`x1_preflight.py`）及其依赖的
  `tests/oracle_strict.py`、`tests/routeb_golden.py`；另归档已退役临时过滤 `tests/_g3_legacy.py`。
  活跃 `cpp_semantics_fuzz.py` 改为纯 HIR；`cpp_ir_dual.py`/`cpp_mode0_golden.py` 文件名按历史 trace
  保留但已无 mode0/双轨分支。
- **入口残余清理**：`tricpp.c` 删除 `--text`/`force_c`/`legacy_text`/legacy 调用；`TRV_CPP_IR=0` 或
  `--text` 显式报 `tricpp: --text / TRV_CPP_IR=0 removed; use default HIR path`、exit 2、无产物；
  `TRV_CPP_IR=1` 与未设等价。`_build_cache.compile_env_key()` 改为单值键；`_g3_legacy` 过滤已从
  `hir_general_c.py` / `tools/diffid.py` / `tools/hir_fallback_survey.py` 移除。
- **`w53_g3_entry_lock.py`**：永久防回流锁（10 PASS / 0 FAIL；`--red` 5 PASS / 0 FAIL）——断言
  无 12 文件/无 legacy 头/无 `trirv_cpp_legacy_text_run`/无回退分支、默认/显式=1 `.hir` 相同、
  旧 flag 明确报错无产物；`--red` 塞回一条 legacy 调用/声明必被源码锁报出。

## 2. 三个小缺口最终处置

| 缺口 | 处置 | 证据 |
|---|---|---|
| `params_65` | **归档 + 明确拒收**（非纯 `cpp/c/` 可修）：生产者 `IR_MAXPARAMS=32`（`cpp/c/cpp_ir.h`），且 `cc/cc.c::hirl_func_line` 硬拒 `np > 32`；按边界 #5 不碰 `cc/cc.c` | 活跃 `cpp_cport_capacity` 断言 `形参数超限或无名形参`、无产物；11 个其余容量 HIR golden 全匹配；12 PASS |
| `mb_ref_addr_upcast`（`&引用变量`） | **纯 `cpp/c/` 修复**：`cpp_ir_gate.c` 放行 `LVK_DEREF` 取址并补 `&*p` 递归；`cpp_ir_stmt.c` 引用返回走新增 `ir_gate_ref_value` | HIR 5 函数 / 50 节点，VM exit=2；保留在 `cpp_mode0_golden` 活跃例 |
| `mb_virt_call_recv`（引用返回自由调用作虚调用接收者） | **纯 `cpp/c/` 修复**：`cpp_ir_gate.c::g_recv` 对 `NK_FREECALL && ctype_is_ref(sty)` 放行（指针返回自由调用仍拒，既有「接收者形态」负例保留） | HIR 10 函数 / 131 节点，VM exit=20；保留在 `cpp_mode0_golden` 活跃例 |

两处门禁修复同时使旧 `GATE_STRICTER` 的 `&r` / `&(*p)` 形状转为正例（`cpp_ir_dual` 内 `GATE_NOW_POSITIVE`
各验 exit=5），并同步更新 `cpp_ir_gate_negative` 注册（删两条失效理由、替换「取地址实参」负例）。

## 3. (a) 类 18 项测试迁移结果（单轨 HIR）

| 测试 | 结果/口径 |
|---|---|
| `cpp_frontend_e2e.py` | 60 非 EH 正例（HIR→--hir→PyVM/CVM）+ 53 反例诊断 + 17 EH 归档拒收 + gscope；**367 PASS / 0 FAIL** |
| `cpp_cport_e2e.py` | 60 正例 exit==Golden + 53 反例类码一致 + 17 EH 归档拒收；零 skip；**0 FAIL** |
| `cpp_mode0_golden.py`（文件名保留） | 130 活跃例（原 134 − 6 EH + 2 非 EH RAII/隐式析构补例）VM/宿主 clang++ 双面 == 手算 + 8 归档 EH 拒收 + 5 止血 E0 + 3 非 EH 硬报错 + 旧 flag 报错；**409 PASS / 0 FAIL** |
| `t2b3_vroot.py` | 6 虚根例 VM/宿主 clang++ + HIR STRUCT 布局（B 0/9/18/27 尺寸36、C 0/36 尺寸45）；test28/31 HIR 兼容；**31 PASS / 0 FAIL** |
| `cpp_byvalue_guard.py` | **5/5 PASS** |
| `w53_shift_assign.py` | 单轨 HIR exit 6 + 值位置诚实拒收；**8 PASS / 0 FAIL** |
| `x2_default_direct.py` | 默认/`=1` .hir 相同 + EH 拒收 + 旧 flag 报错 + 单值缓存键；**20 PASS / 0 FAIL** |
| `w53_driver_p1.py` | unified/alias C/C++/`--hir` 逐字节 + legacy 报错无产物；T1.4 时 **13 PASS / 0 FAIL**，`81d7c11` 增加 `trirv-cxx` 别名锁后 **17 PASS / 0 FAIL** |
| `cpp_cport_cli.py` | .hir 契约 + 旧 flag 报错；**15 PASS / 0 FAIL** |
| `cpp_cport_capacity.py` | 11 组 HIR golden + `params_65` 拒收；**12 PASS / 0 FAIL** |
| `cpp_cport_scale.py` | HIR golden `268224f7…`；0.07s < 5s |
| `selfhost_l2.py` | guest tricpp：60 正例 HIR 恒等 + 53 反例类码一致 + 17 EH 归档拒收；**0 FAIL** |
| `selfhost_l2_tcc.py` | tri-tcc 第二列同上 + ABI 探针；**0 FAIL** |
| `tcc_hermetic.py` | 双构建逐字节一致 + 样例 HIR golden PASS |
| `tcc_cpp_fuzz.py` | 单轨 HIR host/guest 逐字节；40 例 21 恒等/19 拒绝；**0 FAIL** |
| `cpp_ir_dual.py`（文件名保留） | 48 模块/267 函数/4674 节点 + 288 合成正例节点数/exit + 新放行形状 + 越界/门禁负例 + 消费侧畸形负例 + 变异红 + 113 全语料扫描；**1061 PASS / 0 FAIL** |
| `cpp_ir_gate_negative.py` | 全部门禁理由登记 NEG/SHADOW/DEAD/INTERNAL + 正例 HIR exit + 变异自证；**105 PASS / 0 FAIL / XFAIL 1**；`--holes-red` **106/0** |
| `w53_g3_entry_lock.py` | 永久防回流；**10 PASS / 0 FAIL**；`--red` **5 PASS / 0 FAIL** |

配套改动：`cpp_semantics_fuzz.py` 迁单轨 HIR（N=64：same 27 / 前端拒绝 19 / UB 7 / skip 11 /
REAL_DIFF 0）；新增 HIR frozen goldens `tests/golden/cpp_corpus_hir_sha.json`（60 正例）、
`cpp_capacity_hir_sha.json`（11 容量）、`cpp_scale_hir_sha.json`（1 规模）；`hir_general_c_sha.json`
因改动 3 个 `cpp/c` 源（`tricpp.c`/`cpp_ir_gate.c`/`cpp_ir_stmt.c`）重冻 105 条（其余 102 条逐字节
不变，模式0/IR 105/105 逐字节相同，函数 2374，无行为漂移）；`w53_hir_oracle` 348 条冻结 golden
**8/0 全匹配未重冻**。

## 4. 验收读数

- **删除前 fast 全绿（边界 #1）**：287/0 PASS，**452.2s**（日志 `tmp/t14_predelete_fast.log`；当时
  registry 临时把 `selfhost_l2` 计入 fast，随后恢复其 slow=True，最终 registry 快套件 286 套）。
- **删除后定向**：`selfhost_build` PASS；`selfhost_l2`/`selfhost_l2_tcc` PASS；`hir_survey_tool`
  20/0；`unsafe_block_lock` **31/0**（BASE-A2 330/353，unbounded 30 / fixed_char_buf 164 / raw
  136；扫描面 41 文件）；`selfhost_std_lock` **219/0**（ledger `ledger_violations` 空；见 §5 回填）；
  `diffid` **rc=0**：输入 42 / 基线接受 41（拒绝 `declit_whitebox.c`）/ 对象相同 41 / 不同 0 /
  最终链接 4/4 相同 / ASan 0（日志 `tmp/t14_post_diffid.log`）。
- **删除后 fast**：**286/0 PASS，445.6s**（日志 `tmp/t14_postdelete_fast.log`；`selfhost_l2` 恢复 slow=True 后最终 fast 286 套）。
- **套数变化**：全量注册 **314 → 308（−6：routeb_golden、cpp_cport_lower、tools/audit_cport_fuzz、
  cpp_byte_identity_wl、cpp_cross_backend、oracle_strict）**；fast **291 → 286（−5；oracle_strict
  原为 slow）**。未新增独立套件，新增断言均并入既有 18 项套件。
- 边界 #3/5：未改 `cc/cc.c`、`cc/hir.h`、`cc/hir.c`、HIR 私有编码；不重跑 C2。BASE-A2 各限值
  均在（fixed 164 ≤ 182、合计 330 ≤ 353）；O2/ASan 候选二进制由当前源规范构建。
- 收尾：用户 2026-12-25 批准 T1.4 工程结果与三个缺口落点；按「最小收尾清理 commit → 唯一一次
  308 套全量门禁 → 一次 `git push origin cpp-frontend`」执行完成：实现 `f297d4c` + 收尾 `f68c537`，
  全量 **308/0，593.9s**（日志 `tmp/t14_full_gate_308.log`），推送 `27dfacb..f68c537`，`HEAD==origin`。
  之后 `81d7c11` 落 `trirv-cxx` argv[0] 薄别名锁；冷缓存并发全量 T5 在隔离 worktree @ `81d7c11`
  实测 **308/0，1017.2s**（见 `w53-t5-cold-cache-result.md`）。

## 5. 归档资产与后续

- `tests/archive/eh/`：17 个 EH 正例 `.cpp` + `mode0_golden_eh.json`（8 条含旧手算/旧报错）+
  `README.md`（EH-in-HIR 回归包说明）。
- `tests/archive/capacity/params_65.cpp` + `README.md`。
- `tests/archive/legacy/README.md` + `tests/`/`tools/` 子目录（历史 C 文本/双轨工具）。
- 后续规划：`w53-t14-trirv-cxx-splitcc.md` 固定 `trirv-cxx` 命令面协议与 SPLIT-CC 6 模块入口设计。
  `trirv-cxx` argv[0] 薄别名已落地（`81d7c11`：`trirv_driver.c` 路由 + `_build_cache.build_cxx_driver()`
  + `w53_driver_p0` 16/0、`w53_driver_p1` 17/0、`w53_hir_oracle` 8/0）；必做 T5 冷缓存并发实测已补
  （`w53-t5-cold-cache-result.md`）。SPLIT-CC 物理拆分仍按设计待做（需动 `cc/cc.c` 的步骤先另立
  RFC，每片 diffid/L3/std_lock/堆/DIAG_ASM rounds 验收）。
