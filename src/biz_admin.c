/* biz_admin.c —— 管理后台
 * 对应参考系统管理员职责: 诊室/医生排班 -> 库位/员工排班,
 * 账单查询 -> 营收统计, 患者查询 -> 顾客查询, 员工信息增改 -> 员工管理,
 * 外加库存管理(商品/入库/低库存预警)。 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "db.h"

#include <ctype.h>

static void goto_msg(int fd, const char *path, const char *msg)
{
    char loc[256];
    snprintf(loc, sizeof loc, "%s%s?msg=%s", g_cfg.base, path, urlenc(msg));
    redirect(fd, loc, NULL);
}

/* 页面顶部的后台子导航 */
static void subnav(SB *b)
{
    const char *B = g_cfg.base;
    sb_addf(b, "<div class=tabs>"
        "<a href=\"%s/admin\">概览</a><a href=\"%s/ad_products\">商品库存</a>"
        "<a href=\"%s/ad_zones\">分区</a><a href=\"%s/ad_slots\">库位</a>"
        "<a href=\"%s/ad_staff\">员工</a><a href=\"%s/ad_shifts\">排班</a>"
        "<a href=\"%s/ad_report\">报表</a><a href=\"%s/ad_customer\">顾客</a>"
        "<a href=\"%s/ad_tasks\">任务日志</a>"
        "<form method=post action=\"%s/ad_fix_stock\" class=row style=display:inline>"
        "<button class=del>库存对账</button></form></div>",
        B, B, B, B, B, B, B, B, B, B);
}

/* 概览统计小卡片 */
static void stat_card(SB *b, const char *label, const char *sql)
{
    char *v = db_one("%s", sql);
    sb_addf(b, "<div class=stat><div class=stat-n>%s</div><div class=stat-l>%s</div></div>",
            v && v[0] ? v : "-", label);
}

/* ================================================ 后台概览 =============== */
void ad_home(int fd, Req *r, Session *s)
{
    (void)s;
    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=cards>");
    stat_card(&b, "今日营收 ¥",
        "SELECT IFNULL(SUM(amount),0) FROM payment WHERE DATE(paid_at)=CURDATE()");
    stat_card(&b, "今日订单",
        "SELECT COUNT(*) FROM payment WHERE DATE(paid_at)=CURDATE()");
    stat_card(&b, "进行中提货单", "SELECT COUNT(*) FROM visit WHERE status='进行中'");
    stat_card(&b, "待核验预订", "SELECT COUNT(*) FROM reservation WHERE status='预订中'");
    sb_addf(&b, "</div>");

    /* 低库存预警: 可用量 <= 阈值的商品 */
    sb_addf(&b, "<div class=card><h2>低库存预警(可用量 ≤ 阈值)</h2><table>"
                "<tr><th>商品</th><th>分区</th><th>可用量</th><th>预警阈值</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT p.name, z.name, COALESCE(SUM(s.qty - s.reserved),0), p.warn_qty "
        "FROM product p JOIN zone z ON z.zone_id=p.zone_id "
        "LEFT JOIN stock s ON s.product_id=p.product_id "
        "GROUP BY p.product_id, p.name, z.name, p.warn_qty "
        "HAVING COALESCE(SUM(s.qty - s.reserved),0) <= p.warn_qty "
        "ORDER BY p.product_id LIMIT 30");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td><b class=warn>%s</b></td>"
                        "<td>%s</td></tr>", h(row[0]), h(row[1]), row[2], row[3]);
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 最近后台任务日志 */
    sb_addf(&b, "<div class=card><h2>最近定时任务</h2><table>"
                "<tr><th>时间</th><th>任务</th><th>详情</th></tr>");
    res = db_q("SELECT created_at, task, detail FROM task_log "
               "ORDER BY log_id DESC LIMIT 10");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td></tr>",
                    row[0], h(row[1]), h(row[2]));
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 近 7 日营收汇总(由定时任务每日写入 daily_report) */
    sb_addf(&b, "<div class=card><h2>近 7 日营收汇总(daily_report)</h2><table>"
                "<tr><th>日期</th><th>订单数</th><th>营收 ¥</th></tr>");
    res = db_q("SELECT day, orders, revenue FROM daily_report "
               "ORDER BY day DESC LIMIT 7");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                    row[0], row[1], atof(row[2]));
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "后台概览", b.p);
    sb_free(&b);
}

/* ================================================ 商品与库存 ============= */
void ad_products(int fd, Req *r, Session *s)
{
    (void)s;
    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>商品与库存总表</h2><table>"
                "<tr><th>ID</th><th>商品</th><th>分区</th><th>单价</th>"
                "<th>总量</th><th>预留</th><th>可用</th><th>阈值</th><th>库位分布</th><th>改</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT p.product_id, p.name, p.spec, z.name, p.price, p.warn_qty, "
        "       COALESCE(SUM(s.qty),0), COALESCE(SUM(s.reserved),0), p.product_id "
        "FROM product p JOIN zone z ON z.zone_id=p.zone_id "
        "LEFT JOIN stock s ON s.product_id=p.product_id "
        "GROUP BY p.product_id, p.name, p.spec, z.name, p.price, p.warn_qty "
        "ORDER BY p.product_id");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td>%s</td><td><b>%s</b> <small>%s</small></td><td>%s</td>"
                        "<td>¥%.2f</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>",
                    row[0], h(row[1]), h(row[2]), h(row[3]), atof(row[4]),
                    row[6], row[7], row[5] ? row[5] : "-");
            /* 该商品在各库位的分布 */
            MYSQL_RES *ss = db_q(
                "SELECT k.code, s.qty, s.reserved FROM stock s "
                "JOIN slot k ON k.slot_id=s.slot_id WHERE s.product_id=%s "
                "ORDER BY k.code", row[0]);
            if (ss) {
                for (MYSQL_ROW sr = mysql_fetch_row(ss); sr; sr = mysql_fetch_row(ss))
                    sb_addf(&b, "<small>%s:%d/预%d </small>", h(sr[0]), atoi(sr[1]), atoi(sr[2]));
                mysql_free_result(ss);
            }
            sb_addf(&b, "</td><td><a href=\"%s/ad_product_edit?id=%s\">改</a></td></tr>",
                    g_cfg.base, row[0]);
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    /* 新增商品(可带初始库存) */
    sb_addf(&b, "<div class=\"card narrow\"><h2>新增商品</h2>"
        "<form method=post action=\"%s/ad_product_add\">"
        "<p><label>分区</label><select name=zone_id>", g_cfg.base);
    MYSQL_RES *zs = db_q("SELECT zone_id, name FROM zone ORDER BY zone_id");
    if (zs) {
        for (MYSQL_ROW z = mysql_fetch_row(zs); z; z = mysql_fetch_row(zs))
            sb_addf(&b, "<option value=%s>%s</option>", z[0], h(z[1]));
        mysql_free_result(zs);
    }
    sb_addf(&b, "</select><label>名称</label><input name=name required>"
        "<label>规格</label><input name=spec></p>"
        "<p><label>单价</label><input name=price type=number step=0.01 value=9.90 required>"
        "<label>阈值</label><input name=warn_qty type=number value=10>"
        "<label>初始库位</label><select name=slot_id><option value=0>暂不入库</option>");
    sb_slot_options(&b, 0);
    sb_addf(&b, "</select><label>数量</label><input name=qty type=number value=100>"
        "</p><button>新增</button></form></div>");

    /* 快速入库 */
    sb_addf(&b, "<div class=\"card narrow\"><h2>入库(补货)</h2>"
        "<form method=post action=\"%s/ad_stock_in\">"
        "<p><label>商品</label><select name=product_id>", g_cfg.base);
    MYSQL_RES *ps = db_q("SELECT product_id, name, spec FROM product ORDER BY product_id");
    if (ps) {
        for (MYSQL_ROW p = mysql_fetch_row(ps); p; p = mysql_fetch_row(ps))
            sb_addf(&b, "<option value=%s>%s %s</option>", p[0], h(p[1]), h(p[2]));
        mysql_free_result(ps);
    }
    sb_addf(&b, "</select><label>库位</label><select name=slot_id>");
    sb_slot_options(&b, 0);
    sb_addf(&b, "</select><label>数量</label><input name=qty type=number value=50 min=1>"
        "</p><button>入库</button></form></div>");
    page(fd, r, s, "商品库存", b.p);
    sb_free(&b);
}

void ad_product_add(int fd, Req *r, Session *s)
{
    long zone_id = num_or(fp(r, "zone_id"), 0);
    const char *name = fp(r, "name");
    const char *spec = fp(r, "spec");
    double price = fnum_or(fp(r, "price"), -1);
    long warn = num_or(fp(r, "warn_qty"), 10);
    long slot_id = num_or(fp(r, "slot_id"), 0);
    long qty = num_or(fp(r, "qty"), 0);
    if (zone_id <= 0 || !name[0] || price < 0 || qty < 0) {
        goto_msg(fd, "/ad_products", "参数不合法");
        return;
    }
    long long pid = db_ins(
        "INSERT INTO product (zone_id, name, spec, price, warn_qty) "
        "VALUES (%ld, '%s', '%s', %.2f, %ld)",
        zone_id, esc(name), esc(spec), price, warn);
    if (pid <= 0) { goto_msg(fd, "/ad_products", "新增失败(可能重名)"); return; }
    if (slot_id > 0 && qty > 0) {
        db_x("INSERT INTO stock (product_id, slot_id, qty) VALUES (%lld, %ld, %ld) "
             "ON DUPLICATE KEY UPDATE qty = qty + %ld", pid, slot_id, qty, qty);
        db_x("INSERT INTO stock_in (product_id, slot_id, qty, staff_id) "
             "VALUES (%lld, %ld, %ld, %d)", pid, slot_id, qty, s->ref_id);
    }
    goto_msg(fd, "/ad_products", "商品已新增");
}

void ad_product_edit(int fd, Req *r, Session *s)
{
    (void)s;
    long id = num_or(q(r, "id"), 0);
    if (fp(r, "price")[0]) {                                  /* POST 保存 */
        double price = fnum_or(fp(r, "price"), -1);
        long warn = num_or(fp(r, "warn_qty"), 10);
        if (id <= 0 || price < 0) { goto_msg(fd, "/ad_products", "参数不合法"); return; }
        db_x("UPDATE product SET price=%.2f, warn_qty=%ld WHERE product_id=%ld",
             price, warn, id);
        goto_msg(fd, "/ad_products", "已保存");
        return;
    }
    MYSQL_RES *res = db_q("SELECT name, spec, price, warn_qty FROM product "
                          "WHERE product_id=%ld", id);
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    SB b; sb_init(&b);
    if (row) {
        sb_addf(&b, "<div class=\"card narrow\"><h2>修改商品:%s %s</h2>"
            "<form method=post>"
            "<input type=hidden name=id value=%ld>"
            "<p><label>单价</label><input name=price value=%s type=number step=0.01></p>"
            "<p><label>预警阈值</label><input name=warn_qty value=%s type=number></p>"
            "<button>保存</button> <a href=\"%s/ad_products\">返回</a></form></div>",
            h(row[0]), h(row[1]), id, row[2], row[3], g_cfg.base);
    } else {
        sb_addf(&b, "<div class=card>商品不存在</div>");
    }
    if (res) mysql_free_result(res);
    page(fd, r, s, "修改商品", b.p);
    sb_free(&b);
}

void ad_stock_in(int fd, Req *r, Session *s)
{
    long product_id = num_or(fp(r, "product_id"), 0);
    long slot_id = num_or(fp(r, "slot_id"), 0);
    long qty = num_or(fp(r, "qty"), 0);
    if (product_id <= 0 || slot_id <= 0 || qty <= 0 || qty > 100000) {
        goto_msg(fd, "/ad_products", "入库参数不合法");
        return;
    }
    db_tx_begin();
    if (db_x("INSERT INTO stock (product_id, slot_id, qty) VALUES (%ld,%ld,%ld) "
             "ON DUPLICATE KEY UPDATE qty = qty + %ld",
             product_id, slot_id, qty, qty) < 0 ||
        db_x("INSERT INTO stock_in (product_id, slot_id, qty, staff_id) "
             "VALUES (%ld,%ld,%ld,%d)", product_id, slot_id, qty, s->ref_id) < 0) {
        db_tx_rollback();
        goto_msg(fd, "/ad_products", "入库失败,已回滚");
        return;
    }
    db_tx_commit();
    goto_msg(fd, "/ad_products", "入库成功");
}

/* ================================================ 分区 / 库位 ============ */
void ad_zones(int fd, Req *r, Session *s)
{
    (void)s;
    if (fp(r, "name")[0]) {                                   /* POST 新增 */
        long long zid = db_ins("INSERT INTO zone (name, location) VALUES ('%s','%s')",
                               esc(fp(r, "name")), esc(fp(r, "location")));
        goto_msg(fd, "/ad_zones", zid > 0 ? "分区已新增" : "新增失败(可能重名)");
        return;
    }
    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>商品分区</h2><table>"
                "<tr><th>ID</th><th>分区</th><th>位置</th><th>商品数</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT z.zone_id, z.name, z.location, COUNT(p.product_id) "
        "FROM zone z LEFT JOIN product p ON p.zone_id=z.zone_id "
        "GROUP BY z.zone_id, z.name, z.location ORDER BY z.zone_id");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>",
                    row[0], h(row[1]), h(row[2]), row[3]);
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div><div class=\"card narrow\"><h2>新增分区</h2>"
        "<form method=post><p><label>名称</label><input name=name required>"
        "<label>位置</label><input name=location required></p>"
        "<button>新增</button></form></div>");
    page(fd, r, s, "分区管理", b.p);
    sb_free(&b);
}

void ad_slots(int fd, Req *r, Session *s)
{
    (void)s;
    if (fp(r, "code")[0]) {                                   /* POST 新增 */
        long long sid = db_ins(
            "INSERT INTO slot (zone_id, code, open_time, close_time) "
            "VALUES (%ld,'%s','%s','%s')",
            num_or(fp(r, "zone_id"), 0), esc(fp(r, "code")),
            esc(fp(r, "open_time")), esc(fp(r, "close_time")));
        goto_msg(fd, "/ad_slots", sid > 0 ? "库位已新增" : "新增失败(编号重复?)");
        return;
    }
    if (fp(r, "toggle")[0]) {                                 /* POST 启停 */
        long sid = num_or(fp(r, "toggle"), 0);
        db_x("UPDATE slot SET active = 1 - active WHERE slot_id=%ld", sid);
        goto_msg(fd, "/ad_slots", "库位状态已切换");
        return;
    }
    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>库位(取货台)</h2><table>"
                "<tr><th>编号</th><th>分区</th><th>营业时段</th><th>状态</th><th>库存项</th><th>操作</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT k.slot_id, k.code, z.name, k.open_time, k.close_time, k.active, "
        "       (SELECT COUNT(*) FROM stock s WHERE s.slot_id=k.slot_id) "
        "FROM slot k JOIN zone z ON z.zone_id=k.zone_id ORDER BY k.code");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td><b>%s</b></td><td>%s</td><td>%s ~ %s</td><td>%s</td><td>%s</td>"
                        "<td><form method=post class=row>"
                        "<input type=hidden name=toggle value=%s>"
                        "<button class=del>%s</button></form></td></tr>",
                    row[1], h(row[2]), row[3], row[4],
                    atoi(row[5]) ? "启用" : "停用", row[6], row[0],
                    atoi(row[5]) ? "停用" : "启用");
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div><div class=\"card narrow\"><h2>新增库位</h2>"
        "<form method=post><p><label>分区</label><select name=zone_id>");
    MYSQL_RES *zs = db_q("SELECT zone_id, name FROM zone ORDER BY zone_id");
    if (zs) {
        for (MYSQL_ROW z = mysql_fetch_row(zs); z; z = mysql_fetch_row(zs))
            sb_addf(&b, "<option value=%s>%s</option>", z[0], h(z[1]));
        mysql_free_result(zs);
    }
    sb_addf(&b, "</select><label>编号</label><input name=code required></p>"
        "<p><label>开</label><input name=open_time type=time value=08:00>"
        "<label>关</label><input name=close_time type=time value=22:00></p>"
        "<button>新增</button></form></div>");
    page(fd, r, s, "库位管理", b.p);
    sb_free(&b);
}

/* ================================================ 员工管理 =============== */
void ad_staff(int fd, Req *r, Session *s)
{
    const char *B = g_cfg.base;
    long edit_id = num_or(q(r, "edit"), 0);

    if (fp(r, "new_name")[0]) {                               /* POST 新增 */
        long zone_id = num_or(fp(r, "zone_id"), 0);
        char zv[24] = "NULL";                                 /* 分区可为空 */
        if (zone_id > 0) snprintf(zv, sizeof zv, "%ld", zone_id);
        long long sid = db_ins(
            "INSERT INTO staff (name, role, zone_id, title, phone, work_status, "
            "schedule_perm, pwd_hash) VALUES ('%s','%s',%s,'%s','%s','在岗',%d,%s)",
            esc(fp(r, "new_name")),
            strcmp(fp(r, "role"), "admin") == 0 ? "admin" : "clerk",
            zv,
            esc(fp(r, "title")), esc(fp(r, "phone")),
            strcmp(fp(r, "perm"), "1") == 0,
            pwd_sql(fp(r, "password")[0] ? fp(r, "password") : "123456"));
        goto_msg(fd, "/ad_staff", sid > 0 ? "员工已新增" : "新增失败");
        return;
    }
    if (fp(r, "edit_id")[0]) {                                /* POST 修改 */
        long id = num_or(fp(r, "edit_id"), 0);
        const char *pwd = fp(r, "password");
        int ok = db_x(
            "UPDATE staff SET phone='%s', title='%s', work_status='%s', "
            "schedule_perm=%d, role='%s' WHERE staff_id=%ld",
            esc(fp(r, "phone")), esc(fp(r, "title")), esc(fp(r, "work_status")),
            strcmp(fp(r, "perm"), "1") == 0,
            strcmp(fp(r, "role"), "admin") == 0 ? "admin" : "clerk", id) >= 0;
        if (ok && pwd[0])
            db_x("UPDATE staff SET pwd_hash=%s WHERE staff_id=%ld", pwd_sql(pwd), id);
        goto_msg(fd, "/ad_staff", ok ? "员工信息已更新" : "更新失败");
        return;
    }

    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>员工信息</h2><table>"
                "<tr><th>工号</th><th>姓名</th><th>岗位</th><th>分区</th><th>职级</th>"
                "<th>电话</th><th>状态</th><th>排班权限</th><th>操作</th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT s.staff_id, s.name, s.role, IFNULL(z.name,'-'), s.title, s.phone, "
        "       s.work_status, s.schedule_perm, s.staff_id "
        "FROM staff s LEFT JOIN zone z ON z.zone_id=s.zone_id ORDER BY s.staff_id");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                        "<td>%s</td><td>%s</td><td>%s</td>"
                        "<td><a href=\"%s/ad_staff?edit=%s\">改</a></td></tr>",
                    row[0], h(row[1]), strcmp(row[2], "admin") == 0 ? "管理员" : "店员",
                    h(row[3]), h(row[4]), h(row[5]),
                    strcmp(row[6], "在岗") == 0 ? "在岗" : row[6],
                    atoi(row[7]) ? "有" : "-", B, row[8]);
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");

    if (edit_id > 0) {                                        /* 编辑表单 */
        MYSQL_RES *es = db_q(
            "SELECT name, phone, title, work_status, schedule_perm, role "
            "FROM staff WHERE staff_id=%ld", edit_id);
        MYSQL_ROW er = es ? mysql_fetch_row(es) : NULL;
        if (er) {
            sb_addf(&b, "<div class=\"card narrow\"><h2>修改员工:%s(工号%ld)</h2>"
                "<form method=post><input type=hidden name=edit_id value=%ld>"
                "<p><label>电话</label><input name=phone value=\"%s\">"
                "<label>职级</label><input name=title value=\"%s\"></p>"
                "<p><label>状态</label><select name=work_status>", h(er[0]), edit_id,
                edit_id, h(er[1]), h(er[2]));
            const char *stas[] = { "在岗", "休假", "离职" };
            for (int i = 0; i < 3; i++)
                sb_addf(&b, "<option%s>%s</option>",
                        strcmp(er[3], stas[i]) == 0 ? " selected" : "", stas[i]);
            sb_addf(&b, "</select><label>岗位</label><select name=role>"
                "<option value=clerk%s>店员</option><option value=admin%s>管理员</option></select>"
                "<label>排班权限</label><select name=perm>"
                "<option value=1%s>有</option><option value=0%s>无</option></select></p>"
                "<p><label>新密码</label><input name=password type=password placeholder=留空不修改></p>"
                "<button>保存</button></form></div>",
                strcmp(er[5], "clerk") == 0 ? " selected" : "",
                strcmp(er[5], "admin") == 0 ? " selected" : "",
                atoi(er[4]) ? " selected" : "", atoi(er[4]) ? "" : " selected");
        }
        if (es) mysql_free_result(es);
    }

    /* 新增表单 */
    sb_addf(&b, "<div class=\"card narrow\"><h2>新增员工</h2>"
        "<form method=post>"
        "<p><label>姓名</label><input name=new_name required>"
        "<label>岗位</label><select name=role><option value=clerk>店员</option>"
        "<option value=admin>管理员</option></select></p>"
        "<p><label>分区</label><select name=zone_id><option value=0>-</option>");
    MYSQL_RES *zs = db_q("SELECT zone_id, name FROM zone ORDER BY zone_id");
    if (zs) {
        for (MYSQL_ROW z = mysql_fetch_row(zs); z; z = mysql_fetch_row(zs))
            sb_addf(&b, "<option value=%s>%s</option>", z[0], h(z[1]));
        mysql_free_result(zs);
    }
    sb_addf(&b, "</select><label>职级</label><input name=title value=店员></p>"
        "<p><label>电话</label><input name=phone>"
        "<label>排班权限</label><select name=perm><option value=1>有</option>"
        "<option value=0 selected>无</option></select></p>"
        "<p><label>密码</label><input name=password placeholder=默认123456></p>"
        "<button>新增</button></form></div>");
    page(fd, r, s, "员工管理", b.p);
    sb_free(&b);
}

/* ================================================ 排班管理 =============== */
void ad_shifts(int fd, Req *r, Session *s)
{
    (void)s;
    const char *day = fp(r, "date")[0] ? fp(r, "date") : q(r, "date");

    if (fp(r, "add")[0]) {                                    /* POST 加班 */
        long staff_id = num_or(fp(r, "staff_id"), 0);
        long slot_id = num_or(fp(r, "slot_id"), 0);
        const char *d = fp(r, "date");
        const char *period = strcmp(fp(r, "period"), "晚班") == 0 ? "晚班" : "早班";
        if (staff_id > 0 && slot_id > 0 && d[0]) {
            long long shid = db_ins(
                "INSERT INTO shift (staff_id, slot_id, work_date, period) "
                "VALUES (%ld,%ld,'%s','%s')", staff_id, slot_id, esc(d), period);
            goto_msg(fd, "/ad_shifts", shid > 0 ? "排班成功" :
                     "排班失败(同一人同一库位同时段重复?)");
            return;
        }
        goto_msg(fd, "/ad_shifts", "排班参数不完整");
        return;
    }
    if (fp(r, "cancel")[0]) {                                 /* POST 取消 */
        db_x("UPDATE shift SET status='已取消' WHERE shift_id=%ld "
             "AND status='已排'", num_or(fp(r, "cancel"), 0));
        goto_msg(fd, "/ad_shifts", "已取消该排班");
        return;
    }

    if (!day[0]) day = "";
    char dflt[32];
    if (!day[0]) {
        time_t t = time(NULL);
        strftime(dflt, sizeof dflt, "%Y-%m-%d", localtime(&t));
        day = dflt;
    }

    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>排班表</h2>"
        "<form method=get class=row>"
        "<input type=date name=date value=\"%s\"><button>查看</button></form>", h(day));
    sb_addf(&b, "<table><tr><th>员工</th><th>库位</th><th>日期</th><th>班次</th><th>状态</th><th></th></tr>");
    MYSQL_RES *res = db_q(
        "SELECT h.shift_id, s.name, k.code, h.work_date, h.period, h.status "
        "FROM shift h JOIN staff s ON s.staff_id=h.staff_id "
        "JOIN slot k ON k.slot_id=h.slot_id "
        "WHERE h.work_date='%s' ORDER BY h.period, k.code", esc(day));
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>",
                    h(row[1]), h(row[2]), row[3], row[4], row[5]);
            if (strcmp(row[5], "已排") == 0)
                sb_addf(&b, "<form method=post class=row>"
                            "<input type=hidden name=cancel value=%s>"
                            "<button class=del>取消</button></form>", row[0]);
            sb_addf(&b, "</td></tr>");
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div><div class=\"card narrow\"><h2>新增排班</h2>"
        "<form method=post><input type=hidden name=add value=1>"
        "<p><label>员工</label><select name=staff_id>");
    MYSQL_RES *ss = db_q("SELECT staff_id, name, role FROM staff "
                         "WHERE work_status <> '离职' ORDER BY staff_id");
    if (ss) {
        for (MYSQL_ROW sr = mysql_fetch_row(ss); sr; sr = mysql_fetch_row(ss))
            sb_addf(&b, "<option value=%s>%s(%s)</option>", sr[0], h(sr[1]),
                    strcmp(sr[2], "admin") == 0 ? "管理员" : "店员");
        mysql_free_result(ss);
    }
    sb_addf(&b, "</select><label>库位</label><select name=slot_id>");
    sb_slot_options(&b, 0);
    sb_addf(&b, "</select></p><p><label>日期</label>"
        "<input type=date name=date value=\"%s\">"
        "<label>班次</label><select name=period><option>早班</option>"
        "<option>晚班</option></select></p>"
        "<button>排班</button></form></div>", h(day));
    page(fd, r, s, "排班管理", b.p);
    sb_free(&b);
}

/* ================================================ 营收统计报表 =========== */
void ad_report(int fd, Req *r, Session *s)
{
    (void)s;
    const char *from = fp(r, "from")[0] ? fp(r, "from") : q(r, "from");
    const char *to   = fp(r, "to")[0]   ? fp(r, "to")   : q(r, "to");
    const char *by   = fp(r, "by")[0]   ? fp(r, "by")   : q(r, "by");

    /* 默认最近 7 天 */
    char f_dflt[16], t_dflt[16];
    {
        time_t now = time(NULL);
        time_t week_ago = now - 6 * 86400;
        strftime(t_dflt, sizeof t_dflt, "%Y-%m-%d", localtime(&now));
        strftime(f_dflt, sizeof f_dflt, "%Y-%m-%d", localtime(&week_ago));
    }
    if (!from[0]) from = f_dflt;
    if (!to[0])   to   = t_dflt;
    if (!by[0])   by   = "day";

    /* 按 维度 选择分组列与表头 */
    const char *dim_sql, *dim_head;
    if (strcmp(by, "zone") == 0)      { dim_sql = "z.name";  dim_head = "分区"; }
    else if (strcmp(by, "staff") == 0){ dim_sql = "IFNULL(s.name,'未记人')"; dim_head = "经手店员"; }
    else                              { dim_sql = "DATE(y.paid_at)"; by = "day"; dim_head = "日期"; }

    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>营收统计</h2>"
        "<form method=get class=row>"
        "<input type=date name=from value=\"%s\">"
        "<input type=date name=to value=\"%s\">"
        "<select name=by><option value=day%s>按日期</option>"
        "<option value=zone%s>按分区</option>"
        "<option value=staff%s>按店员</option></select>"
        "<button>统计</button></form>", h(from), h(to),
        strcmp(by, "day") == 0 ? " selected" : "",
        strcmp(by, "zone") == 0 ? " selected" : "",
        strcmp(by, "staff") == 0 ? " selected" : "");
    sb_addf(&b, "<table><tr><th>%s</th><th>订单数</th><th>营收 ¥</th></tr>", dim_head);
    MYSQL_RES *res = db_q(
        "SELECT %s, COUNT(*), SUM(y.amount) "
        "FROM payment y JOIN visit w ON w.visit_id=y.visit_id "
        "JOIN product p ON p.product_id=w.product_id "
        "JOIN zone z ON z.zone_id=p.zone_id "
        "LEFT JOIN staff s ON s.staff_id=y.staff_id "
        "WHERE DATE(y.paid_at) BETWEEN '%s' AND '%s' "
        "GROUP BY %s ORDER BY 3 DESC",
        dim_sql, esc(from), esc(to), dim_sql);
    double total = 0;
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            total += atof(row[2]);
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                    h(row[0] ? row[0] : "-"), row[1], atof(row[2]));
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "<tr><th>合计</th><th></th><th>%.2f</th></tr></table>", total);

    /* 销售排行: 区间内销量 Top5(按已结算提货单) */
    sb_addf(&b, "<h2 style=\"margin-top:14px\">销售排行(区间销量 Top5)</h2>"
        "<table><tr><th>商品</th><th>分区</th><th>销量</th><th>销售额 ¥</th></tr>");
    MYSQL_RES *top = db_q(
        "SELECT p.name, z.name, SUM(w.qty), SUM(w.amount) "
        "FROM visit w JOIN product p ON p.product_id=w.product_id "
        "JOIN zone z ON z.zone_id=p.zone_id "
        "WHERE w.status='已结算' AND DATE(w.finished_at) BETWEEN '%s' AND '%s' "
        "GROUP BY p.product_id, p.name, z.name ORDER BY SUM(w.qty) DESC LIMIT 5",
        esc(from), esc(to));
    if (top) {
        for (MYSQL_ROW row = mysql_fetch_row(top); row; row = mysql_fetch_row(top))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                    h(row[0]), h(row[1]), row[2], atof(row[3]));
        mysql_free_result(top);
    }
    sb_addf(&b, "</table>");

    /* 时段分布: 区间订单按小时聚合, 条形图掌握客流规律 */
    sb_addf(&b, "<h2 style=\"margin-top:14px\">时段分布(区间订单按小时)</h2>"
        "<table><tr><th>时段</th><th>订单数</th><th width=320>分布</th><th>营收 ¥</th></tr>");
    res = db_q("SELECT HOUR(paid_at), COUNT(*), SUM(amount) FROM payment "
               "WHERE DATE(paid_at) BETWEEN '%s' AND '%s' "
               "GROUP BY HOUR(paid_at) ORDER BY HOUR(paid_at)",
               esc(from), esc(to));
    long cnt[24] = {0};
    double rev[24] = {0};
    long maxn = 1;
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res)) {
            int hr = atoi(row[0]);
            cnt[hr] = atol(row[1]);
            rev[hr] = atof(row[2]);
            if (cnt[hr] > maxn) maxn = cnt[hr];
        }
        mysql_free_result(res);
    }
    for (int hr = 0; hr < 24; hr++) {
        if (cnt[hr] == 0) continue;
        int w = (int)(cnt[hr] * 300 / maxn);
        if (w < 4) w = 4;
        sb_addf(&b, "<tr><td>%02d:00-%02d:59</td><td>%ld</td>"
                    "<td><div style=\"background:#0a7d6f;height:10px;width:%dpx;"
                    "border-radius:3px\"></div></td><td>%.2f</td></tr>",
                hr, hr, cnt[hr], w, rev[hr]);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "营收统计", b.p);
    sb_free(&b);
}

/* ================================================ 顾客详细信息查询 ======= */
void ad_customer(int fd, Req *r, Session *s)
{
    (void)s;
    const char *kw = fp(r, "kw")[0] ? fp(r, "kw") : q(r, "kw");
    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>顾客详细信息</h2>"
        "<form method=get class=row>"
        "<input name=kw placeholder=\"姓名/电话/身份证/库位号\" value=\"%s\">"
        "<button>查询</button>", h(kw));
    sb_addf(&b, "</form>");
    if (kw[0]) {
        /* 库位号匹配当前进行中/已结算提货单的顾客, 其余按姓名/电话/身份证 */
        sb_addf(&b, "<table><tr><th>ID</th><th>姓名</th><th>性别</th><th>电话</th>"
                    "<th>身份证</th><th>余额</th><th>注册时间</th><th>消费次数</th><th>累计消费</th></tr>");
        MYSQL_RES *res = db_q(
            "SELECT c.customer_id, c.name, c.gender, c.phone, c.id_card, c.balance, "
            "       c.created_at, "
            "       (SELECT COUNT(*) FROM payment y JOIN visit w ON w.visit_id=y.visit_id "
            "        WHERE w.customer_id=c.customer_id), "
            "       (SELECT IFNULL(SUM(y.amount),0) FROM payment y JOIN visit w "
            "        ON w.visit_id=y.visit_id WHERE w.customer_id=c.customer_id) "
            "FROM customer c WHERE c.name LIKE '%%%s%%' OR c.phone LIKE '%%%s%%' "
            "OR c.id_card LIKE '%%%s%%' "
            "OR c.customer_id IN (SELECT w.customer_id FROM visit w "
            "  JOIN slot k ON k.slot_id=w.slot_id WHERE k.code LIKE '%%%s%%') "
            "ORDER BY c.customer_id LIMIT 50",
            esc(kw), esc(kw), esc(kw), esc(kw));
        if (res) {
            for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
                sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                            "<td>%.2f</td><td>%s</td><td>%s</td><td>%.2f</td></tr>",
                        row[0], h(row[1]), row[2], h(row[3]), h(row[4]),
                        atof(row[5]), row[6], row[7], atof(row[8]));
            mysql_free_result(res);
        }
        sb_addf(&b, "</table>");
    }
    sb_addf(&b, "</div>");

    /* 会员充值(余额收入的唯一入口, 不计入销售营收) */
    sb_addf(&b, "<div class=\"card narrow\"><h2>会员充值</h2>"
        "<form method=post action=\"%s/ad_recharge\">"
        "<p><label>顾客</label><select name=customer_id>", g_cfg.base);
    MYSQL_RES *cs = db_q("SELECT customer_id, name, phone, balance FROM customer "
                         "ORDER BY customer_id");
    if (cs) {
        for (MYSQL_ROW cr = mysql_fetch_row(cs); cr; cr = mysql_fetch_row(cs))
            sb_addf(&b, "<option value=%s>%s(%s) 余%s元</option>",
                    cr[0], h(cr[1]), h(cr[2]), cr[3]);
        mysql_free_result(cs);
    }
    sb_addf(&b, "</select><label>金额</label>"
        "<input name=amount type=number step=0.01 value=100 min=0.01></p>"
        "<button>充值</button></form></div>");
    page(fd, r, s, "顾客查询", b.p);
    sb_free(&b);
}

/* ================================================ 会员充值 =============== */
void ad_recharge(int fd, Req *r, Session *s)
{
    long cid = num_or(fp(r, "customer_id"), 0);
    double amount = fnum_or(fp(r, "amount"), 0);
    if (cid <= 0 || amount <= 0 || amount > 100000) {
        goto_msg(fd, "/ad_customer", "充值参数不合法");
        return;
    }
    db_tx_begin();
    if (db_x("UPDATE customer SET balance = balance + %.2f WHERE customer_id=%ld",
             amount, cid) != 1 ||
        db_x("INSERT INTO recharge (customer_id, amount, staff_id) "
             "VALUES (%ld, %.2f, %d)", cid, amount, s->ref_id) < 0) {
        db_tx_rollback();
        goto_msg(fd, "/ad_customer", "充值失败,已回滚");
        return;
    }
    db_tx_commit();
    goto_msg(fd, "/ad_customer", "充值成功");
}

/* ================================================ 库存对账修复 ========== */
/* reserved 是"活动占用"的冗余计数, 异常中断可能留下孤儿预留。
 * 本操作按当前单据重算: reserved = 进行中提货单 + 预订中预订 的按库位合计 */
void ad_fix_stock(int fd, Req *r, Session *s)
{
    (void)s;
    (void)r;
    long long rows = db_x(
        "UPDATE stock s SET s.reserved = "
        "  COALESCE((SELECT SUM(v.qty) FROM visit v "
        "    WHERE v.status='进行中' AND v.product_id=s.product_id "
        "    AND v.slot_id=s.slot_id), 0) + "
        "  COALESCE((SELECT SUM(rr.qty) FROM reservation rr "
        "    WHERE rr.status='预订中' AND rr.product_id=s.product_id "
        "    AND rr.slot_id=s.slot_id), 0)");
    if (rows < 0) {
        goto_msg(fd, "/admin", "对账失败,请查看服务日志");
        return;
    }
    db_x("INSERT INTO task_log (task, detail) VALUES ('repair_stock', '%s')",
         esc("管理员手动对账,重算全部库存预留"));
    goto_msg(fd, "/admin", "库存对账完成,已按单据重算全部预留");
}

/* ================================================ 定时任务日志 =========== */
void ad_tasks(int fd, Req *r, Session *s)
{
    (void)s;
    SB b; sb_init(&b);
    subnav(&b);
    sb_addf(&b, "<div class=card><h2>定时任务日志(最近 100 条)</h2><table>"
                "<tr><th>时间</th><th>任务</th><th>详情</th></tr>");
    MYSQL_RES *res = db_q("SELECT created_at, task, detail FROM task_log "
                          "ORDER BY log_id DESC LIMIT 100");
    if (res) {
        for (MYSQL_ROW row = mysql_fetch_row(res); row; row = mysql_fetch_row(res))
            sb_addf(&b, "<tr><td>%s</td><td>%s</td><td>%s</td></tr>",
                    row[0], h(row[1]), h(row[2]));
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div>");
    page(fd, r, s, "任务日志", b.p);
    sb_free(&b);
}
