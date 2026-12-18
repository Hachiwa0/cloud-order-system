#pragma once
#include "common.h"
#include "db.h"
#include "views.h"  /* make 将 views 下的 HTML 转成格式字符串，不在请求中读模板文件。 */

void html(Req *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const char *h(const char *text);
void page(Req *r, const char *title);
void redirect(Req *r, const char *path, const char *msg, const char *cookie_line);
void go(Req *r, const char *path, const char *msg);
/* table 消费结果集。列名用 | 分隔，额外的列只供末尾的操作单元格使用。 */
typedef void (*Cell)(Req *, MYSQL_ROW);
void table(Req *r, const char *title, const char *columns, MYSQL_RES *res, Cell action);
void options(Req *r, MYSQL_RES *res, int selected);
void products(Req *r, int selected);
void zones(Req *r);
void slots(Req *r);
