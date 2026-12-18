#include "biz.h"

/* 一张单只占一个启用库位。行锁串行化选位，条件 UPDATE 是库存的最后一道检查。 */
static int hold(int product, int slot, int qty) {
    return db_x("UPDATE stock s JOIN slot k USING(slot_id) SET s.reserved=s.reserved+%d "
        "WHERE s.product_id=%d AND s.slot_id=%d AND k.active=1 AND s.qty-s.reserved>=%d",
        qty, product, slot, qty) == 1;
}

int reserve_slot(int product, int qty) {
    MYSQL_RES *res = db_q("SELECT s.slot_id FROM stock s JOIN slot k USING(slot_id) "
        "WHERE s.product_id=%d AND k.active=1 AND s.qty-s.reserved>=%d "
        "ORDER BY s.qty-s.reserved DESC,s.slot_id LIMIT 1 FOR UPDATE", product, qty);
    if (!res) return 0;
    MYSQL_ROW row = mysql_fetch_row(res);
    int slot = row ? atoi(row[0]) : 0;
    mysql_free_result(res);
    return slot && hold(product, slot, qty) ? slot : 0;
}

/* 取消和定时清理走同一条原子更新。owner 非零表示顾客主动取消，否则复核超时条件。
 * 已分配的单据必须能同时释放库存；历史数据允许 slot_id 为空，此时只变更单据。 */
int close_order(int visit, int id, int owner) {
    char guard[96];
    const char *condition = visit ? "o.started_at<NOW()-INTERVAL 24 HOUR"
                                  : "o.expect_time<NOW()-INTERVAL 2 HOUR";
    if (owner) {
        snprintf(guard, sizeof guard, "o.customer_id=%d", owner);
        condition = guard;
    }
    return db_x("UPDATE %s o LEFT JOIN stock s USING(product_id,slot_id) "
        "SET s.reserved=s.reserved-o.qty,o.status='%s' WHERE o.%s=%d "
        "AND o.status='%s' AND (o.slot_id IS NULL OR s.reserved>=o.qty) AND %s",
        visit ? "visit" : "reservation", owner || visit ? "已取消" : "已过期",
        visit ? "visit_id" : "reservation_id", id, visit ? "进行中" : "预订中", condition) > 0;
}

/* 核验时把占用从预订单转到提货单；原库位的预留属于本单，可以原地复用。 */
int move_reservation(int rid, int slot, int staff) {
    MYSQL_RES *res = db_q("SELECT product_id,slot_id,qty FROM reservation "
        "WHERE reservation_id=%d AND status='预订中' FOR UPDATE", rid);
    if (!res) return 0;
    MYSQL_ROW row = mysql_fetch_row(res);
    int ok = row != NULL;
    if (ok && row[1]) {
        ok = db_x("UPDATE stock SET reserved=reserved-%s WHERE product_id=%s "
                  "AND slot_id=%s AND reserved>=%s", row[2], row[0], row[1], row[2]) == 1;
    }
    if (ok) ok = hold(atoi(row[0]), slot, atoi(row[2]));
    mysql_free_result(res);
    return ok && db_x("UPDATE reservation SET status='已完成',slot_id=%d WHERE reservation_id=%d", slot, rid) == 1
        && db_x("INSERT INTO visit(customer_id,product_id,slot_id,staff_id,qty,unit_price,status,from_rid) "
                "SELECT customer_id,product_id,slot_id,%d,qty,p.price,'进行中',reservation_id "
                "FROM reservation JOIN product p USING(product_id) WHERE reservation_id=%d", staff, rid) == 1;
}

void walk_in(Req *r, int clerk) {
    int pid = number(r, "product_id", 0), qty = number(r, "qty", 0), cid = r->id;
    const char *name = field(r, "name"), *phone = field(r, "phone"), *back = clerk ? "/clerk" : "/arrive";
    if (!pid || !qty || qty > 999 || (clerk && (!*name || !phone_ok(phone)))) {
        go(r, back, clerk ? "信息不完整(手机号须11位数字且以1开头)" : "请正确填写商品与数量");
        return;
    }
    int slot = begin() ? reserve_slot(pid, qty) : 0;
    /* 代录也在同一事务中，商品缺货或建单失败时不能留下散客空档案。 */
    if (slot && clerk) {
        int n = db_x("INSERT INTO customer(name,phone,gender,pwd_hash) VALUES('%s','%s','%s',%s) "
            "ON DUPLICATE KEY UPDATE customer_id=LAST_INSERT_ID(customer_id)",
            esc(name), esc(phone), esc(field(r, "gender")), pwd_sql("123456"));
        cid = n >= 0 ? db_id() : 0;
    }
    int ok = slot && cid && db_x("INSERT INTO visit(customer_id,product_id,slot_id,staff_id,qty,unit_price,status) "
        "SELECT %d,product_id,%d,NULLIF(%d,0),%d,price,'进行中' FROM product WHERE product_id=%d",
        cid, slot, clerk ? r->id : 0, qty, pid) == 1;
    if (!finish(ok)) { go(r, back, slot ? "登记失败,请重试" : "库存不足,无法登记"); return; }
    go(r, clerk ? back : "/my", clerk ? "登记成功,已生成提货单" : "登记成功,请前往取货台取货,再到前台结算");
}
