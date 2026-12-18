# 云仓优选 · 电商库存管理系统

"云仓优选" 是一个面向零售门店的电商库存管理系统：顾客在线预订锁定库存，
到店提货，前台核验与结算；后台管理商品、库存、库位、员工排班与营收分析。
C 语言核心 + MySQL，模块化、无框架、人工可复现。

- 公网部署：https://inventory.example.com/system/（VPS 上 systemd 常驻）
- 手机端：`apk/out/cloudmart.apk`（WebView 壳，下载地址 https://inventory.example.com/system/cloudmart.apk）
| 充值入账/余额扣减各成流水（recharge / payment），充值不计营收 |
|   由报表页销售排行与营收统计分开体现 |

- 数据库设计：ER 图见 [docs/er.png](docs/er.png)（源文件 docs/er.dot，`dot -Tpng` 重新生成）；存量库升级索引执行 `db/indexes.sql`（幂等）
- 设计原理：**[docs/design.md](docs/design.md)** —— 架构/一致性/安全/测试的设计论证（为什么这样设计）
- 前端样式：浏览器直接打开 [docs/preview.html](docs/preview.html) 可离线预览全部组件效果（亮/暗色自适应）
- 代码量：约 2900 行 C + 330 行 SQL，模块化、无框架、人工可复现
- 测试：e2e 112 项 + 协议契约 25 项 + 全路由巡检 26 项 + 并发超卖攻防，全绿（见第 3 节）

![ER图](docs/er.png)

**前端界面**（样式 v2：设计令牌 + 暗色自适应，浏览器打开
[docs/preview.html](docs/preview.html) 可交互预览全部组件）：

![首页](docs/screenshot-home.png)

![后台](docs/screenshot-admin.png)

**测试策略**（五层防线与测试纪律）：[docs/testing.md](docs/testing.md)

## 1. 业务流程与功能

**顾客流程**：商品目录下单预订（锁定预留库存）→ 到店登记提货（自动分配库位）→
前台核验结算（会员余额/现金）→ 离店。

**店员工作台**：待核验预订分配库位转提货单、进行中提货单收款结算、
帮顾客现场代录登记、顾客动态速查。

**管理后台**：商品/库存/入库、分区/库位、员工/排班管理、
营收报表（按日期/分区/店员/时段分布）+ 销售排行、顾客详情与会员充值、
低库存预警、库存对账、定时任务审计。

会员充值与余额扣减分别记录在 recharge / payment 两张流水表，
充值不计入销售营收，由报表分开体现。

## 2. 目录结构

```
inventory-system/
├── db/schema.sql        # 建库建表+二级索引 + 概念模型注释 + 种子数据
├── db/indexes.sql       # 存量库索引升级(幂等, 可重复执行)
├── src/
│   ├── common.[ch]      # 配置结构 AppCfg + 数字解析工具
│   ├── db.[ch]          # MySQL 访问层(惰性连接/esc 转义/事务/错误带errno)
│   ├── http.[ch]        # 极简 HTTP 服务(fork 每连接, 431/413/405/503 语义)
│   ├── render.[ch]      # SB 字符串拼接(printf格式属性) + HTML 转义 + 页面布局
│   ├── form.[ch]        # 表单下拉渲染 + 输入校验(手机号/时段/日期)共享工具
│   ├── auth.[ch]        # 登录会话(MySQL 会话表 + HttpOnly Cookie)
│   ├── stock.c          # 库存原子操作(选位/预留/释放/建提货单), 全局共用
│   ├── biz_customer.c   # 顾客端: 目录/注册/登录/预订/取消/到店登记/我的订单
│   ├── biz_clerk.c      # 店员台: 核验转单/结算收款/现场登记/顾客速查
│   ├── biz_admin.c      # 后台概览 + 后台模块共享部件(子导航/统计卡片)
│   ├── biz_admin_goods.c# 后台: 商品/入库/分区/库位/库存对账
│   ├── biz_admin_hr.c   # 后台: 员工/排班
│   ├── biz_admin_ops.c  # 后台: 报表/顾客查询/充值/任务日志
│   ├── task.[ch]        # 定时任务(过期预订/超时关单/低库存/日汇总)
│   └── main.c           # 配置加载 + 路由表(角色+方法门禁) + 分发
├── web/style.css        # 唯一静态资源
├── test/                # e2e 112项 / 协议契约 25项 / 路由巡检 26项 / 并发攻防
├── conf/app.conf.example# 配置样例(port/db_port/db/base/web_root/cookie_secure)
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

# ⑤ 端到端测试(112 项断言, 含死分支回归/GET变更防护/定时任务实战/目录穿越攻防)
#    测试直连数据库的凭据用环境变量传入(与 conf/app.conf 一致):
DB_PASS=你的库密码 bash test/e2e.sh
DB_PASS=你的库密码 bash test/http_contract.sh
bash test/pages.sh
DB_PASS=你的库密码 bash test/concurrency.sh
```

> 测试脚本读取 `DB_HOST/DB_PORT/DB_USER/DB_PASS/DB_NAME` 环境变量(缺省
> 127.0.0.1/cloudmart/占位密码), 与 `conf/app.conf` 保持一致即可。

演示账号（种子数据里已建）：

| 角色 | 账号 | 密码 |
|---|---|---|
| 顾客 | 手机号 `13800000001` | `123456` |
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
存量库升级索引（幂等，可重复执行）：`mysql ... < db/indexes.sql`。
对生产环境跑完整测试：`bash test/e2e.sh https://inventory.example.com/system`（112 项，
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
| 高压并发时偶报 `SQL错误(5027)`(列数超限) | MariaDB Connector/C 在 WSL2 连接风暴下的瞬时状态错乱, 内核 ListenDrops 为 0, 重启环境后复现消失; 新旧二进制表现一致 | 环境噪声; db 层已带错误码留痕(`[db pid=..] SQL错误(5027)`)便于归因, 生产内核未出现 |
| 数据库重启后任务线程不再写日志 | 旧版本无重连逻辑 | 现版本已带 ping+RECONNECT+读写超时, 30 秒内自愈 |
| 中文入库变 ???? | 导入时客户端字符集不是 utf8mb4 | 导入必须带 `--default-character-set=utf8mb4` |
| systemd 显示 exit-code 失败 | 旧版本 SIGTERM 处理器把信号号当退出码 | 已修复, `systemctl show inventory -p Result` 应为 success |

## 9. 已知边界与后续改进

- 当前实现的安全边界：密码无盐 SHA-256、无 CSRF token
  (但所有变更路由已强制 POST-only + Cookie SameSite=Lax 双保险，跨站
  链接无法再触发 GET 变更)；生产化应换 bcrypt/argon2
- http.c 单字节找头边界是刻意的简单实现，高并发场景应换 epoll + 池
  (现已有并发子进程上限 128, 超限回 503 防连接风暴打爆进程表)
- 报表仅覆盖营收维度，可扩展库存周转率、预订履约率
- 登录无失败限速，公网部署可在 nginx 层加 limit_req

## 10. 重构记录(2026-12)

本轮"评估→重构"修复的问题，均有回归用例锁定：

| 类别 | 问题 | 修复 |
|---|---|---|
| 功能缺陷 | ad_slots/ad_staff/ad_shifts 各有第二个同为 `method==POST` 的死分支：库位启停失效、员工编辑落入新增分支生成空名默认密码垃圾账号、取消排班永远"参数不完整" | 表单加隐藏域 `action=`, 处理器按 action 分发；e2e 第 15b 段回归 |
| 功能缺陷 | 商品表行 9 个占位符只给 8 个实参：可用列显示阈值、阈值列显示未定义值 | 修正实参；sb_addf 挂 `__attribute__((format(printf,2,3)))`, 此类错位编译期即报 |
| 安全 | 所有变更操作(结算/预订/取消/充值/入库/对账)可被 GET 直达触发, 构成跨站链接 CSRF 面 | 路由表增加方法门禁('P' 路由非 POST 一律 405+Allow 头) |
| 安全/健壮性 | esc() 输入超 2048 字节会溢出静态池(当前上游恰好被 KV 截断掩盖) | 输入先行截断 + 池尾双保险 |
| 协议语义 | 头部/请求体超限静默断链; resp_err 状态短语恒为 Error | 431/413/405/503 真实语义; 早期拒绝先排空再关闭(避免 RST 吞掉错误响应) |
| 健壮性 | 无并发子进程上限(连接风暴可 fork 炸进程表); 子进程异常退出无留痕 | SIGCHLD 回收器计数+上限 128(超限 503); 异常退出记日志 |
| 数据质量 | 空分区名建档、负 warn_qty 撞 CHECK 报"可能重名"、工号带尾随字母可登录 | 输入校验收敛到 form.c; 登录工号严格数字 |
| 可观测性 | DB 错误与密码错误同文案, 掩盖基础设施故障 | 登录区分"系统繁忙"; db 错误带 errno 与 pid |
| 数据库 | 高频查询(我的订单/店员台/报表/会话清理)全表扫描 | schema.sql 与 db/indexes.sql(存量库幂等升级)补 10 个二级索引 |
| 测试基建 | e2e/concurrency 硬编码脱敏占位密码→本地直连断言全数静默失败(半盲状态); ck 用 grep 未加 `--` 导致 `-3` 类模式报用法错误; pages.sh 仍用旧身份证账号登录且期望旧版 404-as-200 | DB 凭据走环境变量; grep 全部 `--`; pages.sh 对齐手机号登录与 404 真实语义; 新增 15b 回归段与 405/431/413 契约用例 |
| 结构 | biz_admin.c 777 行单文件; goto_msg 三处复制; 下拉渲染寄生在 biz_customer | 拆为 admin/goods/hr/ops 四模块 + form.c 共享表单工具; goto_msg 收敛到 render 层 |
