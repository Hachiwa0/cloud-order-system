/* biz_admin.c —— 管理后台: 概览页 + 后台模块共享部件
 * 后台拆分为四个模块(单文件 777 行拆分, 各自聚焦一个领域):
 *   biz_admin.c        概览(统计卡片/低库存预警/任务日志/日报卡片) + 子导航/统计卡片
 *   biz_admin_goods.c  商品/库存/入库/分区/库位/库存对账
 *   biz_admin_hr.c     员工/排班
 *   biz_admin_ops.c    报表/顾客查询/充值/任务日志
 * 路由表在 main.c, 处理器声明在 biz.h。 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "db.h"

/* ------------------------------------------------ 共享部件 ---------------- */

/* 页面顶部的后台子导航(所有后台页面共用) */
void admin_subnav(SB *b)
{
    const char *B = g_cfg.base;
    sb_addf(b, "<div class=tabs>"
        "<a href=\"%s/admin\">概览</a><a href=\"%s/ad_products\">商品库存</a>"
        "<a href=\"%s/ad_zones\">分区</a><a href=\"%s/ad_slots\">库位</a>"
        "<a href=\"%s/ad_staff\">员工</a><a href=\"%s/ad_shifts\">排班</a>"
        "<a href=\"%s/ad_report\">报表</a><a href=\"%s/ad_customer\">顾客</a>"
        "<a href=\"%s/ad_tasks\">任务日志</a>"
        "<form method=post action=\"%s/ad_fix_stock\" class=row style=display:inline>"
        "<button class=del>库存对账</button></form></div>",
        B, B, B, B, B, B, B, B, B, B);
}

/* 概览统计小卡片(单值 SQL 直接出数) */
void admin_stat_card(SB *b, const char *label, const char *sql)
{
    char *v = db_one("%s", sql);
    sb_addf(b, "<div class=stat><div class=stat-n>%s</div><div class=stat-l>%s</div></div>",
            v && v[0] ? v : "-", label);
}

/* ================================================ 后台概览 =============== */
void ad_home(int fd, Req *r, Session *s)
{
    (void)s;
    SB b; sb_init(&b);
    admin_subnav(&b);
    sb_addf(&b, "<div class=cards>");
    admin_stat_card(&b, "今日营收 ¥",
        "SELECT IFNULL(SUM(amount),0) FROM payment WHERE DATE(paid_at)=CURDATE()");
    admin_stat_card(&b, "今日订单",
        "SELECT COUNT(*) FROM payment WHERE DATE(paid_at)=CURDATE()");
    admin_stat_card(&b, "进行中提货单", "SELECT COUNT(*) FROM visit WHERE status='进行中'");
    admin_stat_card(&b, "待核验预订", "SELECT COUNT(*) FROM reservation WHERE status='预订中'");
    sb_addf(&b, "</div>");

    /* 低库存预警: 可用量 <= 阈值的商品 */
    sb_addf(&b, "<div class=card><h2>低库存预警(可用量 ≤ 阈值)</h2><table>"
                "<tr><th>商品</th><th>分区</th><th>可用量</th><th>预警阈值</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT p.name, z.name, COALESCE(SUM(s.qty - s.reserved),0), p.warn_qty "
        "FROM product p JOIN zone z ON z.zone_id=p.zone_id "
        "LEFT JOIN stock s ON s.product_id=p.product_id "
        "GROUP BY p.product_id, p.name, z.name, p.warn_qty "
        "HAVING COALESCE(SUM(s.qty - s.reserved),0) <= p.warn_qty "
        "ORDER BY p.product_id LIMIT 30");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td><b class=warn>%s</b></td>"
                        "<td>%s</td></tr>", h(row[0]), h(row[1]), row[2], row[3]);
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 最近后台任务日志 */
    sb_addf(&b, "<div class=card><h2>最近定时任务</h2><table>"
                "<tr><th>时间</th><th>任务</th><th>详情</th></tr>");
    res = db_q("SELECT created_at, task, detail FROM task_log "
               "ORDER BY log_id DESC LIMIT 10");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td></tr>",
                    row[0], h(row[1]), h(row[2]));
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 近 7 日营收汇总(由定时任务每日写入 daily_report) */
    sb_addf(&b, "<div class=card><h2>近 7 日营收汇总(daily_report)</h2><table>"
                "<tr><th>日期</th><th>订单数</th><th>营收 ¥</th></tr>");
    res = db_q("SELECT day, orders, revenue FROM daily_report "
               "ORDER BY day DESC LIMIT 7");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                    row[0], row[1], atof(row[2]));
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "后台概览", b.p);
    sb_free(&b);
}
