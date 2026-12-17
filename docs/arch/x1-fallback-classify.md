# X1 回退函数分类报告（2026-12-15，只读）

> **本页是快照**：§一–§七是 F3-a 第五片（PTR-SCALAR）**落地之前**的分类与放开模拟——它是那次
> 排期裁决的依据；**§八是第五片落地后的重测**，现行排期以 §八为准。每片落地后重跑
> `tools/x1_fallback_classify.py` 刷新（分类器的谓词复刻必须与谓词同源，改谓词就要改复刻，
> 否则会多报阻断原因）。

用户裁决（2026-12-15）：下一片开工前先做只读分类统计——回退函数按形态分类，估算每类的节点数、
代码行数、台阶风险，**报告出来后由用户裁决下一片做哪一类**。本页只陈述实测与估算，不做取舍。

## 一、问题与方法

`tools/x1_preflight.py` 只报「多少函数回退」：77 个降级 C、513 个函数，IR 路径 54 个（10.5%），
回退 459 个。它不报「为什么回退」。

新工具 [`tools/x1_fallback_classify.py`](../../tools/x1_fallback_classify.py)：把一份 scratch 副本的
`trirv_cc` 注入一段分类代码（`TRV_HIR_WHY=1` 时生效），对每个回退函数打印它的**全部**阻断原因
标签。分类代码只调用既有谓词（`hir_tree_ok` / `hir_expr_tree` / `hir_call_fast_ok` …），并按同一批
条件给「节点自身原因」打标签：

- 节点被拒、且它的子节点都被收 → 自身原因（类型、调用形态、运算符…）；
- 节点被拒、找不到自身原因、也没有子节点被拒 → `UNKNOWN`（分类器缺口）。

**实测 UNKNOWN = 0**（513 函数、67 种标签），分类器没有缺口。不写任何仓库源码；工具与标签
定义可复现。

三个口径，读表前先分清：

| 口径 | 怎么来的 | 可信度 |
|---|---|---|
| 函数数、节点数 | 实测（逐函数标签集合；节点数 = 该标签的被拒节点次数） | 实测 |
| 放开模拟 | 函数的切片集合 ⊆ 已放开切片 才算转 IR | 上界——放开一个谓词后可能露出分类器现在看不见的新阻断 |
| 估计行数 | 我对 cc.c 净增行数的估计（谓词放宽 + 降级 + 发射镜像） | **估计** |
| 堆成本 | 估计行数 × 实测单位成本 720–1,940 tryte/行（M3-06 起 11 个增量片的账本实测，中位约 1,430） | 估计；每片仍须实测 |

## 二、与预设类别的对应

预设顺序是「调用在条件/右值 → char/bool → 聚合体 → float/double」。实测分布与之差别很大：

| 预设类别 | 实测（函数数，多标签） | 说明 |
|---|---|---|
| 调用在条件 / 右值 / 实参 | `CALL-POS` 38 + `CALL-ARG-EXPR` 22 | **不是大头**；`CALL-POS` 没有一个函数是「只差这一类」，`CALL-ARG-EXPR` 只有 1 个 |
| char / bool | `CHAR-BOOL` 39（仅此片 10） | 小 |
| 聚合体 | `AGG-LOCAL` 70 + `INDEX-RUNTIME` 34 + `INDEX-WRITE` 34 + `GLOBAL-ARRAY` 56 + `AGG-ABI` 9 | 中；`AGG-ABI`（结构体参数/返回）只有 9 |
| float / double | **0** | 这份语料里没有任何函数被浮点阻断 |
| VLA | **0** | 同上 |
| 预设之外的大头 | `PTR-SCALAR` **274**、`VOID-FN` **246**、`VOID-CALL` 138、`MEMBER` 102、`GLOBAL-WRITE` 100 | 降级 C 的主形态：`void f(struct S *this_, …) { this_->x = …; }`、`g = v;`、`f(x);` |

被拒节点最多的标签：`call-param:ptr` 518、`call-ret:void` 416、`var-local:ptr` 251、
`assign-lvalue:global` 257、`fn:return-type:void` 246、`decl:agg` 116、`assign-lvalue:member:arrow` 143。

## 三、切片表（一个函数可同时被多片阻断）

| 切片 | 阻断函数 | 仅此片 | 节点 | 估计行 | 标签明细（节点数） |
|---|---|---|---|---|---|
| `PTR-SCALAR` | 274 | **80** | 908 | 60 | call-param:ptr(518) var-local:ptr(251) decl:ptr(81) cast:ptr(43) fn:return-type:ptr(8) assign-lvalue:ptr(4) call-ret:ptr(3) |
| `VOID-FN` | 246 | **42** | 246 | 25 | fn:return-type:void(246) |
| `VOID-CALL` | 138 | 3 | 416 | 10 | call-ret:void(416) |
| `MEMBER` | 102 | 0 | 221 | 50 | assign-lvalue:member:arrow(143) assign-lvalue:member:dot(66) member:dot(6) member:base(6) |
| `GLOBAL-WRITE` | 100 | 0 | 259 | 35 | assign-lvalue:global(257) call-arg:global(2) |
| `GLOBAL-ARRAY` | 56 | 0 | 82 | 15 | var-global:array(82) |
| `MUL-LIT` | 57 | 1 | 82 | 30 | bin:mul-one-literal(82) |
| `AGG-LOCAL` | 70 | 0 | 203 | 80 | decl:agg(116) var-local:array(39) decl:array(37) var-local:agg(11) |
| `CHAR-BOOL` | 39 | 10 | 126 | 60 | var-local:char(36) decl:char(25) var-local:bool(15) call-param:char(13) fn:return-type:bool(8) call-ret:bool(7) … |
| `CALL-POS` | 38 | 0 | 86 | 60 | call-pos:operand(61) call-pos:decl-init(14) … |
| `INDEX-RUNTIME` | 34 | 0 | 51 | 50 | index:subscript-not-nonneg-literal(34) index:local-base(17) |
| `INDEX-WRITE` | 34 | 0 | 34 | 25 | assign-lvalue:index(34) |
| `SMALL` | 31 | 1 | 63 | 120 | incdec(23) sizeof(13) call-shape:indirect(11) fn:return-bool(8) for:own-continue(3) assign-expr(3) bin-op:&&/||(2) |
| `TERNARY` | 25 | 1 | 53 | 40 | ternary(53) |
| `SYSCALL` | 24 | 0 | 24 | 40 | call-shape:syscall(24) |
| `ADDR-LOCAL` | 22 | 0 | 53 | 20 | addr:local(43) addr:non-var(10) |
| `CALL-ARG-EXPR` | 22 | 1 | 28 | 50 | call-arg-expr:bin(21) sizeof(4) member(2) un(1) |
| `GLOBAL-UNKNOWN` | 20 | 0 | 35 | 10 | var:unknown(35)——`global_find` 查不到的全局对象（类型信息常量等） |
| `AGG-ABI` | 9 | 0 | 18 | 120 | call-ret:agg(5) assign-lvalue:agg(5) fn:return-type:agg(3) fn:sret(3) call-param:agg(2) |
| `SELF` | 7 | 0 | 17 | 20 | assign:self-mention(17) |
| `DEREF-WRITE` | 6 | 0 | 6 | 20 | assign-lvalue:deref(6) |

459 个回退函数里，**139 个只有一个阻断切片**（`PTR-SCALAR` 80、`VOID-FN` 42、`CHAR-BOOL` 10、
`VOID-CALL` 3、其余各 1），320 个被两片以上同时阻断。

## 四、放开模拟（贪心：每步取当前边际最大的一片）

| 步 | 放开 | 回退 | 本步多覆盖 | 累计估计行 | 累计堆成本（720 / 1,940 / 中位 1,430 tryte 每行） | 覆盖率 |
|---|---|---|---|---|---|---|
| 1 | `PTR-SCALAR` | 379 | 80 | 60 | +43k / +116k / +86k | 26.1% |
| 2 | `VOID-FN` | 337 | 42 | 85 | +61k / +164k / +121k | 34.3% |
| 3 | `MEMBER` | 277 | 60 | 135 | +97k / +261k / +193k | 46.0% |
| 4 | `VOID-CALL` | 250 | 27 | 145 | +104k / +281k / +207k | 51.3% |
| 5 | `GLOBAL-WRITE` | 226 | 24 | 180 | +129k / +349k / +257k | 55.9% |
| 6 | `SYSCALL` | 202 | 24 | 220 | +158k / +426k / +314k | 60.6% |
| 7 | `MUL-LIT` | 183 | 19 | 250 | +180k / +485k / +357k | 64.3% |
| 8 | `CHAR-BOOL` | 166 | 17 | 310 | +223k / +601k / +443k | 67.6% |
| 9 | `AGG-LOCAL` | 149 | 17 | 390 | +280k / +756k / +557k | 71.0% |
| 10 | `SMALL` | 135 | 14 | 510 | +367k / +989k / +729k | 73.7% |
| 11 | `CALL-POS` | 122 | 13 | 570 | +410k / +1,105k / +815k | 76.2% |
| 12–21 | `ADDR-LOCAL` `TERNARY` `CALL-ARG-EXPR` `AGG-ABI` `SELF` `DEREF-WRITE` `GLOBAL-ARRAY` `GLOBAL-UNKNOWN` `INDEX-WRITE` `INDEX-RUNTIME` | 0 | 122 | 940 | +676k / +1,823k / +1,344k | 100% |

（12–21 步各自的多覆盖函数：`ADDR-LOCAL` 15、`TERNARY` 13、`CALL-ARG-EXPR` 17、`AGG-ABI` 9、`SELF` 6、
`DEREF-WRITE` 6、`GLOBAL-ARRAY` 2、`GLOBAL-UNKNOWN` 20、`INDEX-WRITE` 0、`INDEX-RUNTIME` 34；估计行：20、40、50、
120、20、20、15、10、25、50，合计 370。）

## 五、堆约束下能走多远

现行余量：峰值 24,182,982（48.11%），**49% 暂停带余量 447k，50% 红线余量 950k**。

| 走到哪 | 累计估计行 | 堆成本（中位 / 上限） | 判定 |
|---|---|---|---|
| 第 1–3 步（`PTR-SCALAR` + `VOID-FN` + `MEMBER`，46.0%） | 135 | +193k / +261k | 暂停带内 |
| 第 1–6 步（到 60.6%） | 220 | +314k / +426k | 暂停带内，用掉 70–95% 余量 |
| 第 1–8 步（到 67.6%） | 310 | +443k / +601k | 中位恰在 49% 线上 |
| **X1 合同要求的 ≥95%**（要走完全部 21 片） | **940** | **+1,344k / +1,823k** | **超出 49% 暂停带约 0.9M–1.4M，超出 50% 红线 0.4M–0.9M** |

**结论：X1 的「≥95% 且堆 ≤49%」靠逐片累加到不了。** 按实测单位成本，走完剩余覆盖面需要约
940 行 `cc.c`，堆成本 0.68M–1.82M（中位 1.34M），而到 49% 只剩 447k。前 6–8 片可以做完（到
60%–68%），之后必须先有一批**不增反降**的堆工作（约 0.9M–1.4M）才能继续；且每一步都要过
`heap_phase_probe.py`（现存最大悬崖：`off[]` 余量 913k，越界即 +2.06M）。

降峰值的候选方向（来自 [`f3a-heap-account.md`](f3a-heap-account.md) §7 的阶段表，均未做）：
峰值在 `assemble_all` 返回时到顶，assemble 段 4,423,005 里标签哈希占 2,359,386（`lh_build`
1,474,614 + `add_label` 884,772）、`prog` 占 2,063,619；写文件阶段不再抬 brk。所以降峰值要动
assemble 段或更早的驻留，不是动 HIR。

## 六、每片的台阶风险

| 切片 | 新增/放大的分配 | 台阶风险 |
|---|---|---|
| 全部切片共同 | 源码行 → 指令数 → `off[]`（每条指令 9 tryte）、`prog`（每条指令 9 tryte） | 只有一个样本：F3-a 第四片 +131 行 → +2,078 条指令（约 16 条/行）→ `off[]` 与 `prog` 各 +19k；`off[]` 余量 913k，短期不越界 |
| `PTR-SCALAR` `VOID-*` `GLOBAL-WRITE` `MEMBER` `MUL-LIT` `TERNARY` `CHAR-BOOL` | 只增源码，不新增表 | 低；每片实测峰值与 `off[]` 余量 |
| `AGG-LOCAL` `AGG-ABI` | 聚合体帧槽布局、按值传参的临时缓冲 | 中；帧布局变化，定长表（G-1）与 VMT / `sret` 槽位要逐表核对 |
| `SYSCALL` `CALL-ARG-EXPR` `CALL-POS` | 实参求值走通用通道（`argblk` 是帧内暂存块号） | 低—中；实现时确认不引入新的堆请求 |

## 七、复现

```sh
python3 tools/x1_fallback_classify.py --json tmp/x1_classify/rows.json      # 汇总 + 放开模拟
python3 tools/x1_fallback_classify.py --funcs                              # 逐函数切片集合
python3 tools/x1_fallback_classify.py --label var-local:ptr                # 带某标签的函数
python3 tools/x1_preflight.py                                              # 覆盖率本体（54/513）
```

抽样核对（人工对源码）：`fn:return-type:void` 对应 `void Counter_ctor(struct Counter *this_) { … }`
一类；`var:unknown` 对应 `Shape_vt.__ti = Shape_ti;` 里的 `Shape_ti`（`global_find` 查不到的
类型信息常量）；`assign:self-mention` 对应 `this_->val = (this_->val + 1);` 与 `r = (r + __eh_t4);`
一类不在 `x = x ± c` / `x = x ± y` 白名单里的自引用。

## 八、第五片（PTR-SCALAR）落地后的重测（2026-12-15）

第五片把指针标量（TY_PTR）当字标量放行：局部、形参、返回值、实参、成员读（`p->x`）与解引用读
（`*p`）都进双轨；**指针算术显式回退**（旧路径按元素大小缩放，IR 的 `H_BIN` 不缩放）——顺带堵掉
一个既有隐患：全局指针参与 `+`/`-` 在此之前就会走 IR 并静默少乘元素大小（`bin:ptr-arith` 标签）。

**读数**：X1 覆盖 **54/513 = 10.5% → 128/513 = 25.0%**；77 个降级 C **两轨产物全等（两轨不等 0）**；
`hir_dual` 203/0 → **231/0**（新增 14 例：8 启用 + 6 回退，逐字节恒等）。

重测后的回退分布（385 个回退函数、UNKNOWN 0）：

| 切片 | 函数 | 仅此片 | 节点 | 估计行 | 备注 |
|---|---|---|---|---|---|
| `VOID-FN` | 246 | 42 | 246 | 25 | void 返回函数 |
| `VOID-CALL` | 138 | 3 | 416 | 10 | void 调用作表达式语句 |
| `CALL-ARG-EXPR` | 113 | 7 | 417 | 50 | **`call-arg-expr:addr` 334**——实参是 `&局部`／强转／表达式 |
| `MEMBER` | 102 | 0 | 221 | 50 | `p->x = v` / `s.x = v` 与成员读 |
| `GLOBAL-WRITE` | 100 | 0 | 259 | 35 | 全局标量赋值 |
| `AGG-LOCAL` | 70 | 0 | 203 | 80 | 聚合体/数组局部与初值 |
| `MUL-LIT` | 57 | 1 | 82 | 30 | 一侧字面量的乘法（旧路径走强度削减） |
| `GLOBAL-ARRAY` | 56 | 0 | 82 | 15 | 全局数组名（退化成地址） |
| `CHAR-BOOL` | 39 | 12 | 126 | 60 | char / bool 标量 |
| `CALL-POS` | 38 | 5 | 86 | 60 | 调用出现在条件 / 右值 / 初值 |
| `INDEX-RUNTIME` / `INDEX-WRITE` | 34 / 34 | 0 / 0 | 51 / 34 | 50 / 25 | 运行期下标 / 下标赋值 |
| `SYSCALL` | 24 | 0 | 24 | 40 | syscall 快速通道 |
| `ADDR-LOCAL` | 22 | 2 | 53 | 20 | 取局部地址（`&x`） |
| `PTR-CAST` | 20 | 0 | 21 | 40 | int→指针强转（需 H_CONV_PTRINT 发射） |
| `GLOBAL-UNKNOWN` | 20 | 0 | 35 | 10 | `global_find` 查不到的全局对象（类型信息常量） |
| `TERNARY` | 25 | 1 | 53 | 40 | 三目 |
| `SMALL` | 46 | 1 | 102 | 120 | 自增自减 / sizeof / 函数指针调用 / 数组实参 / `&&`/`||` |
| `AGG-ABI` | 9 | 0 | 18 | 120 | 结构体参数 / 返回 / `sret` |
| `SELF` | 7 | 0 | 17 | 20 | 自引用赋值（不在 `x=x±c` / `x=x±y` 白名单） |
| `DEREF-WRITE` | 6 | 1 | 6 | 20 | `*p = v` |
| `PTR-ARITH` | 1 | 0 | 2 | 40 | 指针加减（需缩放发射） |

**放开模拟（贪心）**：第 1 步 `VOID-FN`（+42，25 行）→ 第 2 步 `MEMBER`（+60，50 行）→ 第 3 步
`GLOBAL-WRITE`（+24，35 行）→ 第 4 步 `MUL-LIT`（+19，30 行）→ 第 5 步 `CHAR-BOOL`（+16，60 行）→
第 6 步 `VOID-CALL`（+11，10 行）→ 第 7 步 `CALL-ARG-EXPR`（+30，50 行）→ 第 8 步 `SYSCALL`
（+24，40 行）：**到 69.0% 覆盖，累计估计 300 行、堆 +216k…+582k（中位 429k）**——中位数已抵到
49% 暂停带边缘（余量 447k）。再往后（`AGG-LOCAL` → `SMALL` → `TERNARY` → `CALL-POS` → …）必须先有
降堆批。

**注意**：`CALL-ARG-EXPR` 从切片前的 22 函数涨到 113 函数、`call-arg-expr:addr` 334 节点——
指针实参放开后，这些函数的**剩余**阻断变成了「实参是 `&局部`／强转／表达式」，即 `ADDR-LOCAL`
家族（取局部地址）比切片前估计的 22 函数大得多。切片前的多标签分类会掩盖次级阻断的规模，
每片落地后必须重测。

## 九、P2 之后的分类重测（2026-12-15，SYSCALL 片落地后基线 158 回退）

P2（RECF slab 视图，堆 48.23% → 45.03%）与 SYSCALL 片之后重测（`tools/x1_preflight.py`
仍为 **355/513 = 69.2%**，两轨不等 0；`tools/x1_fallback_classify.py` 只读分类，**回退 158、
UNKNOWN 0**）。队列顺序是第五片之后各片落地后的余量，**非重新估算**：

| 切片 | 函数 | 仅此片 | 节点 | 估计行 | 备注 |
|---|---|---|---|---|---|
| `SMALL` | 89 | 8 | 446 | 120 | 长尾：`addr:agg`(303)、`call-arg:array`(39)、`incdec`(23)、`sizeof`(17)、`bin:mul-lit-chain`(15)、`member:dot-base`(12)、`call-shape:indirect`(11)、`for:own-continue`(3) 等 |
| `AGG-LOCAL` | 71 | 0 | 207 | 80 | `decl:agg`(116)、`var-local:array`(39)、`decl:array`(37)、`var-local:agg`(15) |
| `CALL-ARG-EXPR` | 67 | 0 | 276 | 50 | 主体仍是 `call-arg-expr:addr`(267) —— 实参是 `&聚合`（`addr:agg` 同源） |
| `GLOBAL-ARRAY` | 56 | 0 | 82 | 15 | 全局数组名退化成地址（`var-global:array` 82） |
| `CALL-POS` | 39 | 6 | 88 | 60 | `operand`(62)、`decl-init`(14)、`deref-operand`(3)、`cast-operand`(3)、`cond`(3)… |
| `INDEX-RUNTIME` / `INDEX-WRITE` | 34 / 34 | 0 / 0 | 51 / 34 | 50 / 25 | 运行期下标 / 下标赋值 |
| `TERNARY` | 25 | 4 | 53 | 40 | 三目 |
| `PTR-CAST` | 21 | 0 | 22 | 40 | int→指针强转（`cast:ptr-class`） |
| `GLOBAL-UNKNOWN` | 20 | 0 | 35 | 10 | `global_find` 查不到的对象（类型信息常量） |
| `AGG-ABI` | 8 | 0 | 13 | 120 | `call-ret:agg`(5)、`fn:return-type:agg`(3)、`fn:sret`(3)、`call-param:agg`(2) |
| `SELF` | 7 | 0 | 14 | 20 | 自引用赋值（不在 `x=x±c` / `x=x±y` 白名单） |
| `DEREF-WRITE` | 6 | 3 | 6 | 20 | `*p = v` |
| `ADDR-LOCAL` | 2 | 0 | 4 | 20 | `addr:non-var`(4) |
| `PTR-ARITH` | 1 | 0 | 2 | 40 | 指针加减（需缩放发射） |

**阻断深度**：158 个回退函数里仅被 1 片阻断的 21 个（`SMALL` 8、`CALL-POS` 6、`TERNARY` 4、
`DEREF-WRITE` 3）；被 2 片 30、3 片 47、4 片 47、5 片 10、6 片 2、8 片 1。

**放开模拟（贪心，读数取自 `tmp/x1_classify/rows_p2.json`；估计行 × (720…1,940) ≈ 堆，
中位 1,430/行）**：

| 步 | 放开 | 回退 → | 多覆盖 | 累计估计行 | 估计堆（中位） | 覆盖率 |
|---|---|---|---|---|---|---|
| 1 | `SMALL` | 158 → 150 | 8 | 120 | +86…232k（171k） | 70.8% |
| 2 | `CALL-POS` | 150 → 138 | 12 | 180 | +129…349k（257k） | 73.1% |
| 3 | `TERNARY` | 138 → 134 | 4 | 220 | +158…426k（314k） | 73.9% |
| 4 | `AGG-LOCAL` | 134 → 130 | 4 | 300 | +216…582k（429k） | 74.7% |
| 5 | `CALL-ARG-EXPR` | 130 → 80 | **50** | 350 | +252…679k（500k） | **84.4%** |
| 6 | `AGG-ABI` | 80 → 72 | 8 | 470 | +338…911k（672k） | 86.0% |
| 7 | `DEREF-WRITE` | 72 → 66 | 6 | 490 | +352…950k（700k） | 87.1% |
| 8 | `SELF` | 66 → 61 | 5 | 510 | +367…989k（729k） | 88.1% |
| 9 | `PTR-CAST` | 61 → 57 | 4 | 550 | +396…1067k（786k） | 88.9% |
| 10 | `PTR-ARITH` | 57 → 56 | 1 | 590 | +424…1144k（843k） | 89.1% |
| 11–12 | `INDEX-WRITE` → `INDEX-RUNTIME` | 56 → 56 | 0 / 0 | 615 / 665 | +442…1193k / +478…1290k | 89.1% |
| 13 | `GLOBAL-ARRAY` | 56 → 22 | **34** | 680 | +489…1319k（972k） | **95.7%** |
| 14 | `GLOBAL-UNKNOWN` | 22 → 2 | 20 | 690 | +496…1338k（986k） | 99.6% |
| 15 | `ADDR-LOCAL` | 2 → 0 | 2 | 710 | +511…1377k（1015k） | 100.0% |

**读法（给裁决用）**：

1. **P2 之后余量重新拉开**：峰值 22,632,840 = 45.03%，49% 暂停带余量 **1,997k**、50% 红线
   余量 **2,500k**（P2 前分别约 387k / 890k）。按中位 1,430 tryte/行估计，剩余 158 回退函数的
   估计成本到全绿约 710 行 ≈ +1.01M 堆（高估 +1.38M），**已能装进暂停带内**；但注意这只是
   估算——每片仍须实测，且 1,430/行是中位，单批可能更贵。
2. **`SMALL` 不是单一形态**：`SMALL` 切片 446 节点里 `addr:agg` 303（取聚合体局部地址）只占
   它的次级标签；但 `addr:agg` 在 `CALL-ARG-EXPR` 的 `call-arg-expr:addr`(267) 里也出现——
   **取聚合体局部地址 `&s` 是当前最大的单一表达式阻断**（横跨 `SMALL` 与 `CALL-ARG-EXPR`）。
   它同时被两个切片计入，所以「先放 `SMALL`」的边际只有 +8 函数（`SMALL` 的长尾标签大多
   依附于更根本的 `addr:agg` / `call-arg-expr:addr` 阻断之后）。
3. **优先候选**（按「边际函数 / 估计行」与根因位置）：

| 优先 | 候选 | 边际函数（若先放） | 估计行 | 备注 |
|---|---|---|---|---|
| ① | **ADDR-AGG 家族**（取聚合体局部地址 `&s` / `&s.m`、聚合体实参、`call-arg-expr:addr` 的 `267` 节点同源） | ≈ 50+（`CALL-ARG-EXPR` 50 + `SMALL` 一部分） | 50–80 | 一处根因同时清 `addr:agg`(303)、`call-arg-expr:addr`(267) |
| ② | `CALL-POS` | 12 | 60 | `call-pos:operand`(62) 独立语义：调用作操作数 |
| ③ | `GLOBAL-ARRAY` | 34 | 15 | `var-global:array`(82)：全局数组名退化成地址（与 `GLOBAL-WRITE` 同源，较便宜） |
4. **重测结论**：`CALL-ARG-EXPR` 在 PTR-SCALAR 后从 22 涨到 113，本轮在 SYSCALL 后再测为 **67 函数 /
   `call-arg-expr:addr` 267**——该切片剩下的主体就是「实参是 `&聚合体局部`」。`SMALL` 89 函数、
   446 节点也是同一根因（`addr:agg` 303）加长尾。**「取聚合体局部地址」是当前最大的单一根因**；
   若要单片选，先做它（或先做便宜的 `GLOBAL-ARRAY` + `CALL-POS`）。

## 十、GLOBAL-ARRAY 片（F3-a-14）落地后的重测（2026-12-15）

`tools/x1_preflight.py` 仍为 **355/513 = 69.2%**（两轨不等 0）——**正如 §九 的实测校正：单独落
`GLOBAL-ARRAY` 不涨语料覆盖**（该片阻断 56 函数、仅此片 0；+34 是贪心模拟第 13 步的边际）。
`tools/x1_fallback_classify.py` 重测（`rows_f3a5.json`，切片表已移除 GLOBAL-ARRAY）：

- **回退 158、UNKNOWN 0**（与片前同数）；`GLOBAL-ARRAY` 切片行消失，`var-global:array` 标签清空。
- 原先被 `GLOBAL-ARRAY` 共阻断的函数保留在其它切片里（20 个只余 `GLOBAL-UNKNOWN`、34 个只余
  `INDEX-RUNTIME` + `INDEX-WRITE`、17 个另含 `PTR-CAST`）——**标签未清不等于失败**（修正 3）。
- 边际变化：`GLOBAL-UNKNOWN` 由「0 仅此片」变为 **20 函数仅此片**（估计 ~10 行、堆 +7…19k），
  贪心第 1 步从 `SMALL` 变为 `GLOBAL-UNKNOWN`（+20 → 73.1%）；旧 `SMALL` 步仍 +8。
- 贪心模拟（新序）：`GLOBAL-UNKNOWN`(+20, 73.1%) → `SMALL`(+8) → `CALL-POS`(+12, 77.0%) →
  `TERNARY`(+4) → `AGG-LOCAL`(+4) → `CALL-ARG-EXPR`(+50, **88.3%**) → `AGG-ABI`(+8) →
  `DEREF-WRITE`(+6) → `SELF`(+5) → `PTR-CAST`(+4) → `ADDR-LOCAL`(+2) → `PTR-ARITH`(+1) →
  `INDEX-WRITE`(0) → `INDEX-RUNTIME`(+34, **100.0%**)；全绿估计 695 行 ≈ 堆 +500k…+1,348k（中位 993k）。

**下一片候选**：`GLOBAL-UNKNOWN`（20 函数仅此片、~10 行，是当前最便宜的边际）或 `ADDR-AGG` 家族
（最大单一根因，`SMALL` 303 + `CALL-ARG-EXPR` 267 同源）；待用户裁决。

## 十一、GLOBAL-UNKNOWN 片（F3-a-15）落地后的重测（2026-12-15）

`tools/x1_preflight.py`：**355/513 = 69.2% → 375/513 = 73.1%**（+20 函数，与 §十 贪心第 1 步
预测完全一致；两轨不等 0）。`tools/x1_fallback_classify.py`（`rows_f3a15.json`，切片表已移除
GLOBAL-UNKNOWN）：

- **回退 158 → 138、UNKNOWN 0**；`GLOBAL-UNKNOWN` 切片行消失，`var:unknown` 标签清空。
- 被它单独阻断的 20 个虚表构造函数（`Shape_ctor`/`Square_ctor`/`VA_ctor`/`VB_ctor`/`D_ctor`/
  `Base_ctor`/`Thr_ctor`/`Animal_ctor`/`Dog_ctor`/`Cat_ctor` 等）全部转 IR 路径。
- 贪心重排（138 回退）：`SMALL`(+8, 74.7%) → `CALL-POS`(+12, **77.0%**) → `TERNARY`(+4, 77.8%) →
  `AGG-LOCAL`(+4, 78.6%) → `CALL-ARG-EXPR`(+50, **88.3%**) → `AGG-ABI`(+8) → `DEREF-WRITE`(+6) →
  `SELF`(+5) → `PTR-CAST`(+4) → `ADDR-LOCAL`(+2) → `PTR-ARITH`(+1) → `INDEX-WRITE`(0) →
  `INDEX-RUNTIME`(+34, **100.0%**)；全绿估计 685 行 ≈ 堆 +493k…+1,328k（中位 979k）。

**G-ALLOC-CLIFF 记录（本片必读）**：落地 GLOBAL-UNKNOWN 后首次堆实测 **22,714,893 = 45.19%**
（较片前 +100,863，超 100k 预算 863）→ 按修正 2 **停下按 G-ALLOC-CLIFF 排查**。`heap_phase_probe --big 8192`
定位：`rec_view_new` 的 113 个视图 slab 请求为 19,701 tryte（`REC_SLAB=2187`×9 + 18 头），其中
20 次撞上恰好 19,683 tryte 的空闲块（19,683 = 2187×9，差 18 tryte = 2 个块头字）→ 首次适配失败、
brk 每次 +19,701 共 +394,020。本片记录数 +69 条使空洞序列错位、上一片恰好躲过的洞这次踩中。
修复：**`REC_SLAB` 2187 → 729**（3^6；请求 6,579 tryte，远小于常见空洞）→ 峰值
**21,987,765 = 43.74%**（较片前 −626,265；49% 带余量 2,642,629）。

**下一片**：按队列 `CALL-POS`（+12 函数、~60 行、≤100k）。

## 十二、SMALL 切片只读盘点（F3-a-16 开工前，2026-12-15；不写代码）

**结论：`SMALL` 不是原子切片，是分类器的「其余长尾」篮子**——89 个函数、17 个标签里，只有 8 个函数
是「仅 SMALL 阻断」（其余 81 个都与 ADDR-AGG / CALL-ARG-EXPR / CALL-POS 等共阻断，不属于独立形态）。
8 个 solo 函数分成 5 族独立形态（其中 `&&` / `||` 同族）：

| 形态（标签） | 解锁函数数 | 预估行数 | 与已有设计性回退冲突 |
|---|---|---|---|
| `assign-lvalue:member:self`（`this_->val = this_->val + 1`） | 1（test01 `_ZN7Counter9incrementEv`） | ~10–15 | **同名登记**：`hir_dual.member_self_fallback`（`p->x = p->x + 1`，登记 False）。谓词按「右值提到基址」整族拒；实际旧路径的地址只求一次通道只对解析期同节点 `+=` 展开生效，显式自赋值走通用路径可镜像。要做需细化谓词（仅拒同节点复合）+ 该用例改判 True（同类「改判启用」先例见 CHAR-BOOL/VOID-CALL） |
| `bin-op:&&` / `bin-op:||`（`return (p && q);`、`return (!(p || q));`） | 2（test71 `_Z4bothbb` / `_Z7neitherbb`） | ~40–60 | 无 `hir_dual` 回退用例；纯值短路，无设计冲突 |
| `incdec`（`++this_->n;` / `this_->n--;` / `for(...;k++)`） | 2 solo（test67 `tick`/`untick`；+1 与 CALL-POS 共阻断 `test69 main`） | ~60–100 | `hir_dual.ptr_inc_fallback`（`p++` 指针步长缩放）必须保持回退；int 局部/成员 ++/-- 无冲突 |
| `call-shape:indirect`（`(*(struct Shape_v **)this_)->area(this_)`） | 1 solo（test24 `_ZN5Shape8describeEv`；+4 与 CALL-POS 共阻断 main） | ~80–120 | 无同名回退；`hir_dual.call_fptr_fallback`（局部 fn-ptr `p()`）属同族，是否一并放开另定 |
| `bin:mul-lit-chain`（`m * 1000` / `log_v * 100`） | 2 solo（test72 main、test75 `A_dtor`） | ~5–10（放开谓词） | **冲突**：`hir_dual.mul_lit_chain_fallback`（`x * 100`，登记 False）是同形；第九片的设计边界是「只在 `mul_chain_cost<=12` 削减成立时放行，其余回退」。放开 = 撤回该设计性回退 → **按用户要求不随 SMALL 顺带放开，留独立片待单独确认** |

**不属 SMALL 独立形态的标签**（0 个 solo，全与其它切片共阻断）：`addr:agg`(65)、`call-arg:array`(17)、
`sizeof`(13)、`member:dot-base`(4)、`addr:member-dot-base`(3)、`for:own-continue`(2)、`call-arg:global`(2)、
`assign-lvalue:member:dot-base`(1)、`bin:mul-lit-trivial`(1)、`assign-expr:assign-rhs`(1)、
`assign-expr:operand`(1)。

**处置（按用户规则：≥5 个独立小形态 → 拆片）**：拆为 `SMALL-1`（member:self）、`SMALL-2`（`&&`/`||`）、
`SMALL-3`（incdec）、`SMALL-4`（indirect；可排 CALL-POS 后）；`mul-lit-chain` 出队单独确认。
合计 6–8 solo 函数（不含 mul-lit-chain 的 2 个），`SMALL + CALL-POS` 完整放开仍是 +20 → 77.0%。

## 十三、SMALL-1 片（&& / || 短路，F3-a-16）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**375/513 = 73.1% → 377/513 = 73.5%**（+2，与盘点预测一致；两轨不等 0）。
`tools/x1_fallback_classify.py`（`rows_s1.json`）：**回退 138 → 136、UNKNOWN 0**；`bin-op:&&` /
`bin-op:||` 标签清空（`test71 _Z4bothbb` / `_Z7neitherbb` 转 IR 路径）。`SMALL` 切片由 89 函数 /
446 节点降为 **87 函数 / 444 节点**，仅此片 8 → 6（剩 `member:self`、`incdec`×2、`call-shape:indirect`、
`bin:mul-lit-chain`×2）。

贪心重排（136 回退）：`SMALL`(+6, 74.7%) → `CALL-POS`(+12, **77.0%**) → `TERNARY`(+4) → `AGG-LOCAL`(+4) →
`CALL-ARG-EXPR`(+50, 88.3%) → … → `INDEX-RUNTIME`(+34, 100%)；全绿估计 685 行 ≈ 堆 +493k…+1,328k。

**下片按队列**：`CALL-POS`（+10 独立 / +12 于 SMALL 后；SMALL-3、SMALL-4 的共阻断随之解锁）。

## 十四、CALL-POS 片（F3-a-17）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**377/513 = 73.5% → 385/513 = 75.0%**（+8，预测 +10 偏离 −2 在 ±5 内；
两轨不等 0）。解锁 8 函数：6 个 `call-pos:operand` 独立 + `test12 _Z4bumpR3Boxi` + `test70 main`。
`tools/x1_fallback_classify.py`（`rows_cp2.json`，`xw_call` 去掉 `!pos` 整族拒绝、切片表移除
CALL-POS）：**回退 136 → 128、UNKNOWN 0**；`CALL-POS` 切片行消失。副作用：`CALL-ARG-EXPR` 切片
67 → 73 函数（`call-arg-expr:addr` 267 → 296）——原先被 `call-pos` 掩盖的实参形态现在显形（仍
零 solo）。

## 十五、SMALL-3 片（语句位置 ++/--，F3-a-18）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**385/513 = 75.0% → 388/513 = 75.6%**（+3，与盘点预测一致；两轨不等 0）。
解锁：`test67 _ZN7Counter4tickEv`、`test67 _ZN7Counter6untickEv`（成员 `++`/`--`）、`test69 main`
（`for(...; k++)` 步进）。`tools/x1_fallback_classify.py`（`rows_s3.json`）：**回退 128 → 125、
UNKNOWN 0**；`incdec` 标签 23 → 8 节点（余下的是值位置 `int y = x++` 等，按设计回退）。
`SMALL` 切片 87 → 84 函数、仅此片 7 → 4。**值位置 ++/-- 与指针 ++ 保持回退**（`ptr_inc_fallback`
边界未动）。

## 十六、SMALL-4 片（`(*target)(...)` 间接调用，F3-a-19）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**388/513 = 75.6% → 389/513 = 75.8%**（+1，与盘点一致；两轨不等 0）。
解锁：`test24 _ZN5Shape8describeEv`（`(*(struct Shape_v **)this_)->area(this_)`）。
`tools/x1_fallback_classify.py`（`rows_s4b.json`）：**回退 125 → 124、UNKNOWN 0**；
`call-shape:indirect` 19 → 6 节点（余下 7 函数均与 `sizeof`/`addr:agg`/`decl:agg` 等共阻断，仍零 solo）。
**下一片**：SMALL-2（`member:self`，先只读确认 IR 路径地址求值语义再定 A/B）或按重测边际定。

## 十七、SMALL-2 片（成员显式自赋值，F3-a-20）落地后的重测（2026-12-16）

**只读确认（A/B 定案）**：旧路径对显式 `p->x = p->x + 1` 两次求基址（汇编 dump 证实：
`ADDI t0,a0,0; LW t0,0(t0); ...; ADDI t1,a0,0; SW t0,0(t1)`）；解析期复合赋值 `p->x += 1` 展开成
共享同一 `N_MEMBER` 节点的 `N_ASSIGN{l=p->x, r=bin(p->x, +, 1)}`，旧路径 `eval_store` 的
`n->r->l==lv` 判据给它分配帧槽、地址只求一次。**定案选 A 细化**：显式自赋值放行（IR 的
`H_S_STORE` 成员分支先求 RHS 再求地址，与旧路径两次求址同序同形）；复合赋值（同节点）仍回退。

`tools/x1_preflight.py`：**389/513 = 75.8% → 390/513 = 76.0%**（+1：test01
`_ZN7Counter9incrementEv`；两轨不等 0）。`tools/x1_fallback_classify.py`（`rows_s2.json`）：
**回退 124 → 123、UNKNOWN 0**；`assign-lvalue:member:self` 标签清空（复合赋值仍回退，不算 solo）。
`SMALL` solo 仅余 2 个 `bin:mul-lit-chain`（test72 main / test75 `A_dtor`，MULLIT 独立片待单独确认）。

贪心重排（123 回退）：`TERNARY`(+4, 76.8%) → `DEREF-WRITE`(+3) → `SMALL`(+2，即 mul-lit-chain) →
`CALL-ARG-EXPR`(+6, 78.9%) → **`AGG-LOCAL`(+55, 89.7%)** → `AGG-ABI`(+8, 91.2%) → …。
**下一片候选**：`AGG-LOCAL`（最大边际 +55，89.7%）或 `TERNARY`（最便宜 +4）。

## 十八、TERNARY 片（值语境三目，F3-a-21）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**390/513 = 76.0% → 394/513 = 76.8%**（+4，与只读盘点一致；两轨不等 0）。
解锁 4 个 solo：`test68 _ZNK1C4pickEb`、`test68 _Z4signi`、`test71 _Z5countb`、`test72 pick__int`。
`tools/x1_fallback_classify.py`（`rows_tern.json`）：**回退 123 → 119、UNKNOWN 0**；`TERNARY` 仍标
17 函数 / 39 节点，全部与 `addr:agg`/`decl:agg`/`call-arg:array` 等共阻断（solo 0；按口径标签未清
不等于失败）。分类器同步：N_VAR 全局字标量收紧、N_CAST 的 `cast:conv-class`、N_DEREF/N_INDEX/N_MEMBER
的 `deref-of`/`index-of`/`member:kind` 标签；`xw_call` 间接目标按解引用跳过规则。

**闭包根修（HEAD 既有）**：TERNARY 谓词经两臂触达四个既有漏洞，均在 HEAD 上可复现两轨不等：
① `hir_leaf_ok` 未排除浮点字面量——`0.0` 的 TF45 raw=0 落 `long long` 范围，`return 0.0;` /
`(0.0 == -0.0)` 被放进 IR 当整数算；② 全局 `N_VAR` 分支未按字标量收紧——`double g; return g;`、
`unsigned ga; return ga / 3;`、`unsigned ga < gb` 走错整数语义；③ `N_DEREF`/`N_INDEX`/`N_MEMBER`
未校验元素/成员类型——`struct S { double d; } *p; return p->d;`、`double a[2]; a[0]` 误入 IR；
④ `N_CAST` 只查 `hir_int_target`，`(int)p`（H_CONV_PTRINT）、`(int)double_global`（H_CONV_F2I）
到 emit 才以 `internal: HIR 双轨未接转换` 退出；另 `H_BIN`/`H_ICMP` 发射器缺无符号分支（旧路径
`DIVU`/`REMU`/`SLTU`），`hir_bin` 只填 `a->ty` 致混合符号外层判错。修法：谓词按字标量闭合、N_CAST
只放行 NONE/EXT/TRUNC/TRUTH、`H_BIN`/`H_ICMP` 按操作数类型发无符号指令、`hr_lower` 填语义结果 `ty`；
`hir_dual` 新增 5 回退对照 + 4 无符号/回退用例（637/0）。X1 语料 77 文件零浮点/零 unsigned，覆盖不受阻。

贪心重排（119 回退，TERNARY 已放开）：`SMALL`(+3, 77.4%) → `CALL-ARG-EXPR`(+6, 78.6%) →
**`AGG-LOCAL`(+52, 88.7%)** → `AGG-ABI`(+8, 90.3%) → `DEREF-WRITE`(+6, 91.4%) → …。
**下一片候选**：`AGG-LOCAL`（最大边际 +52，88.7%）或 `SMALL`（+3，最便宜）。

## 十九、DEREF-WRITE 片（解引用左值显式赋值，F3-a-22）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**394/513 = 76.8% → 397/513 = 77.4%**（+3，与只读盘点一致；两轨不等 0）。
解锁 3 个 solo：`test05_refparam _ZN3Box4bumpERi`、`test09_sema _ZN3Box4add1ERi`、`test66_compound_assign _Z4bumpRi`
（三处都是 `(*r) = ((*r) + v)` 显式两次求址形态）。`tools/x1_fallback_classify.py`（`rows_dw.json`）：
**回退 119 → 116、UNKNOWN 0**；`DEREF-WRITE` 切片行清零（0 函数 / 0 节点）。残留 3 个带
`assign-lvalue:deref:*` 标签的函数均为 `addr:agg`/`call-arg-expr:addr`/`decl:agg` 共阻断
（`test04_ref main`、`test09_sema main`、`test23 main`），按口径标签不清不等于失败。

**口径（同 SMALL-2）**：显式 `*p = v`（含 `(*r) = ((*r) + v)`，指针表达式求两次）放行——旧路径
`eval_store` 的 N_DEREF 分支先求 RHS 再求地址，IR 的 H_S_STORE（sub=1）同序镜像；复合赋值
`*p += 1` 解析期展开成 `N_ASSIGN{l=*p, r=N_BIN{l=*p,...}}` 共享同一 N_DEREF 节点，旧路径走
「地址只求一次」帧槽通道，IR 未镜像 → 回退对照保绿。double 指针写（`*p = 1.0`）按字标量
口径回退。

贪心重排（116 回退，DEREF-WRITE 已放开）：`SMALL`(+3, 77.4%) → `CALL-ARG-EXPR`(+6, 78.6%) →
**`AGG-LOCAL`(+52, 88.7%)** → `AGG-ABI`(+8, 90.3%) → …。**下一片候选**：`SMALL` 残余或 AGG 族。

## 二十、FOR-CONT 片（`for` 体内 `continue`，F3-a-23）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**397/513 = 77.4% → 398/513 = 77.6%**（+1：test71 `main`；两轨不等 0）。
`tools/x1_fallback_classify.py`（`rows_fc.json`）：**回退 116 → 115、UNKNOWN 0**；`for:own-continue`
标签清空（**2 → 0**，test71 `main` 转 IR；另一处带该标签的函数仍被其他片共阻断）。
**背景**：`fc1cfb3` 当初把「带本层 continue 的 for」排除在 IR 之外（彼时 IR 的 for 形态以 while
降级、没有 cont 标签）；`f3a75aa` 的 DEF-FOR-ALIGN-01 修正为与旧路径 `gen_stmt N_FOR` 同序
（start、cont、end，step 在 cont 之后）后该限制已过时。只读探针（临时编译器副本撤掉限制）在
纯 continue、块内 continue、break+continue 混用、嵌套 while 的 continue、switch 内 continue
五形态上两轨逐字节相同；本片删除 `hir_has_own_cont` 与 `hir_tree_ok` 的 N_FOR 禁用条件，
分类器同步删去 `for:own-continue` 标签。`hir_dual` 旧 `for_continue_fallback` 改判启用 +
新增 4 例（块内 continue / break+continue / 嵌套 while / switch 内 continue），红 659/5 → 绿 **664/0**。

贪心重排（115 回退）：`CALL-ARG-EXPR`(+6, 78.7%) → **`AGG-LOCAL`(+52, 88.9%)** → …；
`solo` 仅余 2 个 `bin:mul-lit-chain`（MULLIT 待单独确认）。**下一片候选**：AGG 族（`addr:agg` 65 /
`call-arg-expr:addr` 65 / `decl:agg` 64）或 `CALL-ARG-EXPR`（`call-arg-expr:*` 73 函数）。

## 二十一、AGG-ADDR 片（局部聚合体无初值声明 + `&局部聚合体`，F3-a-24）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**398/513 = 77.6% → 428/513 = 83.4%**（+30，无丢失；全函数走 IR 9 → 33、
部分 68 → 44、全回退 0；两轨不等 0）。解锁 30 个函数：27 个只剩 `addr:agg`+`call-arg-expr:addr`+
`decl:agg` 签名的 `main`/`_Z1fv`/`_Z4take1P` 等 + 3 个 `main`（`test74_nonblock_body`、`test75_switch_raii`
等）。`tools/x1_fallback_classify.py`（`rows_aa.json`）：**回退 115 → 85、UNKNOWN 0**；`addr:agg` 标签
清零、`decl:agg` 清零（`decl:array` 37、`var-local:agg` 15 仍在）。

**形态**：`struct S s;`（无初值）→ `&s` 取地址作为实参（如 `Counter_ctor(&__raii_1_c)`）→ 形参
`struct S *this_` 按指针访问 `this_->val`。**实现**：`hir_expr_tree` 的 `N_ADDR` 去掉 `!struct_of(v->adt)`
拒绝（`H_FRAME` 发射 = `addr_add_off(r,8,v->off)`，与旧路径 `addr_of` 的局部变量分支同形；数组仍
回退）；`hir_decl_stmt_ok` 对无初值本地 struct/union 声明放行（旧路径 `gen_stmt N_DECL` 的
`if(!dinit) continue` 不发码）；分类器 `N_ADDR` 删 `addr:agg`、`xw_decl` 的本地无初值 struct/union
免报（初版豁免误含数组致 UNKNOWN 17，收窄到 struct/union 后归 0）。

`hir_dual` 旧 `ptr_deref...` 之外新增 6 例：3 启用（局部聚合体+`&s`、聚合体形参+`&p`、union+`&u`
传 `void*`）+ 3 回退对照（聚合体数组声明、聚合体初值声明、数组取地址），红 679/3 → 绿 **682/0**。

贪心重排（85 回退）：`SMALL`(+10, 85.4%) → `CALL-ARG-EXPR`(+8, 86.9%) → `AGG-LOCAL`(+5, 87.9%) →
`TERNARY`(+10, 89.9%) → `AGG-ABI`(+8, 91.4%) → …；剩余大头为局部数组族（`decl:array` 37 /
`var-local:array` 39 / `call-arg:array` 39 / `index:*` 51）与 `cast:conv-class`(57) / `sizeof`(30)。

## 二十二、SIZEOF 片（编译期折叠 `sizeof`，F3-a-25）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**428/513 = 83.4% → 434/513 = 84.6%**（+6，无丢失；全函数走 IR 33 → 39、
部分 44 → 38、全回退 0；两轨不等 0）。解锁 6 个 `main`：`test15_new`、`test19_dtor`、`test24_virtual`、
`test27_purevirtual`、`test30_newdel`、`test33_dyncast`。`tools/x1_fallback_classify.py`（`rows_sz.json`）：
**回退 85 → 79、UNKNOWN 0**；`sizeof` / `call-arg-expr:sizeof` 标签清零（13 → 0 函数）。

**形态**：`__tri_new(sizeof(struct Box))` 等编译期折叠的 `sizeof`。旧路径 `eval_leaf` 的 N_SIZEOF：
先 `tacq()`，VLA/VMT 运行期步长槽形态走 `load_off`，其余按公式折叠（类型形态取 `cx->fty` 的
`type_size`、`N_STR` 取 `slen`、表达式取 `expr_type_adt` 的 `type_size`，空操作数 9）后
`load_imm(r, sz)`；**不走**常量池缓存（`collect_fn_consts` 只收 `N_NUM`）。**实现**：谓词放行
`N_SIZEOF`（拒绝 VLA 与 VMT 运行期步长形态：`v->is_vla` / `rt_stride_off>=0`）；`hr_lower` 按同一公式
算值，降为 `H_CONST` 并置 `sub=-1` 标记；`hr_emit_expr` 的 H_CONST 遇 `sub==-1` 走 `tacq()+load_imm128`
（绕开 `hr_emit_const` 的常量缓存）；所有把 H_CONST 当字面量的快路径加 `sub!=-1` 守卫——
`H_CALL` fast 实参、`H_S_STORE` 本地/落栈初始化、`x=x±c`、乘法强度削减（否则会把 `x * sizeof(int)`
误走加法链，与旧路径 `MUL` 不同字节）。`hir_dual` 旧 `global_array_sizeof_fallback` 改判启用 +
新增 8 例（7 启用：类型名 / struct / 表达式变量+short / 串字面量 / 作调用实参 / `x = x + sizeof(int)` /
`x * sizeof(int)`；1 回退：VLA 运行期 sizeof），红 698/8 → 绿 **706/0**。

贪心重排（79 回退）：`SMALL`(+11, 86.7%) → `AGG-ABI`(+4, 87.5%) → `AGG-LOCAL`(+7, 88.9%) →
`TERNARY`(+10, 90.8%) → …。剩余大头：局部数组族（`decl:array` 37 / `var-local:array` 39 /
`call-arg:array` 39 / `index:*` 51）、`cast:conv-class` 57、`member:dot-base` 12、`addr:member-dot-base` 5、
`bin:mul-lit-chain` 9（MULLIT 待确认）。

## 二十三、ADDR-MEMBER-LOCAL 片（`&局部结构体.成员`，F3-a-26）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**434/513 = 84.6% → 438/513 = 85.4%**（+4，无丢失；全函数走 IR 39 → 42、
部分 38 → 35、全回退 0；两轨不等 0）。解锁 4 个函数：`test43_multiinherit main`、`test44_mivirtual main`、
`test45_integration _Z4raiiv`、`test53_mi_virtual main`（都是 `&(__raii_1_obj.__base1)` 取成员地址
传 `void *`/成员指针调用目标）。`tools/x1_fallback_classify.py`（`rows_aml.json`）：**回退 79 → 75、
UNKNOWN 0**；`addr:member-dot-base` 标签清零（3 → 0）。

**形态**：`&局部结构体.成员`（点号成员取址）。旧路径 `addr_of` 的 N_MEMBER 分支：点号基址
`addr_of(lv->l)` = 局部落栈结构体槽地址（`addr_add_off(r,8,v->off)`）；IR 侧 `N_ADDR` 的成员
分支此前只认 `global_find`（`addr:member-dot-base`）。**实现**：谓词放行落栈局部 struct 基址
（`lv->spilled && type_kind==TY_STRUCT`）；`hir_lvalue_addr` 的点号基址新增本地结构体分支
（`H_FRAME` 节点，`ty=type_ptr(struct)`），全局仍 `H_SYM`；`H_FRAME`+`H_MEMBER` 发射与旧路径
`addr_add_off` + 成员偏移同形。值语境点号成员（`s.a` 读值）与左值点号成员（`s.a = v`）仍回退
（`member:dot-base` 12 / `assign-lvalue:member:dot-base` 8），不在本片。`hir_dual` 新增 3 例
（2 启用：`&s.b` 传参、`&s.b + &s.a`；1 回退：`&a[0].a` 聚合体数组成员取址），红 713/2 → 绿 **715/0**。

贪心重排（75 回退）：`SMALL`(+8, 86.9%) → `AGG-ABI`(+4, 87.7%) → `AGG-LOCAL`(+7, 89.1%) →
`TERNARY`(+10, 91.0%) → …。剩余大头：局部数组族（`decl:array` 37 / `var-local:array` 39 /
`call-arg:array` 39 / `index:*` 51）、`cast:conv-class` 57、`member:dot-base` 12、`incdec` 8、
`bin:mul-lit-chain` 9（MULLIT 待确认）。

## 二十四、INDEX 片（运行期下标读写，F3-a-27）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**438/513 = 85.4% → 455/513 = 88.7%**（+17，无丢失；全函数走 IR 42、部分 35、
全回退 0；两轨不等 0）。解锁 17 个 `__ex_snap`（`void __ex_snap(char *d) { int i = 0; while (i < __ex_sz)
{ d[i] = __ex_buf[i]; i = i + 1; } }`，横跨 test35/36/36c/37/38/45/47e/54/76/78/79/80/81/82/83/84/85）。
`tools/x1_fallback_classify.py`（`rows_idx.json`）：**回退 75 → 58、UNKNOWN 0**；`INDEX-RUNTIME` 与
`INDEX-WRITE` 切片行清零（34 函数 / 51+34 节点 → 0）。

**形态**：非常量下标的数组/指针读写（`d[i] = src[i]`）。旧路径 `addr_of` 的 N_INDEX：数组基址走
`addr_of(lv->l)`（局部落栈数组 = `addr_add_off`，全局数组 = 符号地址）、指针基址走 `rwcopy(eval(lv->l))`；
下标 `eval` 后按元素大小缩放（`es==1` 不乘，否则 `MUL`，`SCRATCH` 持 es），`ADD` 回 base，水位回到 `dbase`。
**实现**：`hyd_expr_tree` 的 `N_INDEX` 下标接受非常负常量或可降级表达式，基址接受落栈局部数组
（禁 VLA/static，元素须字标量）、全局数组与指针表达式；新增 `hr_index_addr` 统一构造 H_INDEX
（局部数组 `H_FRAME`、全局数组 `H_SYM`、指针基址 `hr_lower`；下标非常量 `hr_lower`），`hr_lower` 的
`N_INDEX` 复用之，`hir_lvalue_addr` 加 `N_INDEX` 分支；`hir_assign_stmt_ok` 放行 `N_INDEX` 左值显式赋值
（复合 `p[i] += 1` 共享节点同 SMALL-2 口径仍回退）；`hir_decl_stmt_ok` 的无初值分支放行局部数组声明
（旧路径 `gen_stmt N_DECL` 对 `!dinit` 不发码）；`H_INDEX` 发射基址改 `rwcopy`（常量基址是 s 系寄存器，
不能就地累加，镜像旧 `addr_of` 的 base 拷贝）。`hir_dual` 旧 `agg_array_decl_fallback` 改判启用 + 新增 8 例
（5 启用：局部数组运行期下标读/写、指针下标写、全局数组运行期下标、char 数组 while 拷贝；3 回退：聚合体
元素数组下标、复合下标赋值、VLA 基址），红 734/5 → 绿 **739/0**。

贪心重排（58 回退）：`SMALL`(+8, 90.3%) → `PTR-CAST`(+18, 93.8%) → …。剩余大头：`cast:ptr-class` 21 /
`cast:conv-class` 35 / `call-arg:array` 17 / `decl:array` 17 / `var-local:array` 17 / `TERNARY` 17 /
`member:dot-base` 12 / `bin:mul-lit-chain` 9（MULLIT 待确认）。

## 二十五、PTRINT-CAST 片（指针↔整数显式强转，F3-a-28）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**455/513 = 88.7% → 456/513 = 88.9%**（+1，无丢失；全函数走 IR 42 → 43、
部分 35 → 34、全回退 0；两轨不等 0）。解锁 `test31_casts main`（`(void*)(b)`、`(int)(b2)`、
`(struct Box31 *)(addr)` 等混合转换）。`tools/x1_fallback_classify.py`（`rows_pc.json`）：
**回退 58 → 57、UNKNOWN 0**；`cast:ptr-class` 21 → 17（余 17 个 `__throw_obj` 仍带
`cast:conv-class`——`(int*)__ex_buf` 源是数组，属数组退化族，待 `call-arg:array`/`decl:array` 放开）。

**形态**：指针↔整数显式强转。旧路径 `eval_cast` 默认分支：`int v=eval(n->e); ... return v;`
（同宽 45-trit 搬运，不改值）。**实现**：`hir_expr_tree` 的 `N_CAST` 放行 `H_CONV_PTRINT`
（目标指针时源须整型字标量、目标整数时源须 `TY_PTR`；`F2I`/`I2F` 仍回退）；`hr_emit_expr` 的
`H_CONV` 对 `H_CONV_PTRINT` 与 `H_CONV_TRUNC` 同路 `return a`（只换类型、零指令）；分类器
`cast:ptr-class` / `cast:conv-class` 标签同步。`hir_dual` 旧 `ptr_to_int_cast_fallback`、
`ptr_cast_from_int_fallback` 改判启用 + 新增 5 例（4 启用：`int*→int`、`int→int*`、`void*→int`、
`char*→int`；1 回退：`double→int`），红 752/5 → 绿 **757/0**。

贪心重排（57 回退）：`SMALL`(+8, 90.4%) → `PTR-CAST`(+17, 93.8%) → …。剩余大头：`SMALL` 的
`cast:conv-class` 56 / `call-arg:array` 39 / `bin:mul-lit-chain` 15 / `member:dot-base` 12 /
`incdec` 8、`AGG-LOCAL` 的 `var-local:array` 39 / `var-local:agg` 15、`AGG-ABI` 8、`TERNARY` 17。

## 二十六、ARRAY-DECAY 片（数组名退化为首地址，F3-a-29）落地后的重测（2026-12-16）

`tools/x1_preflight.py`：**456/513 = 88.9% → 483/513 = 94.2%**（+27，无丢失；全函数走 IR 43 → 53、
部分 34 → 24、全回退 0；两轨不等 0）。解锁 27 个函数：17 个 `__throw_obj`（`int *d = (int*)__ex_buf;`
`__ex_obj = (int)__ex_buf;`）、9 个 `main`（`char __ex_hN_buf[72]` 作 `<call>_snap` 实参、
`__ex_obj = __ex_sz > 0 ? (int)__ex_h_buf : __ex_obj`）、`test36_multicatch _Z5inneri`。
`tools/x1_fallback_classify.py`（`rows_ad.json`）：**回退 57 → 30、UNKNOWN 0**；
`PTR-CAST`、`TERNARY`、`INDEX-RUNTIME`、`INDEX-WRITE`、`DEREF-WRITE` 切片行清零；`SMALL` 47→17
（余 `bin:mul-lit-chain` 15 / `member:dot-base` 12 / `assign-lvalue:member:dot-base` 8 / `incdec` 8 /
`call-arg:global` 5 等），`AGG-LOCAL` 26→10（`var-local:agg` 15），`AGG-ABI` 8，`SELF` 5，`ADDR-LOCAL` 2。

**形态**：数组名退化为首地址。旧路径 `eval_leaf` 的 N_VAR：局部/全局数组（落栈非 VLA/static）返回
`addr_of(n)`（`addr_add_off(r,8,off)` / `H_SYM`）；`eval_cast` 默认分支对数组源强转只换标量类型
（`int v=eval(n->e); return v;`）；`eval_call` 的实参 N_VAR 数组 `eval` 得首地址并走慢路径（arg_stage）。
**实现**：`hir_expr_tree` 的 `N_VAR` 局部分支放行落栈非 VLA/static 且元素字标量的数组（值=首地址）；
`N_CAST` 放行数组源强转（指针/整型目标，除 bool/char/bitint/tint2）；`hir_call_fast_ok` 的 `N_VAR`
实参放行局部/全局数组（元素字标量）；`hr_lower` 的 `N_VAR` 局部数组降为 `H_FRAME`（`ty=type_ptr(数组
类型本身)`——T11 槽校验要求 `H_FRAME.ty` 被指向类型等于槽类型，犯过错：写成 `type_ptr(elem)` 致 9 文件
T11 失败、73 函数丢）；`hr_lower` 的 `N_CAST` 对数组源 `H_CONV_ILLEGAL` 补 `H_CONV_NONE`（同宽搬运）；
`hr_lower` 的 `N_CALL` 实参 `N_VAR` 统一走 `hr_lower`（局部数组经 `H_FRAME`，全局数组经 `H_SYM`）；
分类器同步 N_VAR 数组标签、N_CAST 数组源、xw_call 数组实参。`hir_dual` 旧 `global_array_cast_fallback`、
`addr_array_fallback` 改判启用 + 新增 7 例（5 启用：局部 int 数组实参、char 数组实参、char 数组强转
`int*`、char 数组强转 `int`、全局数组实参；2 回退：VLA 数组退化、static 局部数组），红 773/5 → 绿 **778/0**。

贪心重排（30 回退）：`SMALL`(+11, 96.3%) → `AGG-ABI`(+4, 97.1%) → `AGG-LOCAL`(+7, 98.4%) →
`SELF`(+3, 99.0%) → `CALL-ARG-EXPR`(+2, 99.4%) → `ADDR-LOCAL`(+2, 99.8%) → `PTR-ARITH`(+1, 100%)。

## 二十七、CALL-ARG-GLOBAL 片（全局标量/指针作实参，F3-a-30）落地后的重测（2026-12-17）

`tools/x1_preflight.py`：**483/513 = 94.2% → 485/513 = 94.5%**（+2，无丢失；全函数走 IR 53 → 54、
部分 24 → 23、全回退 0；两轨不等 0）。解锁 `test38_exinherit _Z7throweri`（`__throw_obj(..., ExDerived_tiid)`）
与 `test38_exinherit main`（$`__cm_1(__ex_ti)` 等）。`tools/x1_fallback_classify.py`（`rows_cag.json`）：
**回退 30 → 28、UNKNOWN 0**；`call-arg:global` 3 → 1（余 `test47e_eh_eightint main` 仍带
`assign-lvalue:member:dot-base`）。

**形态**：全局标量/指针变量作调用实参（`_Z7throweri(1)` 里 `ExDerived_tiid`、`__cm_1(__ex_ti)`）。
旧路径 `eval_call` 慢路径对 `N_VAR` 实参 `eval` → `eval_leaf` → `load_glob`（`ADDI SCRATCH, ZERO, name`
+ `load_mem` 按类型）。**实现**：`hir_call_fast_ok` 的 `N_VAR` 实参分支在局部/全局数组之外放行
全局标量/指针（`hir_scalar_word(g->adt)` 且非 volatile）；IR 慢路径实参求值 `hr_lower(N_VAR)`
= `H_LOAD(g->adt, H_SYM)`，发射器 `H_LOAD` 的 `H_SYM` 分支已逐字节镜像 `load_glob`；volatile 全局
仍回退。分类器 `xw_call` 的 `call-arg:global` 判定同步。`hir_dual` 新增 4 例（3 启用：全局 int 实参、
全局指针实参、全局 int 混合实参；1 回退：volatile 全局实参），红 787/3 → 绿 **790/0**。

贪心重排（28 回退）：`SMALL`(+9, 96.3%) → `AGG-ABI`(+4, 97.1%) → `AGG-LOCAL`(+7, 98.4%) →
`SELF`(+3, 99.0%) → `CALL-ARG-EXPR`(+2, 99.4%) → `ADDR-LOCAL`(+2, 99.8%) → `PTR-ARITH`(+1, 100%)。
（`SMALL` 的 9 个 solo 里 7 个是 `bin:mul-lit-chain`——MULLIT 待单独确认；另有 `addr:non-var` 2、
`call-arg:global` 1。）

## 二十八、ADDR-DEREF 片（`&*p` 对解引用取地址，F3-a-31）落地后的重测（2026-12-17）

`tools/x1_preflight.py`：**485/513 = 94.5% → 486/513 = 94.7%**（+1，无丢失；全函数走 IR 54 → 55、
部分 23 → 22、全回退 0；两轨不等 0）。解锁 `test32_typeid main`（`((struct Shape *)&(*(sq)))->__vtbl->__ti`
等 `&(*sq)` 形态）。`tools/x1_fallback_classify.py`（`rows_ad2.json`）：**回退 28 → 27、UNKNOWN 0**；
`addr:non-var` 2 → 1（余 `test45_integration main` 仍带 `assign:self-mention`）。

**形态**：`&*p`（对解引用取地址 = 指针值本身）。旧 `addr_of` 的 N_DEREF 分支：
`int a=eval(lv->e); return rwcopy(a);`（`rwcopy`：tpool 结果原样返回，常驻寄存器先 `ADDI t, src, 0` 拷进临时）。
**实现**：`hir_expr_tree` 的 `N_ADDR` 放行 `N_DEREF` 形态（指针表达式须可降级）；`hr_lower` 的
`N_ADDR(N_DEREF)` 降为 `H_BIN` + `sub=-2` 标记的 rwcopy 包装（`a=hr_lower(指针表达式)`，`ty=expr_type_adt(n)`）；
`hr_emit_expr` 的 `H_BIN` 入口优先认 `sub==-2` → `return rwcopy(hr_emit_expr(n->a))`；分类器 `N_ADDR`
的 `N_DEREF` 分支按新谓词打 `addr:deref-base`。`hir_dual` +4 例（4 启用：int* `&*p`、`(&(*p))->a`、
全局 int* `&*p`、struct* `&(*p)`），红 799/3 → 绿 **802/0**（初版聚合体对照用例在原型验证两轨相同后
改判启用——旧 `addr_of` 的 N_DEREF 分支对聚合体同样是 `rwcopy(eval)`）。

贪心重排（27 回退）：`SMALL`(+9, 96.3%) → `AGG-ABI`(+4, 97.1%) → `AGG-LOCAL`(+7, 98.4%) →
`SELF`(+3, 99.0%) → `CALL-ARG-EXPR`(+2, 99.4%) → `ADDR-LOCAL`(+1) → `PTR-ARITH`(+1, 100%)。
下一片候选 `MEMBER-DOT-LOCAL`（局部/形参结构体点号成员读/写，原型合测解锁 3 个：test02
`_ZN6Vector3dotE6Vector`、test57 `_Z4peek6Holder`、test47e `main`）。

## 二十九、MEMBER-DOT-LOCAL 片（局部/形参结构体点号成员，F3-a-32）落地后的重测（2026-12-17）

`tools/x1_preflight.py`：**486/513 = 94.7% → 489/513 = 95.3%**（+3，无丢失；全函数走 IR 55 → 56、
部分 22 → 21、全回退 0；两轨不等 0）。**X1 覆盖率到达 ≥95% 门槛（489/513 = 95.3%）。** 解锁 3 个函数：
`test02_vector _ZN6Vector3dotE6Vector`（`other.x`、`other.y`）、`test57_fwd_method _Z4peek6Holder`（`h.p`）、
`test47e_eh_eightint main`（`__raii_1_o.a = 8` 等 8 个成员写）。`tools/x1_fallback_classify.py`
（`rows_mdl.json`）：**回退 27 → 24、UNKNOWN 0**；`member:dot-base` 清零（余 `member:agg` 2 为嵌套
结构体成员值，属 `var-local:agg` 族）；remaining：`bin:mul-lit-chain` 9（MULLIT 待确认）、`var-local:agg` 8、
`assign:self-mention` 5、`call-param:agg` 3、`fn:return-type:agg` 3、`fn:sret` 3、`call-ret:agg` 3、`incdec` 2、
`member:agg` 2 等。

**形态**：局部/形参结构体点号成员读（`s.a`、`p.x`）与写（`s.a = v`）。旧 `eval_leaf` 的 N_MEMBER：
`addr_of(n)` = `addr_of(lv->l)`（局部落栈结构体 `H_FRAME` 槽地址 / 全局 `H_SYM`）+ 成员偏移，
再 `load_mem` 按成员类型读；`eval_store` 的成员分支：先求 RHS 再求地址 `store_mem`。**实现**：
`hir_expr_tree` 的 `N_MEMBER` 点号分支在全局 struct 之外接受落栈局部/形参 struct（`lv->spilled &&
type_kind==TY_STRUCT`）；`hr_lower` 的 `N_MEMBER` 点号基址对本地结构体用 `H_FRAME`（`ty=type_ptr(struct)`，
全局仍 `H_SYM`）；`hir_assign_stmt_ok` 的成员点号左值基址同样放行本地落栈 struct（显式 `s.a = v`；
复合 `s.a += 2` 共享同一 N_MEMBER 节点走旧「地址只求一次」帧槽通道，仍回退）；分类器 `member:dot-base`
与 `assign-lvalue:member:dot-base` 同步；嵌套 `o.a.id` 基址是成员表达式（仍回退）。`hir_dual` 旧
`member_dot_local_fallback` 改判启用 + 新增 6 例（3 启用：局部成员读、形参成员读、局部成员写；3 回退：
嵌套点号成员、成员复合赋值、double 成员），红 816/4 → 绿 **820/0**。

**里程碑**：X1 覆盖率 ≥95%（489/513）。剩余 24 个回退按贪心看：`SMALL`(+5, 96.3%) → `AGG-LOCAL`(+7) →
`AGG-ABI`(+8) → …；其中 `bin:mul-lit-chain` 9 个为 MULLIT（待单独确认），其余多为 `var-local:agg` /
聚合体按值传参/返回（AGG-BI/AGG-LOCAL）与 `assign:self-mention`。

## 三十、S3 合流后重测与剩余 24 回退的分组口径更正（2026-12-17）

`tools/x1_preflight.py`：仍 **489/513 = 95.3%**（两轨不等 0；全函数走 IR 56、部分 21、全回退 0）。
`tools/x1_fallback_classify.py`（`tmp/x1_classify/rows_mdl.json`）：**回退 24、UNKNOWN 0**。按标签重算
函数数（一个函数可带多标签，**标签命中次数 ≠ 函数数**）：

| 组 | 标签 | 标签命中 | 不同函数 | 只被本组阻断（可解锁） |
|---|---|---|---|---|
| 快收敛组 | `assign:self-mention` 5、`member:agg` 2、`assign-lvalue:deref:agg` 1、`incdec` 2、`assign-expr:assign-rhs` 1、`assign-expr:operand` 1、`bin:ptr-arith` 1、`call-arg-expr:bin` 1 | **14** | **9** | **3**（test45 / test79 / test82 → 492/513 = 95.9%） |
| 聚合体 ABI 组 | `call-param:agg` 3、`call-ret:agg` 3、`fn:return-type:agg` 3、`fn:sret` 3、`var-local:agg` 8 | **20** | **12** | **9**（→ 498/513 = 97.1%） |
| 设计性回退 | `bin:mul-lit-chain` 9 | 9 | 9 | **6**（mul-only，→ 98.2% 时剩余） |

**更正**：S3 前对用户/看板写的「快收敛组 14 函数、聚合体 ABI 16 函数」是标签命中次数口径，实测不同函数
分别为 9 与 12（两组重叠 3 个：test23 / test77 / test81；并集 18 函数）；仅靠清快收敛标签解锁 3 个 solo
函数（test45 `main`、test79 `main`、test82 `main`），到不了 ~98%。清全部非 mul 标签解锁 15 个（余 9 个
`bin:mul-lit-chain`，其中 6 个 mul-only）→ **504/513 = 98.2%**；余 3 个（test66 / test67 / test73）同时
带 mul-lit-chain 与其他标签。

**`mul_chain_cost(c)<=12` 阈值只读确认**（`cc/cc.c:10304`）：仍为 F3-a 第九片的设计边界——`ac>4096`
规模守卫 + 余数按 long long 判预算；实测语料里被阻断的常量是 30/100/1000/10000（成本 13），`x*10`
（成本 6，如 test67/test68/test73 的 `log_v * 10`）已放行。`tests/hir_dual.py` 的 `mul_lit_chain_fallback`
（`x * 100`，登记 False）钉住该设计性回退。**未发现放开的堆悬崖依据**（展开 12 条内只增记录条数、
不增分配请求站点；>64KB 站点表无新增）；是否撤回设计性回退仍待用户单独确认（MULLIT）。

**聚合体 ABI 组**（12 函数：`fn:return-type:agg` / `fn:sret` / `call-param:agg` / `call-ret:agg` /
`var-local:agg`）处置：**X1 之后独立 RFC / milestone**；C 侧语义（N-M4-2/3/4）归 M3-10；C++ 侧 ABI 与
完整规范见 [`abi-stability-status.md`](abi-stability-status.md)。

**S3 后队列（待用户确认）**：① 快收敛-1（`assign:self-mention` + `member:agg` + `assign-lvalue:deref:agg`）
② 快收敛-2（`incdec` + `assign-expr:*` + `bin:ptr-arith` + `call-arg-expr:bin`）——两片合计上限 = 解锁
3 个 solo（95.9%）+ 改善其余 6 个函数的前置标签；③ `M3-F3a-MULLIT` 独立确认；④ 聚合体 ABI 留 X1 后。

## 三十一、ABI-1a（显式聚合体拷贝赋值）落地后的重测（2026-12-17）

`tools/x1_preflight.py`：**489/513 = 95.3% → 491/513 = 95.7%**（+2，无丢失；全函数走 IR 56 → 58、
部分 21 → 19、全回退 0；两轨不等 0）。解锁 2 个函数：`test23_ops_ptr main`（`*(p) = __raii_3_tmp`）、
`test29_copy main`（`q = __raii_1_p`）——两个文件现均全函数走 IR（7/7、8/8）。`tools/x1_fallback_classify.py`
（`rows_abi1_verify.json`）：**回退 24 → 22、UNKNOWN 0**；`assign-lvalue:deref:agg` 1→0；`var-local:agg`
8→6（注意：两个标签在改前口径 8 含 test23/test29，改后剩 6 个聚合体值语境函数：test17/18 ×2 函数、
test59 ×2、test77、test81）。其余 22 回退不变：`bin:mul-lit-chain` 9、`var-local:agg` 6、
`assign:self-mention` 5、`call-param:agg` 3、`fn:return-type:agg` 3、`fn:sret` 3、`call-ret:agg` 3、
`incdec` 2、`member:agg` 2、`member:dot-base` 2、`assign-expr:assign-rhs` 1、`assign-expr:operand` 1、
`bin:ptr-arith` 1、`call-arg-expr:bin` 1、`bin:mul-lit-trivial` 1。

**形态**：显式聚合体拷贝赋值 `q = p;`（局部结构体左值）与 `*p = s;`（解引用结构体左值），右值均为
落栈局部/形参结构体变量。旧路径 `eval_store` 的 `type_is_rec_t` 分支：`dst=addr_of(lv)`、
`src=addr_of(n->r)`、按 9-tryte 字 `LW SCRATCH,o,src; SW SCRATCH,o,dst`、`r=tacq()`、`dst!=r` 时
`ADDI r,dst,0`。IR 侧 `H_S_COPY`（`cc/hir.h` 已有定义、此前无发射分支）发射逐条镜像；`hir_assign_stmt_ok`
对 N_VAR/N_DEREF 聚合体分支与标量分支互斥；分类器 `xw_assign` 新增分支（不再落到 `xw_expr(as->r)` 的
`var-local:agg` 标签）。`hir_dual` 红锁 827 PASS / 2 FAIL → 绿 **829/0**（新增 2 启用 + 1 回退对照
`q = *p`）；堆峰值 21,518,982 = 42.81%（Δ +19,386）。

**S3 后剩余组的精确函数数（按 22 回退重算）**：快收敛组 8 标签 → **8 个不同函数**（solo 3：
test45/test79/test82）；聚合体 ABI 5 标签 → **10 个不同函数**（与快收敛重叠 2：test77/test81）；
`bin:mul-lit-chain` **9 个函数**（其中 6 个 mul-only）。清全部非 mul 标签解锁 6 → 497/513 = 96.9%。

## 三十二、ABI-1b 边际校正与 RFC-M4-02 复审（2026-12-17）

**RFC-M4-02 复审（M3 侧）**：**受理（条件绑定实现批次）**——六项复核要点逐条通过（范围合理性、`hir_verify`
最小真实现与验收标准、`--hir` 消费端唯一入口、`HirModule` 构造 API、T0 最小范围、不碰异常展开/C++ 特定节点/
W4）；详见 [`../rfc/RFC-M4-02-Typed-HIR输入边界.md`](../rfc/RFC-M4-02-Typed-HIR输入边界.md) §七。首批 = T0a
楔子 `test48_div_zero`；生产者+消费者同批带 `RFC-M4-02`；`hir_verify` T1–T5/T9/T10 最小真实现与 `--hir` 唯一
入口为受理条件；堆首批增量 ≤200k 且峰值 ≤48.5%。

**ABI-1b 边际校正（只读实测，停下汇报）**：`var-local:agg` 剩余 6 函数（test17 `_ZN3VecplERK3Vec`、
test18 `_ZN3VecplERK3Vec`、test59 `_Z4makei`、test59 main、test77 main、test81 main）**全部被其他标签
共阻断**：3 个（Vecpl×2、makei）带 `fn:return-type:agg`+`fn:sret`；test59 main 带 `call-param:agg`+`call-ret:agg`；
test77 main 带 `call-arg-expr:bin`+`member:agg`+`member:dot-base`；test81 main 带 `assign:self-mention`+
`bin:mul-lit-trivial`+`member:agg`+`member:dot-base`。**只清 `var-local:agg` 解锁 0 个函数**（491→491），
不是预期 +6（→497=96.9%），偏离 −6 超过 ±5 停报线。`assign:self-mention` 的 solo 3（test45/test79/test82）与这
6 个不重叠：清 self-mention 解锁 3（491→494 = 96.3%）。要解锁这 6 个须做聚合体调用约定 ABI（sret 返回、
聚合体传参/返回）——按既有裁决留到 X1 之后。ABI-1b 未实施，待裁决。
