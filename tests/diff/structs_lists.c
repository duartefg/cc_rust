// Structs, typedefs, and a heap-allocated linked list with explicit frees.
int printf(const char *fmt, ...);
void *malloc(int size);
void free(void *p);

struct Node {
    int value;
    struct Node *next;
};

typedef struct Node Node;

struct Vec2 {
    double x;
    double y;
};

struct Rect {
    struct Vec2 min;
    struct Vec2 max;
    int id;
};

Node *push_front(Node *head, int value) {
    Node *n = malloc(16);
    if (!n) return head;
    n->value = value;
    n->next = head;
    return n;
}

int list_sum(Node *head) {
    int s = 0;
    Node *cur = head;
    while (cur != 0) {
        s += cur->value;
        cur = cur->next;
    }
    return s;
}

Node *list_reverse(Node *head) {
    Node *prev = 0;
    while (head != 0) {
        Node *next = head->next;
        head->next = prev;
        prev = head;
        head = next;
    }
    return prev;
}

void list_free(Node *head) {
    while (head != 0) {
        Node *next = head->next;
        free(head);
        head = next;
    }
}

double rect_area(struct Rect *r) {
    return (r->max.x - r->min.x) * (r->max.y - r->min.y);
}

int main() {
    Node *list = 0;
    for (int i = 1; i <= 6; i++) {
        list = push_front(list, i * i);
    }
    if (!list) return 1;   // the loop could run zero times, as far as the checker knows
    printf("sum=%d first=%d\n", list_sum(list), list->value);
    list = list_reverse(list);
    printf("after reverse first=%d second=%d\n", list->value, list->next->value);
    list_free(list);

    struct Rect r;
    r.min.x = 1.5;
    r.min.y = -2.0;
    r.max.x = 4.0;
    r.max.y = 3.25;
    r.id = 9;
    struct Rect copy = r;
    copy.max.x = 10.0;
    printf("area=%.4f copy_area=%.4f id=%d\n", rect_area(&r), rect_area(&copy), copy.id);
    return 0;
}
