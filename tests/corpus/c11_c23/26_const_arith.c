/* 整型常量表达式的算术：编译期折叠（枚举 / _Static_assert）必须与运行期结果一致。
   这里只放范围内的用例——宿主与 trirv_cc 语义相同；tri-tcc 不认常量表达式里的 ~
   （expectations.json 里登记为 tri-tcc 专属拒绝）。45-trit 回绕边界另见
   tests/trirv_cc_const_eval.py（以 VM 运行期作 oracle）。 */
long long id(long long x){ return x; }
enum { E0 = 1 + 2 * 3, E1 = -E0, E2 = ~E0, E3 = E0 * 7 + 1, E4 = 29 % 4, E5 = E3 / 2 };
_Static_assert(E0 == 7, "add/mul");
_Static_assert(E1 == -7, "unary minus");
_Static_assert(E2 == -8, "bitwise not");
_Static_assert(E5 == 25, "division");
_Static_assert(E4 == 1, "remainder");
_Static_assert((E0 + E1) * 3 == 0, "parentheses");
int main(void) {
    if (E0 != id(1) + id(2) * id(3)) return 1;
    if (E1 != -id(7)) return 2;
    if (E2 != ~id(7)) return 3;
    if (E5 != (id(7) * id(7) + 1) / id(2)) return 4;
    if (E4 != id(29) % id(4)) return 5;
    return 0;
}
