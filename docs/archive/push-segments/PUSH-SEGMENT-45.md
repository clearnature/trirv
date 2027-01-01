# 第四十五段推送记录（2026-12-21，测试脚本路径纪律：红锁 + 修复 + 文档，三笔）

范围承接用户 2026-12-21 的补充约束二：测试脚本不能往仓库外写文件；草稿落在 `tmp/` 或变体树自己的 `tmp/` 里；`unity_deps` 的
`<stdckdint.h>` 转发头在变体树里本地化；建 `tests/test_script_paths.py`；纪律入档、不进一票否决点。起因是做 #107 堆台阶的变体二分时，
`tests/selfhost_heap.py` 按入口所在目录算依赖的相对路径，变体树比 `cc/` 深，转发头的落位路径带出 `../`，在仓库之外建了目录（已清理）。
三笔：红锁（独立提交，`--no-verify`）→ 修复（带钩子）→ 文档。`cc/cc.c` 未动，自举堆沿用 23,676,183 = 47.1%，账本不加条目。

## 一、边界

| 项 | 45 |
|---|---|
| 起点（远端头） | `059e7e2`（段 44 终点） |
| 终点（远端） | `840ae99` |
| 提交数 | 3 笔（1 笔 test + 1 笔 tools / tests / 钩子 + 1 笔 docs-only）；另有本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 | 快车道 | 改前红 |
|---|---|---|---|
| `b2757ce` | **test: 红锁** `tests/test_script_paths.py`（判据 A 运行期钉 / B 静态判据 / C 写守卫下的落位 / D 钩子；`--red` 十二注入） | `--no-verify`（锁在 HEAD 上按设计必红；运行器行随修复笔登记） | HEAD 上 5 PASS / 11 FAIL；`--red` 可适用的 8 个变异 8 个被抓到 |
| `9c854c1` | **tools: 修复**（18 个文件）——`tests/_bootstrap.py` 把 `tempfile.tempdir` 与 `TMPDIR` 钉到仓库 `tmp/sys_tmp/`，`_build_cache` 跟着 import；补钉 import ×4（`isa/test_isa_completeness.py`、`tests/mbwc_e2e.py`、`bench/bench_cc_backend.py`、`bench/bench_float.py`）；显式系统路径改仓库 `tmp/`（`tools/probe_selfhost.py` 三处、`tools/audit_cc.py`、`bench/` 三个脚本六处）；`_build_cache` 的 `source_tree` / `port_host_dir` / `dep_relpath`（`unity_deps` 先取变体树里的转发头；落位路径三级保证不带 `../`）；`tests/selfhost_heap.py` 抽出 `stage_sources()` 并加 `--src-root` / `--tag`；`tools/heap_phase_probe.py` 抽出 `stage_deps()` 并加 `--src-root` / `--tag`；`.githooks/pre-push` 写日志前 `mkdir -p tmp`；`selfhost_std_lock` L9 白名单 7 → 5 行；运行器行 | 238 / 401.0s | 修后 16 / 0，`--red` 12 / 12 |
| `840ae99` | **docs**：hard-gates 新节「持续：测试脚本路径纪律」G-SCRIPT-PATHS（纪律，不是一票否决点）+ 状态行；案例页 §五（变体测量的一等选项）；盘点 §十二 补充约束二的落地指针；架构 README；[`PUSH-SEGMENT-44.md`](PUSH-SEGMENT-44.md) | 纯文档，钩子跳过 | — |

## 三、关键数字

- **pre-push 全量**（`tests/*.py` 改动 = 代码面）：**258 套 734.7s：PASS 258，FAIL 0，XFAIL 0，XPASS 0，TIMEOUT 0，MISS 0**。隔离 worktree
  （`tmp/routeb/step9/push47` @ `840ae99`，冷缓存）；墙钟 750 秒；推送输出 `tmp/push45-20261221.log`、全量日志
  `tmp/push45-full-20261221-122104.log`（gitignore；worktree 推送后已移除，日志拷到了主树）。套数 257 → 258：新增
  `tests/test_script_paths.py`。`wasm_spec_smoke` 在 worktree 里没有 `tmp/wabt/`，套件行报环境性 SKIP 而按 PASS 计（与段 40–44 相同）。
- **修复笔的 pre-commit 快车道**：238 套 401.0s：PASS 238 / FAIL 0。
- **盘点（AST；受控 `.py` 路径 359 个，含 6 个根目录符号链接，真身 353 个）**：64 个脚本建临时文件、219 处调用，其中 **187 处不带
  `dir=`——全落系统临时目录**；显式系统路径 `tools/probe_selfhost.py` 三处、`bench/` 三个脚本六处。`tests/mbwc_e2e.py` 里的
  `os.path.join(ROOT, "..", "tmp")` 不算逃逸（它的 `ROOT` 是 `tests/`，`..` 正好是仓库根）。
- **修复后不动的部分**：187 处调用点一行没改；`cc/cc.c` 未动；`tests/selfhost_heap.py` 默认口径 17 / 0，峰值 **23,676,183 = 47.1%**
  （与账本第 240 条逐 tryte 相同）。
- **变体测量的一等选项**：同一份源码经 `--src-root tmp/x1gateneg/w29/vtree --tag v29`（嵌在 `tmp/` 下三层、只带 `cc/`）测，17 / 0，
  峰值同样 23,676,183，草稿落在变体树自己的 `tmp/selfhost_heap_v29/`；`tools/heap_phase_probe.py --src-root` 在同一棵树上 19 站点 /
  124 事件 / 73 次 brk 增长 / 21,437,775 tryte，行号对账相符。
- **相邻套件**：`selfhost_std_lock` 215 / 0（L9 白名单 7 → 5 行）；`hir_survey_tool` 20 / 0。
- **沙箱实测**（手跑，不是门禁）：`sandbox-exec` 拒绝写 `/private/var/folders` 与 `/private/tmp`，原先往系统临时目录写文件的 8 个套件
  （ISA 完整性 86 / 0、mbwc 22 / 0、cport lexer 144 恒等、parse 130 / 0、reject 130 / 0、cli 12 / 0、amp 22 / 0、本套件 16 / 0）全部 rc=0。

## 四、六波次计划里的位置

用户裁决的执行顺序：探针模型缺陷修（段 44）→ **测试脚本路径健壮性修（本段）** → W4.1 RFC 起草（docs-only，只本地提交）→ 评审
（用户卡点）→ W4.1 实现 → S6 → S8 → S9 → S10。

## 五、本段没做的 / 待裁决

- **`tmp/sys_tmp/` 会积存**：原先落系统临时目录的文件现在落仓库里，而系统临时目录有操作系统定期清理、仓库 `tmp/` 没有。实测一轮快车道
  +373 项 / 约 9.6 MB（19 项 / 88 KB → 392 项 / 9.7 MB），一轮全量在 worktree 里 373 项 / 9.6 MB。自动清理没有做，待用户裁决
  （建议 `run_all_tests.py` 开跑前清掉超过一天的条目；手动清 `rm -rf tmp/sys_tmp`）。
- **`cc/cc_backend.py` 的 `mkdtemp(prefix="trvcc_")` 没动**：Python 参考后端由测试拉起时继承钉；单独运行仍在系统临时目录（瞬态目录，
  用后即删）。新套件里把它登记为声明例外并对数据校验；要不要让它自己也钉，待用户裁决。
- 根目录 6 个符号链接里有 2 个悬空：`batch_musl_tcc.py` → `libc-musl/batch_musl_tri_tcc.py`、`gen_isa_h.py` → `isa/gen_tri_isa_h.py`
  （目标文件不存在）。不在本段范围，登记待清。
- `tests/run_all_tests.py` 两条 C11 / C23 标签仍写「39 例」（实测 40 / 0 / 0）——登记待清，未改码。
- 段 43 记下的「钩子侧的修复（写日志前 `mkdir -p tmp`）待另成笔」——本段已随修复笔落地。
- 原先驱动变体测量的 scratch 包装脚本（`tmp/x1gateneg/w27/heapvar.py`、`phase_wrap.py`）已被一等选项取代，不再维护。
