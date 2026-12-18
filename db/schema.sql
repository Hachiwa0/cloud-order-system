-- ============================================================================
-- 云仓优选 · 电商库存管理系统  数据库设计 (MySQL / MariaDB, utf8mb4)
-- ----------------------------------------------------------------------------
-- 概念模型(实体 → 关系)：
--   分区 zone 1-N 商品 product
--   分区 zone 1-N 库位 slot
--   商品 product 1-N 库存 stock N-1 库位 slot   (库存 = 商品在库位的数量+预留)
--   顾客 customer 1-N 预订 reservation N-1 商品 (预订即锁定预留库存)
--   顾客 customer 1-N 提货单 visit N-1 商品 (到店提货, 结算后完结)
--   提货单 visit 1-1 收款 payment               (缴费结算)
--   员工 staff 1-N 排班 shift N-1 库位 slot (店员按库位×日期×班次排班)
--   员工 staff 1-N 提货单/入库单/收款           (经手人)
--   入库单 stock_in: 商品 × 库位 补货记录
-- 关系模式(主键加粗, 外键用 FK 标注)：
--   zone(zone_id, name, location)
--   product(product_id, FK zone_id, name, spec, price, warn_qty)
--   slot(slot_id, FK zone_id, code, open_time, close_time, active)
--   customer(customer_id, name, phone UK, gender, balance, pwd_hash, created_at)
--   staff(staff_id, name, role, FK zone_id, title, phone, work_status, schedule_perm, pwd_hash)
--   stock(stock_id, FK product_id, FK slot_id, qty, reserved)  UNIQUE(product_id, slot_id)
--   stock_in(in_id, FK product_id, FK slot_id, qty, FK staff_id, created_at)
--   reservation(reservation_id, FK customer_id, FK product_id, FK slot_id, qty,
--               expect_time, status, created_at)
--   visit(visit_id, FK customer_id, FK product_id, FK slot_id, FK staff_id, qty,
--         unit_price, status, FK from_rid→reservation, amount, member_paid, cash_paid,
--         started_at, finished_at)
--   payment(pay_id, FK visit_id, amount, method, FK staff_id, paid_at)
--   shift(shift_id, FK staff_id, FK slot_id, work_date, period, status)
--     UNIQUE(staff_id, slot_id, work_date, period)
--   task_log(log_id, task, detail, created_at)     -- 后台定时任务日志
--   session(token, role, ref_id, name, created_at, expires_at)
--   daily_report(day PK, orders, revenue)          -- 定时任务汇总
-- 完整性约束：
--   实体完整性: 各表主键; 唯一约束: 分区名/商品(分区+名称+规格)/库位编号/顾客手机号
--   参照完整性: 全部外键, InnoDB 强制
--   用户自定义: CHECK 价格/数量/余额非负, 预留<=库存, 性别与状态枚举
--   一致性: 预订/取消/核验/结算全部用"带条件的单行 UPDATE + 事务"保证不超卖
-- ============================================================================

CREATE DATABASE IF NOT EXISTS cloudmart DEFAULT CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;
USE cloudmart;

SET FOREIGN_KEY_CHECKS = 0;
DROP TABLE IF EXISTS payment, visit, reservation, stock_in, stock, shift,
                   session, task_log, daily_report, recharge, product, slot,
                   zone, customer, staff;
SET FOREIGN_KEY_CHECKS = 1;

-- ---------------------------------------------------------------- 基础档案 --
CREATE TABLE zone (
  zone_id   INT AUTO_INCREMENT PRIMARY KEY,
  name      VARCHAR(40) NOT NULL UNIQUE COMMENT '分区名(如:食品日用)',
  location  VARCHAR(80) NOT NULL COMMENT '仓库位置'
) ENGINE=InnoDB COMMENT='商品分区';

CREATE TABLE product (
  product_id INT AUTO_INCREMENT PRIMARY KEY,
  zone_id    INT NOT NULL,
  name       VARCHAR(80) NOT NULL,
  spec       VARCHAR(60) NOT NULL DEFAULT '' COMMENT '规格',
  price      DECIMAL(10,2) NOT NULL CHECK (price >= 0),
  warn_qty   INT NOT NULL DEFAULT 10 COMMENT '低库存预警阈值' CHECK (warn_qty >= 0),
  FOREIGN KEY (zone_id) REFERENCES zone(zone_id),
  UNIQUE KEY uq_product (zone_id, name, spec)
) ENGINE=InnoDB COMMENT='商品目录';

CREATE TABLE slot (
  slot_id    INT AUTO_INCREMENT PRIMARY KEY,
  zone_id    INT NOT NULL,
  code       VARCHAR(20) NOT NULL UNIQUE COMMENT '库位/取货台编号',
  open_time  TIME NOT NULL DEFAULT '08:00',
  close_time TIME NOT NULL DEFAULT '22:00',
  active     TINYINT(1) NOT NULL DEFAULT 1 COMMENT '1=启用 0=停用',
  FOREIGN KEY (zone_id) REFERENCES zone(zone_id)
) ENGINE=InnoDB COMMENT='库位/取货台';

-- ------------------------------------------------------------------ 人员 --
CREATE TABLE customer (
  customer_id INT AUTO_INCREMENT PRIMARY KEY,
  name        VARCHAR(40) NOT NULL,
  phone       VARCHAR(20) NOT NULL UNIQUE COMMENT '手机号(登录账号)',
  gender      ENUM('男','女','其他') NOT NULL DEFAULT '其他',
  balance     DECIMAL(10,2) NOT NULL DEFAULT 0 COMMENT '会员余额' CHECK (balance >= 0),
  pwd_hash    CHAR(64) NOT NULL COMMENT 'SHA2(CONCAT("cm:",明文),256)',
  created_at  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP
) ENGINE=InnoDB COMMENT='顾客/会员';

CREATE TABLE staff (
  staff_id      INT AUTO_INCREMENT PRIMARY KEY,
  name          VARCHAR(40) NOT NULL,
  role          ENUM('admin','clerk') NOT NULL DEFAULT 'clerk',
  zone_id       INT NULL COMMENT '所属分区',
  title         VARCHAR(30) NOT NULL DEFAULT '店员' COMMENT '职级',
  phone         VARCHAR(20) NOT NULL DEFAULT '',
  work_status   ENUM('在岗','休假','离职') NOT NULL DEFAULT '在岗',
  schedule_perm TINYINT(1) NOT NULL DEFAULT 0 COMMENT '排班权限',
  pwd_hash      CHAR(64) NOT NULL,
  FOREIGN KEY (zone_id) REFERENCES zone(zone_id)
) ENGINE=InnoDB COMMENT='员工(店员/管理员)';

-- ------------------------------------------------------------------ 库存 --
CREATE TABLE stock (
  stock_id  INT AUTO_INCREMENT PRIMARY KEY,
  product_id INT NOT NULL,
  slot_id   INT NOT NULL,
  qty       INT NOT NULL DEFAULT 0 COMMENT '实物数量' CHECK (qty >= 0),
  reserved  INT NOT NULL DEFAULT 0 COMMENT '预订预留数量' CHECK (reserved >= 0),
  CHECK (reserved <= qty),
  UNIQUE KEY uq_stock (product_id, slot_id),
  FOREIGN KEY (product_id) REFERENCES product(product_id),
  FOREIGN KEY (slot_id) REFERENCES slot(slot_id)
) ENGINE=InnoDB COMMENT='库存(商品×库位, 含预订预留)';

CREATE TABLE stock_in (
  in_id      INT AUTO_INCREMENT PRIMARY KEY,
  product_id INT NOT NULL,
  slot_id    INT NOT NULL,
  qty        INT NOT NULL CHECK (qty > 0),
  staff_id   INT NOT NULL,
  created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  FOREIGN KEY (product_id) REFERENCES product(product_id),
  FOREIGN KEY (slot_id)    REFERENCES slot(slot_id),
  FOREIGN KEY (staff_id)   REFERENCES staff(staff_id)
) ENGINE=InnoDB COMMENT='入库记录';

-- ------------------------------------------------- 预订 / 提货 / 收款流水 --
CREATE TABLE reservation (
  reservation_id INT AUTO_INCREMENT PRIMARY KEY,
  customer_id INT NOT NULL,
  product_id  INT NOT NULL,
  slot_id     INT NULL COMMENT '预占库位(下单时自动选定)',
  qty         INT NOT NULL CHECK (qty > 0),
  expect_time DATETIME NOT NULL COMMENT '预计到店时间',
  status      ENUM('预订中','已完成','已取消','已过期') NOT NULL DEFAULT '预订中',
  created_at  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  FOREIGN KEY (customer_id) REFERENCES customer(customer_id),
  FOREIGN KEY (product_id)  REFERENCES product(product_id),
  FOREIGN KEY (slot_id)     REFERENCES slot(slot_id)
) ENGINE=InnoDB COMMENT='在线预订';

CREATE TABLE visit (
  visit_id    INT AUTO_INCREMENT PRIMARY KEY,
  customer_id INT NOT NULL,
  product_id  INT NOT NULL,
  slot_id     INT NULL COMMENT '分配的取货库位',
  staff_id    INT NULL COMMENT '经手店员',
  qty         INT NOT NULL CHECK (qty > 0),
  unit_price  DECIMAL(10,2) NOT NULL DEFAULT 0 COMMENT '成交单价快照',
  status      ENUM('进行中','已结算','已取消') NOT NULL DEFAULT '进行中',
  from_rid    INT NULL COMMENT '来源预订(空=现场登记)',
  amount      DECIMAL(10,2) NOT NULL DEFAULT 0,
  member_paid DECIMAL(10,2) NOT NULL DEFAULT 0 COMMENT '会员余额支付部分',
  cash_paid   DECIMAL(10,2) NOT NULL DEFAULT 0 COMMENT '现金支付部分',
  started_at  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  finished_at DATETIME NULL,
  FOREIGN KEY (customer_id) REFERENCES customer(customer_id),
  FOREIGN KEY (product_id)  REFERENCES product(product_id),
  FOREIGN KEY (slot_id)     REFERENCES slot(slot_id),
  FOREIGN KEY (staff_id)    REFERENCES staff(staff_id),
  FOREIGN KEY (from_rid)    REFERENCES reservation(reservation_id)
) ENGINE=InnoDB COMMENT='提货单/出库登记';

CREATE TABLE payment (
  pay_id   INT AUTO_INCREMENT PRIMARY KEY,
  visit_id INT NOT NULL,
  amount   DECIMAL(10,2) NOT NULL CHECK (amount > 0),
  method   ENUM('会员余额','现金') NOT NULL,
  staff_id INT NULL,
  paid_at  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  FOREIGN KEY (visit_id) REFERENCES visit(visit_id),
  FOREIGN KEY (staff_id) REFERENCES staff(staff_id)
) ENGINE=InnoDB COMMENT='收款流水';

CREATE TABLE recharge (
  recharge_id INT AUTO_INCREMENT PRIMARY KEY,
  customer_id INT NOT NULL,
  amount      DECIMAL(10,2) NOT NULL CHECK (amount > 0),
  staff_id    INT NULL COMMENT '经办店员/管理员',
  created_at  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  FOREIGN KEY (customer_id) REFERENCES customer(customer_id),
  FOREIGN KEY (staff_id) REFERENCES staff(staff_id)
) ENGINE=InnoDB COMMENT='会员充值流水(余额收入, 不计入销售营收)';

-- ------------------------------------------------------------------ 排班 --
CREATE TABLE shift (
  shift_id INT AUTO_INCREMENT PRIMARY KEY,
  staff_id INT NOT NULL,
  slot_id  INT NOT NULL,
  work_date DATE NOT NULL,
  period   ENUM('早班','晚班') NOT NULL DEFAULT '早班',
  status   ENUM('已排','已完成','已取消') NOT NULL DEFAULT '已排',
  UNIQUE KEY uq_shift (staff_id, slot_id, work_date, period),
  FOREIGN KEY (staff_id) REFERENCES staff(staff_id),
  FOREIGN KEY (slot_id)  REFERENCES slot(slot_id)
) ENGINE=InnoDB COMMENT='员工排班';

-- ---------------------------------------------------- 会话 / 任务 / 汇总 --
CREATE TABLE session (
  token      CHAR(32) PRIMARY KEY,
  role       ENUM('customer','clerk','admin') NOT NULL,
  ref_id     INT NOT NULL,
  name       VARCHAR(40) NOT NULL,
  created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  expires_at DATETIME NOT NULL
) ENGINE=InnoDB COMMENT='登录会话';

CREATE TABLE task_log (
  log_id     INT AUTO_INCREMENT PRIMARY KEY,
  task       VARCHAR(30) NOT NULL,
  detail     VARCHAR(255) NOT NULL,
  created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP
) ENGINE=InnoDB COMMENT='后台定时任务日志';

CREATE TABLE daily_report (
  day     DATE PRIMARY KEY,
  orders  INT NOT NULL DEFAULT 0,
  revenue DECIMAL(12,2) NOT NULL DEFAULT 0
) ENGINE=InnoDB COMMENT='每日营收汇总(定时任务生成)';

-- --------------------------------------------------------------------------
-- 二级索引: 服务高频查询路径(无索引时以下语句全部退化为全表扫描)
--   顾客"我的订单"      reservation(customer_id)
--   店员台/任务过期扫描  reservation(status, expect_time)
--   我的提货单/对账      visit(customer_id) / visit(status, started_at)
--   核验回查             visit(from_rid)
--   报表区间聚合         payment(paid_at)
--   入库轨迹             stock_in(product_id)
--   会话清理             session(expires_at)
--   任务日志审计         task_log(created_at)
--   充值流水             recharge(customer_id)
-- 存量库升级: 直接执行本文件的索引段或 db/indexes.sql
-- --------------------------------------------------------------------------
CREATE INDEX idx_reservation_cust   ON reservation (customer_id);
CREATE INDEX idx_reservation_status ON reservation (status, expect_time);
CREATE INDEX idx_visit_cust         ON visit (customer_id);
CREATE INDEX idx_visit_status       ON visit (status, started_at);
CREATE INDEX idx_visit_from_rid     ON visit (from_rid);
CREATE INDEX idx_payment_paid       ON payment (paid_at);
CREATE INDEX idx_stock_in_product   ON stock_in (product_id);
CREATE INDEX idx_session_expires    ON session (expires_at);
CREATE INDEX idx_task_log_created   ON task_log (created_at);
CREATE INDEX idx_recharge_cust      ON recharge (customer_id);

-- ==========================================================================
-- 种子数据 (密码统一: 顾客 123456, 管理员 admin123, 店员 clerk123)
-- SHA2 在导入时由 MySQL 直接计算, 不落明文
-- ==========================================================================
INSERT INTO zone (name, location) VALUES
  ('食品日用', '1号仓 A区'),
  ('数码家电', '1号仓 B区'),
  ('服饰鞋包', '2号仓 A区'),
  ('生鲜冷链', '2号仓 B区');

INSERT INTO product (zone_id, name, spec, price, warn_qty) VALUES
  (1,'抽纸','24包/箱', 39.90, 20),
  (1,'洗衣液','3kg瓶装', 29.90, 15),
  (1,'坚果礼盒','8袋装', 88.00, 10),
  (2,'蓝牙耳机','TWS白色', 129.00, 8),
  (2,'充电宝','20000mAh', 99.00, 8),
  (2,'智能手表','标准版', 299.00, 5),
  (3,'纯棉T恤','白色XL', 49.00, 20),
  (3,'运动鞋','42码黑', 159.00, 10),
  (3,'双肩包','20L灰', 79.00, 10),
  (4,'鲜牛奶','250ml×12', 45.00, 30),
  (4,'冷冻虾仁','500g袋', 35.00, 20),
  (4,'鸡蛋','30枚装', 25.90, 40);

INSERT INTO slot (zone_id, code, open_time, close_time) VALUES
  (1,'A01','08:00','22:00'), (1,'A02','08:00','22:00'),
  (2,'B01','09:00','21:00'), (2,'B02','09:00','21:00'),
  (3,'C01','08:00','22:00'),
  (4,'D01','07:00','20:00'), (4,'D02','07:00','20:00');

INSERT INTO customer (name, phone, gender, balance, pwd_hash) VALUES
  ('张三','13800000001','男', 200.00, SHA2('cm:123456',256)),
  ('李四','13800000002','女', 50.00, SHA2('cm:123456',256)),
  ('王五','13800000003','男', 0.00, SHA2('cm:123456',256));

INSERT INTO staff (name, role, zone_id, title, phone, work_status, schedule_perm, pwd_hash) VALUES
  ('陈店长','admin',NULL,'店长','13900000001','在岗',1, SHA2('cm:admin123',256)),
  ('刘仓管','clerk',1,'仓管员','13900000002','在岗',1, SHA2('cm:clerk123',256)),
  ('杨店员','clerk',2,'店员','13900000003','在岗',0, SHA2('cm:clerk123',256)),
  ('赵店员','clerk',4,'店员','13900000004','休假',0, SHA2('cm:clerk123',256));

-- 初始库存
INSERT INTO stock (product_id, slot_id, qty) VALUES
  (1,1,120),(2,1,80),(3,2,40),
  (4,3,30),(5,3,45),(6,4,12),
  (7,5,100),(8,5,35),(9,5,50),
  (10,6,60),(11,7,40),(12,6,150);

-- 历史提货单+收款(让统计报表开箱即有数据)
INSERT INTO visit (customer_id, product_id, slot_id, staff_id, qty, unit_price,
                   status, amount, member_paid, cash_paid, started_at, finished_at)
VALUES
  (1, 1, 1, 2, 2, 39.90, '已结算', 79.80, 79.80,  0.00, NOW()-INTERVAL 2 DAY, NOW()-INTERVAL 2 DAY),
  (2, 4, 3, 3, 1, 129.00,'已结算', 129.00, 0.00, 129.00, NOW()-INTERVAL 1 DAY, NOW()-INTERVAL 1 DAY),
  (3, 10, 6, 2, 1, 45.00, '已结算', 45.00,  0.00, 45.00, NOW()-INTERVAL 1 DAY, NOW()-INTERVAL 1 DAY);

INSERT INTO payment (visit_id, amount, method, staff_id, paid_at) VALUES
  (1, 79.80,  '会员余额', 2, NOW()-INTERVAL 2 DAY),
  (2, 129.00, '现金',     3, NOW()-INTERVAL 1 DAY),
  (3, 45.00,  '现金',     2, NOW()-INTERVAL 1 DAY);

-- 会员余额扣减与初始库存扣减保持一致
UPDATE customer SET balance = balance - 79.80 WHERE customer_id = 1;
UPDATE stock SET qty = qty - 2 WHERE product_id = 1 AND slot_id = 1;
UPDATE stock SET qty = qty - 1 WHERE product_id = 4 AND slot_id = 3;
UPDATE stock SET qty = qty - 1 WHERE product_id = 10 AND slot_id = 6;

INSERT INTO shift (staff_id, slot_id, work_date, period) VALUES
  (2, 1, CURDATE(), '早班'), (3, 3, CURDATE(), '早班'), (4, 6, CURDATE(), '晚班');
