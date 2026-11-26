/* auth.h —— 登录会话
 * 会话表存 MySQL, 重启不丢; Cookie: cm_token=32位hex */
#ifndef AUTH_H
#define AUTH_H

#include "http.h"

typedef struct {
    char token[33];                  /* 会话令牌, 空串=未登录 */
    char role[12];                   /* customer / clerk / admin */
    int  ref_id;                     /* customer_id 或 staff_id */
    char name[48];
} Session;

Session     sess_current(const Req *r);            /* 读 Cookie 查会话表 */
const char *role_cn(const Session *s);             /* 顾客/店员/管理员 */

/* 登录成功: 建会话 + 下发 Cookie + 跳转 loc */
void sess_login(int fd, const char *role, int ref_id,
                const char *name, const char *loc);
/* 退出: 删会话 + 使 Cookie 失效 */
void sess_logout(int fd, const Req *r);

/* 校验密码: 明文 -> 库内 sha2("cm:"+明文) */
const char *pwd_sql(const char *plain);            /* 返回 "SHA2('cm:xxx',256)" 片段 */

#endif
