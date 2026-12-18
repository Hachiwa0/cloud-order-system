#!/usr/bin/env bash
# 从项目根目录运行。只初始化临时目录，不读取 conf/app.conf，不连接系统库。
set -euo pipefail
umask 077
[[ -f db/schema.sql && -f Makefile && $EUID -ne 0 ]] || { echo '请以普通用户在项目根目录运行'; exit 1; }
make -s
work=$(mktemp -d /tmp/cloudmart-test.XXXXXXXX)
export TMPDIR="$work" DB_HOST=127.0.0.1 DB_NAME=cloudmart DB_USER=cloudmart_test
export DB_PORT=$((30000 + $$ % 10000))
port=$((DB_PORT + 10000))
base="http://127.0.0.1:$port"
DB_PASS=$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')
export DB_PASS
cleanup() {
  local code=$?
  if [[ -n ${app_pid:-} ]]; then kill "$app_pid" 2>/dev/null || :; wait "$app_pid" || :; fi
  if [[ -n ${db_pid:-} ]]; then kill "$db_pid" 2>/dev/null || :; wait "$db_pid" || :; fi
  # 只清理由本轮 mktemp 建立且未被重定向的目录。失败时留日志，便于归因。
  if [[ $code == 0 && $work == /tmp/cloudmart-test.???????? && $(realpath "$work") == "$work" ]]; then
    rm -rf -- "${work:?}"
  else
    echo "测试中断，现场保存在 $work（含临时库数据，不要提交）" >&2
  fi
}
trap cleanup EXIT
trap 'exit 1' INT TERM
mariadb-install-db --no-defaults --skip-test-db --datadir="$work/data" > "$work/init.log" 2>&1
mariadbd --no-defaults --datadir="$work/data" --socket="$work/db.sock" --pid-file="$work/db.pid" \
  --bind-address=127.0.0.1 --port="$DB_PORT" > "$work/database.log" 2>&1 &
db_pid=$!
db=(mariadb --no-defaults --socket="$work/db.sock" --default-character-set=utf8mb4 -N)
for _ in {1..100}; do
  if "${db[@]}" -e 'SELECT 1' >/dev/null 2>&1; then break; fi
  kill -0 "$db_pid"
  sleep .1
done
# schema.sql 自带 DROP TABLE，核对服务端实际数据路径后才允许导入。
[[ $("${db[@]}" -e 'SELECT @@datadir') == "$work/data/" ]] || exit 1
"${db[@]}" < db/schema.sql
"${db[@]}" <<SQL
CREATE USER '$DB_USER'@'127.0.0.1' IDENTIFIED BY '$DB_PASS';
GRANT ALL ON cloudmart.* TO '$DB_USER'@'127.0.0.1';
SQL
printf 'bind=127.0.0.1\nport=%d\ndb_port=%d\ndb_user=%s\ndb_pass=%s\n' \
  "$port" "$DB_PORT" "$DB_USER" "$DB_PASS" > "$work/test.conf"
./bin/inventory -c "$work/test.conf" > "$work/app.log" 2>&1 &
app_pid=$!
for _ in {1..100}; do
  if grep -Fq "listening on 127.0.0.1:$port" "$work/app.log"; then break; fi
  kill -0 "$app_pid"
  sleep .1
done
grep -Fq "listening on 127.0.0.1:$port" "$work/app.log"
for suite in pages http_contract e2e concurrency; do
  bash "test/$suite.sh" "$base" 2>&1 | tee "$work/$suite.log"
done
# 以下边界用例会主动改变测试数据，因此只在刚刚确认过的临时实例上执行。
export CLOUDMART_TEST_DIR="$work"
bash test/edge.sh "$base" | tee "$work/edge.log"
if grep -q '异常退出' "$work/app.log"; then echo '存在异常退出的请求进程'; exit 1; fi
echo '隔离测试全部通过。'
