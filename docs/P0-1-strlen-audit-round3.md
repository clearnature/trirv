# A1 审计报告：seed guest strlen 调用返回垃圾（OOM 根因链）
2026-12-30，tcc-40，tree-fb5ac78191bd0470

## 结论
host 链接层的"strlen 符号绑定错误"假设**证伪**；缺陷收窄为：
**tccpp.c cstr_cat → strlen 调用点在 binary_int 方言下的调用序列/参数传递
（a2=len=-1 或返回值读取）产生垃圾**，与 B1（_BinInt 窄化/参数族 8 例）、
B2（_BitInt(4) 窄化 -4≠-7）、fcvt_roundtrip（binary_int 下 long double
常量 rodata 编码成 ±2.33×3^628）同属"binary_int 方言下 _BinInt(32) 字语义"
根因族，建议统一立项（binary_int 语义域审计），非零敲碎打可修。

## 证据链（全部实测）
1. host 链接层证伪：26040 条文本补丁全量 dump——0 非 4 对齐、0 真 2 槽重叠
   （kind 区分 JAL_SLOT=1 槽 / LUI_ABS=2 槽）、44 个 strlen 补丁 tgt 一致
   =709288（strlen 唯一定义，port_rt.c，by-name 解析 elf_idx=0→idx=2994）。
2. guest 反汇编：cstr_cat 调用点 JAL（imm=174642）→ 恰好 strlen@710124 ✓；
   strlen prolog（SW/SW/ADDI x8,x2+56/ADDI x2,x2+40）✓。
3. 运行时：strlen 入口可达（SLENDBG 标记×5）；cstr_cat 内
   `len = strlen(str)+1+(-1)` = -1379913776，而紧随其后的
   `strlen(str)` 重调用 = 18 正确、str[18]=0 完好——
   同一函数同一指针两次调用结果不同 ⇒ 该调用点的调用序列（参数 a0/a2
   寄存器约定）在 binary_int 下被破坏，strlen 本体无恙。
4. 旁证：libtcc.c strlen 探针（"/usr"→4）正确 = 同一 strlen 符号在另一
   调用点正确。→ 调用点相关，与符号绑定无关。

## 复现
TRV_BINARY_INT=1 trirv-tcc（seed 同 flags）编译任意含 cstr_cat 的程序
（即 build_selfhost.sh --seed），运行至 tcc_set_output_type 即 OOM
（malloc n=1793657727 / need=224207218 字）。

## 建议下一步
guest 反汇编 tcc_split_path 完整函数体（本次已证实 JAL/参数 LW 指令无误，
需继续追 a2=-1 常量装载与其后的寄存器存活），或以 binary_int 语义域
（_BinInt(32) 常量装载/参数传递/窄化）统一审计。

## 追加实证（2026-12-30 二轮，A1_DUMP 全补丁 dump）
cstr_cat 体 [11300,11800] 补丁序列（binary_int 编译，seed40）：
```
11308 __bin_canon   11324 tcc_realloc
11472 __bin_cmps    11500 strlen     ← 仅 debug 块的 sl2 调用有补丁
11512 __bin_add     11524 __bin_canon
11536 __bin_add     11548 __bin_canon
11572 __bin_add     11584 __bin_canon
11612 __bin_cmps    11636 cstr_realloc
11672 __bin_to_native  11704 __bin_mul
11716 __bin_canon   11732 memmove
```
**11424（cstr_cat 起）至 11472 之间零补丁**：源码第一处
`len = strlen(str)+1+len` 的 strlen 调用被发射为 **间接 JALR（无地址
装载、无补丁）**——gcall_or_jmp 走了 `vtop->r < VT_CONST` 寄存器路径，
而该寄存器的地址装载（tri_lui_load → LUI_ABS 补丁）缺失 → JALR 跳
残留寄存器 → strlen"返回"垃圾 → cstr.size 污染 → 1.79GB 野 malloc。
（debug 块的 sl2=11500 调用点有正常 strlen 补丁，故二次调用正确。）

## 修复方向（P0-1 接力者）
tri-gen gcall_or_jmp：binary_int 下 BinInt 混合表达式的函数调用被归入
寄存器间接路径且地址装载补丁缺失。需审计 gexpr/gen_binop 对调用结果
操作数的 gv 路径，或 gcall_or_jmp 对 `vtop->r < VT_CONST && VT_SYM`
的组合补挂 LUI_ABS 补丁。最小复现：binary_int 下
`int len = strlen("abc") + 1 + len_param;` 形态。

## 三轮实证（2026-12-30，SLEN 指针追踪）
guest 启动期 5 次 strlen 调用的指针（低 32 位）：
```
67042848 (=4×16760712)  head=[11,10,11,4] ← 三值 word 字节，非 ASCII
27518                   head=[4,11,11,11]
67042848 (=4×16760712)
67042816 (=4×16760704)  ← 与前者差 8 = 1 word
16777232 (=heap_base+16) head=[4,11,11,11] ← 唯一正确（tcc_lib_path strdup）
```
- **坏指针 = 4×(tryte 地址 16760712/16760704)**：某处把 word 指针/索引按
  ×4（tryte 换算）二次展开，或 char 指针步长（binary_c char=2 tryte）
  被双重应用 → 指针越出 16MiB 内存 → 读三值 word 字节 → strlen 永不见
  NUL → 返回垃圾 → cstr.size 污染 → 1.79GB 野 malloc（OOM）。
- 坏调用发生在 tcc_set_lib_path **之前**（启动更早期），非 cstr_cat 链路。
- head=[11,10,11,4]/[4,11,11,11] = 三值 word 的 tryte 字节——被当字符串
  遍历的是 word 序列化数据，进一步佐证指针语义错位。

## 最终定性
seed（guest self-host 编译器）的 C 运行时（port_rt.c/mem_bytes.c/libc.c
与 binary_c char/指针模型的桥接）存在 **指针模型不匹配**：45 时代遗留的
1-tryte-char 假设（或 word/tryte 换算缺口）在 binary_c（char=2 tryte）
下全部字符串/指针操作踩错。旧 seed 产物 OOM 逐字节同现象 = 预存在，
非 40-trit 迁移回归。**修复需 port_rt.c 全套字符串函数按 binary_c
char 模型（2-tryte stride）重写或改链 bchar_libc.c 系**——独立
P0 立项工作量，非最小补丁。

## 实施轮记录（2026-12-30，lead 授权实施；结果=熔断回退）
- 试错：tri_canon64 位型直存（tri_binint_store_bits，4 创建点）——
  and8/not8 转正（XPASS）但 sub32 引入新失败 → 净效果不平衡 → 回退。
- 定性：_BinInt 词值存在**两套冲突口径**——
  (a) 编译器存储：三值补码 MOD+v（load() 对负 c.i 加 MOD 物化）；
  (b) bin.c __bin_* 运行时契约：word = 二进制位型（word ≡ 值 mod 2^n；
      MOD mod 2^n = 33(=3^40 mod 256 之类) ≠ 0 → 两套口径数值不同）。
  完整修复 = 编译器全部 BinInt 常量创建点（binint_cast、gen_binop
  native-left、tri_binint_fold 结果、静态 init 等 ≥5 处）统一翻转为
  位型口径 + 运行时 helper 全量差分（bin_runtime 576 项当前因 n=64
  常量编译拒收而 0 覆盖）——属 binary_int 语义域立项工作量。
- 熔断态：tccgen.c 已回退 tri_canon64 原口径；bin.c TEMP-DBG 已清除；
  稳定回归 tri_tcc_e2e 376/0、tcc_abi_e2e 28/0、binint_dialect 31/31 ✓。
