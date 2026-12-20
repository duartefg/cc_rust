// expect-exit: 42
// A global pointer is usable through a checked local copy, and globals keep their
// values across calls.
int answer = 40;
int *slot;
int calls;

void point_at_answer(void) {
    slot = &answer;
    calls++;
}

int main() {
    point_at_answer();
    point_at_answer();
    int *p = slot;
    if (!p) return 1;
    *p = *p + calls;
    return answer;
}
