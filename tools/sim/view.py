#!/usr/bin/env python3
"""Pictures of a run for people: what the headset shows, on top of the made-up room, and the room from a corner with the headset in it.
Started by headset.py: view.py <folder of the run> <folder for live pictures, or -> <folder for videos, or ->
Live: keeps first-person.jpg and external.jpg up to date, as many a second as the file `rate` next to that folder says (1 to 30).
It is a program of its own, with its own place in the shared file with pictures, and skips pictures when it can't keep up."""
import fcntl, json, os, pathlib, subprocess as sp, sys, threading, time
import cv2, numpy as np
from headset import Capture, rotate


RAYS = {}; SMALL = 360, 405                             # live pictures: small, and only as many as the page asks for
def corner(room, moves, size=(640, 360)):
    """the room from a high corner: headset, what it looks at, controllers"""
    cp = room.cp; w, t = size; eye = np.array([2.05, 2.4, 1.85]); f = np.array([-.35, .75, -1.0])-eye; f /= np.linalg.norm(f); r = np.cross(f, [0, 1, 0]); r /= np.linalg.norm(r); u = np.cross(r, f); k = t/2/np.tan(.62)
    if RAYS.get('for') != (size, room.yaw): y, x = np.mgrid[:t, :w]; d = f+((x-w/2+.5)/k)[..., None]*r+((t/2-y-.5)/k)[..., None]*u; RAYS.update({'for': (size, room.yaw), 'rays': cp.asarray(room.to_headset(d)-room.shift, 'f4')})
    im = np.ascontiguousarray((room.draw(room.to_headset(eye), RAYS['rays'])[0][..., ::-1]*255).astype('u1').get())
    def at(p): q = room.to_room(p)-eye; z = np.maximum(q@f, .05); return np.stack([q@r/z*k+w/2, t/2-q@u/z*k], -1)
    head, look, hands = moves[:3], moves[3:7], [(moves[7:10], moves[10:14]), (moves[14:17], moves[17:21])]
    def line(a, b, c, n=1): (ax, ay), (bx, by) = at(np.array([a, b])).round().astype(int).tolist(); cv2.line(im, (ax, ay), (bx, by), c, n, cv2.LINE_AA)
    end = [head+rotate(look, v) for v in ((-.8, .7, -.9), (.8, .7, -.9), (.8, -.9, -.9), (-.8, -.9, -.9))]; q = at(np.array([head, *end])).round().astype(int); shade = im.copy()
    for i in range(4): cv2.fillConvexPoly(shade, q[[0, 1+i, 1+(i+1) % 4]], (90, 220, 255), cv2.LINE_AA)
    im = cv2.addWeighted(shade, .18, im, .82, 0)
    for i in range(4): line(head, end[i], (90, 220, 255)); line(end[i], end[(i+1) % 4], (90, 220, 255))
    c = at(np.array([head+rotate(look, (sx*.09, sy*.05, sz*.05)) for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)])).astype('f4'); cv2.fillConvexPoly(im, cv2.convexHull(c.round().astype(int)), (245, 245, 245), cv2.LINE_AA)
    for (p, q), c in zip(hands, ((120, 255, 120), (120, 160, 255))): line(p, p+rotate(q, (0, 0, -.12)), c, 4)
    return im


def put(folder, name, im): t = folder/f'.{name}.{os.getpid()}'; t.write_bytes(cv2.imencode('.jpg', im, [cv2.IMWRITE_JPEG_QUALITY, 82])[1].tobytes()); t.replace(folder/name)
def rate(folder):
    try: n = int((folder.parent/'rate').read_text())
    except (OSError, ValueError): return 1
    return n if 1 <= n <= 30 else 1
class Video:
    """30 pictures a second, on the graphics card. The last picture is repeated when one is late, so the video keeps the right speed"""
    def __init__(s, path, size): w, h = size; s.n = 0; s.start = time.time(); s.p = sp.Popen(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'bgr24', '-s', f'{w}x{h}', '-r', '30', '-i', '-', '-vf', 'format=yuv420p', '-c:v', 'h264_nvenc', '-preset', 'p5', '-cq', '21', '-movflags', '+frag_keyframe+empty_moov', path], stdin=sp.PIPE)
    def add(s, im):
        while s.n < (time.time()-s.start)*30: s.p.stdin.write(im.tobytes()); s.n += 1
    def close(s): s.p.stdin.close(); s.p.wait()


def main(run, live, record):
    import signal; from test import BOX; run = pathlib.Path(run); real = (run/'real').exists(); live = None if live == '-' else pathlib.Path(live); record = None if record == '-' else pathlib.Path(record); stop = []; signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    if live:                                                       # several tests can run: one at a time shows its pictures, the others cost nothing
        live.mkdir(parents=True, exist_ok=True); lock = open(live/'.writer', 'w')
        while not stop:
            try: fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB); break
            except OSError:
                if record: live = None; break
                time.sleep(.3)
    if stop: return
    from room import Room, see; cv2.setNumThreads(1); room = Room({k[4:]: v for k, v in BOX.items() if k != 'box_enabled'}); note = run/'room.json'; placed = None; capture = Capture(run/'capture', 1); moves = np.memmap(run/'moves', float, 'r', shape=21); video = {}
    k = drawn = 0; asked = 0; hz = 1; cost = 0; begun = time.time(); name = run.name+('-REAL-SCAN' if real else '-made-up-room'); last = None; shown = 0
    def first(p, a): return (a[..., :3]+(255-a[..., 3:].astype(int))*np.array([.33, .36, .34])).clip(0, 255).astype('u1')[..., ::-1] if real else (see(room, p, 0, app=a)[..., ::-1]*255).astype('u1').get()
    while not stop:
        t = time.time()
        if t-asked > 1: asked = t; hz = 30 if record else rate(live)
        if note.exists() and note.stat().st_mtime_ns != placed: placed = note.stat().st_mtime_ns; yaw, *shift = json.loads(note.read_text()); room.place(yaw, shift); last = None
        try: p = capture.picture(2, ahead=bool(record))
        except AssertionError: continue
        now = moves.copy()
        if record:                                                 # full size, every picture
            (video.get(1) or video.setdefault(1, Video(record/f'{name}-first-person.mp4', (960, 1080)))).add(np.ascontiguousarray(first(p, p.eye(0))))
            if not real and (k % 2 == 0 or cost < .8/hz): (video.get(2) or video.setdefault(2, Video(record/f'{name}-external.mp4', (1280, 720)))).add(corner(room, now, (1280, 720)))
        if live and t-shown > .9/rate(live):
            a = cv2.resize(p.eye(0), SMALL, interpolation=cv2.INTER_AREA)
            if last is None or not np.array_equal(now, last[1]) or not np.array_equal(a, last[0]):      # nothing new: nothing to draw
                last = a, now; drawn += 1; put(live, 'first-person.jpg', first(p, a))
                if not real: put(live, 'external.jpg', corner(room, now, (400, 225)))
            shown = t
        k += 1; cost = .9*cost+.1*(time.time()-t); time.sleep(max(0, t+1/hz-time.time()))
    for v in video.values(): v.close()
    (run/'view.json').write_text(json.dumps(dict(pictures=k, drawn=drawn, per_second=round(k/(time.time()-begun), 1), seconds_each=round(cost, 4))))
if __name__ == '__main__': main(*sys.argv[1:])
