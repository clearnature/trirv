# G3 T1.4 前置：mode0 依赖测试「迁移 vs 归档」只读分类矩阵（2026-12-25）

状态：**2026-12-25 用户批准 T1.4 全范围执行；执行结果见 `w53-t14-result.md`，决策/豁免见 `adr-no-exceptions-single-hir.md`（本页保留为前置只读分析原稿）。**
口径：T1.4 删除对象 = 12 个 `cpp/c/cpp_lower_*.c`（2,514 行）；删除前必须先处理仍依赖 `mode0`（`TRV_CPP_IR=0` / `--text` / `trirv_cpp_legacy_text_run` / 降级 C 文本）的测试与工具。**C 前端 `hir_general_c` 的「模式 0」是 C 编译器旧 HIR 路径（`TRV_HIR_EXPR` 相关），与本 C++ cfront 的 `cpp_lower` 降级 C 无关，不在本矩阵范围。**

## 1. 行为语义测试（a 类：删 mode0 后必须迁移，不得丢断言）

| 测试 / 脚本 | 现 mode0 用法（行号） | 保留的语义断言 | 最小迁移方案 |
|---|---|---|---|
| `tests/cpp_byvalue_guard.py` | `TRV_CPP_IR=0`（:75）产 `.c` → `trirv_cc` → VM | 类按值传参接受/退出码；用户 copy ctor/dtor 按值 E0「按值」拒绝 | 改默认 `tricpp` 写 `.hir` + `trirv_cc --hir`；保留 CASES 的 exit 与 E0 诊断断言；拒绝例核 HIR 路径同能拒（若 gate 先拒，按既有诊断码冻结） |
| `tests/cpp_cport_capacity.py` | env0（:68）产 `.c` 比 `capacity_sha256` | 64/65 成员、64/65 局部、65 形参、256/257 类、静态/虚槽等边界接受/拒绝 | 默认 `.hir` 产物重冻 `capacity_sha256`（或新增 `capacity_hir_sha256`）；保留所有 12 组边界用例与 rc 断言 |
| `tests/cpp_cport_cli.py` | env0 默认（:27）测 CLI/IO 契约 | `--version/--help/usage/缺文件/坏路径/NUL/input==output/stdout 静默` | 默认输出扩展 `.c`→`.hir`；`--text`/`TRV_CPP_IR=0` 改为断言「已退役」非零诊断（或在 T1.4 明确移除该模式）；其余 CLI 断言原样 |
| `tests/cpp_cport_e2e.py` | env0（:45）130 例 → C 文本 → trirv_cc → VM exit | 130 正例 `exit`、反例拒绝 Golden | 管线改默认 `.hir` + `trirv_cc --hir`；沿用 `frontend-frozen.json` 的 `kind/exit`；C 文本 `lowered_sha256` 不再作为本测试产品 hash（由 `w53_hir_oracle`/新 HIR golden 接替） |
| `tests/cpp_cport_scale.py` | env0（:38,:46）产 C 文本 hash + 5s 墙钟 | 2500 行/500 类/2000 函数规模产物稳定 + 延迟 | 改默认 `.hir` 产物重冻 `scale_sha256`；保留 5s 性能阈值与快照断言 |
| `tests/cpp_frontend_e2e.py` | `ENV_C` env0（:24）驱动 130 例 | `BEHAVIOR` 130 条预期 VM 退出码 | 改默认 `.hir` + `trirv_cc --hir`；逐条保留 `BEHAVIOR` exit 期望 |
| `tests/cpp_mode0_golden.py` | env0+env1（:1026-1032）CASES 的 VM/宿主 C++/宿主 C/ X1′/X1″；`REJECTS` 降级 C E0 | 100+ 多基/虚根/RAII/cast 例的 VM exit、宿主 clang++ 对拍、X1 放行/拒收去向、止血 E0 | 大件：正例行为/VM exit 改默认 `.hir`+`--hir`；X1′ 保留；X1″（与 mode0 `.trv` 字节相同）删除，改以 `w53_hir_oracle`/新 HIR golden 冻结；`REJECTS` 改默认 HIR 路径诊断；抽取共享 `CASES/X1_REJECT` 给下两项 |
| `tests/cpp_ir_dual.py` | env0+env1（:906-913）2438 条双轨锁 | 两轨字节恒等、HIRFN 准入、生产者越界负例、各合成 CASES 的 VM exit | 大件：拆出 HIR-only 断言（`w53_hir_oracle` 348 条已覆盖 X1 输出；其余合成负例/exit 迁到默认 HIR 路径 + 冻结 golden）；删 mode0 字节对照臂；保留 `cpp_ir_gate_negative` 共享源码表 |
| `tests/cpp_ir_gate_negative.py` | mode0 结局分类（`:87,:236,:471,:600`；env0 驱动 `m0`） | 门禁每条拒收理由 NEG/SHADOW/DEAD/INTERNAL 登记、变异红、负例拒收理由字符串 | 新默认 `.hir` 路径逐条重跑拒收理由；原 mode0 分类（`m0`）冻结为期望表或移除（需确认 SHADOW 证据可替代）；保留 gate 注册/变异自证 |
| `tests/t2b3_vroot.py` | env0+env1（:240,:299）test28/31 降级 C 字段偏移 + VM exit + X1 两轨字节 | 虚根前缀布局字段偏移/尺寸、VM exit、X1 去向 | 行为/exit 可改默认 HIR+`--hir`；**字段偏移断言依赖 C 文本**需另立 HIR/结构布局探针（或保留冻结 C 文本示例作只读比对，不调用 mode0）；标为非平凡迁移 |
| `tests/w53_shift_assign.py` | env0+env1（:98-100）两轨字节 + VM exit 6 | `x >>= 1`/`x <<= 1` 三值语义 exit 6、两轨一致 | 保留默认 HIR 路径与 VM exit=6；删 mode0 臂，改与冻结 HIR golden 字节一致；`ENV_C/ENV_1` 合并 |
| `tests/x2_default_direct.py` | env0 escape 臂（:37,:149-187） | 默认 direct `.hir`/`CPPIR`、显式 =1 同默认、EH 越界默认拒绝、`compile_env_key` 区分模式 | 保留默认/=1/EH 拒绝全部断言；escape 成功臂改为断言 `--text/TRV_CPP_IR=0` 退役诊断；同步移除 `compile_env_key` 的 mode0 分支断言（见 §3） |
| `tests/w53_driver_p1.py` | env0（:50）unified/alias mode0 `.c` 逐字节 | unified/alias C++ default `.hir` 与独立 tricpp 逐字节、负例同 rc、C 前端路由 | 保留 `.hir`/负例/别名路由断言；mode0 臂改断言退役错误（若保留薄 tricpp 别名映射 `trirv-cxx`，同步命令面） |
| `tests/selfhost_l2.py` | guest `--text`（:54）→ `lowered_sha256` | guest tricpp 正例产物 hash、53 反例类/码、guest 自译行为 | guest tricpp 改默认 `.hir` 产物；正例 hash 改新冻结 HIR 表；反例类别/码保留 |
| `tests/selfhost_l2_tcc.py` | guest `--text`（:161）tri-tcc 构建 tricpp | 二列 tri-tcc 语义对照 77 正/53 反、ABI 探针、自检 | 同上改默认 `.hir` 输出对比 HIR golden；确认 tri-tcc 能编删 12 文件后的 cpp/c（预计减小，需实测） |
| `tests/tcc_hermetic.py` | guest `--text`（:73）样例 | 两次 hermetic 构建逐字节、--version/types/units、样例 L2 golden | 样例改 `.hir` 路径 + 对应 golden；其余不变 |
| `tests/tcc_cpp_fuzz.py` | host env0 + guest `--text`（:77-78）C 文本差分 | 40 变异例 host/guest 产物逐字节、反例类别 | 两路改默认 `.hir` 产物逐字节比较；反例类别保留 |
| `tests/w53_g3_entry_lock.py` | 自身锁定 legacy 兼容（:71-102） | 默认只走 `cpp_ir_emit` 的结构/行为断言 | T1.4 后改断言：默认路径 HIR 保持 + `--text`/`TRV_CPP_IR=0` 返回明确退役诊断（不再要求产出 `.c`） |

## 2. 纯 legacy 双轨/对照测试与历史工具（b 类：可在 (a)+`w53_hir_oracle` 覆盖后批准归档/移除）

| 文件 | 现依赖 | 归档理由 / 备注 |
|---|---|---|
| `tests/cpp_byte_identity_wl.py` | whitelist 空时无 mode0 执行；有条目/`--red` 走 env0+env1 | 白名单为空；HIR-only 348 条已锁定输出；归档白名单契约（`byte-identity-whitelist.yaml` 注释转为历史） |
| `tests/cpp_cross_backend.py` | env0 C 文本 → `trirv_cc` + `tri-tcc` 双后端 | tri-tcc 无 HIR 消费面；纯 C 文本桥；行为/语义由 (a) 的 frontend e2e + `w53_hir_oracle` 覆盖 → 归档 |
| `tests/cpp_cport_lower.py` + `tools/lower_diff.sh` + `lowered_sha256` golden | 纯降级 C 字节 golden | C 文本 golden 本身退役；保留冻结产物历史归档；由 `cpp_cport_e2e` → HIR 迁移与 `w53_hir_oracle` 接替 |
| `tools/audit_cport_fuzz.py` | env0 C 文本模糊审计 | 历史审计/报告工具；冻结快照为 C 文本 → 归档 |
| `tools/audit_cpp_subset.py` | env0 探针 | 历史只读审计 → 归档 |
| `tools/coverage_cport.py` | env0 行覆盖（生成 COVERAGE.md） | 历史报告 → 归档 |
| `tools/cpp_oracle_diff.py` | env0 C 文本 × clang++ | 历史 oracle 报告；语义真值由 HIR golden/exits 接替 → 归档 |
| `tools/cpp_oracle_strict.py` | env0 C 文本 L1-L5 | 历史严格 oracle → 归档 |
| `tools/ir_coverage.py` | env0 降级 C 插桩统计 | X0 历史分析 → 归档 |
| `tools/lower_freeze.py` | env0 产 C 文本 hash 对照 golden | legacy 冻结工具 → 归档 |
| `tools/oracle_coverage.py` | env0 覆盖报告 | 历史报告 → 归档 |
| `tools/routeb_golden.py` | `env TRV_CPP_IR=0` 在 `--at` 历史提交树运行 | 历史基线重建工具（按历史树自己的工具链）；归档说明即可，不参与当前树门禁 |
| `tools/x1_fallback_classify.py` | env0 降级 C | 历史 X1 分析 → 归档 |
| `tools/x1_preflight.py` | env0 降级 C | 历史 X1 预检 → 归档 |

## 3. 删除 12 文件后可一并移除/收口的残余接口

| 接口 | 现状 | 建议 |
|---|---|---|
| `cpp/c/cpp_lower_*.c`（12 文件/2,514 行） | T1.4 删除对象 | 待批准后按依赖序分批删除（独立 commit，每批跑 `w53_hir_oracle`、`cpp_ir_dual`(迁移后)、`diffid`、`selfhost_std_lock`、`unsafe_block_lock`、fast/full） |
| `cpp/c/cpp_lower_legacy.h` | T1.1 新建（61 原型） | 随 12 文件一并删除；`cpp_lower_tu.c` 的 `trirv_cpp_legacy_text_run` 随之消失 |
| `tricpp.c` legacy 入口/`--text`/`TRV_CPP_IR=0`/`force_c`/usage `[--text]` | 默认已只走 `cpp_ir_emit`；legacy 仍兼容 | 删除 `#include "cpp_lower_legacy.h"`/`force_c`/`--text` 解析/`TRV_CPP_IR` 分支/usage `[--text]`；显式传入 `--text` 或 `TRV_CPP_IR=0` 建议返回明确退役诊断（exit 2 + 固定文案）而非静默走 HIR，便于迁移期定位；同步 `w53_driver_p0/p1`、`w53_g3_entry_lock` |
| `tests/_g3_legacy.py` | T1.3 临时排除清单单一真源 | 12 文件删除后不再需要过滤；从 `hir_general_c.py`/`tools/diffid.py`/`tools/hir_fallback_survey.py` 移除 import/filter 后归档删除（数字口径会自然保持 105 文件/42 输入，勿改回） |
| `tests/_build_cache.py::compile_env_key` | 仍按 `TRV_CPP_IR=0/1` 编码缓存键（:213-216） | legacy 若退役，移除 mode 分支（或保留单值常量）；同步 `x2_default_direct` 的 key 断言 |
| `cpp/c/cpp_lower.h` | 仅 core 声明/类型（T1.1 已拆） | 保留；清掉遗留 `legacy (G3 T1.1)...` 注释即可；`cpp_ir.h`/`cpp_ir_emit.c` 中引用 `lower_tu_run`/`cpp_lower_vtbl` 的注释改历史口径 |
| `tests/cpp_mode0_golden.py` / `tests/cpp_ir_dual.py` / `tests/cpp_ir_gate_negative.py` 共享 `CASES/X1_REJECT/SYNTH` | 互相 import | 迁移时必须先抽共享表到独立模块或复制后再改，避免删旧文件引连锁红 |
| `tests/golden/frontend-frozen.json` | 含 `lowered_sha256` 与 `exit/kind` 等 | `exit/kind` 供 (a) 迁移用；`lowered_sha256` 随 `cpp_cport_lower`/`lower_freeze` 归档冻结；`cpp_hir_only_sha.json` 为 HIR 冻结真值面 |
| `cpp/c/LOWER-PORT-PLAN.md`、`cpp/c/COVERAGE.md` 等 | 历史移植文档 | 标注历史/归档，不改代码行为 |

## 4. 推荐执行顺序（待用户拍板）
1. 先批 (a) 低耦合行为测试：`w53_shift_assign` → `x2_default_direct` → `w53_driver_p1` → `cpp_cport_cli/e2e/scale/capacity` → `cpp_frontend_e2e` → `cpp_byvalue_guard` → `selfhost_l2/tcc*`/`tcc_fuzz`/`tcc_hermetic`；每项独立 commit + 新 HIR golden（按规则允许重冻，不静默）。
2. 再批大件：`cpp_mode0_golden` + `cpp_ir_dual` + `cpp_ir_gate_negative` + `t2b3_vroot`（先抽共享表/迁移断言，保留等价行为与 VM exit）。
3. 收口 `tricpp.c` legacy 入口、`w53_g3_entry_lock` 退役断言、`_build_cache` key、注释；归档 (b) 测试/工具；`tests/_g3_legacy.py` 清理。
4. 分批删 `cpp_lower_*.c`（12 文件）+ `cpp_lower_legacy.h`；每批验收 `w53_hir_oracle` 8/0、`diffid` 0、`selfhost_std_lock` 219/0、`unsafe_block_lock` 31/0、fast；最后全量。
5. 后续对外驱动命名 `trirv-cxx` 薄别名与 SPLIT-CC 入口另开批次规划，不混入 T1.4。
