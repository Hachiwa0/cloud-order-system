#include "biz.h"
#include <signal.h>

AppCfg g_cfg = { .port=8088, .db_port=3306, .db_host="127.0.0.1", .db_user="cloudmart",
    .db_pass="CHANGE_ME_DB_PASSWORD", .db_name="cloudmart", .web_root="web" };

/* 权限和写操作门禁只在这里声明。双用途页面由处理器按 r->post 区分展示与提交。 */
typedef struct { const char *path, *role; int post_only; Handler *handle; } Route;
static const Route routes[] = {
    {"/",                "",         0, pg_home},
    {"/reg",             "",         0, pg_reg},
    {"/login",           "",         0, pg_login},
    {"/logout",          "",         0, pg_logout},
    {"/reserve",         "customer", 1, pg_reserve},
    {"/my",              "customer", 0, pg_my},
    {"/cancel",          "customer", 1, pg_cancel},
    {"/arrive",          "customer", 0, pg_arrive},
    {"/clerk",           "staff",    0, cl_home},
    {"/cl_verify",       "staff",    1, cl_verify},
    {"/cl_settle",       "staff",    1, cl_settle},
    {"/cl_walkin",       "staff",    1, cl_walkin},
    {"/cl_brief",        "staff",    0, cl_brief},
    {"/admin",           "admin",    0, ad_home},
    {"/ad_products",     "admin",    0, ad_products},
    {"/ad_product_add",  "admin",    1, ad_product_add},
    {"/ad_product_edit", "admin",    0, ad_product_edit},
    {"/ad_stock_in",     "admin",    1, ad_stock_in},
    {"/ad_zones",        "admin",    0, ad_zones},
    {"/ad_slots",        "admin",    0, ad_slots},
    {"/ad_staff",        "admin",    0, ad_staff},
    {"/ad_shifts",       "admin",    0, ad_shifts},
    {"/ad_report",       "admin",    0, ad_report},
    {"/ad_customer",     "admin",    0, ad_customer},
    {"/ad_recharge",     "admin",    1, ad_recharge},
    {"/ad_tasks",        "admin",    0, ad_tasks},
    {"/ad_fix_stock",    "admin",    1, ad_fix_stock},
};

void dispatch(Req *r) {
    if (eq(r->path, "/robots.txt")) {
        const char *text = "User-agent: *\nDisallow: /\n";
        reply(r, 200, "text/plain", "", text, strlen(text));
        return;
    }
    if (!strncmp(r->path, "/static/", 8) && !strstr(r->path, "..")) {
        serve_static(r);
        return;
    }
    for (size_t i = 0; i < sizeof routes / sizeof *routes; ++i) {
        const Route *route = &routes[i];
        if (!eq(route->path, r->path)) continue;
        if (!db_open()) { reply(r, 503, "text/html", "", "503", 3); return; }
        session_load(r);
        int staff = eq(r->role, "admin") || eq(r->role, "clerk");
        if (*route->role && !eq(r->role, route->role) && !(staff && eq(route->role, "staff"))) {
            go(r, "/login", r->id ? "无权限" : "请先登录");
            return;
        }
        if (route->post_only && !r->post) {
            reply(r, 405, "text/html", "Allow: POST\r\n", "405", 3);
            return;
        }
        route->handle(r);
        if (r->body) {
            html(r, VIEW_footer);
            reply(r, 200, "text/html", "", r->body, r->len);
        }
        return;
    }
    page(r, "页面不存在");
    html(r, VIEW_missing VIEW_footer, h(r->path));
    reply(r, 404, "text/html", "", r->body, r->len);
}

static char *trim(char *s) {
    s += strspn(s, " \t");
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n-1])) s[--n] = 0;
    return s;
}

static void load_conf(const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) { printf("[cfg] 未找到 %s, 使用默认配置\n", path); return; }
    char line[512];
    while (fgets(line, sizeof line, file)) {
        line[strcspn(line, "#")] = 0;
        char *value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        char *key = trim(line);
        value = trim(value);
        if (eq(key, "port")) g_cfg.port = atoi(value);
        if (eq(key, "db_port")) g_cfg.db_port = atoi(value);
        if (eq(key, "cookie_secure")) g_cfg.cookie_secure = atoi(value);
        /* 字符串都按配置结构中各自的容量复制。 */
        #define SET(name) if (eq(key, #name)) snprintf(g_cfg.name, sizeof g_cfg.name, "%s", value)
        SET(db_host);
        SET(db_user);
        SET(db_pass);
        SET(db_name);
        SET(base);
        SET(web_root);
        SET(bind);
        #undef SET
    }
    fclose(file);
}

static void stop(int sig) { (void)sig; _exit(0); }

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    const char *conf = "conf/app.conf";
    int port = 0;
    for (int i = 1; i + 1 < argc; i++) {
        if (eq(argv[i], "-c")) conf = argv[++i];
        else if (eq(argv[i], "-p")) port = atoi(argv[++i]);
    }
    load_conf(conf);
    if (port) g_cfg.port = port;
    if (!db_open()) return 1;
    db_close();  /* 启动检查结束，不能把打开的连接带入 fork。 */
    serve();
}
