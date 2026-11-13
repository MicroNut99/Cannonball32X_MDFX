#!/usr/bin/env python3
# rows_video.py <video> <first frame> <last frame> <out prefix>
# Close-ups with the two status rows in view: each frame is registered to game pixels by the rows' own text (its
# constant labels, drawn here with the game's font), then the picture's words on the lines just above the rows are
# compared with the frames before and after: a word that is different for one picture only is a stray word.
import sys, re, cv2, numpy as np, json
vid, f0, f1, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
SC = 6                                    # template pixels a game pixel
L0, L1 = 150, 208                         # the picture's lines looked at

src = open('/home/claude/cannonballcd32x/port/32x/font8x8.h').read()
rows = re.findall(r'\{\s*((?:0x[0-9A-Fa-f]+\s*,?\s*){8})\}', src)
font = [[int(v, 16) for v in re.findall(r'0x[0-9A-Fa-f]+', r)] for r in rows]

def draw(text, mask_cols):
    img = np.zeros((8, 320), np.float32); m = np.zeros((8, 320), np.uint8)
    for c, ch in enumerate(text[:40]):
        g = font[ord(ch) - 0x20] if 0 <= ord(ch) - 0x20 < len(font) else font[0]
        for y in range(8):
            for x in range(8):
                if g[y] & (0x80 >> x): img[y, c * 8 + x] = 1
        if c in mask_cols: m[:, c * 8:c * 8 + 8] = 1
    return img, m

# the constant cells of the two rows (labels, and the spaces before them)
up = "SEND      W.FPGA      W.COPY      E   /  "
lo = "FPS    LOGIC      FPGA       P  PL35840  "
upc = set(list(range(0, 4)) + list(range(9, 16)) + list(range(21, 28)) + [33, 34, 38])
loc = set(list(range(0, 3)) + list(range(6, 12)) + list(range(17, 22)) + [27, 28] + list(range(30, 38)))
a, am = draw(up, upc); b, bm = draw(lo, loc)
T = np.vstack([a, b]); TM = np.vstack([am, bm])
T = cv2.resize(T, (320 * SC, 16 * SC), interpolation=cv2.INTER_NEAREST)
TM = cv2.resize(TM, (320 * SC, 16 * SC), interpolation=cv2.INTER_NEAREST)
Tb = cv2.GaussianBlur(T, (0, 0), 2.0)

def coarse(gray):
    # the text band: bright pixels on black in the lower part
    h, w = gray.shape
    br = gray > 170
    dark = gray < 60
    rowsum = br.sum(axis=1)
    # rows of the frame that are mostly black with some white: the status rows
    cand = np.flatnonzero((dark.sum(axis=1) > 0.45 * w) & (rowsum > 0.04 * w))
    if len(cand) < 30: return None
    # the longest run
    runs = np.split(cand, np.flatnonzero(np.diff(cand) > 6) + 1)
    r = max(runs, key=len)
    if len(r) < 40: return None
    y0, y1 = r[0], r[-1]
    cols = np.flatnonzero(br[y0:y1 + 1].sum(axis=0) > 2)
    if len(cols) < 100: return None
    x0, x1 = cols[0], cols[-1]
    return x0, x1, y0, y1

cap = cv2.VideoCapture(vid); cap.set(cv2.CAP_PROP_POS_FRAMES, f0)
Ws = {}; Hs = {}; quality = {}
for f in range(f0, f1 + 1):
    ok, im = cap.read()
    if not ok: break
    gray = im.max(axis=2)
    c = coarse(gray)
    if c is None: continue
    x0, x1, y0, y1 = c
    # template -> video, first guess: the text spans the template's width (the upper row ends at col 40) and its 15 lines
    sx = (x1 - x0 + 1) / (320.0 * SC - 2 * SC); sy = (y1 - y0 + 1) / (15.0 * SC)
    Hm = np.float32([[sx, 0, x0 - sx * SC * 0.5], [0, sy, y0 - sy * SC * 0.5], [0, 0, 1]])
    g = cv2.GaussianBlur((gray.astype(np.float32) / 255.0), (0, 0), 2.0)
    # (the mask is in the frame's space: the constant cells, as the first guess places them, a little wider)
    im_mask = cv2.warpPerspective(TM, Hm, (gray.shape[1], gray.shape[0]), flags=cv2.INTER_NEAREST)
    im_mask = cv2.dilate(im_mask, np.ones((9, 9), np.uint8))
    try:
        cc, Hm = cv2.findTransformECC(Tb, g, Hm, cv2.MOTION_HOMOGRAPHY,
                                      (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 200, 1e-6), im_mask, 5)
    except cv2.error:
        continue
    if cc < 0.80: continue
    quality[f] = float(cc); Hs[f] = Hm
    # the picture's lines L0..L1-1 in game space, SC samples a pixel: template y = (line - 208) * SC
    A = np.float32([[1, 0, 0], [0, 1, (L0 - 208) * SC], [0, 0, 1]])
    wp = cv2.warpPerspective(im, Hm @ A, (320 * SC, (L1 - L0) * SC), flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP)
    g6 = wp.astype(np.float32).reshape(L1 - L0, SC, 160, 2 * SC, 3)[:, 1:SC - 1, :, 2:2 * SC - 2, :].mean(axis=(1, 3))
    Ws[f] = g6
print('frames registered: %d of %d; ECC %.3f median' % (len(Ws), f1 - f0 + 1, np.median(list(quality.values())) if quality else 0))
fs = sorted(Ws)
np.save(out + '_stack.npy', np.stack([Ws[f] for f in fs]).astype(np.uint8)); json.dump(fs, open(out + '_frames.json', 'w'))
ev = []
for f in fs:
    if f - 2 not in Ws or f + 2 not in Ws: continue
    a, c, b = Ws[f - 2], Ws[f], Ws[f + 2]
    # stands out of its own surroundings: the words 2 and 3 to the left and right, and the same word 2 lines up and down
    pad = np.pad(c, ((2, 2), (3, 3), (0, 0)), mode='edge')
    nb = np.stack([pad[2:-2, 0:-6], pad[2:-2, 1:-5], pad[2:-2, 5:-1], pad[2:-2, 6:], pad[0:-4, 3:-3], pad[4:, 3:-3]])
    med = np.median(nb, axis=0)
    spread = np.abs(nb - med).max(axis=(0, 3))
    loc = np.abs(c - med).max(axis=2)
    d1 = np.abs(c - a).max(axis=2); d2 = np.abs(c - b).max(axis=2); d3 = np.abs(a - b).max(axis=2)
    hit = (loc > 70) & (spread < 40) & (d1 > 60) & (d2 > 60) & (d3 < 35)
    ys, ks = np.nonzero(hit)
    for y, k in zip(ys, ks):
        ev.append((int(f), int(y + L0), int(k), [int(v) for v in c[y, k][::-1]], [int(v) for v in med[y, k][::-1]]))
json.dump(ev, open(out + '.json', 'w'))
print('stray words (one picture long): %d' % len(ev))
if fs:
    f = fs[len(fs) // 2]
    cv2.imwrite(out + '_mid.png', cv2.resize(Ws[f].astype(np.uint8), (1920, (L1 - L0) * 12), interpolation=cv2.INTER_NEAREST))
