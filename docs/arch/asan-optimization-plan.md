# ASan 编译器/运行时优化：TRVO 导出瓶颈与 gate_fast 提速（已实现）

状态：**已实现并实测（2026-12-27）**：单遍边界索引 + 函数名哈希已落 `cc/driver/cc_driver.c`
（TRVO 导出抽为独立 `trvo_export`），gate_fast 默认 **304s → 148s**，2–3 分钟目标达成。
以下为预研记录；实施读数见文末 §8。预研阶段未改仓库代码；实验产物在 `tmp/asan_trvo_recon/`。
范围：`cc/`、`cpp/c/`、`tools/`、`tests/` 代码均未修改；所有实验产物只落在 `tmp/asan_trvo_recon/`（临时 scratch，不入库）。  
Timeline：`tree=tree-c5b7f343e2b21d2a`；`tasks=A3`；共享任务 `task-6`。

## 0. 结论摘要

1. **self `.trvo` 241s 的主因不是 ASan 分配器，也不是 `be_obj_write.c`**。`.trvo` 导出走 `cc/driver/cc_driver.c:493-566`，对每个函数都从 `CG.NREC[0]` 重扫全部记录，并对每条标签记录线性扫描 `SYM.NFN` 个函数名，整体为 `O(F×R + F×L×F)`：
   实测 self（`cc/cc.c`）时 `F=1061`、`R=301,766`，重扫 `117,711,166` 条记录（`rec_text` 调用），标签线性查名 **9,840,301,793 次 `strcmp`**。`.trv` 路径不执行这段导出循环，而是走 `assemble_all` + `write_trv2`，耗时 4.24s（host）/ 10.97s（ASan O1）。
2. **ASan/UBSan 放大是乘性系数，不是二次复杂度的来源**：同一份 self 导出，host 78.58s（`pre_export=3.406s + export=75.170s`），ASan O1 257.56s（本机复测；会话前测 241s）。`.trvo` vs `.trv` 的巨大差距在 host 也达到 ~18.5×，ASan 只是把循环内的访问/调用检查再乘 ~3.1–3.3×。
3. **推荐修复（需用户批准后改 `cc/`）**：把 `cc/driver/cc_driver.c` 的 TRVO 导出改成单遍边界索引（不再逐函数重扫、不再对标签线性查名）。scratch 原型实测：
   - host self `.trvo`：**78.58s → 3.56s**；
   - ASan O1 self `.trvo`：**257.56s（会话前测 241s）→ 8.76s**；
   - self `.trvo` 产物 sha256 与基线完全相同：`a77de651e8e4805e…`；
   - `tools/diffid.py`（原型二进制作候选，同源 host 作 base）：rc=0，42 输入 / 目标相同 41 / 不同 0 / 最终链接相同 4 / ASan/UBSan 0，整轮 **84.99s**。
4. **按当前 gate_fast 默认 304s 估算**（`docs/arch/diffid-parallel-plan.md:123-146`：304s ≈ 非 diffid 约 56s + diffid 248s）：应用推荐修复后约 **141s（130–150s 量级）**，可以回到 2–3 分钟目标内。
5. **其余三类“纯参数/拆分”方向不足以单独达标**：
   - ASan 构建 `-O1 → -O2`：实测仅小幅（本机 257.56s → 252.32s；会话前测 241s → 229s），且仍 >180s；产物/语料未见字节变化，但需额外跑 golden/全量验证；
   - ASan 运行时选项（`detect_stack_use_after_return`、`malloc_context_size` 等）：热路径是纯计算/字符串循环，导出循环内没有 malloc/free；实测关闭 `detect_stack_use_after_return` 并把 `malloc_context_size` 降到 1 **没有加速**（265.48s，且与另一 ASan 任务并发运行），还会减少或弱化检测；
   - 按子文件拆分并行编译 + 链接合并：`.trv` 与 `.trvo` 的总耗时是**单次自编译的运行时**，不是 ASan 编译器自身的构建时间；`cc/cc.c` 是 unity 单 TU、共享静态状态，拆分不能直接保持输入/产物语义，且解决不了单进程内的导出循环。

**直接建议**：优先批准并落地 `cc_driver.c` 导出循环单遍化；ASan/UBSan 开关、diffid 输入集、检测能力全部保持不变。`-O2` ASan 构建、运行时选项、子文件拆分不列入本轮实现（详见 §4、§8）。

---

## 1. 证据与测量口径

### 1.1 构建命令

本报告中的 host / ASan 基线二进制由当前工作树 `cc/cc.c` 现编（未改源码）：

```sh
# host O2（与 gate_fast 的 host 构建同口径）
clang -std=gnu11 -O2 -I cpp/c/port_host -I cc -o tmp/asan_trvo_recon/bin/cc_host cc/cc.c

# ASan/UBSan O1（与 tools/gate_fast.sh:52-53 同口径）
clang -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
      -Wno-deprecated-declarations -I cpp/c/port_host -I cc \
      -o tmp/asan_trvo_recon/bin/cc_asan_o1 cc/cc.c

# ASan/UBSan O2（仅作对照，为纯构建参数候选）
clang -std=gnu11 -O2 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
      -Wno-deprecated-declarations -I cpp/c/port_host -I cc \
      -o tmp/asan_trvo_recon/bin/cc_asan_o2 cc/cc.c
```

运行库单元由同一 host 二进制现编：`cc/libc.c`、`cc/musl.c`、`cpp/c/port/port_rt.c` 分别产 `.trvo`。

### 1.2 两条路径实测（本机 36 线程，单进程各占一核）

| 形态 | 实测耗时 | 产物/说明 |
|---|---:|---|
| host O2，self → `.trvo` | 83.38s（首次）；带计数插桩 78.58s（`pre_export=3.406s`，`export=75.170s`） | 6,472,466 B，sha256 `a77de651e8e4805e…` |
| host O2，self → `.trv`（链接 libc/musl/rt） | 4.24s | 1,284,919 B，sha256 `064dc0cece639094…` |
| ASan/UBSan O1，self → `.trvo` | **257.56s**（本机复测；会话前测 **241s**） | 与 host `.trvo` **逐字节相同**，sha256 `a77de651…` |
| ASan/UBSan O1，self → `.trv`（链接 libc/musl/rt） | **10.97s** | 与 host `.trv` **逐字节相同**，sha256 `064dc0ce…` |
| ASan/UBSan O2，self → `.trvo` | 252.32s | 与 O1/host `.trvo` 逐字节相同，sha256 `a77de651…` |
| ASan/UBSan O1 + `ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0:malloc_context_size=1`，self → `.trvo` | 265.48s（与 O2 任务并发运行；无加速，且减少检测） | 逐字节相同，sha256 `a77de651…` |

注：248–258s 为同一机器不同时段/并发负载下的差异；`docs/arch/diffid-parallel-plan.md:135-136` 记录的前测是 241s（-O1）/ 229s（-O2），与“O2 仅个位数百分比收益”的结论一致。

### 1.3 导出循环操作计数（计数插桩，输出仍与基线逐字节一致）

在 `tmp/asan_trvo_recon/src_inst_cc/` 的 scratch 副本里给导出循环加计数器（不改仓库源码），self 实测：

```text
[recon] pre_export=3.406 s fns=1061 nrec=301766 nstr=3634 nglob=116
[recon] export=75.170 s total=78.576 s scanned=117711166 labels=9650323 strcmps=9840301793 emitted=300699
```

| 计数 | 数值 | 含义 |
|---|---:|---|
| `SYM.NFN` | 1,061 | 函数数 `F` |
| `CG.NREC` | 301,766 | 记录数 `R`（6 条 `_start` + 1061 个函数标签 + 300,699 条函数体记录） |
| `CG.NSTR` / `SYM.NGLOB` | 3,634 / 116 | 字符串/全局数量（导出非主体） |
| 重扫记录数 | 117,711,166 | 每函数从 k=0 重扫导致的 `rec_text` 调用总数 |
| 扫到的标签记录数 | 9,650,323 | 跨函数重复扫描的累计值；唯一函数体局部标签 21,345 个 + 函数边界标签 1,061 个 |
| 边界查名 `strcmp` 次数 | 9,840,301,793 | 每条标签对 `SYM.NFN` 线性查名 |
| 实际写出 `LINE` 数 | 300,699 | 正常只写一遍 |

`.trvo` 输出文件解析（`self_host.trvo`）：`FUNC=1061`、`LINE=300,699`（其中以 `:` 结尾的局部标签行 21,345 行）。数字与计数插桩吻合。

### 1.4 scratch 原型实测（未入库）

在 `tmp/asan_trvo_recon/src_opt_cc/` 复制一份 `cc/`，只替换 `cc_driver.c` 的 TRVO 导出循环为“单遍建立函数边界索引 + 按 FNS 序输出”，其它代码不动：

| 二进制/测试 | 耗时 | 结果 |
|---|---:|---|
| 原型 host，self → `.trvo` | 3.56s | sha256 `a77de651…`（与基线相同） |
| 原型 ASan O1，self → `.trvo` | 8.76s | sha256 `a77de651…`（与基线相同） |
| `tools/diffid.py <原型host> <原型ASan> --base <同源host> --jobs 8` | 84.99s | rc=0；输入 42，基线接受 41，目标相同 41/不同 0，链接接受 4/相同 4/不同 0，ASan/UBSan 报错 0 |

另在 41 个非 self 的 diffid 输入上比较 `host O2` / `ASan O1` / `ASan O2` 的 `.trvo`：接受 40 例逐字节差异 0；`declit_whitebox.c` 三种构建均拒绝（rc=1）。

---

## 2. 为什么 `.trvo` 导出比 `.trv` 编译/链接慢这么多

### 2.1 两条路径的分叉：`.trvo` 根本不调用 `be_obj_write.c`

`cc/driver/cc_driver.c`：

- `:474-489`：判定 `is_trvo`；**`if(!is_trvo)` 才调用 `assemble_all(&n)`、`reloc_resolve`、`cg_out_release`**。
- `:493-566`：`if(is_trvo)` 走独立导出：
  - `:497-520` 写 `GLOB`/`RELOC`；
  - `:521-525` 写 `STR`；
  - `:526-527` 写 `ALIAS`；
  - `:528-560` 才是主体：逐函数写 `FUNC`/`PARAM`，**内层 `for(k=0; k<CG.NREC; k++)` 从头重扫所有记录**，再写 `LINE`/`ENDFUNC`。
- `.trv` 路径（`:569-611`）才调用 `write_trv2`；`be_obj_write.c` 的 `assemble_all`（`:23-260`）与 `write_trv2`（`:289-465`）在 `.trvo` 路径完全不执行。

所以：**优化 `.trvo` 的目标不是 `be_obj_write.c`，而是 `cc_driver.c:528-560` 的导出循环**。`be_obj_write.c` 里的 `OFF_CHK` 检查点与 32KB 分块流写出（`:302-321`、`:413-433`）是 `.trv` 路径已有的线性化/缓冲设计，不是本次瓶颈。

### 2.2 导出循环的实际复杂度

原循环（`cc/driver/cc_driver.c:541-558` 的等价伪代码）：

```c
for (i = 0; i < SYM.NFN; i++) {                 // F 个函数
    for (k = 0; k < CG.NREC; k++) {             // 每个函数都从 0 重扫全部 R 条记录
        rec_text(record[k], lbuf);              // 每条记录都重新格式化
        if (text 以 ':' 结尾) {
            for (q = 0; q < SYM.NFN; q++)       // 每条标签线性查全部函数名
                if (!strcmp(symfn_name(q), name)) break;
            if (in_fn && 是函数名) break;
            if (!in_fn && 是当前函数名) { in_fn = 1; continue; }
            if (!in_fn) continue;
        }
        if (in_fn) fprintf(out, "LINE %s\n", tvo_export_line(text));
    }
}
```

工作量由三部分叠加：

1. **函数 × 记录重扫（O(F×R)）**：每个函数都要从 `k=0` 扫到自己的标签再扫完函数体；self 合计 `117,711,166` 次 `rec_text`。平均每个函数重扫约 110,944 条记录。
2. **标签 × 函数名线性查重（O(F×L×F)）**：每条扫到的标签都执行 `for(q=0;q<SYM.NFN;q++) strcmp(...)`；函数体内局部标签匹配不在函数名表中，会跑满 1,061 次；函数边界标签平均也要扫到当前位置索引。self 合计 **9,840,301,793 次 `strcmp`**。
3. **每次 `rec_text` 的字符串格式化与查表**：`rec_text`（`cc/cg/be_cg_record_emit.c:1249-1293`）按记录类型调用 `snprintf`、`regname`、`atom_name`；`atom_name_of`（`:145-148`）经 `atom_ref_get`（`:107-110`）做 3 字节 base-243 索引；`rec_getv`（`:284`）走 slab 视图。这些本身不是 O(n²)，但被重复执行 1.18 亿次后与上面的循环叠加。

### 2.3 分配/释放、字符串/拷贝、小写入、结构序列化逐项判断

| 可能嫌疑 | 代码/实测判断 |
|---|---|
| 导出循环内大量 malloc/free | **否**。`rec_text` 只写调用方栈缓冲，无堆分配；`tvo_export_line`（`be_tvo.c:92-111`）只做字符扫描；`rec_getv`/`atom_name` 只读表。导出循环每轮没有 malloc/free。 |
| 大量结构序列化 | **否（主体）**。`GLOB` 116 条、`STR` 3,634 条、`ALIAS` 少量；真正循环是 300,699 条 `LINE` + 重扫 1.18 亿次。 |
| 大量小写入（`fprintf` 逐行） | **次要**。stdio 已有缓冲；原型保留同样的逐行 `fprintf` 输出 `300,699` 条 `LINE`，整轮 host 总耗时仍降到 3.56s、ASan 降到 8.76s，说明写出不是 75s/250s 的来源。 |
| 字符串处理/拷贝 | **是（叠加项）**。1.18 亿次 `rec_text`/`snprintf`/`strlen`；每条标签 fmt 出 `tmp` 再 `strcmp`；self 里 `snprintf` 调用发生在每个标签重复扫描路径上。 |
| O(n²) 扫描 | **是（根因）**。函数×记录重扫 + 标签×函数名线性查找。`(F=1061, R=301766)` 足以解释 75s（host）/约 240s（ASan）。 |
| ASan/UBSan 放大点 | 编译器自身代码被插桩：`cc_driver.c` 内层循环、`rec_text`、`atom_name_of`、`rec_getv`、`tvo_export_line` 的每次内存读写都有 shadow 检查；函数调用/栈帧带 sanitizer 检查。`strcmp`/`snprintf`/`strlen` 的 libc 内部本身通常未插桩，但调用点参数/结果与循环控制都被插桩。**没有证据表明是 ASan 分配器/quarantine 在这里起作用**。 |

### 2.4 为什么 `.trv` 路径快得多

- `.trv` 路径不进入 `cc_driver.c` 的导出循环，而是：
  1. `assemble_all`（`be_obj_write.c:23-260`）：标签/弛豫定点迭代，按记录线性编码，轮数受 `rounds<24`、`outer<6` 约束；self 常规 2–3 轮；
  2. `write_trv2`（`:289-465`）：线性扫描 prog 槽、`OFF_CHK=32` 检查点重算偏移、32KB（`:419`）流缓冲分块 `fwrite`。
- 实测 host `.trv` 整个链路 4.24s、ASan 10.97s；其中 `pre_export`（解析 + 代码生成 + 记录拼接）在 host 为 3.406s。也就是说 `.trv` 快不是“跳过编译”，而是**避免了 `.trvo` 那个 `O(F×R + F×L×F)` 的文本导出循环**。
- ASan `.trvo` 257.56s 与 ASan `.trv` 10.97s 的 246.6s 差额，与 host 实测的 export 75.17s 同源：两端 `pre_export` 相同，差额几乎全部来自导出循环（`.trvo` 导出约占总时长 95% 量级）。

### 2.5 顺带确认：这不是本次引入的新回归

`docs/arch/diffid-parallel-plan.md:135-138` 已记录 self 关键路径：`host base/new object 69s`、`ASan object 241s（-O1）`、`ASan link 10s`，并指出 `--jobs 16` 对单进程 ASan object 无效。本报告与该记录一致，只是把 241s 拆到了具体循环与计数上。

---

## 3. 用户 5 问直接回答

### 3.1 `-O1` vs `-O2`（229s vs 241s）对产物/golden 的影响

- **对产物（本分支实测）**：
  - self `.trvo`：host O2、ASan O1、ASan O2、加运行时选项 ASan O1 四者 sha256 全部为 `a77de651e8e4805e…`；
  - self `.trv`：host O2 与 ASan O1 均为 `064dc0cece639094…`；
  - 41 个非 self 输入 `.trvo`：host O2 / ASan O1 / ASan O2 接受 40 例逐字节差异 0，`declit_whitebox.c` 三者均拒绝。
  - 结论：在这些输入上，把 ASan 构建从 `-O1` 改成 `-O2` **不改变编译器产物**，预期不影响冻结 golden（golden 本身由 host O2 口径校验，见 `tests/hir_dual.py:1012`、`tests/_golden_dual.py`）。
- **对 golden/门禁**：
  - 常规 golden 套件用 `_build_cache.build_host_cc()` 生成的 O2 host 编译器，不依赖 gate 的 ASan 二进制的优化级别；
  - 但 `tests/run_all_tests.py --san` 会用 `SAN_FLAGS` 构建 ASan 编译器并通过 `sync_cc_bin("asan")` 绑定到 `cc/bin/trirv_cc`（`tests/run_all_tests.py:145-160,687-690`）。若修改 `SAN_FLAGS`/gate ASan flags，属于门禁口径变化，必须重跑 golden 相关套件、`lsan_audit` 与全量/`--san` 验证。
  - 已知提示：`docs/ADR-ROUTE-B-CONVERGENCE.md:157` 记录过 `-O0` 插桩使 stack-depth 契约因宿主栈帧变红；`-O1→-O2` 属于已优化档，理论上栈帧不增，但仍需验证栈/深度敏感套件。
- **收益判断**：会话前测 241→229s（~5%），本机复测 257.56→252.32s（~2%），仍远大于 180s 目标；**不能单独解决 2–3 分钟目标**。若采用 §4 的导出循环修复，ASan self `.trvo` 已到 8.76s，`-O2` 的额外收益很小，不值得引入优化级别/口径变更。

### 3.2 ASan 运行时选项（`detect_stack_use_after_return`、`malloc_context_size` 等）

- 默认值（本机 clang 23.1.4，`ASAN_OPTIONS=help=1` 实测）：
  - `detect_stack_use_after_return = true`
  - `malloc_context_size = 30`
  - `fast_unwind_on_malloc = true`
  - `quarantine_size_mb = -1`、`thread_local_quarantine_size_kb = -1`
  - `detect_leaks = true`
  - `replace_intrin = true`
  - `strict_string_checks = false`
  - `detect_invalid_pointer_pairs = 0`
- 实测：在 baseline ASan O1 上设
  `ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0:malloc_context_size=1`
  跑 self `.trvo`：**265.48s**（与另一项 ASan 任务并发；baseline 本机 257.56s，无加速）。该组选项同时：
  - `detect_stack_use_after_return=0` 会关闭 **stack-use-after-return** 检测（不属于“保持全量检测”）；
  - `malloc_context_size=1` 只缩短 malloc/free/leak 报告的调用栈，不改变导出循环的语义检测，也不影响热路径（导出循环内无 malloc/free）；
  - `quarantine_size_mb` 调低会缩短 UAF 隔离窗口、提高漏检概率（官方 help 明确 “increase the chance of false negatives”），不能作为“全量检测”方案；
  - `detect_leaks=0` 已被 `gate_fast.sh:81` 限定在 diffid 这一条命令内；`tests/lsan_audit.py:73-78` 仍强制 `detect_leaks=1`。
- 结论：**没有“保持全量检测”且能显著加速 241s 的 ASan 运行时选项**。原因是 241s 花在已插桩编译器代码的 O(n²) 字符串/记录循环里，不是花在堆分配器、LeakSanitizer 或栈 UAR fake-stack 上；关检测类开关只会丢能力、不会解决循环。建议仍维持 diffid 的 `detect_leaks=0` 局部口径和 `lsan_audit` 的 `detect_leaks=1` 口径，不新增全局运行时选项。

### 3.3 ASan 编译能否按子文件分块并行编译 + 链接合并

**不能作为当前 `self` 241s 下界的解法**，原因分两层：

1. **241s 是“ASan 编译器编译 self”的运行时间，不是构建 ASan 二进制的编译时间。** ASan 编译器自身由 `cc/cc.c` 单 TU 构建，属于 `gate_fast` 默认 304s 中非 diffid 的约 56s 固定开销的一部分；即使并行化构建，也动不了 self 编译时的单进程导出循环。
2. **self 输入是 unity 单翻译单元，不能直接拆成并行 `.trvo` 子单元后合并**：
   - `cc/cc.c:27-36,44-104,204-235` 依次 `#include` `arena.c`、`type.c`、`hir.c`、`ctx.c`、`lex/lex_pp.c`、`fe_c/fe_c.c`、`cg/be_cg_state.c`、`cg/be_cg_record_emit.c`、`cg/be_cg_eval.c`、`cg/be_cg_hir.c`、`hir/hir_loader.c`、`hir/hir_gen.c`、`cg/be_asm.c`、`cg/be_tvo.c`、`opt/peephole.c`、`cg/be_obj.c`、`cg/be_float.c`、`cg/be_obj_write.c`、`driver/be_runtime.c`、`driver/cc_driver.c`；
   - 共享状态大量是 `static`：`cc/cc.c:45` 的 `SYM`、`cc/cg/be_cg_state.c:20` 的 `CG`、`cc/cg/be_asm.c:25` 的 `LINK`、`cc/cg/trirv_isa.h:102` 的 `ASM`；大量函数/宏依赖前面的 include 顺序；
   - `cc/cg/be_standalone.h` 注释明确其只服务“独立编译 lint”；`docs/arch/split-cc-be-codegen-design.md:143-159,301-303` 的 standalone 只是类型/原型 lint，不是可链接的多 TU 生产布局；
   - `tools/diffid.py:308-309` 的 self 输入固定是 `cc/cc.c`（`-I cpp/c/port -I cc`），产物/golden/基线都按这一输入口径；把它拆成多个 `.trvo` 单元会改变输入集与链接语义，不能保持 diffid 字节恒等。
3. **仓库里现有 `--parallel` 不是这件事**：`tools/selfhost_manifest.json:43-55` 的 `build.parallel.sources` 是 guest TinyCC 的 17 个 TU（`-DONE_SOURCE=0`，含 `tinycc/tcc.c` 等），由 `build_selfhost.sh:15,279-330` 驱动，和 host ASan `cc/cc.c` 自编译无关。

因此建议**不投入子文件拆分**；先做导出循环单遍化，收益更直接、改动面更小（只动 `cc_driver.c` 导出循环，不改输入、不改构建拆分）。

### 3.4 若优化成功，gate_fast 默认 304s 能降到多少（估算）

现有实测（`docs/arch/diffid-parallel-plan.md:123-146`）：

```text
gate_fast 默认 304s ≈ 非 diffid 部分约 56s + diffid（v2 --jobs 8）248s
gate_fast --full 302s；--quick 16s
```

本报告原型实测（同机 36 线程，`--jobs 8`）：

```text
diffid（原型 host + 原型 ASan） = 84.99s
```

估算（**估算，不是新门禁实测**）：

```text
优化后 gate_fast 默认 ≈ 56s + 85s ≈ 141s（130–150s 量级）
```

说明：

- 原型 diffid 的 85s 关键路径仍包含**旧基线编译器**编译 self 的 host 对象（本机约 78s；文档前测 69s）以及随后候选 ASan 链接（约 11s）。这是“候选已优化、基线仍指旧提交”时的保守数字；
- 若后续按基线前移流程把 `BASE_COMMIT` 前移到含本优化的提交，diffid 的 base 侧也会变快，diffid 可能进一步低于 85s；这属于独立基线治理步骤，不计入上面的保守估算；
- `--quick` 不变（仍不跑 diffid，16s）；ASan/UBSan 开关、42 例输入集、diffid 判定语义全部不变；
- 若只做 `-O2` ASan 构建：304s 只能降到约 290s 量级（远未到 180s）；若只调运行时选项：基本不变；若只拆编译：对 241s 无影响。

### 3.5 `tests/lsan_audit.py` / `tools/diffid.py` 的 ASan 编译命令

**`tools/diffid.py` 本身不编译 ASan 二进制**：

- 用法/约定：`tools/diffid.py <候选宿主二进制> <候选 ASan/UBSan 二进制>`（`:10-11,300-301`），ASan 列必传二进制、缺省不允许假绿；
- `run_input` 用 `[asan, src, oa, extra]` 跑对象层、`[asan, src, ea, extra+libs]` 跑链接层（`:208-254`）；
- 判定只看 `ra.returncode != 0` 或 stderr 命中 `SAN_MARK`（`:111`）：`AddressSanitizer|UndefinedBehaviorSanitizer|LeakSanitizer|runtime error:`（`:232,251`）；
- diffid 不设置 `ASAN_OPTIONS`；`tools/gate_fast.sh:77-83` 在调用 diffid 的那一条命令前局部设置 `ASAN_OPTIONS=detect_leaks=0`。
- gate 实际编译 ASan 二进制的命令（`tools/gate_fast.sh:52-53`）：

```sh
clang -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
      -Wno-deprecated-declarations -I cpp/c/port_host -I cc \
      -o $D/cc_${T}_asan cc/cc.c
```

**`tests/lsan_audit.py` 走 `_build_cache.build_host_cc(SAN_FLAGS)`**：

- `tests/lsan_audit.py:25` 导入 `SAN_FLAGS, build_host_cc`；`:113-114`：
  `asan_cc = build_host_cc(SAN_FLAGS)`、`host_cc = build_host_cc()`；
- `tests/_build_cache.py:367`：`SAN_FLAGS = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]`；
- `tests/_build_cache.py:351-352` 的实际命令模板：
  `[HOSTCC, "-std=gnu11", "-O2"] + host_extra(extra) + HOST_STDCKDINT_INC + ["-I", <root>/cc, "-o", tmp, <root>/cc/cc.c]`；
  当 `extra=SAN_FLAGS` 且未设 `TRV_CC_HOST_FLAGS` 时，等价于：

```sh
clang -std=gnu11 -O2 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
      -I cpp/c/port_host -I cc -o <tmp> cc/cc.c
```

  （`-O1` 在 `-O2` 之后，生效优化级别为 `-O1`；`host_extra` 会把 `TRV_CC_HOST_FLAGS` 追加在后面，`cc_build_key` 也把 flags 编入内容缓存键。）
- `lsan_audit.py` 的环境（`:73-78`）：删除 `LSAN_OPTIONS`，设 `ASAN_OPTIONS=detect_leaks=1`；对象层 8 路、链接层 4 路并行（`:125,142`）；
- 其它使用同一 `-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer` 口径的位置：`tests/run_all_tests.py:148-150`（`--san`）、`tests/arena_unit.py:46`、`tests/cc_type_unit.py:48`、`tests/declit_unit.py:41`、`tests/libc_realloc_wb.py:57`。若要把 ASan 口径改为 `-O2`，必须同步评估这些位置及缓存键/门禁锁；**本轮不建议改**。

---

## 4. 优化候选分级（风险 / 收益 / 改动范围）

| 类别 | 候选 | 预期收益 | 风险 | 改动范围 | 是否保持全量检测 | 建议 |
|---|---|---|---|---|---|---|
| 编译器代码（算法级，**推荐**） | `cc_driver.c` TRVO 导出单遍边界索引 + `O(1)` 函数名查找（替代逐函数重扫与标签线性查名） | self `.trvo` host 78.6→3.6s，ASan 241–258→8.8s；gate 默认约 141s | 中：导出边界语义/重复函数名/长名截断/内存/自举堆；需字节恒等与完整回归 | 仅 `cc/driver/cc_driver.c`（可能加该文件内辅助函数/哈希表；不改格式、不改 API） | 是（检测开关不变） | **第一优先，需用户批准改 `cc/`** |
| 编译器代码（局部） | 仅把标签边界查名从 `for(q<NFN)` 改成函数名哈希/atom 查找，保留逐函数重扫 | 可消掉约 9.84e9 次 `strcmp` 的一部分，但仍留 1.18e8 次重扫；**未单独实测**，预计不足以回到分钟级 | 中（同样要保证边界语义） | `cc_driver.c` | 是 | 仅在完整单遍化风险不可接受时作为中间步；不推荐作为最终方案 |
| 纯构建参数 | ASan 构建 `-O1 → -O2`（保留 `-g`、`-fsanitize=address,undefined`、`-fno-omit-frame-pointer`） | 前测 241→229s（~5%）；本机 257.6→252.3s（~2%）；仍 >180s | 低-中：产物实测不变，但属门禁口径变化；需重跑 golden/全量；`--san` 口径同步 | `tools/gate_fast.sh:52-53`（若统一则还有 `tests/_build_cache.py:367`、`tests/run_all_tests.py:148` 等） | 是（检测仍在；但影响诊断/golden 验证面） | **不推荐单独做；如做只作为附属小项** |
| 纯运行时选项 | `ASAN_OPTIONS` 调 `detect_stack_use_after_return`、`malloc_context_size`、`quarantine_size_mb` 等 | 实测无加速（265.48s，且并发负载下更慢）；不解决导出循环 | 高（丢检测/误报漏报/诊断退化） | 环境变量/门禁脚本 | **否**（UAR=0 直接关闭一类检测；quarantine 减小提高漏检） | **不做**；保持 `detect_leaks=0` 仅限 diffid 命令、`lsan_audit` 用 `detect_leaks=1` |
| diffid 调用/并行 | 现有 `--jobs 8`/`16`；追加缓存；调整 ASan 列跑法 | 当前 8/16 都已受 self 单进程限制；缓存不改善冷跑且引入陈旧风险 | 中；改输入/降层属红线 | `tools/diffid.py`/`tools/gate_fast.sh` | 若只改并行度/缓存可保持，但改跑法会弱化覆盖 | **不改判定语义**；保持 42 输入、两层、ASan 必传；导出修复后 85s 已足够 |
| 编译拆分 | 将 `cc/cc.c` 按子文件拆 TU 并行编译再链接 | 对 241s 无直接收益；仅可能影响 ASan 二进制构建（非瓶颈） | 高；unity/static/宏/include 顺序与 self 输入/产物口径变更 | `cc/` 多处、构建脚本、可能 diffid/golden | 若拆输入即违反输入集红线 | **不做**；现有 `build_selfhost.sh --parallel` 是 TinyCC guest 构建，非本路径 |

### 4.1 推荐修复的设计要点（对应 scratch 原型）

目标：**语义等价**地把“每个函数从记录流开头重扫”改成“单遍找边界、按 FNS 序输出”。

1. 先在导出开始时单遍扫描 `CG.NREC` 记录，只对“文本以 `:` 结尾且去冒号后等于某个 `SYM.FNS` 名字”的记录建立函数边界事件；
2. 用函数名哈希表（或排序/二分；self 规模 `NFN=1061`）把查名降为 `O(1)` 均摊；
3. 每个函数得到 `(start, end)`：`start` 是其首个函数名标签的位置，`end` 是下一个函数边界（任意函数名标签）的位置或 `CG.NREC`；
4. 输出阶段仍按原顺序写 `FUNC`/`PARAM`/`ENDFUNC`，仅对 `recon_start[i] >= 0` 的函数从 `start+1` 到 `end-1` 逐条 `rec_text` + `tvo_export_line` + `fprintf("LINE %s\n")`；
5. 保留 `TRV_NO_FORWARD` 跳过规则、`FUNC`/`PARAM` 打印格式、空记录/局部标签/导入前向闭包等行为。

必须保留的语义细节（实现时逐条对照原循环）：

- 函数名比较用的是 `snprintf("%.*s", (int)(len-1), L)` 截断到 127 字符后的字符串；长函数名在原实现也匹配不到，需保持同样边界（或显式拒绝并发测试）；
- 重复函数名/重复标签：原实现对每个 `i` 都找“第一个同名标签”，在下一个任意函数名标签处停下；原型用边界事件表 + `recon_start[q]` 首次赋值来保持这一行为，建议在生产实现中写针对性单测；
- 函数体前/后非函数块（`_start`、TRVO 导入体、`TRV_NO_FORWARD` 跳过函数）不输出 `LINE`；不能在单遍过程中把非边界记录误归属；
- 原型为对照方便用了 `O(NREC)` 的 `recon_bpos`/`recon_bhit` 数组（self 约 2.4MB）；生产实现建议改为 `O(NFN)`（或按边界事件动态增长）以控制 guest 自举堆峰值。落地后需跑 `tests/selfhost_heap.py`（当前峰值约 28.5%，见 `tmp/routeb/fastlane/fast_heap.txt`）与 `cc_deep`/自举类套件；
- 失败路径：分配失败按仓库惯例 `fprintf + exit(125)`，释放路径要覆盖全部新增数组；不得改变 `LINK`/`CG`/`SYM` 持久状态。

### 4.2 为什么不选“仅边界哈希”或“只优化 snprintf”

- 仅把边界查名改为哈希：保留每函数重扫 `1.18e8` 次 `rec_text`/`strlen`/`snprintf`，self 仍会处于十几秒到几十秒量级（未单独实测，不能给精确值），且改动仍要碰导出循环、风险相近但收益远小于单遍化；
- 只优化 `rec_text`/`snprintf` 或 `fprintf` 缓冲：不消除 `9.84e9` 次 `strcmp` 与 `1.18e8` 次重扫，无法解决 241s；
- 单遍边界索引一次消掉两者，且输出完全不变，是最小的高收益改动面。

---

## 5. 验证方法：保持 UAF/越界/UB 检测仍判红

### 5.1 现有门禁与自证

实现 / 改构建参数后必须至少跑：

1. `tools/gate_fast.sh`（默认）与 `--full`：确认 rc=0、diffid 汇总仍为“输入 42 / 基线接受 41 / 目标相同 41 不同 0 / 最终链接接受 4 相同 4 不同 0 / ASan/UBSan 报错 0”、heap 探针 PASS；
2. `tools/gate_fast.sh --quick`：保持 ≤30s（当前 16s）；
3. `python3 tests/lsan_audit.py`：强制 `detect_leaks=1`、清空 `LSAN_OPTIONS`，要求 46 个已知签名 0 new/0 changed/0 stale；
4. `python3 tests/lsan_audit.py --red`：注入台账外泄漏仍必须被拒；
5. `python3 tests/cc_ownership_lock.py` 与 `--red`：确认 `gate_fast.sh` 仍含 `-fsanitize=address`、`run_all_tests.py` 仍含 `--san`；`--red` 删除 gate 中 address sanitizer 的变异必须变红；
6. `python3 tests/arena_unit.py`、`tests/cc_type_unit.py`、`tests/declit_unit.py`、`tests/libc_realloc_wb.py` 的 clang+ASan/UBSan 列（各自白盒断言 + 边界用例）；
7. `tests/run_all_tests.py` 全量（若改动构建/门禁口径，至少再跑一次 `--san` 或对应子集），重点包含 golden（`hir_dual.py`、`golden_e2e.py`、`cpp_mode0_golden.py` 等）、diffid、堆探针、契约锁；
8. 若按推荐改 `cc/driver/cc_driver.c`：除 diffid 外，补测 `.trvo` 链式导入/前向闭包、`TRV_NO_FORWARD=1`、`TRV_DUMP_ASM`、`TRV_TSRC_STAT`、`tests/selfhost_heap.py`、L3 自举固定点/电池（确认新代码进 self 后自举产物与固定点不退化）。

### 5.2 对抗探针（证明 ASan/UBSan 能力仍在，而不只是“没报错”）

`docs/hard-gates.md` 已有 diffid 九项故障注入记录，其中包含“ASan 真报错（注入堆越界写）→ rc=1（52 次）”。本轮建议在改动后于 scratch/临时分支复现并补足以下探针；**这些探针只用于验证检测器，不写入仓库源码**：

| 探针类别 | 注入方式（scratch 编译器副本） | 期望（ASan/UBSan 二进制） |
|---|---|---|
| Heap UAF | 在编译器某分配路径 `free(p)` 后读/写 `p` | stderr 含 `AddressSanitizer`、`heap-use-after-free`，rc≠0；diffid `**ASAN` 判红 |
| Heap 越界写 | 对 `malloc(n)` 写 `p[n]` | `heap-buffer-overflow`，rc≠0；diffid rc=1 |
| Stack use-after-return | 返回局部数组地址并在稍后读（保留 `detect_stack_use_after_return=1`） | `stack-use-after-return`；验证没有偷偷关闭该检测类 |
| UB | 注入有符号溢出/未对齐访问等可被 UBSan 判定的写法（或利用已有 UB 测试） | `runtime error:` 命中 `diffid.SAN_MARK` |
| 泄漏 | 注入台账外泄漏 | `lsan_audit.py` `detect_leaks=1` 下 new≠0 判红；`--red` 自证通过 |

执行方式建议：

- 用 scratch 副本编译 ASan 二进制（与正式 ASan 同 flags），单独运行小输入确认诊断类别，再将其作为 `tools/diffid.py` 的 `<候选 ASan>` 参数跑一轮，确认 `**ASAN` 行与 rc=1；
- 探针注入不得留在最终实现；验证完成后恢复 scratch，不提交任何探针；
- 同时记录“未注入时的正常 STDOUT/产物 sha”，确保探针没有改变正常路径。

### 5.3 需要实测的项（尚未做/待落地后做）

- [ ] 在仓库正式实现单遍导出后：self `.trvo`/`.trv` sha 与当前基线一致（`a77de651…` / `064dc0ce…`）；41 个其他输入 `.trvo` 一致；
- [ ] `tools/diffid.py` 实际门禁口径（含真实 `BASE_COMMIT` 基线重建/缓存）耗时与 rc；
- [ ] `tests/lsan_audit.py` 全量 46 校验 + `--red`；
- [ ] `--san` 全量或约定子集、golden 套件；
- [ ] 自举 heap / L3 固定点（新代码进 self 的字节与堆影响；生产版建议用 `O(NFN)` 内存）；
- [ ] 对抗探针五类全部判红（并在去掉注入后恢复正常）；
- [ ] 若最终决定改 `-O2` ASan：重新实测 self 与 42 输入的 `-O1` vs `-O2` 字节恒等，并同步 `SAN_FLAGS`/`gate_fast` 口径。

---

## 6. 风险与待决

1. **需要用户批准改 `cc/`**：本报告只做了只读分析 + scratch 原型；正式修复必须由具备权限的批次落库 `cc/driver/cc_driver.c`，并按 G-DIFFID 流程验证（diffid 42 例、字节恒等、ASan/UBSan、自举 heap/L3）。
2. **输入集红线**：不缩 diffid 输入集、不关 ASan/UBSan；`ASAN_OPTIONS=detect_leaks=0` 只能留在 `gate_fast` 单条 diffid 命令的 scope 内，不能全局设（`tools/diffid.py:8`）。
3. **`-O2` ASan 的验证面**：虽然实测当前输入产物一致，但会改变 `gate_fast`/`lsan_audit`/`--san` 的门禁编译口径、内容缓存键，以及可能的 stack/UBSan 诊断细节；如不做 `-O2`，这些问题都不引入。
4. **基线前移不是本优化的一部分**：diffid 的 85s 原型结果仍包含旧基线 host 编译器重扫 self 的成本；只有按仓库基线迁移协议另行前移 `BASE_COMMIT` 后才会进一步下降，不能把“基线也变快”当成优化生效前提。
5. **自举堆预算**：新增索引表若用 `O(NREC)` 数组会增加 guest 自举堆峰值；生产实现建议 `O(NFN)`/动态边界表，并在落地后复测 `tests/selfhost_heap.py`。
6. **未测项不要写成事实**：本报告中“约 141s gate_fast”是基于已测 `diffid 85s` 与文档已有 `gate 304s / diffid 248s` 的**估算**；落地后必须实测确认。运行时选项“无加速”是在并发负载下的实测结论（265.48s vs 257.56s），其检测能力损失由选项语义决定，不依赖耗时数字。

---

## 7. 建议的下一步（待用户决定）

1. **优先批准** `cc/driver/cc_driver.c` 导出循环单遍化（§4.1）；实施后用 §5 清单验证，预计 gate_fast 默认降到约 2.3 分钟（≤180s 目标）。
2. **保持不变**：ASan/UBSan flags 与 `-O1`（或仅在主导航优化落地后另议 `-O2` 小项）、`detect_leaks=0` 仅 diffid scope、diffid 42 输入集、`lsan_audit` `detect_leaks=1`。
3. **不投入**：ASan 运行时关检测类选项、按子文件拆分 `self` 编译/链接合并；它们不能在不破坏检测/不改变输入语义的前提下突破 241s。
4. 若需要更低的 gate_fast 时间（在 141s 基础上继续压缩），下一笔可另行实测 diffid 的并行度/输入级调度与小输入摊销；这不影响本报告主推荐。

---

## 附录：本报告使用的临时命令与证据位置

临时目录（不入库）：`tmp/asan_trvo_recon/`

```text
bin/cc_host, bin/cc_asan_o1, bin/cc_asan_o2        # 当前源码基线构建
bin/cc_inst_host, bin/cc_inst_asan                  # scratch 计数插桩副本
bin/cc_opt_host, bin/cc_opt_asan                    # scratch 单遍导出原型
out/self_host.trvo, self_asan_o1.trvo, self_asan_o2.trvo, self_asan_o1_rtopt.trvo
out/self_host.trv, self_asan.trv
log/self_inst_host.err                              # pre_export/export 与计数
log/self_asan_o2_trvo.err                           # 252.32s
log/self_asan_o1_rtopt_trvo.err                     # 265.48s
log/opt_diffid.log                                  # 原型 diffid 84.99s rc=0
```

关键命令（实际执行）：

```sh
# 计数插桩基线（只读源码副本）
tmp/asan_trvo_recon/bin/cc_inst_host cc/cc.c \
  tmp/asan_trvo_recon/out/self_inst_host.trvo -I cpp/c/port -I cc

# baseline 计时
/usr/bin/time -f 'asan_o1_trvo %e s' env ASAN_OPTIONS=detect_leaks=0 \
  tmp/asan_trvo_recon/bin/cc_asan_o1 cc/cc.c \
  tmp/asan_trvo_recon/out/self_asan_o1.trvo -I cpp/c/port -I cc

# 原型 diffid（候选=原型，base=同源 host）
ASAN_OPTIONS=detect_leaks=0 TRV_DIFFID_JOBS=8 \
  python3 tools/diffid.py tmp/asan_trvo_recon/bin/cc_opt_host \
  tmp/asan_trvo_recon/bin/cc_opt_asan --base tmp/asan_trvo_recon/bin/cc_host
```

产物 sha256（用于回归比对）：

```text
self .trvo: a77de651e8e4805ed7d2c5dfe4ee4376876c5d5bd8aea9e91dc3771f28ca9c24
self .trv : 064dc0cece6390940a2f07b6e2777e609440600e810e0800075fe07573cfa136
```

相关既有材料：

- [diffid-parallel-plan.md](diffid-parallel-plan.md)：diffid v2 `--jobs 8` 248s、gate_fast 默认 304s、self 关键路径前测。
- [hard-gates.md](../hard-gates.md)：G-DIFFID、九项故障注入、基线史。
- [docs/tech-debt/lsan-leaks-ubuntu.md](../tech-debt/lsan-leaks-ubuntu.md)：`detect_leaks=1` 的泄漏台账口径。

## 8. 实施记录（2026-12-27，已落地）

改动：`cc/driver/cc_driver.c` 的 TRVO 导出块整体抽出为 `static int trvo_export(const char*path)`
（main 回到 500 行硬上限内），块内以单遍预扫 + 函数名哈希建 `[start,end)` 边界表后按 FNS 序输出；
`char lbuf[2048]`/`char tmp[128]` 提升到函数级共用（unsafe 零余量棘轮计数持平 35/198/175=408）；
哈希用 `%` 与乘法，无新增位运算；`calloc` 改 `malloc`+显式清零（guest libc 子集无 calloc）。

实测：

| 项 | 前 | 后 |
|---|---:|---:|
| host self `.trvo` 导出（同输入） | 77s（旧编译器） | **4s** |
| gate_fast 默认 | 304s | **148s**（①–⑥ 全绿；master 冷时 heap 自动跳过） |
| `gate_fast --quick` | 16s | 16s（不变） |
| self `.trvo` 产物 | — | 新旧编译器同输入**逐字节相同**（语义等价） |
| self `.trv` 产物 | — | 新旧编译器同输入逐字节相同（自举固定点随源码前移） |
| diffid | 42/41/41-0/4-4-0/ASan 0 | 同左（rc=0） |

连带维护（同批）：

- `tests/cc_param_count.py` `known_cc_driver_leak()`：已知泄漏栈帧 `:215/216` → `:335/336`
  （main 下移 120 行；泄漏本体 12B+24B=36B/2 不变）——精确签名维护，非放宽；双编译器 23/0。
- `tests/golden/hir_general_c_sha.json`：`S:cc/cc.c` / `S:cc/main.c` 的 out 重冻
  （unity 输入文本随 driver 变化，自举产物前移；`TRV_GOLDEN_RECORD=1` 重冻 219/0，
  校验模式 219/0）；其余 129 条 golden 不变。
- `unsafe_block_lock` 408/408、`--red` 46/0；`selfhost_std_lock` 266/0（main 行数回到上限内）。

红线核对：diffid 输入集 42 例不缩；ASan/UBSan 全开（sweep/`--red` 仍判红）；`detect_leaks=0`
仍只在 diffid 单条命令 scope；`lsan_audit` 口径不变。
