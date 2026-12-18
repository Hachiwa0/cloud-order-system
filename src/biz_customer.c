#include "biz.h"

static void product_card(Req *r, MYSQL_ROW row) {
    int limit = atoi(row[6]);
    const char *stock = !limit ? "sold" : atoi(row[5]) <= atoi(row[7]) ? "low" : "ready";
    html(r, VIEW_product, row[0], h(row[1]), stock, limit ? "可用 " : "已售罄", limit ? row[5] : "",
         h(row[4]), h(row[1]), h(row[2]), row[3]);
    if (!limit) html(r, "<button disabled>暂时缺货</button>");
    else if (!eq(r->role, "customer")) html(r, VIEW_sign_in, row[0], h(row[1]));
    else html(r, VIEW_reserve, h(row[1]), h(row[1]), row[3], row[0], limit, limit,
              date_at(60, "%Y-%m-%dT%H:%M"), date_at(7200, "%Y-%m-%dT%H:%M"));
    html(r, "</div></article>");
}

void pg_home(Req *r) {
    const char *kw = field(r, "kw");
    int zone = number(r, "zone", 0);
    page(r, "商品目录");
    html(r, VIEW_hero, h(kw), zone, h(kw), zone ? "false" : "true");
    MYSQL_RES *res = db_q("SELECT zone_id,name FROM zone ORDER BY zone_id");
    MYSQL_ROW row;
    if (res) {
        while ((row = mysql_fetch_row(res)))
            html(r, VIEW_category, row[0], zone == atoi(row[0]) ? "true" : "false", h(row[1]));
        mysql_free_result(res);
    }
    /* 可用量是启用库位合计，但每单不拆库位，输入上限取单个库位最大可用量。 */
    const char *like = esc(kw);
    res = db_q("SELECT p.product_id,p.name,p.spec,p.price,z.name,"
        "SUM(IF(k.active,s.qty-s.reserved,0)),LEAST(999,MAX(IF(k.active,s.qty-s.reserved,0))),p.warn_qty "
        "FROM product p JOIN zone z USING(zone_id) LEFT JOIN stock s USING(product_id) "
        "LEFT JOIN slot k ON k.slot_id=s.slot_id WHERE (%d=0 OR p.zone_id=%d) "
        "AND (p.name LIKE '%%%s%%' OR p.spec LIKE '%%%s%%') "
        "GROUP BY p.product_id,p.name,p.spec,p.price,z.name,p.warn_qty ORDER BY p.product_id", zone, zone, like, like);
    html(r, VIEW_results, res ? (unsigned long long)mysql_num_rows(res) : 0);
    if (!res) html(r, "<p>查询失败，请稍后再试</p>");
    else {
        if (!mysql_num_rows(res)) html(r, VIEW_no_products);
        while ((row = mysql_fetch_row(res))) product_card(r, row);
        mysql_free_result(res);
    }
    html(r, "</section>");
}

void pg_reg(Req *r) {
    if (!r->post) {
        page(r, "注册");
        html(r, VIEW_register);
        return;
    }
    const char *name = field(r, "name"), *phone = field(r, "phone"), *pwd = field(r, "password");
    if (!*name || !phone_ok(phone) || strlen(pwd) < 6) {
        go(r, "/reg", "请完整填写(手机号须11位数字且以1开头,密码至少6位)");
        return;
    }
    if (db_x("INSERT INTO customer(name,phone,gender,pwd_hash) VALUES('%s','%s','%s',%s)",
             esc(name), esc(phone), esc(field(r, "gender")), pwd_sql(pwd)) != 1) {
        MYSQL_RES *dup = db_q("SELECT 1 FROM customer WHERE phone='%s'", esc(phone));
        go(r, "/reg", dup && mysql_num_rows(dup) ? "该手机号已注册,请直接登录" : "注册失败,请重试");
        if (dup) mysql_free_result(dup);
        return;
    }
    session_start(r, db_id(), name, "customer", "注册成功,欢迎光临,可先挑选商品预订");
}

void pg_login(Req *r) {
    if (!r->post) {
        page(r, "登录");
        html(r, VIEW_login);
        return;
    }
    const char *acc = field(r, "account"), *pwd = pwd_sql(field(r, "password"));
    int staff = eq(field(r, "as"), "staff");
    if (staff && !digits(acc)) { go(r, "/login", "工号须为纯数字"); return; }
    MYSQL_RES *res = staff
        ? db_q("SELECT staff_id,name,role FROM staff WHERE staff_id=%d AND pwd_hash=%s AND work_status<>'离职'",
               number(r, "account", 0), pwd)
        : db_q("SELECT customer_id,name,'customer' FROM customer WHERE phone='%s' AND pwd_hash=%s", esc(acc), pwd);
    if (!res) { go(r, "/login", "系统繁忙,请稍后再试"); return; }
    MYSQL_ROW row = mysql_fetch_row(res);
    if (row) session_start(r, atoi(row[0]), row[1], row[2], staff ? "" : "登录成功,欢迎回来");
    else go(r, "/login", staff ? "工号或密码错误,或账号已离职" : "账号或密码错误");
    mysql_free_result(res);
}

/* 表单使用 T 分隔，兼容 YYYY-MM-DD HH:MM:SS；预约精确到分钟。 */
static int appointment(const char *input, char out[20]) {
    size_t len = strlen(input);
    if ((len != 16 && len != 19) || (input[10] != 'T' && input[10] != ' ')) return 0;
    if (len == 19 && (input[16] != ':' || !digits(input+17) || atoi(input+17) >= 60)) return 0;
    snprintf(out, 20, "%.16s", input);
    out[10] = 0;
    if (!valid_date(out) || !valid_time(out+11)) return 0;
    out[10] = ' ';
    return 1;
}

void pg_reserve(Req *r) {
    int pid = number(r, "product_id", 0), qty = number(r, "qty", 0);
    char dt[20];
    if (!pid || !qty || qty > 999 || !appointment(field(r, "expect_time"), dt)) {
        go(r, "/", "参数不完整,请重新填写");
        return;
    }
    if (strcmp(dt, date_at(0, "%Y-%m-%d %H:%M")) <= 0) {
        go(r, "/", "预计到店时间须晚于当前时间");
        return;
    }
    int slot = begin() ? reserve_slot(pid, qty) : 0;
    int ok = slot && db_x("INSERT INTO reservation(customer_id,product_id,slot_id,qty,expect_time) "
        "VALUES(%d,%d,%d,%d,'%s')", r->id, pid, slot, qty, dt) == 1;
    if (!finish(ok)) { go(r, "/", slot ? "预订失败,请重试" : "库存不足,预订失败"); return; }
    go(r, "/my", "预订成功,库存已预留,请按时到店");
}

static void cancel_button(Req *r, MYSQL_ROW row) {
    if (eq(row[5], "预订中")) html(r, VIEW_cancel, row[0]);
    else html(r, "—");
}

void pg_my(Req *r) {
    page(r, "我的订单");
    table(r, "我的预订", "单号|商品|数量|预占库位|预计到店|状态",
        db_q("SELECT reservation_id,p.name,qty,k.code,expect_time,status FROM reservation "
             "JOIN product p USING(product_id) LEFT JOIN slot k USING(slot_id) "
             "WHERE customer_id=%d ORDER BY reservation_id DESC LIMIT 50", r->id), cancel_button);
    table(r, "我的提货单", "单号|商品|数量|取货台|单价|金额|状态",
        db_q("SELECT visit_id,p.name,qty,k.code,CONCAT('¥',unit_price),CONCAT('¥',IF(status='进行中',qty*unit_price,amount)),status "
             "FROM visit JOIN product p USING(product_id) LEFT JOIN slot k USING(slot_id) "
             "WHERE customer_id=%d ORDER BY visit_id DESC LIMIT 50", r->id), NULL);
    html(r, VIEW_continue);
}

void pg_cancel(Req *r) {
    int ok = begin() && finish(close_order(0, number(r, "rid", 0), r->id));
    go(r, "/my", ok ? "已取消,预留库存已释放" : "预订不存在或状态不允许取消");
}

void pg_arrive(Req *r) {
    if (r->post) { walk_in(r, 0); return; }
    page(r, "到店登记");
    html(r, VIEW_arrive, h(r->name));
    products(r, 0);
    html(r, VIEW_quantity VIEW_arrive_end);
}
