// expect-error: dereference of `head`, which may be null
// expect-note: global pointer `head` is null until it is set, and any function may reset it
// A global pointer starts out null and any call may change it, so it can only be used
// through a local copy that has been checked.
struct Node { int value; };
struct Node *head;

int main() {
    return head->value;
}
