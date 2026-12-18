#include "biz.h"

static void verify_form(Req *r, MYSQL_ROW row) {
    /* 原库位已含本单的预留，不能再要求有同样多的空闲库存。 */
    MYSQL_RES *choices = db_q("SELECT k.slot_id,CONCAT(k.code,' · 余 ',s.qty-s.reserved) "
        "FROM stock s JOIN slot k USING(slot_id) WHERE k.active=1 AND s.product_id=%s "
        "AND (s.slot_id=%s OR s.qty-s.reserved>=%s) ORDER BY k.code", row[6], row[7], row[3]);
    if (!choices || !mysql_num_rows(choices)) {
        if (choices) mysql_free_result(choices);
        html(r, "<span class=warn>无可分配库位</span>");
        return;
    }
    html(r, VIEW_verify, row[0]);
    options(r, choices, atoi(row[7]));
    html(r, "</select><button>核验转提货</button></form>");
}

static void payment_form(Req *r, MYSQL_ROW row) { html(r, VIEW_payment, row[0]); }

void cl_home(Req *r) {
    page(r, "店员工作台");
    table(r, "待核验预订", "单号|顾客|商品|数量|预占库位|预计到店",
        db_q("SELECT reservation_id,c.name,p.name,qty,k.code,expect_time,v.product_id,IFNULL(v.slot_id,0) "
             "FROM reservation v JOIN customer c USING(customer_id) JOIN product p USING(product_id) "
             "LEFT JOIN slot k USING(slot_id) WHERE v.status='预订中' ORDER BY expect_time LIMIT 100"), verify_form);
    table(r, "进行中提货单 · 待结算", "单号|顾客|商品|数量|取货台|单价|应付|登记方式",
        db_q("SELECT visit_id,c.name,p.name,qty,k.code,CONCAT('¥',unit_price),CONCAT('¥',unit_price*qty),"
             "IF(from_rid IS NULL,'现场登记','预订核验') FROM visit JOIN customer c USING(customer_id) "
             "JOIN product p USING(product_id) LEFT JOIN slot k USING(slot_id) "
             "WHERE status='进行中' ORDER BY visit_id LIMIT 100"), payment_form);
    html(r, VIEW_walk_in);
    products(r, 0);
    html(r, VIEW_quantity "<button>登记提货单</button></form></section>");
}

void cl_walkin(Req *r) { walk_in(r, 1); }

void cl_verify(Req *r) {
    int ok = begin() && finish(move_reservation(number(r, "rid", 0), number(r, "slot_id", 0), r->id));
    go(r, "/clerk", ok ? "核验成功,已转入提货单" : "核验失败，请检查预订状态和库位库存");
}

void cl_settle(Req *r) {
    int vid = number(r, "vid", 0);
    const char *method = field(r, "method");
    int member = eq(method, "会员余额");
    if (!member && !eq(method, "现金")) { go(r, "/clerk", "支付方式不合法"); return; }
    /* 状态条件既加锁又防重复收款。所有金额从提货时的单价快照计算，任一步失败都撤销。 */
    const char *error = NULL;
    if (!begin() || db_x("UPDATE visit SET status='已结算',amount=unit_price*qty,"
        "member_paid=IF(%d,unit_price*qty,0),cash_paid=IF(%d,0,unit_price*qty),staff_id=%d,finished_at=NOW() "
        "WHERE visit_id=%d AND status='进行中'", member, member, r->id, vid) != 1)
        error = "提货单不存在或已结算";
    else if (db_x("UPDATE stock s JOIN visit v USING(product_id,slot_id) "
        "SET s.qty=s.qty-v.qty,s.reserved=s.reserved-v.qty "
        "WHERE v.visit_id=%d AND s.reserved>=v.qty AND s.qty>=v.qty", vid) != 1)
        error = "库存状态异常,结算已回滚";
    else if (member && db_x("UPDATE customer c JOIN visit v USING(customer_id) SET c.balance=c.balance-v.amount "
        "WHERE v.visit_id=%d AND c.balance>=v.amount", vid) != 1)
        error = "会员余额不足,请改用现金";
    else if (db_x("INSERT INTO payment(visit_id,amount,method,staff_id) "
        "SELECT visit_id,amount,'%s',staff_id FROM visit WHERE visit_id=%d", method, vid) != 1)
        error = "结算写库失败,已回滚";
    if (finish(!error)) { go(r, "/clerk", "结算成功"); return; }
    go(r, "/clerk", error ? error : "结算提交失败，请核对单据");
}

void cl_brief(Req *r) {
    const char *kw = field(r, "kw");
    page(r, "顾客速查");
    html(r, VIEW_lookup, "姓名或手机号", h(kw));
    if (!*kw) return;
    const char *like = esc(kw);
    table(r, "顾客简略信息", "顾客|手机号|当前动态|商品|数量|库位|状态",
        db_q("SELECT c.name,c.phone,a.kind,p.name,qty,k.code,status FROM ("
             "SELECT customer_id,product_id,slot_id,qty,status,'预订待核验' kind FROM reservation WHERE status='预订中' "
             "UNION ALL SELECT customer_id,product_id,slot_id,qty,status,'提货进行中' FROM visit WHERE status='进行中') a "
             "JOIN customer c USING(customer_id) JOIN product p USING(product_id) LEFT JOIN slot k USING(slot_id) "
             "WHERE c.name LIKE '%%%s%%' OR c.phone LIKE '%%%s%%' LIMIT 100", like, like), NULL);
}
