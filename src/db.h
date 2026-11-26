/* db.h —— MySQL 访问层
 * 约定: 每个请求由独立子进程处理, 进程内惰性建立一条连接;
 *       SQL 一律用 printf 风格拼装, 用户输入必须经 esc() 转义 */
#ifndef DB_H
#define DB_H

#include <stddef.h>

/* 跨平台引入: Debian/Kali 装 libmariadb-dev, Ubuntu 装 libmysqlclient-dev */
#if __has_include(<mariadb/mysql.h>)
  #include <mariadb/mysql.h>
#elif __has_include(<mysql/mysql.h>)
  #include <mysql/mysql.h>
#else
  #include <mysql.h>
#endif

MYSQL *db_open(void);                        /* 打开(或复用)本进程连接 */
void   db_close(void);                       /* 关闭连接(子进程退出前) */
void   db_reset(void);                       /* fork 后子进程丢弃继承来的连接 */
const char *db_err(void);                    /* 最近一次错误信息 */

MYSQL_RES *db_q (const char *fmt, ...);      /* SELECT, 返回结果集, 失败返回 NULL */
int        db_x (const char *fmt, ...);      /* INSERT/UPDATE/DELETE, 返回受影响行数, 失败 -1 */
long long  db_ins(const char *fmt, ...);     /* INSERT, 返回自增主键, 失败 -1 */
char      *db_one(const char *fmt, ...);     /* 取第一行第一列为字符串, 无则 "", 失败 NULL */

/* 事务: begin 之后必须 commit 或 rollback */
void db_tx_begin(void);
void db_tx_commit(void);
void db_tx_rollback(void);

/* SQL 字符串转义(轮转缓冲池, 单条 SQL 内 esc() 调用不超过 8 次) */
char *esc(const char *s);

#endif
