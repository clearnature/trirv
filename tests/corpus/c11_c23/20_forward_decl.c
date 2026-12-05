/* C89 起的前向声明 + 自引用指针 + 不完整类型只能经指针使用 */
struct Node;
typedef struct Node NodeRef;
struct Node { int v; struct Node *next; };
union Val;
union Val { int i; char c[4]; };
struct Opaque;
extern struct Opaque *make(void);
struct Opaque { int a; };
static struct Opaque inst = { 7 };
struct Opaque *make(void) { return &inst; }
int main(void) {
    NodeRef a, b;
    union Val v;
    a.v = 1; b.v = 2; a.next = &b; b.next = 0;
    if (a.next->v != 2 || a.next->next != 0) return 1;
    v.i = 0; v.c[0] = 3; if (v.c[0] != 3) return 2;
    if (make()->a != 7) return 3;
    { struct Node; }                       /* 块内前向声明 */
    return 0;
}
