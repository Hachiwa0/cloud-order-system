#include "biz.h"

/* 概览用实时收款补齐七个自然日，日报表仍独立展示定时任务的落库结果。 */
static void revenue_chart(Req *r) {
    MYSQL_RES *res = db_q("SELECT DATEDIFF(CURDATE(),paid_at),SUM(amount),COUNT(*) FROM payment "
        "WHERE paid_at>=CURDATE()-INTERVAL 6 DAY AND paid_at<CURDATE()+INTERVAL 1 DAY GROUP BY 1");
    if (!res) { html(r, "<p>查询失败</p>"); return; }
    MYSQL_ROW row;
    double revenue[7] = {0}, peak = 0.01;
    int orders[7] = {0};
    while ((row = mysql_fetch_row(res))) {
        int day = atoi(row[0]);
        revenue[day] = atof(row[1]);
        orders[day] = atoi(row[2]);
        if (revenue[day] > peak) peak = revenue[day];
    }
    mysql_free_result(res);
    html(r, VIEW_chart);
    for (int i = 6; i >= 0; --i)
        html(r, VIEW_bar, orders[i], revenue[i], revenue[i]*126/peak, i ? date_at(-i*86400, "%m/%d") : "今天");
    html(r, "</div></section>");
}

void ad_home(Req *r) {
    page(r, "经营概览");
    MYSQL_RES *res = db_q("SELECT COALESCE(SUM(amount),0.00),COUNT(*),"
        "(SELECT COUNT(*) FROM visit WHERE status='进行中'),(SELECT COUNT(*) FROM reservation WHERE status='预订中') "
        "FROM payment WHERE paid_at>=CURDATE() AND paid_at<CURDATE()+INTERVAL 1 DAY");
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    if (row) html(r, VIEW_metrics, row[0], row[1], row[2], row[3]);
    else html(r, "<p>查询失败</p>");
    if (res) mysql_free_result(res);
    html(r, "<div class=dashboard>");
    revenue_chart(r);
    table(r, "低库存预警 <a href=\"ad_products#inbound\">去补货 →</a>", "商品|分区|可用量|阈值",
        db_q("SELECT p.name,z.name,COALESCE(SUM(s.qty-s.reserved),0) available,p.warn_qty "
             "FROM product p JOIN zone z USING(zone_id) LEFT JOIN stock s USING(product_id) "
             "GROUP BY p.product_id,p.name,z.name,p.warn_qty HAVING available<=p.warn_qty ORDER BY available LIMIT 30"), NULL);
    html(r, "</div><div class='dashboard lower'>");
    task_table(r, 10);
    table(r, "近 7 日营收汇总", "日期|订单数|营收 ¥",
        db_q("SELECT day,orders,revenue FROM daily_report ORDER BY day DESC LIMIT 7"), NULL);
    html(r, "</div>");
}
