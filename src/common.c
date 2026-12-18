#include "common.h"
#include <limits.h>
#include <errno.h>

int digits(const char *s) { return *s && strspn(s, "0123456789") == strlen(s); }
int phone_ok(const char *s) { return *s == '1' && strlen(s) == 11 && digits(s); }

/* 必须吃完整个字段，避免把 2件、2.5 等误读成数量 2。 */
int number(const Req *r, const char *key, int fallback) {
    const char *s = field(r, key);
    if (!digits(s)) return fallback;
    errno = 0;
    long n = strtol(s, NULL, 10);
    return errno || n > INT_MAX ? fallback : (int)n;
}

/* 金额只接受普通十进制和至多两位小数；实际扣款在 SQL 中按 DECIMAL 计算。 */
double money(const char *s) {
    const char *end = s + strspn(s, "0123456789");
    if (end == s || (*end && (*end != '.' || !digits(end + 1) || strlen(end + 1) > 2))) return -1;
    double value = strtod(s, NULL);
    return value < 100000000 ? value : -1;
}

int valid_time(const char *s) {
    return strlen(s) == 5 && s[2] == ':' && strspn(s, "0123456789") == 2 && digits(s + 3)
        && atoi(s) < 24 && atoi(s + 3) < 60;
}

int valid_date(const char *s) {
    if (strlen(s) != 10 || s[4] != '-' || s[7] != '-' || !digits(s+8) ||
        strspn(s, "0123456789") != 4 || strspn(s+5, "0123456789") != 2) return 0;
    int y = atoi(s), m = atoi(s+5), d = atoi(s+8);
    if (y < 2000 || y > 2100 || m < 1 || m > 12) return 0;
    int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y % 4 == 0 && (y % 100 || y % 400 == 0)) days[2]++;
    return d > 0 && d <= days[m];
}

const char *date_at(int offset, const char *format) {
    static char pool[4][32];
    static unsigned cursor;
    char *out = pool[cursor++ % 4];
    time_t t = time(NULL) + offset;
    strftime(out, 32, format, localtime(&t));
    return out;
}
