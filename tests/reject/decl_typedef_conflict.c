// expect-error: typedef `Id` is redefined with a different type
// Repeating a typedef with the same type is allowed (headers do it); changing it is not
typedef int Id;
typedef int Id;
typedef long Id;

int main(void) {
    return 0;
}
