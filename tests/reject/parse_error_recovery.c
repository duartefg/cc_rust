// expect-error: expected type specifier
// expect-error: expected expression
// expect-error: expected type specifier
// Stray tokens where no declaration, field or statement can start used to make the
// parser loop forever; every list-parsing loop now skips a token it cannot use.
struct Point { int x; ) int y; };

int helper() {
    switch (1) {
        case 1: ) ;
    }
    return 0;
}
;   // A stray `;` at file scope is fine, as in gcc
) int main() {
    return 0;
}
