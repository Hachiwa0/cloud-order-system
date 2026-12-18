/* http.h —— 极简 HTTP 服务
 * 模型: 主进程 accept, 每个连接 fork 一个子进程处理单个请求后退出;
 *       解析只覆盖本系统需要的能力: GET/POST、urlencoded 表单、Cookie。 */
#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>

/* 键值对(查询参数/表单字段/Cookie) */
typedef struct { char key[40]; char val[256]; } KV;

/* 一次请求的全部信息, 子进程内只读 */
typedef struct {
    char method[8];                  /* GET / POST */
    char path[128];                  /* /login 之类, 不含查询串 */
    char remote[48];                 /* 客户端 IP */
    KV   q[16]; int nq;              /* URL 查询参数 ?k=v */
    KV   f[24]; int nf;              /* POST 表单字段 */
    KV   c[8];  int nc;              /* Cookie */
    char body[16384];                /* 原始请求体 */
} Req;

/* 取参数的便捷函数, 找不到返回 "" */
const char *q (const Req *r, const char *key);   /* query */
const char *f (const Req *r, const char *key);   /* form(POST体) */
const char *fp(const Req *r, const char *key);   /* form 优先, 退回 query */
const char *ck(const Req *r, const char *key);   /* cookie */

/* 启动监听并进入 accept 循环, 每个连接调用 handler(fd, req);
 * 循环每 30 秒空闲唤醒一次并调用 on_idle()(定时任务节拍, 可为 NULL) */
void http_serve(int port, void (*handler)(int fd, const Req *r),
                void (*on_idle)(void));

/* 响应工具 */
void resp_html(int fd, const char *body);                            /* 200 text/html */
void resp_text(int fd, const char *body);                            /* 200 text/plain */
void resp_err (int fd, int code, const char *brief, const char *body);
void resp_405 (int fd);                                              /* 变更路由仅收 POST */
void redirect (int fd, const char *loc, const char *cookie_line);    /* 303, cookie 可为 NULL */
void serve_static(int fd, const char *fs_path, const char *url_ext); /* 静态文件 */

#endif
