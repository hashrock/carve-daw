#!/usr/bin/env python3
"""Flipbook の粗いトーン案のプレビュー画像を作る。

    python3 scripts/flipbook-tone-previews.py [出力先ディレクトリ]

出力先を省くとカレントディレクトリに書く。案B (丸網点 n=6) が採用され、
dot_rank(6) の表が src/visual/Flipbook.cpp の dotScreen になっている。
網点を変えるときはこの表を作り直して貼り直す。

キャンバス (640x360, 1 ピクセル = パレット 1 index) に、各案のトーンで
同じ絵とトーン見本を描き、等倍・1/2・1/4 に縮小して並べる。縮小は 2 通り:

  最近傍   エディタでズーム < 1 のとき (FlipbookEditor は lowResamplingQuality)
  面積平均  動画ウィンドウ・プレイリスト・サンプルブラウザ・フレーム帯の
           サムネイル (mediumResamplingQuality) のおおよその見え方

トーンの判定は Flipbook.cpp の toneCovers と同じく「キャンバス絶対座標 (x, y)
だけで決まる」関数として書いてある。本実装はこれを C++ に移すだけで済む形。
"""

import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 640, 360
OUT = sys.argv[1] if len(sys.argv) > 1 else "."
INK = (26, 26, 30)       # パレット 1
PAPER = (255, 255, 255)  # パレット 4

FONT_PATH = "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc"
FONT = ImageFont.truetype(FONT_PATH, 15)
FONT_SMALL = ImageFont.truetype(FONT_PATH, 12)
FONT_TITLE = ImageFont.truetype(FONT_PATH, 20)

# ---------------------------------------------------------------------------
# トーン: (x, y) の配列を受けて「塗るか」の bool 配列を返す関数

ys, xs = np.mgrid[0:H, 0:W]


def solid(x, y):
    return np.ones_like(x, dtype=bool)


# 現行 (Flipbook.cpp toneCovers)
def cur_dither50(x, y):
    return ((x + y) & 1) == 0


def cur_dither25(x, y):
    return ((x & 1) == 0) & ((y & 1) == 0)


def cur_stripes(x, y):
    return (y & 2) == 0


# 案A: 現行の模様を 2px ブロック単位に拡大しただけ
def a_dither50(x, y):
    return cur_dither50(x >> 1, y >> 1)


def a_dither25(x, y):
    return cur_dither25(x >> 1, y >> 1)


def a_stripes(x, y):
    return ((y >> 2) & 1) == 0


# 案B/C: 45° の網点。格子ベクトル (n, n), (n, -n) -> タイルは 2n x 2n、
# 網点ピッチ n*sqrt(2) px。スポット関数 cos+cos を閾値で切る
# (50% で市松の菱形になり、それ以上は白い点が縮んでいく古典的な網点)。
def _spot_tile(n):
    t = 2 * n
    ty, tx = np.mgrid[0:t, 0:t] + 0.5
    a = (tx + ty) / t
    b = (tx - ty) / t
    return np.cos(2 * math.pi * a) + np.cos(2 * math.pi * b)


def dot_rank(n):
    """タイル内の各画素の「塗られる順番」(0 が最初)。

    スポット関数の大きい順。同値は最寄りの網点中心から見た角度で順番を
    付け、タイル内の 2 つの網点が同じ形で同時に育つようにする (同じ順位を
    2 画素が持つ)。本実装ではこの表を 12x12 の定数として持てばよい。
    """
    t = 2 * n
    ty, tx = np.mgrid[0:t, 0:t] + 0.5
    s = _spot_tile(n)
    # 最寄りの黒点中心 (格子 (n,n),(n,-n) の点) からの角度
    a = (tx + ty) / t
    b = (tx - ty) / t
    da, db = a - np.round(a), b - np.round(b)
    ang = np.arctan2(db, da)
    keys = sorted({(round(-v, 9), round(g, 9)) for v, g in zip(s.ravel(), ang.ravel())})
    order = {k: i for i, k in enumerate(keys)}
    rank = np.zeros((t, t), dtype=int)
    for y in range(t):
        for x in range(t):
            rank[y, x] = order[(round(-s[y, x], 9), round(ang[y, x], 9))]
    return rank


def dots(n, level):
    rank = dot_rank(n)
    counts = np.bincount(rank.ravel())
    target = level * rank.size
    # 累積がいちばん近くなる順位まで塗る
    cum = np.cumsum(counts)
    k = int(np.argmin(np.abs(cum - target)))
    mask = rank <= k

    def f(x, y):
        return mask[y % (2 * n), x % (2 * n)]

    f.coverage = mask.mean()
    return f


# 45° の線 (万線)。網点と同じピッチ (n*sqrt(2))。斜めの列 (x+y) mod 2n の
# うち先頭の round(level*2n) 本を塗るだけ。
def lines(n, level):
    t = 2 * n
    k = max(1, round(level * t))

    def f(x, y):
        return ((x + y) % t) < k

    f.coverage = k / t
    return f


# 砂目: 2x2 の粒を 64x64 のタイルに固定シードでばらまく。
# 本実装では小さな LCG で同じ表を作れば決定的になる。
def sand(level, grain=2, tile=64, seed=7):
    rng = random.Random(seed)
    cells = tile // grain
    r = np.array([[rng.random() for _ in range(cells)] for _ in range(cells)])
    thr = np.quantile(r, level)
    mask_c = r < thr
    mask = np.kron(mask_c, np.ones((grain, grain), dtype=bool))

    def f(x, y):
        return mask[y % tile, x % tile]

    f.coverage = mask.mean()
    return f


# ---------------------------------------------------------------------------
# 絵: 領域ごとに役割 (light / mid / shadow / dark) を割り当てた地図

def region_map():
    m = np.zeros((H, W), dtype=np.uint8)
    m[(ys < 214) & (xs < 340)] = 1                                     # 空 (薄)
    m[((xs - 195) / 105.0) ** 2 + ((ys - 242) / 20.0) ** 2 <= 1] = 4    # 地面の影 (濃)
    ball = (xs - 190) ** 2 + (ys - 140) ** 2 <= 100 ** 2
    lit = (xs - 166) ** 2 + (ys - 116) ** 2 <= 96 ** 2
    m[ball] = 3                                                        # ボールの影 (やや濃)
    m[ball & lit] = 2                                                  # ボール (中)
    return m


def outline():
    img = Image.new("1", (W, H), 0)
    d = ImageDraw.Draw(img)
    d.line([0, 215, 340, 215], fill=1, width=2)
    d.ellipse([90, 40, 290, 240], outline=1, width=3)
    d.line([340, 0, 340, H], fill=1, width=2)
    return np.array(img).astype(bool)


REGIONS = region_map()
OUTLINE = outline()


def render(roles, swatches):
    """roles: {1..4: tone}, swatches: [(label, tone)] -> (canvas RGB, labels)"""
    ink = np.zeros((H, W), dtype=bool)
    for rid, tone in roles.items():
        ink |= (REGIONS == rid) & tone(xs, ys)
    ink |= OUTLINE

    # 右側にトーン見本
    labels = []
    cols = 3 if len(swatches) > 4 else 2
    sw, sh, gx, gy = 80, 62, 14, 28
    x0, y0 = 358, 14
    for i, (name, tone) in enumerate(swatches):
        cx = x0 + (i % cols) * (sw + gx)
        cy = y0 + (i // cols) * (sh + gy)
        region = np.zeros((H, W), dtype=bool)
        region[cy:cy + sh, cx:cx + sw] = True
        ink |= region & tone(xs, ys)
        labels.append((cx, cy + sh + 2, name))

    rgb = np.where(ink[..., None], np.array(INK, np.uint8), np.array(PAPER, np.uint8)).astype(np.uint8)
    return Image.fromarray(rgb, "RGB"), labels


def draw_labels(img, labels, scale=1):
    d = ImageDraw.Draw(img)
    for x, y, text in labels:
        d.text((x * scale, y * scale), text, fill=(200, 40, 40), font=FONT_SMALL)


# ---------------------------------------------------------------------------
# シート

BG = (236, 236, 240)
FG = (30, 30, 36)


def sheet(title, note, roles, swatches, filename):
    canvas, labels = render(roles, swatches)

    half_n = canvas.resize((W // 2, H // 2), Image.NEAREST)
    half_a = canvas.resize((W // 2, H // 2), Image.BOX)
    q_n = canvas.resize((W // 4, H // 4), Image.NEAREST)
    q_a = canvas.resize((W // 4, H // 4), Image.BOX)
    # 動画 (1280x720) は 2 倍の最近傍。その一部を 2 倍でもう一度拡大して形を見る
    crop = canvas.crop((150, 120, 310, 240)).resize((320, 240), Image.NEAREST)

    pad = 16
    width = pad + W + pad + 320 + pad
    height = 60 + H + 40 + H // 2 + 30 + 30
    out = Image.new("RGB", (width, height), BG)
    d = ImageDraw.Draw(out)
    d.text((pad, 10), title, fill=FG, font=FONT_TITLE)
    d.text((pad, 36), note, fill=(90, 90, 100), font=FONT_SMALL)

    y = 60
    labelled = canvas.copy()
    draw_labels(labelled, labels)
    out.paste(labelled, (pad, y))
    d.text((pad, y + H + 2), "等倍 (キャンバス 640x360 / 動画ではこれを 2 倍)", fill=FG, font=FONT_SMALL)
    out.paste(crop, (pad + W + pad, y))
    d.text((pad + W + pad, y + 242), "動画 2 倍をさらに 2 倍 (網点の形)", fill=FG, font=FONT_SMALL)

    y2 = y + H + 26
    x = pad
    for img, cap in ((half_n, "1/2 最近傍"), (half_a, "1/2 面積平均"),
                     (q_n, "1/4 最近傍"), (q_a, "1/4 面積平均")):
        out.paste(img, (x, y2))
        d.text((x, y2 + img.height + 2), cap, fill=FG, font=FONT_SMALL)
        x += img.width + pad
    out.save(os.path.join(OUT, filename))
    return canvas


def cell_size_sheet(filename):
    """線数 (網点ピッチ) の比較: n = 2, 3, 4, 6, 8 の 25% / 50%"""
    ns = [2, 3, 4, 6, 8]
    levels = [0.10, 0.25, 0.50]
    box = 96
    pad = 14
    col_w = box * 2 + box // 2 + box // 4 + pad * 4
    width = pad + 150 + len(levels) * col_w
    height = 70 + len(ns) * (box + pad + 6)
    out = Image.new("RGB", (width, height), BG)
    d = ImageDraw.Draw(out)
    d.text((pad, 10), "線数 (セル寸法) の比較 — 45° 丸網点", fill=FG, font=FONT_TITLE)
    d.text((pad, 38), "各濃度: 等倍 / 2 倍 (動画) / 1/2 面積平均 / 1/4 面積平均。"
           "ピッチ = n×√2 キャンバス px", fill=(90, 90, 100), font=FONT_SMALL)
    for row, n in enumerate(ns):
        y = 66 + row * (box + pad + 6)
        pitch = n * math.sqrt(2)
        lpi = 640 / pitch
        d.text((pad, y + 20), f"n = {n}  (タイル {2*n}px)", fill=FG, font=FONT)
        d.text((pad, y + 42), f"ピッチ {pitch:.1f}px", fill=(90, 90, 100), font=FONT_SMALL)
        d.text((pad, y + 58), f"幅 640 に {lpi:.0f} 線", fill=(90, 90, 100), font=FONT_SMALL)
        for col, lv in enumerate(levels):
            x = pad + 150 + col * col_w
            if row == 0:
                d.text((x, 50), f"{int(lv*100)}%", fill=FG, font=FONT)
            ink = dots(n, lv)(np.arange(box)[None, :].repeat(box, 0),
                              np.arange(box)[:, None].repeat(box, 1))
            rgb = np.where(ink[..., None], np.array(INK, np.uint8), np.array(PAPER, np.uint8)).astype(np.uint8)
            img = Image.fromarray(rgb, "RGB")
            # 等倍は 1x、隣に 2x (動画で見える大きさ) の左上 1/4
            out.paste(img, (x, y))
            out.paste(img.crop((0, 0, box // 2, box // 2)).resize((box, box), Image.NEAREST),
                      (x + box + pad, y))
            out.paste(img.resize((box // 2, box // 2), Image.BOX), (x + 2 * box + 2 * pad, y))
            out.paste(img.resize((box // 4, box // 4), Image.BOX), (x + 2 * box + box // 2 + 3 * pad, y))
    out.save(os.path.join(OUT, filename))


def overview(canvases, filename):
    """全案を 1/2 と 1/4 (面積平均) で横に並べた一覧"""
    pad = 16
    names = list(canvases.keys())
    width = pad + (W // 2 + pad) * len(names)
    height = 50 + H // 2 + 30 + H // 4 + 30
    out = Image.new("RGB", (width, height), BG)
    d = ImageDraw.Draw(out)
    d.text((pad, 10), "一覧 — 上: 1/2 面積平均、下: 1/4 面積平均", fill=FG, font=FONT_TITLE)
    for i, name in enumerate(names):
        x = pad + i * (W // 2 + pad)
        c = canvases[name]
        out.paste(c.resize((W // 2, H // 2), Image.BOX), (x, 46))
        d.text((x, 46 + H // 2 + 4), name, fill=FG, font=FONT_SMALL)
        out.paste(c.resize((W // 4, H // 4), Image.BOX), (x, 46 + H // 2 + 26))
    out.save(os.path.join(OUT, filename))


def main():
    canv = {}

    canv["現行"] = sheet(
        "現行 — 1px ディザー (dither25 / dither50 / stripes)",
        "空=dither25、ボール=dither50、影=stripes、地面の影=solid。縮小すると灰色かモアレになる。",
        {1: cur_dither25, 2: cur_dither50, 3: cur_stripes, 4: solid},
        [("Solid", solid), ("Dither 50%", cur_dither50), ("Dither 25%", cur_dither25), ("Stripes", cur_stripes)],
        "00-current.png")

    canv["案A 2px ディザー"] = sheet(
        "案A — 現行の模様を 2px ブロックに拡大 (最小変更)",
        "スロットはそのまま 4 つ。判定を (x>>1, y>>1) にするだけ。",
        {1: a_dither25, 2: a_dither50, 3: a_stripes, 4: solid},
        [("Solid", solid), ("粗 50%", a_dither50), ("粗 25%", a_dither25), ("粗 縞", a_stripes)],
        "01-proposal-a.png")

    n = 6
    b = {lv: dots(n, lv) for lv in (0.10, 0.25, 0.50, 0.75)}
    canv["案B 丸網点 n=6"] = sheet(
        "案B (推奨) — 45° 丸網点、タイル 12px (ピッチ 8.5px)、濃度 10/25/50/75%",
        "空=10%、ボール=25%、影=50%、地面の影=75%。キャンバス座標固定。",
        {1: b[0.10], 2: b[0.25], 3: b[0.50], 4: b[0.75]},
        [("Solid", solid), ("10%", b[0.10]), ("25%", b[0.25]), ("50%", b[0.50]), ("75%", b[0.75])],
        "02-proposal-b.png")

    l25, l50 = lines(n, 0.25), lines(n, 0.50)
    s25, s50 = sand(0.25), sand(0.50)
    canv["案C 網点+線+砂目"] = sheet(
        "案C — 案B の網点に、線 (45° 万線) と砂目 (2px 粒) を追加",
        "空=砂目25%、ボール=網点25%、影=線50%、地面の影=網点75%。形 3 種 x 濃度。",
        {1: s25, 2: b[0.25], 3: l50, 4: b[0.75]},
        [("網点10%", b[0.10]), ("網点25%", b[0.25]), ("網点50%", b[0.50]),
         ("線25%", l25), ("線50%", l50), ("網点75%", b[0.75]),
         ("砂目25%", s25), ("砂目50%", s50), ("Solid", solid)],
        "03-proposal-c.png")

    cell_size_sheet("04-cell-size.png")
    overview(canv, "05-overview.png")

    for name, f in (("dots n=6", b), ):
        for lv, t in f.items():
            print(f"{name} {lv:.2f}: coverage {t.coverage:.3f}")
    print(f"lines 25/50: {l25.coverage:.3f} {l50.coverage:.3f}; sand 25/50: {s25.coverage:.3f} {s50.coverage:.3f}")


if __name__ == "__main__":
    main()
