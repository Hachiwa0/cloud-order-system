/* form.h —— 表单渲染与输入校验的共享工具
 * 原先商品/库位下拉渲染长在 biz_customer.c 里被三端复用(职责错位),
 * 且三端各自复制 goto_msg/校验片段 —— 统一收敛到本模块。 */
#ifndef FORM_H
#define FORM_H

#include "render.h"

/* 下拉选项渲染(数据来自数据库, 各端表单复用) */
void sb_product_options(SB *b, int sel);   /* 商品(含分区/价格/可用量) */
void sb_slot_options   (SB *b, int sel);   /* 启用库位 */
void sb_zone_options   (SB *b, int sel);   /* 分区 */

/* 输入校验(全部返回 1=合法, 0=非法) */
int form_digits    (const char *s);        /* 非空且全为数字 */
int form_phone     (const char *s);        /* 11 位且以 1 开头 */
int form_time_hhmm (const char *s);        /* HH:MM(00-23:00-59) */
int form_date_ymd  (const char *s);        /* YYYY-MM-DD */

#endif
