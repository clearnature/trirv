#!/usr/bin/env python3
"""W2.4-F4 类型关口锁：cc/hir.c 的 T6 / T7 / T8 / T12。

探针直接构造 HirNode（不经 C 前端），逐条断言：
  T6 H_LOAD / H_S_STORE 的地址须为指针、取值类型与指针基类型相容、宽度有效；
  T7 H_CALL 签名已知（fty 非空）时实参个数与类型匹配、变参额外实参须已做默认提升；
  T8 H_CALL 返回聚合体且 sret_buf 非空时须为 H_FRAME 且槽类型等于返回类型（装载器在 verify 后填缓冲，空值放行）；
  T12 H_CONST 的值须落在 ty 的值域内；浮点常量须为合法 TF45 raw（非负且 < 3^45）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC

ROOT = _bootstrap._R

PROBE = r'''
#include <stdio.h>
#include <string.h>
#include "wide.h"
#include "arena.h"
#include "type.h"
#include "hir.h"

static int has(const char *tag, int got, int want_bad) {
    printf("%s %d\n", tag, got > 0 ? 1 : 0);
    return (got > 0) == (want_bad != 0);
}

int main(void) {
    TypeCtx *ty = type_ctx_new(NULL);
    HirCtx *hc = hir_ctx_new(ty);
    HirWord w;
    memset(&w, 0, sizeof w);
    Type *it = type_basic(ty, TY_INT);
    Type *ut = type_basic(ty, TY_UINT);
    Type *ch = type_basic(ty, TY_CHAR);
    Type *db = type_basic(ty, TY_DOUBLE);
    Type *pt = type_ptr(ty, it, 0);
    Type *pdb = type_ptr(ty, db, 0);
    Type *vd = type_basic(ty, TY_VOID);
    Type *params[1];
    Type *fty;
    TypeField fld[1];
    Type *st;
    Type *fty_st;
    HirFunction fn;
    HirNode *one, *frame, *frame_d, *ld, *stn, *badaddr, *val, *dval;
    HirNode *callee, *args[2], *call, *sb, *sb_sym;
    HirSlot slot0;
    int ok = 1;

    memset(&fn, 0, sizeof fn);
    params[0] = it;
    fty = type_func(ty, it, params, 1, 0);
    one = hir_const(hc, it, w);
    frame = hir_frame(hc, 0); frame->ty = pt;
    frame_d = hir_frame(hc, 0); frame_d->ty = pdb;
    val = hir_const(hc, it, w);
    dval = hir_const(hc, db, w);
    badaddr = hir_const(hc, it, w);
    slot0.ty = it; slot0.kind = H_SLOT_LOCAL; slot0.align = 9;
    fn.slots = &slot0; fn.nslots = 1; fn.fty = type_func(ty, it, NULL, 0, 0);

    /* T6: valid load via pointer */
    ld = hir_load(hc, it, 0, frame);
    fn.body = hir_stmt(hc, H_S_EVAL, ld, NULL, NULL);
    ok &= has("T6_load_ok", hir_verify(&fn, NULL), 0);
    /* T6: load from non-pointer */
    ld = hir_load(hc, it, 0, badaddr);
    fn.body = hir_stmt(hc, H_S_EVAL, ld, NULL, NULL);
    ok &= has("T6_load_bad_addr", hir_verify(&fn, NULL), 1);
    /* T6: load width/type mismatch (aggregate load is H_S_COPY territory) */
    {
        TypeField bf[1];
        Type *bst;
        bf[0].name = "x"; bf[0].type = it; bf[0].offset = 0; bf[0].bit_pos = 0; bf[0].bit_size = 0;
        bst = type_struct(ty, "BX", 0, bf, 1, 1);
        ld = hir_load(hc, bst, 0, frame);
        fn.body = hir_stmt(hc, H_S_EVAL, ld, NULL, NULL);
        ok &= has("T6_load_bad_ty", hir_verify(&fn, NULL), 1);
    }

    /* T6: valid store via pointer */
    stn = hir_stmt(hc, H_S_STORE, frame, val, NULL);
    fn.body = stn;
    ok &= has("T6_store_ok", hir_verify(&fn, NULL), 0);
    /* T6: store with n->ty set matching */
    stn = hir_stmt(hc, H_S_STORE, frame, val, NULL); stn->ty = it;
    fn.body = stn;
    ok &= has("T6_store_ok_ty", hir_verify(&fn, NULL), 0);
    /* T6: store to non-pointer */
    stn = hir_stmt(hc, H_S_STORE, badaddr, val, NULL);
    fn.body = stn;
    ok &= has("T6_store_bad_addr", hir_verify(&fn, NULL), 1);
    /* T6: store value type mismatch */
    stn = hir_stmt(hc, H_S_STORE, frame, dval, NULL);
    fn.body = stn;
    ok &= has("T6_store_bad_ty", hir_verify(&fn, NULL), 1);

    /* T7: valid direct call with known signature */
    callee = hir_sym(hc, "f", w); callee->ty = type_ptr(ty, fty, 0);
    args[0] = one; args[1] = one;
    call = hir_call(hc, fty, callee, NULL, args, 1);
    fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
    ok &= has("T7_call_ok", hir_verify(&fn, NULL), 0);
    /* T7: too few args */
    call = hir_call(hc, fty, callee, NULL, args, 0);
    fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
    ok &= has("T7_call_bad_nargs", hir_verify(&fn, NULL), 1);
    /* T7: wrong arg type */
    args[0] = dval;
    call = hir_call(hc, fty, callee, NULL, args, 1);
    fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
    ok &= has("T7_call_bad_argty", hir_verify(&fn, NULL), 1);
    /* T7: unknown signature (fty NULL) is skipped */
    args[0] = one;
    call = hir_call(hc, NULL, callee, NULL, args, 1); call->ty = it;
    fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
    ok &= has("T7_call_unknown_ok", hir_verify(&fn, NULL), 0);
    /* T7: variadic extra arg must be default-promoted (int ok, char bad) */
    {
        Type *vfty = type_func(ty, it, params, 1, 1);
        call = hir_call(hc, vfty, callee, NULL, args, 1);
        args[1] = hir_const(hc, it, w);
        call = hir_call(hc, vfty, callee, NULL, args, 2);
        fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
        ok &= has("T7_variadic_ok", hir_verify(&fn, NULL), 0);
        args[1] = hir_const(hc, ch, w);
        call = hir_call(hc, vfty, callee, NULL, args, 2);
        fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
        ok &= has("T7_variadic_bad_promote", hir_verify(&fn, NULL), 1);
    }

    /* T8: aggregate return with valid sret H_FRAME slot */
    fld[0].name = "x"; fld[0].type = it; fld[0].offset = 0; fld[0].bit_pos = 0; fld[0].bit_size = 0;
    st = type_struct(ty, "S", 0, fld, 1, 1);
    fty_st = type_func(ty, st, NULL, 0, 0);
    {
        HirSlot slots[2];
        slots[0].ty = st; slots[0].kind = H_SLOT_LOCAL; slots[0].align = 9;
        slots[1].ty = it; slots[1].kind = H_SLOT_LOCAL; slots[1].align = 9;
        fn.slots = slots; fn.nslots = 2; fn.fty = fty_st;
        sb = hir_frame(hc, 0); sb->ty = type_ptr(ty, st, 0);
        callee = hir_sym(hc, "g", w); callee->ty = type_ptr(ty, fty_st, 0);
        call = hir_call(hc, fty_st, callee, sb, NULL, 0);
        fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
        ok &= has("T8_sret_ok", hir_verify(&fn, NULL), 0);
        /* sret_buf non-frame */
        sb_sym = hir_sym(hc, "buf", w); sb_sym->ty = type_ptr(ty, st, 0);
        call = hir_call(hc, fty_st, callee, sb_sym, NULL, 0);
        fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
        ok &= has("T8_sret_bad_shape", hir_verify(&fn, NULL), 1);
        /* sret slot type mismatch */
        sb = hir_frame(hc, 1); sb->ty = type_ptr(ty, st, 0);
        call = hir_call(hc, fty_st, callee, sb, NULL, 0);
        fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
        ok &= has("T8_sret_bad_slot", hir_verify(&fn, NULL), 1);
        /* loader-stage: sret_buf NULL accepted (consumer fills it later) */
        call = hir_call(hc, fty_st, callee, NULL, NULL, 0);
        fn.body = hir_stmt(hc, H_S_EVAL, call, NULL, NULL);
        ok &= has("T8_sret_null_loader_ok", hir_verify(&fn, NULL), 0);
        fn.slots = &slot0; fn.nslots = 1; fn.fty = type_func(ty, it, NULL, 0, 0);
    }

    /* T12: integer constants in range */
    {
        HirWord bad;
        one = hir_const(hc, it, w);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_int_ok", hir_verify(&fn, NULL), 0);
        memset(&bad, 0, sizeof bad); bad.neg = 1; bad.lo = 7;
        one = hir_const(hc, it, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_int_neg_ok", hir_verify(&fn, NULL), 0);
        memset(&bad, 0, sizeof bad); bad.hi = 1000;
        one = hir_const(hc, it, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_int_over", hir_verify(&fn, NULL), 1);
        /* char range 0..242 */
        memset(&bad, 0, sizeof bad); bad.lo = 243;
        one = hir_const(hc, ch, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_char_over", hir_verify(&fn, NULL), 1);
        /* unsigned integer must be non-negative */
        memset(&bad, 0, sizeof bad); bad.neg = 1; bad.lo = 1;
        one = hir_const(hc, ut, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_uint_neg", hir_verify(&fn, NULL), 1);
        /* float raw valid 0, invalid negative / >=3^45 */
        memset(&bad, 0, sizeof bad); bad.lo = 123;
        one = hir_const(hc, db, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_float_ok", hir_verify(&fn, NULL), 0);
        memset(&bad, 0, sizeof bad); bad.neg = 1; bad.lo = 1;
        one = hir_const(hc, db, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_float_neg", hir_verify(&fn, NULL), 1);
        memset(&bad, 0, sizeof bad); bad.hi = 161;
        one = hir_const(hc, db, bad);
        fn.body = hir_stmt(hc, H_S_EVAL, one, NULL, NULL);
        ok &= has("T12_float_over", hir_verify(&fn, NULL), 1);
    }

    printf("F4_SUMMARY %d\n", ok);
    return ok ? 0 : 1;
}
'''


def main():
    d = os.path.join(_bootstrap.run_dir(), "hir_f4")
    os.makedirs(d, exist_ok=True)
    src = os.path.join(d, "probe.c")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write(PROBE)
    exe = os.path.join(d, "probe")
    cmd = [HOSTCC, "-std=gnu11", "-O2", "-I", os.path.join(ROOT, "cc"),
           "-I", os.path.join(ROOT, "cpp", "c", "port_host")]
    cmd += list(HOST_STDCKDINT_INC) + ["-o", exe, src,
           os.path.join(ROOT, "cc", "hir.c"), os.path.join(ROOT, "cc", "type.c"),
           os.path.join(ROOT, "cc", "arena.c")]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    if r.returncode != 0:
        print("FAIL 探针构建失败:", (r.stdout + r.stderr)[-600:])
        return 1
    rr = subprocess.run([exe], capture_output=True, text=True, timeout=120)
    print(rr.stdout.strip())
    if rr.returncode != 0:
        print("F4 类型关口锁：FAIL")
        return 1
    print("F4 类型关口锁：PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
