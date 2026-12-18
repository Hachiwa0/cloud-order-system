#!/usr/bin/env bash
# http_contract.sh —— HTTP 协议契约测试(第一层防线)
# 断言"协议本身"而非"业务结果": 每个 303 必带 Location 且指向正确页面,
# Cookie 必须带安全属性, 每个响应带构建指纹, 404 语义正确。
# 背景: redirect() 曾长期缺失 Location 头(meta refresh 掩盖), 业务断言全绿
# 而协议早已损坏 —— 本文件专防这一类缺陷。
# 用法: bash test/http_contract.sh [BASE_URL]   (默认 http://127.0.0.1:8088)
set -u
BASE="${1:-http://127.0.0.1:8088}"
TD="$(mktemp -d)"
ART="/tmp/contract-artifacts.$$"; mkdir -p "$ART"
PASS=0; FAIL=0

ck() {
  if echo "$2" | grep -q -- "$3"; then PASS=$((PASS+1)); echo "PASS $1";
  else
    FAIL=$((FAIL+1)); echo "FAIL $1 (期望匹配: $3)"
    { echo "== $1"; echo "-- 期望: $3"; echo "-- 实际:"; echo "$2"; } >> "$ART/failures.txt"
  fi
}
# 抓完整响应头
hdrs() { curl -s --suppress-connect-headers -D - -o /dev/null --max-time 20 "$@"; }
UNIQ=$(printf %08d "$((10#$(date +%s%N | tr -d '\n' | tail -c 8)))")

echo "== C1. 303 必带 Location 头且指向正确 =="
UNREG=$(hdrs -X POST "$BASE/reg" -d "name=契约$UNIQ&phone=138$UNIQ&gender=男&password=test123")
ck "注册成功 303+Location 指向首页" "$(echo "$UNREG" | grep -i '^Location:')" "[Ll]ocation: .*/[?]msg="
ck "注册成功 303 状态行" "$(echo "$UNREG" | grep "^HTTP/" | tail -1)" "303"
ck "注册响应 Set-Cookie 带 HttpOnly" "$(echo "$UNREG" | grep -i '^Set-Cookie:')" "HttpOnly"
ck "注册响应 Set-Cookie 带 SameSite=Lax" "$(echo "$UNREG" | grep -i '^Set-Cookie:')" "SameSite=Lax"
ck "注册响应 Set-Cookie 带 Path=/" "$(echo "$UNREG" | grep -i '^Set-Cookie:')" "Path=/"
BAD=$(hdrs -X POST "$BASE/reg" -d "name=契约坏$UNIQ&phone=abcdefghijk&gender=男&password=test123")
ck "非法注册 303+Location 指回注册页" "$(echo "$BAD" | grep -i '^Location:')" "[Ll]ocation: .*/reg[?]msg="
LOGIN=$(hdrs -X POST "$BASE/login" -d 'as=customer&account=13800000001&password=123456')
ck "登录成功 Location 指向首页" "$(echo "$LOGIN" | grep -i '^Location:')" "[Ll]ocation: .*/[?]msg="
LOGIN_BAD=$(hdrs -X POST "$BASE/login" -d 'as=customer&account=13800000001&password=nope')
ck "登录失败 Location 指回登录页" "$(echo "$LOGIN_BAD" | grep -i '^Location:')" "[Ll]ocation: .*/login[?]msg="
GUARD=$(hdrs "$BASE/my")
ck "未登录访问 /my 跳登录页" "$(echo "$GUARD" | grep -i '^Location:')" "[Ll]ocation: .*/login"
LOGOUT=$(hdrs -H 'Cookie: cm_token=deadbeef' "$BASE/logout")
ck "登出清除 Cookie(Max-Age=0)" "$(echo "$LOGOUT" | grep -i '^Set-Cookie:')" "Max-Age=0"

echo "== C2. 安全头与构建指纹全响应存在 =="
# 管理员会话(C3 的 405 用例需要已登录态)
curl -s -c "$TD/adm.jar" -X POST "$BASE/login" -d 'as=staff&account=1&password=admin123' -o /dev/null
for p in "/" "/login" "/reg"; do
  ck "HTML 安全头齐全($p)" "$(hdrs "$BASE$p" | grep -icE 'x-frame-options|x-content-type-options|cache-control|x-build')" "^4$"
done
# robots.txt 是 text/plain: 不要求 HTML 安全头, 但必须带构建指纹
ck "robots.txt 带构建指纹" "$(hdrs "$BASE/robots.txt" | grep -ci '^x-build')" "^1$"
ck "X-Build 格式为 <hash>-<时间戳>" "$(hdrs "$BASE/" | grep -i '^X-Build:')" "[Xx]-[Bb]uild: [0-9a-f][0-9a-f]*-[0-9][0-9]*"

echo "== C3. 状态码语义 =="
ck "首页 200" "$(hdrs "$BASE/" | grep "^HTTP/" | tail -1)" " 200"
ck "登录页 200" "$(hdrs "$BASE/login" | grep "^HTTP/" | tail -1)" " 200"
ck "robots.txt 200 + text/plain" "$(hdrs "$BASE/robots.txt" | grep -E '^[Hh][Tt][Tt][Pp]|^[Cc]ontent-[Tt]ype' | tr '\n' ' ')" "200 .*text/plain"
ck "不存在页面 404" "$(hdrs "$BASE/no-such-page" | grep "^HTTP/" | tail -1)" " 404"
ck "未知 POST 404" "$(hdrs -X POST "$BASE/no-such-post" | grep "^HTTP/" | tail -1)" " 404"
ck "405 带 Allow: POST" "$(hdrs -b "$TD/adm.jar" "$BASE/ad_recharge?customer_id=1" | grep -iE '^[Hh][Tt][Tt][Pp]|^[Aa]llow' | tr '\n' ' ')" "405 .*Allow: POST"
BIGHDR=$(python3 -c 'print("a"*40000)')
ck "超长请求头回 431" "$(hdrs -H "X-Big: $BIGHDR" "$BASE/login" | grep "^HTTP/" | tail -1)" " 431"
BIGBODY=$(python3 -c 'print("x"*20000)')
ck "超长请求体回 413" "$(hdrs -X POST "$BASE/login" -d "k=$BIGBODY" | grep "^HTTP/" | tail -1)" " 413"
TRAVRAW=$(curl -s --path-as-is --max-time 20 "$BASE/static/../")
echo "$TRAVRAW" | grep -q "root:" && { FAIL=$((FAIL+1)); echo "FAIL 穿越泄露内容"; } || { PASS=$((PASS+1)); echo "PASS 穿越无内容泄露"; }

echo "== C4. 静态资源契约 =="
CSS_FILE=$(curl -s --max-time 20 "$BASE/" | grep -o 'href="[^"]*\.css[^"]*"' | head -1 | sed 's/.*\/static\///;s/"$//')
if [ -n "$CSS_FILE" ]; then
  # 页面 href 带 base 前缀(公网经 nginx 剥离), 这里统一从 BASE 拼 /static/<file>,
  # 直连(8088)与公网两条路径都成立
  ck "CSS 可访问且 text/css" "$(hdrs "$BASE/static/$CSS_FILE" | grep -E '^[Hh][Tt][Tt][Pp]|^[Cc]ontent-[Tt]ype' | tr '\n' ' ')" "200 .*text/css"
else
  FAIL=$((FAIL+1)); echo "FAIL 首页未引用 CSS"
fi

echo
echo "结果: PASS=$PASS FAIL=$FAIL  (现场留存 $ART)"
[ "$FAIL" -gt 0 ] && echo "!! 有失败用例, 完整现场见 $ART/failures.txt"
rm -rf "$TD"
[ "$FAIL" -eq 0 ]
