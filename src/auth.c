#include "biz.h"

const char *pwd_sql(const char *plain) {
    static char expr[600];
    snprintf(expr, sizeof expr, "SHA2(CONCAT('cm:', '%s'),256)", esc(plain));
    return expr;
}

void session_load(Req *r) {
    const char *token = cookie(r, "cm_token");
    if (!*token) return;
    /* 员工离职或岗位调整后，不继续沿用旧的后台身份。 */
    MYSQL_RES *res = db_q("SELECT a.ref_id,a.name,a.role FROM session a WHERE token='%s' "
        "AND expires_at>NOW() AND (role='customer' OR EXISTS (SELECT 1 FROM staff s "
        "WHERE s.staff_id=a.ref_id AND s.role=a.role AND s.work_status<>'离职'))", esc(token));
    if (!res) return;
    MYSQL_ROW row = mysql_fetch_row(res);
    if (row) {
        r->id = atoi(row[0]);
        snprintf(r->name, sizeof r->name, "%s", row[1]);
        snprintf(r->role, sizeof r->role, "%s", row[2]);
    }
    mysql_free_result(res);
}

void session_start(Req *r, int id, const char *name, const char *role, const char *msg) {
    unsigned char bytes[16];
    char token[33], line[160];
    FILE *random = fopen("/dev/urandom", "rb");
    int ok = random && fread(bytes, 1, sizeof bytes, random) == sizeof bytes;
    if (random) fclose(random);
    if (!ok) { go(r, "/login", "会话创建失败,请重新登录"); return; }
    for (int i = 0; i < 16; i++) sprintf(token + 2*i, "%02x", bytes[i]);
    if (db_x("INSERT INTO session(token,role,ref_id,name,expires_at) "
             "VALUES('%s','%s',%d,'%s',NOW()+INTERVAL 7 DAY)", token, role, id, esc(name)) != 1) {
        go(r, "/login", "会话创建失败,请重新登录");
        return;
    }
    snprintf(line, sizeof line, "cm_token=%s; Path=/; HttpOnly; SameSite=Lax; Max-Age=604800%s",
             token, g_cfg.cookie_secure ? "; Secure" : "");
    char home[64] = "/";
    int product = number(r, "product", 0);
    if (product) snprintf(home, sizeof home, "/?product=%d", product);
    redirect(r, eq(role, "customer") ? home : eq(role, "admin") ? "/admin" : "/clerk", msg, line);
}

void pg_logout(Req *r) {
    db_x("DELETE FROM session WHERE token='%s'", esc(cookie(r, "cm_token")));
    redirect(r, "/", "", "cm_token=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0");
}
