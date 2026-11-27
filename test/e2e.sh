#!/usr/bin/env bash
# e2e.sh —— 端到端冒烟测试: 预订 -> 核验 -> 提货 -> 缴费 -> 统计
# 用法: bash test/e2e.sh [BASE_URL]   (默认 http://127.0.0.1:8088)
# 断言通过输出 PASS, 失败输出 FAIL 并在结尾汇总退出码。
set -u
BASE="${1:-http://127.0.0.1:8088}"
TD="$(mktemp -d)"
PASS=0; FAIL=0

ck() { # ck <名称> <数据> <关键字>
  if echo "$2" | grep -q "$3"; then PASS=$((PASS+1)); echo "PASS $1";
  else FAIL=$((FAIL+1)); echo "FAIL $1 (未找到: $3)"; fi
}
qs() {
  # 本地跑查本机库; BASE 是 https 公网地址时经 SSH 查生产库
  # SQL 走 stdin, 规避 ssh 双层引号嵌套问题
  if [[ "$BASE" == https* ]]; then
    printf '%s' "$1" | ssh -o BatchMode=yes "${E2E_HOST:-ubuntu@203.0.113.10}" \
      "mysql --default-character-set=utf8mb4 -ucloudmart -pCHANGE_ME_DB_PASSWORD cloudmart -N" 2>/dev/null
  else
    mysql --default-character-set=utf8mb4 -ucloudmart -pCHANGE_ME_DB_PASSWORD -h127.0.0.1 cloudmart -N -e "$1" 2>/dev/null
  fi
}
http_code() { curl -s --max-time 20 -o /dev/null -w '%{http_code}' "$@"; }

echo "== 1. 公开页面 =="
HOME_HTML=$(curl -s "$BASE/")
ck "首页可访问" "$HOME_HTML" "云仓优选"
ck "商品目录有抽纸" "$HOME_HTML" "抽纸"

echo "== 2. 顾客注册/登录/预订 =="
RAND=$RANDOM
PHONE="135$(printf %08d $((RAND % 100000000)))"          # 测试顾客手机号
PHONE="139$(printf %08d $((RAND % 100000000)))"
REG=$(curl -s --max-time 20 -c "$TD/cust.jar" -X POST "$BASE/reg" \
  -d "name=测试用户$RAND&phone=$PHONE&gender=男&password=test123")
PHONE2="137$(printf %08d $((RAND % 100000000)))"          # 第二个号测注册成功跳转
REG_LOC=$(curl -s -o /dev/null -w '%{redirect_url}' --max-time 20 \
  -X POST "$BASE/reg" -d "name=测试用户B$RAND&phone=$PHONE2&gender=男&password=test123")
ck "注册成功跳商城首页" "$REG_LOC" "/\?msg="
NEW_ID=$(qs "SELECT customer_id FROM customer WHERE phone='$PHONE'")
ck "顾客已建档" "$NEW_ID" "[0-9]"
ck "注册后自动登录" "$(qs "SELECT COUNT(*) FROM session WHERE ref_id=$NEW_ID AND role='customer'")" "^1$"
BADPHONE=$(curl -s -o /dev/null -w '%{redirect_url}' --max-time 20 -X POST "$BASE/reg" \
  -d "name=坏号&phone=abcdefghijk&gender=男&password=test123")
ck "字母号被拒(须11位数字)" "$BADPHONE" "msg="
SHORTPHONE=$(curl -s -o /dev/null -w '%{redirect_url}' --max-time 20 -X POST "$BASE/reg" \
  -d "name=短号&phone=1380000&gender=男&password=test123")
ck "短号被拒(须11位)" "$SHORTPHONE" "msg="
ck "拒绝号未建档" "$(qs "SELECT COUNT(*) FROM customer WHERE name IN ('坏号','短号')")" "^0$"
ck "老账号密码登录" "$(http_code -X POST "$BASE/login" -d 'as=customer&account=13800000001&password=123456')" "303"
MY=$(curl -s --max-time 20 -b "$TD/cust.jar" "$BASE/my")
ck "我的订单页" "$MY" "我的预订"

EXPECT=$(date -d '+2 hour' '+%Y-%m-%dT%H:%M')
BEFORE_RESERVED=$(qs "SELECT reserved FROM stock WHERE product_id=1 AND slot_id=1")
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/reserve" \
  -d "product_id=1&qty=2&expect_time=$EXPECT" >/dev/null
AFTER_RESERVED=$(qs "SELECT reserved FROM stock WHERE product_id=1 AND slot_id=1")
ck "预订锁定预留($BEFORE_RESERVED->$AFTER_RESERVED)" "$AFTER_RESERVED" "$((BEFORE_RESERVED+2))"
RID=$(qs "SELECT reservation_id FROM reservation WHERE customer_id=$NEW_ID AND status='预订中'")
ck "预订单已生成" "$RID" "[0-9]"

echo "== 3. 店员核验 -> 提货单 =="
curl -s --max-time 20 -c "$TD/clerk.jar" -X POST "$BASE/login" -d "as=staff&account=2&password=clerk123" >/dev/null
CLERK=$(curl -s --max-time 20 -b "$TD/clerk.jar" "$BASE/clerk")
ck "店员台可见待核验预订" "$CLERK" "待核验预订"
SLOT=$(qs "SELECT slot_id FROM stock WHERE product_id=1 AND qty-reserved>=2 ORDER BY qty-reserved DESC LIMIT 1")
curl -s --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_verify" -d "rid=$RID&slot_id=$SLOT" >/dev/null
ck "预订转已完成" "$(qs "SELECT status FROM reservation WHERE reservation_id=$RID")" "已完成"
VID=$(qs "SELECT visit_id FROM visit WHERE from_rid=$RID")
ck "提货单已生成" "$VID" "[0-9]"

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
WALKIN_LOC=$(curl -s -o /dev/null -w '%{redirect_url}' --max-time 20 -b "$TD/clerk.jar" -X POST "$BASE/cl_walkin" \
  -d "name=散客$RAND&phone=136$(printf %08d $((RAND%100000000)))&gender=女&product_id=3&qty=1")
echo "  [debug] walkin 重定向: $WALKIN_LOC"
ck "散客已建档" "$(qs "SELECT COUNT(*) FROM customer WHERE name LIKE '散客$RAND'")" "^1$"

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

echo "== 8. 权限边界 =="
ck "未登录访问后台被跳转" "$(http_code "$BASE/admin")" "303"
ck "顾客访问后台被跳转" "$(http_code -b "$TD/cust.jar" "$BASE/admin")" "303"
ck "店员访问管理接口被跳转" "$(http_code -b "$TD/clerk.jar" "$BASE/ad_staff")" "303"

echo "== 9. 取消预订释放预留 =="
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/reserve" \
  -d "product_id=2&qty=3&expect_time=$EXPECT" >/dev/null
RID2=$(qs "SELECT MAX(reservation_id) FROM reservation WHERE customer_id=$NEW_ID AND status='预订中'")
RES_B=$(qs "SELECT reserved FROM stock WHERE product_id=2 AND slot_id=1")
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

echo "== 12. 安全用例(转义/注入/响应头) =="
XSS=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_customer?kw=%3Cscript%3Ealert(1)%3C%2Fscript%3E")
if echo "$XSS" | grep -q "&lt;script&gt;" && ! echo "$XSS" | grep -q "<script>alert"; then
  PASS=$((PASS+1)); echo "PASS XSS 转义"
else
  FAIL=$((FAIL+1)); echo "FAIL XSS 未转义"
fi
SQLI=$(curl -s --max-time 20 -b "$TD/admin.jar" "$BASE/ad_customer?kw=%27%20OR%20%271%27%3D%271")
if echo "$SQLI" | grep -q "顾客详细信息" && ! echo "$SQLI" | grep -q ">张三<"; then
  PASS=$((PASS+1)); echo "PASS SQL 注入无效(引号被转义, 查不到数据)"
else
  FAIL=$((FAIL+1)); echo "FAIL SQL 注入疑似生效"
fi
HDRS=$(curl -s -D - -o /dev/null "$BASE/login")
ck "安全响应头 X-Frame-Options" "$(echo "$HDRS" | grep -i x-frame)" "DENY"
ck "安全响应头 nosniff" "$(echo "$HDRS" | grep -i nosniff)" "nosniff"

echo "== 目录穿越攻防 =="
TRAV=$(curl -s --path-as-is "$BASE/static/../../etc/passwd")
if echo "$TRAV" | grep -q "root:"; then
  FAIL=$((FAIL+1)); echo "FAIL 目录穿越泄露 /etc/passwd"
else
  PASS=$((PASS+1)); echo "PASS 路径含 .. 被拒(无泄露)"
fi
TRAV2=$(curl -s --path-as-is "$BASE/static/%2e%2e/%2e%2e/etc/passwd")
echo "$TRAV2" | grep -q "root:" && { FAIL=$((FAIL+1)); echo "FAIL 编码穿越仍泄露"; } || { PASS=$((PASS+1)); echo "PASS 编码穿越同样被拒"; }

echo "== 13. 会员充值闭环(充值->余额支付->扣减) =="
ck "新顾客余额为 0" "$(qs "SELECT balance FROM customer WHERE customer_id=$NEW_ID")" "^0.00$"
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
curl -s --max-time 20 -b "$TD/cust.jar" -X POST "$BASE/reserve" \
  -d "product_id=2&qty=2&expect_time=$(date -d '-3 hour' '+%Y-%m-%dT%H:%M')" >/dev/null
RID3=$(qs "SELECT MAX(reservation_id) FROM reservation WHERE customer_id=$NEW_ID AND status='预订中'")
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

echo
echo "结果: PASS=$PASS FAIL=$FAIL  (临时目录 $TD)"
rm -rf "$TD"
[ "$FAIL" -eq 0 ]
