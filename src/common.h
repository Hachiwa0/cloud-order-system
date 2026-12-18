/* common.h —— 全局配置与通用小工具
 * 云仓优选 · 电商库存管理系统 */
#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>

/* 运行配置: 从 conf 文件读入, main.c 解析 */
typedef struct {
    int  port;                       /* 监听端口 */
    char db_host[64];                /* MySQL 地址 */
    int  db_port;                    /* MySQL 端口(0=默认3306) */
    char db_user[64];
    char db_pass[64];
    char db_name[64];
    char base[64];                   /* URL 前缀, 部署在子路径时设为 /system */
    char web_root[256];              /* 静态文件目录 */
    int  cookie_secure;              /* 1=会话 Cookie 加 Secure(纯 HTTPS 部署时开) */
} AppCfg;

extern AppCfg g_cfg;

/* 构建指纹(<git短hash>-<构建时间戳>), 定义在 build/build_id.c(Makefile 生成) */
extern const char *BUILD_ID;

/* 把字符串安全转成数字, 失败给默认值 */
long   num_or (const char *s, long def);
double fnum_or(const char *s, double def);

/* 当前时间 "YYYY-MM-DD HH:MM:SS" */
void fmt_now(char *buf, size_t n);

int phone_ok(const char *s);

#endif
