#!/usr/bin/env bash
# deploy.sh —— 一键部署到 VPS (inventory.example.com / 203.0.113.10)
# 用法: bash deploy/deploy.sh   (在本机执行; 首次部署先看 README 第 4 节)
set -euo pipefail
HOST="${DEPLOY_HOST:-ubuntu@203.0.113.10}"
DIR="/opt/inventory-system"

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

echo "[4/5] 健康检查..."
sleep 1
ssh "$HOST" "curl -s -o /dev/null -w 'local HTTP %{http_code}\n' http://127.0.0.1:8088/"

echo "[5/5] 公网检查..."
curl -s -o /dev/null -w "public HTTP %{http_code}\n" "https://inventory.example.com/system/"

echo "部署完成: https://inventory.example.com/system/"
