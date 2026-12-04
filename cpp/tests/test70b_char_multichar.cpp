// test70b_char_multichar —— 第一档反例：多字符字面量=子集外
int main() {
    int x = 'ab';          // LexError：字符字面量须为单字符
    return x;
}
