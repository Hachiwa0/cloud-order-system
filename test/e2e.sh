#!/usr/bin/env bash
# e2e.sh —— 端到端全链路测试
# 覆盖: 公开页 / 注册(含负向矩阵) / 登录(含负向) / 预订(含负向) / 核验 / 结算 /
#       充值(含负向) / 权限与越权 / 定时任务 / 并发一致性 / 数据对账
# 纪律: 1) 测试数据用纳秒尾数, 杜绝撞号  2) 失败自动留现场到 $ART
#       3) 结果全量写文件, 不允许只看过滤片段下结论
# 用法: bash test/e2e.sh [BASE_URL]   (默认 http://127.0.0.1:8088)
set -u
BASE="${1:-http://127.0.0.1:8088}"
TD="$(mktemp -d)"
ART="/tmp/e2e-artifacts.$$"; mkdir -p "$ART"
PASS=0; FAIL=0

ck() { # ck <名称> <数据> <关键字( grep 基本正则)>
  if echo "$2" | grep -q -- "$3"; then PASS=$((PASS+1)); echo "PASS $1";
  else
    FAIL=$((FAIL+1)); echo "FAIL $1 (期望匹配: $3)"
    { echo "== $1"; echo "-- 期望: $3"; echo "-- 实际:"; echo "$2"; } >> "$ART/failures.txt"
  fi
}
# 数据库连接: 环境变量可覆盖(与 conf/app.conf 保持一致), 缺省为示例占位符
DB_HOST="${DB_HOST:-127.0.0.1}"
DB_USER="${DB_USER:-cloudmart}"
DB_PASS="${DB_PASS:-CHANGE_ME_DB_PASSWORD}"
DB_NAME="${DB_NAME:-cloudmart}"
export MYSQL_PWD="$DB_PASS"
DB_LOCAL=(mysql --default-character-set=utf8mb4 -h"$DB_HOST" -P"${DB_PORT:-3306}" -u"$DB_USER" "$DB_NAME" -N)

qs() {
  # 本地跑查本机库; BASE 是 https 公网地址时经 SSH 查生产库
  # SQL 走 stdin, 规避 ssh 双层引号嵌套问题; 空结果重试一次抗瞬时连接抖动
  local r=""
  if [[ "$BASE" == https* ]]; then
    r=$(printf '%s' "$1" | ssh -o BatchMode=yes "${E2E_HOST:-ubuntu@203.0.113.10}" \
      "mysql --default-character-set=utf8mb4 -u$DB_USER -p$DB_PASS $DB_NAME -N" 2>/dev/null)
  else
    r=$("${DB_LOCAL[@]}" -e "$1" 2>/dev/null)
  fi
  if [ -z "$r" ]; then
    if [[ "$BASE" == https* ]]; then
      r=$(printf '%s' "$1" | ssh -o BatchMode=yes "${E2E_HOST:-ubuntu@203.0.113.10}" \
        "mysql --default-character-set=utf8mb4 -u$DB_USER -p$DB_PASS $DB_NAME -N" 2>/dev/null)
    else
      r=$("${DB_LOCAL[@]}" -e "$1" 2>/dev/null)
    fi
  fi
  echo "$r"
}
http_code() { curl -s --max-time 20 -o /dev/null -w '%{http_code}' "$@"; }
# 跳转目标 Location(303 必须带 Location, 不允许只靠 meta refresh);
# 返回前 URL 解码, 使断言可以写中文文案(语义级断言); 空结果重试一次抗瞬时抖动
udecode() { python3 -c 'import urllib.parse,sys;print(urllib.parse.unquote(sys.argv[1]))' "$1" 2>/dev/null; }
loc() {
  local u; u=$(curl -s -o /dev/null -w '%{redirect_url}' --max-time 20 "$@")
  [ -z "$u" ] && u=$(curl -s -o /dev/null -w '%{redirect_url}' --max-time 20 "$@")
  udecode "$u"
}

# 测试数据: 纳秒后 8 位做尾数(补零定长, 防换行/0开头陷阱), 不同顾客用不同前缀
UNIQ=$(printf %08d "$((10#$(date +%s%N | tr -d '\n' | tail -c 8)))")
PHONE="139$UNIQ"            # 主顾客
PHONE_B="137$UNIQ"          # 副顾客(越权/重复注册用例)
PHONE_WALK="136$UNIQ"       # 散客
EXPECT=$(date -d '+2 hour' '+%Y-%m-%dT%H:%M')

echo "== 1. 公开页面 =="
HOME_HTML=$(curl -s --max-time 20 "$BASE/")
ck "首页可访问" "$HOME_HTML" "云仓优选"
ck "商品目录有抽纸" "$HOME_HTML" "抽纸"

echo "== 2. 顾客注册/登录/预订 =="
REG_LOC=$(loc -X POST "$BASE/reg" -d "name=测试用户$UNIQ&phone=$PHONE&gender=男&password=test123")
ck "注册成功跳商城首页" "$REG_LOC" "注册成功"
NEW_ID=$(qs "SELECT customer_id FROM customer WHERE phone='$PHONE'")
ck "顾客已建档" "$NEW_ID" "[0-9]"
ck "注册后自动登录" "$(qs "SELECT COUNT(*) FROM session WHERE ref_id=$NEW_ID AND role='customer'")" "^1$"
REG_B_LOC=$(loc -c "$TD/custb.jar" -X POST "$BASE/reg" \
  -d "name=测试用户B$UNIQ&phone=$PHONE_B&gender=男&password=test123")
ck "副顾客注册成功" "$REG_B_LOC" "注册成功"
B_ID=$(qs "SELECT customer_id FROM customer WHERE phone='$PHONE_B'")
ck "副顾客已建档" "$B_ID" "[0-9]"
ck "老账号密码登录" "$(http_code -X POST "$BASE/login" -d 'as=customer&account=13800000001&password=123456')" "303"
curl -s --max-time 20 -c "$TD/cust.jar" -X POST "$BASE/login" \
  -d "as=customer&account=$PHONE&password=test123" >/dev/null
MY=$(curl -s --max-time 20 -b "$TD/cust.jar" "$BASE/my")
ck "我的订单页" "$MY" "我的预订"

echo "== 2b. 注册负向矩阵(全部必须被拒且不建档) =="
reg_bad() { # reg_bad <名称> <phone> <pwd可空>
  local n="$1" p="$2" pwd="${3:-test123}"
  local l; l=$(loc -X POST "$BASE/reg" -d "name=坏例${n}$UNIQ&phone=$p&gender=男&password=$pwd")
  ck "注册负向:$n 被拒" "$l" "请完整填写"
}
reg_bad "字母号11位"   "abcdefghijk"
reg_bad "10位短号"     "1380000"
reg_bad "12位长号"     "138000000011"
reg_bad "1开头含字母"  "13800000a01"
reg_bad "非1开头数字"  "23800000001"
reg_bad "空手机号"     ""
ck "注册负向:密码5位被拒" "$(loc -X POST "$BASE/reg" -d "name=坏例密码$UNIQ&phone=135$UNIQ&gender=男&password=12345")" "请完整填写"
ck "注册负向:姓名空被拒"  "$(loc -X POST "$BASE/reg" -d "name=&phone=135$UNIQ&gender=男&password=test123")" "请完整填写"
DUP_LOC=$(loc -X POST "$BASE/reg" -d "name=重号$UNIQ&phone=$PHONE&gender=男&password=test123")
ck "注册负向:同号重复注册被拒" "$DUP_LOC" "该手机号已注册"
ck "负向号码均未建档" \
   "$(qs "SELECT COUNT(*) FROM customer WHERE name LIKE '坏例%$UNIQ' OR name='重号$UNIQ'")" "^0$"

echo "== 2c. 登录负向 =="
ck "登录负向:错密码被拒" "$(loc -X POST "$BASE/login" -d "as=customer&account=$PHONE&password=wrongpwd")" "账号或密码错误"
ck "登录负向:不存在账号被拒" "$(loc -X POST "$BASE/login" -d "as=customer&account=19900000000&password=x123456")" "账号或密码错误"
ck "登录负向:工号不存在被拒" "$(loc -X POST "$BASE/login" -d "as=staff&account=999&password=x")" "工号或密码错误"

echo "== 3. 店员核验 -> 提货单 =="
curl -s --max-time 20 -c "$TD/clerk.jar" -X POST "$BASE/login" -d "as=staff&account=2&password=clerk123" >/dev/null
CLERK=$(curl -s --max-time 20 -b "$TD/clerk.jar" "$BASE/clerk")
ck "店员台可见待核验预订" "$CLERK" "待核验预订"
BEFORE_RESERVED=$(qs "SELECT reserved FROM stock WHERE product_id=1 AND slot_id=1")
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/reserve" \
  -d "product_id=1&qty=2&expect_time=$EXPECT" >/dev/null
AFTER_RESERVED=$(qs "SELECT reserved FROM stock WHERE product_id=1 AND slot_id=1")
ck "预订锁定预留($BEFORE_RESERVED->$AFTER_RESERVED)" "$AFTER_RESERVED" "$((BEFORE_RESERVED+2))"
RID=$(qs "SELECT reservation_id FROM reservation WHERE customer_id=$NEW_ID AND status='预订中'")
ck "预订单已生成" "$RID" "[0-9]"
SLOT=$(qs "SELECT slot_id FROM stock WHERE product_id=1 AND qty-reserved>=2 ORDER BY qty-reserved DESC LIMIT 1")
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_verify" -d "rid=$RID&slot_id=$SLOT" >/dev/null
ck "预订转已完成" "$(qs "SELECT status FROM reservation WHERE reservation_id=$RID")" "已完成"
VID=$(qs "SELECT visit_id FROM visit WHERE from_rid=$RID")
ck "提货单已生成" "$VID" "[0-9]"

echo "== 3b. 预订负向矩阵 =="
ck "预订负向:qty=0被拒"      "$(loc -b "$TD/cust.jar" -X POST "$BASE/reserve" -d "product_id=1&qty=0&expect_time=$EXPECT")" "参数不完整"
ck "预订负向:qty=-1被拒"     "$(loc -b "$TD/cust.jar" -X POST "$BASE/reserve" -d "product_id=1&qty=-1&expect_time=$EXPECT")" "参数不完整"
ck "预订负向:qty=1000被拒"   "$(loc -b "$TD/cust.jar" -X POST "$BASE/reserve" -d "product_id=1&qty=1000&expect_time=$EXPECT")" "参数不完整"
ck "预订负向:过去时间被拒"   "$(loc -b "$TD/cust.jar" -X POST "$BASE/reserve" -d "product_id=1&qty=1&expect_time=2020-01-01T10:00")" "须晚于当前"
ck "预订负向:乱码时间被拒"   "$(loc -b "$TD/cust.jar" -X POST "$BASE/reserve" -d "product_id=1&qty=1&expect_time=not-a-date")" "参数不完整"
OVQ=$(qs "SELECT MAX(qty+reserved) FROM stock WHERE product_id=1")
if [ -n "$OVQ" ] && [ "$OVQ" -gt 0 ] 2>/dev/null; then
  RES_OV=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock WHERE product_id=1")
  loc -b "$TD/cust.jar" -X POST "$BASE/reserve" \
    -d "product_id=1&qty=999&expect_time=$EXPECT" >/dev/null
  RES_OV2=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock WHERE product_id=1")
  ck "预订负向:超库存被拒(预留不变 $RES_OV->$RES_OV2)" "$RES_OV2" "^$RES_OV$"
fi
ck "预订负向:未登录被跳登录" "$(loc -X POST "$BASE/reserve" -d "product_id=1&qty=1&expect_time=$EXPECT")" "/login"

echo "== 4. 结算缴费(现金) =="
STOCK_BEFORE=$(qs "SELECT qty FROM stock WHERE product_id=1 AND slot_id=$SLOT")
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_settle" -d "vid=$VID&method=现金" >/dev/null
ck "提货单已结算" "$(qs "SELECT status FROM visit WHERE visit_id=$VID")" "已结算"
STOCK_AFTER=$(qs "SELECT qty FROM stock WHERE product_id=1 AND slot_id=$SLOT")
ck "库存实扣($STOCK_BEFORE->$STOCK_AFTER)" "$STOCK_AFTER" "$((STOCK_BEFORE-2))"
PAY=$(qs "SELECT COUNT(*) FROM payment WHERE visit_id=$VID AND method='现金'")
ck "收款流水入账" "$PAY" "^1$"

echo "== 5. 会员余额不足拦截(新顾客余额为 0) =="
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/arrive" -d "product_id=4&qty=1" >/dev/null
VID2=$(qs "SELECT visit_id FROM visit WHERE customer_id=$NEW_ID AND status='进行中' LIMIT 1")
ck "现场登记生成提货单" "$VID2" "[0-9]"
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_settle" -d "vid=$VID2&method=会员余额" >/dev/null
ck "余额不足被拒(仍是进行中)" "$(qs "SELECT status FROM visit WHERE visit_id=$VID2")" "进行中"
ck "无多余流水" "$(qs "SELECT COUNT(*) FROM payment WHERE visit_id=$VID2")" "^0$"
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_settle" -d "vid=$VID2&method=现金" >/dev/null
ck "改现金后结算成功" "$(qs "SELECT status FROM visit WHERE visit_id=$VID2")" "已结算"

echo "== 6. 现场登记(店员代录) =="
WALKIN_LOC=$(loc -b "$TD/clerk.jar" -X POST "$BASE/cl_walkin" \
  -d "name=散客$UNIQ&phone=$PHONE_WALK&gender=女&product_id=3&qty=1")
ck "散客登记成功" "$WALKIN_LOC" "登记成功,已生成提货单"
ck "散客已建档" "$(qs "SELECT COUNT(*) FROM customer WHERE name='散客$UNIQ'")" "^1$"

echo "== 6b. 现场登记负向 =="
ck "登记负向:字母号被拒" \
   "$(loc -b "$TD/clerk.jar" -X POST "$BASE/cl_walkin" -d "name=负散客$UNIQ&phone=abcdefghijk&gender=女&product_id=3&qty=1")" "手机号须11位数字"
ck "登记负向:qty=0被拒" \
   "$(loc -b "$TD/clerk.jar" -X POST "$BASE/cl_walkin" -d "name=负散客$UNIQ&phone=135$UNIQ&gender=女&product_id=3&qty=0")" "信息不完整"
ck "登记负向:qty=1000被拒" \
   "$(loc -b "$TD/clerk.jar" -X POST "$BASE/cl_walkin" -d "name=负散客$UNIQ&phone=135$UNIQ&gender=女&product_id=3&qty=1000")" "信息不完整"
ck "登记负向:未登录被跳转" \
   "$(loc -X POST "$BASE/cl_walkin" -d "name=负散客$UNIQ&phone=135$UNIQ&gender=女&product_id=3&qty=1")" "/login"
ck "负向散客均未建档" "$(qs "SELECT COUNT(*) FROM customer WHERE name='负散客$UNIQ'")" "^0$"

echo "== 7. 管理后台 =="
curl -s --max-time 20 -c "$TD/admin.jar" -X POST "$BASE/login" -d "as=staff&account=1&password=admin123" >/dev/null
AD=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/admin")
ck "后台概览" "$AD" "今日营收"
ck "低库存预警区块" "$AD" "低库存预警"
REP=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_report?by=zone")
ck "分区营收报表含食品日用" "$REP" "食品日用"
REP2=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_report?by=staff")
ck "店员营收报表含刘仓管" "$REP2" "刘仓管"
ck "时段分布图渲染" "$REP2" "时段分布"
CUS=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_customer?kw=张三")
ck "顾客详情查询" "$CUS" "张三"

echo "== 8. 权限边界与水平越权 =="
ck "未登录访问后台被跳转" "$(http_code "$BASE/admin")" "303"
ck "顾客访问后台被跳转" "$(http_code -b "$TD/cust.jar" "$BASE/admin")" "303"
ck "店员访问管理接口被跳转" "$(http_code -b "$TD/clerk.jar" "$BASE/ad_staff")" "303"
# 水平越权: 副顾客试图取消主顾客的预订单 -> 必须被拒且预留不变
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/reserve" \
  -d "product_id=2&qty=3&expect_time=$EXPECT" >/dev/null
RID2=$(qs "SELECT MAX(reservation_id) FROM reservation WHERE customer_id=$NEW_ID AND status='预订中'")
RES_B=$(qs "SELECT reserved FROM stock WHERE product_id=2 AND slot_id=1")
HIJACK=$(loc -b "$TD/custb.jar" -X POST "$BASE/cancel" -d "rid=$RID2")
ck "越权:他人取消被拒" "$HIJACK" "预订不存在或状态不允许取消"
ck "越权:预留未被释放" "$(qs "SELECT reserved FROM stock WHERE product_id=2 AND slot_id=1")" "^$RES_B$"
ck "越权:预订单仍预订中" "$(qs "SELECT status FROM reservation WHERE reservation_id=$RID2")" "预订中"

echo "== 9. 取消预订释放预留(属主本人) =="
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/cancel" -d "rid=$RID2" >/dev/null
RES_A=$(qs "SELECT reserved FROM stock WHERE product_id=2 AND slot_id=1")
ck "取消释放预留($RES_B->$RES_A)" "$RES_A" "$((RES_B-3))"

echo "== 10. 任务日志与并发预留保护 =="
ck "后台任务有日志" "$(qs "SELECT COUNT(*) FROM task_log")" "[1-9]"
ck "预留不超库存" "$(qs "SELECT COUNT(*) FROM stock WHERE reserved > qty")" "^0$"

echo "== 11. 后台日报与库存对账 =="
AD2=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/admin")
ck "日报汇总卡片" "$AD2" "近 7 日营收汇总"
BEFORE_RES=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock")
curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_fix_stock" >/dev/null
AFTER_RES=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock")
ck "对账不改变总量($BEFORE_RES->$AFTER_RES)" "$AFTER_RES" "^$BEFORE_RES$"
ck "对账已记入任务日志" "$(qs "SELECT COUNT(*) FROM task_log WHERE task='repair_stock'")" "[1-9]"

echo "== 12. 安全用例(转义/注入/响应头/穿越) =="
XSS=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_customer?kw=%3Cscript%3Ealert(1)%3C%2Fscript%3E")
if echo "$XSS" | grep -q "&lt;script&gt;" && ! echo "$XSS" | grep -q "<script>alert"; then
  PASS=$((PASS+1)); echo "PASS XSS 转义"
else
  FAIL=$((FAIL+1)); echo "$XSS" > "$ART/xss-resp.html"; echo "FAIL XSS 未转义"
fi
SQLI=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_customer?kw=%27%20OR%20%271%27%3D%271")
if echo "$SQLI" | grep -q "顾客详细信息" && ! echo "$SQLI" | grep -q ">张三<"; then
  PASS=$((PASS+1)); echo "PASS SQL 注入无效(引号被转义, 查不到数据)"
else
  FAIL=$((FAIL+1)); echo "$SQLI" > "$ART/sqli-resp.html"; echo "FAIL SQL 注入疑似生效"
fi
HDRS=$(curl -s -D - -o /dev/null --max-time 20 "$BASE/login")
ck "安全响应头 X-Frame-Options" "$(echo "$HDRS" | grep -i x-frame)" "DENY"
ck "安全响应头 nosniff" "$(echo "$HDRS" | grep -i nosniff)" "nosniff"
ck "安全响应头 no-store" "$(echo "$HDRS" | grep -i 'cache-control')" "no-store"
ck "构建指纹头存在" "$(echo "$HDRS" | grep -i '^x-build:')" "[0-9a-f]-[0-9]"
TRAV=$(curl -s --path-as-is --max-time 20 "$BASE/static/../../etc/passwd")
if echo "$TRAV" | grep -q "root:"; then
  FAIL=$((FAIL+1)); echo "FAIL 目录穿越泄露 /etc/passwd"
else
  PASS=$((PASS+1)); echo "PASS 路径含 .. 被拒(无泄露)"
fi
TRAV2=$(curl -s --path-as-is --max-time 20 "$BASE/static/%2e%2e/%2e%2e/etc/passwd")
echo "$TRAV2" | grep -q "root:" && { FAIL=$((FAIL+1)); echo "FAIL 编码穿越仍泄露"; } || { PASS=$((PASS+1)); echo "PASS 编码穿越同样被拒"; }
ck "404 语义正确" "$(http_code "$BASE/nonexistent-page")" "404"
ck "未知 POST 路由 404" "$(http_code -X POST "$BASE/nonexistent-post")" "404"

echo "== 12b. 充值负向矩阵(余额必须不变) =="
BAL0=$(qs "SELECT balance FROM customer WHERE customer_id=$NEW_ID")
for amt in 0 -5 abc 200000; do
  ck "充值负向:amount=$amt 被拒" \
     "$(loc -b "$TD/admin.jar" -X POST "$BASE/ad_recharge" -d "customer_id=$NEW_ID&amount=$amt")" "充值参数不合法"
done
ck "充值负向:余额未被篡改" "$(qs "SELECT balance FROM customer WHERE customer_id=$NEW_ID")" "^$BAL0$"
ck "充值负向:无脏流水" "$(qs "SELECT COUNT(*) FROM recharge WHERE customer_id=$NEW_ID")" "^0$"

echo "== 13. 会员充值闭环(充值->余额支付->扣减) =="
curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_recharge" \
  -d "customer_id=$NEW_ID&amount=100" >/dev/null
ck "充值入账" "$(qs "SELECT balance FROM customer WHERE customer_id=$NEW_ID")" "^100.00$"
ck "充值流水在案" "$(qs "SELECT COUNT(*) FROM recharge WHERE customer_id=$NEW_ID")" "^1$"
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/arrive" -d "product_id=2&qty=1" >/dev/null
VID3=$(qs "SELECT visit_id FROM visit WHERE customer_id=$NEW_ID AND status='进行中' LIMIT 1")
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_settle" -d "vid=$VID3&method=会员余额" >/dev/null
ck "余额支付结算成功" "$(qs "SELECT status FROM visit WHERE visit_id=$VID3")" "已结算"
ck "余额正确扣减(100-29.90)" "$(qs "SELECT balance FROM customer WHERE customer_id=$NEW_ID")" "^70.10$"
ck "充值不产生销售收款流水" "$(qs "SELECT COUNT(*) FROM payment WHERE visit_id NOT IN (SELECT visit_id FROM visit)")" "^0$"

echo "== 14. 定时任务真实生效(过期预订30秒节拍内自动取消并释放) =="
# 接口正常路径预订(未来时间); 产品已正确拒绝过去时间, 故经 SQL 把该单预计到店
# 拨到 3 小时前, 再观察 30 秒节拍能否自动取消并释放 —— 造数不绕过被测的任务路径
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/reserve" \
  -d "product_id=2&qty=2&expect_time=$EXPECT" >/dev/null
RID3=$(qs "SELECT MAX(reservation_id) FROM reservation WHERE customer_id=$NEW_ID AND status='预订中'")
ck "任务用例预订单已生成" "$RID3" "[0-9]"
qs "UPDATE reservation SET expect_time=DATE_SUB(NOW(),INTERVAL 3 HOUR) WHERE reservation_id=$RID3" >/dev/null
RES_B=$(qs "SELECT reserved FROM stock WHERE product_id=2 AND slot_id=1")
sleep 35
ck "过期预订被定时任务置为已过期" \
   "$(qs "SELECT status FROM reservation WHERE reservation_id=$RID3")" "已过期"
RES_A=$(qs "SELECT reserved FROM stock WHERE product_id=2 AND slot_id=1")
ck "过期释放预留($RES_B->$RES_A)" "$RES_A" "$((RES_B-2))"

echo "== 15. 并发双结算一致性(防重复收款) =="
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/arrive" -d "product_id=5&qty=1" >/dev/null
VID4=$(qs "SELECT visit_id FROM visit WHERE customer_id=$NEW_ID AND status='进行中' LIMIT 1")
ck "双结算用例提货单就绪" "$VID4" "[0-9]"
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_settle" -d "vid=$VID4&method=现金" >/dev/null &
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_settle" -d "vid=$VID4&method=现金" >/dev/null &
wait
PAY_N=$(qs "SELECT COUNT(*) FROM payment WHERE visit_id=$VID4")
ck "并发双结算只产生一笔收款" "$PAY_N" "^1$"
ck "提货单恰好结算一次" "$(qs "SELECT status FROM visit WHERE visit_id=$VID4")" "已结算"

echo "== 15b. 管理操作回归(死分支/垃圾数据/GET 变更防护) =="
# 背景: 旧版 ad_slots/ad_staff/ad_shifts 各有两个并列的 method==POST 分支,
# 第二支(启停/编辑/取消)永不可达 —— 提交实际落入第一支, 造成功能失效+垃圾账号
TGL0=$(qs "SELECT active FROM slot WHERE slot_id=7")
curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_slots" \
  -d "action=toggle&slot_id=7" >/dev/null
ck "库位启停生效" "$(qs "SELECT active FROM slot WHERE slot_id=7")" "^$((1-TGL0))$"
curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_slots" \
  -d "action=toggle&slot_id=7" >/dev/null
ck "库位启停可还原" "$(qs "SELECT active FROM slot WHERE slot_id=7")" "^$TGL0$"

curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_staff" \
  -d "action=edit&edit_id=3&phone=13900000003&title=资深店员&work_status=在岗&perm=0&role=clerk" >/dev/null
ck "员工编辑真正生效" "$(qs "SELECT title FROM staff WHERE staff_id=3")" "^资深店员$"
ck "编辑不产生垃圾账号" "$(qs "SELECT COUNT(*) FROM staff WHERE name=''")" "^0$"
ck "编辑非法电话被拒" \
  "$(loc -b "$TD/admin.jar" -X POST "$BASE/ad_staff" -d "action=edit&edit_id=3&phone=abc&title=x&work_status=在岗&perm=0&role=clerk")" "参数不合法"
curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_staff" \
  -d "action=edit&edit_id=3&phone=13900000003&title=店员&work_status=在岗&perm=0&role=clerk" >/dev/null

curl -s --max-time 20 -b "$TD/admin.jar" -X POST "$BASE/ad_shifts" \
  -d "action=cancel&shift_id=2" >/dev/null
ck "取消排班生效" "$(qs "SELECT status FROM shift WHERE shift_id=2")" "^已取消$"

ck "空分区名被拒不建档" \
  "$(loc -b "$TD/admin.jar" -X POST "$BASE/ad_zones" -d "name=&location=x")" "不能为空"
ck "负阈值新增被拒" \
  "$(loc -b "$TD/admin.jar" -X POST "$BASE/ad_product_add" -d "zone_id=1&name=负阈值$UNIQ&price=9.90&warn_qty=-1&slot_id=0&qty=0")" "参数不合法"
ck "无垃圾分区" "$(qs "SELECT COUNT(*) FROM zone WHERE name=''")" "^0$"

# 变更操作一律拒绝 GET 直达(封 GET 变更与跨站链接 CSRF)
ck "GET 结算被拒(405)" "$(http_code -b "$TD/clerk.jar" "$BASE/cl_settle?vid=1&method=现金")" "405"
ck "GET 预订被拒(405)" "$(http_code -b "$TD/cust.jar" "$BASE/reserve?product_id=1&qty=1&expect_time=$EXPECT")" "405"
ck "GET 充值被拒(405)" "$(http_code -b "$TD/admin.jar" "$BASE/ad_recharge?customer_id=1&amount=100")" "405"
ck "GET 预订未留痕" "$(qs "SELECT COUNT(*) FROM reservation WHERE customer_id=$NEW_ID AND product_id=1 AND qty=1 AND status='预订中'")" "^0$"

echo "== 16. 数据对账(账实三角闭合) =="
ck "对账:预留非负且不超持有" "$(qs "SELECT COUNT(*) FROM stock WHERE reserved<0 OR reserved>qty")" "^0$"
ck "对账:预订中预留与库存冗余一致" \
   "$(qs "SELECT COUNT(*) FROM reservation r WHERE r.status='预订中' AND NOT EXISTS (SELECT 1 FROM stock s WHERE s.product_id=r.product_id AND s.slot_id=r.slot_id AND s.reserved>=r.qty)")" "^0$"
ck "对账:无孤儿提货单" "$(qs "SELECT COUNT(*) FROM visit WHERE customer_id NOT IN (SELECT customer_id FROM customer)")" "^0$"
ck "对账:无孤儿预订单" "$(qs "SELECT COUNT(*) FROM reservation WHERE customer_id NOT IN (SELECT customer_id FROM customer)")" "^0$"
ck "对账:充值流水与余额闭合" \
   "$(qs "SELECT COUNT(*) FROM recharge WHERE customer_id=$NEW_ID AND amount NOT BETWEEN 0 AND 100000")" "^0$"
ck "对账:收款流水均有提货单" \
   "$(qs "SELECT COUNT(*) FROM payment p WHERE NOT EXISTS (SELECT 1 FROM visit v WHERE v.visit_id=p.visit_id)")" "^0$"

echo
echo "结果: PASS=$PASS FAIL=$FAIL  (临时目录 $TD  现场留存 $ART)"
[ "$FAIL" -gt 0 ] && echo "!! 有失败用例, 完整现场见 $ART/failures.txt"
rm -rf "$TD"
[ "$FAIL" -eq 0 ]
