# W5.2 首片：SourceLoc 行列表示（2026-12-24）

状态：**已落地并推送（`701cb39` / 回填 `05c0d91`，2026-12-24；origin/cpp-frontend `05c0d91`）**。启动条件：W4.1d 堆实测 ≤28.00%（2026-12-24 `a5156f1` 测 14,062,635 / 50,266,112 = 27.976%，余量 11,876 tryte）。本片是蓝图 §5「W5.2 首片（Week 3–4）」：统一词法/预处理/诊断层的第一步，首片 ≤50 行 `cc/cc.c`，立 `SourceLoc` 行列表示。

## 一、改动（`cc/cc.c`：+26 / −9 行，净 +17 行；≤50 行）

- `SourceLoc { int line; int col; }`：1 起始行 + 物理行内 1 起始字节列（tab 记 1 列；当前为预处理后文本列，宏展开前的原始列映射留待后续片）。
- **Token 布局不变**（W5.1 锁：45 tryte = 5×9 槽，`TOK_SEG_SIZE=4096`、段分配 184,320 tryte 不变）：行号仍存 `Token.line`；列号复用该 kind 的死槽——`TK_STR` 用 `numw`（字符串长度仍在 `slen`），其余 kind 用 `slen`；统一只经 `tok_srcloc()` 读取。未新增 Token 字段、未改 token 段大小/释放路径、未碰 Arena/HIR。
- `LexState` 增 `LEXCOL`、`LINESTART`；`lex()` 以 `src` 起点初始化；`lex_more()` 在普通换行与块注释内换行复位 `LINESTART`，每个 token 前算 `LEXCOL = (int)(p - LEX.LINESTART) + 1`，EOF token 同样记列；`tok_push()` 写入紧凑列槽。
- `tok_context()`（仅 `TRV_CTX=1`，默认关）从 `L%d` 改为 `L%d:%d` 输出行列；`expect` 首行、默认诊断文本、`parse_primary` 调试输出保持原样，无默认行为偏移。
- 锁 `tests/w52_srcloc.py`（已注册 `run_all_tests.py` fast 套件，第 280 套）。

## 二、锁与定向回归

- `tests/w52_srcloc.py`：常规 **6 PASS / 0 FAIL**；`--red` **9 PASS / 0 FAIL**。行为面覆盖：普通 token 行列（`int main(void)` 的 `(` = L1:9、行 4 的 `{` = L4:11）、`TK_STR` 分支（`"ab"` = L3:15）、>255 列长行（300 空格后 `x` = L4:301、`;` = L4:306）、`#line 400` 行标记后（`x` = L403:9）、默认无 `TRV_CTX` 时诊断不变。`--red` 三变异（删每 token 列计算 / 删换行 `LINESTART` 复位 / 删非字符串列槽）均被 `source_problems` 报出。
- 定向回归（本片）：`w51_token_stream` 8/0（Token 仍 45 tryte、2 段=368,640 tryte、`TRV_TOK_SELFTEST ok`），`cc_float_parse` 29/0，`cc_float_threeway` 17/0，`cc_complex_nested` 24/0，`cc_multi_error` 38/0，`cc_ownership_lock` 22/0，`cc_pp` 89/0，`lex_escape` 336/0，`hir_float` 54/0，`hir_survey_tool` 20/0，`cc_float_guard` 59/0，`hir_default_gate` 12/0。
- golden：`hir_general_c` 重冻 **237/0**（116 条；仅 `S:cc/cc.c` 源哈希 `592d788c…`→`aef28b0d…` 与产物 sha `5df2c813…`→`f3daa3fc…` 变化，其余 115 条逐字节未变；扫掠 IR 2,423/2,423 = 100%，HIRFB 0）。

## 三、必跑实测（每片口径）

- **diffid：成立** — 基线 `72c1bc1`（未前移）；输入 53 例、基线接受 52（拒 `tests/corpus/declit_whitebox.c`）、目标文件相同 52 / 不同 0、最终链接接受 4 / 相同 4 / 不同 0、ASan/UBSan 报错 0；自编译产物 1,270,514 B sha256 `36cfb935fd64cf9f…`（旧 1,269,972 B / `234f46d581eceadd…`）。
- **`selfhost_heap`：17/0，峰值 14,049,270 / 50,266,112 = 27.950%**（解析完成 = 编译完成 = 30,826,486 − 16,777,216；较 W4.1d 堆收口 14,062,635 = 27.976% **−13,365 tryte / −0.027 点**；距 ≤28.00% 线余 **25,241 tryte / 0.0502 点**；距 33% 停线余 5.0502 点；VM 插桩自编译 490s）。堆对源码形状呈台阶响应（±33K 级），该读数是本片代码形状的实测，不当作长期余量。
- **`selfhost_l3`：PASS** — stage1 冒烟 + 电池 29/0、stage2 电池 29/0、stage2 与 stage1 逐字节一致（75e9 帽、毒化默认开；hermetic 默认关未跑）。
- **提交门禁**：`.githooks/pre-commit --fast` **通过** — 280 套 501.1s（PASS 280 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0）；代码提交 `701cb39`（未用 `--no-verify`），日志 `tmp/w52_probe/commit.log`（本地不入库）。

## 四、边界与后续

- 本片只立 `SourceLoc` 表示 + 列追踪 + `TRV_CTX` 上下文显示；尚未统一预处理器/完整诊断层，未合并 `cpp/c` 与 `cc/cc.c` 词法器，不声称 W5.2 完成。
- 列号是预处理后文本物理字节列（含宏展开文本），不是原始文件宏参数内列；行号仍沿用现有 `#line`/换行记账。
- W5.2 硬停线：堆撞 33% 停；每片 `diffid` 0 + 堆实测。后续片序、检查点收口与阶段 A–D 计划见 [`w52-execution-plan.md`](w52-execution-plan.md)。
