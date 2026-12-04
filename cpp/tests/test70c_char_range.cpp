// test70c_char_range —— 第一档反例：字符字面量须在 char 值域内（0..242）
int main() {
    char lo = '\x7f';      // 127：合法
    char hi = '\xff';      // LexError：255 超出 char 值域（243 回绕）
    return lo + hi;
}
