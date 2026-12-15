/* Quicksort in MiniC-1 — compiled by bootstrapped c1! */
#define N 10

int data[10];

void print_int(int n) {
    if (n < 0) {
        putc('-');
        n = -n;
    }
    if (n >= 10) print_int(n / 10);
    putc('0' + (n % 10));
}

void swap(int i, int j) {
    int t = data[i];
    data[i] = data[j];
    data[j] = t;
}

void qsort(int lo, int hi) {
    if (lo >= hi) return;
    int pivot = data[hi];
    int i = lo;
    for (int j = lo; j < hi; j++) {
        if (data[j] < pivot) {
            swap(i, j);
            i++;
        }
    }
    swap(i, hi);
    qsort(lo, i - 1);
    qsort(i + 1, hi);
}

int main() {
    data[0] = 42; data[1] = 7;  data[2] = 19; data[3] = 3;  data[4] = 99;
    data[5] = 1;  data[6] = 55; data[7] = 12; data[8] = 8;  data[9] = 31;

    qsort(0, N - 1);

    for (int i = 0; i < N; i++) {
        if (i > 0) putc(' ');
        print_int(data[i]);
    }
    putc('\n');

    /* Verify sorted & return sum of first and last */
    for (int i = 1; i < N; i++) {
        if (data[i] < data[i - 1]) return 1;
    }
    return data[0] + data[N - 1]; /* 1 + 99 = 100 */
}
