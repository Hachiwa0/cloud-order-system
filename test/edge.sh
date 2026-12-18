#!/usr/bin/env bash
# 仅由 isolated.sh 调用；不接受已有数据库配置。
set -euo pipefail
td=${CLOUDMART_TEST_DIR:?请运行 bash test/isolated.sh}
base=${1:?}
[[ $td == /tmp/cloudmart-test.???????? && $base =~ ^http://127\.0\.0\.1:[0-9]+$ ]] || exit 1
sql() { mariadb --no-defaults --socket="$td/db.sock" --default-character-set=utf8mb4 -N cloudmart -e "$1"; }
[[ $(sql 'SELECT @@datadir') == "$td/data/" ]] || exit 1
pass=0
check() {
  if [[ $2 != "$3" ]]; then echo "FAIL $1: 期望 $3，实际 $2"; exit 1; fi
  echo "PASS $1"
  ((++pass))
}
post() {
  local code
  code=$(curl -fsS --max-time 15 -b "$td/$1.jar" -c "$td/$1.jar" -o /dev/null -w '%{http_code}' -d "$3" "$base/$2")
  [[ $code == 303 ]] || { echo "FAIL $2 HTTP $code"; exit 1; }
}
post admin login 'as=staff&account=1&password=admin123'
post clerk login 'as=staff&account=2&password=clerk123'
post customer login 'as=customer&account=13800000001&password=123456'
post admin ad_staff 'action=edit&edit_id=3&phone=13900000003&title=不应保存&work_status=休假&role=clerk&perm=0&password=abc'
check '短密码不能导致资料部分生效' "$(sql 'SELECT CONCAT(title,work_status) FROM staff WHERE staff_id=3')" '店员在岗'
post admin ad_product_add 'zone_id=1&name=回滚商品&price=9.90&warn_qty=5&slot_id=99999&qty=5'
check '初始库位不存在时商品一起回滚' "$(sql "SELECT COUNT(*) FROM product WHERE name='回滚商品'")" 0
post admin ad_product_add 'zone_id=1&name=核验测试&price=3.25&warn_qty=1&slot_id=1&qty=2'
pid=$(sql "SELECT product_id FROM product WHERE name='核验测试'")
post admin ad_stock_in "product_id=$pid&slot_id=1&qty=1"
check '初始库存与补货流水一致' "$(sql "SELECT CONCAT(SUM(qty),':',COUNT(*)) FROM stock_in WHERE product_id=$pid")" '3:2'
when=$(date -d '+2 hours' '+%Y-%m-%dT%H:%M')
post customer reserve "product_id=$pid&qty=1x&expect_time=$when"
post customer reserve "product_id=$pid&qty=1&expect_time=2099-02-29T15:00"
check '拒绝非法数量和不存在的日历日期' "$(sql "SELECT reserved FROM stock WHERE product_id=$pid")" 0
post customer reserve "product_id=$pid&qty=3&expect_time=$when"
rid=$(sql "SELECT reservation_id FROM reservation WHERE product_id=$pid")
check '占满单个库位' "$(sql "SELECT reserved FROM stock WHERE product_id=$pid")" 3
clerk=$(curl -fsS -b "$td/clerk.jar" "$base/clerk")
[[ $clerk == *'value="1" selected>A01 · 余 0<'* ]] || { echo 'FAIL 可用余量为零时应能核验原库位'; exit 1; }
check '预留满额仍可选原库位' "$(sql "SELECT COUNT(*) FROM visit WHERE from_rid=$rid")" 0
post clerk cl_walkin "name=缺货散客&phone=13888888888&gender=女&product_id=$pid&qty=1"
check '缺货登记不留下散客档案' "$(sql "SELECT COUNT(*) FROM customer WHERE phone='13888888888'")" 0
post clerk cl_verify "rid=$rid&slot_id=2"
check '换到无货库位失败后保留原预留' "$(sql "SELECT reserved FROM stock WHERE product_id=$pid")" 3
post clerk cl_verify "rid=$rid&slot_id=1"
post clerk cl_verify "rid=$rid&slot_id=1"
check '同一预订重复核验只转一单' "$(sql "SELECT COUNT(*) FROM visit WHERE from_rid=$rid")" 1
vid=$(sql "SELECT visit_id FROM visit WHERE from_rid=$rid")
post admin "ad_product_edit?id=$pid" 'price=8.88&warn_qty=1'
check '编辑商品实际保存' "$(sql "SELECT price FROM product WHERE product_id=$pid")" 8.88
post clerk cl_settle "vid=$vid&method=现金"
check '改价不影响已建提货单的成交快照' "$(sql "SELECT amount FROM payment WHERE visit_id=$vid")" 9.75
check '结算实扣和释放预留同时生效' "$(sql "SELECT CONCAT(qty,':',reserved) FROM stock WHERE product_id=$pid")" '0:0'
post clerk cl_walkin 'name=老顾客&phone=13800000001&gender=女&product_id=1&qty=1'
check '散客代录按手机号关联原顾客' "$(sql "SELECT COUNT(*) FROM visit WHERE customer_id=1 AND product_id=1 AND status='进行中'")" 1
sql "INSERT INTO reservation(customer_id,product_id,qty,expect_time) VALUES(1,1,1,NOW()+INTERVAL 1 HOUR)"
unassigned=$(sql 'SELECT MAX(reservation_id) FROM reservation WHERE slot_id IS NULL')
post customer cancel "rid=$unassigned"
check '历史未分配库位的订单仍可取消' "$(sql "SELECT status FROM reservation WHERE reservation_id=$unassigned")" '已取消'
check '按商品及库位核对全部活动单据之和' "$(sql "SELECT COUNT(*) FROM stock s WHERE reserved <>
  COALESCE((SELECT SUM(qty) FROM reservation WHERE product_id=s.product_id AND slot_id=s.slot_id AND status='预订中'),0) +
  COALESCE((SELECT SUM(qty) FROM visit WHERE product_id=s.product_id AND slot_id=s.slot_id AND status='进行中'),0)")" 0
echo "边界回归: PASS=$pass FAIL=0"
