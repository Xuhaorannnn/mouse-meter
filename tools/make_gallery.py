"""Build the final MouseMeter gallery from native 1024 px transparent renders
of the shipping V14 GDI+ renderer (exported by the Preview build).
Development-only: needs Pillow + numpy. MouseMeter itself has no Python dependency.
"""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "art"
FONTS = Path(r"C:\Windows\Fonts")
FILE_STAT, MEM_STAT = "78.5 KiB", "≈2.1 MB"


def font(size, weight="regular", latin=False):
    if latin:
        name = {"bold": "segoeuib.ttf", "semibold": "seguisb.ttf"}.get(weight, "segoeui.ttf")
        return ImageFont.truetype(str(FONTS / name), size)
    return ImageFont.truetype(str(FONTS / ("msyhbd.ttc" if weight == "bold" else "msyh.ttc")), size)


def background(w, h, dark=False):
    yy = np.linspace(0, 1, h, dtype=np.float32)[:, None, None]
    if dark:
        top, bottom = np.array([6, 9, 15], np.float32), np.array([18, 23, 34], np.float32)
    else:
        top, bottom = np.array([250, 251, 253], np.float32), np.array([230, 235, 243], np.float32)
    arr = top * (1 - yy) + bottom * yy
    arr = np.repeat(arr, w, axis=1)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    if not dark:
        glow = np.exp(-(((x - 1210) / 440) ** 2 + ((y - 450) / 360) ** 2))
        arr -= glow[..., None] * np.array([10, 12, 18], np.float32)
    arr += np.random.default_rng(41).uniform(-0.5, 0.5, arr.shape).astype(np.float32)
    return Image.fromarray(np.clip(arr + 0.5, 0, 255).astype("uint8")).convert("RGBA")


def art(name, size):
    return Image.open(ART / f"{name}-1024.png").convert("RGBA").resize((size, size), Image.Resampling.LANCZOS)


def shadow(canvas, box, radius, blur, dy, alpha):
    m = Image.new("L", canvas.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((box[0], box[1] + dy, box[2], box[3] + dy), radius, fill=alpha)
    l = Image.new("RGBA", canvas.size, (15, 25, 40, 0))
    l.putalpha(m.filter(ImageFilter.GaussianBlur(blur)))
    canvas.alpha_composite(l)


def make_showcase():
    w, h = 1600, 1000
    bg = background(w, h)
    d = ImageDraw.Draw(bg)
    ink, muted, red = "#171719", "#64676D", "#FF453A"
    d.text((92, 52), "鼠量", font=font(56, "bold"), fill=ink)
    d.text((232, 80), "MouseMeter", font=font(29, "semibold", latin=True), fill="#74777E")
    d.text((w - 92, 78), "iPhone 式电量图标 · 一格大小 · 1024 px 渲染", font=font(22), fill="#60636A", anchor="ra")
    d.line((94, 142, w - 94, 142), fill="#D2D5DC", width=2)

    d.text((88, 188), "和 iPhone", font=font(96, "bold"), fill=ink)
    d.text((88, 307), "一模一样。", font=font(96, "bold"), fill=ink)
    d.ellipse((610, 441, 629, 460), fill="#34C759")
    d.text((98, 462), "实心电池 + 反差数字；状态栏下自动切换黑白。", font=font(31), fill="#303238")
    d.text((98, 508), "不是另一个相似的电池，而是 iOS 16 的那一枚。", font=font(31), fill="#303238")
    rows = [
        ("#171719", "电量充足", "整枚电池实心填充，数字取反差色"),
        ("#FF453A", "20% 及以下", "左侧五分之一变红，其余半透明，数字变白"),
        ("#2FC557", "正在充电", "整枚电池苹果绿，白色数字 + 白色闪电"),
        ("#636366", "休眠 / 没读到", "中性灰，不显示假读数"),
    ]
    for i, (col, a, b) in enumerate(rows):
        y = 590 + i * 49
        d.ellipse((103, y + 12, 113, y + 22), fill=col)
        d.text((128, y), a, font=font(25, "bold"), fill=ink)
        d.text((316, y), "— " + b, font=font(25), fill="#484B51")

    d.line((90, 800, 870, 800), fill="#C6CBD3", width=2)
    stats = [(FILE_STAT, "单个 exe", 92), (MEM_STAT, "闲置私有内存", 357), ("0 ms", "静置 3 秒 CPU 增量", 604)]
    fnum = ImageFont.truetype(str(FONTS / "segoeuib.ttf"), 43)
    for value, label, x in stats:
        d.rounded_rectangle((x, 820, x + 36, 824), radius=2, fill=ink)
        d.text((x, 831), value, font=fnum, fill=ink)
        d.text((x + 2, 888), label, font=font(20), fill=muted)
    for x in (326, 576):
        d.line((x, 832, x, 902), fill="#CDD1D8", width=2)
    d.text((92, 945), "Windows 11 x64 · 原生 Win32 / GDI+ · 无网络 · 无点击面板 · 无后台服务", font=font(20), fill="#70737B")

    # Right detail: the same native 1024 px art exported directly by our renderer.
    panel = (930, 172, 1512, 872)
    shadow(bg, panel, 36, 28, 18, 66)
    layer = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.rounded_rectangle(panel, radius=36, fill=(11, 15, 24, 255), outline=(46, 52, 66, 255), width=2)
    # A subtle deep-blue glow behind the hero, like an iPhone lock screen.
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    glow = np.exp(-(((xx - 1220) / 260) ** 2 + ((yy - 450) / 250) ** 2))
    lay = np.zeros((h, w, 4), dtype=np.uint8)
    lay[..., 0], lay[..., 1], lay[..., 2] = 32, 55, 93
    lay[..., 3] = np.clip(glow * 165, 0, 255).astype("uint8")
    glowim = Image.fromarray(lay, "RGBA")
    # Clip glow to panel rounded shape.
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).rounded_rectangle(panel, radius=36, fill=255)
    glowim.putalpha(Image.composite(glowim.getchannel("A"), Image.new("L", (w, h), 0), mask))
    layer.alpha_composite(glowim)
    ld = ImageDraw.Draw(layer)
    bg.alpha_composite(layer)
    d = ImageDraw.Draw(bg)
    d.text((958, 194), "深色任务栏", font=font(23, "regular"), fill="#AAB3C3")
    d.text((1490, 192), "68%", font=font(30, "semibold", latin=True), fill="#FFFFFF", anchor="ra")
    bg.alpha_composite(art("normal-dark", 560), (942, 230))
    d = ImageDraw.Draw(bg)
    d.text((1224, 760), "电量充足 · 白色实心电池、深色数字", font=font(23, "regular"), fill="#D5DBE6", anchor="mm")
    d.text((1224, 795), "浅色任务栏时自动反转成黑底白字", font=font(19, "regular"), fill="#8E9AAF", anchor="mm")
    bg.convert("RGB").save(ROOT / "showcase.png", optimize=True)


def make_states():
    w, h = 1600, 920
    bg = background(w, h)
    d = ImageDraw.Draw(bg)
    ink, muted = "#171719", "#64676D"
    d.text((68, 42), "iPhone 式电量 · 八种状态", font=font(50, "bold"), fill=ink)
    d.text((70, 112), "实心电池、反差数字、比例填充——完全按 iOS 16 的真实规则绘制。", font=font(24), fill=muted)
    d.text((w - 68, 88), "1024 px 渲染放大展示 · 任务栏实际 32 px", font=font(21), fill=muted, anchor="ra")

    def strip(y, dark, title):
        panel = (68, y, w - 68, y + 296)
        if dark:
            m = Image.new("RGBA", (w, h), (0, 0, 0, 0))
            ImageDraw.Draw(m).rounded_rectangle((72, y + 8, w - 64, y + 300), radius=32, fill=(0, 0, 0, 70))
            bg.alpha_composite(m.filter(ImageFilter.GaussianBlur(16)))
        layer = Image.new("RGBA", bg.size, (0, 0, 0, 0))
        ld = ImageDraw.Draw(layer)
        ld.rounded_rectangle(panel, radius=32, fill=(12, 17, 27, 255) if dark else (225, 227, 231, 255), outline=(48, 57, 76, 255) if dark else (208, 212, 220, 255), width=2)
        bg.alpha_composite(layer)
        d = ImageDraw.Draw(bg)
        d.text((94, y + 17), title, font=font(21, "bold"), fill="#8894AA" if dark else "#60646C")

    def cell(x, y, name, title, desc, dark, cw=340):
        bg.alpha_composite(art(name, 188), (x + (cw - 188) // 2, y + 36))
        d = ImageDraw.Draw(bg)
        d.text((x + cw // 2, y + 221), title, font=font(24, "bold"), fill="#F3F5F8" if dark else ink, anchor="mm")
        d.text((x + cw // 2, y + 254), desc, font=font(19), fill="#98A4B8" if dark else "#5F636B", anchor="mm")

    light = [
        ("normal-light", "电量充足 · 68%", "黑色实心电池 · 白色数字"),
        ("charging", "正在充电 · 68%", "苹果绿 · 白字 + 白色闪电"),
        ("low", "低电量 · 12%", "红色五分之一 · 半透明底 · 白字"),
        ("sleep", "休眠 · 上次读数 68%", "中性灰 · 不冒充实时值"),
    ]
    dark = [
        ("normal-dark", "电量充足 · 68%", "白色实心电池 · 深色数字"),
        ("charging-dark", "正在充电 · 68%", "绿色保持不变 · 白字闪电"),
        ("low-dark", "低电量 · 12%", "白字 · 红色五分之一 · 白玻璃底"),
        ("empty", "未读取 / 未连接", "灰色 -- · 不编造数字"),
    ]
    strip(170, False, "")
    strip(500, True, "")
    for i, (name, title, desc) in enumerate(light):
        cell(68 + i * 367, 170, name, title, desc, False)
    for i, (name, title, desc) in enumerate(dark):
        cell(68 + i * 367, 500, name, title, desc, True)
    # two horizontal bands behind the cells (the cell texts were drawn after, so
    # draw bands first in a second pass would hide them; instead just place small
    # labels over the backgrounds at top).
    # We overlay the band headers on top of the artwork-free top-left margins.
    d.text((90, 180), "浅色任务栏 / Light appearance", font=font(18, "bold"), fill="#565B64")
    d.text((90, 510), "深色任务栏 / Dark appearance", font=font(18, "bold"), fill="#8C99AE")
    d.text((70, 840), "白字始终是白字；红色只占低电量的五分之一；充电用苹果绿。", font=font(23), fill=ink)
    d.text((w - 70, 840), "MouseMeter · 不是“像”，是同一套状态语言。", font=font(23), fill=muted, anchor="ra")
    bg.convert("RGB").save(ROOT / "preview" / "states.png", optimize=True)


if __name__ == "__main__":
    make_showcase()
    make_states()
    print("V14 showcase + states generated")
