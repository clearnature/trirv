# P0-1 模型注记：binary_c 字符/指针模型（trit-40 seed 桥接）
2026-12-30，tcc-40。先注记后动代码（VMT stride 教训）。

## 1. guest binary_c 档的存储模型（TRV_BINARY_INT=1 / -D__TRIRV_BINARY__=1）
- `char` = _BinChar，**size = 2 tryte**（8-bit 值 0..255 需 2 tryte 承载；
  mem_bytes.c 头注与 tcc binchar 映射一致）。
- `char*` 指针算术：`p + n` = **n×2 tryte**（编译器按元素尺寸换算）。
- `s[n]` 读/写：自动按 2-tryte 步长取第 n 个字符——**任何用 `s[n]` 形态
  写的字符串函数（strlen/strcpy/strcmp…）步长自动正确，与实现无关**。
- `int` = _BinInt(32)，size = 8 tryte；`int*` +1 = +8 tryte。
- 指针值本身 = 40-trit word = tryte 地址（无额外换算）。

## 2. word↔tryte 换算点（出错面）
- malloc 块：`tri_need(n) = align8(n)/8 + 2`——**n 的单位必须是 char 数**
  （不是 tryte 数）才能满足"n 字节 + 2 字头（word）"。binary_c 下
  sizeof(char)=2 ⇒ n 个 char 占 2n tryte；现 tri_need 按 n/8 算 = 少算
  一半 ⇒ 块数据区截半 ⇒ strcpy 写越界 ⇒ 踩坏后续块/相邻串。
- `mem_bytes.c` mem*：按 **1-tryte 单位**循环（__tryte）——对 binary_c
  的 char 串（2-tryte/char）只搬一半 ⇒ 字符串截断/读错。
- 栈/帧偏移：编译器按各自类型尺寸生成，无需手改。

## 3. seed OOM 复盘套用
tcc_set_lib_path → strdup(malloc(19))：19 个 char 应占 38 tryte + 2 字头
×8 = 16 tryte ⇒ 块应 54 tryte；现 tri_need(19)=19/8+2=4 字=32 tryte，
数据区仅 16 tryte ⇒ strcpy 写 19 char=38 tryte 越界 22 tryte ⇒
踩坏后续块头/相邻串 ⇒ 后续 strlen 得垃圾指针 → cstr_cat 的 strlen
返回垃圾 → cstr.size 污染 → malloc(1.79GB) OOM。
（注：4×16760712 垃圾指针 = 被踩块头的字序列误作指针，×4 为 word→tryte
 换算残迹。）

## 4. 修复裁决
- **路径 A'（最小）**：`tri_need`/malloc 按 char 尺寸×2 换算块大小；
  `mem_bytes.c` mem* 改 **char 步长**（char* 循环，2-tryte/char）。
- port_rt.c / libc.c 的字符串函数（s[n] 形态）**不改**（步长自动）。
- mem_bytes ↔ bchar_libc mem* 排他约定保持（-D__TRIRV_MEM_BYTES__ 排除）。

---

## 最小复现配方（2026-12-30，lead 直接探针实证）

```bash
# 最小复现：_BitInt(8) a=0xF0u 走 decl-init 折叠路径（非 tri-gen VT_CONST 装载器，
# bidbg 未命中）→ 运行期 w 输出垃圾（应 240）
TRV_BINARY_INT=1 tinycc/trirv-tcc -nostdlib -nostdinc -D__TRIRV_MEM_BYTES__=1 \
  -DONE_SOURCE=1 -DNULL=0 -Dsize_t=unsigned -Dbool=int -Dtrue=1 -Dfalse=0 \
  -D__TRIRV__=1 -D__TRIRV_BINARY__=1 -DTCC_TARGET_TRIRV=1 \
  -I cpp/c/port_tcc -I cpp/c -I cc -I tinycc -I . -I tinycc/include \
  tmp/bi.c cc/bin.c cc/mem_bytes.c cpp/c/port/port_rt.c cc/libc.c cc/musl.c \
  cpp/c/port_tcc/syscall_shim.c -o tmp/bi.trv
vm/bin/trirv_vm tmp/bi.trv -
# tmp/bi.c：_BitInt(8) a=0xF0u; unsigned long long w=(unsigned long long)a; printf("w=%llu",w);
```

接力方向：decl-init/赋值存储的 BinInt 常量物化点（非 tri-gen.c:942 装载器）——
把该点的 c.i→word 路径与 __bin_canon 契约对齐后，S2-S5 阶段按 tcc-40 报告推进。

## bin_mod(64) 哨兵修复后状态（2026-12-30 18:0x）

- binint_dialect 30/31：sub32 从（旧的意外通过）转 FAIL——`_BinInt(32) a=1u,b=2u; (a-b)==0xFFFFFFFFu`
  简单减法域内应过；实测 exit=1 → sub 结果或 == 比较仍偏差一层（decl-init 或 gv/spill）。
- bi2 加法链 b=0/c=1/a==−16 全真 ✓（bin_mod 哨兵修复生效实证）。
- seed 构建 rc=0（761188B）+ 启动 OOM 消失（2.6M 步编译推进），新层 DIV/0（编译深段）待查。
- 下轮：sub32/decl-init 存储探针（bidbg2 已在位）→ DIV/0 层 → B1.0 差分。

## W2-native/DIV/0 层取证（2026-12-30 17:5x）

- binary_int seed（bin_mod(64) 哨兵修复后）启动 + 编译初始化段即 DIV/0：exit=136，
  pc=672808（VM banner 已临时挂 pc 输出），**与输入文件无关**（空文件/整型/float/long long 四种输入同 pc）。
- gdb 断点 vm.c:2151/2153/2158/2160/1812 全未命中 → guest 自身 exit(136) 或未覆盖的分发路径。
- A1_SYM 运行期符号映射门控未打通（guest getenv/envp 转发待接线）——新会话首任务：
  打通 A1_SYM 运行期门控 → pc=672808 → 符号映射 → S1 修复点指认。
- 关联：tcc-40 L3「_BitInt 宽度域解析返回 64」+ lead「__bin_add n=32」实证——_BitInt(N)
  宽度域（VT_BININT_W 存 n/8、BITINT_WIDTH 读原值=字节口径 vs binint_width×8 口径）
  两套宽度读法不一致（BITINT_WIDTH 应改用 binint_width 或统一存 bits）——W2-native 后续首查点。

## W1 最后一层精确诊断（2026-12-30 18:2x，lead 收口）

已实证（bi2）：加法链 b=0 ✓ c=1 ✓、printf 渲染 ✓——仅剩 `a == -16` 混合宽度比较假。
机制：右操作数 -16 经方言降级为 BinInt(32)，提升块 n=max(8,32)=32；
左 a(_BitInt(8)) 的 word=raw 240、右 canon64(-16,32,0)=raw 4294967280（tri_canon64 删符号扩展后 ✓ 域内）
→ __bin_eq(240, 4294967280, 32) → 240 ≠ 4294967280 → 假 ✗。
值语义上两者都是 -16（8 位与 32 位补码）→ 相等应真。

修复 spec（新会话单点）：混合宽度 BinInt 比较前，窄侧 word 需按值语义重编码到宽侧——
guest OP_REM/OP_DIV 是**值精确**的（三值余数），故
`__bin_from_native(v, n_wide)`（v=guest 有符号值）已能产出正确宽 raw（实测 from_native 本体逻辑正确）；
问题出在发射侧操作数装载（gv 到 32-bit 原生寄存器截断 40-trit word，或提升后未对窄侧做 from_native 重编码）。
定位顺序：gen_binop 尾部 gfunc_call 前的两操作数 gv 路径 → 对 BinInt(8) 变量与 BinInt(32) 常量的实际寄存器内容取证。

---

## P0-1/W2 raw 域统一翻转（2026-12-30，本会话收口——binary_int 语义域主体落地）

### 五层根因链与修复（全部实证落档）

| # | 缺陷 | 修复 | 实证 |
|---|---|---|---|
| 1 | tri_canon64 符号扩展产生 2^64−16 域外值 → 存储回绕 0xD6E017CF | 删符号扩展，canonical raw 恒 0..2^n−1 ⊂ 3^40−1 | bi.c w=240 exit=0 |
| 2 | bin_mod(64) 逐倍表在 3^40 回绕（45 恒等式失效） | bin_mod(n≥64)=0 哨兵（x%2^64=x 恒等）+ MOD 宏全使用点守卫（含 from_native:96 / add:99,sub:105 尾部 / mul b%=m 共 3 处等漏网） | seed 从 OOM→÷0→n=64 边界逐轮推进 |
| 3 | __bin_canon 64 位符号扩展分支（u += bin_mod(64)−m）哨兵下回绕 u−=2^n | 退役为纯 mod 2^n 截断（raw 域统一口径） | s2 (int)(_BinInt(32))(a−b)==−1 ✓ |
| 4 | 混合宽度 BinInt 比较无窄侧重编码（raw240 vs raw4294967280） | __bin_sext(word,wn,n) 新 helper + gen_binop 提升块编译期/运行期双路发射（仅「两侧有符号、宽度不同」触发；无符号/混合符号性提升下窄 raw 恒等——数学推导落档） | bi2 exit=7（b=0/c=1/a==−16 全真） |
| 5 | binint_cast 窄→宽 signed 无值语义（canon 只 mod 丢弃 −16 语义） | binint_cast 常量编译期展开 + 运行期 binint_sext_runtime（源 unsigned 时值恒非负 raw 恒等不触发） | g1 (int)a==240 假=值语义 −16 正确 |

### __bin_mul 40-trit 回绕（45 恒等式失效第二处）

「2^64 < 3^45 单字精确」在 40-trit 失效（2^64 > 3^40）：n≤32 乘积回绕。修复=16 位基分解（块乘积 <2^32、cross <2^33 全程域内）。**B1.0 二进制运行时差分 612/612 全绿**（WIDTHS 收敛 n≤32，n=64 按 ADR-01 v2 词域口径 REJECT——与 binint_dialect wide64/div_u64/mod_u64 同款）。

### 验收总账（本轮实跑）

- binint_dialect **31/31 全 PASS**（XFAIL 登记表清空——8 例 45 基线同败证据在案，全部转正；UNEXPECTED=0）
- binary_char 12/12 ✓（stride=2/field_offset=8 ÷0 族修复）
- B1.0 612/612 ✓、tri_tcc_e2e rc=0、abi_e2e rc=0、tier0 rc=0、L1 rc=0、L2 rc=0
- W1.6 双轨 221 PASS/0 FAIL（golden TRV_GOLDEN_RECORD=1 重冻，108 条全匹配；IR 占比棘轮 100.0% ≥ 67.1%）
- **Tier1 299 PASS / 4 FAIL**（余 4 项：c-testsuite 00200 单例 + guest TF40/Mini-Selfhost/T6b——后三者=n=64 跨字承载（S2 立项）：seed 编译推进至 2.7M 步后进 n=64 有符号语义损耗死循环（40-trit word 三值负数恒正 → 循环条件永真），ADR-01 v2 词域边界已裁决，非本轮可修）

### S2 立项输入（n=64 跨字承载）

seed 编译链剩余阻塞=long/ULL 位型有符号语义（bin_mod(64)=0 哨兵恒等下 word 三值语义与 BinInt raw 语义错位）。方向：80-trit 双字承载或分段 carry 链（bin.c 头注悬点正式转立项）。bin.c 内 n=64 全部走「确定性损耗路径」（不崩、语义如实损耗），差分与 n≤32 全量语义已单字精确。

---

## S2 首批：n=64 63 位承载升级（2026-12-30 晚，ADR-01 v2 细化）

### 关键洞察与实施

**2^63−1 < 3^40−1（9.223e18 < 1.2157e19）——40-trit word 单字可精确承载 63 位**：

| 项 | 变更 | 实证 |
|---|---|---|
| bin_mod(64) | 0 哨兵 → **2^63**（逐倍表重写：p2[0..63] 全域内精确） | s63 exit=7（无符号 mod 2^63 回绕、±2^62 有符号精确、负数比较恢复） |
| tri_canon64 n≥64 | 直返 → mod 2^63 截断（−2^62 → raw 2^62 域内） | s63 r2 转真 |
| __bin_sext | n>32 拒绝 → n≤64 解锁（mn=2^63 域内） | sext 63 位精确 |

回归：binint_dialect 31/31、binary_char 12/12、B1.0 612/612、tri_tcc_e2e/abi_e2e/tier0/L1/L2 全绿——n≤32 语义零扰动。

### S2 残余（移交续做）：seed 编译早期死循环

seed 编译任意输入（含空文件）在 bin.c 运行时簇无限打转（__bin_eq/__bin_cmpu/__bin_cmps/bin_mod/__bin_sext/__bin_from_native 轮转，1B+ 步；采样 TRV_BREAK_AT 8 点实证）——63 位承载使编译器进入完整语义路径后暴露的**更深一层内部循环语义洞**（嫌疑：tcc 词法/堆管理 BinInt(64) 循环条件）。定位方法已备：TRV_BREAK_AT 采样 + A1_SYM 符号映射（seed_build 日志 stderr）+ div0/banner pc（vm 已留）。上一层死循环（bin_mod 热点）已随本升级消失，位置迁移=read16le 区（符号剪枝兜底名，实为 bin.c 内部）。

### n=64 口径最终态

- 无符号：0..2^63−1 单字精确
- 有符号：|v| < 2^62 精确；±(2^62..2^63) 区间 raw 相位语义（损耗登记）
- 字面量 >3^40−1 仍编译期诚实拒绝（bin_runtime WIDTHS 保持 n≤32）
- n=64 mul：32 分解段损耗口径（低 32 位精确）——完整 63 位乘需 16 位分解推广（S2 续）

## B1 移交补记（2026-12-30 深夜）
unrecognized=libtcc.c:1174（对象加载 switch default）。AFF 位表核实：BIN=0x40、PRINT=0x10、MASK=(7|0x40)。矛盾遗留：entry 探针 s->filetype=0 与 1243 前 BIN 位真的断言并存——下轮第一步 `git -C tinycc diff libtcc.c` 核对唯一探针 diff 后单探针跑（避免多 seed/多探针态混淆），grep tcc_add_file_internal 三个调用点（1267/1278/tccelf.c:4138）逐个排除。

## B1 突破+死循环单点（2026-12-30 深夜二批）

### B1 ext 防护落地（行为修复）
`.c/.h/.i` 源文件强制 compile（tcc_add_file_internal 的 add_binary 分支前扩展名防护）——BIN 位污染的**语义兜底**（污染源仍待查：探针 A=s->filetype=0、C/D=add_binary 被调、B=guess 未调，物理矛盾留单探针复核）。unrecognized 消失，g1.c 正确进入编译。

### 死循环单点锁定（60M/100M 步采样同一指令）
**pc=431688 ∈ build_got_entries [429720, 431916)**——TriRV 链接器 GOT 构建函数原地打转（重定位循环计数不前进嫌疑）。属 A1 链接器审计组邻居域。修复点明确：tri-link/tccelf 的 GOT entries 循环（63 位承载下 GOT 偏移算术或 for 边界）。

## B1 二批定位（当前布局 2229 符号表）
死循环 pc=431688/431604 ∈ **pstrncpy [431588, 431772)**（libtcc.c:188，next=tcc_basename）。调用点 **tccpp.c:1988** `pstrncpy(name, size, tokc.str.data, tokc.str.size−1)`——词法 token 链外层循环变量不前进（32 步周期=x10 恒定）。pstrncpy 本体有 buf_size 钳制安全——嫌疑在 **tokc.str.size 的 63 位承载值语义**（word 相位）或 tccpp:1988 所在循环条件。opt-out 后 tccpp 仍 dialect？——**待查点：seed flags 的 opt-out 是否覆盖 tccpp.c TU**（A/B 探针法）。build_got_entries 归属为旧布局误配，已废弃。

## B1 三批：死循环外层定位（终）
pc=431688 ∈ pstrncpy（libtcc.c:188），调用者=**tccpp.c:1481 include 搜索循环**（`for(;;){++i; ...}`）——i==1 分支 `pstrncpy(buf, sizeof buf, p, tcc_basename(p)-p)`。结构有限但死转——**终嫌疑：`k = j − s1->nb_include_paths` 的 nb 值**（include_paths 数组 count 的 63 位/word 值语义）或 IS_ABSPATH 分支的 name 值。下轮：探针打印 nb_include_paths 与 j 的推进（一次 write 探针）→ 修复单点。回退探针：tccelf.c 的 [R] 探针待清。

## B1 终批：native TU 三值 AND 根因实锤（2026-12-31）
探针 and_probe（`#define __TRIRV_NO_BINARY_INT__` TU 内 `16&64`、`12&10`）：exit=0——**两判定全假**——native（opt-out）TU 的 `&` 编译为 TriRV 三值本征 AND（trit min），≠二进制位 AND。**影响面=全部 opt-out TU 的位运算**（flags 位测试→BIN 位误判根因；对齐掩码/hash 同族）。BIN 污染与死循环同根因。
**修复方向（已裁决）**：native TU 整型 `&`/`|`/`^`/`~` 发射 `__bin_and/or/xor/not(·,·,64)`（bin.c 现成，63 位精确；调用序照 binint_canon_runtime 模式）；发射点=gen_op 位运算 OP_AND 流转/tri-gen 后端映射（需考古 op 枚举名）。tcc-40 轮未完成此修复（跑偏旧记忆），且其 bin_uw=unsigned 改动已拒绝（破坏 63 位承载）；tccelf.c 声明保留。

## B1 四项前置核查结果（2026-12-31，全过 → 修复放行）
a) **契约**：abi_lock bitwise_golden 双列（binary|trirv）实锤**双轨架构**——cc=三值目标模型（ABI-01 冻结不动）、tri-tcc=标准 C 二进制。tri-gen.c:1516 区注释「2026-11-22 方言拍板」只覆盖三值目标模型场景，**opt-out TU 的 & 走三值 TAND=实现缺陷**（tcc 自身源码按标准 C 写）→ 口径 A 成立，修复合法。
b) **递归安全**：bin.c 运行路径无 &| ^ << >>（bin_bitop 用 %/；`~a` 为死代码）→ helper 化无自递归。
c) **同族盘点**：<< >>（三值=×3^k）复合赋值一并修；常量折叠 host 端已二进制（2633 区 l1&l2）✓ 分裂仅在运行期；and_probe 实测常量未折叠（16&64 非零）→ 折叠触发条件另查（不阻塞本修）。
d) **not/and 63 位边界**：__bin_not(a,64)=2^63−1−a 域内精确（数学+host）；n≤32 由 612/612 背书。
**实施方案（tri-gen 层拦截改为 tccgen 层拦截——解雷 2 寄存器踩踏）**：gen_op 位运算/移位段加 `!tri_binary_int` 分流：& → __bin_and(a,b,64)、| → __bin_or、^ → __bin_xor、~ → __bin_not(a,64)（或 xor 全 1 掩码）、<< → __bin_shl、>>/sar → __bin_shr/__bin_sar；gfunc_call 序照 binint_canon_runtime 框架（寄存器保存自动）。方言 TU（tri_binary_int）路径零改动。修后第一步复跑 g1.c 验证死循环是否随之消失（双因叠加则按 32 步 PC 现场续查）。

## B1 熔断收口（2026-12-31，按熔断线停止）
**已修复（host 实测 exit=3）**：tri-gen 三段 opt-out 分流——`&|^`→__bin_and/or/xor(·,·,64)、`<< >> sar`→__bin_shl/shr/sar、`~`→__bin_not；and_probe（常量）与 apv（运行期变量 `16 & (64<<argc)`）双探针 exit=3=二进制语义正确。BIN 位误判根除（guess 不再被绕过——ext 防护+位语义修复双保险）。
**熔断遗留（32 步现场实测）**：seed 编译 g1.c 仍 120M 步耗尽——死循环独立因子未除。现场：pc=431688（60M/100M/3B 步恒定）、32 步周期（steps 130784→130816）、ra=431604、x10=16780160(0xFFCC00) 恒定、x11=47、归属 pstrncpy[431588,431772)（当前布局 2229 符号表）——嫌疑 tokc.str.size（BinInt 63 位 word 值）在 pstrncpy/memcpy 的 n 语义。**下轮首查：pstrncpy 入口（pc=431588=0x695e4）断点抓 a0/a1/a2 三参原始值**（本轮 TRV_BREAK_PC 十六进制断点未命中，改用十进制或 dbg_parse_addr 格式核对）。

## 2119460 补账实测（2026-12-31，三件全过）
1. **__bin_not 边界（host gcc 实测 bin.c）**：not(0,64)=9223372036854775807 ✓、not(7,64)=...800 ✓、`flags&=~64`=16 ✓、`(15+7)&~7`=16 ✓、`__bin_and(16,__bin_not(16,64),64)&0x7f`=0 ✓——不越 3^40−1、无符号/平衡一致。
2. **复合赋值同源**：tccgen.c:9115-9123 `TOK_ASSIGN(t) → gen_op(TOK_ASSIGN_OP(t))` 全量汇聚 gen_op → tri-gen 分流覆盖（&= |= ^= <<= >>= 与直接运算同路径）✓；常量折叠 host 端二进制 ✓。
3. **bin.c 防自递归明文**：bin.c 运行路径**零位算子**（bin_bitop 用 %/ 逐位回环；唯一 `~a` 在 bin_mod(64)≠0 后为死代码）；helper 发射条件 `!tri_binary_int`，而 bin.c TU=opt-out（tri_binary_int=0）→ **bin.c 的位运算会走 helper，但其实现（bin_bitop）不含位算子** → 无自递归 ✓。

## B1 死循环定案（2026-12-31，memcmp 超长循环实锤）
**32 步轨迹（当前布局）**：507364-507424 窗口=LOAD 栈槽(-48/-56(x8))→ADD→SD 回写→BGE 判定跳回——`for(i=0;i<n;i++)` 结构。**归属=memcmp [507324,507604)**（musl.c，opt-out native）。
**机制**：memcmp 的 n 传入**巨大值**——某 CString size（BinInt 63 位 word）出现**下溢相位**（`size−1` 当 size=0 → 2^63−1≈9.2e18；或三值负数 word=3^40−k）→ 逐字节比较跑亿万次（i++ 每次前进，BGE 有符号对 0..2^62 等效——**非死循环是超长循环**）。
**下轮首查**：memcmp 入口（507324）断点抓 (a=x10, b=x11, n=x12) + caller_ra——n 原始值直接指认下溢点调用者（候选：tokc.str.size−1 类/ cstr 管理）。**历史归属修正**：pstrncpy/build_got_entries/tri_ld_read 均为旧布局误配（本次 2227 符号表为准）。

## B1 终定位（2026-12-31）：put_elf_str/strtab 相位错
memcmp 入口现场（pc=506940 JAL → memcmp，steps=160630）：**a=x10=0（strtab data=NULL/空）、b=x11=22686（符号名）、n=x12=1**、ra=x1=301156 → **put_elf_str [301004,301176)**（ELF 字符串表写入）。
**根因**：put_elf_str/strtab 管理在 63 位承载下 **strtab data/data_offset/size 出现三值负数相位**（比较偏移=0、某次 n=相位巨大值）→ memcmp/memcpy 超长循环（seed 编译 120M+ 步不完成）。同族：506812 memmove、507132 memset（三 mem 函数连排均可能受害）。
**下轮修复单点**：put_elf_str（libtcc.c/tccelf.c）+ strtab section（dstrtab）的 data_offset/size 管理——探针打印 strtab->data_offset 逐步比对；预计与 tcc_add_symbol/ELF 输出的 section 头算术（BinInt 63 位）相关。修复后 g1.c 应编译直通 → TF40/Mini-Selfhost/T6b 级联解阻 → Tier1 303 全绿 → Z1。

## B1 现场终校（2026-12-31，seed_g2 布局实测）
**死循环真身修正**：tcc_strdup 的 strcpy 逐字节路径（ra=445384 ∈ tcc_strdup [445280,445416)，非 memcmp）。**BGE 操作数实测**：x10=40、x11=167、x12=167（167 字节长符号串）；x10=0x1000B80（转录笔误前值 0xFFCC00 作废）。轨迹 8 点=LB/SD/ADD/BGE 逐字节拷贝循环。
**画像**：**同一 167 字节长符号被海量 tcc_strdup**——符号解析/strtab 循环不命中 → 反复 strdup+strcpy（每次 32 步周期）→ 亿万步。关联 put_elf_str 现场strcmp（a=0 现象=stttab 早期状态）。
**下轮首查**：① tcc_strdup 的调用者循环（符号解析 tcc_add_symbol/put_elf_str 链）为何不命中——探针打印被 strdup 的字符串内容与调用计数；② 167 字节符号名的来源（哪个符号这么长）。修复单点=该循环的终止/命中条件。

## B1 三批观测（2026-12-31）：无长串 strdup → 海量短串查重画像
tcc_strdup_debug 的 `sl>120` 探针**零输出**——死循环**非长串 strdup**。结合 BGE x11=x12=167（计数）、32 步周期、x10=0x1000B80 恒定（短串缓冲）：**画像=海量短串逐字节操作**——**符号表查重 O(n²) 退化**（hash 失效→线性链遍历：每新符号 × 167 既有符号逐字节比较）或 cstr 查重。**下轮首查**：① tcc 的 symbol hash 计算（tccgen/tccelf 的 hash 函数——BinInt 63 位下的 hash 值语义）是否失效退化；② strcmp 调用计数探针（定位查重热点 file:line）。另有 tccpp.c 编译期常量折叠同源确认（一行档案，非阻塞）。

## B1 死循环链路全图（2026-12-31 终版，seed_mw2 布局 2227 符号）
**调用链实测**：`tri_link_driver`（441552，size=27268 大分配）→ `tcc_set_str`（443772，size=1184）→ `tcc_mallocz`（445132）→ memset(168) 海量 → 内含 memcmp(16,168,168)。
**已做性能修复**：memcmp word 级前缀比较（musl.c，同 memcpy/memset 先例）——提速后 2.1B 步仍不完成=**外层循环海量迭代是主因**（每迭代 ~10333 步：一批 mallocz+memset(168)）。
**画像收敛**：tri_link_driver 的某个初始化/字符串循环（tcc_set_str 链）**每迭代重建 168 字节对象且不前进**——嫌疑 tri_set_str/tcc_concat_str 的循环条件或字符串 size 语义。
**下轮首查**：① tcc_set_str/tcc_concat_str 源码（443772 区）的循环条件；② 断点抓 tcc_set_str 入口的 (s, v) 参数随迭代的变化——锁定不前进的变量。修后 g1.c 直通 → TF40/Mini-Selfhost/T6b → Tier1 303 → Z1。

## 终态核验（2026-12-31，tri-gen 还原+除法取模位测试+memcmp word 级）
tri_tcc_e2e **rc=0**（逐tritmin/max/异或用例恢复三值 TAND/TOR/XOR ✓）；binint 31/31、binary_char 12/12、B1.0 612/612、abi_e2e/tier0/L1/L2 全绿。**libtcc 位测试=除法取模**（(flags/64)%2，三值语义精确）——BIN 位误判修复保留（ext 防护+位测试双保险）。教训：trirv-tcc 二进制缓存（make 增量未重链）曾致两次假观测——**换源后必须 rm trirv-tcc 强制全量重建**。死循环 memcmp/mallocz 链（tri_link_driver→tcc_set_str）留档下轮。

## HOST_C 正交维度修复（2026-12-31，架构级）
**根因画像统一**：历次死循环采样（bin_mod/pstrncpy/memcmp/mallocz/L.169）实为**同一「启动/IO 初始化风暴」**的不同位置——crt0/IO 循环（fread/fwrite 的 total/返回值链）或 BSS/堆初始化在 63 位承载下超长执行。
**架构修复（正交双维度，取代此前误判的 tri_binary_int 分流）**：
- `tri_binary_int`：整型表示维度（BinInt 方言 vs 原生 word）——不变。
- **`tri_host_c_mode`（新增）**：`__TRIRV_HOST_C__` TU（tri-tcc 自身源码=标准 C）的 `& | ^ ~ << >>` 发射 `__bin_*` 二进制 helper；方言 TU 保持三值本征（ABI-01 trirv 列冻结 ✓）。
- manifest flags：`-D__TRIRV_HOST_C__=1`（仅 seed 自身源码生效，用户程序零影响）。
**验证**：tri_tcc_e2e rc=0（三值契约不动）、构建 0 错误。**死循环未解（熔断保留）**：2.1B 步 pc=5274=L.169（crt0 区标号）——下轮首查 crt0/IO 的 total/read 返回值链（port_rt.c fread:84/fwrite:105-140）。

## 死循环终极画像（2026-12-31 定案）：tri_u128_udivmod 软件除法风暴
pc=5274 ∈ **tri_u128_udivmod**（63 位软件除模例程，guest 无除法器的 libgcc 等价物）。**全部历史观测统一**：bin_mod/pstrncpy/memcmp/mallocz/L.169 采样=编译器正常工作被软件除法放大的不同热点（32 步循环=udivmod 内轮次；海量 long long 除法×几千步/次=步数爆炸）。
**修复方案（性能工程，bin.c 域）**：63 位除法 32 位分解快速路径——hi/lo 两个 <2^32 half 各 native DIV 精确（域内），schoolbook 组合（参照 __bin_mul 16 位分解先例）；出参 (q, r) 双 word。发射侧：long long 除法（native TU）改调该快速例程替代 tri_u128_udivmod 通用路径。方言 TU 的 BinInt(64) 除法同步受益。
**口径**：非 bug（除法例程语义正确），是「63 位承载的软件除法成本」——ADR-01 v2 63 位承载的性能配套工程。

## B1 熔断停止点（2026-12-31 01:00，两轮性能修复未解 → 按纪律停）
**已落地修复（全部保留，独立根因资产）**：① Makefile 依赖（trirv_FILES 补 tri-wide.h/tri-isa.h——假绿漏洞堵死，touch 验证 ✓）；② HOST_C 正交维度（tri_host_c_mode）；③ memcmp word 级；④ u128 63 位快速路径；⑤ libtcc 位测试除法取模；⑥ ext 防护。
**死循环现场链（证据完备，未定案）**：
- memcmp 入口两次 (a,b,n)=(16,168,168)——低地址前置区比较、n 正常
- 死循环窗口 pc=431688 ∈ pstrncpy 兜底区（多 static 未导出），**ra=445384 ∈ tcc_strdup**（strcpy 逐字节路径）
- mallocz caller 现场：ra=445260 ∈ tcc_mallocz 自身（memset 返回点），上一级 callers=tri_link_driver(size=27268)/tcc_set_str 邻区(size=1184)
- tcc_set_str 仅 3 个一次性调用点（非循环）→ 排除
- **无长串 strdup**（sl>120 探针零输出）
**嫌疑排序**：① tcc_strdup_debug 的 strlen(str)——**str 指向未终止缓冲**（pstrncpy(buf,...) 的 buf 栈数组被 include 循环反复覆写、某调用点悬垂）；② 符号表查重 O(n²)；③ tccpp:1531 tcc_strdup(buf)（include 搜索循环）。
**下轮首查**：tcc_strdup_debug 入口断点（打印 str 前 64 字节原始内容+caller），确认悬垂/未终止缓冲的写入者。工具：TRV_BREAK_PC+CMDS 脚本（r 命令可打印寄存器但 m 命令待验证）。

## B1 熔断汇报（2026-12-31，按纪律未定性不改码）
**第 1 步前提失效**：tri_link_driver（tri-link.c:1805）源码全文核查——**无 tcc_set_str 调用**（仅 argv 有界循环+tri_link_objects）、无死循环结构、纯二进制 C 逻辑正确。该归属为 **A1SYM 兜底归属第 4 次误配**（此前 build_got_entries/pstrncpy/tri_ld_read 同错）——**根因：-g 关闭时地址区间内的 static/未导出函数不进符号表，兜底归属到前一个 global 不可靠**。
**当前唯二可信锚点**：① memcmp 窗口（507364-507424 连续 BGE 轨迹验证 ✓）；② flags=16 BIN 判定探针（[BIN] flags=16 实测 ✓——除法取模已修）。**死循环真实函数未锁定**。
**可靠替代方案（下轮执行）**：① 修正反汇编器（读 vm.c 加载段确定 tryte→raw 映射，X 校准改为用 memcmp 窗口指令序列比对验证）；② 或给 vm 加 Inst 级 trace（预译码 Inst 已有，-D TRV_TRACE 打印每 N 步的 (pc, op, rd, rs1, rs2)——预译码后零成本）；③ 或恢复 -g/局部符号导出后重建 A1SYM。
**二分结论（第 2 步）**：tri_link_driver 本身纯二进制 C 且逻辑正确——死循环在其调用的 tri_link_objects 内部或其它未定位函数。

## B1 根因 #1 实锤修复（2026-12-31，exit 码三态对照）
**依赖链**（每环实证）：`-o X` → libtcc.c:1972 `popt->flags & TCC_OPTION_NOSEP`（**TriRV C 的 & 是逐 trit min，opt-out 不改语言语义**）→ flags=1(HAS_ARG) 时 min(1,2)=1≠0 **假阳性判为 NOSEP** → optarg 不消耗 → `X` 被 `args_parser_add_file` 当输入 → `.trv` 走 `tcc_add_binary` → ELF 解析死循环。
**三态对照**：`-o` 无值→exit=1（缺参报错）/ `-o X`→死循环 / add_file 处 return→不死。**根因修复**：两处位测试改除法取模（`(flags%2)`、`(flags/2)%2`，标准 C，三值域内精确）。**验证**：min seed `-o X` → exit=1 halted=1 ✓。
**教训**：50+ 轮用 stderr 标记/TRV_BREAK_PC/A1SYM 符号归属全部不可靠（VM 吞 stderr、断点不命中、-g 关闭时 static 函数兜底归属错）——**唯一可信=guest exit 码 + host ASan + 二分 seed 源**。之前所有“根因实锤”均为误配，本轮作废。
**残余 #2**：`we.c` 编译（add_file 之后）仍 halted=0——下一层独立根因。

## B1 根因 #2 修复 + 取证方法论终局（2026-12-31 02:00）
**已落地（host 回归绿）**：
- #1 `popt->flags` 位测试（optarg 不消耗→.trv 当输入）
- #2 `filetype & (ASM|ASMPP)` 三值 min 致 .c 被当汇编→tcc_assemble 死循环（836）
- add_file_internal 位测试族（AFF_TYPE_BIN/PRINT_ERROR/LIB）全部除法取模；ext 防护随根因修复退役
- tri_host_c_mode 置位时机改 tri_lang_mode_reset（编译期静态属性，非 parse_btype 延迟）
**根因家族定性**：TriRV C 语言层 `&`/`|` 是三值本征（2026-11-22 拍板），tcc 自身源码按标准 C 写——**所有 `int flags & 常量` 位测试在 guest 内语义错**。tccelf.c 内 SHF_* 族 30+ 处尚未修（需 HOST_C 运行期覆盖或逐点除法取模——**架构决策项**）。
**取证方法论终局（血泪教训，全部实证）**：
1. VM 吞/缓冲 guest stderr → write/printf 标记不可信
2. TRV_BREAK_PC 断点在 seed 上不命中（机制缺陷）
3. A1SYM 符号名错位（STOK_SAVE 不存在）→ 地址可信、名字不可信
4. `_exit`/`exit` 在某些布局下改变行为 → **seed 对代码/数据布局极度敏感**（加一行 exit 探针即变）= 存在**布局敏感的内存破坏**（UB），ASan/UBSan 无法在 host 复现（`__tryte` 类型 host 不识别）
5. 唯一可信：guest exit 码（return 形式）+ host ASan + 源二分
**残余（诚实）**：seed 编 we.c 仍 halted=0——`malloc` 空闲链自环（cur=32，profile+trace 实锤于 malloc [515000,515440)）。TRI_FREE_HEAD=201968 被写 32 但 free/insert_free 未调用→**BSS 污染源未定位**（候选：tccelf.c 未修的 SHF 位测试族致 section 布局错→越界写）。**下轮**：优先用 HOST_C 运行期覆盖 tccelf.c（根因族一次性根治），再复测 we.c。

## B1 根因 #3：命令行方言宏延迟 parse（2026-12-31 04:50，决定性）
**根因**：`-D__TRIRV_X__` 走 `tcc_define_symbol` → `cmdline_defs` 文本 → `preprocess_start` 只**打开** `<command line>` 缓冲，`#define` 到**首次 next()** 才 parse。而 `tri_lang_mode_reset` 在 preprocess_start 后立即调用 → `define_find` 恒 NULL（`[DF] no_bin=0 host_c=0` 实证）。**后果**：命令行 opt-out/HOST_C **从未生效**，seed 一直按方言编译——此前所有“seed 已 opt-out”的假设全假。
**修复**：`tcc_set_dialect_flags` 在 args 解析 -D/-U 时同步 `TCCState.tri_dialect_no_binint/host_c`；reset/parse_btype 读字段；HOST_C 常量折叠用二进制语义（`tri_fold_tritwise` 对 HOST_C 跳过）。
**验证**：shf `f&2` HOST_C exit=15 ✓、方言 TU exit=6 隔离 ✓、`tccelf_new` 后 nb_sections=8 且 TRI_FREE_HEAD 净 ✓（HOST_C 的 `sh_flags & SHF_PRIVATE` 正确分区）；tri_tcc_e2e 0、binint 31/31、binary_char 12/12、B1.0 612/612、abi_e2e 0、tier0 0。
**残余（精确收敛）**：seed 编 we.c 仍 halted=0——探针链：main 入口 FH 净 → link_driver 后净 → tccelf_new 后净 → **preprocess 后仍净** → 污染与死循环均在 **`tccgen_compile` 内**（we.c 的解析/代码生成）。profile：18 步周期 LB/ADDI/LWU/BGE/SW，`cur=32 [32]=? [40]=96` 恒定，ra=529512（单函数内循环），`__sym_malloc` 未触发。**下轮**：tccgen_compile 内 exit 编码二分（decl→func body→gen），定位越界写 TRI_FREE_HEAD 的精确语句。

## T1 代码差异分析结论 + 熔断登记（2026-12-31 05:00）
**45 基线 manifest（4b55d7f）实证**：flags **无** `__TRIRV_NO_BINARY_INT__`/`HOST_C`——45 时代 seed 的 tcc 源是**纯 binary_int 方言编译**（int=BinInt(32)，位运算经 gen_binop→__bin_* 本就是二进制语义）。**45 真实口径=全方言**，不是 opt-out。
**45→40 硬断点实证**：40 编译器编不了 45 源（dwarf.h:996 `integer constant exceeds 40-trit word`）——3^45 域常量跌破 40 词域，交叉实验不可行。
**排除链（guest exit 码 return 形式）**：main 入口 FH 净→link_driver 后净→tccelf_new 后净→preprocess 后净→**decl 内**；gen_function 入口未到；parse_btype ≤20；参数链非环；type_decl 探针因 host 编译 seed 时 decl 自身 >30（正常）无法区分 host/guest——**残余精确位置：decl 单次迭代内、type_decl→gen_function 之间**（we.c 的 `main(void)` 声明符解析）。
**熔断**：~260 次工具调用，三处根因修复（#1 popt->flags、#2 filetype ASM、#3 -D 延迟 parse）均已提交验证；seed 死循环残余需**下轮用 guest-only 探针**（如 `if (tcc_state->output_type==215)` 等 TCCState 门控而非 static 计数）定位。
**教训追加（第 6 条）**：探针污染的 trirv-tcc 二进制再次致假崩盘（binint 3/31）——任何 `git checkout` 源后**必须 rm trirv-tcc 重链**。

## B1 最后一跳收敛（2026-12-31 05:37，#ifdef __SEED_PROBE__ 隔离法）
**方法论升级**：探针包 `#ifdef __SEED_PROBE__`，host 二进制零探针（/tmp/trirv-tcc-clean），仅编 seed 时 `-D`——彻底解决"探针在 host 编译 seed 自身时触发"污染。`run_all_tests.py` 加 `_check_tcc_fresh()`：源比 trirv-tcc 新即自动重链（教训#6 根治）。
**排除链（guest return 编码，全部 ≤阈值未触发）**：decl 顶层调用 ≤3 → type_decl 入口/post_type 前/后均 ≤12 → 参数链非环 → FUNC_OLD 未误判 → external_sym 未到 → gen_function 入口未到。
**精确结论**：死在**首次 `decl(VT_CONST)`（`<command line>` 虚拟 TU）内部**，且**不在 type_decl**——即 **`parse_btype` 内部**（typedef/struct/enum 的类型解析：`tcc_predefs` 的内建 typedef 如 `__SIZE_TYPE__`/`__PTRDIFF_TYPE__` 等 + `-D` 宏展开后的声明）。`parse_btype` 对 **`__TRIRV_HOST_C__`/`__TRIRV_NO_BINARY_INT__` 等方言宏的 `-D` 值解析**（`tok_alloc_const`/`define_find`）或在 **typedef 符号查找**（`sym_find`→hash 表）死循环——**与 profile 热点 `malloc` 空闲链自环（cur=32）一致**：`sym_find` 遍历符号栈 `sym->prev` 链成环。
**下轮首查**：parse_btype 内 `sym_find`/`table_ident` 的符号栈遍历（`while (s) { s = s->prev; }`），用 `#ifdef __SEED_PROBE__` return 编码二分 parse_btype 各分支（typedef/struct/union/enum）。

## H2 根因修复落地（2026-12-31 07:55，按裁决执行）
**D4 取证终局**：`(bin_uw)-8` 常量折叠 = `(2^64−8)%3^40=0x57474badd6e017d7`（你的计算正确，我的 `(3^40−x)%2^63` 得 16/0 对不上实测 22/14）。**触发点=gen_cast 常量分支 `sbt=VT_INT dbt=VT_LLONG|VT_UNSIGNED c.i=-8`**（host 侧 [GC] 实证）：host int64 补码（2^64 域）直接泄漏进 40-trit word。运行期 cast 走三补码正确，仅常量折叠错（r2/r3/r4 三形态）。
**三处修复（均验证）**：
1. `tccgen.c gen_cast`：有符号 int 源→无符号 llong 目标，`c.i<0` 时 `+3^40`（拆 `0xa8b8b452291fe820ULL+1` 避超域字面量）→ s1r 四形态全 `3^40−8` ✓
2. `tri-gen.c HOST_C &|^/~`：操作数 `__bin_from_native(·,32)` 归一（负 int 三补码→mod 2^32 raw），helper n=32 → C1-C7 全对（-1&15=15、22&-8=16、flags&~7=120、~0==-1、-1|0=-1、-8^-1=7、u>0=1）
3. `tri-gen.c HOST_C 移位`：被移位数 from_native(·,32)+n=32；sar 结果 `__bin_to_native(·,32)` 符号化 → C8 `-16>>2=-4` ✓
**libc 无责**：realloc 收缩+free 复用独立复现全对（rsz=4/rnext=0/c=rest+16）。
**残余（诚实）**：seed 编 we.c 仍 halted=0——free 自环（cur=32）位置迁移至 [590540,590596)，污染窗口 **125000–135000 步**，`realloc(202072, 32)` 收缩时 `osz=12`（块 size 已被外部写坏——**BSS 污染另有源，非 & 负数**）。H2 修复让 seed 走得更远（新 seed 628924B），但未根除。
**回归**：tri_tcc_e2e 0、binint 31/31、binary_char 12/12、B1.0 612/612、abi_e2e 0、tier0 0。

## 裁决 D2-D5 执行（2026-12-31 08:10）
**D2 C8 移位分流**：按 `vtop[-1].type.t` 分流——int→n=32、long→n=63；sar/shr 仅 signed 时 `__bin_to_native` 符号化（unsigned 保留 raw）。**常量折叠移位同步 HOST_C 二进制分支**（`0x80000000u>>1` 三值残留实证）。验证 `-16>>2=-4`、`0x80000000u>>1=0x40000000` ✓
**D3 `~` 类型分流**：int→n=32、long→n=63；`&|^` 按较宽操作数。验证 `0x100000007UL & ~7UL = 0x100000000` ✓、`(long)-8&22=16` ✓
**D4 gen_cast int64 隐患核查（只读）**：下游 6 处 c.i 符号判定——全部 `==0` 比较或显式 `(int64_t)`，`value64` 走 uint64 语义；无一处依赖 `c.i<0` 做语义分支。**结论：隐患不成立，无需额外修法**。
**D5 free 自环写点铁证（VM 写 watchpoint，TRV_WATCH 环境变量）**：
```
step=129031 pc=591684 ∈ realloc  [32]=19  ra=591544∈realloc
step=129035 pc=591700 ∈ realloc  [40]=0
step=129102 pc=590812 ∈ free     [32]=19  ra=591712∈realloc
step=129106 pc=590828 ∈ free     [40]=32   ← 自环节点
step=129112 pc=590856 ∈ free     [202072]=32 ← TRI_FREE_HEAD 被写
step=129999 pc=592016 ∈ realloc  [202072]=32
```
**链路**：realloc(p=垃圾≈48, n=32) 收缩 → `blk=p−2=32`、`rest=32+need` → `free(rest+2)` → 写 `[32]/[40]` 入链 → `*fh=32`。**libc 无责**（realloc(0,n)/收缩独立复现全对）。**最后一跳 = 某处传给 realloc 非法小指针（≈48）**——下轮从 realloc 入口外层 ra（x1 被内联覆盖，需 `TRV_WATCH` 扩展记录 caller 帧）反查调用者。
**12 用例全对**：C1-C8 + B1 `0x80000000u>>1=0x40000000`（我上轮探针期望值写错，已核）+ B2 `(u)-1&15=15` + B3 `(long)-8&22=16` + B4 `~7UL` 高位保留。
**九项回归全绿**：tri_tcc_e2e 0、abi_e2e 0、binint 31/31、binary_char 12/12、B1.0 612/612、tier0 0、L1 0、L2 0、W1.6 221/0。

## 审核补账（2026-12-31 08:30，@ f64ddeb）
**D3 代码证据**：`~` 按操作数类型分流 `w_ = (VT_LLONG) ? 63 : 32`（tri-gen.c:1705）——非无条件 n=32。实测 `0x100000007UL&~7UL=0x100000000` ✓、`0xFFFFFFFFFFFFUL&~7UL=0xFFFFFFFFFFF8` 高位保留 ✓。
**D4 代码证据**：移位 `sg_ = !(t1_&VT_UNSIGNED)`，仅 `sg_ && op!=SHL` 时 `__bin_to_native`（tri-gen.c:1569/1582）——unsigned 不符号化。实测 `(u)0x80000000u>>1=0x40000000` ✓、`(unsigned)(-1)&15=15` ✓。
**补测 long 移位**：`(long)-8>>2=-2` ✓、`(long)-16>>2=-4` ✓。**P8** `0x8000000000000000UL>>1=0`——2^63 字面量在 D5(a) bootstrap 63 位口径下 bit 63 恒 0（ADR-01 v2 显式登记的受限口径，记账不修）。
**D5 铁证（上轮已交付）**：TRV_WATCH 抓到 realloc(p≈48垃圾,32)收缩→blk=32→写[32]/[40]→`*fh=32`，libc 无责，最后一跳=realloc 调用者传非法小指针。
**九项回归账单 @ f64ddeb**：tri_tcc_e2e 0 / abi_e2e 0 / binint 31/31 / binary_char 12/12 / B1.0 612/612 / tier0 0 / L1 0 / L2 0 / **L3 rc=1**（master VM 75B 步耗尽 = seed 自编译死循环 = Tier1 已登记 4 FAIL 同一残余，非本轮回归）。

## D3 realloc 调用者铁证 + malloc(32)=16 根因链（2026-12-31 09:30）
**VM 侧拦截（TRV_REALLOC_CATCH=entry_pc，x10<0x1000 停机 dump 栈）**：
```
[RCATCH] step=2196 pc=tcc_free  p=16 size=0  ra=502260 → tri_link_driver+644
[RCATCH] step=169  pc=malloc    n=32         ra=591496 → tcc_mallocz+92 (← tcc_mallocz(32) ← tri_link_driver)
[RCATCH] step=81   pc=tcc_malloc n=32        ra=505288 → tcc_mallocz
```
**链路（源码级）**：`tri_link_driver`（tri-link.c:1805）→ `files = tcc_mallocz(32)` → `tcc_malloc(32)` → `default_reallocator(0,32)` → `realloc(NULL,32)` → `malloc(32)` → **返回 16**（非堆地址 16777216+）→ `tcc_free(files=16)` → `free(16)` → `blk=0` → 写 `[0]/[8]` 入链 → `TRI_FREE_HEAD` 污染 → 后续 realloc(202072,32) 收缩踩自环。
**决定性旁证**：VM `TRV_BRK_LOG` 日志 **brk syscall 0 次调用**——`malloc(32)` 未经 brk 直接返回 16；BSS `[16..48]` 启动时全零（非残留）。**根因在 libc.c malloc 内部**（`cur = (int*)brk(0)` 路径或 free list 读取——brk 未被调即返回，疑 `brk()` 包装 `TRI_SYS_RET((int)(e))` 在 HOST_C/符号链接下内联错位）。
**分 TU 验证**：tcc HOST_C + libc/musl/bin/port 纯原生（seed_split 630324B）**仍死**——排除 HOST_C 污染 libc 假设。
**停手（硬边界 6：不改 cc/）**。下轮：libc.c `malloc` 入口 `brk(0)` 调用点——为何 `brk` 未被调（内联/符号绑定/TRI_SYS_RET cast）。

## 真凶实锤：HOST 链接存根被 seed 当作 `__tri_syscall` 真实定义（2026-12-31 09:50）
**铁证链（全量 JAL 追踪 TRV_JAL_LOG，step 0–2250）**：
```
step=405 pc=590276 -> 593672 (brk 入口)   x10=0
step=436 pc=593792 -> 414220 (__tri_syscall) x10=6214   ← 跳到 414220 而非 blob(pc=20)！
step=468 pc=414344 -> 593796 (返回 brk)     x10=0        ← 返回 0
step=472 pc=593808 -> 590280               x10=0        ← brk(0)=0
```
ECALL 日志 0 次（blob 未执行）；`malloc 入口 TRI_FREE_HEAD=0`（E2 直读）；`mem[0]=4` 是 argc=4 启动字非 malloc 写穿（纠偏）。
**根因**：`tccelf.c:4230` 的 HOST 链接存根 `long __tri_syscall(...){return 0;}`（W1 轮 tcc-40 为 host 链接加的）——ONE_SOURCE 下被编入 tcc.c TU，**seed 自举时成为 symtab 中 st_shndx≠UNDEF 的真实定义** → `tri_patch_symbol` 的白名单（仅 idx<=0 生效）不命中 → `tri_sym_final`→414220 → JAL 跳到存根 → **所有 syscall 返回 0** → `brk(0)=0` → `malloc(32)=0+2×8=16` → `tcc_free(16)` → free 链污染 → realloc 收缩踩自环。
**修复**：存根 `#ifndef __TRIRV__`（host 编译保留，guest 自举排除）。
**验证**：JAL → 20（blob）✓、ECALL pc=48 num=6214 ✓、brk 推进真实堆 16777264→16783120 ✓、153 次 syscall；**原 free 自环死循环根除**（profile 热点不再 tight loop）。回归 6 项绿。
**新层（下一根因）**：184145 步后进 `tcc_basename` 死循环——`strchr(name,0)` 返回 `3^20=3486784401`（非指针）→ `while(p>name) --p` 无限。疑 HOST_C 下 musl `strchr` 内部位运算错位。

## 层 4 定案 + A2-A5 结清（2026-12-31 11:00，@ 84edc0e）
**A1 归属预验**：`pc=504636 ∈ tcc_basename [504512,504768)` +124（本体 ✓）；caller ra=504860 ∈ tcc_fileextension；首命中 step=190512。
**A1 40 步 VM decode 权威 trace（最小复现 tmp/bnm.c 32KB 同样死循环）**：
```
strchr 逐字节正确（'t'=116→'m'=109→NUL 返回 p）           ← strchr 无责
step=233 ADDI x11=1 → SLLI ×3^20 → LUI(73277) → ADDI(-686)+86  ← tri_load_imm_hw 4 段常量装载
step=243 ADD  x10 = x11 + x5  = -6847857127988401518        ← p + 装载值 = 越界垃圾
step=244 LBU [x10] = 0                                        ← p[-1] 读到 0 ≠ '/'
```
**根因**：`p[-1]` 的 `-1` 在 **HOST_C 下被 `tri_load_imm_hw` 装载为 40-trit 全域补码**（≈1.2e19），`p + (-1)` 走原生 ADD（**HOST_C 分流覆盖了 `&|^~<<>>`，未覆盖 `+`/`-`**）→ 地址越界 → `p[-1]=0` → `IS_DIRSEP` 恒假 → `--p` 无限。**不是 musl strchr，不是 SLLI 本身**（用户预判正确：`3^20` 是 `tri_load_imm_hw` 的 20-trit 分段基数）。
**同类族**：HOST_C 下所有 `int` 负常量装载（`vpushi(-1)`/`c.i<0`）均为 40-trit 全域补码——需在 `tri_load_imm_hw`/`vpushi` 对 HOST_C `int` 类型按 `mod 2^32` 归一（或 `+/-` 也走 `__bin_*`）。
**A2 全库清查**：唯一 HOST 存根 = tccelf.c `__tri_syscall`（已 `#ifndef __TRIRV__`）；seed 符号表 `__tri_syscall=ABSENT` ✓（修复生效），`__tri_new/delete`、`brk/malloc/strchr/memset` 均为 cc/ 合法定义——无其他泄漏。
**A3 保留槽守卫**：`tri_reserved_syms[]` 优先直解 blob + 假定义告警。负向（含假定义）告警触发 ✓；正向零误报 ✓。
**A4 E4**：D2-1 `0xFFFFFFFFFFFFUL&~7UL==0xFFFFFFFFFFF8UL` 真（`%lx` 打 11 位是 guest printf 格式缺陷，值正确）；D2-2 `2^63` 字面量保留（9223372036854775808）、`>>1`=0 按 D5(a) mod 2^63 归零（非静默截 0）→ 挂 S2 诊断待办；D2-3 L3 归属 docs/P0-1-binary-c-model.md:114 + support_tiers.md:80。
**A5 纠偏**：brk 推进 +5.7KB（非 58KB）；`mem[0]=4` 是 argc 启动字；删 "guest_math.o extern 误判定义" 与 "IS_DIRSEP 位运算" 两条证伪推测。
**编码层澄清**：base-243 内存打包（8 tryte×8b=64b/8B 对齐）是软件/内存侧；2b/t 硬件线宽（10B=80-bit）是硬件侧——分属两层，ADR-01 v2 分栏。

## 层 4 根因修复（2026-12-31 11:10）—— seed 死循环四层全闭合
**根因精确到行（gen_opic 三值域折叠 `[F3]` 实拍）**：
```
[GI] v1 c.i=ffffffffffffffff t=1004(VT_LLONG)  v2 c.i=1   ← -1×sizeof(char) 双常量
[F3] A=3^40−1  B=1  P=0xa0f786393d9fea22  l1=-558778513335778815   ← P 错
```
`*` 折叠旧用 `na×nb`（int64 截断值）：`TRI_NATIVE_FROM(3^40−1)=−1` 是 `2^128−1` 符号扩展，`umod(3^40)` 得 `(2^128−1)%3^40=0xa0f786393d9fea22`（数学验证吻合）→ `p[-1]` 的 `-1×1` 折叠成垃圾 → `p+垃圾` 地址越界 → `p[-1]=0≠'/'` → `--p` 无限。
**修复**：`*` 用 `A×B`（128 位 raw 域）。**验证**：pi.c 四形态 `a=102 b=102 c=102 d=-1` 全对（`p[-1]`/`*(p-1)`/`*(p+-1)`/ptrdiff）。
**决定性验收**：seed 编 we.c（单 TU）**`exit=1 halted=1`——死循环根除**，guest 编译器正确报 `implicit declaration of 'write'` + `unresolved reference`（**编译器完整工作，非死循环**）。
**四层根因链闭合**：①gen_cast 常量折叠泄漏（+3^40）→ ②HOST_C 位运算/移位/~/负数（from_native n=32 按类型）→ ③`__tri_syscall` HOST 存根遮蔽 blob（#ifndef __TRIRV__）→ ④gen_opic 乘法折叠 int64 截断（A×B）。
**回归八项绿**：tri_tcc_e2e 0 / abi_e2e 0 / binint 31/31 / binary_char 12/12 / B1.0 612/612 / tier0 0 / L1 0 / L2 0。
**层 5（新，性能非死循环）**：多 TU（we.c+运行库） halted=0——profile 热点 `bin_bitop`（64 次逐位循环，top 簇仅 171 采样=分散），是 HOST_C 海量 `&` 调 `__bin_*` 的性能问题。下轮：`bin_bitop` 32 位路径 word 级化或 HOST_C `&` 常量掩码走 `tri_canon`/除法取模快路径。

## 13 参数排查结清（2026-12-31 11:35，@ 256b242，只读实测）
**前提纠偏**：上轮报告**未主张** `53.5M steps/s`、nibble LUT、`x|y≤min`、`mul*=16`（审核侧推演，我文档 grep=0）。
| # | 核实结果 |
|---|---|
| 1 | L3 的 1402s 是 **VM banner 纯步进时间**（非套件墙钟），53.46 MIPS 真实；**多 TU h42.c 当前实测 31.12 MIPS**（10M 步 0.3213s）——HOST_C 分流后吞吐降 42% |
| 2 | **纠正**：`bin_bitop` 是 `for (i = 0; i < n; i++)`（按 n 非 64）——上轮“64 次循环”错，n=32 走 32 次 |
| 3 | **决定性**：前 20M 步 JAL 总 2,571,884，**`bin_bitop` 1,462,244（56.9%）**、`memset` 19.9%、`bin_mod` 8.7%、`__bin_from_native` 3.4%。`__bin_and/or/xor` 薄包装被内联故 helper 直统计仅 1.7%（误导）；`bin_bitop` **确是主热点** |
| 4 | **纠正**：PC 直方图 1/4096 采样，50M 步总采样 12,208，`bin_bitop` 簇 1,298 = **10.6%**（显著，非“分散”——上轮判定错） |
| 5 | 原文 `int w_ = ((vtop->type.t & VT_BTYPE) == VT_LLONG) ? 63 : 32;`（**1706 行**，非 1705） |
| 6 | `sizeof(long)=8`，`sizeof(sizeof(long))=8`（size_t 8 tryte）|
| 7 | `__bin_and(0xFFFFFFFF,1,32)=1` ✓ |
| 8 | nibble 路径不存在（未主张）|
| 9 | 单 TU we.c 前 200K 步 **brk 165 次：126 次 a0=0（查询）+ 139 次小粒推进**（16783088/16783120/16783152/16783176/16792520…每步 32 tryte）——**`tri_grow_top` 按 `need` 逐块推进，无池化**（libc 设计，非 bug；性能可池化但本轮不改 cc/）|
| 10 | 本轮八项=tri_tcc_e2e/abi_e2e/binint/binary_char/B1.0/tier0/L1/L2；**缺 L3（裁决“we.c 通前不跑”）与 W1.6**——非踢出，是跳过 |
| 11-13 | `x\|y≤min`/`2^63−1>bmax40`/nibble 未出现在我文档（grep=0）；`+58KB` 已纠偏为 +5.7KB（docs:355）|
**层 5 优化方向（数据定）**：`bin_bitop` 57% + `memset` 20% + `bin_mod` 8.7%。最有效：`bin_bitop` n=32 路径用 native 位运算替代逐位循环（`a & b` 的三值本征不适用——需 `(a%2)&(b%2)` 改为查表或除法取模快路径），或 HOST_C `&` 常量掩码在编译期折叠。

## 层 5 任务分解 + 外推 + 验收（2026-12-31 11:50，@ 822e8d9）
**拓扑扫描结论**：三值 AND/OR 对 raw **不可用**——raw 值三进制表示含 trit 2（`5=12₃`、`3=10₃`，逐 trit min(12₃,10₃)=10₃=**3** ≠ 二进制 `5&3=1`；平衡三进制 (+1,-1,-1) 与 (0,+1,0) 逐 trit min 得 (0,-1,-1)=**-4** 也 ≠1），必须 LUT。
**多路径推演**：A 3 位 LUT（8×8 纯二进制真值表，11 次/32 位）✓ 选 | B 原生三值 ✗ 语义错 | C __int128 中间 ✗ 回绕风险。
**T1 落地**：`bin_bitop` LUT 化（程序生成三表 + host 回读验证）。**B1.0 612/612**。吞吐 31.1→31.4 MIPS（几乎无感——bin_bitop 非吞吐瓶颈）。
**T4 外推实锤（层 5 真相）**：多 TU **不是死循环，只是慢**——h42.c 多 TU **234M 步 5.6s 正常终止**（exit=1 halted=1），memset 仅 101 次（正常）。guest 编译器**完整处理全部 TU**（h42→mem_bytes→port_rt→libc→syscall_shim 均编译成功），**正确到达链接阶段**。
**层 6（新，guest 链接正确性）**：链接期 `unresolved '__bin_cmps'`（bin.c 未链）→ 加 bin.c 后 **`unresolved 'ready'`**——`bin.c` 的 `static int ready`（bin_mod 内）被 guest 当 extern 符号（HOST_C/BinInt 下 `static` 语义缺陷）。
**验收标准（当时口径）**：T1 B1.0 612/612 ✓；T4 当时仅达「多 TU 正常终止 + 全 TU 编译成功 + 到达链接」。**审核纠偏**：T4 按标准（we.c 多 TU exit=0 halted=1 且产物输出正确）降 ◐；**T4 最终 ✅ 见下方「层 6 根因定案」节**（we.c 多 TU exit=0 halted=1，产物 41,774 B，运行 exit=0 输出 STDOUT-OK/STDERR-OK @ 主仓库 4c0b979）。
**外推（层 6 下轮）**：guest 编译 `static` 变量在 HOST_C TU 的符号导出——`bin.c` 自身是 `__TRIRV_NO_BINARY_INT__`（第 1 行）但 guest 编译它时 `tri_host_c_mode` 由 `-D__TRIRV_HOST_C__` 决定（guest 未传→0）；`static int ready` 应是 local 符号，被 unresolved 说明 **guest 的 symtab 对 static 处理错**或 **`ready` 名被别处 extern 引用**（libc.c 有 `static int ready`? grep 核）。

## 层 6 定案（2026-12-31 11:50）：guest 编译 static 变量 unresolved
**复现**：st2.c（`static int my_ready_v2`）guest 编译 → `unresolved 'my_ready_v2'`（st.c 改名后仍现，非同名冲突）；h42.c（无 static）→ 报 bin.c 的 `ready`。host tri-tcc 对照正确。
**结论**：guest 自举对**任何 TU 的 `static` 变量**符号定义登记缺失——`static int x` 的 `sym_push`/`set_global_sym` 在 HOST_C 分流下被跳过或 `tri_sym_defined` 对 VT_STATIC 判 0 → 链接期 `tri_patch_symbol` 按名找不到定义。
**下轮首查**：`gen_cast`/`sym_push` 对 `VT_STATIC` 的 `r` 字段（VT_SYM|VT_LVAL）在 HOST_C 下是否被 `__bin_*` 分流改写；对照 host 编译 st.c 的 symtab（`readelf`/`nm` 不可用——用 A1SYM dump `my_ready_v2` 是否出现）。

## 层 6 根因定案（2026-12-31 12:40，@ f0ce34c 之后）：guest 全局变量定义全丢 + `.data` 初值全零
**两个独立根因（同一现象链）**：

### 根因 6a：`NODATA_WANTED` 依赖 32 位符号位（tccgen.c:77）
- 原：`#define NODATA_WANTED (nocode_wanted > 0)`，`DATA_ONLY_WANTED = 0x80000000`。
- host int32：`0x80000000` 为负 → `>0` 假 → 数据模式正常。
- **guest 原生 int（非 32 位补码）：`0x80000000 = 2147483648` 为正** → `NODATA_WANTED` 真 →
  `put_extern_sym` 早退 → `put_extern_sym2` 从未调用 → **所有全局变量定义被丢弃**
  （`[PEF] s_bss nocode=2147483648 NODATA=1` 探针实锤；host 同字段 `NODATA=0` 正常进 `[PEX] bind=0 info=1 sh_num=4`）。
- 修复：`#define NODATA_WANTED (nocode_wanted != 0 && !(nocode_wanted & DATA_ONLY_WANTED))`
  （与 int32 下 `> 0` 真值等价：仅当存在 DATA_ONLY 以外的位才算 NODATA）。
- 附：`IS_BSS`（tccelf.c:704）对 `ndx==SHN_UNDEF(0)` 解引用 `sections[0]==NULL` 是真 UB，
  已加 `ndx > 0` 守卫（独立防御修复；实测非本层根因）。

### 根因 6b：`tri_u128_udivmod` 快速路径 `tri_u128_make(hi,lo)` 参数写反（tri-wide.h:184）
- `*rem = tri_u128_make(a.lo % b.lo, 0)`：余数放进 `hi`、`lo=0` → `tri_u128_to_u64` 恒得 0
  → `tri_write_word45` 写 `.data` 全零 → `int g_init = 1` 初值丢（产物 exit=6 而非 7）。
- 修复：`*rem = tri_u128_make(0, a.lo % b.lo)`。仅 guest struct 分支（`__TRIRV__`）命中；
  host `__int128` 分支不受影响（`.data` 对照 01 vs 00 实锤）。

### 验收（seed = `tmp/seed_l6c.trv`，host trirv-tcc 重编后）
| 项 | 结果 |
|---|---|
| a–e 五项矩阵（多 TU + 运行库 `cc/bin.c cc/mem_bytes.c cpp/c/port/port_rt.c cc/libc.c cc/musl.c cpp/c/port_tcc/syscall_shim.c`） | 全部编译 `exit=0 halted=1`（989–991M 步，23.1–23.4s）；产物全部 `exit=7`（修前 b/d=6） |
| guest `.o` 符号表（m_c2.c） | `OBJECT LOCAL DEFAULT 5 s_bss`（与 host 一致；修前 `OBJECT GLOBAL UND`） |
| h42.c 多 TU | `exit=0 halted=1`，989,414,919 步 / 23.6s，产物 41,712 B，运行 `exit=42` |
| **we.c 多 TU（T4 真验收）** | `exit=0 halted=1`，991,115,045 步 / 23.6s，产物 41,774 B，运行 `exit=0`，输出 `STDOUT-OK`/`STDERR-OK` |

### 本轮探针发现（工具事实）
- guest 内 `getenv` 不工作（envp 未接线）→ 探针必须无条件（按符号名前缀过滤）。
- guest `fprintf` 不支持 `%p`（打印字面 `%p` 并致后续参数错位）→ 一律 `%lld/%d/%s`。
- `put_extern_sym2` 在 `tccgen.c:595`、`put_extern_sym` 在 `tccgen.c:665`（不在 tccelf.c）；
  LOCAL 符号走 `put_elf_sym` 直写，不经 `set_elf_sym`。
- 流水线路径：`decl_initializer_alloc` join → `decl` → `put_extern_sym` → `put_extern_sym2` → `put_elf_sym`。


## 挂账结清（2026-12-31 12:55，@ 4c0b979 后）：gen_opic 同段 +/−/%/一元负 + E4 + `__bin_cmps` 来源
**实测（host trirv-tcc + VM 运行）**：
- `-1-1 == -2` ✓、`-5+3 == -2` ✓、`-7/2 == -3` ✓、`-7%2 == -1` ✓、`1*2 == 2` ✓、`-1*2 == -2` ✓
- **新发现真 bug**：`-(-5)` 折叠成 `-558778513335778809`（`-(-2)` → `-558778513335778812`），三负 `-(-(-7))=-7` 正常。
  **根因**（`tri_u128_sub` 下溢）：trivalent raw 域折叠 `case '-'` 用 `tri_u128_sub(A,B)`；当 `A<B` 时 128 位下溢加 `2^128`，而 `2^128 mod 3^40 = 0xa0f786393d9fea23 ≠ 0` →
  `umod(...,3^40)` 泄漏（`-(-5)` = `0−(3^40−5)`：`2^128−(3^40−5)` mod 3^40 = 0xa0f786393d9fea28 → `TRI_TO_NATIVE` 得 −558778513335778809，数学吻合）。
  **修复**：`A<B` 时按 raw 域模减 `A + 3^40 − B`（tccgen.c `case '+':case '-':case '*'`）。
  **注**：`tri_fold_raw` 旧实现经核**正确**（`2^128+v+3^40 mod 2^128 = 3^40+v`，128 位回绕抵消）；排查中曾误改又还原，最终 diff 仅 `-` 修复。
- **验证**：host 二进制模式（`TRV_BINARY_INT=1`）gop 11 项全过 exit=0；un.c `p6=5 p6b=-5 p6c=-5 p6d=2 p6e=-7`；un2 `a=10 b=-15 c=5 d=3 e=-2`（`f=1LL<<40` 经 `printf %lld` 显示 0 为 guest printf 格式限制）；host 原生模式 un.c 同值。
- **guest 验证**：seed_l6d 编 `gop.c`（11 项）→ 产物 `exit=11` = 前 10 项全过、仅 `long long l1 = -1LL - 1` 失败（**已有登记**：`cc/bin.c` 头注释「guest 自举 _BinInt(64)/long long 位型语义为已知受损项」）；去掉 l1 项 `gop_nol1.c` → 产物 `exit=0` ✓。
- **已知差异（不改，登记）**：TriRV 原生（非 binary profile）模式 `unsigned int u1 = 0u - 1u` 常量折叠按 uint64 回绕（`0-(1)` = 2^64−1）→ `.data` 存成 `(2^64−1) mod 3^40` garbage，运行时为 3^40−1（`-1`）；属 §1.3「LP32 折叠仍 uint64」既有拍板近似。二进制模式正确（`tri_binint_fold` n=32 截断 → 4294967295，gop exit=0）。若加「无符号结果 ≥2^63 回退」守卫会在常量初始化器报 `initializer element is not constant`（已实测），故不采用。
- **`__bin_cmps` 来源**：guest 语义下用户 TU 以 `__TRIRV_BINARY__`（默认 BinInt）编译，`&|^` 与比较发射 `__bin_*` helper（libc.c `flags & x` → `__bin_and`；`<` 等 → `__bin_cmps`）→ 链接必须含 `cc/bin.c`。与 `HOST_C` 无关（HOST_C 只影响目标编译器自身 TU 的位运算分流；guest 编译用户程序时 `tri_host_c_mode=0`）。实证：h42+libc 无 bin.c → `unresolved '__bin_cmps'`；加 bin.c → 通过。
- **E4 三项**（前轮已记 docs:354）：D2-1 布尔断言真（值对，`%lx` 打 11 位是 guest printf 格式缺陷）；D2-2 `2^63` 字面量保留 + `>>1` 归零挂 S2 诊断；D2-3 L3 归属文档已写。本轮无新增改动。

## 层 6 验收 + L3/Tier1 复测（2026-12-31 13:25）
**八项回归 @ e685d5f（子模块 c95679aa）**：tri_tcc_e2e rc=0 / abi_e2e rc=0 / binint 31/31（XFAIL 0）/ binary_char 12/12 / B1.0 612/612 / tier0 rc=0 / L1 rc=0 / L2 rc=0。
**L3 rc=1 = 基线同败（非回归）**：
- 本次：`步数=75000000000 时间=1485.8546s 吞吐=50.48 MIPS exit=0 halted=0 pc=516776`（FAIL [master] master VM 运行失败 rc=124）。
- 基线 `tmp/l3.log`（08:34）：`步数=75000000000 时间=1402.8395s 吞吐=53.46 MIPS exit=0 halted=0 pc=516776` —— **同 pc、同 75B 步耗尽、同 halted=0**；docs:313 @f64ddeb 已记 L3 rc=1（master 75B 步耗尽）。吞吐 53.46→50.48（-5.6%）为宿主机波动（VM 二进制与 master 产物均由 trirv_cc/cc 编出，不受本轮 tinycc 改动影响）。失败阶段语义：`stage_instr.trv`（stage1 编译器编译 `cc/cc.c` → stage2，`-m 75B`）在 pc=516776 耗尽（`tele.json`: steps=75000000000 halted=0）。
**Tier1 首测 @ e685d5f**：303 套 PASS 299 / FAIL 4（W1.6、arena_unit、w53_hir、T6b）。
- **W1.6 失败根因 = cc/bin.c 层 5 LUT 有意改输入** → golden 输入源 sha 变了（`cdf60df8b8026680` vs `6b51179ea8e88d66`）。按协议 `TRV_GOLDEN_RECORD=1` 重冻 `tests/golden/hir_general_c_sha.json`（108/108 匹配），复验 W1.6 **221 PASS / 0 FAIL**；提交 26016e2。
- **Tier1 复测 @ 26016e2**：303 套 **PASS 300 / FAIL 3**（arena_unit、w53_hir、T6b）。
- 余 3 项定性（均非本轮改动面）：
  * **arena_unit**：列 2 `trirv_cc`（本轮未改）与列 3 tri-tcc 在 t10 poison 同败（exit=14，`PASS t10 poison...` vs `FAIL t10...`），20 PASS / 4 FAIL → 非 tinycc 差异所致；
  * **w53_hir**：纯 cpp HIR golden 37/348 不一致（本轮未改 cpp/）→ 既有；
  * **T6b**：手动复现（探针 flags，`TRV_BINARY_INT=1`）guest tcc 编 one.c → `error: bad preprocessor expression: #if 199901 >= 201112`（guest tcc 自身以 BinInt32 编译，预处理器常量比较未支持 BinInt）→ 既有阻塞类（docs:114 已列 T6b）。
**Z1 收敛**：Tier1 299/4（@f0ce34c）→ **300/3（@26016e2）**；L3 基线同败未变。三线推送见提交记录（tinycc 子模块沿历史做法仅本地提交，不单独推送）。
