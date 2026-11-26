#!/usr/bin/env bash
# pages.sh —— 全路由巡检: 每个角色能访问的 GET 页面逐一渲染
# 断言 1: 全部返回 200
# 断言 2: 页面无 SQL 错误痕迹("查询失败"/"[db]")
# 断言 3: 越权访问一律 303
# 用法: bash test/pages.sh [BASE_URL]
set -u
BASE="${1:-http://127.0.0.1:8088}"
TD="$(mktemp -d)"
PASS=0; FAIL=0
code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
page() { curl -s "$@"; }

curl -s -c "$TD/cust.jar"  -X POST "$BASE/login" -d 'as=customer&account=110101199001011234&password=123456' -o /dev/null
curl -s -c "$TD/clerk.jar" -X POST "$BASE/login" -d 'as=staff&account=2&password=clerk123' -o /dev/null
curl -s -c "$TD/admin.jar" -X POST "$BASE/login" -d 'as=staff&account=1&password=admin123' -o /dev/null

sweep() { # sweep <角色jar> <角色名> <路径>...
  local jar="$1" who="$2"; shift 2
  for p in "$@"; do
    c=$(code -b "$TD/$jar.jar" "$BASE$p")
    body=$(page -b "$TD/$jar.jar" "$BASE$p")
    if [ "$c" = "200" ] && ! echo "$body" | grep -q "查询失败"; then
      PASS=$((PASS+1))
    else
      FAIL=$((FAIL+1)); echo "FAIL $who $p (HTTP $c)"
    fi
  done
}

echo "== 顾客可见页面 =="
sweep cust 顾客 "/" "/my" "/arrive" "/reg" "/login"
echo "== 店员可见页面 =="
sweep clerk 店员 "/clerk" "/cl_brief?kw=张三"
ck303() { # 越权访问应 303 跳转
  c=$(code -b "$TD/$1.jar" "$BASE$2")
  [ "$c" = "303" ] && PASS=$((PASS+1)) || { FAIL=$((FAIL+1)); echo "FAIL 越权 $1 $2 (HTTP $c)"; }
}
echo "== 越权访问(应 303) =="
ck303 clerk "/admin"
ck303 cust  "/clerk"
ck303 cust  "/ad_staff"
echo "== 管理员可见页面 =="
sweep admin 管理员 "/admin" "/ad_products" "/ad_zones" "/ad_slots" "/ad_staff" \
      "/ad_shifts" "/ad_report" "/ad_report?by=zone" "/ad_report?by=staff" \
      "/ad_customer?kw=张三" "/ad_tasks" "/ad_product_edit?id=1" "/clerk" "/cl_brief?kw="

echo "== 静态资源 =="
c=$(code "$BASE/static/style.css")
[ "$c" = "200" ] && PASS=$((PASS+1)) || { FAIL=$((FAIL+1)); echo "FAIL style.css ($c)"; }
# 404 由应用渲染成 200 状态 + "404" 文案页面(含回首页链接)
notfound=$(page "$BASE/no-such-page-xyz")
if [ "$(code "$BASE/no-such-page-xyz")" = "200" ] && echo "$notfound" | grep -q "404"; then
  PASS=$((PASS+1))
else
  FAIL=$((FAIL+1)); echo "FAIL 404 页面"
fi

echo
echo "结果: PASS=$PASS FAIL=$FAIL"
rm -rf "$TD"
[ "$FAIL" -eq 0 ]
