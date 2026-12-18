#include "render.h"

/* 下拉查询只返回「键、显示文本」。复用启用库位口径，避免展示停用库位的库存。 */
void options(Req *r, MYSQL_RES *res, int selected) {
    if (!res) { html(r, "<option disabled>查询失败</option>"); return; }
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(res)))
        html(r, "<option value=\"%s\"%s>%s</option>", h(row[0]),
             atoi(row[0]) == selected ? " selected" : "", h(row[1]));
    mysql_free_result(res);
}

void products(Req *r, int selected) {
    options(r, db_q("SELECT p.product_id,CONCAT(p.name,' ',p.spec,' · ',z.name,' · ¥',p.price,"
        "' · 可用 ',COALESCE(SUM(IF(k.active,s.qty-s.reserved,0)),0),' 件') "
        "FROM product p JOIN zone z USING(zone_id) LEFT JOIN stock s USING(product_id) "
        "LEFT JOIN slot k ON k.slot_id=s.slot_id GROUP BY p.product_id,p.name,p.spec,z.name,p.price "
        "ORDER BY p.product_id"), selected);
}

void zones(Req *r) { options(r, db_q("SELECT zone_id,name FROM zone ORDER BY zone_id"), 0); }
void slots(Req *r) { options(r, db_q("SELECT slot_id,code FROM slot WHERE active=1 ORDER BY code"), 0); }
