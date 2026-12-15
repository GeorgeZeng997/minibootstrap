/*
 * MiniLZ77 — Real lossless LZ77 sliding-window compressor & decompressor
 * Written in MiniC-2 (using typedef, struct, unsigned/const qualifiers).
 */

typedef int i32;
typedef char u8;

struct Token {
    int dist; /* 0 = literal in `lit`, >0 = back-reference of length `len` */
    int len;
    int lit;
};

struct Token tokens[512];
u8 decomp[1024];

void print_str(const char *s) {
    for (int i = 0; s[i] != 0; i++) putc(s[i]);
}

void print_int(int n) {
    if (n < 0) { putc('-'); n = -n; }
    if (n >= 10) print_int(n / 10);
    putc('0' + (n % 10));
}

int str_len(const char *s) {
    int n = 0;
    while (s[n] != 0) n++;
    return n;
}

int lz77_compress(const char *in, int n) {
    int tcnt = 0;
    int pos = 0;
    while (pos < n) {
        int best_dist = 0;
        int best_len = 0;
        int win_start = (pos > 64) ? (pos - 64) : 0;
        for (int s = win_start; s < pos; s++) {
            int l = 0;
            while (pos + l < n && l < 32 && in[s + l] == in[pos + l]) {
                l++;
            }
            if (l > best_len) {
                best_len = l;
                best_dist = pos - s;
            }
        }
        if (best_len >= 3) {
            tokens[tcnt].dist = best_dist;
            tokens[tcnt].len = best_len;
            tokens[tcnt].lit = 0;
            tcnt++;
            pos += best_len;
        } else {
            tokens[tcnt].dist = 0;
            tokens[tcnt].len = 1;
            tokens[tcnt].lit = in[pos];
            tcnt++;
            pos++;
        }
    }
    return tcnt;
}

int lz77_decompress(int tcnt, u8 *out) {
    int pos = 0;
    for (int i = 0; i < tcnt; i++) {
        if (tokens[i].dist == 0) {
            out[pos] = tokens[i].lit;
            pos++;
        } else {
            int start = pos - tokens[i].dist;
            for (int k = 0; k < tokens[i].len; k++) {
                out[pos] = out[start + k];
                pos++;
            }
        }
    }
    out[pos] = 0;
    return pos;
}

int main() {
    const char *sample = "bootstrapping_from_124_bytes_bootstrapping_from_124_bytes_minibootstrap_minibootstrap!";
    i32 orig_len = str_len(sample);
    i32 ntok = lz77_compress(sample, orig_len);
    i32 out_len = lz77_decompress(ntok, decomp);

    if (out_len != orig_len) return 1;
    for (int i = 0; i < orig_len; i++) {
        if (decomp[i] != sample[i]) return 2;
    }

    print_str("LZ77 orig="); print_int(orig_len);
    print_str(" tokens="); print_int(ntok);
    print_str(" roundtrip=OK\n");

    if (ntok >= orig_len) return 3; /* must actually compress! */
    return ntok;
}
