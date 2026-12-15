/*
 * Clean authentication program for the Ken Thompson "Trusting Trust" + DDC experiment.
 * There is NO backdoor anywhere in this source file.
 */

int streq(char *a, char *b) {
    for (int i = 0; ; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
    }
}

void print_str(char *s) {
    for (int i = 0; s[i] != 0; i++) {
        putc(s[i]);
    }
}

int check_auth(char *pw) {
    if (streq(pw, "s3cr3t")) return 1;
    return 0;
}

int main() {
    char buf[64];
    int len = 0;
    int c = 0;
    while ((c = getc()) >= 0 && c != '\n' && c != '\r' && len < 63) {
        buf[len] = c;
        len++;
    }
    buf[len] = 0;

    if (check_auth(buf)) {
        print_str("ACCESS GRANTED\n");
        return 0;
    }
    print_str("ACCESS DENIED\n");
    return 1;
}
