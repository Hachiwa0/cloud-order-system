/* auth.c —— 登录会话实现 */
#include "common.h"
#include "auth.h"
#include "render.h"
#include "db.h"

#include <fcntl.h>

/* 随机 32 位十六进制令牌(读 /dev/urandom, 失败退化为时间+pid) */
static void gen_token(char *out)
{
    unsigned char raw[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t k = read(fd, raw, sizeof raw);
        close(fd);
        if (k == (ssize_t)sizeof raw) {
            for (int i = 0; i < 16; i++) sprintf(out + i * 2, "%02x", raw[i]);
            out[32] = '\0';
            return;
        }
    }
    unsigned seed = (unsigned)(time(NULL) ^ (getpid() << 16));
    for (int i = 0; i < 16; i++) { raw[i] = (unsigned char)(rand_r(&seed) & 0xff); }
    for (int i = 0; i < 16; i++) sprintf(out + i * 2, "%02x", raw[i]);
    out[32] = '\0';
}

Session sess_current(const Req *r)
{
    Session s;
    memset(&s, 0, sizeof s);
    const char *tok = ck(r, "cm_token");
    if (!tok[0]) return s;
    MYSQL_RES *res = db_q(
        "SELECT role, ref_id, name FROM session "
        "WHERE token='%s' AND expires_at > NOW()", esc(tok));
    if (res) {
        MYSQL_ROW row = mysql_fetch_row(res);
        if (row && row[0]) {
            snprintf(s.token, sizeof s.token, "%s", tok);
            snprintf(s.role, sizeof s.role, "%s", row[0]);
            s.ref_id = atoi(row[1] ? row[1] : "0");
            snprintf(s.name, sizeof s.name, "%s", row[2] ? row[2] : "");
        }
        mysql_free_result(res);
    }
    return s;
}

const char *role_cn(const Session *s)
{
    if (strcmp(s->role, "customer") == 0) return "顾客";
    if (strcmp(s->role, "clerk")    == 0) return "店员";
    if (strcmp(s->role, "admin")    == 0) return "管理员";
    return "游客";
}

void sess_login(int fd, const char *role, int ref_id,
                const char *name, const char *loc)
{
    char token[33];
    gen_token(token);
    db_x("INSERT INTO session (token, role, ref_id, name, expires_at) "
         "VALUES ('%s','%s',%d,'%s', NOW() + INTERVAL 7 DAY)",
         esc(token), esc(role), ref_id, esc(name));
    char cookie[160];
    snprintf(cookie, sizeof cookie,
             "cm_token=%s; Path=/; HttpOnly; SameSite=Lax; Max-Age=604800%s",
             token, g_cfg.cookie_secure ? "; Secure" : "");
    redirect(fd, loc, cookie);
}

void sess_logout(int fd, const Req *r)
{
    const char *tok = ck(r, "cm_token");
    if (tok[0]) db_x("DELETE FROM session WHERE token='%s'", esc(tok));
    redirect(fd, g_cfg.base, "cm_token=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0");
}

/* 与建表约定一致: pwd_hash = SHA2(CONCAT('cm:',明文),256) */
const char *pwd_sql(const char *plain)
{
    static char expr[160];
    snprintf(expr, sizeof expr, "SHA2(CONCAT('cm:', '%s'), 256)", esc(plain));
    return expr;
}
