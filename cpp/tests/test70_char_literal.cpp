// test70_char_literal —— 2026-12-05 第一档：字符字面量 'a' '\n' '\0' '\x41' '\101' '\\'
int code(char c) { return c; }
int main() {
    char a = 'A';
    char nl = '\n';
    char z = '\0';
    char tab = '\t';
    char bs = '\\';
    char sq = '\'';
    char hex = '\x41';
    char oct = '\101';
    char del = '\x7f';             // 127：char 值域 0..242 内
    char tilde = '~';              // 126
    int x = a + 1;
    int ok = (a == 65) + (nl == 10) + (z == 0) + (tab == 9) + (bs == 92) + (sq == 39);
    ok += (hex == 'A') + (oct == 'A') + (x == 66) + (code('z') == 122);
    ok += (del == 127) + (tilde == 126) + ('z' == 122);
    return ok * 10 + a % 10;     // ok = 10 → 100 + 5
}
