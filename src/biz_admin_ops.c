#include "biz.h"

void task_table(Req *r, int limit) {
    table(r, limit == 10 ? "最近定时任务" : "定时任务日志 · 最近 100 条", "时间|任务|详情",
        db_q("SELECT created_at,task,detail FROM task_log ORDER BY log_id DESC LIMIT %d", limit), NULL);
}
void ad_tasks(Req *r) {
    page(r, "任务日志");
    task_table(r, 100);
}

void ad_customer(Req *r) {
    const char *kw = field(r, "kw"), *like = esc(kw);
    page(r, "顾客详细信息");
    html(r, VIEW_lookup, "姓名、电话或库位号", h(kw));
    if (*kw) table(r, "顾客查询", "ID|姓名|性别|电话|余额|注册时间|消费次数|累计消费",
        db_q("SELECT c.customer_id,c.name,c.gender,c.phone,c.balance,c.created_at,COUNT(y.pay_id),IFNULL(SUM(y.amount),0.00) "
             "FROM customer c LEFT JOIN visit v USING(customer_id) LEFT JOIN payment y USING(visit_id) "
             "WHERE c.name LIKE '%%%s%%' OR c.phone LIKE '%%%s%%' OR c.customer_id IN "
             "(SELECT customer_id FROM visit JOIN slot USING(slot_id) WHERE code LIKE '%%%s%%') "
             "GROUP BY c.customer_id,c.name,c.gender,c.phone,c.balance,c.created_at ORDER BY c.customer_id LIMIT 50",
             like, like, like), NULL);
    html(r, VIEW_recharge);
    options(r, db_q("SELECT customer_id,CONCAT(name,' · ',phone,' · 余额 ¥',balance) FROM customer ORDER BY customer_id"), 0);
    html(r, VIEW_recharge_end);
}

void ad_recharge(Req *r) {
    int cid = number(r, "customer_id", 0);
    double amount = money(field(r, "amount"));
    if (!cid || amount <= 0 || amount > 100000) {
        go(r, "/ad_customer", "充值参数不合法");
        return;
    }
    /* 充值是会员预存，不写销售收款 payment。 */
    int ok = begin() && db_x("UPDATE customer SET balance=balance+%.2f WHERE customer_id=%d", amount, cid) == 1
        && db_x("INSERT INTO recharge(customer_id,amount,staff_id) VALUES(%d,%.2f,%d)", cid, amount, r->id) == 1;
    go(r, "/ad_customer", finish(ok) ? "充值成功" : "充值失败,已回滚");
}

static void hours(Req *r, const char *from, const char *to) {
    MYSQL_RES *res = db_q("SELECT HOUR(paid_at),COUNT(*),SUM(amount) FROM payment "
        "WHERE paid_at>='%s' AND paid_at<DATE_ADD('%s',INTERVAL 1 DAY) GROUP BY HOUR(paid_at) ORDER BY 1", from, to);
    if (!res) { html(r, "<p>查询失败</p>"); return; }
    int counts[24] = {0}, peak = 1;
    double sums[24] = {0};
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(res))) {
        int hour = atoi(row[0]);
        counts[hour] = atoi(row[1]);
        sums[hour] = atof(row[2]);
        if (counts[hour] > peak) peak = counts[hour];
    }
    html(r, "<section class=panel><h2>时段分布</h2>");
    if (!mysql_num_rows(res)) html(r, "<p>暂无收款记录</p>");
    for (int i = 0; i < 24; i++)
        if (counts[i]) html(r, VIEW_hour, i, i, counts[i], peak, counts[i], sums[i]);
    html(r, "</section>");
    mysql_free_result(res);
}

void ad_report(Req *r) {
    const char *from = field(r, "from"), *to = field(r, "to"), *by = field(r, "by");
    if (!valid_date(from)) from = date_at(-6*86400, "%Y-%m-%d");
    if (!valid_date(to)) to = date_at(0, "%Y-%m-%d");
    int zone = eq(by, "zone"), staff = eq(by, "staff");
    const char *dim = zone ? "z.name" : staff ? "IFNULL(s.name,'未记人')" : "DATE(y.paid_at)";
    page(r, "营收报表");
    html(r, VIEW_report, from, to, zone ? "selected" : "", staff ? "selected" : "");
    /* 左闭右开：包含截止日全天，筛选时不在 paid_at 索引列上套 DATE()。 */
    MYSQL_RES *total = db_q("SELECT COALESCE(SUM(amount),0.00) FROM payment WHERE paid_at>='%s' "
                            "AND paid_at<DATE_ADD('%s',INTERVAL 1 DAY)", from, to);
    MYSQL_ROW row = total ? mysql_fetch_row(total) : NULL;
    if (row) html(r, VIEW_total, row[0]);
    if (total) mysql_free_result(total);
    html(r, "<div class=dashboard>");
    table(r, "营收统计", zone ? "分区|订单数|营收 ¥" : staff ? "经手店员|订单数|营收 ¥" : "日期|订单数|营收 ¥",
        db_q("SELECT %s,COUNT(*),SUM(y.amount) FROM payment y JOIN visit w USING(visit_id) "
             "JOIN product p USING(product_id) JOIN zone z USING(zone_id) LEFT JOIN staff s ON s.staff_id=y.staff_id "
             "WHERE y.paid_at>='%s' AND y.paid_at<DATE_ADD('%s',INTERVAL 1 DAY) GROUP BY 1 ORDER BY 3 DESC", dim, from, to), NULL);
    table(r, "销售排行 · 前 5 名", "商品|分区|销量|销售额 ¥",
        db_q("SELECT p.name,z.name,SUM(w.qty),SUM(w.amount) FROM visit w JOIN product p USING(product_id) "
             "JOIN zone z USING(zone_id) WHERE w.status='已结算' AND w.finished_at>='%s' "
             "AND w.finished_at<DATE_ADD('%s',INTERVAL 1 DAY) GROUP BY p.product_id,p.name,z.name ORDER BY 3 DESC LIMIT 5", from, to), NULL);
    html(r, "</div>");
    hours(r, from, to);
}
