#include "common.h"
#include "db.h"

/* 每个请求、每轮定时任务各用一条连接；绝不在事务中途重连到新会话。 */
static MYSQL *db;

void db_close(void) {
    if (db) mysql_close(db);
    db = NULL;
}

int db_open(void) {
    unsigned rd = 30, wr = 10;
    for (int i = 0; i < 3; ++i) {
        if (i) usleep(100000);
        db = mysql_init(NULL);
        if (!db) return 0;
        mysql_options(db, MYSQL_SET_CHARSET_NAME, "utf8mb4");
        mysql_options(db, MYSQL_OPT_READ_TIMEOUT, &rd);
        mysql_options(db, MYSQL_OPT_WRITE_TIMEOUT, &wr);
        /* MySQL 8 客户端与旧版 MariaDB 握手可能退回 latin1；连接后再次确认字符集。 */
        if (mysql_real_connect(db, g_cfg.db_host, g_cfg.db_user, g_cfg.db_pass,
                               g_cfg.db_name, g_cfg.db_port, NULL, 0) &&
            mysql_set_character_set(db, "utf8mb4") == 0) return 1;
        fprintf(stderr, "[db] 连接失败: %s\n", mysql_error(db));
        db_close();
    }
    return 0;
}

static int execute(const char *fmt, va_list args) {
    char sql[16384];
    int n = vsnprintf(sql, sizeof sql, fmt, args);
    if (n <= 0 || (size_t)n >= sizeof sql) return 0;
    if (!mysql_query(db, sql)) return 1;
    /* 不记录展开的 SQL，其中可能有表单内容。 */
    fprintf(stderr, "[db pid=%d] SQL错误(%u): %.60s\n", getpid(), mysql_errno(db), fmt);
    return 0;
}

MYSQL_RES *db_q(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int ok = execute(fmt, args);
    va_end(args);
    return ok ? mysql_store_result(db) : NULL;
}

int db_x(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int ok = execute(fmt, args);
    va_end(args);
    return ok ? (int)mysql_affected_rows(db) : -1;
}

int db_id(void) { return (int)mysql_insert_id(db); }
int begin(void) { return db_x("START TRANSACTION") == 0; }
int finish(int success) {
    if (success && db_x("COMMIT") == 0) return 1;
    db_x("ROLLBACK");
    return 0;
}

/* 请求字段最多 255 字节。轮转 8 槽，允许同一条语句传多个实参。 */
const char *esc(const char *s) {
    static char pool[8][4097];
    static unsigned cursor;
    char *out = pool[cursor++ % 8];
    mysql_real_escape_string(db, out, s, strnlen(s, 2048));
    return out;
}
