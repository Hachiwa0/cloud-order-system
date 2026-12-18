/* biz_admin_ops.c —— 管理后台: 营收报表 / 顾客查询 / 会员充值 / 任务日志 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "db.h"

/* ================================================ 营收统计报表 =========== */
void ad_report(int fd, Req *r, Session *s)
{
    (void)s;
    const char *from = fp(r, "from")[0] ? fp(r, "from") : q(r, "from");
    const char *to   = fp(r, "to")[0]   ? fp(r, "to")   : q(r, "to");
    const char *by   = fp(r, "by")[0]   ? fp(r, "by")   : q(r, "by");

    /* 默认最近 7 天 */
    char f_dflt[16], t_dflt[16];
    {
        time_t now = time(NULL);
        time_t week_ago = now - 6 * 86400;
        strftime(t_dflt, sizeof t_dflt, "%Y-%m-%d", localtime(&now));
        strftime(f_dflt, sizeof f_dflt, "%Y-%m-%d", localtime(&week_ago));
    }
    if (!from[0]) from = f_dflt;
    if (!to[0])   to   = t_dflt;
    if (!by[0])   by   = "day";

    /* 按 维度 选择分组列与表头 */
    const char *dim_sql, *dim_head;
    if (strcmp(by, "zone") == 0)      { dim_sql = "z.name";  dim_head = "分区"; }
    else if (strcmp(by, "staff") == 0){ dim_sql = "IFNULL(s.name,'未记人')"; dim_head = "经手店员"; }
    else                              { dim_sql = "DATE(y.paid_at)"; by = "day"; dim_head = "日期"; }

    SB b; sb_init(&b);
    admin_subnav(&b);
    sb_addf(&b, "<div class=card><h2>营收统计</h2>"
        "<form method=get class=row>"
        "<input type=date name=from value=\"%s\">"
        "<input type=date name=to value=\"%s\">"
        "<select name=by><option value=day%s>按日期</option>"
        "<option value=zone%s>按分区</option>"
        "<option value=staff%s>按店员</option></select>"
        "<button>统计</button></form>", h(from), h(to),
        strcmp(by, "day") == 0 ? " selected" : "",
        strcmp(by, "zone") == 0 ? " selected" : "",
        strcmp(by, "staff") == 0 ? " selected" : "");
    sb_addf(&b, "<table><tr><th>%s</th><th>订单数</th><th>营收 ¥</th></tr>", dim_head);
    MYSQL_RES *res = db_q(
        "SELECT %s, COUNT(*), SUM(y.amount) "
        "FROM payment y JOIN visit w ON w.visit_id=y.visit_id "
        "JOIN product p ON p.product_id=w.product_id "
        "JOIN zone z ON z.zone_id=p.zone_id "
        "LEFT JOIN staff s ON s.staff_id=y.staff_id "
        "WHERE DATE(y.paid_at) BETWEEN '%s' AND '%s' "
        "GROUP BY %s ORDER BY 3 DESC",
        dim_sql, esc(from), esc(to), dim_sql);
    double total = 0;
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            total += atof(row[2]);
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                    h(row[0] ? row[0] : "-"), row[1], atof(row[2]));
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "<tr><th>合计</th><th></th><th>%.2f</th></tr></table>", total);

    /* 销售排行: 区间内销量 Top5(按已结算提货单) */
    sb_addf(&b, "<h2 style=\"margin-top:14px\">销售排行(区间销量 Top5)</h2>"
        "<table><tr><th>商品</th><th>分区</th><th>销量</th><th>销售额 ¥</th></tr>");
    MYSQL_RES *top = db_q(
        "SELECT p.name, z.name, SUM(w.qty), SUM(w.amount) "
        "FROM visit w JOIN product p ON p.product_id=w.product_id "
        "JOIN zone z ON z.zone_id=p.zone_id "
        "WHERE w.status='已结算' AND DATE(w.finished_at) BETWEEN '%s' AND '%s' "
        "GROUP BY p.product_id, p.name, z.name ORDER BY SUM(w.qty) DESC LIMIT 5",
        esc(from), esc(to));
    if (top) {
        for (MYSQL_ROW row = mysql_fetch_row(top); row; row = mysql_fetch_row(top))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                    h(row[0]), h(row[1]), row[2], atof(row[3]));
        mysql_free_result(top);
    }
    sb_addf(&b, "</table>");

    /* 时段分布: 区间订单按小时聚合, 条形图掌握客流规律 */
    sb_addf(&b, "<h2 style=\"margin-top:14px\">时段分布(区间订单按小时)</h2>"
        "<table><tr><th>时段</th><th>订单数</th><th width=320>分布</th><th>营收 ¥</th></tr>");
    res = db_q("SELECT HOUR(paid_at), COUNT(*), SUM(amount) FROM payment "
               "WHERE DATE(paid_at) BETWEEN '%s' AND '%s' "
               "GROUP BY HOUR(paid_at) ORDER BY HOUR(paid_at)",
               esc(from), esc(to));
    long cnt[24] = {0};
    double rev[24] = {0};
    long maxn = 1;
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            int hr = atoi(row[0]);
            cnt[hr] = atol(row[1]);
            rev[hr] = atof(row[2]);
            if (cnt[hr] > maxn) maxn = cnt[hr];
        }
        mysql_free_result(res);
    }
    for (int hr = 0; hr < 24; hr++) {
        if (cnt[hr] == 0) continue;
        int w = (int)(cnt[hr] * 300 / maxn);
        if (w < 4) w = 4;
        sb_addf(&b, "<tr><td>%02d:00-%02d:59</td><td>%ld</td>"
                    "<td><div style=\"background:#0a7d6f;height:10px;width:%dpx;"
                    "border-radius:3px\"></div></td><td>%.2f</td></tr>",
                hr, hr, cnt[hr], w, rev[hr]);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "营收统计", b.p);
    sb_free(&b);
}

/* ================================================ 顾客详细信息查询 ======= */
void ad_customer(int fd, Req *r, Session *s)
{
    (void)s;
    const char *kw = fp(r, "kw")[0] ? fp(r, "kw") : q(r, "kw");
    SB b; sb_init(&b);
    admin_subnav(&b);
    sb_addf(&b, "<div class=card><h2>顾客详细信息</h2>"
        "<form method=get class=row>"
        "<input name=kw placeholder=\"姓名/电话/库位号\" value=\"%s\">"
        "<button>查询</button>", h(kw));
    sb_addf(&b, "</form>");
    if (kw[0]) {
        /* 库位号匹配当前进行中/已结算提货单的顾客, 其余按姓名/电话 */
        sb_addf(&b, "<table><tr><th>ID</th><th>姓名</th><th>性别</th><th>电话</th>"
                    "<th>余额</th><th>注册时间</th><th>消费次数</th><th>累计消费</th></tr>");
        MYSQL_RES *res = db_q(
            "SELECT c.customer_id, c.name, c.gender, c.phone, c.balance, "
            "       c.created_at, "
            "       (SELECT COUNT(*) FROM payment y JOIN visit w ON w.visit_id=y.visit_id "
            "        WHERE w.customer_id=c.customer_id), "
            "       (SELECT IFNULL(SUM(y.amount),0) FROM payment y JOIN visit w "
            "        ON w.visit_id=y.visit_id WHERE w.customer_id=c.customer_id) "
            "FROM customer c WHERE c.name LIKE '%%%s%%' OR c.phone LIKE '%%%s%%' "
            "OR c.customer_id IN (SELECT w.customer_id FROM visit w "
            "  JOIN slot k ON k.slot_id=w.slot_id WHERE k.code LIKE '%%%s%%') "
            "ORDER BY c.customer_id LIMIT 50",
            esc(kw), esc(kw), esc(kw));
        if (res) {
            for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
                sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                            "<td>%.2f</td><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                        row[0], h(row[1]), row[2], h(row[3]),
                        atof(row[4]), row[5], row[6], atof(row[7]));
            mysql_free_result(res);
        }
        sb_addf(&b, "</table>");
    }
    sb_addf(&b, "</div>");

    /* 会员充值(余额收入的唯一入口, 不计入销售营收) */
    sb_addf(&b, "<div class=\"card narrow\"><h2>会员充值</h2>"
        "<form method=post action=\"%s/ad_recharge\">"
        "<p><label>顾客</label><select name=customer_id>", g_cfg.base);
    MYSQL_RES *cs = db_q("SELECT customer_id, name, phone, balance FROM customer "
                         "ORDER BY customer_id");
    if (cs) {
        for (MYSQL_ROW cr = mysql_fetch_row(cs); cr; cr = mysql_fetch_row(cs))
            sb_addf(&b, "<option value=%s>%s(%s) 余%s元</option>",
                    cr[0], h(cr[1]), h(cr[2]), cr[3]);
        mysql_free_result(cs);
    }
    sb_addf(&b, "</select><label>金额</label>"
        "<input name=amount type=number step=0.01 value=100 min=0.01></p>"
        "<button>充值</button></form></div>");
    page(fd, r, s, "顾客查询", b.p);
    sb_free(&b);
}

/* ================================================ 会员充值 =============== */
void ad_recharge(int fd, Req *r, Session *s)
{
    long cid = num_or(fp(r, "customer_id"), 0);
    double amount = fnum_or(fp(r, "amount"), 0);
    if (cid <= 0 || amount <= 0 || amount > 100000) {
        goto_msg(fd, "/ad_customer", "充值参数不合法");
        return;
    }
    db_tx_begin();
    if (db_x("UPDATE customer SET balance = balance + %.2f WHERE customer_id=%ld",
             amount, cid) != 1 ||
        db_x("INSERT INTO recharge (customer_id, amount, staff_id) "
             "VALUES (%ld, %.2f, %d)", cid, amount, s->ref_id) < 0) {
        db_tx_rollback();
        goto_msg(fd, "/ad_customer", "充值失败,已回滚");
        return;
    }
    db_tx_commit();
    goto_msg(fd, "/ad_customer", "充值成功");
}

/* ================================================ 定时任务日志 =========== */
void ad_tasks(int fd, Req *r, Session *s)
{
    (void)s;
    SB b; sb_init(&b);
    admin_subnav(&b);
    sb_addf(&b, "<div class=card><h2>定时任务日志(最近 100 条)</h2><table>"
                "<tr><th>时间</th><th>任务</th><th>详情</th></tr>");
    MYSQL_RES *res = db_q("SELECT created_at, task, detail FROM task_log "
                          "ORDER BY log_id DESC LIMIT 100");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td></tr>",
                    row[0], h(row[1]), h(row[2]));
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "任务日志", b.p);
    sb_free(&b);
}
