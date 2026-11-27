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

/* 手机号格式校验: 11 位数字且以 1 开头(大陆手机号, 顾客登录身份) */
int phone_ok(const char *s)
{
    if (!s || strlen(s) != 11 || s[0] != '1') return 0;
    for (int i = 0; i < 11; i++)
        if (!isdigit((unsigned char)s[i])) return 0;
    return 1;
}
