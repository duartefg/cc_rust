// expect-error: dereference of `E.row`, which may be null
// expect-error: call through `E.ops.open`, which may be null
// expect-error: dereference of `E.row`, which may be null
// The member is named, and each function reports a pointer once.
struct Row { int size, idx; };
struct Ops { int id; void (*open)(void); };
struct { int n; struct Row *row; struct Ops ops; } E;
void first(int at) {
    E.row[at].size = 1;
    E.row[at].idx = at;
    E.ops.open();
    E.ops.open();
    for (int i = 0; i < E.n; i++) E.row[i].idx++;
}
int second(void) { return E.row->size + E.row->idx; }
int main(void) { return 0; }
