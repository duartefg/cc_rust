// expect-error: `total` is already defined as a global variable
// expect-error: `limit` is already defined as a global variable
// A global variable may be declared without a value any number of times, but given one
// only once
int total = 1;
int total = 5;

static int limit = 3;
static int limit;
static int limit = 3;

int main() {
    return total + limit;
}
