#include "biz.h"

static void log_task(const char *name, const char *detail) {
    db_x("INSERT INTO task_log(task,detail) VALUES('%s','%s')", name, esc(detail));
}

static void expire(int visit) {
    MYSQL_RES *res = visit
        ? db_q("SELECT visit_id FROM visit WHERE status='进行中' AND started_at<NOW()-INTERVAL 24 HOUR LIMIT 50")
        : db_q("SELECT reservation_id FROM reservation WHERE status='预订中' AND expect_time<NOW()-INTERVAL 2 HOUR LIMIT 50");
    if (!res) return;
    int count = 0;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(res)))
        if (begin() && finish(close_order(visit, atoi(row[0]), 0))) count++;
    mysql_free_result(res);
    if (count) log_task(visit ? "cancel_stale_visits" : "expire_reservations",
                        visit ? "超时提货单自动关闭并释放预留" : "过期预订自动取消并释放预留");
}

static void low_stock(void) {
    MYSQL_RES *res = db_q("SELECT LEFT(GROUP_CONCAT(name ORDER BY name),255) FROM ("
        "SELECT p.name FROM product p LEFT JOIN stock s USING(product_id) "
        "GROUP BY p.product_id,p.name,p.warn_qty HAVING COALESCE(SUM(s.qty-s.reserved),0)<=p.warn_qty LIMIT 20) t");
    if (!res) return;
    MYSQL_ROW row = mysql_fetch_row(res);
    if (row && row[0]) log_task("low_stock", row[0]);
    mysql_free_result(res);
}

/* 按天覆盖而不是累加，重启补跑不会重复记收入。 */
static void rollup(int startup) {
    int n = db_x("INSERT INTO daily_report(day,orders,revenue) SELECT DATE(paid_at),COUNT(*),SUM(amount) "
        "FROM payment WHERE paid_at>=CURDATE()-INTERVAL 1 DAY AND paid_at<CURDATE() GROUP BY DATE(paid_at) "
        "ON DUPLICATE KEY UPDATE orders=VALUES(orders),revenue=VALUES(revenue)");
    log_task("daily_rollup", n < 0 ? "汇总失败" : startup ? "启动即汇总昨日营收" : "周期汇总昨日营收");
}

/* 父进程单线程节拍；每轮结束先关闭连接，再接受请求和 fork。 */
void task_tick(void) {
    static time_t last;
    static int tick;
    time_t now = time(NULL);
    if (now-last < 30 || !db_open()) return;
    if (!last) {
        log_task("startup", "后台任务已随服务启动");
        rollup(1);
    } else {
        ++tick;
        expire(0);
        expire(1);
        if (tick % 2 == 0) low_stock();
        if (tick % 20 == 0) {
            int n = db_x("DELETE FROM session WHERE expires_at<NOW()");
            int m = db_x("DELETE FROM task_log WHERE created_at<NOW()-INTERVAL 7 DAY");
            char detail[96];
            snprintf(detail, sizeof detail, "清理会话 %d 条, 旧日志 %d 条", n, m);
            if (n > 0 || m > 0) log_task("cleanup", detail);
        }
        if (tick % 48 == 0) rollup(0);
    }
    last = now;
    db_close();
}
