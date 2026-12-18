#include "render.h"

void html(Req *r, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    if (n < 0) return;
    size_t need = r->len + n + 1;
    if (need > r->cap) {
        r->cap = 2 * need + 256;
        r->body = realloc(r->body, r->cap);
        if (!r->body) { perror("realloc"); exit(1); }
    }
    va_start(args, fmt);
    vsnprintf(r->body + r->len, n + 1, fmt, args);
    va_end(args);
    r->len += n;
}

/* HTML 和 SQL 是不同的上下文。这里也转义引号，属性值始终用双引号包围。 */
const char *h(const char *text) {
    static char pool[8][8192];
    static unsigned cursor;
    static const char *entities[] = {"&amp;", "&lt;", "&gt;", "&quot;", "&#39;"};
    const char *special = "&<>\"'";
    char *out = pool[cursor++ % 8], *p = out;
    for (const char *s = text; s && *s && p-out < (long)sizeof pool[0]-7; s++) {
        const char *found = strchr(special, *s);
        if (found) p += sprintf(p, "%s", entities[found-special]);
        else *p++ = *s;
    }
    *p = 0;
    return out;
}

void redirect(Req *r, const char *path, const char *msg, const char *line) {
    char location[1024], extra[1400], body[1280];
    const char *separator = strchr(path, '?') ? "&msg=" : "?msg=";
    int n = snprintf(location, sizeof location, "%s%s%s", g_cfg.base, path, *msg ? separator : "");
    for (const unsigned char *s = (const unsigned char *)msg; *s && n < 1020; ++s)
        n += sprintf(location + n, "%%%02X", *s);
    snprintf(extra, sizeof extra, "Location: %s\r\n%s%s%s", location, line ? "Set-Cookie: " : "",
             line ? line : "", line ? "\r\n" : "");
    snprintf(body, sizeof body, "<meta http-equiv=refresh content=\"0;url=%s\">", h(location));
    reply(r, 303, "text/html", extra, body, strlen(body));
}
void go(Req *r, const char *path, const char *msg) { redirect(r, path, msg, NULL); }

static void link_to(Req *r, const char *path, const char *icon, const char *label) {
    int current = eq(path, r->path) || (eq(path, "/ad_products") && eq(r->path, "/ad_product_edit"));
    if (eq(label, "管理后台") && !strncmp(r->path, "/ad", 3)) current = 1;
    html(r, VIEW_nav, current ? "aria-current=page" : "", g_cfg.base, path, icon, label);
}

void page(Req *r, const char *title) {
    int admin = eq(r->role, "admin"), staff = admin || eq(r->role, "clerk");
    int office = admin && !strncmp(r->path, "/ad", 3);
    html(r, VIEW_head, g_cfg.base, h(title), g_cfg.base, BUILD_ID, BUILD_ID, office ? "office" : "shop");
    if (staff) {
        if (admin) link_to(r, "/admin", "grid", "管理后台");
        link_to(r, "/clerk", "counter", "店员台");
        link_to(r, "/cl_brief", "search", "顾客速查");
    } else {
        link_to(r, "/", "bag", "商品目录");
        link_to(r, "/my", "receipt", "我的订单");
        link_to(r, "/arrive", "pin", "到店登记");
    }
    html(r, "</nav><div class=account>");
    if (r->id) html(r, VIEW_account, admin ? "管理员" : staff ? "店员" : "顾客", h(r->name));
    else html(r, VIEW_guest);
    html(r, "</div></div></header><div class=frame>");
    if (office) {
        html(r, "<aside><nav aria-label=后台导航>");
        link_to(r, "/admin", "grid", "经营概览");
        link_to(r, "/ad_products", "box", "商品库存");
        link_to(r, "/ad_zones", "layers", "商品分区");
        link_to(r, "/ad_slots", "pin", "库位管理");
        link_to(r, "/ad_staff", "users", "员工管理");
        link_to(r, "/ad_shifts", "calendar", "排班管理");
        link_to(r, "/ad_report", "chart", "营收报表");
        link_to(r, "/ad_customer", "card", "顾客查询");
        link_to(r, "/ad_tasks", "receipt", "任务日志");
        html(r, VIEW_repair);
    }
    html(r, "<main id=main>");
    if (*field(r, "msg")) html(r, "<div role=status class=flash>%s</div>", h(field(r, "msg")));
    if (!eq(r->path, "/") && !eq(r->path, "/login") && !eq(r->path, "/reg"))
        html(r, VIEW_title, h(title), date_at(0, "%Y.%m.%d"));
}

/* 结果集前 n 列按表头自动转义，操作列由业务模块渲染，空数据和失败分别提示。 */
void table(Req *r, const char *title, const char *columns, MYSQL_RES *res, Cell action) {
    char names[384], *save, *label[16];
    unsigned n = 0;
    snprintf(names, sizeof names, "%s", columns);
    html(r, VIEW_table, title);
    for (char *p = strtok_r(names, "|", &save); p && n < 16; p = strtok_r(NULL, "|", &save)) {
        label[n++] = p;
        html(r, "<th scope=col>%s</th>", p);
    }
    if (action) html(r, "<th scope=col>操作</th>");
    html(r, "</tr></thead><tbody>");
    int error = !res || mysql_num_fields(res) < n;
    if (error || !mysql_num_rows(res))
        html(r, VIEW_empty, n + !!action, error ? "查询失败，请稍后再试" : "暂无记录");
    MYSQL_ROW row;
    while (!error && (row = mysql_fetch_row(res))) {
        html(r, "<tr>");
        for (unsigned i = 0; i < n; i++) {
            const char *v = row[i] ? h(row[i]) : "—";
            html(r, "<td data-label=\"%s\">", label[i]);
            if (eq(label[i], "状态")) html(r, "<span class=status data-state=\"%s\">%s</span>", v, v);
            else html(r, "%s", v);
            html(r, "</td>");
        }
        if (action) {
            html(r, "<td class=action>");
            action(r, row);
            html(r, "</td>");
        }
        html(r, "</tr>");
    }
    if (res) mysql_free_result(res);
    html(r, "</tbody></table></div></section>");
}
