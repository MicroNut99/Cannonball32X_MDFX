#!/usr/bin/env python3
"""blink_video.py - which game pixels change in a close-up video of a STILL scene (a phone filming the TV).

    python3 blink_video.py <video> <start seconds> <frames> <reference.ppm> <out folder>

The reference is the same scene as a 320 x 224 picture from the PC bench (port/orfx/fx_host OUTRUN.PAK <frames>
<folder> writes one every 60 frames: fxNNNNN.ppm). It only gives the geometry - the people may be in another pose.

What it does (FINDINGS.md, "Run 11: blinking pixels" - how the wrong words were found, 12 Nov 2026):
  1. the frames of the video from <start> (60 = 2 s is enough; the scene must not scroll);
  2. each frame registered to the middle one: frame to frame first (phase correlation + ECC, affine), then each
     against the middle frame (ECC, homography). A handheld phone drifts 2-8 camera pixels a frame: comparing
     frames without this shows every edge and nothing else;
  3. the camera's picture mapped onto the game's pixels (SIFT features against the reference, RANSAC homography) -
     a game pixel must be 5 camera pixels or more (zoom in);
  4. every game pixel's colour in every frame (the middle 3/5 of the pixel), its median over the frames, and the
     frames where it is far from the median (55 of 255 in a channel). Frames where more than 80 pixels differ
     are left out (the phone's exposure stepping).
Prints each changing pixel: x, y, how many frames, its byte and word in the picture (y * 320 + x; a word is two
pixels), the word within every 1,024 - wrong WORDS at the same places of every 1,024 are the cart bus, not the
drawing. Fine dither (the palms) flips between its two greens as the registration moves by a fraction of a pixel:
pixels whose colours differ only in one channel by about 60 are that, not the console.
Needs: opencv-python (cv2), numpy. Writes med.jpg (the registered median), game.png (the game's pixels, x4),
events.txt. No game data is written anywhere else: keep the out folder out of the repository."""
import sys, os
import numpy as np
import cv2

def main():
    if len(sys.argv) < 6:
        print(__doc__); return 1
    vid, t0, n, ref, out = sys.argv[1], float(sys.argv[2]), int(sys.argv[3]), sys.argv[4], sys.argv[5]
    os.makedirs(out, exist_ok=True)
    cap = cv2.VideoCapture(vid); cap.set(cv2.CAP_PROP_POS_MSEC, t0 * 1000)
    fr = []
    for _ in range(n):
        ok, f = cap.read()
        if not ok: break
        fr.append(f)
    n = len(fr); H, W = fr[0].shape[:2]
    g = [cv2.cvtColor(f, cv2.COLOR_BGR2GRAY).astype(np.float32) for f in fr]
    crit = (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 200, 1e-7)
    acc = np.eye(3); Ms = [acc.copy()]
    for i in range(1, n):                       # frame to frame, chained
        (dx, dy), _ = cv2.phaseCorrelate(g[i - 1], g[i])
        M = np.array([[1, 0, dx], [0, 1, dy]], dtype=np.float32)
        try: _, M = cv2.findTransformECC(cv2.GaussianBlur(g[i - 1], (0, 0), 1.5), cv2.GaussianBlur(g[i], (0, 0), 1.5), M, cv2.MOTION_AFFINE, crit, None, 5)
        except cv2.error: pass
        acc = acc @ np.vstack([M, [0, 0, 1]]).astype(np.float64); Ms.append(acc.copy())
    R = n // 2
    refb = cv2.GaussianBlur(g[R], (0, 0), 1.0)
    crit = (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 300, 1e-8)
    w = []; ccs = []
    for i in range(n):                          # each against the middle frame
        T = (Ms[i] @ np.linalg.inv(Ms[R])).astype(np.float32)
        try: cc, T = cv2.findTransformECC(refb, cv2.GaussianBlur(g[i], (0, 0), 1.0), T, cv2.MOTION_HOMOGRAPHY, crit, None, 5)
        except cv2.error: cc = -1
        ccs.append(cc)
        w.append(cv2.warpPerspective(fr[i], T, (W, H), flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP))
    w = np.array(w)
    print('registered: the worst correlation with the middle frame %.4f (0.995 or more is good)' % min(ccs))
    med = np.median(w, axis=0).astype(np.uint8)
    cv2.imwrite(out + '/med.jpg', med)
    pc = cv2.imread(ref); S = 6
    pcb = cv2.GaussianBlur(cv2.resize(pc, None, fx=S, fy=S, interpolation=cv2.INTER_NEAREST), (0, 0), 1.5)
    sift = cv2.SIFT_create(12000)
    k1, d1 = sift.detectAndCompute(cv2.cvtColor(med, cv2.COLOR_BGR2GRAY), None)
    k2, d2 = sift.detectAndCompute(cv2.cvtColor(pcb, cv2.COLOR_BGR2GRAY), None)
    m = cv2.BFMatcher().knnMatch(d1, d2, k=2)
    good = [a for a, b in m if a.distance < 0.75 * b.distance]
    src = np.float32([k1[q.queryIdx].pt for q in good]); dst = np.float32([k2[q.trainIdx].pt for q in good]) / S
    Hm, mask = cv2.findHomography(src, dst, cv2.RANSAC, 1.0)
    print('the game\'s pixels: %d features matched, %d agree (a few hundred or more is good)' % (len(good), int(mask.sum())))
    inv = np.linalg.inv(Hm)
    def g2c(x, y):
        p = inv @ np.array([x, y, 1.0]); return p[:2] / p[2]
    print('a game pixel is %.1f x %.1f camera pixels' % (np.linalg.norm(g2c(161, 112) - g2c(160, 112)), np.linalg.norm(g2c(160, 113) - g2c(160, 112))))
    S = 5; Hs = np.diag([S, S, 1.0]) @ Hm
    G = []
    for i in range(n):
        q = cv2.warpPerspective(w[i], Hs, (320 * S, 224 * S), flags=cv2.INTER_LINEAR).astype(np.float32)
        G.append(q.reshape(224, S, 320, S, 3)[:, 1:4, :, 1:4, :].mean(axis=(1, 3)))
    G = np.array(G)
    ones = cv2.warpPerspective(np.full((H, W), 255, np.uint8), Hs, (320 * S, 224 * S)).reshape(224, S, 320, S).min(axis=(1, 3)) > 250
    vis = cv2.erode(ones.astype(np.uint8), np.ones((9, 9), np.uint8)).astype(bool)
    gm = np.median(G, axis=0)
    dev = np.abs(G - gm).max(axis=3); dev[:, ~vis] = 0
    cv2.imwrite(out + '/game.png', cv2.resize(gm.astype(np.uint8), None, fx=4, fy=4, interpolation=cv2.INTER_NEAREST))
    ys, xs = np.where(vis)
    print('in the picture: x %d-%d, y %d-%d (%d game pixels)' % (xs.min(), xs.max(), ys.min(), ys.max(), vis.sum()))
    used = [i for i in range(n) if (dev[i] > 40).sum() <= 80]
    ev = {}
    for i in used:
        yy, xx = np.where(dev[i] > 55)
        for y, x in zip(yy, xx): ev.setdefault((int(x), int(y)), []).append(i)
    print('%d of %d frames used; %d pixels change\n' % (len(used), n, len(ev)))
    lines = []
    for (x, y), fl in sorted(ev.items(), key=lambda t: (-len(t[1]), t[0][1], t[0][0])):
        a = y * 320 + x
        c = G[fl[0], y, x][::-1]; mc = gm[y, x][::-1]
        one = np.abs(c - mc); dither = one.max() < 75 and np.sort(one)[1] < 25
        lines.append('x %3d y %3d  %2d frames  byte 0x%05X  word 0x%04X  word of 1,024: 0x%03X  rgb %3d %3d %3d instead of %3d %3d %3d%s  frames %s'
                     % (x, y, len(fl), a, a >> 1, (a >> 1) & 0x3FF, c[0], c[1], c[2], mc[0], mc[1], mc[2],
                        '  (one channel only: dither?)' if dither else '', ' '.join(map(str, fl[:12]))))
    open(out + '/events.txt', 'w').write('\n'.join(lines) + '\n')
    print('\n'.join(lines[:60]))
    return 0

if __name__ == '__main__':
    sys.exit(main())
