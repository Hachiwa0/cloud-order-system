-- indexes.sql —— 存量库索引升级(schema.sql 已含同款, 新建库无需执行)
-- 背景: 高频查询(我的订单/店员台/报表区间/会话清理)原为全表扫描,
--       数据量增长后页面会肉眼可见变慢; 本脚本补齐全部二级索引。
-- 用法: mysql --default-character-set=utf8mb4 -uroot cloudmart < db/indexes.sql
-- 幂等: 全部使用 IF NOT EXISTS, 重复执行无副作用(MySQL/MariaDB 均支持)。
USE cloudmart;

CREATE INDEX IF NOT EXISTS idx_reservation_cust   ON reservation (customer_id);
CREATE INDEX IF NOT EXISTS idx_reservation_status ON reservation (status, expect_time);
CREATE INDEX IF NOT EXISTS idx_visit_cust         ON visit (customer_id);
CREATE INDEX IF NOT EXISTS idx_visit_status       ON visit (status, started_at);
CREATE INDEX IF NOT EXISTS idx_visit_from_rid     ON visit (from_rid);
CREATE INDEX IF NOT EXISTS idx_payment_paid       ON payment (paid_at);
CREATE INDEX IF NOT EXISTS idx_stock_in_product   ON stock_in (product_id);
CREATE INDEX IF NOT EXISTS idx_session_expires    ON session (expires_at);
CREATE INDEX IF NOT EXISTS idx_task_log_created   ON task_log (created_at);
CREATE INDEX IF NOT EXISTS idx_recharge_cust      ON recharge (customer_id);
