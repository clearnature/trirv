/* char 数组的字符串初始化在成员 / 元素位置（C99 6.7.8p13–14）：逐字符拷入 + 尾部补 NUL。
   trirv_cc 此前只在顶层声明处理；成员位置把串【地址】整字存进首元素
   （VM 实测 `{ "AB", 7 }` 得 85 0 0 0 7，应为 65 66 0 0 7）。期望值是 ASCII 码，与目标无关。 */
struct S { char m[4]; int n; };
struct T { char name[3]; char tail[4]; };
struct U { char m[2]; int n; };
int main(void) {
    { struct S s = { "AB", 7 };
      if (s.m[0] != 65 || s.m[1] != 66 || s.m[2] != 0 || s.m[3] != 0 || s.n != 7) return 1; }
    { struct S a[2] = { { "xy", 1 }, { "z", 2 } };
      if (a[0].m[0] != 120 || a[0].m[1] != 121 || a[0].n != 1 || a[1].m[0] != 122 || a[1].n != 2) return 2; }
    { char m[2][4] = { "ab", "cde" };
      if (m[0][0] != 97 || m[0][1] != 98 || m[0][2] != 0 || m[1][2] != 101 || m[1][3] != 0) return 3; }
    { struct T t = { "hi", "abc" };
      if (t.name[0] != 104 || t.name[1] != 105 || t.name[2] != 0 || t.tail[0] != 97 || t.tail[3] != 0) return 4; }
    { struct S *p = (struct S[1]){ { "AB", 7 } }; if (p->m[1] != 66 || p->m[3] != 0 || p->n != 7) return 5; }
    { struct S s = (struct S){ "AB", 7 }; if (s.m[1] != 66 || s.m[2] != 0 || s.n != 7) return 6; }
    /* 无 NUL 形态：串长恰等于数组长度，不补零 */
    { struct U u = { "ab", 4 }; if (u.m[0] != 97 || u.m[1] != 98 || u.n != 4) return 7; }
    return 0;
}
