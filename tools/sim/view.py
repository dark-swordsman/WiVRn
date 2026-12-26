"""Pictures of a run for people: what the headset shows, on top of the made-up room, and the room from a corner with the headset in it.
Watching only takes extra pictures of the headset; it never touches the head, the buttons or the app."""
import fcntl, os, pathlib, threading, time
import cv2, numpy as np
from headset import rotate


def corner(room, h, paint=(), size=(640, 360)):
    """the room from a high corner: headset, what it looks at, controllers, and the squares painted so far"""
    cp = room.cp; w, t = size; eye = np.array([2.05, 2.4, 1.85]); f = np.array([-.35, .75, -1.0])-eye; f /= np.linalg.norm(f); r = np.cross(f, [0, 1, 0]); r /= np.linalg.norm(r); u = np.cross(r, f); k = t/2/np.tan(.62)
    y, x = np.mgrid[:t, :w]; d = f+((x-w/2+.5)/k)[..., None]*r+((t/2-y-.5)/k)[..., None]*u; im = (room.draw(room.to_headset(eye), cp.asarray(room.to_headset(d)-room.shift, 'f4'))[0].get()*255).astype('u1')[..., ::-1].copy()
    def at(p): q = room.to_room(p)-eye; z = np.maximum(q@f, .05); return np.stack([q@r/z*k+w/2, t/2-q@u/z*k], -1)
    if len(paint):
        a = np.asarray(paint, float); q = at(a[:, :3]/100); ok = (room.to_room(a[:, :3]/100)-eye)@f > .1
        for (px, py), kind in zip(q[ok].astype(int), a[ok, 3].astype(int)): cv2.circle(im, (int(px), int(py)), 1, [(150, 70, 0), (200, 90, 0), (230, 110, 0), (255, 140, 0), (230, 230, 0), (0, 130, 210)][min(kind, 5)], -1)
    with h.lock: head, look, hands = h.head.copy(), h.look.copy(), [(x.pos.copy(), x.rot.copy()) for x in (h.left, h.right)]
    def line(a, b, c, n=1): (ax, ay), (bx, by) = at(np.array([a, b])).round().astype(int).tolist(); cv2.line(im, (ax, ay), (bx, by), c, n, cv2.LINE_AA)
    end = [head+rotate(look, v) for v in ((-.8, .7, -.9), (.8, .7, -.9), (.8, -.9, -.9), (-.8, -.9, -.9))]; q = at(np.array([head, *end])).round().astype(int); shade = im.copy()
    for i in range(4): cv2.fillConvexPoly(shade, q[[0, 1+i, 1+(i+1) % 4]], (90, 220, 255), cv2.LINE_AA)
    im = cv2.addWeighted(shade, .18, im, .82, 0)
    for i in range(4): line(head, end[i], (90, 220, 255)); line(end[i], end[(i+1) % 4], (90, 220, 255))
    c = at(np.array([head+rotate(look, (sx*.09, sy*.05, sz*.05)) for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)])).astype('f4'); cv2.fillConvexPoly(im, cv2.convexHull(c.round().astype(int)), (245, 245, 245), cv2.LINE_AA)
    for (p, q), c in zip(hands, ((120, 255, 120), (120, 160, 255))): line(p, p+rotate(q, (0, 0, -.12)), c, 4)
    return im


class Live:
    """Keeps first-person.jpg and external.jpg in a folder up to date. When several tests run, one at a time writes"""
    def __init__(s, h, folder, room=None, every=.3): s.h, s.folder, s.room, s.every = h, pathlib.Path(folder), room, every; s.folder.mkdir(parents=True, exist_ok=True); threading.Thread(target=s.run, daemon=True).start()
    def put(s, name, im): t = s.folder/f'.{name}.{os.getpid()}'; t.write_bytes(cv2.imencode('.jpg', im, [cv2.IMWRITE_JPEG_QUALITY, 82])[1].tobytes()); t.replace(s.folder/name)
    def run(s):
        lock = open(s.folder/'.writer', 'w')
        while not s.h.closed:
            try: fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB); break
            except OSError: time.sleep(.5)
        k = 0
        while not s.h.closed:
            try:
                if s.room is None: s.room = made_up()
                from room import see
                s.put('first-person.jpg', cv2.resize((see(s.room, s.h.picture(), 0).get()[..., ::-1]*255).astype('u1'), (640, 720), interpolation=cv2.INTER_AREA))
                if k % 2 == 0: s.put('external.jpg', corner(s.room, s.h, s.h.__dict__.get('painted', ())))
            except AssertionError: pass                                            # no picture yet, or the app has stopped
            k += 1; time.sleep(s.every)
def made_up():
    from room import Room; from test import BOX; return Room({k[4:]: v for k, v in BOX.items() if k != "box_enabled"})
