/* db.c —— MySQL 访问层实现
 * 设计要点:
 *  1) fork 出的子进程各自持有一条连接, 互不干扰, 无需加锁;
 *  2) 连接惰性建立: 第一次 db_* 调用时才连;
 *  3) esc() 用 8 个轮转缓冲, 方便一条 SQL 里放多个转义值;
 *  4) 所有 SQL 经 vsnprintf 拼装, 用户输入必须先过 esc()。 */
#include "common.h"
#include "db.h"

static MYSQL *g_db = NULL;               /* 本进程唯一的连接 */
static char   g_errbuf[256] = "";

/* ------------------------------------------------ 连接管理 ---------------- */
MYSQL *db_open(void)
{
    int stale = 0;
    if (g_db) {
        /* 长驻进程(定时任务线程)的连接可能因数据库重启而断开, ping 活性 */
        if (mysql_ping(g_db) == 0) return g_db;
        mysql_close(g_db);
        g_db = NULL;
        stale = 1;
    }
    g_db = mysql_init(NULL);
    if (!g_db) { snprintf(g_errbuf, sizeof g_errbuf, "mysql_init 失败"); return NULL; }
    mysql_options(g_db, MYSQL_SET_CHARSET_NAME, "utf8mb4");
    /* 套接字读写超时: 防止对端异常消失时任务线程永久挂死在 poll/read 上 */
    unsigned int rd_to = 30, wr_to = 10;
    mysql_options(g_db, MYSQL_OPT_READ_TIMEOUT, &rd_to);
    mysql_options(g_db, MYSQL_OPT_WRITE_TIMEOUT, &wr_to);
    if (stale) {
        /* 仅在断线重连路径开启自动重连(正常路径开启会每请求刷弃用警告) */
#if defined(MARIADB_VERSION_ID)         /* MariaDB: my_bool; MySQL 8: bool */
        my_bool on = 1;
#else
        _Bool on = 1;
#endif
        mysql_options(g_db, MYSQL_OPT_RECONNECT, &on);
    }
    /* 连接重试: WSL 等环境下瞬时 connect 失败偶发, 100ms 间隔重试 3 次 */
    for (int attempt = 0; attempt < 3; attempt++) {
        if (mysql_real_connect(g_db, g_cfg.db_host, g_cfg.db_user, g_cfg.db_pass,
                               g_cfg.db_name, (unsigned)g_cfg.db_port, NULL, 0))
            return g_db;
        if (attempt < 2) usleep(100000);
    }
    snprintf(g_errbuf, sizeof g_errbuf, "连接数据库失败: %s", mysql_error(g_db));
    mysql_close(g_db); g_db = NULL;
    return NULL;
}

void db_close(void)
{
    if (g_db) { mysql_close(g_db); g_db = NULL; }
}

void db_reset(void) { g_db = NULL; }         /* 仅丢弃指针, 不发任何包 */

const char *db_err(void) { return g_errbuf; }

/* ------------------------------------------------ SQL 拼装与执行 ---------- */
/* 内部: printf 风格拼 SQL, 返回静态缓冲 */
static const char *g_last_fmt = NULL;
static char *vsql(const char *fmt, va_list ap)
{
    static char sql[16384];
    g_last_fmt = fmt;
    vsnprintf(sql, sizeof sql, fmt, ap);
    return sql;
}

static int raw_exec(const char *sql)
{
    if (!db_open()) return -1;
    if (!sql[0]) fprintf(stderr, "[db] 空查询! fmt=[%s]\n", g_last_fmt ? g_last_fmt : "?");
    if (mysql_query(g_db, sql)) {
        snprintf(g_errbuf, sizeof g_errbuf, "SQL错误(%u): %s",
                 mysql_errno(g_db), mysql_error(g_db));
        fprintf(stderr, "[db pid=%d] %s | %s\n", getpid(), g_errbuf, sql);
        return -1;
    }
    return 0;
}

MYSQL_RES *db_q(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    char *sql = vsql(fmt, ap); va_end(ap);
    if (raw_exec(sql) != 0) return NULL;
    MYSQL_RES *res = mysql_store_result(g_db);
    if (!res && mysql_field_count(g_db) > 0) {
        snprintf(g_errbuf, sizeof g_errbuf, "取结果集失败: %s", mysql_error(g_db));
        return NULL;
    }
    return res;
}

int db_x(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    char *sql = vsql(fmt, ap); va_end(ap);
    if (raw_exec(sql) != 0) return -1;
    return (int)mysql_affected_rows(g_db);
}

long long db_ins(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    char *sql = vsql(fmt, ap); va_end(ap);
    if (raw_exec(sql) != 0) return -1;
    return (long long)mysql_insert_id(g_db);
}

char *db_one(const char *fmt, ...)
{
    /* 注意两点:
     * 1) 不能把 vsql 的静态缓冲直接回传给 db_q("%s"), 静态缓冲会自我覆盖,
     *    这里用栈缓冲中转;
     * 2) 返回值用 4 槽轮转缓冲, 支持同一条语句里连用两次 db_one()
     *    (如 visit_create 同时取 price 和 slot_id)。 */
    char sql[8192];
    va_list ap; va_start(ap, fmt);
    vsnprintf(sql, sizeof sql, fmt, ap);
    va_end(ap);
    static char pool[4][256];
    static int idx = 0;
    char *val = pool[idx];
    idx = (idx + 1) % 4;

    MYSQL_RES *res = db_q("%s", sql);
    if (!res) return NULL;
    MYSQL_ROW row = res ? mysql_fetch_row(res) : NULL;
    snprintf(val, 256, "%s", row && row[0] ? row[0] : "");
    mysql_free_result(res);
    return val;
}

/* ------------------------------------------------ 事务 -------------------- */
void db_tx_begin(void)    { raw_exec("START TRANSACTION"); }
void db_tx_commit(void)   { raw_exec("COMMIT"); }
void db_tx_rollback(void) { raw_exec("ROLLBACK"); }

/* ------------------------------------------------ 转义 -------------------- */
/* 输入超过 2048 字节先行截断: 转义后至多翻倍, 保证绝不写出池边界。
 * (当前上游 KV 值上限 256 字节, 此为纵深防御: 未来任何调用方传长串
 *  也不会静默溢出静态池) */
#define ESC_MAX_IN 2048

char *esc(const char *s)
{
    static char pool[8][2 * ESC_MAX_IN + 1];
    static int  idx = 0;
    if (!s) s = "";
    char *buf = pool[idx];
    idx = (idx + 1) % 8;
    if (!db_open()) { buf[0] = '\0'; return buf; }
    size_t in_len = strlen(s);
    if (in_len > ESC_MAX_IN) in_len = ESC_MAX_IN;
    mysql_real_escape_string(g_db, buf, s, (unsigned long)in_len);
    buf[2 * ESC_MAX_IN] = '\0';          /* 双保险: 无论如何都以 NUL 收尾 */
    return buf;
}
