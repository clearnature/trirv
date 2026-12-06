# c-testsuite single-exec 外部 C 语料报告（2026-12-04）

语料：`c-testsuite/c-testsuite` commit `5c7275656d751de0e68b2d340a95b5681858ed07`
（220 个 `tests/single-exec/*.c`；**2026-12-06 起**作为 gitlink 子模块 `third_party/c-testsuite` 入库，ADR-48——
此前放在不入库的 `tmp/c-testsuite/`，门禁缺语料时静默 SKIP）。

运行器：`tools/c99_corpus.py`（宿主 tri-tcc + `trirv_vm_fast`）。
- portable/no-libc 子集：瘦运行库 `trirv_bin.c + trirv_mem_bytes.c`；
- `needs-libc` / `needs-cpp` 子集：完整 guest 运行库（bin/guest_math/
  mem/port/musl/libc/syscall_shim）。

## 结果

```
PASS 196 | compile_fail 11 | run_fail 6 | stdout_diff 7  (220)
```

| 类别 | 数量 | 代表/归因 |
|---|---:|---|
| PASS | 196 | 89.1% |
| compile_fail | 11 | 00025 strlen、00075 条件 #error、00174 sin、00187 getc、00213/14/15/17 printf、00216 数组超 3^14、00218 位域拒绝、00220 wchar.h |
| run_fail | 6 | 00027/28/29/00102 = C 位运算/移位在三值目标上的**语义差异**（`1|4` 非 5、`1<<1` 非 2）；00040 超时；00104 exit=1 |
| stdout_diff | 7 | 00164/178/184/204/212 平台/格式化差异；00175/195 guest printf 暂不支持 `%f` |

`00207 VLA` 已从 honest_reject 移出并 PASS（tri-tcc VLA，含 goto 进入/
离开 VLA 作用域与 f1/f2/f3 全部 stdout 对齐）。

## 归因边界

1. **三值语义差异不是 bug**：TriRV C 方言的 `& | ^ << >>` 是逐 trit /
   ×3^k 语义（项目已拍板），二进制位运算测试不适用；这些用例保留为
   目标模型差异，不加入失败清单。
2. **语言面诚实拒绝**：位域、数组尺寸超出 `3^14` 直接编译报错，
   属于已登记能力边界；VLA 已于 2026-12-04 在 tri-tcc 支持。
3. **运行库缺口**：`sin`、`getc`、`wchar.h`、`%f` 格式化尚未接入完整
   guest libc；不是编译器前端崩溃。
4. **平台模型**：`__LLP64__` / 默认 char 符号性 / 格式串期望按宿主
   ABI 写死，需按 TriRV ABI 过滤。

## 复现

```sh
git submodule update --init third_party/c-testsuite
python3 tools/c99_corpus.py            # 默认 --corpus third_party/c-testsuite
# --strict 仅用于本地回归；目标模型差异需先用 skip list 过滤
```

本报告作为验收域 2（第三方 C99 语料）的**外部泛化证据**；七域签字仍
要求把上述 skip list/期望差异固化成数据表，并补 150–200 条无平台依赖
的筛选语料（当前实际执行 220，PASS 195）。
