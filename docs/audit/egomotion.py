# Per-frame camera motion from the background: median LK flow of corner features above the lower-third banner.
# Output: frame t dx dy n_inliers cut   (dx>0: background slides right = camera turns left)
import cv2, numpy as np, sys
cap = cv2.VideoCapture(sys.argv[1]); fps = cap.get(cv2.CAP_PROP_FPS)
ok, prev = cap.read(); H, W = prev.shape[:2]
mask = np.zeros((H, W), np.uint8); mask[:int(0.70*H), :] = 255   # banner occupies the bottom ~25%
pg = cv2.cvtColor(prev, cv2.COLOR_BGR2GRAY); i = 1
out = open(sys.argv[2], 'w'); out.write('frame,t,dx,dy,n,cut,mad\n')
while True:
    ok, fr = cap.read()
    if not ok: break
    g = cv2.cvtColor(fr, cv2.COLOR_BGR2GRAY)
    cut = 0; dx = dy = 0.0; n = 0; mad = 0
    diff = cv2.absdiff(g[:int(0.7*H)], pg[:int(0.7*H)]).mean()
    p0 = cv2.goodFeaturesToTrack(pg, 300, 0.01, 8, mask=mask)
    if p0 is not None and len(p0) > 20:
        p1, st, err = cv2.calcOpticalFlowPyrLK(pg, g, p0, None, winSize=(21, 21), maxLevel=3)
        st = st.ravel() == 1
        d = (p1 - p0).reshape(-1, 2)[st]
        if len(d) > 20:
            med = np.median(d, axis=0); r = np.abs(d - med).max(axis=1)
            inl = d[r < 1.0]
            n = len(inl)
            if n > 15: dx, dy = np.median(inl, axis=0)
            mad = float(np.median(r))
    if n < 15 or diff > 40: cut = 1
    out.write(f'{i},{i/fps:.4f},{dx:.3f},{dy:.3f},{n},{cut},{mad:.2f}\n')
    pg = g; i += 1
