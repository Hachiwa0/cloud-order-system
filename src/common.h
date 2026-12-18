#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <ctype.h>

/* 每个连接由独立子进程处理。配置只读；会话、参数和渲染缓冲跟随本次请求。 */
typedef struct {
    int port, db_port, cookie_secure;
    char db_host[64], db_user[64], db_pass[64], db_name[64], base[64], web_root[256], bind[48];
} AppCfg;
extern AppCfg g_cfg;
extern const char *BUILD_ID;

typedef struct { char key[40], val[256]; } KV;
typedef struct {
    int fd, post, id;
    char method[8], path[128], role[12], name[161];
    KV query[16], form[24], cookies[8];
    char *body;
    size_t len, cap;
} Req;

static inline int eq(const char *a, const char *b) { return strcmp(a, b) == 0; }
const char *field(const Req *r, const char *key);
const char *cookie(const Req *r, const char *key);
int number(const Req *r, const char *key, int fallback);
double money(const char *s);
int digits(const char *s);
int phone_ok(const char *s);
int valid_time(const char *s);
int valid_date(const char *s);
const char *date_at(int offset, const char *format);

void serve(void);
void dispatch(Req *r);
void reply(Req *r, int code, const char *type, const char *extra, const char *body, size_t len);
void serve_static(Req *r);
void task_tick(void);
void session_load(Req *r);
void session_start(Req *r, int id, const char *name, const char *role, const char *msg);
const char *pwd_sql(const char *plain);
