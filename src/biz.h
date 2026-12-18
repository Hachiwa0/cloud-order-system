#pragma once
#include "render.h"

typedef void Handler(Req *);
Handler pg_home, pg_login, pg_reg, pg_logout, pg_my, pg_reserve, pg_cancel, pg_arrive;
Handler cl_home, cl_verify, cl_settle, cl_walkin, cl_brief;
Handler ad_home, ad_products, ad_product_add, ad_product_edit, ad_stock_in, ad_fix_stock;
Handler ad_zones, ad_slots, ad_staff, ad_shifts, ad_report, ad_customer, ad_recharge, ad_tasks;

/* 这些操作都在调用方的事务内运行。预订和现场登记使用相同的选位规则。 */
int reserve_slot(int product, int qty);
int move_reservation(int rid, int slot, int staff);
int close_order(int visit, int id, int owner);
void walk_in(Req *r, int clerk);
void task_table(Req *r, int limit);
