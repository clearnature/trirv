# 移交：mul45_mod_fast——45-trit MUL 无卷积快速取模（2026-12-29）

来源：FPGA 字宽调研会话（TernixOS/fpga 线）实测产出，交由 trirv 会话评审后移植进
`vm/vm.c`（本仓只读约束下由 trirv 项目智能体执行）。原型与全部原始数据在
`/data/trit/tmp/bench_wordwidth/`（`mul45_fast.c` / `bw_bench.c` / `RESULTS.md`）。

## 1. 动机（跨平台实测，clang 23 对齐，E5 x86-64 / M2 arm64）

- 现行 `mul90_lo`（9-tryte 三进制卷积）实测 **67 ns/op**（E5，含 <2^32 快路径的热缓存口径）。
- 替代算法 `mul45_mod_fast` 原型实测 **15.2 ns/op** —— **4.4×**（M2 预估 ≥2×，待 arm64 实测）。
- 正确性：与卷积实现 **200,000 随机满值域向量逐位全等**（双向 oracle 互验，acc 指纹一致）。
- **M2 arm64 实测（2026-12-28，SSH 验证平台 zesheng@192.168.99.120，Apple clang 21）**：卷积 **79.7 ns/op → 快速取模 8.17 ns/op = 9.8×**（C128=963cbf6b13b4eabf66 跨平台一致；互验 200000 PASS）——交接时「M2 预估 ≥2×，待 arm64 实测」**已实测闭环，实际 9.8× 远超预估**；E5 侧 4.4×（67→15.2 ns）。

- 宏观：CVM fib 纯执行 25.8 MIPS；matmul（每步 2 次卷积 MUL）1.38 MIPS——MUL 是 matmul 类负载的第一热点。

## 2. 算法

```c
/* 4 乘产 143 位积（a,b < 3^45），再对 3^45 取模：
 *   p = hi·2^128 + lo；p mod M = ((hi·c128) mod M + lo mod M) mod M
 *   c128 = 2^128 mod 3^45（初始化算一次：c96 = (1<<96)%M; c = c96; c = (c<<16)%M ×2）
 * 关键不溢出保证：hi < 2^15（3^90 < 2^142.7），hi·c128 < 2^15·2^71.3 = 2^86.3 ✓ */
static u128 C128;                            /* 2^128 mod 3^45，init 算 */
static inline u128 mulmod45_fast(u128 a, u128 b) {
    u64 a0=(u64)a, a1=(u64)(a>>64), b0=(u64)b, b1=(u64)(b>>64);
    u128 ll = (u128)a0*b0;
    u128 lh = (u128)a0*b1 + (u128)a1*b0;     /* < 2^72.4 */
    u128 hh = (u128)a1*b1;                   /* < 2^14.6 */
    u128 mid = (ll>>64) + (u64)lh;
    u128 lo = ((u128)(u64)mid << 64) | (u64)ll;
    u128 hi = (lh>>64) + hh + (mid>>64);     /* < 2^15 ✓ */
    u128 t  = (hi * C128) % MOD45;           /* < M；hi·C128 < 2^87 ✓ */
    u128 r  = (t + lo % MOD45) % MOD45;
    return r;
}
```

- `MOD45 = 3^45 = 0xA0·2^64 + 0x275B16E14B63CBE3`（十进制 2954312706550833698643）。
- `C128 = 0x963CBF6B13B4EABF66`（2^128 mod 3^45，已实测核对）。
- 每次调用：4 次 64×64→128 乘 + 2 次 `__umodti3` + 1 次 128×64 乘 + 少量加减。
- ⚠ 若想彻底消灭 `__umodti3`（连库调用都不要），可再换 G-M 3-limb Barrett
  （μ = floor(2^216/M) 三 limb，约 12-15 乘，预计 10-15 ns）——原型未做，属可选深化。

## 3. 语义边界（移植前必读）

- 本函数是 **`(a·b) mod 3^45`（无符号域）**。`OP_MUL` 语义 = 打包原样相乘取低 45 trit，
  数学上恒等于 `(a·b) mod 3^45`（a,b 取 mod 3^45 的规范值）——与本函数一致 ✓。
- `MULH/MULHSU/MULHU` **不适用**（需要 143 位积的高半，本函数只给低半）——高半仍走
  `mulh_hi` 现行路径。
- `TRIRV_ARITHFAST` 的双侧 <2^32 快路径**保留在本函数之前**（快路径命中时无需展开）。
- 契约测试：移植后必须过 tdd_contract(83) + mdiff 抽样（含 3^45 边界）+ 与 Python VM 差分。

## 4. 已验证清单（原型实测）

| 项 | 结果 |
|---|---|
| 200000 随机满值域向量 vs 卷积互验 | PASS（逐位全等） |
| 63 位顶值边界随机对拍（bw_bench mulmod40_barrett 同法） | PASS |
| E5 性能 | 15.2 ns/op（卷积 67 ns，4.4×） |
| 已修陷阱记录 | u128 移位 128 UB、timespec 跨秒负差、DCE 假计时（acc 未泄底） |

## 5. 顺带实测（同批，供 CVM 加固路线参考）

- `divmod243` u128 拆步法（hi≤160 消真除法）1.54 ns——现行译码路径已是最优形态。
- `u()` 已零除法 ✓；**`__udivti3`×58 + `__umodti3`×17** 的库调用点集中在
  `divmod_word`（OP_DIV/REM/DIVU/REMU）与溢出防御——DIV 密集负载才暴露，fib 类不经过。
- 预译码缓存：E5 +8%（121→131 MIPS 口径），M2 持平——收益有限非优先项。
- 完整数据：`/data/trit/tmp/bench_wordwidth/RESULTS.md`。
