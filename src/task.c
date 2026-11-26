/* task.c —— 后台定时任务线程
 * 周期任务:
 *   每 30 秒  过期预订自动取消并释放预留; 超时提货单自动关闭;
 *             清理过期会话与旧日志;
 *   每 5 分钟 低库存预警写入 task_log;
 *   每天零点后汇总前一日营收进 daily_report。
 * 每次动作都写 task_log, 便于在后台"任务日志"页审计。 */
#include "common.h"
#include "task.h"
#include "biz.h"
#include "db.h"

#include <pthread.h>

static void log_task(const char *task, const char *detail)
{
    db_x("INSERT INTO task_log (task, detail) VALUES ('%s','%s')", esc(task), esc(detail));
}

/* 过期预订(超过预计到店 2 小时仍"预订中") -> 已过期 + 释放预留 */
static void expire_reservations(void)
{
    MYSQL_RES *res = db_q(
        "SELECT v.reservation_id, v.product_id, v.slot_id, v.qty "
        "FROM reservation v WHERE v.status='预订中' "
        "AND v.expect_time < NOW() - INTERVAL 2 HOUR LIMIT 50");
    if (!res) return;
    int n = 0;
    for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
        long rid = atol(row[0]);
        int pid = atoi(row[1]), slt = row[2] ? atoi(row[2]) : 0, qty = atoi(row[3]);
        db_tx_begin();
        int sid = slt > 0 ? stock_id_of(pid, slt) : -1;
        if (sid > 0) stock_release(sid, qty);
        if (db_x("UPDATE reservation SET status='已过期' WHERE reservation_id=%ld "
                 "AND status='预订中'", rid) >= 0) {
            db_tx_commit();
            n++;
        } else db_tx_rollback();
    }
    mysql_free_result(res);
    if (n > 0) log_task("expire_reservations", "过期预订自动取消并释放预留");
}

/* 挂起超过 24 小时的提货单 -> 已取消 + 释放预留 */
static void cancel_stale_visits(void)
{
    MYSQL_RES *res = db_q(
        "SELECT w.visit_id, w.product_id, w.slot_id, w.qty FROM visit w "
        "WHERE w.status='进行中' AND w.started_at < NOW() - INTERVAL 24 HOUR LIMIT 50");
    if (!res) return;
    int n = 0;
    for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
        long vid = atol(row[0]);
        int pid = atoi(row[1]), slt = row[2] ? atoi(row[2]) : 0, qty = atoi(row[3]);
        db_tx_begin();
        int sid = slt > 0 ? stock_id_of(pid, slt) : -1;
        if (sid > 0) stock_release(sid, qty);
        if (db_x("UPDATE visit SET status='已取消' WHERE visit_id=%ld AND status='进行中'",
                 vid) >= 0) {
            db_tx_commit();
            n++;
        } else db_tx_rollback();
    }
    mysql_free_result(res);
    if (n > 0) log_task("cancel_stale_visits", "超时提货单自动关闭并释放预留");
}

/* 低库存预警: 可用量 <= 阈值的商品写日志 */
static void low_stock_check(void)
{
    MYSQL_RES *res = db_q(
        "SELECT p.name FROM product p "
        "LEFT JOIN stock s ON s.product_id = p.product_id "
        "GROUP BY p.product_id, p.name, p.warn_qty "
        "HAVING COALESCE(SUM(s.qty - s.reserved),0) <= p.warn_qty LIMIT 20");
    if (!res) return;
    char names[400] = "";
    for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
        if (names[0]) strncat(names, ",", sizeof names - strlen(names) - 1);
        strncat(names, row[0] ? row[0] : "?", sizeof names - strlen(names) - 1);
    }
    mysql_free_result(res);
    if (names[0]) log_task("low_stock", names);
}

/* 汇总昨日营收(幂等: ON DUPLICATE KEY 覆盖)
 * 注意: 不能用 mysql_insert_id 判成败 —— INSERT...SELECT 场景它恒为 0;
 * 这里用 db_x 的受影响行数(插入=1, 覆盖=2, 无变化=0, 出错=-1) */
static void daily_rollup(const char *when)
{
    long long rows = db_x(
        "INSERT INTO daily_report (day, orders, revenue) "
        "SELECT DATE(paid_at), COUNT(*), SUM(amount) FROM payment "
        "WHERE DATE(paid_at) = SUBDATE(CURDATE(), 1) "
        "GROUP BY DATE(paid_at) "
        "ON DUPLICATE KEY UPDATE orders = VALUES(orders), revenue = VALUES(revenue)");
    if (rows < 0) {
        log_task("daily_rollup", "汇总失败");
        return;
    }
    char d[96];
    snprintf(d, sizeof d, "%s: 受影响 %lld 行", when, rows);
    log_task("daily_rollup", d);
}

/* 清理过期会话与 7 天前的任务日志 */
static void cleanup(void)
{
    long long sess = db_x("DELETE FROM session WHERE expires_at < NOW()");
    long long logs = db_x("DELETE FROM task_log WHERE created_at < NOW() - INTERVAL 7 DAY");
    if (sess > 0 || logs > 0) {
        char d[96];
        snprintf(d, sizeof d, "清理会话 %lld 条, 旧日志 %lld 条", sess, logs);
        log_task("cleanup", d);
    }
}

static void *task_thread(void *arg)
{
    (void)arg;
    int tick = 0;
    log_task("startup", "后台任务线程已启动");
    daily_rollup("启动即汇总");                 /* 部署/重启后立即补齐昨日汇总 */
    for (;;) {
        sleep(30);
        tick++;
        expire_reservations();
        cancel_stale_visits();
        if (tick % 2 == 0) low_stock_check();       /* 每分钟 */
        if (tick % 20 == 0) cleanup();              /* 每 10 分钟 */
        if (tick % 48 == 0) daily_rollup("周期汇总"); /* 每 24 分钟兜底 */
    }
    return NULL;
}

void task_start(void)
{
    pthread_t th;
    if (pthread_create(&th, NULL, task_thread, NULL) != 0) {
        fprintf(stderr, "[task] 线程创建失败\n");
        return;
    }
    pthread_detach(th);
}
