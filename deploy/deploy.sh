#!/usr/bin/env bash
# deploy.sh —— 一键部署到 VPS (inventory.example.com / 203.0.113.10)
# 用法: bash deploy/deploy.sh   (在本机执行; 首次部署先看 README 第 4 节)
set -euo pipefail
HOST="${DEPLOY_HOST:-ubuntu@203.0.113.10}"
DIR="/opt/inventory-system"
PROTO="https"
HOSTNAME_SITE="inventory.example.com"
BASE_PATH="/system"

echo "[1/5] 同步代码..."
rsync -a --delete --exclude 'build/' --exclude 'bin/' --exclude 'conf/app.conf' \
      "$(dirname "$0")/.." "$HOST:$DIR/"

echo "[2/5] 远端构建..."
ssh "$HOST" "cd $DIR && make clean >/dev/null && make"

echo "[3/5] 安装 systemd 服务并重启(加载新二进制)..."
ssh "$HOST" "sudo cp $DIR/deploy/inventory.service /etc/systemd/system/ && \
             sudo systemctl daemon-reload && sudo systemctl enable inventory && \
             sudo systemctl restart inventory && \
             systemctl is-active inventory"

echo "[4/5] 版本一致性断言(线上 X-Build 必须 == 刚构建的指纹)..."
REMOTE_ID=$(ssh "$HOST" "grep -o '\"[^\"]*\"' $DIR/build/build_id.c | tr -d '\"'")
sleep 1
LIVE_ID=$(curl -s -D - -o /dev/null --max-time 20 "$PROTO://$HOSTNAME_SITE$BASE_PATH/robots.txt" | grep -i '^X-Build:' | tr -d '\r' | awk '{print $2}')
echo "  期望: $REMOTE_ID"
echo "  线上: $LIVE_ID"
if [ -z "$REMOTE_ID" ] || [ "$REMOTE_ID" != "$LIVE_ID" ]; then
  echo "部署失败: 线上运行的二进制不是刚构建的版本(重启未生效或代理缓存)"; exit 1
fi

echo "[5/5] 健康检查..."
ssh "$HOST" "curl -s -o /dev/null -w 'local HTTP %{http_code}\n' http://127.0.0.1:8088/"
curl -s -o /dev/null -w "public HTTP %{http_code}\n" "$PROTO://$HOSTNAME_SITE$BASE_PATH/"

echo "部署完成(版本 $LIVE_ID 已确认上线): $PROTO://$HOSTNAME_SITE$BASE_PATH/"
