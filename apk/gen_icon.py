#!/usr/bin/env python3
"""gen_icon.py —— 生成 APK 启动图标(青绿底 + 白色包裹箱)"""
from PIL import Image, ImageDraw
import os

SIZE = 384
img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
d = ImageDraw.Draw(img)

# 圆角方块背景
d.rounded_rectangle([8, 8, SIZE-8, SIZE-8], radius=72, fill=(10, 125, 111, 255))

# 箱体(白)
box = [92, 148, 292, 300]
d.rounded_rectangle(box, radius=18, fill=(255, 255, 255, 255))
# 箱盖
d.rounded_rectangle([80, 112, 304, 160], radius=14, fill=(234, 255, 249, 255))
# 封条
d.rectangle([174, 160, 210, 300], fill=(10, 125, 111, 255))

out = os.path.join(os.path.dirname(__file__), "..", "apk", "res", "drawable")
os.makedirs(out, exist_ok=True)
img.save(os.path.join(out, "ic_launcher.png"))
img.resize((192, 192), Image.LANCZOS).save(os.path.join(out, "ic_launcher.png"))
print("icon ->", os.path.join(out, "ic_launcher.png"))
