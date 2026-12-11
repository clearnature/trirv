#!/usr/bin/env python3
"""LOCK-DECL-MIX-01（批 3 / DEF-DECL-MIX-01）：同一声明里混写函数声明符。

## 缺陷原形

C11 6.7 允许一条声明里既有对象声明符又有函数声明符：

```c
struct S *p, f(void);     /* p 是指向 struct S 的指针；f 是返回 struct S 的函数 */
```

注意 `f` 的返回类型是**说明符类型** `struct S`，不是 `struct S*` —— 星号只属于 `p`。
此前：顶层在 `,` 之后只认对象声明符，把 `f` 收成全局变量、紧接着在 `(` 上报
`expect ';' got '('`；块作用域则整条声明无条 `return`，把已解析的对象**静默丢掉**
（`int a, f(void);` 之后用 `a` 报 undeclared）。

## 定位（用户 2026-12-11 裁决）：**按 PARTIAL 处理**

- 合法形态一律**正确编译**，绝不因「混写」新增 REJECT；
- 块作用域的原型**不登记**（与既有单条块内原型同口径：调用按名字直发），
  这属于降级——计 `declmix`（`TRV_VERIFY_REPORT` 可见），**不是错误**；
- 已解析的对象声明符必须保留——静默丢声明比明拒更坏，锁有专门用例盯它。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
import _trvio
from _build_cache import build_host_cc, HOST_STDCKDINT_INC

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")

ok = 0
bad = 0


def check(name, cond, detail=""):
    global ok, bad
    if cond:
        ok += 1
    else:
        bad += 1
        print("  FAIL %s%s" % (name, ("  <<< " + str(detail)[-260:]) if detail else ""))


# —— 形态矩阵（端到端：编译 + 在 VM 上跑，断言退出码）——
# 每条都写成自包含程序；期望退出码写在第三元。
MATRIX = [
    ("struct_ptr_fn",
     'struct S { int x; };\n'
     'struct S *p, f(void);\n'
     'struct S g;\n'
     'struct S f(void){ struct S s; s.x = 9; return s; }\n'
     'int main(void){ g = f(); return g.x; }\n', 9),
    ("ptr_fn_int",
     'int *p, f(void);\n'
     'int f(void){ return 4; }\n'
     'int main(void){ return p==0 ? f() : 1; }\n', 4),
    ("fn_middle",
     'int a, f(void), b;\n'
     'int f(void){ return 11; }\n'
     'int main(void){ a=1; b=2; return a+b+f(); }\n', 14),
    ("define_last",
     'int *p, f(void){ return 7; }\n'
     'int main(void){ return f(); }\n', 7),
    ("three_fns",
     'int x, f(void), g(int), h(void);\n'
     'int f(void){ return 1; }\n'
     'int g(int n){ return n+1; }\n'
     'int h(void){ return 2; }\n'
     'int main(void){ x=3; return f()+g(x)+h(); }\n', 7),
    ("param_name",
     'int *p, f(int x);\n'
     'int f(int x){ return x*2; }\n'
     'int main(void){ return f(6); }\n', 12),
    ("ret_ptr",
     'struct S { int x; };\n'
     'struct S *p, *f(void);\n'
     'struct S s0;\n'
     'struct S *f(void){ s0.x = 5; return &s0; }\n'
     'int main(void){ return f()->x; }\n', 5),
    ("block_keeps_decl",
     'int main(void){ int a, f(void); a = 3; return a; }\n', 3),
    ("block_mix",
     'int main(void){ int a, f(void), b; a=1; b=2; return a+b; }\n', 3),
    ("void_ptr_fn",
     'void *p, f(void);\n'
     'int f(void){ return 6; }\n'
     'int main(void){ return p==0 ? f() : 1; }\n', 6),
]


def main():
    cc = build_host_cc()
    src_text = open(CC_SRC, encoding="utf-8").read()
    rd = os.path.join(ROOT, "tmp", "decl_mix")
    shutil.rmtree(rd, ignore_errors=True)
    os.makedirs(rd, exist_ok=True)
    env_clean = {k: v for k, v in os.environ.items()
                 if k not in ("TRV_VERIFY_L3", "TRV_DECL_MIX_STRICT")}

    # ---------------- A 组：静态判据 ----------------
    check("A top_fn_decl_ahead 存在（逗号之后的函数声明符识别）",
          "static int top_fn_decl_ahead(void){" in src_text)
    m = re.search(r"static int top_fn_decl_ahead\(void\)\{(.*?)\n\}", src_text, re.S)
    body = m.group(1) if m else ""
    check("A 识别只吃 [* / const / volatile / restrict] + 标识符 + '('",
          '"*"' in body and '"const"' in body and 'tok_kind(i)==TK_ID' in body
          and '"("' in body)
    check("A 不当函数指针对象（(*f)(void) 交给 at_complex_declarator）",
          "at_complex_declarator" in src_text)

    m2 = re.search(r"while\(top_fn_decl_ahead\(\)\)\{(.*?)\n                    \}", src_text, re.S)
    mix_body = m2.group(1) if m2 else ""
    check("A 顶层混写分支存在", bool(mix_body))
    check("A 混写分支内**不报错**（按 PARTIAL 处理：无 cx_errorf）",
          "cx_errorf" not in mix_body)
    check("A 混写分支先提交已收集的对象声明", "top_obj_commit(" in mix_body)
    check("A 混写分支登记原型（顶层完整支持）", "proto_register_ftype(" in mix_body)
    check("A 提交后重建容器（否则后续声明符写进已 free 的数组）",
          "decl_container_init(decl)" in mix_body)

    # 两条路共用同一份原型登记：def + ftype 内 1 处 + 顶层 1 处
    check("A proto_register 被常规路径与混写路径共用（调用点 ≥2）",
          len(re.findall(r"\bproto_register\(", src_text)) >= 3,
          len(re.findall(r"\bproto_register\(", src_text)))
    check("A top_obj_commit 被常规收尾与混写路径共用（调用点 ≥2）",
          len(re.findall(r"\btop_obj_commit\(", src_text)) >= 3,
          len(re.findall(r"\btop_obj_commit\(", src_text)))

    # 块作用域：不许再无条丢掉已解析的声明符
    check("A 块作用域只剩「纯原型」才返回 N_BLOCK（ndecls==0 守卫）",
          re.search(r"if\(n->dx->ndecls==0\) return nnew\(N_BLOCK\);", src_text) is not None)
    check("A 块作用域混写继续解析后续声明符（goto next_declarator）",
          "goto next_declarator;" in src_text and "next_declarator:" in src_text)
    check("A 块作用域混写计 declmix（降级不是错误）",
          re.search(r"if\(n->dx->ndecls>0\) declmix_partial\+\+;", src_text) is not None)
    check("A 函数定义形态接回顶层常规路径（goto top_fn_begin）",
          "goto top_fn_begin;" in src_text and "top_fn_begin:" in src_text)
    check("A declmix 计数进 TRV_VERIFY_REPORT", "declmix=%d" in src_text)

    # ---------------- B 组：形态矩阵（编译 + VM 跑） ----------------
    for name, code, want in MATRIX:
        sp = os.path.join(rd, name + ".c")
        tp = os.path.join(rd, name + ".trv")
        with open(sp, "w") as fp:
            fp.write(code)
        r = subprocess.run([cc, sp, tp], env=env_clean, capture_output=True,
                           text=True, cwd=ROOT, timeout=180)
        if r.returncode != 0:
            check("B %s 能编" % name, False, (r.stderr or r.stdout)[-220:])
            continue
        check("B %s 能编" % name, True)
        try:
            v = _trvio.run_vm(tp, max_steps=200000)
            got = getattr(v, "exit_code", None)
        except Exception as e:                      # noqa: BLE001
            check("B %s 能在 VM 上跑" % name, False, e)
            continue
        check("B %s 语义正确（exit=%s，期望 %d）" % (name, got, want), got == want, got)

    # ---------------- C 组：PARTIAL 语义 ----------------
    def report_of(sp, tp, env_extra=None):
        e = dict(env_clean)
        e["TRV_VERIFY_REPORT"] = "1"
        if env_extra:
            e.update(env_extra)
        r = subprocess.run([cc, sp, tp], env=e, capture_output=True,
                           text=True, cwd=ROOT, timeout=180)
        for line in (r.stderr + r.stdout).splitlines():
            if "HIRV calls=" in line:
                mm = re.search(r"declmix=(\d+)", line)
                return int(mm.group(1)) if mm else None, r
        return None, r

    top_dm, _ = report_of(os.path.join(rd, "struct_ptr_fn.c"),
                          os.path.join(rd, "struct_ptr_fn_c.trv"))
    check("C 顶层混写完整支持：declmix=0", top_dm == 0, top_dm)
    blk_dm, _ = report_of(os.path.join(rd, "block_mix.c"),
                          os.path.join(rd, "block_mix_c.trv"))
    check("C 块作用域混写降级：declmix=1", blk_dm == 1, blk_dm)
    pure_dm, _ = report_of(os.path.join(rd, "ptr_fn_int.c"),
                           os.path.join(rd, "ptr_fn_int_c.trv"))
    check("C 纯原型（无混写）declmix=0", pure_dm == 0, pure_dm)

    # 块作用域混写不得改变诊断流：整条声明只在出错时才有消息
    e = dict(env_clean)
    e["TRV_VERIFY_REPORT"] = "1"
    r = subprocess.run([cc, os.path.join(rd, "block_mix.c"),
                        os.path.join(rd, "block_mix_q.trv")],
                       env=e, capture_output=True, text=True, cwd=ROOT, timeout=180)
    check("C 块作用域混写不打印任何诊断（只编译成功）",
          r.returncode == 0 and "error:" not in (r.stderr + r.stdout),
          (r.stderr or r.stdout)[-200:])

    if "--red" not in sys.argv:
        print("DECL_MIX_LOCK OK  %d PASS / %d FAIL" % (ok, bad))
        return 0 if bad == 0 else 1

    # ---------------- D 组：红自证（每例先验「变异真生效」） ----------------
    def build_mut(tag, mutated):
        d2 = os.path.join(rd, "red_" + re.sub(r"\W+", "_", tag))
        shutil.rmtree(d2, ignore_errors=True)
        shutil.copytree(os.path.join(ROOT, "cc"), d2)     # unity 构建：整个 cc/ 一起复制
        sp2 = os.path.join(d2, "trirv_cc.c")
        with open(sp2, "w") as fp:
            fp.write(mutated)
        b2 = os.path.join(d2, "cc")
        rb = subprocess.run(["gcc", "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", b2, sp2],
                            capture_output=True, text=True, timeout=300)
        return (b2 if rb.returncode == 0 else None), rb

    def red_case(tag, mutated, src_name, want_in_output):
        check("D 变异生效：%s" % tag, mutated != src_text)
        b2, rb = build_mut(tag, mutated)
        if not b2:
            check("D 变异体构建：%s" % tag, False, rb.stderr[-220:])
            return
        sp = os.path.join(rd, src_name + ".c")
        r2 = subprocess.run([b2, sp, os.path.join(rd, "red_" + src_name + ".trv")],
                            env=env_clean, capture_output=True, text=True,
                            cwd=ROOT, timeout=180)
        out = r2.stderr + r2.stdout
        check("D 红自证：%s → 旧行为复现" % tag,
              r2.returncode != 0 and want_in_output in out, out[-220:])

    # 1) 关掉混写识别：struct_ptr_fn 重新报 expect ';' got '('
    red_case("关掉 top_fn_decl_ahead 的识别",
             src_text.replace("while(top_fn_decl_ahead()){", "while(0){", 1)
             if "while(top_fn_decl_ahead()){" in src_text else src_text,
             "struct_ptr_fn", "expect ';' got '('")

    # 2) 块作用域退回无条 return：已解析的 a 被静默丢掉 → undeclared 'a'
    mut2 = src_text.replace("if(n->dx->ndecls==0) return nnew(N_BLOCK);",
                            "return nnew(N_BLOCK);", 1)
    red_case("块作用域退回无条 return（丢声明）",
             mut2, "block_keeps_decl", "undeclared identifier 'a'")

    # 3) 删掉提交后的容器重建：后续声明符写进已 free 的数组
    mut3 = src_text.replace("decl_container_init(decl);           /* 提交后容器已释放：重建，后续声明符还要往里写 */",
                            "/* 变异：不重建容器 */", 1)
    check("D 变异生效：删掉容器重建", mut3 != src_text)
    b3, rb3 = build_mut("删掉容器重建", mut3)
    if not b3:
        check("D 变异体构建：删掉容器重建", False, rb3.stderr[-200:])
    else:
        sp = os.path.join(rd, "ptr_after_fn.c")
        with open(sp, "w") as fp:
            fp.write("int *p, f(int), *q;\nint main(void){ return 0; }\n")
        r3 = subprocess.run([b3, sp, os.path.join(rd, "red_ptr_after.trv")],
                            env=env_clean, capture_output=True, text=True,
                            cwd=ROOT, timeout=180)
        check("D 红自证：删掉容器重建 → 崩溃或错编（rc=%d）" % r3.returncode,
              r3.returncode != 0, (r3.stderr or r3.stdout)[-200:])

    # 4) 删掉函数定义的接回：define_last 退回 expect ';' got '{'
    red_case("不接回函数定义路径",
             src_text.replace('if(tok_s(gdi2.fn_lp_end)&&!strcmp(tok_s(gdi2.fn_lp_end),"{")){',
                              'if(0){ /* 变异：函数体不当定义 */', 1),
             "define_last", "expect ';' got '{'")

    print("DECL_MIX_LOCK%s OK  %d PASS / %d FAIL" % (" --red" if "--red" in sys.argv else "", ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
