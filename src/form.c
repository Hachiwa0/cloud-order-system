/* form.c —— 表单渲染与输入校验的共享工具(声明见 form.h) */
#include "common.h"
#include "form.h"
#include "db.h"

#include <ctype.h>

/* ------------------------------------------------ 下拉选项 ---------------- */

/* 商品下拉选项(含分区/价格/可用量), 供预订与现场登记表单复用 */
void sb_product_options(SB *b, int sel)
{
    MYSQL_RES *res = db_q(
        "SELECT p.product_id, p.name, p.spec, z.name, p.price, "
        "       COALESCE(SUM(s.qty - s.reserved), 0) "
        "FROM product p JOIN zone z ON z.zone_id = p.zone_id "
        "LEFT JOIN stock s ON s.product_id = p.product_id "
        "GROUP BY p.product_id, p.name, p.spec, z.name, p.price "
        "ORDER BY p.product_id");
    if (!res) return;
    for (MYSQL_ROW r = mysql_fetch_row(res); r; r = mysql_fetch_row(res)) {
        int id = atoi(r[0]);
        sb_addf(b, "<option value=%d%s>%s %s(%s) ¥%.2f 余%s件</option>",
                id, id == sel ? " selected" : "", h(r[1]), h(r[2]), h(r[3]),
                atof(r[4]), r[5] ? r[5] : "0");
    }
    mysql_free_result(res);
}

/* 启用库位下拉选项 */
void sb_slot_options(SB *b, int sel)
{
    MYSQL_RES *res = db_q("SELECT slot_id, code FROM slot WHERE active=1 ORDER BY code");
    if (!res) return;
    for (MYSQL_ROW r = mysql_fetch_row(res); r; r = mysql_fetch_row(res))
        sb_addf(b, "<option value=%s%s>%s</option>", r[0],
                atoi(r[0]) == sel ? " selected" : "", h(r[1]));
    mysql_free_result(res);
}

/* 分区下拉选项(后台表单用) */
void sb_zone_options(SB *b, int sel)
{
    MYSQL_RES *res = db_q("SELECT zone_id, name FROM zone ORDER BY zone_id");
    if (!res) return;
    for (MYSQL_ROW r = mysql_fetch_row(res); r; r = mysql_fetch_row(res))
        sb_addf(b, "<option value=%s%s>%s</option>", r[0],
                atoi(r[0]) == sel ? " selected" : "", h(r[1]));
    mysql_free_result(res);
}

/* ------------------------------------------------ 输入校验 ---------------- */

int form_digits(const char *s)
{
    if (!s || !s[0]) return 0;
    for (const char *p = s; *p; p++)
        if (!isdigit((unsigned char)*p)) return 0;
    return 1;
}

int form_phone(const char *s)
{
    return phone_ok(s);                 /* common.c: 11 位且以 1 开头 */
}

int form_time_hhmm(const char *s)
{
    int h, m;
    if (!s || sscanf(s, "%2d:%2d", &h, &m) != 2) return 0;
    return h >= 0 && h <= 23 && m >= 0 && m <= 59;
}

int form_date_ymd(const char *s)
{
    int y, mo, d;
    if (!s || sscanf(s, "%4d-%2d-%2d", &y, &mo, &d) != 3) return 0;
    return y >= 2000 && y <= 2100 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31;
}
