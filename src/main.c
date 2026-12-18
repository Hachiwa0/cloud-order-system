/* main.c —— 入口: 配置加载 -> 路由表 -> 静态文件 -> 分发
 * 用法: bin/inventory [-p 端口] [-c 配置文件]  (默认读 conf/app.conf) */
#include "common.h"
#include "http.h"
#include "render.h"
#include "auth.h"
#include "biz.h"
#include "task.h"
#include "db.h"

#include <signal.h>

/* ------------------------------------------------ 路由表 ------------------ */
/* method: 'A'=任意(查询/渲染); 'P'=仅 POST(写操作, GET 直达回 405);
 *         'D'=双模式(GET 渲染表单 / POST 提交, 处理器内部自判)。
 * 'P' 的意义: 所有变更动作只接受表单 POST, 杜绝"GET 链接改数据"
 * (跨站攻击者可诱导浏览器带 Cookie 发起顶级 GET 导航, 但发不出 POST,
 *  配合 SameSite=Lax 双保险)。 */
typedef struct { const char *path; const char *need; char method; RouteFn fn; } Route;

/* robots.txt: 公网部署不希望被搜索引擎抓后台路径 */
static void pg_robots(int fd, Req *r, Session *s);

static Route routes[] = {
    /* 公共 */
    {"/robots.txt", "", 'A', pg_robots},
    /* 顾客端 */
    {"/",         "",        'A', pg_home},
    {"/reg",      "",        'D', pg_reg},
    {"/login",    "",        'D', pg_login},
    {"/logout",   "",        'A', pg_logout},
    {"/reserve",  "customer", 'P', pg_reserve},
    {"/my",       "customer", 'A', pg_my},
    {"/cancel",   "customer", 'P', pg_cancel},
    {"/arrive",   "customer", 'D', pg_arrive},
    /* 店员台(clerk 与 admin 皆可) */
    {"/clerk",     "staff", 'A', cl_home},
    {"/cl_verify", "staff", 'P', cl_verify},
    {"/cl_settle", "staff", 'P', cl_settle},
    {"/cl_walkin", "staff", 'P', cl_walkin},
    {"/cl_brief",  "staff", 'A', cl_brief},
    /* 管理后台 */
    {"/admin",           "admin", 'A', ad_home},
    {"/ad_products",     "admin", 'A', ad_products},
    {"/ad_product_add",  "admin", 'P', ad_product_add},
    {"/ad_product_edit", "admin", 'D', ad_product_edit},
    {"/ad_stock_in",     "admin", 'P', ad_stock_in},
    {"/ad_zones",        "admin", 'D', ad_zones},
    {"/ad_slots",        "admin", 'D', ad_slots},
    {"/ad_staff",        "admin", 'D', ad_staff},
    {"/ad_shifts",       "admin", 'D', ad_shifts},
    {"/ad_report",       "admin", 'A', ad_report},
    {"/ad_customer",     "admin", 'A', ad_customer},
    {"/ad_recharge",     "admin", 'P', ad_recharge},
    {"/ad_tasks",        "admin", 'A', ad_tasks},
    {"/ad_fix_stock",    "admin", 'P', ad_fix_stock},
};

/* 角色门槛: ""=公开, customer=顾客, staff=店员或管理员, admin=仅管理员 */
static int role_ok(const Session *s, const char *need)
{
    if (!need[0]) return 1;
    if (!s->role[0]) return 0;
    if (strcmp(need, "customer") == 0) return strcmp(s->role, "customer") == 0;
    if (strcmp(need, "staff") == 0)
        return strcmp(s->role, "clerk") == 0 || strcmp(s->role, "admin") == 0;
    if (strcmp(need, "admin") == 0) return strcmp(s->role, "admin") == 0;
    return 0;
}

/* ------------------------------------------------ 请求分发 ---------------- */
static void dispatch(int fd, const Req *r)
{
    Session s = sess_current(r);
    const char *B = g_cfg.base;

    /* 防目录穿越: URL 解码后路径里不允许出现 ".." */
    if (strstr(r->path, "..")) {
        resp_err(fd, 404, "Not Found", "<h1>404</h1>");
        return;
    }

    /* 静态文件 */
    if (strncmp(r->path, "/static/", 8) == 0) {
        char fs[512];
        snprintf(fs, sizeof fs, "%s%s", g_cfg.web_root, r->path + 8 - 1);
        serve_static(fd, fs, r->path);
        return;
    }

    /* 业务路由 */
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        if (strcmp(r->path, routes[i].path) != 0) continue;
        if (!role_ok(&s, routes[i].need)) {
            char loc[160];
            snprintf(loc, sizeof loc, "%s/login?msg=%s", B,
                     s.role[0] ? "%E6%97%A0%E6%9D%83%E9%99%90" : "%E8%AF%B7%E5%85%88%E7%99%BB%E5%BD%95");
            redirect(fd, loc, NULL);
            return;
        }
        if (routes[i].method == 'P' && strcmp(r->method, "POST") != 0) {
            resp_405(fd);              /* 变更操作拒绝 GET 直达 */
            return;
        }
        routes[i].fn(fd, (Req *)r, &s);
        return;
    }

    /* 404: 必须是真正的 404 状态码(语义正确), 正文给回首页链接 */
    {
        char body[192];
        snprintf(body, sizeof body,
                 "<div class=card><h2>404</h2><p>页面不存在:%s</p>"
                 "<a class=btn href=\"%s/\">回首页</a></div>", h(r->path), B);
        resp_err(fd, 404, "Not Found", body);
    }
}

/* robots.txt: 公网部署不希望被搜索引擎抓后台路径 */
static void pg_robots(int fd, Req *r, Session *s)
{
    (void)r; (void)s;
    resp_text(fd, "User-agent: *\nDisallow: /\n");
}

/* ------------------------------------------------ 配置加载 ---------------- */
static void cfg_set(const char *k, const char *v)
{
    if      (!strcmp(k, "port"))    g_cfg.port = atoi(v);
    else if (!strcmp(k, "db_host")) snprintf(g_cfg.db_host, sizeof g_cfg.db_host, "%s", v);
    else if (!strcmp(k, "db_port")) g_cfg.db_port = atoi(v);
    else if (!strcmp(k, "db_user")) snprintf(g_cfg.db_user, sizeof g_cfg.db_user, "%s", v);
    else if (!strcmp(k, "db_pass")) snprintf(g_cfg.db_pass, sizeof g_cfg.db_pass, "%s", v);
    else if (!strcmp(k, "db_name")) snprintf(g_cfg.db_name, sizeof g_cfg.db_name, "%s", v);
    else if (!strcmp(k, "base"))    snprintf(g_cfg.base, sizeof g_cfg.base, "%s", v);
    else if (!strcmp(k, "web_root"))snprintf(g_cfg.web_root, sizeof g_cfg.web_root, "%s", v);
    else if (!strcmp(k, "cookie_secure")) g_cfg.cookie_secure = atoi(v);
}

static void load_conf(const char *path)
{
    FILE *fp = fopen(path, "r");
    if (!fp) { printf("[cfg] 未找到 %s, 使用默认配置\n", path); return; }
    char line[512];
    while (fgets(line, sizeof line, fp)) {
        char *cmt = strchr(line, '#');
        if (cmt) *cmt = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line, *v = eq + 1;
        while (*k == ' ') k++;
        char *ke = k + strlen(k);
        while (ke > k && (ke[-1] == ' ' || ke[-1] == '\n' || ke[-1] == '\r')) *--ke = '\0';
        while (*v == ' ') v++;
        char *ve = v + strlen(v);
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\n' || ve[-1] == '\r')) *--ve = '\0';
        cfg_set(k, v);
    }
    fclose(fp);
    printf("[cfg] 已加载 %s\n", path);
}

/* 停机信号: 必须以 0 退出, 否则 systemd 会把服务记为 exit-code 失败
 * (直接 signal(SIGTERM, exit) 会把信号号 15 当作退出码) */
static void on_stop(int sig)
{
    (void)sig;
    exit(0);
}

/* ------------------------------------------------ 入口 -------------------- */
int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);

    /* 默认值 */
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.port = 8088;
    g_cfg.db_port = 3306;
    snprintf(g_cfg.db_host, sizeof g_cfg.db_host, "127.0.0.1");
    snprintf(g_cfg.db_user, sizeof g_cfg.db_user, "cloudmart");
    snprintf(g_cfg.db_pass, sizeof g_cfg.db_pass, "CHANGE_ME_DB_PASSWORD");
    snprintf(g_cfg.db_name, sizeof g_cfg.db_name, "cloudmart");
    snprintf(g_cfg.web_root, sizeof g_cfg.web_root, "web");

    /* 命令行: -c 配置文件(先读), -p 端口(后覆盖) */
    const char *conf = "conf/app.conf";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c") && i + 1 < argc) conf = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) g_cfg.port = atoi(argv[++i]);
    }
    load_conf(conf);

    if (!db_open()) {
        fprintf(stderr, "[main] %s\n", db_err());
        fprintf(stderr, "[main] 请先导入 db/schema.sql 并检查 conf/app.conf\n");
        return 1;
    }
    printf("[main] 数据库 %s@%s/%s 连接成功\n",
           g_cfg.db_user, g_cfg.db_host, g_cfg.db_name);
    http_serve(g_cfg.port, dispatch, task_tick);
    return 0;
}
