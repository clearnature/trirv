# 第三十七段推送记录（2026-12-20，X1-T2-b-0b + X1-T2-b-1 非虚多基直出）

本段从段 36 回填头 `d54b757` 起，推 **2 笔**：T2-b-0b（模式 0 的 `this` / 引用面）+ T2-b-1（X1 非虚多基直出 + 文档）；
外加本回填笔（docs-only）。cc.c **20,409 行不变**（sha16 `0f9646be6a4f87db`；账本 227 不动）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `d54b757`（段 36 回填） |
| 代码终点 | `5a610be` |
| 提交数 | 2 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| `f33f4eb` | **fix: X1-T2-b-0b**——模式 0 的 `this` / 引用上转面（`DEF-MB-THIS-ARG-01` / `THIS-RET-01` / `MEMBERINIT-ARG-01` / `REFBIND-01`：`this` 的静态类型是对象类型，`sema_note_upcast` 对它直接返回）+ ctor / new 引用实参取地址（`DEF-CTOR-REFARG-01`，单继承即有）+ 显式 `this->` 继承成员的括号（`DEF-LOWER-THISARROW-01`，单继承即有）+ 子对象路径文本改单箭头形态（门禁漏放 20 → 0）。红锁 `cpp_mode0_golden` 47 → 64 例。第一笔在隔离树上过快车道（X1 文件先 stash） |
| `5a610be` | **feat: X1-T2-b-1**——X1 非虚多基直出：STRUCT 行按降级 C 结构体逐字段嵌套镜像、布局三处镜像 `layout_struct`、`ir_subobj` / `ir_member_base` / `ir_root_base`、取地址语境与 ctor·new 实参按形参判、new 声明上转临时槽、多基析构；门禁五条撤除；`cpp_ir_dual` 1178 → 1484/0（test43 入模块集）。顺带根修 X1 三个单继承面（嵌套空基尺寸、char-char 成员、new 声明上转静默错编）。文档五份同笔 |

## 三、关键数字

- **`cpp_ir_dual` 1178 → 1484/0**：MODULES **43 文件 / 227 函数 / 3955 节点**（test43 = 7 / 91；既有模块 +8 节点 = CONV NONE）；
  SYNTH +50（42 个多基例，源码单源在 `cpp_mode0_golden`，每例钉两轨字节 + 裁决器全走 HIR + 节点数；8 个单继承面）；
  24 个既有虚函数 SYNTH 例节点数 +1～+16（同一原因）。X1 覆盖 513/513 = 100.0%（`x1_preflight` 77 文件全 IR、两轨不等 0；
  推送树复测同值）。
- **`cpp_mode0_golden` 47 → 64 例 258/0**：九个 `this` / 引用面 + 显式 `this->` + 六个镜像期形态；X1 去向钉 42 放行 / 22 拒收
  （带虚多基 20 例 → T2-b-2；`mb_this_member_compound` / `mb_ref_addr_upcast` = C 前端 HIR 路径自己回退）。
  HEAD 基线（`d54b757` 二进制）9 例在 VM 面与宿主降级 C 面红。
- **门禁漏放 20 → 0**：X1 放行而 C 前端 HIR 路径对降级 C 回退的形态（T2-b-0 的混合链文本 `this_->__base1.b`、
  `&(p->__base.__base1)`、`&(o.__base.__base1)`），模式 0 改发单箭头形态后清零（`tmp/x1gateneg/arb_all.py`）。
  **推送树复测**（`5a610be` 干净树）：黄金 64 例 + 补充形态 32 例，放行而回退 0、任何回退 0。
- **门禁负例**：118 → 114/0 XFAIL 1（`--red` 149 → 145/0、`--holes-red` 120 → 116/0；三条已销理由的 4 个源例）。
  `prod_handwritten_scan` 28/28（新增两处 CONV 审核）。
- **既有锁（全部不变）**：`hir_dual` 1141/0；`routeb_golden` 20/0；`cpp_cport_sema` 77/0 / `lower` 77/0 / `e2e` 76/0；
  `cpp_frontend_e2e` 267/0；`cpp_semantics_fuzz` REAL_DIFF 0；`selfhost_build` PASS；`selfhost_l2_tcc` 77/53/0。
- **逐字节**：语料 130 文件降级 C 对 HEAD 逐字节相同（T2-b-0b 改的全是多基 / `this` / 引用形态的文本，语料没有）。
- **堆**：**23,188,977 / 50,266,112 = 46.1%**（pre-push 全量里的自举堆峰值套件；与段 36 相同——cc.c 未动，
  `docs/progress-ledger.json` 不新增条目）。

## 四、过程实录

- **T2-b-1 的表示法是实测后定的**：盘点方案是「逐基平铺」，装载器 `hirl_member_ok` 一跑就否了——MEMBER 的基指针所指结构体
  必须在该偏移有类型兼容字段，子对象 MEMBER 要的是 `struct(B)`。改成按降级 C 结构体嵌套镜像；连带发现 X1-T1 的
  `ir_c_size` 是 sema 近似值（嵌套空基漏计、char 后成员偏移不同），布局三处统一成 `cc/type.c layout_struct` 的镜像。
- **位置矩阵探针抓到三类问题**（黄金 47 例之外）：① X1 自己的静默错编 `B* pb = new D(4);`（exit 4 对 5）——门禁条款一撤，
  它从「拒收」变成「错编」；② **门禁漏放 20 处**（见上）——两轨字节相同，但 C 前端走的是旧路径，结构前提不成立；
  ③ 模式 0 的 `this` / 引用四面——两轨字节相同、一起错，宿主 clang++ 才看见（T2-b-0b 由此成笔）。
- **红锁第 ③ 面又立功**：`mb_ctor_ref_params` 的降级 C 在宿主 clang 上编不过——`G_ctor(&g, &(d.__base1), d)`，
  引用形参收左值对象时传了结构体（单继承即有；trirv_cc 按「struct 实参传地址」碰巧接受）。`l_value_args` 改带签名按形参判。
- **显式 `this->` 的连锁**：`C* q = this->p;` 模式 0 降级成 `(struct C *)this_->p`（少一层括号，编不出），此前 X1 以
  「继承成员路径」拒、两轨一致；条款撤除后 X1 放行了模式 0 编不了的程序——补括号后两轨恒等。
- **读码推断被裁决器更正**：盘点表里「`this_->__base1.b` 在 C 前端 HIR 上的节点形态」一行是按 `hr_lower` 读码推断的，
  实测回退。recon §六′ 已标注更正。
- **C 前端的覆盖缺口没修**（M3 项）：`p->x.y` 值位、`&(x.a.b)` 取址、`&*p`。本批靠模式 0 的文本形态绕开，没动 cc.c。
- **基线二进制过期**：`tmp/x1gateneg/build_base.sh` 用 `git archive HEAD`，HEAD 前移后旧基线还是 T2-b-0 之前的——
  重编后基线自证与语料比对的口径才是「对 HEAD」。
- **两笔提交的隔离**：第一笔提交前把 X1 文件 stash，让 pre-commit 快车道在第一笔自己的树上跑（HEAD 版 `cpp_ir_dual`
  1178/0、黄金锁 64 例 194/0 含「X1 全部拒收」钉），pop 后再提交第二笔。
- **边界如实记**：`(new D(4))->gb()` 模式 0 `l_bug` abort；重复基 `D : C, B`（`C : B`，C++ 非法）sema 不拒、两轨 82 / 122
  （推送树复测的漏放扫描里仍以「放行、字节不同、exit 82 / 122」出现，就是这一例非法程序，`DEF-SEMA-DUPBASE-01`）；
  `for (B* pb = new D(4); …)` / `B* arr[2];` / 引用变量声明 / `sizeof(类)` 子集外两轨同拒。全表见
  `docs/arch/x1-t2b-recon.md` §六″ 5 与覆盖矩阵 #64–#77。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-commit fast（第一笔，隔离树） | **226 套 / 296.3 s：PASS 226 / FAIL 0** |
| pre-commit fast（第二笔） | **226 套 / 297.0 s：PASS 226 / FAIL 0** |
| pre-push 全量 | **246 套 / 642.9 s：PASS 246 / FAIL 0**（日志 `tmp/push-full-20261220-121908.log`；堆峰值套件 343.62 s） |
| 远端更新 | **`d54b757..5a610be  cpp-frontend -> cpp-frontend`**（2 笔） |
| 缺口矩阵 | `cpp/c/SELFHOST-GAP-MATRIX.md` 由全量门禁重生成，与 HEAD 相同（本段无 diff） |
| 推送后状态 | 队列：T2-b-2（带虚多基：per-base / 嵌套虚表 + thunk + ctor 多槽 + `__dc_N` owner 形，test44/53）→ T2-b-3（虚根，布局口径待裁决）→ T2-b-4（dynamic_cast 右值源）→ X2 → W4；X1 覆盖 513/513 = 100.0%，非虚多基已直出 |
| 回填时点 | 2026-12-20 |
