#!/usr/bin/env bash
# backup.sh —— 云仓优选数据库每日备份(VPS 上由 systemd timer 触发)
# 安装: sudo cp deploy/backup.{service,timer} /etc/systemd/system/
#       sudo systemctl enable --now backup.timer
set -euo pipefail
DIR="$HOME/backups"
mkdir -p "$DIR"
STAMP=$(date +%Y%m%d-%H%M)
mysqldump --default-character-set=utf8mb4 -ucloudmart -pCHANGE_ME_DB_PASSWORD cloudmart \
  | gzip > "$DIR/cloudmart-$STAMP.sql.gz"
# 只保留最近 7 份
ls -1t "$DIR"/cloudmart-*.sql.gz 2>/dev/null | tail -n +8 | xargs -r rm -f
echo "backup ok: $DIR/cloudmart-$STAMP.sql.gz ($(du -h "$DIR/cloudmart-$STAMP.sql.gz" | cut -f1))"
