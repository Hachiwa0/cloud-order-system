/* common.c —— 通用小工具实现 */
#include "common.h"

AppCfg g_cfg;

long num_or(const char *s, long def)
{
    if (!s || !s[0]) return def;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    return end && end != s ? v : def;
}

double fnum_or(const char *s, double def)
{
    if (!s || !s[0]) return def;
    char *end = NULL;
    double v = strtod(s, &end);
    return end && end != s ? v : def;
}

void fmt_now(char *buf, size_t n)
{
    time_t t = time(NULL);
    strftime(buf, n, "%Y-%m-%d %H:%M:%S", localtime(&t));
}
