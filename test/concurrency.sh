#!/usr/bin/env bash
# concurrency.sh —— 并发超卖攻防测试
# 20 个并发预订同时抢同一商品, 可用量不足以全满足:
#   断言 1: 任意库存行的 reserved 永不 > qty (约束+条件UPDATE双保险)
#   断言 2: 实际预留增量 <= 可用量
#   断言 3: 部分请求成功部分失败(竞争真实发生)
# 用法: bash test/concurrency.sh [BASE_URL]  (默认 http://127.0.0.1:8088)
set -u
BASE="${1:-http://127.0.0.1:8088}"
TD="$(mktemp -d)"
N=20; QTY=1          # 每请求1件, 成功数=可用量与请求数的较小值(确定性)
RAND=$(date +%s%N)
WPHONE="136${RAND: -8}"
EXPECT=$(date -d '+2 hour' '+%Y-%m-%dT%H:%M')
PID_PROD=6                                   # 智能手表，种子库 12 件，少于 20 路请求
# 数据库连接: 环境变量可覆盖(与 conf/app.conf 保持一致)
DB_HOST="${DB_HOST:-127.0.0.1}"
DB_USER="${DB_USER:-cloudmart}"
DB_PASS="${DB_PASS:-CHANGE_ME_DB_PASSWORD}"
DB_NAME="${DB_NAME:-cloudmart}"
export MYSQL_PWD="$DB_PASS"
qs() { mysql --default-character-set=utf8mb4 -h"$DB_HOST" -P"${DB_PORT:-3306}" -u"$DB_USER" "$DB_NAME" -N -e "$1"; }

echo "== 准备: 建测试顾客并登录 =="
curl -s -c "$TD/c.jar" -X POST "$BASE/reg" \
  -d "name=并发用户$RAND&phone=$WPHONE&gender=男&password=test123" >/dev/null
CID=$(qs "SELECT customer_id FROM customer WHERE phone='$WPHONE' AND name='并发用户$RAND'")
[[ "$CID" =~ ^[1-9][0-9]*$ ]] || { echo 'FAIL 测试顾客未创建'; exit 1; }
echo "customer_id=$CID"

BEFORE=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock WHERE product_id=$PID_PROD")
AVAIL=$(qs "SELECT COALESCE(SUM(qty-reserved),0) FROM stock WHERE product_id=$PID_PROD")
echo "抢购前: 已预留=$BEFORE 可用=$AVAIL (将发起 ${N}x${QTY}=$((N*QTY)) 件并发预订)"

echo "== 发起 $N 路并发预订 =="
for i in $(seq 1 $N); do
  curl -sS --max-time 20 -b "$TD/c.jar" -X POST "$BASE/reserve" \
    -d "product_id=$PID_PROD&qty=$QTY&expect_time=$EXPECT" -o /dev/null -w '%{http_code}' > "$TD/code-$i" &
done
wait

AFTER=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock WHERE product_id=$PID_PROD")
OK_N=$(qs "SELECT COUNT(*) FROM reservation WHERE customer_id=$CID AND status='预订中'")
FAIL=0

OVER=$(qs "SELECT COUNT(*) FROM stock WHERE reserved > qty")
assert() {
  local label=$1; shift
  if "$@"; then echo "PASS $label"; else echo "FAIL $label"; FAIL=1; fi
}
GAIN=$((AFTER-BEFORE))
EXPECT_OK=$(( N < AVAIL ? N : AVAIL ))
assert "断言1: 超卖行数 $OVER = 0" test "$OVER" = 0
assert "断言2: 预留增量 $GAIN <= 可用 $AVAIL" test "$GAIN" -le "$AVAIL"
assert "断言3: 成功数 $OK_N = min(请求数, 可用量) ($EXPECT_OK)" test "$OK_N" -eq "$EXPECT_OK"

for i in $(seq 1 "$N"); do
  grep -qx '303' "$TD/code-$i" || { echo "FAIL 请求 $i 未收到业务响应"; FAIL=1; }
done
if (( GAIN == OK_N * QTY && OK_N > 0 && OK_N < N )); then
  echo "PASS 断言4: $OK_N 笔成功，$((N-OK_N)) 笔未成交，增量与订单数一致"
else
  echo "FAIL 未发生真实竞争或增量与订单不符，请检查种子库存"; FAIL=1
fi

echo "== 清理测试数据 =="
# 注意: MariaDB 多表 UPDATE 对同一条目标行只应用一次,
# 必须先按库位把待释放数量汇总, 再一次减掉
qs "UPDATE stock s JOIN (
      SELECT product_id, slot_id, SUM(qty) AS total FROM reservation
      WHERE customer_id=$CID AND status='预订中' GROUP BY product_id, slot_id
    ) t ON t.slot_id = s.slot_id AND t.product_id = s.product_id
    SET s.reserved = s.reserved - t.total" >/dev/null
qs "DELETE FROM reservation WHERE customer_id=$CID" >/dev/null
qs "DELETE FROM session WHERE ref_id=$CID AND role='customer'" >/dev/null
qs "DELETE FROM customer WHERE customer_id=$CID" >/dev/null
FINAL=$(qs "SELECT COALESCE(SUM(reserved),0) FROM stock WHERE product_id=$PID_PROD")
echo "清理后已预留=$FINAL (应恢复为 $BEFORE)"
[ "$FINAL" = "$BEFORE" ] || { echo "FAIL 清理未复原"; FAIL=1; }

echo
rm -rf "$TD"
[ "$FAIL" -eq 0 ] && echo "并发测试全部通过"
exit $FAIL
