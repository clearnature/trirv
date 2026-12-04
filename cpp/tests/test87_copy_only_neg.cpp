struct K { int i; K(const K &o) : i(o.i) {} };
int main() {
    K k;
    return k.i;
}
