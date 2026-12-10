#!/usr/bin/env python3
"""门禁：C23 精选特性三列差分——宿主 clang -std=c23 / trirv_cc → VM / tri-tcc → VM。

ADR-45 v2（STD-TRV-SELFHOST-03 v2「C23 精选工程子集」）的「先验证、后自用」：进编译器源码之前，
每个放行特性都要在三列上行为一致。每例是一个只返回退出码的程序（与目标字长无关的值），三列
各自编译并运行，退出码必须等于期望：
  · 默认：三列都必须等于 want；
  · tcc_reject：tri-tcc 自己编不了（它的缺口），trirv_cc 与 clang 必须等于 want；
  · cc_reject：trirv_cc 必须诚实拒绝（诊断含给定子串），clang 与 tri-tcc 等于给定退出码；
  · cc_diverge：trirv_cc 与 clang 的已知分歧，逐列写明期望（标准歧义）——运行器保留这一类，当前没有用例；
                 原先唯一的一条 init_ambig_brace 自六项缺陷批 2 起与 clang 一致，改登为 tcc_reject；
  · all_reject：负例——三列都必须编不过。
任一列不符即 FAIL。被测 trirv_cc = tests/_build_cache.build_host_cc()（TRV_CC_BIN 可覆盖）。

覆盖：bool/_Bool 归一化（声明/赋值/成员/数组/参数/返回/cast/自增/全局初值）、nullptr、
typeof/typeof_unqual、_Generic、_Static_assert 的各形态、初始化列表语义（部分花括号/扁平填充/
字符串/匿名成员）。"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
TCC_FLAGS = ["-std=c23", "-nostdlib", "-nostdinc", "-D__TRIRV__=1", "-D__TRIRV_MEM_BYTES__=1",
             "-I", "tinycc/include", "-I", "."]
TCC_LIBS = ["cc/trirv_mem_bytes.c", "cc/trirv_bin.c"]

# (name, source, want, flags)；want 是退出码（& 0xFF），cc_reject 时是诊断子串
CASES = [
    # ---- bool / _Bool：赋值/初始化/成员/数组/参数/返回/转换 一律归一到 0/1 ----
    ("bool_norm", 'int main(void){ int b0 = 0; bool b = 5; bool c = 0; c = 7; int *p = 0; bool d = p;'
                  ' p = &b0; bool e = p; return b*10 + c + d*100 + e*100; }', 111, ""),
    ("bool_logic", 'int main(void){ bool x = true, y = false; return (x && !y) + (x == true) + (y == false)'
                   ' + (x || y) * 10; }', 13, ""),
    ("bool_member", 'struct S { bool a; int b; bool c; };\nint main(void){ struct S s; s.a = 1; s.b = 2;'
                    ' s.c = 0; s.a = 9; return s.a * 100 + s.b * 10 + s.c; }', 120, ""),
    ("bool_member_init", 'struct S { bool a; int b; bool c; };\nint main(void){ struct S s = { 1, 2, 0 };'
                         ' s.a = 9; return s.a * 100 + s.b * 10 + s.c; }', 120, ""),
    ("bool_param_ret", 'bool f(int v){ return v; }\nint g(bool b){ return b; }\n'
                       'int main(void){ return f(5) * 10 + g(7); }', 11, ""),
    ("bool_not", 'int main(void){ return (!5 == 0) + (!(bool)3 == 0) * 10; }', 11, ""),
    ("_Bool_kw", 'int main(void){ _Bool b = 5; return b; }', 1, ""),
    ("bool_count", 'int main(void){ bool b[4]; _Static_assert(sizeof b / sizeof b[0] == 4, "n");'
                   ' return sizeof b / sizeof b[0]; }', 4, ""),
    ("bool_postinc", 'int main(void){ _Bool b = 0; b++; int x = b * 10; ++b; return x + b; }', 11, ""),
    ("bool_array_init", 'int main(void){ _Bool a[3] = {0, 5, 1}; int s = 0;'
                        ' for (int i = 0; i < 3; i++) s = s * 10 + a[i]; return s; }', 11, ""),
    ("bool_conv_expr", 'int main(void){ int x = 7; bool y = x > 3; bool z = x;'
                       ' return y * 100 + z * 10 + (bool)x; }', 111, ""),
    ("bool_global", '_Bool g = 5; _Bool h = 0; _Bool a[3] = {0, 5, 1};\n'
                    'int main(void){ return g * 100 + h * 10 + a[1]; }', 101, ""),
    ("bool_cast", 'int main(void){ return (_Bool)7 * 10 + (int)!(_Bool)0 + (int)(_Bool)0; }', 11, ""),
    ("bool_ptr", 'int main(void){ _Bool a[3] = {0, 5, 1}; int *p = (int *)0; _Bool d = p;'
                 ' p = (int *)8; _Bool e = p; return a[1] * 100 + d * 10 + e; }', 101, ""),
    ("bool_compound", 'int main(void){ _Bool b = 2; b += 3; _Bool c = 1; c *= 5; _Bool d = 0; d -= 1;'
                      ' return b * 100 + c * 10 + d; }', 111, ""),
    ("bool_const_expr", 'enum { B0 = (_Bool)5, B1 = (_Bool)0 };\n_Static_assert(B0 == 1 && B1 == 0, "b");\n'
                        '_Bool g = (_Bool)9;\nint main(void){ return B0 * 10 + B1 + g * 100; }', 110, ""),
    # ---- nullptr ----
    ("nullptr_basic", 'int main(void){ int *p = nullptr; int *q = 0; return (p == q) + (p == nullptr) * 10'
                      ' + (nullptr == 0) * 100; }', 111, ""),
    ("nullptr_fn", 'int *f(void){ return nullptr; }\nint main(void){ return f() == nullptr; }', 1, ""),
    ("nullptr_t", '#include <stddef.h>\nint main(void){ nullptr_t n = nullptr; int *p; p = n;'
                  ' return p == nullptr; }', 1, ""),
    # ---- typeof / typeof_unqual ----
    ("typeof_basic", 'int main(void){ int a = 5; typeof(a) b = a + 1; typeof(&a) p = &b; return *p; }', 6, ""),
    ("typeof_unqual", 'int main(void){ const int a = 5; typeof_unqual(a) b = a + 1; b = 9; return b; }', 9, ""),
    ("typeof_expr", 'int f(void){ return 3; }\nint main(void){ typeof(f()) x = 4; int a[3];'
                    ' typeof(a[0]) y = 5; typeof(a) b; b[0] = 1; return x + y + b[0]; }', 10, ""),
    ("typeof_member", 'int main(void){ int a; struct S { typeof(a) x; typeof(&a) p; };'
                      ' struct S s; s.x = 1; s.p = &s.x; return s.x + *s.p; }', 2, ""),
    ("typeof_ptrconst", 'int main(void){ const int c = 1; typeof(&c) p = &c; return *p; }', 1, ""),
    # ---- _Generic（无限定类型）----
    ("generic_basic", 'int main(void){ int x = 1; char *s = 0;'
                      ' int r = _Generic(x, int: 3, char *: 4, default: 5);'
                      ' int q = _Generic(s, int: 3, char *: 4, default: 5); return r * 10 + q; }', 34, ""),
    ("generic_noeval", 'int main(void){ int i = 0; int r = _Generic(i++, int: 7, default: 0);'
                       ' return r * 10 + i; }', 70, ""),
    ("generic_types", 'int main(void){ long long l = 0; unsigned u = 0; int a[3];'
                      ' return _Generic(l, long long: 1, int: 2, default: 3)'
                      ' + _Generic(u, unsigned: 10, int: 20, default: 30)'
                      ' + _Generic(1+1, int: 100, default: 200)'
                      ' + _Generic(a, int *: 1000, int[3]: 2000, default: 3000); }', 87, ""),
    ("generic_char", 'int main(void){ char c = 0; signed char sc = 0; unsigned char uc = 0;'
                     ' return _Generic(c, char: 1, signed char: 2, default: 3) * 100'
                     ' + _Generic(sc, char: 1, signed char: 2, default: 3) * 10'
                     ' + _Generic(uc, unsigned char: 1, default: 2); }', 121, ""),
    ("generic_bool", 'int main(void){ _Bool b = 1; bool c = 0;'
                     ' return _Generic(b, _Bool: 1, int: 2, default: 3) * 10'
                     ' + _Generic(c, bool: 1, int: 2, default: 3); }', 11, ""),
    # 带限定符的关联类型：trirv_cc 不追踪 const/volatile —— 诚实拒绝，而不是静默选错支
    ("generic_qualified", 'int main(void){ const char *p = 0; return _Generic(p, char *: 1, const char *: 2,'
                          ' default: 3); }', (2, "带限定符"), "cc_reject"),
    # ---- _Static_assert 的各形态（C11 双参 / C23 单参 / C23 关键字 static_assert）----
    ("static_assert_forms", '_Static_assert(1);\n_Static_assert(sizeof(int) >= 1, "x");\nstatic_assert(2 > 1);\n'
                            'int main(void){ _Static_assert(sizeof(void *) >= sizeof(int)); return 0; }', 0, ""),
    # ---- 初始化列表语义（C11 6.7.9）----
    ("init_2d_partial_tail", 'int main(void){ int a[2][2] = { {1,2}, 3 };'
                             ' return a[0][0]*1000+a[0][1]*100+a[1][0]*10+a[1][1]; }', 206, ""),
    ("init_2d_flat", 'int main(void){ int a[2][2] = { 1,2,3,4 };'
                     ' return a[0][0]*1000+a[0][1]*100+a[1][0]*10+a[1][1]; }', 210, ""),
    ("init_3d_mixed", 'int main(void){ int a[2][2][2] = { 1,2,3,4, {5,6}, 7 }; int s=0;'
                      ' for(int i=0;i<2;i++)for(int j=0;j<2;j++)for(int k=0;k<2;k++) s=s*10+a[i][j][k];'
                      ' return s % 251; }', 165, "tcc_reject"),
    ("init_struct_flat", 'struct P{int x,y;}; struct Q{struct P p; int z;};\n'
                         'int main(void){ struct Q q = { 1, 2, 3 }; return q.p.x*100+q.p.y*10+q.z; }', 123, ""),
    ("init_struct_partial", 'struct P{int x,y;}; struct Q{struct P p; int z;};\n'
                            'int main(void){ struct Q q = { {1}, 3 }; return q.p.x*100+q.p.y*10+q.z; }', 103, ""),
    ("init_struct_deep", 'struct P{int x,y;}; struct Q{struct P p; int z;}; struct R{struct Q q; int w;};\n'
                         'int main(void){ struct R r = { 1,2,3,4 };'
                         ' return r.q.p.x*1000+r.q.p.y*100+r.q.z*10+r.w; }', 210, ""),
    ("init_arr_struct", 'struct P{int x,y;};\nint main(void){ struct P a[2] = { 1,2,3,4 };'
                        ' return a[0].x*1000+a[0].y*100+a[1].x*10+a[1].y; }', 210, ""),
    ("init_arr_struct_mix", 'struct P{int x,y;};\nint main(void){ struct P a[3] = { {1,2}, 3, 4, {5,6} };'
                            ' return a[0].x*1000+a[0].y*100+a[1].x*10+a[1].y + a[2].x*100000+a[2].y*10000; }',
     82, ""),
    ("init_member_arr", 'struct Q{int a[3]; int z;};\nint main(void){ struct Q q = { 1,2,3,4 };'
                        ' return q.a[0]*1000+q.a[1]*100+q.a[2]*10+q.z; }', 210, ""),
    ("init_member_arr_partial", 'struct Q{int a[3]; int z;};\nint main(void){ struct Q q = { {1}, 4 };'
                                ' return q.a[0]*1000+q.a[1]*100+q.a[2]*10+q.z; }', 236, ""),
    ("init_global_struct_flat", 'struct P{int x,y;}; struct Q{struct P p; int z;};\nstruct Q g = { 1, 2, 3 };\n'
                                'int main(void){ return g.p.x*100+g.p.y*10+g.z; }', 123, ""),
    ("init_global_2d_partial", 'int g[2][2] = { {1,2}, 3 };\nint main(void){'
                               ' return g[0][0]*1000+g[0][1]*100+g[1][0]*10+g[1][1]; }', 206, ""),
    ("init_nested_partial", 'int main(void){ int a[2][2][2] = { { {1,2}, {3,4} }, { 5 } };'
                            ' return a[1][0][0]*100+a[1][0][1]*10+a[1][1][0]; }', 244, ""),
    ("init_char_flat", 'int main(void){ char m[2][3] = { 65,66,67,68 };'
                       ' return m[0][0]+m[0][1]+m[0][2]+m[1][0]+m[1][1]; }', 10, ""),
    ("init_struct_val", 'struct P{int x,y;}; struct Q{struct P p; int z;};\n'
                        'int main(void){ struct P v = {7,8}; struct Q q = { v, 9 }; return q.p.x*100+q.p.y*10+q.z; }',
     21, ""),
    ("init_excess", 'int main(void){ int a[2] = { 1,2,3,4 }; return a[0]*10+a[1]; }', 12, "tcc_reject"),
    ("init_desig_mixed", 'struct P{int x,y;};\nint main(void){ struct P p = { .y = 5, 7 }; return p.x*10+p.y; }',
     5, "tcc_reject"),
    # 花括号子列表落在「槽内填到一半」的位置：`{ 1, {3,4} }` 作用于哪个子对象，clang 与 GCC 结论不同
    # （clang：{1,3,0,0}；GCC：{1,0},{3,4}）；tri-tcc 直接拒绝。
    # trirv_cc 取 clang 的读法——C11 6.7.9p17–20「下一个子对象」：{3,4} 是 a[0][1] 的花括号标量初始化式，
    # 多出的 4 不取。六项缺陷批 2（ADR-52，不变量 I-9）按这条规则重写了位置决策 init_slot_place。
    # 此前这里登记为 cc_diverge（trirv_cc = 10）：那是旧引擎「整体项落在槽中间就关掉当前槽」的行为，
    # 正是 DEF-INIT-STR-01 修掉的规则。批 2 改规则时本套不在定向清单里，是冷缓存全量（195 / 1）拦下的；
    # 二分：批 1（6df1b58）176 / 0，批 2（6d34fee）175 / 1。
    ("init_ambig_brace", 'int main(void){ int a[2][2] = { 1, {3,4} };'
                         ' return a[0][0]*1000+a[0][1]*100+a[1][0]*10+a[1][1]; }',
     20, "tcc_reject"),
    # char 数组的字符串在成员 / 元素位置
    ("init_str_member", 'struct S { char m[4]; int n; };\nint main(void){ struct S s = { "AB", 7 };'
                        ' return s.m[0]+s.m[1]+s.m[2]+s.m[3]+s.n; }', 138, ""),
    ("init_str_rows", 'int main(void){ char m[2][4] = { "ab", "cde" };'
                      ' return m[0][0]+m[0][1]+m[0][2]+m[1][0]+m[1][1]+m[1][2]+m[1][3]; }', 239, ""),
    ("init_str_rows_mixed", 'int main(void){ char m[3][4] = { "ab", { 65, 66 }, "xyz" };'
                            ' return m[0][0]+m[1][0]+m[1][1]+m[2][0]+m[2][2]+m[2][3]; }', 214, ""),
    ("init_str_member_arr", 'struct S { char m[4]; int n; };\nint main(void){ struct S a[2] = { { "xy", 1 },'
                            ' { "z", 2 } }; return a[0].m[0]+a[0].m[1]+a[0].n+a[1].m[0]+a[1].n; }', 110, ""),
    ("init_str_nonul", 'struct U { char m[2]; int n; };\nint main(void){ struct U u = { "ab", 4 };'
                       ' return u.m[0]+u.m[1]+u.n; }', 199, ""),
    ("init_str_compound", 'struct S { char m[4]; int n; };\nint main(void){ struct S s = (struct S){ "AB", 7 };'
                          ' struct S *p = (struct S[1]){ { "ab", 3 } };'
                          ' return s.m[1]+s.m[2]+s.n+p->m[0]+p->n; }', 173, ""),
    ("init_str_global_member", 'struct S { char m[4]; int n; };\nstruct S g = { "AB", 7 };\n'
                               'int main(void){ return g.m[0]+g.m[1]+g.m[2]+g.n; }', 138, ""),
    # 匿名 struct/union 成员：整体算一个初始化槽
    ("init_anon_union", 'struct S1 { int a; int b; };\nstruct S2 { int a; int b; union { int c; int d; };'
                        ' struct S1 s; };\nstruct S2 v = {1, 2, 3, {4, 5}};\n'
                        'int main(void){ if(v.a!=1) return 1; if(v.b!=2) return 2; if(v.c!=3||v.d!=3) return 3;'
                        ' if(v.s.a!=4) return 4; if(v.s.b!=5) return 5; return 0; }', 0, ""),
    ("init_anon_struct", 'struct S3 { int a; struct { int x; int y; }; union { int c; long long d; }; };\n'
                         'struct S3 g = { 1, 2, 3, 4 };\nstruct S3 h = { .a = 9, .x = 7 };\n'
                         'int main(void){ struct S3 v = { 1, 2, 3, 4 }; if(v.x!=2||v.y!=3||v.d!=4) return 1;'
                         ' if(g.a!=1||g.x!=2||g.y!=3||g.c!=4) return 2;'
                         ' if(h.a!=9||h.x!=7||h.y!=0||h.d!=0) return 3; return 0; }', 0, ""),
    # ---- 负例：三列都必须编不过 ----
    ("neg_static_assert_false", '_Static_assert(0, "x");\nint main(void){ return 0; }', "", "all_reject"),
    ("neg_static_assert_arith", 'enum { E = 1 };\n_Static_assert(E == 2, "x");\nint main(void){ return 0; }',
     "", "all_reject"),
    ("neg_static_assert_in_fn", 'int main(void){ _Static_assert(1 == 2); return 0; }', "", "all_reject"),
    ("neg_static_assert_kw", 'static_assert(2 < 1, "x");\nint main(void){ return 0; }', "", "all_reject"),
    ("neg_generic_no_match", 'int main(void){ return _Generic(1L, int: 1); }', "", "all_reject"),
]


def _exit(code):
    return code & 0xFF


def _vm_exit(path):
    r = subprocess.run([VM, "-m", "50000000", path], cwd=ROOT, capture_output=True, text=True, timeout=120)
    return _exit(r.returncode)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-300:]) if detail else ""))

    if os.environ.get("TRV_CC_BIN"):
        cc = os.environ["TRV_CC_BIN"]
    else:
        from _build_cache import build_host_cc
        cc = build_host_cc()
    have_tcc = os.path.exists(TCC)
    d = _bootstrap.project_tmp("c23_features")
    os.makedirs(d, exist_ok=True)
    for name, src, want, flags in CASES:
        path = os.path.join(d, name + ".c")
        with open(path, "w") as f:
            f.write(src + "\n")
        rel = os.path.relpath(path, ROOT)
        # 宿主 clang -std=c23
        exe = os.path.join(d, name + ".host")
        r = subprocess.run(["/usr/bin/clang", "-std=c23", "-pedantic", "-w", "-o", exe, rel],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        host = _exit(subprocess.run([exe], capture_output=True, timeout=60).returncode) if r.returncode == 0 else None
        # trirv_cc → VM
        out = os.path.join(d, name + ".cc.trv")
        r = subprocess.run([cc, rel, os.path.relpath(out, ROOT), "-I", "cpp/c/port", "-I", "cc"],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        ccmsg = (r.stdout or "") + (r.stderr or "")
        ccval = _vm_exit(out) if r.returncode == 0 and os.path.exists(out) else None
        # tri-tcc → VM
        tval = tmsg = None
        if have_tcc:
            tout = os.path.join(d, name + ".tcc.bin")
            r = subprocess.run([os.path.relpath(TCC, ROOT)] + TCC_FLAGS + [rel] + TCC_LIBS
                               + ["-o", os.path.relpath(tout, ROOT)],
                               cwd=ROOT, capture_output=True, text=True, timeout=120)
            tmsg = (r.stdout or "") + (r.stderr or "")
            tval = _vm_exit(tout) if r.returncode == 0 and os.path.exists(tout) else None
        if flags == "all_reject":
            check("%s：三列都编不过（clang=%s trirv_cc=%s tri-tcc=%s）" % (name, host, ccval, tval),
                  host is None and ccval is None and tval is None)
            continue
        if flags == "cc_reject":
            wexit, wsub = want                  # (clang/tri-tcc 的退出码, trirv_cc 诊断须含的子串)
            check("%s：trirv_cc 诚实拒绝（诊断含 %r）" % (name, wsub), ccval is None and wsub in ccmsg,
                  ccmsg.strip()[-200:])
            check("%s：clang / tri-tcc = %d（clang=%s tri-tcc=%s）" % (name, wexit, host, tval),
                  host == wexit and tval == wexit)
            continue
        if flags == "cc_diverge":
            check("%s：已知分歧（clang=%s trirv_cc=%s tri-tcc 拒绝=%s）" % (name, host, ccval, tval),
                  host == want["clang"] and ccval == want["trirv_cc"] and tval is None)
            continue
        want_cc = want
        check("%s：clang = %d（得 %s）" % (name, want, host), host == want)
        check("%s：trirv_cc = %d（得 %s）%s" % (name, want_cc, ccval, ccmsg.strip()[-160:] if ccval != want_cc else ""),
              ccval == want_cc)
        if have_tcc:
            if flags == "tcc_reject":
                check("%s：tri-tcc 自身拒绝（登记）= %s" % (name, tval), tval is None)
            else:
                check("%s：tri-tcc = %d（得 %s）" % (name, want, tval), tval == want)
    if not have_tcc:
        print("SKIP tri-tcc 列：%s 未构建" % os.path.relpath(TCC, ROOT))
    print("C23 精选特性三列差分：", "%d PASS / %d FAIL（%d 例）" % (ok, bad, len(CASES)))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
