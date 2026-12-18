#pragma once
#include <mysql.h>

int db_open(void);
void db_close(void);
/* SQL 字符串实参先 esc；列名、表名只允许代码里的固定值。结果由调用方释放。 */
MYSQL_RES *db_q(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int db_x(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int db_id(void);
const char *esc(const char *s);
int begin(void);
int finish(int success);  /* 成功才提交，否则回滚；提交失败也返回假 */
