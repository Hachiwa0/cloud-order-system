# 云仓优选 · 设计原理

> 本文回答"为什么这样设计"而非"怎么用"(用法见 [README](../README.md))。
> 所有论断均对应仓库内实际实现, 关键处标注源码位置, 可逐一核对。
> 配套: ER 图 [er.png](er.png), 测试策略 [testing.md](testing.md), 样式预览 [preview.html](preview.html)。

## 1. 设计目标与约束

| 约束 | 来源 | 对设计的直接影响 |
|---|---|---|
| 纯 C + MySQL, 无框架 | 课程要求"理解系统底层" | 自建 HTTP 解析/渲染/会话, 每一层都短到可通读 |
| 三类角色(顾客/店员/管理员) | 业务需求 | 权限模型收敛为路由表 `role` 字段 + 统一门禁, 不在业务代码里散落判断 |
| "预订锁库存→到店提货→结算" | 业务核心 | 一致性设计围绕 `reserved` 冗余计数展开(见 §5.4) |
| 公网部署(VPS, nginx 反代) | 真实运行 | 协议正确性(状态码语义/Location 头)、安全头、并发上限、构建指纹 |
| 单机小规模(门店量级) | 场景定位 | fork-per-connection 的代价可接受(论证见 §2.2) |

**第一原则: 正确性优先于性能, 可读性优先于通用性。** 所有库存变动走"事务 +
带条件单行 UPDATE + 受影响行数校验"; 所有用户输入走"先校验后入库"; 所有
变更操作走"POST-only 路由"。

## 2. 总体架构

展示层的 HTML 片段放在 `views/`。`make` 用 `views/embed.awk` 将片段转成 C 字符串字面量，`html()` 的格式检查在编译期仍然有效。模板既不执行 SQL，也不需要浏览器加载模板引擎。`Req` 集中保存本次请求的参数、登录身份和输出缓冲；`table()` 统一处理表头、转义、空状态和移动端列标签，只有最后一列的业务操作需要传入回调。

### 2.1 分层与数据流

```
            ┌────────────────────────── 主进程(常驻) ──────────────────────────┐
            │  serve: poll 唤醒 → task_tick(30s 节流，每轮单独建立 DB 连接)       │
            │  accept → 并发上限检查(≥128 回 503) → fork ────────────┐          │
            └──────────────────────────────────────────────────────────┼──────────┘
                                                                    子进程(单请求)
   请求 ──► read_request(解析+431/413门禁) ──► dispatch(路由表)          │
              │                                  │                     │
              │                     身份与角色门禁 ── 方法门禁(post_only 非 POST→405)
              │                                  │                     │
              ▼                                  ▼                     ▼
        serve_static(静态)              biz_customer/clerk/admin 处理器(每子进程
                                           自己的独立 DB 连接)      处理完 _exit
                                          │
                                          ▼
                              stock.c 原子库存操作(事务内)
                                          │
                                          ▼
                              db.c: db_q/db_x/db_id + esc() 转义
                                          │
                                          ▼
                                     MySQL/InnoDB
```

模块职责与协作关系：

| 模块 | 职责 | 依赖 |
|---|---|---|
| `main.c` | 配置加载、路由表(路径×角色×方法×处理函数)、分发门禁 | http/biz/task |
| `http.c` | socket 生命周期、请求解析、响应编码、fork 与回收、并发上限 | db, task |
| `auth.c` | 会话建/查/销, 密码摘要, Cookie 下发 | db, render |
| `render.c` | 请求缓冲、HTML 转义、页面骨架与表格、统一跳转 `go` | http |
| `form.c` | 表单下拉选项渲染；输入校验见 common.c | render, db |
| `biz_customer/clerk` | 三端业务页面与提交 | form, stock, render, db |
| `biz_admin(+goods/hr/ops)` | 后台四模块(概览/商品库存/员工排班/报表顾客) | 同上 |
| `stock.c` | **全局唯一**的选位/预留/释放/建单原子操作 | db |
| `task.c` | 定时任务节拍(过期/预警/汇总/清理) | db, stock |
| `db.c` | 连接管理(按请求或任务轮次建连，失败重试)、SQL 拼装执行、事务、esc 转义 | mysqlclient |

### 2.2 为什么是 fork-per-connection

备选方案对比:

| 方案 | 优点 | 放弃原因 |
|---|---|---|
| 线程池 + epoll | 高并发吞吐 | ① C 手写线程安全极难保证(本项目早期"任务线程 + fork"曾真实死锁: 子进程继承其他线程持有的 malloc 锁, 见 git 9b0febb); ② 共享 DB 连接需加锁, 复杂度指数上升 |
| 单进程 select 循环 | 无 fork 开销 | 任意慢客户端/慢查询都会阻塞全部请求; 隔离性为零 |
| **fork-per-connection** | ① 子进程天然隔离: 崩溃只死一个请求; ② 各自持有独立 DB 连接, **无需任何锁**; ③ 内存泄漏随进程退出归零; ④ 代码量最小, 行为可推理 | 每连接 fork+建连成本(~ms 级), 对门店量级(日订单百级)完全够用 |

配套防线: 子进程 `alarm(15)` 防慢连接占用; 主进程并发上限 128(超限 503)
防连接风暴 fork 炸进程表; SIGCHLD 唤醒主循环，由主循环统一回收子进程和记录异常退出。

### 2.3 请求生命周期(以"结算"为例)

1. `accept` → fork。启动检查和每轮任务结束都先关闭父进程连接，子进程命中业务路由后单独建连；
2. `read_request` 解析(头部 >8KB 回 431, 请求体 ≥16KB 回 413, 均先排空再关闭);
3. 路由表命中 `/cl_settle`: 角色门禁 `staff` + 方法门禁 POST(否则 405);
4. `cl_settle`(biz_clerk.c)：事务内先用 `WHERE status='进行中'` 的条件 UPDATE 锁定并完结提货单 →
   实扣库存和预留 → 按支付方式扣余额 → 从提货单写入收款流水 → COMMIT；
5. 任一步 `affected_rows != 预期` 即整体 ROLLBACK, 用户收到可理解的中文提示;
6. 子进程 `_exit(0)`, SIGCHLD 回收并递减计数。

## 3. 会话与权限设计

**会话存 MySQL 而非内存**(表 `session`): 服务重启不丢登录态; fork 子进程间
天然共享(查库即可), 无需进程间通信。令牌为 32 位十六进制(读
`/dev/urandom`，读取或写会话失败则不发登录 Cookie，见 auth.c `session_start`)。

Cookie 属性链 `HttpOnly + SameSite=Lax + Max-Age=7d(可选 Secure)`:
- HttpOnly: 阻断 XSS 窃取令牌(与后端 HTML 转义形成双保险);
- SameSite=Lax: 限制跨站表单提交携带 Cookie，但不是完整的 CSRF 防护；
- `cookie_secure=1` 配置项供纯 HTTPS 部署追加 Secure。

权限分两道门, 位置固定、规则可枚举:
1. **角色门禁**(main.c `dispatch`): 路由表 `role` 字段 ∈ {公开/顾客/店员或管理员/管理员};
2. **方法门禁**：`post_only` 的专用写入路由非 POST 返回 405。兼有表单和写入的页面只在 `r->post` 时提交。保留原有 `/logout` 链接。

每次加载员工会话核对当前岗位和离职状态。业务处理器无需再重复校验角色；顾客取消预订另按顾客 ID 与单据状态一起校验。

## 4. HTTP 层设计

"极简但语义正确"是本层的验收标准。刻意不做的: chunked 编码、keep-alive、
multipart(nginx 在前置层已消化这些差异, 应用只收标准化请求)。必须做对的:

- **303 + Location 头**(redirect): 曾因只有 meta refresh 而协议损坏、业务测试
  却全绿 —— 契约测试(L1)为此而生, 每个 303 断言 Location 存在且指向正确;
- **真实状态码语义**: 404(未知路由)/405(带 `Allow: POST`)/413(请求体超限)/
  431(头部超限)/503(并发超限)。早期拒绝先 `shutdown(SHUT_WR)` + 排空再关闭,
  否则客户端仍在发送时直接 close 会触发 RST, 把已发出的错误响应一并丢弃
  (现象: 客户端看到"连接被重置"而非 431);
- **每响应带构建指纹 `X-Build`**: Makefile 每次构建生成
  `build/build_id.c`(`<git短hash>-<时间戳>`)编进二进制, 部署脚本比对线上
  指纹与本地指纹, 根治"编译成功但线上跑旧代码";
- HTML 响应统一 `X-Frame-Options: DENY / nosniff / no-store`, 静态资源走
  1h 缓存; 路径解码后出现 `..` 直接 404(目录穿越封死, e2e 含攻防用例)。

## 5. 数据库设计原理

### 5.1 概念模型

实体: 分区 zone 1─N 商品 product / 库位 slot; 顾客 customer; 员工 staff;
库存 stock(= 商品×库位 的数量与预留); 预订 reservation; 提货单 visit;
收款 payment; 充值 recharge; 入库 stock_in; 排班 shift; 会话 session;
任务日志 task_log; 日报 daily_report。ER 图见 [er.png](er.png)。

### 5.2 三类完整性(课程要求逐条落地)

| 类别 | 落地方式 |
|---|---|
| 实体完整性 | 所有表都有主键，除会话令牌和日报日期外采用自增 ID; UNIQUE: 分区名/商品(分区+名+规格)/库位编号/顾客手机号/库存(商品×库位)/排班(人×位×日×班次) |
| 参照完整性 | 业务关联均通过 FOREIGN KEY 表达, 全部 InnoDB 强制; 允许 NULL 的弱关联(visit.slot_id/staff_id/from_rid)表达"可选经手/来源" |
| 用户自定义 | CHECK: price≥0, warn_qty≥0, qty≥0, reserved≥0, **reserved≤qty**, balance≥0, amount>0, 各状态 ENUM |

`reserved ≤ qty` 这条 CHECK 是"不超卖"的最后一道物理保险: 即便应用层出现
逻辑漏洞, 数据库也拒绝把预留写到超过实物。

### 5.3 关键决策: `reserved` 冗余计数

库存表同时存 `qty`(实物)与 `reserved`(活动占用: 预订中+提货进行中)。
**为什么不实时 SUM 单据?** 预订/取消/核验/结算高频发生, 每次读库存都聚合
两张单据表代价高且要加锁; 单行冗余计数让"可用量 = qty - reserved"成为
O(1) 读取, 代价是**必须保证冗余与单据一致** —— 由三件事共同保证:

1. 一切变动走 §5.4 的原子模式;
2. `ad_fix_stock` 对账工具: 一条 UPDATE 按"进行中提货单+预订中预订"的
   按库位合计**重算全部 reserved**, 异常中断后一键自愈(也写入 task_log 审计);
3. e2e 第 16 段检查单据和流水；隔离回归另按商品和库位逐行断言冗余预留等于活动单据之和。

### 5.4 原子变更模式(不超卖的核心)

**不变式**: 任何时刻, 单库位的 `reserved ≤ qty`, 且全局
`SUM(reserved) == 进行中单据占用合计`。

所有库存变动统一为一条模式:

```sql
BEGIN;
UPDATE stock SET reserved = reserved + :n
 WHERE stock_id = :sid AND qty - reserved >= :n;   -- 条件单行 UPDATE
-- mysql_affected_rows() != 1 ?  ROLLBACK          -- 竞争失败即整体回滚
... (插入单据 / 变更状态 ...)
COMMIT;
```

为什么这样就足够:

- **条件写在 UPDATE 的 WHERE 里**, 判定与写入是数据库内**同一个原子动作**,
  不存在"先读后写"的检查窗口;
- **InnoDB 行锁**保证并发的事务在同一行上串行化, 第二个事务的条件 UPDATE
  基于前一笔提交后的值判断，剩余量不足时受影响行数为 0 并回滚；
- 选位 `reserve_slot` 用 `SELECT ... FOR UPDATE` 行锁先锁定候选库位
  (stock.c), 防止两个并发请求选中同一份"最后一格"可用量;
- 按可用量降序选位(`ORDER BY qty-reserved DESC`), 让并发请求自然分散到
  不同库位, 减少行锁冲突(压测 20 路并发 0 超卖, 成功数恰为 min(N, 可用量))。

结算实扣同理: `UPDATE stock SET qty=qty-n, reserved=reserved-n WHERE ...
AND qty>=n AND reserved>=n`, 与扣余额的条件 UPDATE(`balance >= amount`)、
收款流水插入同事务 —— **余额不足则连库存都不动**, 用户不会看到"货扣了钱没扣"。

### 5.5 流水与快照

- `unit_price` 是**成交时点的价格快照**(visit 建单时从 product 复制),
  之后商品改价不影响历史单据 —— 报表口径因此稳定;
- 收入分两条流水: `payment`(销售收款)与 `recharge`(充值入账),
  充值不计营收, 报表页与营收统计口径天然正确;
- `daily_report` 由定时任务幂等写入(`ON DUPLICATE KEY UPDATE`), 服务重启
  即补齐昨日汇总("启动即汇总"), 不依赖系统恰好在午夜活着。

### 5.6 索引策略(查询驱动)

高频查询路径逐一对应二级索引(建表即建, 存量库用 `db/indexes.sql` 幂等升级):

| 查询路径(调用方) | 索引 |
|---|---|
| 我的订单/我的提货单(顾客端) | reservation(customer_id), visit(customer_id) |
| 店员台待核验列表 / 过期扫描 | reservation(status, expect_time) |
| 待结算列表 / 超时关单扫描 | visit(status, started_at) |
| 核验回查来源预订 | visit(from_rid) |
| 报表区间聚合 / 日报 | payment(paid_at) |
| 入库轨迹 | stock_in(product_id) |
| 会话过期清理 | session(expires_at) |
| 任务日志审计 | task_log(created_at) |
| 充值流水核对 | recharge(customer_id) |

## 6. 安全设计(纵深防御)

威胁 → 防线(每层独立生效, 单点失效不致全局失守):

| 威胁 | 防线 |
|---|---|
| SQL 注入 | ① 约定: 用户输入进 SQL 前必经 `esc()`(轮转缓冲); ② 数字参数一律 `number/money` 强转, 不拼接原文; ③ e2e 注入攻防用例(引号被转义后查不到数据) |
| XSS | 输出侧统一 `h()` 转义(render.c, 五字符全覆盖); Cookie HttpOnly; 响应头 nosniff/XFO; e2e 转义用例 |
| 目录穿越 | 路径**解码后**检查 `..`(编码绕过无效) → 404; 攻防用例含 `%2e%2e` 变体 |
| CSRF(跨站) | 专用写入路由 POST-only(405) + Cookie SameSite=Lax；未实现独立 CSRF 令牌 |
| 会话劫持 | 令牌 128bit 随机; 7 天过期; 服务端可销毁(退出/过期清理); 可选 Secure |
| 慢连接/连接风暴 | 每子进程 alarm(15); 主进程并发上限 128(超限 503) |
| 登录暴力破解 | 目前仅工号纯数字校验 + 明确错误文案; **已知边界**, 见 §9 |
| 部署旧二进制 | X-Build 指纹比对, 不一致即部署失败 |

诚实声明: 未用 prepared statement(printf-SQL + esc 的取舍见 §9),
密码为无盐 SHA-256(课程可接受, 生产应换 bcrypt/argon2 并加登录限速)。

## 7. 定时任务设计

**为什么没有线程**: fork 会复制"其他线程持有的锁"(malloc 锁、mysql 内部锁),
子进程一旦触碰即永久死锁 —— 本项目早期版本真实发生过(git 9b0febb 修复)。
主循环通过 `poll` 最多等待一秒，有请求或子进程退出时提前唤醒。`task_tick` 每 30 秒执行一轮，处理完就关闭其数据库连接，避免在 `fork` 后复用同一条连接。

任务全部幂等或条件化: 过期预订/超时关单按状态条件 UPDATE(重复执行无副作用);
日报 ON DUPLICATE KEY 覆盖; 清理按时间谓词删除。每次动作写 `task_log`
供后台审计页(`/ad_tasks`)查验 —— 定时任务"是否真的在跑"本身也是被测对象
(e2e 第 14 段: 造一条过期预订, 35 秒内观察自动取消并释放预留)。

## 8. 测试设计(五层防线)

| 层 | 断言对象 | 防住的历史缺陷 |
|---|---|---|
| L1 协议契约 | 状态码/Location/Cookie 属性/X-Build/431/413/405 | redirect 缺 Location 头(被 meta refresh 掩盖数月) |
| L2 业务+负向矩阵 | 每字段 空/格式错/边界/重复/水平越权; **死分支回归段** | 三个 method==POST 并列死分支; GET 变更 CSRF 面 |
| L3 并发 | 抢购确定性(成功数==min(N,可用)), 双结算唯一 | 超卖/重复收款 |
| L4 数据对账 | 预留冗余==单据合计、无孤儿单、流水闭合、无垃圾建档 | 静默数据腐化 |
| L5 部署 | 线上 X-Build == 本地指纹 | 线上跑旧二进制 |

纪律条款(见 [testing.md](testing.md)): 纳秒尾数防撞号、失败必留现场归因、
凭据环境变量化(曾因硬编码占位密码致 40 项断言静默失败半盲运行)、
`grep --` 防模式误当选项。**测试自身也被当作被测对象** —— 这是本项目
最重要的工程习惯。

## 9. 关键权衡与已知限制

| 决策 | 得 | 失 | 何时该换 |
|---|---|---|---|
| fork-per-connection | 隔离/无锁/可推理 | 每请求进程+DB连接成本 | 并发 > 数百持续连接时换 epoll+池 |
| printf-SQL + esc | 可读、零依赖、直观 | 正确性依赖纪律(忘 esc 即注入) | 团队协作/复杂查询时换 prepared statement |
| 会话存 MySQL | 重启保持、跨进程共享 | 每请求一次会话查询 | QPS 高时换内存 + 共享失效广播 |
| reserved 冗余计数 | O(1) 可用量、条件单行 UPDATE | 需对账自愈机制 | 已由 fix_stock+对账断言闭环, 无需换 |
| 无盐 SHA-256 | 课程可讲解、SQL 侧比较 | 固定前缀、无独立盐 | 生产化第一优先级改 bcrypt/argon2 |
| 登录无限速 | 简单 | 公网可暴力试 | nginx limit_req 即可, 应用不必改 |

演进路线(按优先级): ① 密码加盐哈希 + 登录限速; ② prepared statement 化
db 层; ③ 报表扩展库存周转率/预订履约率; ④ APK 壳升级 targetSdk。

---
*本文随代码演进, 每条论断的源码锚点: 路由门禁 main.c 的 routes 和 dispatch, 原子库存
stock.c, 对账 biz_admin_goods.c(ad_fix_stock), 早期拒绝 http.c
(read_request/handle), 定时节拍 task.c, 索引 db/schema.sql。*
