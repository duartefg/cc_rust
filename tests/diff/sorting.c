// Sorting and searching over arrays and pointers.
int printf(const char *fmt, ...);

void insertion_sort(int *a, int n) {
    for (int i = 1; i < n; i++) {
        int key = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > key) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = key;
    }
}

void quick_sort(int *a, int lo, int hi) {
    if (lo >= hi) return;
    int pivot = a[(lo + hi) / 2];
    int i = lo;
    int j = hi;
    while (i <= j) {
        while (a[i] < pivot) i++;
        while (a[j] > pivot) j--;
        if (i <= j) {
            int t = a[i];
            a[i] = a[j];
            a[j] = t;
            i++;
            j--;
        }
    }
    quick_sort(a, lo, j);
    quick_sort(a, i, hi);
}

int binary_search(int *a, int n, int target) {
    int lo = 0;
    int hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (a[mid] == target) return mid;
        if (a[mid] < target) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

void print_array(const char *label, int *a, int n) {
    printf("%s:", label);
    for (int i = 0; i < n; i++) {
        printf(" %d", a[i]);
    }
    printf("\n");
}

int main() {
    int a[12];
    int b[12];
    int seed = 12345;
    for (int i = 0; i < 12; i++) {
        seed = (seed * 1103 + 4021) % 10007;
        a[i] = seed % 100 - 50;
        b[i] = a[i];
    }
    print_array("input", a, 12);
    insertion_sort(a, 12);
    print_array("insertion", a, 12);
    quick_sort(b, 0, 11);
    print_array("quick", b, 12);
    int same = 1;
    for (int i = 0; i < 12; i++) {
        if (a[i] != b[i]) same = 0;
    }
    printf("same=%d find(%d)=%d find(1000)=%d\n", same, a[7], binary_search(a, 12, a[7]),
           binary_search(a, 12, 1000));
    return a[0] < 0;
}
