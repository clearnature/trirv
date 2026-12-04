# P2 strict 主路线覆盖率快照（2026-12-04）

## 1. 契约

`trirv_cc` 的 C 后端是主路线，且**默认 strict**：

- 未设置 `TRV_CC_STRICT`：C 后端拒绝源码时直接抛错，不回退 Python；
- `TRV_CC_STRICT=0`：显式允许回退 Python（仅调试/覆盖率对照；回退原因写
  stderr 一次并记 `TRV_CC_LOG`）；
- `TRV_CC=py`：强制 Python 参考实现（差分/对照）；
- `TRV_CC=strict` 仍等价 strict。

`tests/run_all_tests.py` 默认设置 `TRV_CC_STRICT=1`；`--no-strict` 现在
显式写 `TRV_CC_STRICT=0`。`tests/trirv_tdd_contract.py` §5.2 锁定三种
状态：未设置→抛错、`=0`→回退、`=1`→抛错。

## 2. 全量门禁（strict）

2026-12-04 实测，`TRV_CC_LOG=<path> python3 tests/run_all_tests.py --jobs 4`：

| 指标 | 值 |
|---|---|
| 套件 | **152/152 PASS**，0 FAIL / 0 XFAIL / 0 TIMEOUT |
| 墙钟 | 80.1s（热缓存） |
| 后端编译调用 | 1025 |
| 走 C 后端 | 1011 |
| 走 Python | 14 |

14 次 Python 全部是**显式负例/注入失败**，不是 strict 下的静默回退：

- 3 次 `boom(注入的失败)`：TDD §5.2 回退机制测试；
- 11 次 `TRV_CC_STRICT=0` 的诚实拒绝契约（负移位、超大移位、
  `__tint` 非法运算/混型）。

即 strict 全绿用例中没有任何一次靠 Python 兜底。

## 3. 覆盖域

strict 门禁覆盖：C e2e 16 套、cc 双编译器回审 43 项、Type ADT 单元/
声明/AST/布局模糊、L3 stage1 自编译、guest ABI 11 项、c-testsuite
196 PASS + 24 分类、tri-tcc ABI/VLA/_BitInt/ELF、cpp strict oracle
L1–L5、musl/busybox、VM/ISA/浮点/模糊差分。完整注册表见
`tests/run_all_tests.py`。

## 4. 复现

```bash
python3 tests/trirv_tdd_contract.py                 # 默认 strict 契约
env -u TRV_CC_STRICT python3 tests/trirv_cc_e2e.py  # 默认模式 e2e
python3 tests/run_all_tests.py --jobs 4             # 152 套 strict 门禁
TRV_CC_LOG=$PWD/tmp/p2_cc_coverage.log \
  python3 tests/run_all_tests.py --jobs 4           # 覆盖率日志
```
