_Alignas(9) static int a9;
_Alignas(16) static int a16;
_Alignas(8) static char c8;
_Alignas(3) static char c3;
struct S { char c; _Alignas(8) char x; char y; };
struct T { char c; _Alignas(9) char x; };
int main(void) {
    struct S s;
    struct T t;
    if (_Alignof(int) != 9) return 1;
    if (((long)&a9) % 9 != 0) return 2;
    if (((long)&a16) % 144 != 0) return 3;      /* lcm(9,16) */
    if (((long)&c8) % 8 != 0) return 4;
    if (((long)&c3) % 3 != 0) return 5;
    if (((long)&s.x - (long)&s) != 72) return 6; /* lcm(9,8) */
    if (((long)&t.x - (long)&t) != 9) return 7;
    if (sizeof(struct S) % 8 != 0) return 8;
    if (sizeof(struct T) % 9 != 0) return 9;
    return 0;
}
