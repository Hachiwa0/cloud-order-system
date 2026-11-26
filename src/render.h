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
void  sb_addf(SB *b, const char *fmt, ...);
void  sb_free(SB *b);

/* HTML 转义(& < > " '), 轮转缓冲池, 单次拼接内最多 8 个 */
const char *h(const char *s);

/* URL 段编码(RFC3986 保留字符转 %XX, 中文按 UTF-8 编码), 轮转缓冲池 */
const char *urlenc(const char *s);

/* 输出整页: 布局 + 按角色导航 + ?msg= 提示条 + body 片段 */
void page(int fd, const Req *r, const Session *s,
          const char *title, const char *body_html);

#endif
