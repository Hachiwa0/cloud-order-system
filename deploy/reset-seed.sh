#!/usr/bin/env bash
# reset-seed.sh —— 生产库重置为种子数据(危险操作, 会清空业务数据)
# 教训: 2026-11-27 手工重导时漏了 --default-character-set=utf8mb4, 客户端默认
# latin1 把 schema.sql 里的中文种子/CHECK 约束双重编码入库, 页面乱码且应用
# INSERT 违反损坏的约束直接失败。故把重置固化为脚本, 字符集参数不可省。
# 用法: bash deploy/reset-seed.sh
set -euo pipefail
HOST="${DEPLOY_HOST:-ubuntu@203.0.113.10}"
DIR="/opt/inventory-system"

echo "[1/3] 重导数据库(显式 utf8mb4 客户端字符集)..."
ssh "$HOST" "sudo mysql -e 'DROP DATABASE IF EXISTS cloudmart' && \
             sudo mysql --default-character-set=utf8mb4 < $DIR/db/schema.sql"

echo "[2/3] 重启服务(重建连接池)..."
ssh "$HOST" "sudo systemctl restart inventory && systemctl is-active inventory"

echo "[3/3] 中文完好性抽验(商品名不得为乱码)..."
sleep 1
SAMPLE=$(ssh "$HOST" "mysql --default-character-set=utf8mb4 -ucloudmart -pCHANGE_ME_DB_PASSWORD cloudmart -N -e 'SELECT name FROM product ORDER BY product_id LIMIT 1'")
echo "  首个商品: $SAMPLE"
case "$SAMPLE" in
  *[[:cntrl:]]*|""|*é*|*å*) echo "重置失败: 种子中文疑似双重编码"; exit 1 ;;
  *) echo "中文完好: $SAMPLE" ;;
esac
echo "种子重置完成"
