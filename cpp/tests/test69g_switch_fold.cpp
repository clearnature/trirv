// test69g_switch_fold —— 第一档反例：case 标签含运行期成分 / 位运算=非常量
int k = 3;
int main() {
    int s = 0;
    switch (s) {
    case k & 1:        // E0：位运算不折叠（后端逐 trit 语义，前端按二进制折叠会错码）
        s += 1;
        break;
    case 4 / 0:        // E0：除零非常量
        s += 2;
        break;
    default:
        break;
    }
    return s;
}
