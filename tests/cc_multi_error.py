#!/usr/bin/env python3
"""trirv_cc 多错误恢复契约（M2-2/S4：毒化节点 + 局部同步，零 setjmp）。

此前前端遇错即 exit(1)：一次编译只报第一条，后面的错误要改一轮再编一轮才知道。
S4 起前端出错后继续——同一条语句/声明只报第一条（其后视为级联），出错的语句整条丢弃，
到下一个语句/声明边界接着解析；前端结束时只要出过错就不进代码生成、不留产物、rc=1。

钉死的契约：
  1. 一次编译报出多处相互独立的错误（语法 / 语义 / 常量求值 / 预处理 / 类型 / 词法），每处恰好一条；
  2. 级联不重复报（一处根因一条诊断），出错不遮蔽后面函数里的错误；
  3. 首条诊断与此前逐字节相同（文件在声明中间截断时的首条诊断原样保留，且在文件尾停得住）；
  4. 错误上限 err_cap=20：到上限打印提示后中止；
  5. 出错零产物（rc=1，不写输出文件）；
  6. 指针对象的初始化式检查（C11 6.7.9p11）：**非常量的整数表达式**（含标量复合字面量
     `int *q = (int){7};`、忘写 & 的 `int *p = a;`）拒绝；空指针常量 0 / nullptr / (void *)0 与指针 / 数组 /
     函数名初始化照常放行且运行结果不变。整数常量直接作地址（`int *p = 500;`）照收——那是裸地址扩展，
     tests/ptr_e2e.py 的用例依赖它，不在这里钉；
  7. 名字位是数字/字符串字面量（`int 5;` 等）：报错不崩溃（此前 SIGSEGV 或静默编过）。

期望值一律实测（宿主 clang 作合法/非法的对照，VM 运行期作放行形态的结果对照）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=120, **kw)
    return r.returncode, (r.stdout + r.stderr)


def diags(msg):
    """诊断行：去掉编译器自己的 [cc.c] 进度行，以及 parse_primary 诊断自带的记号转储行
    （"   tok[...]=..." 是该条诊断的一部分，不算另一条）。"""
    return [l for l in msg.split("\n")
            if l and not l.startswith("[cc.c") and not l.startswith("   tok[")]


def compile_run(cc, src):
    """返回 (rc, 诊断行, VM 退出码或 None, 是否有产物)。出错时不得有产物。"""
    trv = src[:-2] + ".trv"
    if os.path.exists(trv):
        os.remove(trv)
    rc, msg = run([cc, src, trv])
    if rc != 0:
        return rc, diags(msg), None, os.path.exists(trv)
    rc2, _ = run([VM, trv])
    return 0, diags(msg), (rc2 & 0xff if rc2 >= 0 else None), os.path.exists(trv)


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:300]))

    def put(name, text):
        p = os.path.join(d, name)
        with open(p, "w") as fp:
            fp.write(text)
        return p

    n = [0]

    def multi(tag, text, needles, forbidden=()):
        """一次编译：needles 每条恰好出现一次、rc=1、零产物、forbidden 不出现。"""
        n[0] += 1
        s = put("m%02d.c" % n[0], text)
        rc, lines, ex, has = compile_run(cc, s)
        miss = [x for x in needles if sum(1 for l in lines if x in l) != 1]
        hit = [x for x in forbidden if any(x in l for l in lines)]
        check("多错误 %s：%d 处各报一次" % (tag, len(needles)),
              rc == 1 and not has and not miss and not hit,
              "rc=%r 产物=%r 缺/重复=%r 不该出现=%r 诊断=%r" % (rc, has, miss, hit, lines[:8]))

    # ---- 1. 相互独立的多处错误，一次报全 ----
    multi("语法（缺 ; / 表达式残缺）",
          "int main(void) {\n    int x = 1\n    return 0;\n}\n"
          "int g(void) { return 1 + ; }\nint h(void) { int y = ; return y; }\n",
          ["L3: expect ';' got 'return'", "L5: parse_primary: bad ';'", "L6: parse_primary: bad ';'"])
    multi("语义（重定义 / 链接混用 / 不完整类型 / constexpr 非常量）",
          "int f(void){ return 1; }\nint f(void){ return 2; }\nextern int g(void);\n"
          "static int g(void){ return 3; }\nstruct S;\nstruct S v;\n"
          "int main(void){ constexpr int K = main(); return 0; }\n",
          ["link error: duplicate function 'f'", "static declaration of 'g' follows non-static declaration",
           "variable 'v' has incomplete type 'struct S'",
           "constexpr variable 'K' must be initialized by a constant expression"])
    multi("常量求值（断言 / 枚举 / 数组维度）",
          '_Static_assert(1 == 2, "boom");\nenum { A = main() };\nint arr[main()];\n'
          '_Static_assert(2 + 2 == 5, "math");\nint main(void){ return 0; }\n',
          ["L1: error: static assertion failed", "enumerator value for 'A' must be an integer constant expression",
           "array size must be a constant expression", "L4: error: static assertion failed"])
    multi("预处理（#error / 未知指令 / #pragma pack；#if 嵌套栈保持配平）",
          "#if 1\n#error inside a taken branch\n#endif\n#foo\n#pragma pack(1)\n#if 0\n"
          "#error not taken\n#endif\nint main(void){ int z = ; return 0; }\n",
          ["#error inside a taken branch", "invalid preprocessing directive '#foo'",
           "#pragma pack is not supported", "parse_primary: bad ';'"],
          forbidden=["not taken"])
    # 契约演进（M6 第一刀，2026-12-29）：_Atomic 已解封（atomic 全语义落地），
    # 原第 5 类诊断载体撤销——组内降为 4 类（_Complex 走 exit(2) 立即中止，
    # 不满足「一次报全」的收集契约，不作 multi 载体；其单发诊断由 W2.3 锁覆盖）。
    multi("类型（_BitInt 宽度 / _Alignas 非正 / 位域 / union 柔性数组成员）",
          "struct B { int b : 3; };\nunion U { int u[]; };\n"
          "int main(void){ _BitInt(0) w = 1; _Alignas(-1) int c = 2; return 0; }\n",
          ["bit-fields are not supported",
           "flexible array member 'u' in a union", "'_BitInt' argument '0' is not a positive integer",
           "alignment must be positive"])
    # U1-1 契约演进：浮点字面量已解封（三进制原生解析），不再作词法错误载体。
    #   改用宽串前缀（L/u/U）——同为「每行报第一条」的词法错误，测试意图不变。
    multi("词法（每行报第一条：宽串前缀 L/u/U）",
          "L\"x\";\nu\"y\";\nU\"z\";\nint main(void){ return 0; }\n",
          ["L string literals are not supported", "u string literals are not supported",
           "U string literals are not supported"])
    multi("声明与初始化器（未知字段 / 越界下标 / 零长数组 / 标签种类不符）",
          "struct T { int x; };\nint main(void){ struct T t = {.nope = 1}; int v[3] = {[9] = 1};\n"
          "                      int z[0]; return t.x + v[0] + z[0]; }\n",
          ["unknown field 'nope' in initializer", "array designator index 9 exceeds array bounds (3)",
           "array size 0 outside [1, 4782969]"])
    multi("出错不遮蔽后面的函数",
          "int a(void){ int x = 1 return x; }\nint b(void){ int y = 2; return y; }\n"
          "int c(void){ return q + ; }\nint main(void){ return 0; }\n",
          ["L1: expect ';' got 'return'", "L3: parse_primary: bad ';'"])

    # ---- 2. 级联不重复：一处根因恰好一条 ----
    for i, (tag, text, needle) in enumerate([
            ("宽串前缀", 'int main(void){ int *p = &p; L"x"; return 0; }\n', "L string literals"),
            ("单条表达式残缺", "int main(void){ int q = ; return 0; }\n", "parse_primary: bad ';'"),
            ("设计器未知字段后的收尾", "struct T { int x; };\nint main(void){ struct T t = {.nope = 1};\n"
                                    "                             return t.x; }\n", "unknown field 'nope'"),
            ("缺 ) 的 if（块照常收尾，后面语句不受影响）",
             "int main(void){ if (1 > 0 { return 1; } return 0; }\n", "expect ')' got '{'")]):
        n[0] += 1
        s = put("c%02d.c" % n[0], text)
        rc, lines, _, has = compile_run(cc, s)
        check("级联不重复 %s：恰好 1 条" % tag, rc == 1 and not has and len(lines) == 1 and needle in lines[0],
              "rc=%r 产物=%r 诊断=%r" % (rc, has, lines))

    # ---- 3. 首条诊断逐字节不变 + 文件尾停得住 ----
    firsts = [
        ("未终止的结构体", "struct S { int a;\n", "L3: parse_type: bad token ''"),
        ("零长数组", "int a[0];\nint main(void){return 0;}\n", "L1: array size 0 outside [1, 4782969]"),
        # M6 第一刀（2026-12-29）：_Atomic 已解封，原 _Atomic 首条条目撤销
        # （候选载体 _Complex rc=2、_BitInt(0) rc=0，均不合本组 rc==1 契约；类型类
        # 首条由既有「零长数组」条目继续覆盖，诊断类别无净损失）。
        # U1-1：浮点字面量已解封，改用宽串前缀作确定性首条诊断载体（测试意图：首条逐字节不变）
        ("宽串前缀", "L\"x\";\nint main(void){return 0;}\n",
         "L1: error: L string literals are not supported by trirv_cc (no wide/char16_t/char32_t/char8_t runtime)"),
        ("#error", "#error nope\nint main(void){return 0;}\n", None),      # 文件名前缀随路径变，只比对尾部
        ("函数内缺 ;", "int main(void){ int x = 1 return x; }\n", "L1: expect ';' got 'return'"),
    ]
    for i, (tag, text, want) in enumerate(firsts):
        s = put("f%d.c" % i, text)
        rc, lines, _, has = compile_run(cc, s)
        got = lines[0] if lines else ""
        good = rc == 1 and not has and (got == want if want else got.endswith(":1: fatal error: #error nope"))
        check("首条诊断不变 %s" % tag, good, "rc=%r 产物=%r 首条=%r" % (rc, has, got))

    # ---- 4. 错误上限 20 ----
    # U1-1：浮点字面量已解封，改用 `int vN = ;` 的 parse_primary 错误作限流载体（测试意图：err_cap=20）
    s = put("cap.c", "".join("int v%d = ;\n" % i for i in range(25)) + "int main(void){ return 0; }\n")
    rc, lines, _, has = compile_run(cc, s)
    nf = sum(1 for l in lines if "parse_primary: bad ';'" in l)
    check("err_cap=20：恰好 20 条后打印上限提示并中止",
          rc == 1 and not has and nf == 20 and lines[-1] == "trirv_cc: too many errors, stopping",
          "rc=%r 产物=%r 诊断=%d 末行=%r" % (rc, has, nf, lines[-1:]))

    # ---- 5. 正例不受影响（恢复机制只在出错时介入）----
    s = put("ok.c",
            "struct P { int x, y; };\nstatic int sum(struct P p){ return p.x + p.y; }\n"
            "int main(void){\n"
            "    struct P p = (struct P){ 3, 4 }; int a[4] = { [2] = 7, [0] = 5 };\n"
            "    if (sum(p) != 7) return 1;\n"
            "    for (int i = 0; i < 4; i++) if (a[i] != (i == 0 ? 5 : i == 2 ? 7 : 0)) return 2;\n"
            "    switch (a[2]) { case 7: break; default: return 3; }\n"
            "    return 0;\n}\n")
    rc, lines, ex, _ = compile_run(cc, s)
    check("正例照常编过并运行（复合字面量 / 设计器 / switch）", rc == 0 and ex == 0 and not lines,
          "rc=%r exit=%r %r" % (rc, ex, lines[:4]))

    # ---- 6. 指针对象的初始化式检查 ----
    rej = [
        ("局部 标量复合字面量（常量）", "int main(void){ int *q = (int){7}; return q != 0; }\n"),
        ("局部 标量复合字面量（变量）", "int main(void){ int a = 3; int *q = (int){a}; return q != 0; }\n"),
        ("局部 整数变量", "int main(void){ int a = 3; int *q = a; return q != 0; }\n"),
        ("局部 强转到整数", "int main(void){ int a; long *p = (long)&a; return p != 0; }\n"),
        ("全局 标量复合字面量", "int *q = (int){7};\nint main(void){ return q != 0; }\n"),
        ("全局 整数变量", "int a = 3;\nint *q = a;\nint main(void){ return q != 0; }\n"),
    ]
    for i, (tag, text) in enumerate(rej):
        s = put("p%d.c" % i, text)
        rc, lines, _, has = compile_run(cc, s)
        check("指针初始化拒绝：%s" % tag,
              rc == 1 and not has and len(lines) == 1 and "to pointer conversion initializing" in lines[0],
              "rc=%r 产物=%r 诊断=%r" % (rc, has, lines))
    # 放行：空指针常量 / 取地址 / 数组名 / 强转到指针；运行结果 = C 语义
    s = put("pok.c",
            "int g = 4;\nint a[3];\nint *z0 = 0;\nint *z1 = (void *)0;\nint *z2 = nullptr;\n"
            "int *z3 = &g;\nint *z4 = a;\nint *z5 = (int *)0;\n"
            "typedef int (*F)(void);\nstatic int inc(int v){ return v + 1; }\n"
            "int main(void){ int b[3]; int *l0 = 0, *l1 = nullptr, *l2 = (void *)0, *l3 = &g, *l4 = b;\n"
            "  int *l5 = (int *)b;\n"
            "  int (*fp)(int) = inc; F f = inc;            /* 函数名初始化函数指针：类型推断按 int 兜底，不得误拒 */\n"
            "  if (!(z0 == 0 && z1 == 0 && z2 == 0 && z5 == 0)) return 1;\n"
            "  if (!(z3 != 0 && z4 != 0)) return 2;\n"
            "  if (!(l0 == 0 && l1 == 0 && l2 == 0)) return 3;\n"
            "  if (!(l3 != 0 && l4 != 0 && l5 != 0)) return 4;\n"
            "  if (fp(4) != 5 || f(6) != 7) return 5;\n"
            "  return 0;\n}\n")
    rc, lines, ex, _ = compile_run(cc, s)
    check("指针初始化放行：0 / nullptr / (void *)0 / &x / 数组名 / 强转 / 函数名初始化函数指针，运行结果不变",
          rc == 0 and ex == 0 and not lines, "rc=%r exit=%r %r" % (rc, ex, lines[:4]))

    # ---- 7. 名字位是数字 / 字符串字面量：报错，不崩溃，不静默编过 ----
    names = [
        ("顶层 int 5;", "int 5;\n"),
        ("块内 int 5;", "int main(void){ int 5; return 0; }\n"),
        ("成员名", "struct S { int 5; };\nint main(void){ return 0; }\n"),
        ("typedef 名", "typedef int 5;\nint main(void){ return 0; }\n"),
        ("goto 标签", "int main(void){ goto 5; }\n"),
        ("形参名", "void f(int 5){}\nint main(void){ return 0; }\n"),
        ("顶层第二个声明符", "int a, 5;\nint main(void){ return 0; }\n"),
        ("函数指针名", "int (*5)(void);\nint main(void){ return 0; }\n"),
        ("struct 标签名", "struct 5 { int a; };\nint main(void){ return 0; }\n"),
        ("成员访问 . 之后", "struct S{int a;};\nint main(void){ struct S s; s.a = 1; return s . 3; }\n"),
        ("字符串当名字", 'int "abc";\nint main(void){ return 0; }\n'),
    ]
    for i, (tag, text) in enumerate(names):
        s = put("n%d.c" % i, text)
        rc, lines, _, has = compile_run(cc, s)
        check("名字位非标识符 %s：一条诊断、不崩溃" % tag,
              rc == 1 and not has and len(lines) == 1 and "error: expected identifier, got '" in lines[0],
              "rc=%r 产物=%r 诊断=%r" % (rc, has, lines))

    print("trirv_cc 多错误恢复契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
