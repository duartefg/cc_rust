// expect-error: dereference of null pointer `cur`
struct Node { int value; struct Node *next; };
int last(struct Node *head) {
    struct Node *cur = head;
    while (cur != 0) {
        cur = cur->next;
    }
    return cur->value;   // the loop only ends when `cur` is null
}
int main() {
    return 0;
}
