#!/usr/bin/env bash
# build_apk.sh —— 打包云仓优选 WebView 壳 APK
# 依赖(Debian/Kali 包名): aapt2(android-libaapt), smali(libsmali-java), jdk, zip
# 产物: apk/out/cloudmart.apk (v1 签名, targetSdk 28 可直接安装)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
FW="/usr/share/android-framework-res/framework-res.apk"
OUT="$HERE/out"
mkdir -p "$OUT"

python3 "$HERE/gen_icon.py"

echo "[1/5] aapt2 编译资源..."
aapt2 compile --dir "$HERE/res" -o "$OUT/res.zip"

echo "[2/5] aapt2 链接生成基础 APK..."
aapt2 link -I "$FW" --manifest "$HERE/AndroidManifest.xml" \
    --min-sdk-version 24 --target-sdk-version 28 \
    -o "$OUT/base.apk" "$OUT/res.zip" --auto-add-overlay

echo "[3/5] smali 汇编 classes.dex..."
smali assemble -o "$OUT/classes.dex" "$HERE/smali"

echo "[4/5] 注入 classes.dex..."
(cd "$OUT" && zip -q base.apk classes.dex)

echo "[5/5] 生成调试密钥并签名..."
KS="$OUT/cloudmart.keystore"
if [ ! -f "$KS" ]; then
  keytool -genkeypair -keystore "$KS" -alias cloudmart -keyalg RSA -keysize 2048 \
    -validity 10000 -storepass cloudmart -keypass cloudmart \
    -dname "CN=CloudMart,O=inventory.example.com,C=CN" >/dev/null 2>&1
fi
cp "$OUT/base.apk" "$OUT/cloudmart-unsigned.apk"
jarsigner -keystore "$KS" -storepass cloudmart "$OUT/cloudmart-unsigned.apk" cloudmart >/dev/null 2>&1
mv "$OUT/cloudmart-unsigned.apk" "$OUT/cloudmart.apk"

echo "完成: $OUT/cloudmart.apk"
aapt dump badging "$OUT/cloudmart.apk" | head -6
keytool -printcert -jarfile "$OUT/cloudmart.apk" | head -8
