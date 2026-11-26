# 云仓优选 · 电商库存管理系统

C 语言核心 + MySQL 的电商库存管理系统（数据库课程大作业，业务流程对标
"社区医院门诊管理系统"：预约挂号→登记就诊→缴费结算 映射为
**在线预订→到店提货登记→前台结算**，诊室/医生排班 映射为 **库位/员工排班**）。

- 公网部署：https://inventory.example.com/system/（VPS 上 systemd 常驻）
- 手机端：`apk/out/cloudmart.apk`（WebView 壳，下载地址 https://inventory.example.com/system/cloudmart.apk）
| 充值入账/余额扣减各成流水（recharge / payment），充值不计营收 |
|   由报表页销售排行与营收统计分开体现 |

- 数据库设计：ER 图见 [docs/er.png](docs/er.png)（源文件 docs/er.dot，`dot -Tpng` 重新生成）
- 代码量：约 2700 行 C + 300 行 SQL，模块化、无框架、人工可复现

![ER图](docs/er.png)

## 1. 角色与功能对照

| 参考系统(医院) | 本系统(电商) | 入口 |
|---|---|---|
| 患者网上预约(姓名/科室/电话/预计到达) | 顾客在线预订商品(数量/预计到店时间), 自动锁定预留库存 | `/` 商品目录 |
| 预约患者到院核验并分配诊室 | 店员核验预订 → 分配库位 → 转入提货单, 预订标记"已完成" | `/clerk` |
| 现场就诊登记(性别/身份证/诊室号) | 顾客自助 `/arrive` 或店员代录现场登记, 自动建档+选库位 | `/arrive` `/clerk` |
| 缴费结算离院, 记录医保/自费金额 | 前台结算: 会员余额/现金, 记收款流水与两种支付拆分 | `/clerk` |
| 诊室与医生排班增改 | 分区/库位管理 + 员工排班(库位×日期×班次) | `/ad_slots` `/ad_shifts` |
| 账单查询(按日期/科室/医生统计) | 营收报表(按日期/分区/店员) + 后台概览卡片 | `/ad_report` |
| 患者详细信息查询(多条件) | 顾客详情查询(姓名/电话/身份证/库位号) | `/ad_customer` |
| 员工信息查询与修改 | 员工管理(工号/岗位/分区/职级/状态/排班权限/重置密码) | `/ad_staff` |
| —(医院无此概念, 库存系统的核心) | 商品/库存/入库管理, 低库存预警, 会员充值, 销售排行 | `/ad_products` `/ad_customer` `/ad_report` |

## 2. 目录结构

```
inventory-system/
├── db/schema.sql        # 建库建表 + 概念模型/关系模式注释 + 种子数据
├── src/
│   ├── common.[ch]      # 配置结构 AppCfg + 数字解析工具
│   ├── db.[ch]          # MySQL 访问层(惰性连接/esc 转义/事务)
│   ├── http.[ch]        # 极简 HTTP 服务(fork 每连接, GET/POST/Cookie)
│   ├── render.[ch]      # SB 字符串拼接 + HTML 转义 + 页面布局
│   ├── auth.[ch]        # 登录会话(MySQL 会话表 + HttpOnly Cookie)
│   ├── stock.c          # 库存原子操作(选位/预留/释放/建提货单), 全局共用
│   ├── biz_customer.c   # 顾客端: 目录/注册/登录/预订/取消/到店登记/我的订单
│   ├── biz_clerk.c      # 店员台: 核验转单/结算收款/现场登记/顾客速查
│   ├── biz_admin.c      # 后台: 商品/入库/分区/库位/员工/排班/报表/查询/日志
│   ├── task.[ch]        # 定时任务线程(过期预订/超时关单/低库存/日汇总)
│   └── main.c           # 配置加载 + 路由表 + 分发
├── web/style.css        # 唯一静态资源
├── test/e2e.sh          # 30 项端到端冒烟测试
├── conf/app.conf.example# 配置样例(port/db/base/web_root)
├── deploy/              # systemd 单元 + 一键部署脚本
└── apk/                 # WebView 壳(手写 smali, aapt2+smali+jarsigner 打包)
```

## 3. 本地复现(5 步)

依赖：`gcc make mariadb-server default-libmysqlclient-dev`(Debian/Kali) 或
`mysql-server libmysqlclient-dev`(Ubuntu)，客户端库需提供 `mysql_config`。

```bash
# ① 建库导数据(注意 --default-character-set, 否则中文双重编码)
sudo systemctl start mariadb
sudo mysql < db/schema.sql
sudo mysql -e "CREATE USER IF NOT EXISTS 'cloudmart'@'localhost' IDENTIFIED BY 'CHANGE_ME_DB_PASSWORD'; \
               CREATE USER IF NOT EXISTS 'cloudmart'@'127.0.0.1' IDENTIFIED BY 'CHANGE_ME_DB_PASSWORD'; \
               GRANT ALL ON cloudmart.* TO 'cloudmart'@'localhost'; \
               GRANT ALL ON cloudmart.* TO 'cloudmart'@'127.0.0.1'; FLUSH PRIVILEGES;"

# ② 配置(本地 base 留空)
cp conf/app.conf.example conf/app.conf

# ③ 构建(-Wall -Wextra 零警告)
make

# ④ 运行(默认 8088)
./bin/inventory

# ⑤ 端到端测试(51 项断言, 含定时任务实战/目录穿越攻防/并发双结算) + 全路由巡检(26 项) + 并发超卖攻防(20 路抢购)
bash test/e2e.sh
bash test/pages.sh
bash test/concurrency.sh
```

演示账号（种子数据里已建）：

| 角色 | 账号 | 密码 |
|---|---|---|
| 顾客 | 身份证 `110101199001011234` 或手机号 `13800000001` | `123456` |
| 店员 | 工号 `2` | `clerk123` |
| 管理员 | 工号 `1` | `admin123` |

密码存库格式：`SHA2(CONCAT('cm:', 明文), 256)`，登录比较在 SQL 侧完成。

## 4. 部署到 inventory.example.com/system

前提：VPS(ubuntu@203.0.113.10) 可 SSH 免密，已装 mariadb-server 与
default-libmysqlclient-dev，数据库已按第 3 节步骤导入（字符集参数必带）。

```bash
# VPS 上的 conf/app.conf 需要 base=/system
rsync 同步代码(见 deploy/deploy.sh) → make → systemd 常驻
bash deploy/deploy.sh          # 同步+构建+起服务+健康检查
```

nginx 关键片段（已配置在 `/etc/nginx/sites-enabled/inventory.example.com` 443 块内）：

```nginx
location = /system { return 301 /system/; }
location /system/ {
    proxy_pass http://127.0.0.1:8088/;     # 去前缀, 应用内用 base=/system 生成链接
    proxy_set_header Host $host;
    proxy_set_header X-Real-IP $remote_addr;
    proxy_set_header X-Forwarded-Proto $scheme;
}
```

服务管理：`sudo systemctl restart inventory`；日志：`journalctl -u inventory -f`。
数据库每日 03:30 自动备份到 `~/backups/`（保留 7 份，`deploy/backup.timer`）。
对生产环境跑完整测试：`bash test/e2e.sh https://inventory.example.com/system`（37 项，
结果查库走 SSH）。

## 5. 定时任务（task.c，30 秒一轮）

| 任务 | 周期 | 行为 |
|---|---|---|
| expire_reservations | 每轮 | 预计到店超 2 小时仍"预订中"→ 自动"已过期"并释放预留 |
| cancel_stale_visits | 每轮 | 挂起超 24 小时的提货单 → "已取消"并释放预留 |
| low_stock_check | 每分钟 | 可用量 ≤ 阈值的商品写入 task_log 预警 |
| cleanup | 每 10 分钟 | 清过期会话与 7 天前任务日志 |
| daily_rollup | 每 24 分钟兜底 | 前一日营收汇总进 daily_report（幂等覆盖） |

所有动作写 `task_log`，后台"任务日志"页可审计（`/ad_tasks`）。
另设"库存对账"按钮（`/ad_fix_stock`）：按当前单据重算全部 `reserved`，
用于异常中断后的孤儿预留修复。每个 HTTP 请求会输出 `[req] 方法 路径 <- 来源IP` 访问日志。

## 6. 数据一致性设计（不超卖的关键）

- 所有库存变动 = 事务内"带条件的单行 UPDATE"，`affected_rows != 1` 即回滚：
  预留 `... SET reserved=reserved+n WHERE qty-reserved>=n`
  实扣 `... SET qty=qty-n, reserved=reserved-n WHERE qty>=n AND reserved>=n`
- 选库位 `SELECT ... FOR UPDATE` 行锁，防止并发选到同一份可用量
- 会员余额支付：`UPDATE ... SET balance=balance-amount WHERE balance>=amount`，
  不满足则整个结算事务回滚（测试用例 5 覆盖）
- 库存表 CHECK `reserved <= qty`；金额/数量全部非负 CHECK

## 7. APK

WebView 壳加载 https://inventory.example.com/system/，业务全在服务端，本地只有：

```smali
onCreate: WebView + JS/DOM storage 开关 + loadUrl(首页)
onBackPressed: canGoBack 则 goBack
```

打包（无需 Gradle/Android Studio，全用系统包）：

```bash
bash apk/build_apk.sh     # aapt2 + smali + jarsigner, 产物 apk/out/cloudmart.apk
```

targetSdk 28 + v1 签名（jarsigner），可直接侧载安装。已部署到
https://inventory.example.com/system/cloudmart.apk。

## 8. 故障排查

| 现象 | 原因 | 处理 |
|---|---|---|
| 本地 e2e 偶发批量 FAIL(不同用例) | WSL2 回环在大量短连接风暴下的网络抖动(应用层已带连接重试+超时) | 重跑即可; 生产真内核环境稳定, 以 `bash test/e2e.sh https://inventory.example.com/system` 为权威 |
| 数据库重启后任务线程不再写日志 | 旧版本无重连逻辑 | 现版本已带 ping+RECONNECT+读写超时, 30 秒内自愈 |
| 中文入库变 ???? | 导入时客户端字符集不是 utf8mb4 | 导入必须带 `--default-character-set=utf8mb4` |
| systemd 显示 exit-code 失败 | 旧版本 SIGTERM 处理器把信号号当退出码 | 已修复, `systemctl show inventory -p Result` 应为 success |

## 9. 已知边界与后续改进

- 课程作业级安全：密码无盐 SHA-256、无 CSRF token、无 HTTPS cookie 标志位
  (部署侧由 nginx TLS 兜底)；生产应换 bcrypt/argon2 + SameSite cookie
- http.c 单字节找头边界是刻意的简单实现，高并发场景应换 epoll + 池
- 报表仅覆盖营收维度，可扩展库存周转率、预订履约率
