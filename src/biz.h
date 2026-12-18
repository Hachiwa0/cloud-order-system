/* biz.h —— 业务路由处理函数一览
 * 顾客端(biz_customer) / 店员台(biz_clerk) /
 * 管理后台(biz_admin 概览 + biz_admin_goods 商品库存 + biz_admin_hr 员工排班
 *          + biz_admin_ops 报表顾客) */
#ifndef BIZ_H
#define BIZ_H

#include "http.h"
#include "auth.h"

typedef void (*RouteFn)(int fd, Req *r, Session *s);

/* 顾客端 */
void pg_home   (int fd, Req *r, Session *s);   /* 商品目录 + 在线预订 */
void pg_reg    (int fd, Req *r, Session *s);   /* 顾客注册 */
void pg_login  (int fd, Req *r, Session *s);   /* 顾客/员工登录 */
void pg_logout (int fd, Req *r, Session *s);
void pg_reserve(int fd, Req *r, Session *s);   /* 提交预订 */
void pg_my     (int fd, Req *r, Session *s);   /* 我的预订与提货单 */
void pg_cancel (int fd, Req *r, Session *s);   /* 取消预订并释放预留 */
void pg_arrive (int fd, Req *r, Session *s);   /* 到店登记(现场提货) */

/* 店员台 */
void cl_home   (int fd, Req *r, Session *s);   /* 待核验预订 + 进行中提货单 */
void cl_verify (int fd, Req *r, Session *s);   /* 核验预订 -> 转提货单 */
void cl_settle (int fd, Req *r, Session *s);   /* 结算收款 -> 已离店 */
void cl_walkin (int fd, Req *r, Session *s);   /* 帮顾客做现场登记 */
void cl_brief  (int fd, Req *r, Session *s);   /* 顾客简略信息速查 */

/* 管理后台 */
void ad_home       (int fd, Req *r, Session *s);  /* 概览 + 低库存预警 */
void ad_products   (int fd, Req *r, Session *s);  /* 商品与库存总表 */
void ad_product_add(int fd, Req *r, Session *s);  /* 新增商品(含初始库存) */
void ad_product_edit(int fd, Req *r, Session *s); /* 改价格/预警阈值 */
void ad_stock_in   (int fd, Req *r, Session *s);  /* 入库 */
void ad_zones      (int fd, Req *r, Session *s);  /* 分区管理 */
void ad_slots      (int fd, Req *r, Session *s);  /* 库位管理 */
void ad_staff      (int fd, Req *r, Session *s);  /* 员工管理 */
void ad_shifts     (int fd, Req *r, Session *s);  /* 排班管理 */
void ad_report     (int fd, Req *r, Session *s);  /* 营收统计报表 */
void ad_customer   (int fd, Req *r, Session *s);  /* 顾客详细信息查询 */
void ad_recharge   (int fd, Req *r, Session *s);  /* 会员充值 */
void ad_tasks      (int fd, Req *r, Session *s);  /* 定时任务日志 */
void ad_fix_stock  (int fd, Req *r, Session *s);  /* 库存对账: 重算预留 */

/* 库存原子操作(stock.c 实现, 顾客/店员/后台共用) */
int  stock_pick   (int product_id, int qty);     /* 选可用库位, 返回 stock_id 或 -1 */
int  stock_reserve(int stock_id, int qty);       /* 预留 +qty, 成功 1 失败 0 */
int  stock_release(int stock_id, int qty);       /* 释放预留, 成功 1 失败 0 */
int  stock_id_of  (int product_id, int slot_id); /* (商品,库位) -> stock_id */
long long customer_upsert(const char *name, const char *phone,
                          const char *gender);
/* 创建提货单(自动选位+预留+价格快照), 返回 visit_id 或 -1 */
long long visit_create(int customer_id, int product_id, int qty, int from_rid,
                       int staff_id, char *err, size_t errn);

/* 后台模块间共享(biz_admin.c 实现):
 * - biz_admin_goods.c / _hr.c / _ops.c 复用子导航与统计卡片 */
struct SB;                                       /* 见 render.h, 前置声明避免循环包含 */
void admin_subnav   (struct SB *b);              /* 后台子导航 */
void admin_stat_card(struct SB *b, const char *label, const char *sql);

#endif
