/* render.h —— HTML 渲染辅助
 * SB 是动态字符串拼接器; h() 做 HTML 转义; page() 输出整页布局 */
#ifndef RENDER_H
#define RENDER_H

#include <stddef.h>
#include "http.h"
#include "auth.h"

/* 可增长的字符串缓冲 */
typedef struct SB { char *p; size_t len, cap; } SB;

void  sb_init(SB *b);
/* 带 printf 格式属性: 占位符与实参数量/类型不匹配在编译期报错
 * (本系统曾因缺该属性放过 9 占位符 8 实参的错位 bug) */
void  sb_addf(SB *b, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
void  sb_free(SB *b);

/* HTML 转义(& < > " '), 轮转缓冲池, 单次拼接内最多 8 个 */
const char *h(const char *s);

/* URL 段编码(RFC3986 保留字符转 %XX, 中文按 UTF-8 编码), 轮转缓冲池 */
const char *urlenc(const char *s);

/* 输出整页: 布局 + 按角色导航 + ?msg= 提示条 + body 片段 */
void page(int fd, const Req *r, const Session *s,
          const char *title, const char *body_html);

/* 带 ?msg= 提示的 303 跳转(路径以 / 开头, 自动拼 base 前缀);
 * 三端(顾客/店员/后台)共用的统一出口, msg 经 urlenc 编码 */
void goto_msg(int fd, const char *path, const char *msg);

#endif
