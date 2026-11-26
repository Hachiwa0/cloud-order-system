/* biz_clerk.c —— 前台店员台
 * 对应参考系统前台五大职责: 登记就诊、核验预约转就诊、缴费结算、
 * 收费报表收款、查看顾客简略信息。 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "db.h"

/* ------------------------------------------------ 小工具 ------------------ */
static void goto_msg(int fd, const char *path, const char *msg)
{
    char loc[256];
    snprintf(loc, sizeof loc, "%s%s?msg=%s", g_cfg.base, path, urlenc(msg));
    redirect(fd, loc, NULL);
}

/* 结算一张提货单: 扣库存 -> 扣余额(可选) -> 记流水 -> 单据完结, 全程事务 */
static void settle_visit(int fd, Session *s, long vid, const char *method)
{
    int member = strcmp(method, "会员余额") == 0;
    if (!member && strcmp(method, "现金") != 0) {
        goto_msg(fd, "/clerk", "支付方式不合法");
        return;
    }
    db_tx_begin();
    MYSQL_RES *res = db_q(
        "SELECT w.customer_id, w.product_id, w.slot_id, w.qty, w.unit_price, w.status "
        "FROM visit w WHERE w.visit_id=%ld FOR UPDATE", vid);
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    if (!row || strcmp(row[5], "进行中") != 0) {
        if (res) mysql_free_result(res);
        db_tx_rollback();
        goto_msg(fd, "/clerk", "提货单不存在或已结算");
        return;
    }
    int cust = atoi(row[0]), pid = atoi(row[1]), qty = atoi(row[3]);
    double price = atof(row[4]);
    int slt = row[2] ? atoi(row[2]) : 0;    /* slot_id 理论可空, 防御性守卫 */
    mysql_free_result(res);

    /* 库存: 实扣数量并释放预留 */
    int sid = stock_id_of(pid, slt);
    if (sid <= 0 ||
        db_x("UPDATE stock SET qty = qty - %d, reserved = reserved - %d "
             "WHERE stock_id=%d AND qty >= %d AND reserved >= %d",
             qty, qty, sid, qty, qty) != 1) {
        db_tx_rollback();
        goto_msg(fd, "/clerk", "库存状态异常,结算已回滚");
        return;
    }
    double amount = price * qty;
    double member_paid = member ? amount : 0, cash_paid = member ? 0 : amount;

    /* 会员余额支付: 余额不足则整体回滚 */
    if (member &&
        db_x("UPDATE customer SET balance = balance - %.2f "
             "WHERE customer_id=%d AND balance >= %.2f",
             amount, cust, amount) != 1) {
        db_tx_rollback();
        goto_msg(fd, "/clerk", "会员余额不足,请改用现金");
        return;
    }
    if (db_x("INSERT INTO payment (visit_id, amount, method, staff_id) "
             "VALUES (%ld, %.2f, '%s', %d)", vid, amount, esc(method), s->ref_id) < 0 ||
        db_x("UPDATE visit SET status='已结算', amount=%.2f, member_paid=%.2f, "
             "cash_paid=%.2f, staff_id=%d, finished_at=NOW() WHERE visit_id=%ld",
             amount, member_paid, cash_paid, s->ref_id, vid) < 0) {
        db_tx_rollback();
        goto_msg(fd, "/clerk", "结算写库失败,已回滚");
        return;
    }
    db_tx_commit();
    goto_msg(fd, "/clerk", "结算成功");
}

/* ================================================ 店员台首页 ============== */
void cl_home(int fd, Req *r, Session *s)
{
    const char *B = g_cfg.base;
    SB b; sb_init(&b);

    /* 1) 待核验预订 -> 分配库位转提货单 */
    sb_addf(&b, "<div class=card><h2>① 待核验预订</h2><table>"
                "<tr><th>单号</th><th>顾客</th><th>商品</th><th>数量</th>"
                "<th>预占库位</th><th>预计到店</th><th>核验分配</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT v.reservation_id, c.name, p.name, v.qty, k.code, v.expect_time, "
        "       v.product_id, v.slot_id "
        "FROM reservation v JOIN customer c ON c.customer_id = v.customer_id "
        "JOIN product p ON p.product_id = v.product_id "
        "LEFT JOIN slot k ON k.slot_id = v.slot_id "
        "WHERE v.status='预订中' ORDER BY v.expect_time LIMIT 100");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                        "<td>%s</td><td>%s</td><td>"
                        "<form method=post action=\"%s/cl_verify\" class=row>"
                        "<input type=hidden name=rid value=%s>"
                        "<input type=hidden name=pid value=%s>"
                        "<select name=slot_id>", row[0], h(row[1]), h(row[2]), row[3],
                    row[4] ? row[4] : "-", row[5], B, row[0], row[6]);
            /* 候选库位: 启用且可用量足够; 默认选中预订时预占的库位 */
            MYSQL_RES *ss = db_q(
                "SELECT k.slot_id, k.code, s.qty - s.reserved "
                "FROM slot k JOIN stock s ON s.slot_id = k.slot_id "
                "WHERE k.active=1 AND s.product_id=%s AND s.qty - s.reserved >= %s "
                "ORDER BY k.code", row[6], row[3]);
            int any = 0;
            if (ss) {
                for (MYSQL_ROW sr = mysql_fetch_row(ss); sr; sr = mysql_fetch_row(ss)) {
                    sb_addf(&b, "<option value=%s%s>%s(余%s)</option>",
                            sr[0], atoi(sr[0]) == atoi(row[7] ? row[7] : "-1") ? " selected" : "",
                            sr[1], sr[2]);
                    any = 1;
                }
                mysql_free_result(ss);
            }
            if (any) sb_addf(&b, "</select><button>核验转提货</button></form></td></tr>");
            else     sb_addf(&b, "无可分配库位</td></tr>");
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 2) 进行中提货单 -> 结算收款 */
    sb_addf(&b, "<div class=card><h2>② 进行中提货单(待结算)</h2><table>"
                "<tr><th>单号</th><th>顾客</th><th>商品</th><th>数量</th>"
                "<th>取货台</th><th>单价</th><th>应付</th><th>登记方式</th><th>结算</th></tr>");
    res = db_q(
        "SELECT w.visit_id, c.name, p.name, w.qty, k.code, w.unit_price, "
        "       w.unit_price * w.qty, IF(w.from_rid IS NULL,'现场登记','预订核验') "
        "FROM visit w JOIN customer c ON c.customer_id = w.customer_id "
        "JOIN product p ON p.product_id = w.product_id "
        "LEFT JOIN slot k ON k.slot_id = w.slot_id "
        "WHERE w.status='进行中' ORDER BY w.visit_id LIMIT 100");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                        "<td>¥%.2f</td><td><b>¥%.2f</b></td><td>%s</td><td>"
                        "<form method=post action=\"%s/cl_settle\" class=row>"
                        "<input type=hidden name=vid value=%s>"
                        "<select name=method><option>现金</option>"
                        "<option>会员余额</option></select>"
                        "<button>收款</button></form></td></tr>",
                    row[0], h(row[1]), h(row[2]), row[3], row[4] ? row[4] : "-",
                    atof(row[5]), atof(row[6]), row[7], B, row[0]);
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 3) 帮顾客现场登记 */
    sb_addf(&b,
        "<div class=\"card narrow\"><h2>③ 顾客现场登记(未预订)</h2>"
        "<form method=post action=\"%s/cl_walkin\">"
        "<p><label>姓名</label><input name=name required>"
        "<label>手机号</label><input name=phone required></p>"
        "<p><label>性别</label><select name=gender><option>男</option>"
        "<option>女</option><option>其他</option></select>"
        "<label>身份证号</label><input name=id_card maxlength=18 required></p>"
        "<p><label>商品</label><select name=product_id>", B);
    sb_product_options(&b, 0);
    sb_addf(&b, "</select><label>数量</label>"
        "<input name=qty type=number value=1 min=1 max=999></p>"
        "<button>登记提货单</button></form></div>", B);
    page(fd, r, s, "店员台", b.p);
    sb_free(&b);
}

/* ================================================ 核验预订转提货单 ======= */
void cl_verify(int fd, Req *r, Session *s)
{
    long rid = num_or(fp(r, "rid"), 0);
    long slot = num_or(fp(r, "slot_id"), 0);
    db_tx_begin();
    MYSQL_RES *res = db_q(
        "SELECT product_id, slot_id, qty, status FROM reservation "
        "WHERE reservation_id=%ld FOR UPDATE", rid);
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    if (!row || strcmp(row[3], "预订中") != 0) {
        if (res) mysql_free_result(res);
        db_tx_rollback();
        goto_msg(fd, "/clerk", "预订不存在或已不是预订中状态");
        return;
    }
    int pid = atoi(row[0]), old_slot = row[1] ? atoi(row[1]) : 0, qty = atoi(row[2]);
    mysql_free_result(res);

    /* 把预留从预占库位挪到店员选定的库位 */
    int old_sid = old_slot > 0 ? stock_id_of(pid, old_slot) : -1;
    if (old_sid > 0 && !stock_release(old_sid, qty)) {
        db_tx_rollback();
        goto_msg(fd, "/clerk", "释放原预留失败");
        return;
    }
    int new_sid = stock_id_of(pid, (int)slot);
    if (new_sid <= 0 || !stock_reserve(new_sid, qty)) {
        db_tx_rollback();
        goto_msg(fd, "/clerk", "所选库位可用量不足");
        return;
    }
    char *cust = db_one(
        "SELECT customer_id FROM reservation WHERE reservation_id=%ld", rid);
    if (db_x("UPDATE reservation SET status='已完成', slot_id=%ld WHERE reservation_id=%ld",
             slot, rid) < 0 ||
        !cust ||
        db_x("INSERT INTO visit (customer_id, product_id, slot_id, staff_id, qty, "
             "unit_price, status, from_rid) "
             "SELECT %s, %d, %ld, %d, %d, p.price, '进行中', %ld "
             "FROM product p WHERE p.product_id=%d",
             cust, pid, slot, s->ref_id, qty, rid, pid) < 0) {
        db_tx_rollback();
        goto_msg(fd, "/clerk", "核验写库失败,已回滚");
        return;
    }
    db_tx_commit();
    goto_msg(fd, "/clerk", "核验成功,已转入提货单");
}

/* ================================================ 结算收款 ================ */
void cl_settle(int fd, Req *r, Session *s)
{
    if (strcmp(s->role, "clerk") != 0 && strcmp(s->role, "admin") != 0) {
        goto_msg(fd, "/login", "请以店员身份登录");
        return;
    }
    settle_visit(fd, s, num_or(fp(r, "vid"), 0), fp(r, "method"));
}

/* ================================================ 现场登记提交 =========== */
void cl_walkin(int fd, Req *r, Session *s)
{
    const char *name = fp(r, "name");
    const char *phone = fp(r, "phone");
    const char *gender = fp(r, "gender");
    const char *idc = fp(r, "id_card");
    long product_id = num_or(fp(r, "product_id"), 0);
    long qty = num_or(fp(r, "qty"), 0);
    if (!name[0] || !phone[0] || strlen(idc) != 18 || product_id <= 0 ||
        qty < 1 || qty > 999) {
        goto_msg(fd, "/clerk", "信息不完整(身份证18位)");
        return;
    }
    long long cid = customer_upsert(name, phone, gender, idc);
    if (cid <= 0) {
        goto_msg(fd, "/clerk", "顾客建档失败");
        return;
    }
    char err[128];
    long long vid = visit_create((int)cid, (int)product_id, (int)qty, 0,
                                 s->ref_id, err, sizeof err);
    if (vid > 0) goto_msg(fd, "/clerk", "登记成功,已生成提货单");
    else goto_msg(fd, "/clerk", err);
}

/* ================================================ 顾客简略信息速查 ======= */
void cl_brief(int fd, Req *r, Session *s)
{
    const char *kw = fp(r, "kw");
    SB b; sb_init(&b);
    sb_addf(&b,
        "<div class=card><h2>顾客简略信息</h2>"
        "<form method=get class=row><input name=kw placeholder=\"姓名或手机号\" value=\"%s\">"
        "<button>查询</button></form>", h(kw));
    if (kw[0]) {
        sb_addf(&b, "<table><tr><th>顾客</th><th>手机号</th><th>当前动态</th>"
                    "<th>商品</th><th>数量</th><th>库位</th><th>状态</th></tr>");
        /* 预订中 + 进行中两路 UNION, 展示每位顾客的"当前动态" */
        MYSQL_RES *res = db_q(
            "(SELECT c.name, c.phone, '预订待核验', p.name, v.qty, k.code, v.status "
            " FROM reservation v JOIN customer c ON c.customer_id=v.customer_id "
            " JOIN product p ON p.product_id=v.product_id "
            " LEFT JOIN slot k ON k.slot_id=v.slot_id "
            " WHERE v.status='预订中' AND (c.name LIKE '%%%s%%' OR c.phone LIKE '%%%s%%')) "
            "UNION ALL "
            "(SELECT c.name, c.phone, '提货进行中', p.name, w.qty, k.code, w.status "
            " FROM visit w JOIN customer c ON c.customer_id=w.customer_id "
            " JOIN product p ON p.product_id=w.product_id "
            " LEFT JOIN slot k ON k.slot_id=w.slot_id "
            " WHERE w.status='进行中' AND (c.name LIKE '%%%s%%' OR c.phone LIKE '%%%s%%')) "
            "LIMIT 100", esc(kw), esc(kw), esc(kw), esc(kw));
        if (res) {
            for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
                sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                            "<td>%s</td><td>%s</td><td>%s</td></tr>",
                        h(row[0]), h(row[1]), row[2], h(row[3]), row[4],
                        row[5] ? row[5] : "-", row[6]);
            mysql_free_result(res);
        }
        sb_addf(&b, "</table>");
    }
    sb_addf(&b, "</div>");
    page(fd, r, s, "顾客速查", b.p);
    sb_free(&b);
}
