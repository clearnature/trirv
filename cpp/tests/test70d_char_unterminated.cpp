// test70d_char_unterminated —— 第一档反例：未闭合字符字面量（行尾无 '）
int main() {
    char c = 'a
    ;
    return c;
}
