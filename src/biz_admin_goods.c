/* biz_admin_goods.c —— 管理后台: 商品/库存/入库/分区/库位/库存对账
 * 修复记录(重构轮): ad_slots 的"启停"原是第二个同为 method==POST 的分支,
 * 永远走不到(死代码) —— 现以表单隐藏域 action=toggle/add 显式分发。 */
#include "common.h"
#include "biz.h"
#include "render.h"
#include "form.h"
#include "db.h"

#include <ctype.h>

/* ================================================ 商品与库存 ============= */
void ad_products(int fd, Req *r, Session *s)
{
    (void)s;
    SB b; sb_init(&b);
    admin_subnav(&b);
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
            /* 旧版此行 9 个占位符只给 8 个实参("可用"列错显阈值,
             * "阈值"列读未定义值) —— sb_addf 现已挂 printf 格式属性, 编译期即拦截 */
            long total = num_or(row[6], 0), reserved = num_or(row[7], 0);
            sb_addf(&b, "<tr><td>%s</td><td><b>%s</b> <small>%s</small></td><td>%s</td>"
                        "<td>¥%.2f</td><td>%ld</td><td>%ld</td><td>%ld</td><td>%s</td><td>",
                    row[0], h(row[1]), h(row[2]), h(row[3]), atof(row[4]),
                    total, reserved, total - reserved, row[5] ? row[5] : "-");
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
    sb_zone_options(&b, 0);
    sb_addf(&b, "</select><label>名称</label><input name=name required>"
        "<label>规格</label><input name=spec></p>"
        "<p><label>单价</label><input name=price type=number step=0.01 value=9.90 required>"
        "<label>阈值</label><input name=warn_qty type=number value=10 min=0>"
        "<label>初始库位</label><select name=slot_id><option value=0>暂不入库</option>");
    sb_slot_options(&b, 0);
    sb_addf(&b, "</select><label>数量</label><input name=qty type=number value=100 min=0>"
        "</p><button>新增</button></form></div>");

    /* 快速入库 */
    sb_addf(&b, "<div class=\"card narrow\"><h2>入库(补货)</h2>"
        "<form method=post action=\"%s/ad_stock_in\">"
        "<p><label>商品</label><select name=product_id>", g_cfg.base);
    sb_product_options(&b, 0);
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
    long warn = num_or(fp(r, "warn_qty"), -1);
    long slot_id = num_or(fp(r, "slot_id"), 0);
    long qty = num_or(fp(r, "qty"), -1);
    /* warn 与 qty 都必须非负: 旧版负阈值会撞 DB CHECK 后报"可能重名"误导 */
    if (zone_id <= 0 || !name[0] || price < 0 || warn < 0 || qty < 0) {
        goto_msg(fd, "/ad_products", "参数不合法(单价/阈值/数量须非负)");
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
    /* 表单无 action 属性时浏览器把当前 URL(含 ?id=)作为提交目标,
     * 因此 id 在查询串上, POST 保存亦然 */
    long id = num_or(q(r, "id"), 0);
    if (strcmp(r->method, "POST") == 0) {                                  /* POST 保存 */
        double price = fnum_or(fp(r, "price"), -1);
        long warn = num_or(fp(r, "warn_qty"), -1);
        if (id <= 0 || price < 0 || warn < 0) {
            goto_msg(fd, "/ad_products", "参数不合法(单价/阈值须非负)");
            return;
        }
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
            "<p><label>单价</label><input name=price value=%s type=number step=0.01 min=0></p>"
            "<p><label>预警阈值</label><input name=warn_qty value=%s type=number min=0></p>"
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
    if (strcmp(r->method, "POST") == 0) {                                   /* POST 新增 */
        const char *name = fp(r, "name"), *loc = fp(r, "location");
        if (!name[0] || !loc[0]) {           /* 空名/空位置会建出垃圾行 */
            goto_msg(fd, "/ad_zones", "分区名与位置不能为空");
            return;
        }
        long long zid = db_ins("INSERT INTO zone (name, location) VALUES ('%s','%s')",
                               esc(name), esc(loc));
        goto_msg(fd, "/ad_zones", zid > 0 ? "分区已新增" : "新增失败(可能重名)");
        return;
    }
    SB b; sb_init(&b);
    admin_subnav(&b);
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
    /* POST 分发靠隐藏域 action: add=新增, toggle=启停。
     * 旧版两个并列的 "method==POST" 分支, 第二支(启停)永远不可达 */
    if (strcmp(r->method, "POST") == 0) {
        const char *action = fp(r, "action");
        if (strcmp(action, "toggle") == 0) {                               /* POST 启停 */
            long sid = num_or(fp(r, "slot_id"), 0);
            if (sid <= 0) { goto_msg(fd, "/ad_slots", "库位参数不合法"); return; }
            db_x("UPDATE slot SET active = 1 - active WHERE slot_id=%ld", sid);
            goto_msg(fd, "/ad_slots", "库位状态已切换");
            return;
        }
        if (strcmp(action, "add") == 0) {                                  /* POST 新增 */
            long zone_id = num_or(fp(r, "zone_id"), 0);
            const char *code = fp(r, "code");
            const char *ot = fp(r, "open_time"), *ct = fp(r, "close_time");
            if (zone_id <= 0 || !code[0] ||
                !form_time_hhmm(ot) || !form_time_hhmm(ct)) {
                goto_msg(fd, "/ad_slots", "库位参数不合法(编号必填,时段为HH:MM)");
                return;
            }
            long long sid = db_ins(
                "INSERT INTO slot (zone_id, code, open_time, close_time) "
                "VALUES (%ld,'%s','%s','%s')",
                zone_id, esc(code), esc(ot), esc(ct));
            goto_msg(fd, "/ad_slots", sid > 0 ? "库位已新增" : "新增失败(编号重复?)");
            return;
        }
        goto_msg(fd, "/ad_slots", "未知操作");
        return;
    }
    SB b; sb_init(&b);
    admin_subnav(&b);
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
                        "<input type=hidden name=action value=toggle>"
                        "<input type=hidden name=slot_id value=%s>"
                        "<button class=del>%s</button></form></td></tr>",
                    row[1], h(row[2]), row[3], row[4],
                    atoi(row[5]) ? "启用" : "停用", row[6], row[0],
                    atoi(row[5]) ? "停用" : "启用");
        }
        mysql_free_result(res);
    }
    sb_addf(&b, "</table></div><div class=\"card narrow\"><h2>新增库位</h2>"
        "<form method=post><input type=hidden name=action value=add>"
        "<p><label>分区</label><select name=zone_id>");
    sb_zone_options(&b, 0);
    sb_addf(&b, "</select><label>编号</label><input name=code required></p>"
        "<p><label>开</label><input name=open_time type=time value=08:00>"
        "<label>关</label><input name=close_time type=time value=22:00></p>"
        "<button>新增</button></form></div>");
    page(fd, r, s, "库位管理", b.p);
    sb_free(&b);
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
