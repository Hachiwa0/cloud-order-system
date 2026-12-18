#include "biz.h"

static void edit_product(Req *r, MYSQL_ROW row) { html(r, VIEW_product_links, row[0], row[0]); }

void ad_products(Req *r) {
    page(r, "商品库存");
    const char *kw = field(r, "kw");
    html(r, VIEW_goods_search, h(kw), g_cfg.base, g_cfg.base);
    /* 一次分组取回各库位的数量和预留，不再对每件商品单独查询。 */
    table(r, "商品与库存总表", "ID|商品及规格|分区|单价|总量|预留|可用|阈值|库位分布",
        db_q("SELECT p.product_id,CONCAT_WS(' ',p.name,p.spec),z.name,CONCAT('¥',p.price),"
             "COALESCE(SUM(s.qty),0),COALESCE(SUM(s.reserved),0),COALESCE(SUM(s.qty-s.reserved),0),p.warn_qty,"
             "GROUP_CONCAT(CONCAT(k.code,': ',s.qty,' / 预',s.reserved,IF(k.active,'',' (停用)')) ORDER BY k.code SEPARATOR ' · ') "
             "FROM product p JOIN zone z USING(zone_id) LEFT JOIN stock s USING(product_id) LEFT JOIN slot k ON k.slot_id=s.slot_id "
             "WHERE p.name LIKE '%%%s%%' OR p.spec LIKE '%%%s%%' GROUP BY p.product_id,p.name,p.spec,z.name,p.price,p.warn_qty "
             "ORDER BY p.product_id", esc(kw), esc(kw)), edit_product);
    html(r, VIEW_inbound);
    products(r, number(r, "product", 0));
    html(r, VIEW_slot_select);
    slots(r);
    html(r, VIEW_add_product);
    zones(r);
    html(r, VIEW_product_fields);
    slots(r);
    html(r, VIEW_add_end);
}

/* 初始入库和日常补货必须一起更新库存、登记入库流水，由调用者统一提交。 */
static int receive(int product, int slot, int qty, int staff) {
    return db_x("INSERT INTO stock(product_id,slot_id,qty) VALUES(%d,%d,%d) "
                "ON DUPLICATE KEY UPDATE qty=qty+%d", product, slot, qty, qty) > 0
        && db_x("INSERT INTO stock_in(product_id,slot_id,qty,staff_id) VALUES(%d,%d,%d,%d)", product, slot, qty, staff) == 1;
}

void ad_product_add(Req *r) {
    int zone = number(r, "zone_id", 0), warn = number(r, "warn_qty", -1);
    int slot = *field(r, "slot_id") ? number(r, "slot_id", -1) : 0;
    int qty = number(r, "qty", -1);
    double price = money(field(r, "price"));
    const char *name = field(r, "name");
    if (!zone || !*name || price < 0 || warn < 0 || qty < 0 || slot < 0) {
        go(r, "/ad_products", "参数不合法(单价/阈值/数量须非负)");
        return;
    }
    int ok = begin() && db_x("INSERT INTO product(zone_id,name,spec,price,warn_qty) "
        "VALUES(%d,'%s','%s',%.2f,%d)", zone, esc(name), esc(field(r, "spec")), price, warn) == 1;
    if (ok && slot && qty) ok = receive(db_id(), slot, qty, r->id);
    go(r, "/ad_products", finish(ok) ? "商品已新增" : "新增失败，请检查商品和初始库位");
}

void ad_product_edit(Req *r) {
    int id = number(r, "id", 0);
    if (r->post) {
        double price = money(field(r, "price"));
        int warn = number(r, "warn_qty", -1);
        if (!id || price < 0 || warn < 0) {
            go(r, "/ad_products", "参数不合法(单价/阈值须非负)");
            return;
        }
        int n = db_x("UPDATE product SET price=%.2f,warn_qty=%d WHERE product_id=%d", price, warn, id);
        go(r, "/ad_products", n >= 0 ? "已保存" : "保存失败");
        return;
    }
    page(r, "修改商品");
    MYSQL_RES *res = db_q("SELECT name,spec,price,warn_qty FROM product WHERE product_id=%d", id);
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    if (row) html(r, VIEW_product_edit, h(row[0]), h(row[1]), id, row[2], row[3]);
    else html(r, "<p>商品不存在</p>");
    if (res) mysql_free_result(res);
}

void ad_stock_in(Req *r) {
    int pid = number(r, "product_id", 0), slot = number(r, "slot_id", 0), qty = number(r, "qty", 0);
    if (!pid || !slot || !qty || qty > 100000) {
        go(r, "/ad_products", "入库参数不合法");
        return;
    }
    int ok = begin() && finish(receive(pid, slot, qty, r->id));
    go(r, "/ad_products", ok ? "入库成功" : "入库失败,已回滚");
}

void ad_zones(Req *r) {
    if (r->post) {
        const char *name = field(r, "name"), *loc = field(r, "location");
        if (!*name || !*loc) { go(r, "/ad_zones", "分区名与位置不能为空"); return; }
        int n = db_x("INSERT INTO zone(name,location) VALUES('%s','%s')", esc(name), esc(loc));
        go(r, "/ad_zones", n == 1 ? "分区已新增" : "新增失败(可能重名)");
        return;
    }
    page(r, "分区管理");
    table(r, "商品分区", "ID|分区|位置|商品数", db_q("SELECT z.zone_id,z.name,z.location,COUNT(p.product_id) "
        "FROM zone z LEFT JOIN product p USING(zone_id) GROUP BY z.zone_id,z.name,z.location ORDER BY z.zone_id"), NULL);
    html(r, VIEW_zone);
}

static void toggle(Req *r, MYSQL_ROW row) { html(r, VIEW_toggle, row[5], eq(row[3], "启用") ? "停用" : "启用"); }

void ad_slots(Req *r) {
    if (r->post) {
        const char *action = field(r, "action"), *code = field(r, "code");
        if (eq(action, "toggle")) {
            int n = db_x("UPDATE slot SET active=1-active WHERE slot_id=%d", number(r, "slot_id", 0));
            go(r, "/ad_slots", n == 1 ? "库位状态已切换" : "库位参数不合法");
            return;
        }
        if (!eq(action, "add")) { go(r, "/ad_slots", "未知操作"); return; }
        int zone = number(r, "zone_id", 0);
        const char *open = field(r, "open_time"), *close = field(r, "close_time");
        if (!zone || !*code || !valid_time(open) || !valid_time(close)) {
            go(r, "/ad_slots", "库位参数不合法");
            return;
        }
        int n = db_x("INSERT INTO slot(zone_id,code,open_time,close_time) VALUES(%d,'%s','%s','%s')", zone, esc(code), open, close);
        go(r, "/ad_slots", n == 1 ? "库位已新增" : "新增失败，请检查编号");
        return;
    }
    page(r, "库位管理");
    table(r, "库位与取货台", "编号|分区|营业时段|状态|库存项",
        db_q("SELECT k.code,z.name,CONCAT(LEFT(k.open_time,5),' – ',LEFT(k.close_time,5)),IF(k.active,'启用','停用'),"
             "(SELECT COUNT(*) FROM stock s WHERE s.slot_id=k.slot_id),k.slot_id FROM slot k JOIN zone z USING(zone_id) ORDER BY k.code"), toggle);
    html(r, VIEW_slot);
    zones(r);
    html(r, VIEW_slot_end);
}

void ad_fix_stock(Req *r) {
    int ok = begin() && db_x("UPDATE stock s SET reserved=COALESCE((SELECT SUM(v.qty) FROM visit v "
        "WHERE v.status='进行中' AND v.product_id=s.product_id AND v.slot_id=s.slot_id),0) + "
        "COALESCE((SELECT SUM(r.qty) FROM reservation r WHERE r.status='预订中' "
        "AND r.product_id=s.product_id AND r.slot_id=s.slot_id),0)") >= 0
        && db_x("INSERT INTO task_log(task,detail) VALUES('repair_stock','管理员手动对账,重算全部库存预留')") == 1;
    go(r, "/admin", finish(ok) ? "库存对账完成,已按单据重算全部预留" : "对账失败,请查看服务日志");
}
