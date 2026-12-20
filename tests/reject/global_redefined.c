// expect-error: `total` is already defined as a global variable
int total;
int total = 5;

int main() {
    return total;
}
