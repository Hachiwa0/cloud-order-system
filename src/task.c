/* task.c —— 后台定时任务(单线程节拍)
 * 调度: main 的 accept 循环每 30 秒空闲唤醒一次并调用 task_tick();
 * task_tick 内部再按节流间隔分发各任务, 全部动作写入 task_log 供后台审计。
 *
 * 周期表:
 *   每节拍(30s)   过期预订自动取消并释放预留; 超时提货单关闭;
 *                 清理过期会话与旧日志;
 *   每分钟        低库存预警;
 *   每 24 分钟    前一日营收汇总进 daily_report。
 * 注意: 本模块绝不能引入线程 —— fork 子进程会继承"其他线程持有的锁",
 * 子进程一旦撞上就会永久死锁(这正是本系统曾复现过的缺陷)。 */
#include "common.h"
#include "task.h"
#include "biz.h"
#include "db.h"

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

/* ------------------------------------------------ 节拍入口 ---------------- */
void task_tick(void)
{
    static time_t last = 0;              /* 节流: 至少间隔 30 秒执行一轮 */
    static int tick = 0;
    static int first = 1;

    time_t now = time(NULL);
    if (!first && now - last < 30) return;
    last = now;

    if (first) {
        first = 0;
        log_task("startup", "后台任务已随服务启动");
        daily_rollup("启动即汇总");      /* 部署/重启后立即补齐昨日汇总 */
        return;
    }

    tick++;
    expire_reservations();
    cancel_stale_visits();
    if (tick % 2 == 0) low_stock_check();        /* 每分钟 */
    if (tick % 20 == 0) cleanup();               /* 每 10 分钟 */
    if (tick % 48 == 0) daily_rollup("周期汇总"); /* 每 24 分钟兜底 */
}
