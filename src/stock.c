/* stock.c —— 全局共享的库存原子操作与建档工具
 * 核心一致性手段: 任何库存变动都在事务里做"带条件的单行 UPDATE",
 * 受影响行数 != 1 即视为库存竞争失败, 整体回滚。 */
#include "common.h"
#include "biz.h"
#include "db.h"

/* ------------------------------------------------ 库位与预留 -------------- */

/* 选一个可用量 >= qty 的启用库位(行锁), 返回 stock_id, 无则 -1 */
int stock_pick(int product_id, int qty)
{
    MYSQL_RES *res = db_q(
        "SELECT s.stock_id FROM stock s JOIN slot k ON k.slot_id = s.slot_id "
        "WHERE s.product_id=%d AND k.active=1 AND s.qty - s.reserved >= %d "
        "ORDER BY (s.qty - s.reserved) DESC LIMIT 1 FOR UPDATE",
        product_id, qty);
    if (!res) return -1;
    MYSQL_ROW row = mysql_fetch_row(res);
    int sid = row ? atoi(row[0]) : -1;
    mysql_free_result(res);
    return sid;
}

/* 预留: 成功 1, 库存竞争失败 0 */
int stock_reserve(int stock_id, int qty)
{
    return db_x("UPDATE stock SET reserved = reserved + %d "
                "WHERE stock_id=%d AND qty - reserved >= %d", qty, stock_id, qty) == 1;
}

/* 释放预留 */
int stock_release(int stock_id, int qty)
{
    return db_x("UPDATE stock SET reserved = reserved - %d "
                "WHERE stock_id=%d AND reserved >= %d", qty, stock_id, qty) == 1;
}

/* 由 (商品,库位) 反查 stock_id, 无则 -1 */
int stock_id_of(int product_id, int slot_id)
{
    char *v = db_one("SELECT stock_id FROM stock WHERE product_id=%d AND slot_id=%d",
                     product_id, slot_id);
    return v ? atoi(v) : -1;
}

/* ------------------------------------------------ 顾客建档 ---------------- */

/* 按身份证找顾客, 没有则建档(初始密码 123456), 返回 customer_id 或 -1
 * 并发首建同一身份证可能撞 UNIQUE 约束, 失败后重查一次即可拿到对方建好的 */
long long customer_upsert(const char *name, const char *phone,
                          const char *gender, const char *id_card)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        char *exist = db_one("SELECT customer_id FROM customer WHERE id_card='%s'",
                             esc(id_card));
        if (!exist) return -1;
        long long id = atoll(exist);
        if (id > 0) return id;
        id = db_ins("INSERT INTO customer (name, phone, gender, id_card, pwd_hash) "
                    "VALUES ('%s','%s','%s','%s',%s)",
                    esc(name), esc(phone), esc(gender), esc(id_card), pwd_sql("123456"));
        if (id > 0) return id;           /* 建档成功 */
        /* 撞 UNIQUE: 对方并发建档已完成, 重查一次 */
    }
    return -1;
}

/* ------------------------------------------------ 创建提货单 -------------- */

/* 创建提货单: 选位 -> 预留 -> 价格快照 -> 插入, 任一步失败回滚
 * from_rid: 来源预订(可为 0=现场登记); staff_id: 经手店员(可为 0=顾客自助) */
long long visit_create(int customer_id, int product_id, int qty, int from_rid,
                       int staff_id, char *err, size_t errn)
{
    db_tx_begin();
    int sid = stock_pick(product_id, qty);
    if (sid < 0) {
        db_tx_rollback();
        snprintf(err, errn, "库存不足,无法登记");
        return -1;
    }
    if (!stock_reserve(sid, qty)) {
        db_tx_rollback();
        snprintf(err, errn, "库存竞争失败,请重试");
        return -1;
    }
    char *price = db_one("SELECT price FROM product WHERE product_id=%d", product_id);
    char *slot  = db_one("SELECT slot_id FROM stock WHERE stock_id=%d", sid);
    if (!price || !slot) {
        db_tx_rollback();
        snprintf(err, errn, "商品不存在");
        return -1;
    }
    /* staff_id / from_rid 允许为空, 拼成 NULL 字面量 */
    char sv[16] = "NULL", rv[16] = "NULL";
    if (staff_id > 0) snprintf(sv, sizeof sv, "%d", staff_id);
    if (from_rid > 0) snprintf(rv, sizeof rv, "%d", from_rid);

    long long vid = db_ins(
        "INSERT INTO visit (customer_id, product_id, slot_id, staff_id, qty, "
        "unit_price, status, from_rid) "
        "VALUES (%d, %d, %s, %s, %d, %s, '进行中', %s)",
        customer_id, product_id, slot, sv, qty, price, rv);
    if (vid <= 0) {
        db_tx_rollback();
        snprintf(err, errn, "登记失败:%s", db_err());
        return -1;
    }
    db_tx_commit();
    return vid;
}
