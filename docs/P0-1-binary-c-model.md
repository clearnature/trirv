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
