# Several boxes, layouts, finding the room, sharing (piano12)
def one(name, x, y, z, yaw=0., width=.4, depth=.3, **k): return dict(dict(name=name, enabled=True, one_sided=False, piano=name == 'Piano', anchored=True, x=x, y=y, z=z, yaw=yaw, width=width, depth=depth, above=.25, below=.05, front=.1, sides=.03), **k)
def layouts(*l, active=0, room=(0., 0., 0., 0.)): return dict(box_enabled=True, box_layout=active, box_layouts=[dict(name=f'Layout {i+1}', boxes=b) for i, b in enumerate(l)], box_room=dict(zip(('name', 'yaw', 'x', 'y', 'z'), ('roomA', *room))))
def boxes(h): c = h.config(); return {b['name']: b for b in c['box_layouts'][c['box_layout']]['boxes']}
def check_boxes(h, name, want):
    """the real room shows in exactly these boxes"""
    import cv2; p = save(h, name); c = np.s_[4:-4, 4:-4]
    for e in (0, 1):
        got = p.eye(e)[..., 3]; m = [in_box(p, e, b, 1)[0] for b in want]; every = np.any(m, 0) if m else np.zeros(got.shape, bool); outside = cv2.distanceTransform((~every).astype('u1'), cv2.DIST_L2, 5) if m else np.full(got.shape, 99); inside = np.any([cv2.distanceTransform(k.astype('u1'), cv2.DIST_L2, 5) > 11 for k in m], 0) if m else every
        wrong = ((outside > 2) & (got < 250))[c].mean(), (inside & (got > 5))[c].mean(); check(all(k.mean() > .003 for k in m), f'{name}, eye {e}: {len(m)} boxes in view'); check(max(wrong) < 2e-4, f'{name}, eye {e}: the real room shows in them and nowhere else (wrong: {wrong[0]*100:.3f} % outside, {wrong[1]*100:.3f} % inside)')
def moved(b, yaw, x, y, z): c, s = math.cos(yaw), math.sin(yaw); return dict(b, x=b['x']*c+b['z']*s+x, y=b['y']+y, z=-b['x']*s+b['z']*c+z, yaw=math.remainder(b['yaw']+yaw, 2*math.pi))
def near_box(a, b, what, tolerance=2e-3): near([a[k] for k in ('x', 'y', 'z', 'width', 'depth', 'above')]+[0], [b[k] for k in ('x', 'y', 'z', 'width', 'depth', 'above')]+[math.remainder(a['yaw']-b['yaw'], 2*math.pi)], tolerance, what)
def state(h, room='roomA', pid='-'): h.tell('debug.roomscan.state', f'{int(time.time())} {room} {pid}')
def answer(h, q, place, piano): i = int(q[2])//1000000; h.tell('debug.roomscan.place', f'{i} roomA '+' '.join(f'{v:.5f}' for v in place)); h.tell('debug.roomscan.box', f'{i} '+' '.join(f"{piano[k]:.5f}" for k in ('x', 'y', 'z', 'yaw', 'width', 'depth')))
START = r'scanrec start (\d+) (\d+) (\d+) (\d+) (\d+) (\w+)'
SET = [one('Piano', 0, .75, -.9, .1, 1.), one('Left', -.8, 1.1, -1.2, .4), one('Right', .8, 1.2, -1.3, -.4), one('Top', 0, 1.7, -1.5)]

@test
def boxes_eight():
    """one, four and eight boxes are cut out, also when some overlap or are out of view"""
    more = [one(f'B{k}', -.9+.45*k, .4, -1.6-.2*(k % 2), .3*k) for k in range(3)]+[one('Behind', 0, 1, 2)]; h = ready(layouts([*SET, *more])); check(bool(h.seen(r'scanheight \S+')), 'the height setting is in the log')
    h.move(.3, head=[0, 1.6, .7], look=(0, -10)); time.sleep(.6); check_boxes(h, 'eight', [*SET, *more[:3]]); h.move(.3, head=[0, 1.6, .7], look=(50, -5)); time.sleep(.6); p = save(h, 'left'); h.move(.3, head=[0, 1.8, .6], look=(180, -20)); time.sleep(.6); check_boxes(h, 'behind', [more[3]]); h.move(.3, look=(90, 40)); time.sleep(.6); check_boxes(h, 'none', [])

@test
def boxes_off_and_layouts():
    """a box that is switched off is not shown, and only the chosen layout is"""
    h = ready(layouts([SET[0], dict(SET[1], enabled=False)], [SET[2], SET[3]])); h.move(.3, head=[0, 1.6, .7], look=(0, -10)); time.sleep(.6); check_boxes(h, 'first', [SET[0]])
    h.move(.3, look=(0, 0)); page(h, 'Boxes'); h.click('##box_layout'); time.sleep(.3); h.click('Layout 2'); time.sleep(.5); check(h.config()['box_layout'] == 1, 'layout 2 is chosen in the menu'); h.menu(); h.move(.3, look=(0, -10)); time.sleep(.8); check_boxes(h, 'second', SET[2:4]); h.move(.3, look=(0, 0))
    m = h.mark(); h.menu(); h.wait('Switch tab from hidden', m); time.sleep(.3); h.show('Copy to a new layout', (900, 600)); h.click('Copy to a new layout'); time.sleep(.4); c = h.config(); check(c['box_layout'] == 2 and len(c['box_layouts'][2]['boxes']) == 2, 'a copy is a third layout')
    h.show('Remove this layout', (900, 600)); h.click('Remove this layout'); time.sleep(.2); check(len(h.config()['box_layouts']) == 3, 'asks first'); h.click('Press again to remove'); time.sleep(.4); check(len(h.config()['box_layouts']) == 2, 'then removes it')

@test
def box_one_sided():
    """a box that shows only from the front"""
    b = SET[0]; h = ready(layouts([dict(b, one_sided=True), SET[3]])); time.sleep(5); h.move(.3, head=[0, 1.7, .6], look=(0, -10)); time.sleep(.6); check_boxes(h, 'front', [b, SET[3]]); h.move(1, head=[1.4, 1.6, -.6], look=(80, -25)); time.sleep(.6); p = save(h, 'side'); h.move(1, head=[0, 1.7, -2.6], look=(180, -10)); time.sleep(.6); check_boxes(h, 'back', [SET[3]]); h.move(1, head=[0, 1.7, .6], look=(0, -10)); time.sleep(.6); check_boxes(h, 'front_again', [b, SET[3]])

@test
def old_settings():
    """the box of piano11 stays where it is, gets a name, and a second one can be added"""
    old = {k[4:]: v for k, v in BOX.items() if k != 'box_enabled'}; h = ready(BOX); h.move(.3, head=[0, 1.6, .5], look=(0, -25)); time.sleep(.6); check_boxes(h, 'before', [old]); h.move(.3, look=(0, 0)); page(h, 'Boxes'); h.click('Mark a new box'); h.wait('to foveation_settings'); h.move(.3, look=(0, -10))
    for q in ([-.2, 1.5, -.5], [.2, 1.5, -.5], [0, 1.5, -.7]): h.move(.3, right=q, right_rot=quat(0, -30)); time.sleep(.2); h.press('right', 'a')
    time.sleep(.2); h.press('right', 'a'); h.wait('Passthrough box saved'); time.sleep(.8); b = boxes(h); check(list(b) == ['Piano', 'Box'] and b['Piano']['piano'] and not b['Box']['piano'], f'two boxes: {list(b)}'); [near(b['Piano'][k], v, 1e-6, f'piano {k} unchanged') for k, v in old.items()]; near([h.config()[k] for k in BOX], list(BOX.values()), 1e-6, 'the old settings are still written'); near([b['Box'][k] for k in ('x', 'y', 'z', 'width', 'depth')], [0, 1.5, -.5, .4, .2], .003, 'the new one is where it was marked'); h.move(.3, right=[.6, .9, .3]); time.sleep(6); check_boxes(h, 'both', b.values())

@test
def find_at_start():
    """the room is looked for once at the start; the answer moves all boxes in all layouts; later it is only suggested"""
    place = (.6, .3, .05, -.2); h = ready(layouts([SET[0], SET[2]], [SET[1]])); state(h); q = h.wait(START, timeout=15); check(q[6] == 'find' and int(q[1]) == 20, 'looks on its own, for 20 seconds'); stop = threading.Event(); threading.Thread(target=lambda: [(state(h), h.status('look around')) for _ in iter(lambda: stop.wait(5), True)], daemon=True).start()
    time.sleep(3.5); want = [moved(b, *place) for b in SET]; m = h.mark(); answer(h, q, place, want[0]); h.wait('Room found', m); h.wait('to hidden', m); time.sleep(.5); l = h.config()['box_layouts']
    for b, w in ((l[0]['boxes'][0], want[0]), (l[0]['boxes'][1], want[2]), (l[1]['boxes'][0], want[1])): near_box(b, w, f'{b["name"]} followed')
    h.move(.3, head=[-.2, 1.6, .6], look=(30, -12)); time.sleep(.8); check_boxes(h, 'found', [want[0], want[2]])
    t = json.loads(h.wait(r'scanthings (\{.*)', m)[1]); check(t['room'] == 'roomA', 'the PC is told about the boxes'); [near_box(b, w, f'{b["name"]} in room coordinates') for b, w in zip(t['boxes'], (SET[0], SET[2]))]
    m = h.mark(); time.sleep(6); check(not h.seen('scanrec start', m), 'does not look again'); h.move(0, head=[.6, 1.6, .6]); h.wait('suggesting', m, 10); time.sleep(.4); save(h, 'suggestion'); check(not h.seen('scanrec start', m), 'after a jump it only suggests'); before = h.config()['box_layouts']
    h.menu(); h.wait('Switch tab from hidden', m); time.sleep(.5); h.find('Mark a new box'); save(h, 'page'); check(h.config()['box_layouts'] == before, 'nothing moved')
    # rectangles from the PC
    h.show('Add', (900, 600)); h.click('Add'); n = h.wait(r'scanthings get (\d+)', m)[1]; h.tell('debug.roomscan.thing.0', f'{n} -0.500 1.100 -1.400 0.200 0.600 0.040 0.340 Left monitor'); h.tell('debug.roomscan.thing.1', f'{n} 0 1 -1 0 1 0.1 0.2 Piano'); h.tell('debug.roomscan.things', f'{n} 2'); h.wait('Added 1 of 2', m); time.sleep(.3); b = boxes(h); near_box(b['Left monitor'], moved(one('m', -.5, 1.1, -1.4, .2, .6, .04, above=.34), *place), 'the monitor is a box now'); near_box(b['Piano'], want[0], 'the piano was not replaced'); stop.set()

@test
def find_not_wanted():
    """nothing is searched without a saved room, with the setting off, or when it was found already; B stops it and nothing moves"""
    h = ready(layouts([SET[0]])); time.sleep(5); check(not h.seen('scanrec'), 'no recorder: nothing'); state(h, '-'); time.sleep(5); check(not h.seen('scanrec'), 'no saved room: nothing'); state(h, pid=h.app.pid); time.sleep(3); check(not h.seen('scanrec'), 'found already: nothing')
    h.close(); HEADSETS.clear(); h = ready({**layouts([SET[0]]), 'find_room_auto': False}); [(state(h), time.sleep(4)) for _ in range(3)]; check(not h.seen('scanrec'), 'switched off: nothing')
    h.close(); HEADSETS.clear(); h = ready(layouts([SET[0]])); state(h); q = h.wait(START); time.sleep(4); m = h.mark(); h.press('right', 'b'); h.wait('scanrec cancel', m); h.wait('to hidden', m); answer(h, q, (1, 1, 1, 1), moved(SET[0], 1, 1, 1, 1)); time.sleep(1); near_box(boxes(h)['Piano'], SET[0], 'B: nothing moved, also not by a late answer')

@test
def find_gives_up():
    """without an answer the search ends by itself and the stream goes on"""
    h = ready(layouts([SET[0]])); state(h); h.wait(START); h.wait('scanrec (stop|cancel)', timeout=40); h.wait('to hidden'); time.sleep(1); near_box(boxes(h)['Piano'], SET[0], 'the box is where it was'); check(strip(h.picture()) is None, 'the frame number is gone')

@test
def points_drawn():
    """saved check points are drawn with the chosen one in green, and a far touch must be confirmed"""
    pc = Pc(); spots = {1: (-.4, 1.4, -1.), 3: (.4, 1.4, -1.)}; pc.cells += [(*(round(v*1000) for v in p), 16+4*n) for n, p in spots.items()]; h = ready(BOX); page(h, 'Debug'); h.show('Touch points', (900, 600)); h.click('Touch points'); m = h.mark(); h.wait('scanpoints start'); h.move(.3, head=[0, 1.5, 0], look=(0, -5), right=[.1, 1, -.4]); time.sleep(1)
    def colour(p, n): x, y = p.at(spots[n]); a = p.eye(0)[int(y)-30:int(y)+30, int(x)-30:int(x)+30, :3].reshape(-1, 3).astype(int); a = a[a.max(1) > 60]; return a.mean(0) if len(a) else np.zeros(3)
    p = save(h, 'one'); a, b = colour(p, 1), colour(p, 3); check(a[1] > a[2]+20 and b[2] > b[1]+5, f'point 1 is green, point 3 blue: {a.round()} {b.round()}'); h.push('right', 1); h.push('right', 1); time.sleep(.3); p = save(h, 'three'); a, b = colour(p, 1), colour(p, 3); check(b[1] > b[2]+20 and a[2] > a[1]+5, f'after two pushes the other way round: {a.round()} {b.round()}')
    h.press('right', 'a'); time.sleep(.3); check(not h.seen(r"scanpoint \d", m), 'far from point 3: asks first'); save(h, 'far'); h.press('right', 'a'); check(h.wait(r'scanpoint (\d+)', m)[1] == '3', 'the second press saves it'); h.press('right', 'b'); h.wait('scanpoints stop', m)
