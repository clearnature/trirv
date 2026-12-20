# 第三十六段推送记录（2026-12-20，X1-T2-b-0 模式 0 多基根修）

本段从 T2-b 只读盘点的远端头 `ec92ff4` 起，推 **1 笔**：T2-b-0（`cpp/c` 模式 0 生产端 + X1 防御 + 新红锁套件 +
文档同笔）；外加本回填笔（docs-only）。cc.c **20,409 行不变**（sha16 `0f9646be6a4f87db`；账本 227 不动）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `ec92ff4`（T2-b 只读盘点） |
| 代码终点 | `66d8a02`（`cpp/c` 18 个文件 + `tests/cpp_mode0_golden.py` + `tests/run_all_tests.py` + 五份文档） |
| 提交数 | 1 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| `66d8a02` | **fix: X1-T2-b-0 mode-0 multi-base root fix**：基子对象调整从「单个直接基下标 + 不调偏移的 `this_` 强转」改成**基路径**。sema：`sema_base_path`（声明序 DFS；二义 / 过深 E0）、`sema_note_upcast` 泛化到任意类指针源（`Node.up_path / up_n`，全零路径不注记）、九处注记点、`name_in_visible` / `sema_is_abstract` / 槽查找改全基 DFS。降级：`l_expr` 顶层上转包裹、接收者与隐式 this 成员走基路径（指针接收者首跳 `->`）、`new` 结果上转先落临时、`__dc_N` 经 `__owner` 回完整对象、附加虚表泛化到嵌套虚根。九面根修 + 类值切片 E0 止血；X1 只加防御（多基面仍未镜像）。红锁 `tests/cpp_mode0_golden.py` |

## 三、关键数字

- **新锁**：`cpp_mode0_golden` **143/0**——47 例 × 三面同值（VM / 宿主 clang++ / 宿主 clang 跑降级 C）+ X1 全部拒收钉
  + 止血例；对 HEAD 基线二进制 **67 FAIL**（红锁自证）。套数：fast 225 → **226**，全量 245 → **246**。
- **既有锁（全部不变）**：`cpp_ir_dual` **1178/0**（PIN 42/220/3856）；`hir_dual` 1141/0；`cpp_ir_gate_negative` 118/0
  XFAIL 1（`--red` 149/0、`--holes-red` 120/0）；`x1_preflight` 77 文件 513 函数全 IR、两轨不等 0；`routeb_golden` 20/0；
  `cpp_cport_sema` 77/0 / `lower` 77/0 / `e2e` 76/0 / ASAN 变异模糊 500 例 0 分歧 0 崩溃；`cpp_frontend_e2e` 267/0；
  `cpp_semantics_fuzz` 0 REAL_DIFF；`selfhost_build` PASS；`selfhost_l2_tcc` 77/53/0。
- **逐字节**：语料 130 文件的降级 C（含拒收文件的 rc / stderr）对 HEAD **逐字节相同**——全零路径不注记的纪律兑现。
- **堆**：pre-push 全量里的自举堆峰值 **23,188,977 = 46.1%**（cc.c 未动）。

## 四、过程实录

- **缺陷面从五扩到九**：盘点时登记的五面（`UPCAST-PTR` / `INDIRECT-UPCAST` / `MEMBER-OFFSET` / `THIS-CALL` /
  `PTR-PATH`）之外，红锁铺开与边界探针又核出四面，同批根修：`DEF-MB-DCAST-OWNER-01`（位 i>0 基指针 dynamic_cast 下行，
  helper 原样返回源指针）、`DEF-MB-DERIVED-VTBL-01`（派生自多基类的类不刷新嵌套位 1 子对象的虚表）、
  `DEF-MB-ABSTRACT-01`（位 i>0 基的非纯虚函数未被覆写，派生类被误判抽象类）；类值切片 `DEF-MB-SLICE-01` 只做 E0 止血。
  后两面是修前面时才走得到的：`THIS-CALL` 修完，同一份源码接着撞「抽象类」误判；`INDIRECT-UPCAST` 修完，
  `dynamic_cast<E*>` 从「两处错相抵」变成显式失败。
- **手算期望值被宿主抓错两处**（`88→87`、`174→182`）：红锁的三面里宿主 C++ 那一面是给手算兜底的，不是装饰。
  另有一条用例（char 数据成员）是 parser 子集外，不入锁、如实记。
- **实现期返工四处**（都是探针当场抓出）：① `&obj` 形上转一度回退——把源节点类型当成对象类型，指针类型直接返回；
  ② 隐式 this 的位 i>0 成员写成了 `this_->__base1->b`（子对象是结构成员，该用点号）；③ owner 形写成了
  `__vtbl->__owner`（`__owner` 在对象首部，不在虚表结构里）；④ 附加虚表的表声明放在了 `l_dc_reset` 之后。
- **sema dump 不能加字段**：给注记节点追加 `up=[..]` 让 `cpp_cport_sema` 的 Python 逐行恒等红 3 例（test43/44/53）——
  Python 冻结 oracle 没有路径信息。撤回，dump 只留 `ub=`（首跳）。
- **宿主跑降级 C 的两条工具事实**：clang 23 把不兼容结构指针 / 函数指针赋值升成默认 error，`-w` 与 `-Wno-error` 都压不住，
  要显式 `-Wno-error=incompatible-pointer-types -Wno-error=incompatible-function-pointer-types`；`typeid` 源码要
  `-include typeinfo`。
- **提交被格式门拦一次**：纳管清单里的 `cpp_ir_expr.c` / `cpp_ir_gate.c` 新增行注释对齐，按清单 `clang-format -i`
  （纯空白；cc.c 不在清单、永不格式化）。
- **另案登记 `DEF-IMPMEMBER-OBJ-01`（单继承，不混批）**：隐式类类型成员作基表达式——`m.a` 降级成 `this_->a`、`m.f()` 的
  接收者传外层 `this_`；成员不在偏移 0 即静默读错（exit 4 对 5），虚调用 exit 135。X1 因类类型成员初始化未镜像而拒收。
  全零路径的旧文本本批不动（字节恒等），单独成批修。
- **边界如实记**：`static_cast<B&>(obj)`、三目两侧不同类指针、`class A { char c; };`——parser 两轨同拒或既有 E0，
  与多基无关。sema 对任意同名成员（含单继承遮蔽）一律 E0 二义：X1 平铺多基不会撞同名Leaf（T2-b-1 盘点已核）。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-commit fast | **226 套 / 280.6 s：PASS 226 / FAIL 0** |
| pre-push 全量 | **246 套 / 628.8 s：PASS 246 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（`tmp/push-full-20261220-105558.log`） |
| 远端更新 | **`ec92ff4..66d8a02  cpp-frontend -> cpp-frontend`**（1 笔） |
| 推送后状态 | 队列：T2-b-1（X1 多基布局 + 上转镜像，test43）→ T2-b-2（per-base / 嵌套虚表 + thunk + `__dc_N` owner 形，test44/53）→ T2-b-3（虚根，布局口径待裁决）→ T2-b-4（dynamic_cast 右值源）→ X2 → W4；X1 覆盖 513/513 = 100.0%，多基面仍拒 |
| 回填时点 | 2026-12-20 |
