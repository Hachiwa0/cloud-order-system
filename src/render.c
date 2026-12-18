/* render.c —— HTML 渲染实现 */
#include "common.h"
#include "render.h"
#include "db.h"

#include <ctype.h>

/* ------------------------------------------------ SB 字符串拼接 ----------- */
void sb_init(SB *b) { b->p = NULL; b->len = 0; b->cap = 0; }

void sb_addf(SB *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) return;
    if (b->len + (size_t)need + 1 > b->cap) {
        b->cap = (b->len + (size_t)need + 1) * 2 + 256;
        b->p = realloc(b->p, b->cap);
        if (!b->p) { perror("realloc"); exit(1); }
    }
    va_start(ap, fmt);
    vsnprintf(b->p + b->len, (size_t)need + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)need;
}

void sb_free(SB *b) { free(b->p); b->p = NULL; b->len = b->cap = 0; }

/* ------------------------------------------------ HTML 转义 ---------------- */
const char *h(const char *s)
{
    static char pool[8][2050];
    static int  idx = 0;
    if (!s) s = "";
    char *o = pool[idx];
    idx = (idx + 1) % 8;
    size_t j = 0;
    for (const char *p = s; *p && j + 8 < sizeof pool[0]; p++) {
        switch (*p) {
        case '&':  j += (size_t)sprintf(o + j, "&amp;");  break;
        case '<':  j += (size_t)sprintf(o + j, "&lt;");   break;
        case '>':  j += (size_t)sprintf(o + j, "&gt;");   break;
        case '"':  j += (size_t)sprintf(o + j, "&quot;"); break;
        case '\'': j += (size_t)sprintf(o + j, "&#39;");  break;
        default:   o[j++] = *p;
        }
    }
    o[j] = '\0';
    return o;
}

/* ------------------------------------------------ URL 编码 ---------------- */
const char *urlenc(const char *s)
{
    static char pool[4][1025];
    static int idx = 0;
    if (!s) s = "";
    char *o = pool[idx];
    idx = (idx + 1) % 4;
    size_t j = 0;
    for (const char *p = s; *p && j + 4 < sizeof pool[0]; p++) {
        if (isalnum((unsigned char)*p) || strchr("-_.~", *p)) o[j++] = *p;
        else j += (size_t)sprintf(o + j, "%%%02X", (unsigned char)*p);
    }
    o[j] = '\0';
    return o;
}

/* ------------------------------------------------ 跳转工具 ---------------- */
void goto_msg(int fd, const char *path, const char *msg)
{
    char loc[256];
    if (msg && msg[0])
        snprintf(loc, sizeof loc, "%s%s?msg=%s", g_cfg.base, path, urlenc(msg));
    else
        snprintf(loc, sizeof loc, "%s%s", g_cfg.base, path);
    redirect(fd, loc, NULL);
}

/* ------------------------------------------------ 页面骨架 ----------------- */
/* 按登录角色生成导航链接 */
static void nav_links(SB *b, const Session *s)
{
    const char *B = g_cfg.base;
    if (!s->role[0]) {
        sb_addf(b, "<a href=\"%s/\">首页</a><a href=\"%s/login\">登录</a>"
                   "<a href=\"%s/reg\">注册</a>", B, B, B);
        return;
    }
    if (strcmp(s->role, "customer") == 0)
        sb_addf(b, "<a href=\"%s/\">首页</a><a href=\"%s/my\">我的订单</a>"
                   "<a href=\"%s/arrive\">到店登记</a>", B, B, B);
    else if (strcmp(s->role, "clerk") == 0)
        sb_addf(b, "<a href=\"%s/clerk\">店员台</a><a href=\"%s/cl_brief\">顾客速查</a>", B, B);
    else
        sb_addf(b, "<a href=\"%s/admin\">后台首页</a><a href=\"%s/ad_report\">报表</a>"
                   "<a href=\"%s/ad_customer\">顾客</a><a href=\"%s/ad_tasks\">任务日志</a>", B, B, B, B);
    sb_addf(b, "<span class=who>%s · %s</span><a href=\"%s/logout\">退出</a>",
           h(role_cn(s)), h(s->name), B);
}

void page(int fd, const Req *r, const Session *s,
          const char *title, const char *body_html)
{
    const char *B = g_cfg.base;
    const char *msg = q(r, "msg");
    SB b; sb_init(&b);
    sb_addf(&b,
        "<!doctype html><html lang=zh-CN><head><meta charset=utf-8>"
        "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
        "<title>%s · 云仓优选库存系统</title>"
        "<link rel=stylesheet href=\"%s/static/style.css\"></head><body>"
        "<header><div class=brand>📦 云仓优选</div><nav>",
        h(title), B);
    nav_links(&b, s);
    if (msg[0])
        sb_addf(&b, "</nav></header><div class=flash>%s</div><main>", h(msg));
    else
        sb_addf(&b, "</nav></header><main>");
    sb_addf(&b, "%s</main><footer>云仓优选库存管理系统"
                " · <a href=\"%s/\">返回首页</a></footer></body></html>",
            body_html ? body_html : "", B);
    resp_html(fd, b.p ? b.p : "");
    sb_free(&b);
}
