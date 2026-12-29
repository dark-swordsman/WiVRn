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
    h.move(.3, look=(0, 0)); page(h, 'Room'); h.show('##box_layout', (900, 600)); h.fresh(); h.click('##box_layout'); time.sleep(.3); h.click('Layout 2'); time.sleep(.5); check(h.config()['box_layout'] == 1, 'layout 2 is chosen in the menu'); h.menu(); h.move(.3, look=(0, -10)); time.sleep(.8); check_boxes(h, 'second', SET[2:4]); h.move(.3, look=(0, 0))
    m = h.mark(); h.menu(); h.wait('Switch tab from hidden', m); time.sleep(.3); h.show('Copy to a new layout', (900, 600)); h.click('Copy to a new layout'); time.sleep(.4); c = h.config(); check(c['box_layout'] == 2 and len(c['box_layouts'][2]['boxes']) == 2, 'a copy is a third layout')
    h.show('Remove this layout', (900, 600)); h.click('Remove this layout'); time.sleep(.2); check(len(h.config()['box_layouts']) == 3, 'asks first'); h.click('Press again to remove'); time.sleep(.4); check(len(h.config()['box_layouts']) == 2, 'then removes it')

@test
def box_one_sided():
    """a box that shows only from the front"""
    b = SET[0]; h = ready(layouts([dict(b, one_sided=True), SET[3]])); time.sleep(5); h.move(.3, head=[0, 1.7, .6], look=(0, -10)); time.sleep(.6); check_boxes(h, 'front', [b, SET[3]]); h.move(1, head=[1.4, 1.6, -.6], look=(80, -25)); time.sleep(.6); p = save(h, 'side'); h.move(1, head=[0, 1.7, -2.6], look=(180, -10)); time.sleep(.6); check_boxes(h, 'back', [SET[3]]); h.move(1, head=[0, 1.7, .6], look=(0, -10)); time.sleep(.6); check_boxes(h, 'front_again', [b, SET[3]])

@test
def old_settings():
    """the box of piano11 stays where it is, gets a name, and a second one can be added"""
    old = {k[4:]: v for k, v in BOX.items() if k != 'box_enabled'}; h = ready(BOX); h.move(.3, head=[0, 1.6, .5], look=(0, -25)); time.sleep(.6); check_boxes(h, 'before', [old]); h.move(.3, look=(0, 0)); page(h, 'Room'); h.click('Mark a cutout'); h.wait('to foveation_settings'); h.move(.3, look=(0, -10))
    for q in ([-.2, 1.5, -.5], [.2, 1.5, -.5], [0, 1.5, -.7]): h.move(.3, right=q, right_rot=quat(0, -30)); time.sleep(.2); h.press('right', 'a')
    time.sleep(.2); h.press('right', 'a'); h.wait('Passthrough box saved'); time.sleep(.8); b = boxes(h); check(list(b) == ['Piano', 'Cutout'] and b['Piano']['piano'] and not b['Cutout']['piano'], f'two boxes: {list(b)}'); [near(b['Piano'][k], v, 1e-6, f'piano {k} unchanged') for k, v in old.items()]; near([h.config()[k] for k in BOX], list(BOX.values()), 1e-6, 'the old settings are still written'); near([b['Cutout'][k] for k in ('x', 'y', 'z', 'width', 'depth')], [0, 1.5, -.5, .4, .2], .003, 'the new one is where it was marked'); h.move(.3, right=[.6, .9, .3]); time.sleep(6); check_boxes(h, 'both', b.values())

@test
def find_at_start():
    """the room is looked for once at the start; the answer moves all boxes in all layouts; later it is only suggested"""
    place = (.6, .3, .05, -.2); h = ready(layouts([SET[0], SET[2]], [SET[1]])); state(h); q = h.wait(START, timeout=15); check(q[6] == 'find' and int(q[1]) == 60, 'looks on its own, for a minute at most'); stop = threading.Event(); threading.Thread(target=lambda: [(state(h), h.status('look around')) for _ in iter(lambda: stop.wait(5), True)], daemon=True).start()
    time.sleep(3.5); want = [moved(b, *place) for b in SET]; m = h.mark(); answer(h, q, place, want[0]); h.wait('Room found', m); h.wait('to hidden', m); time.sleep(.5); l = h.config()['box_layouts']
    for b, w in ((l[0]['boxes'][0], want[0]), (l[0]['boxes'][1], want[2]), (l[1]['boxes'][0], want[1])): near_box(b, w, f'{b["name"]} followed')
    h.move(.3, head=[-.2, 1.6, .6], look=(30, -12)); time.sleep(.8); check_boxes(h, 'found', [want[0], want[2]])
    t = json.loads(h.wait(r'scanthings (\{.*)', m)[1]); check(t['room'] == 'roomA', 'the PC is told about the boxes'); [near_box(b, w, f'{b["name"]} in room coordinates') for b, w in zip(t['boxes'], (SET[0], SET[2]))]
    m = h.mark(); time.sleep(6); check(not h.seen('scanrec start', m), 'does not look again'); h.move(0, head=[.6, 1.6, .6]); h.wait('suggesting', m, 10); time.sleep(.4); save(h, 'suggestion'); check(not h.seen('scanrec start', m), 'after a jump it only suggests'); before = h.config()['box_layouts']
    h.menu(); h.wait('Switch tab from hidden', m); time.sleep(.5); h.find('Find my room'); save(h, 'page'); check(h.config()['box_layouts'] == before, 'nothing moved')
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
    h = ready(layouts([SET[0]])); state(h); h.wait(START); h.wait('scanrec (stop|cancel)', timeout=80); h.wait('to hidden'); time.sleep(1); near_box(boxes(h)['Piano'], SET[0], 'the box is where it was'); check(strip(h.picture()) is None, 'the frame number is gone')

@test
def points_drawn():
    """saved check points are drawn with the chosen one in green, and a far touch must be confirmed"""
    pc = Pc(); spots = {1: (-.4, 1.4, -1.), 3: (.4, 1.4, -1.)}; pc.cells += [(*(round(v*1000) for v in p), 16+4*n) for n, p in spots.items()]; h = ready(BOX); page(h, 'Debug'); h.show('Touch points', (900, 600)); h.click('Touch points'); m = h.mark(); h.wait('scanpoints start'); h.move(.3, head=[0, 1.5, 0], look=(0, -5), right=[.1, 1, -.4]); time.sleep(1)
    def colour(p, n): x, y = p.at(spots[n]); a = p.eye(0)[int(y)-30:int(y)+30, int(x)-30:int(x)+30, :3].reshape(-1, 3).astype(int); a = a[a.max(1) > 60]; return a.mean(0) if len(a) else np.zeros(3)
    p = save(h, 'one'); a, b = colour(p, 1), colour(p, 3); check(a[1] > a[2]+20 and b[2] > b[1]+5, f'point 1 is green, point 3 blue: {a.round()} {b.round()}'); h.push('right', 1); h.push('right', 1); time.sleep(.3); p = save(h, 'three'); a, b = colour(p, 1), colour(p, 3); check(b[1] > b[2]+20 and a[2] > a[1]+5, f'after two pushes the other way round: {a.round()} {b.round()}')
    h.press('right', 'a'); time.sleep(.3); check(not h.seen(r"scanpoint \d", m), 'far from point 3: asks first'); save(h, 'far'); h.press('right', 'a'); check(h.wait(r'scanpoint (\d+)', m)[1] == '3', 'the second press saves it'); h.press('right', 'b'); h.wait('scanpoints stop', m)


@test
def guard_shift():
    """a real change of the coordinates by the runtime hides the room warnings at once, until the place is known again (needs room-scan)"""
    h, g = with_guard(dots=True); red = lambda name: tint(save(h, name), [q for q in g.wall if abs(q[0]) < .3 and 1.3 < q[1] < 1.9], 0, 0, 14); stand(h, 0, -1.6); check(red('shift-before') > 110, 'the dots are there'); m = h.mark(); shift_stage(h, 0, (.02, 0, 0)); h.wait('Room warnings hidden', m, 5); time.sleep(.6); check(red('shift-after') < 40, 'after 2 cm, too little for a jump of the head, they are gone')

# The real app with the real recorder, scanner and room service (needs a room-scan that knows piano12: ROOM_SCAN=<folder>)
SAVED = OUT/'run'/'saved-room'         # made by pc_whole, used by the other tests
PIANO = {k[4:]: v for k, v in BOX.items() if k != 'box_enabled'}; HOME = [one('Piano', **PIANO), one('Cutout', -1.1, 1.0, -1.3, .5, .5)]
def loop(config, room=None, scanner=None, place=None, service=True, **k):
    """headset, made-up room, screen, recorder and room service"""
    import room as R
    if scanner: R.SCANNER = pathlib.Path(scanner)
    h = ready(config, **k); r = R.Room(PIANO, note=h.dir/'room.json'); place and r.place(*place); s = R.Screen(h, r); pc = R.Pc(h, room); service and serve(pc); pc.start(); return h, r, s, pc
def serve(pc): (pc.dir/'room').mkdir(exist_ok=True); p = sp.Popen([sys.executable, '-m', 'shared.server', '--room', pc.dir/'room'], cwd=pc.dir, env=pc.env, stdout=open(pc.dir/'service.log', 'w'), stderr=sp.STDOUT); pc.h.procs.append(p); time.sleep(.5); return p
def ask(pc, **m): r = sp.run([sys.executable, '-c', 'import json, sys; from shared.client import ask; print(json.dumps(ask(**json.loads(sys.argv[1]))))', json.dumps(m)], cwd=pc.dir, env=pc.env, capture_output=True, text=True); assert r.returncode == 0, r.stderr; return json.loads(r.stdout)
def until(f, what, timeout=20.):
    end = time.time()+timeout
    while not (v := f()):
        if time.time() > end: raise AssertionError('did not happen: '+what)
        time.sleep(.1)
    check(True, what); return v
def things(pc): return {t['id']: t for t in ask(pc, op='get')['things']}
def middle(b): return np.array([b['x'], b['y']+(b['above']-b['below'])/2, b['z']])+(b['front']-b['depth'])/2*np.array([math.sin(b['yaw']), 0, math.cos(b['yaw'])])
def look_for(h, room, back=False):
    """look around where the piano is, wherever the room is now"""
    d = math.degrees(room.yaw); h.move(1, head=room.to_headset((0, 1.5, .3)), look=(d, -20))
    for yaw, x in ((20, .2), (-20, -.2), (0, .1)): h.move(1.2, head=room.to_headset((x, 1.45, .2)), look=(d+yaw, -18))
def all_right(h, room, what, tolerance=.02):
    b = boxes(h)
    for w in HOME: t = moved(w, room.yaw, *room.shift); near([b[w['name']][k] for k in 'xyz'], [t[k] for k in 'xyz'], tolerance, f'{what}: {w["name"]} is at the real place'); near(math.remainder(b[w['name']]['yaw']-t['yaw'], 2*math.pi), 0, .01, f'{what}: and its direction')
def mark(h, b):
    """mark a new box with three touches, from its page"""
    m = h.mark(); h.click('Mark a cutout'); h.wait('to foveation_settings', m); c, s = math.cos(b['yaw']), math.sin(b['yaw'])
    for x, z in ((-b['width']/2, 0), (b['width']/2, 0), (0, -b['depth'])): h.move(.4, right=[b['x']+x*c+z*s, b['y'], b['z']-x*s+z*c], right_rot=quat(0, -30)); time.sleep(.3); h.press('right', 'a')
    time.sleep(.3); h.press('right', 'a'); h.wait('Passthrough box saved', m); time.sleep(.5)
def shift_stage(h, degrees, shift):
    """a real change of the coordinates, asked from the runtime. Returns where the old origin is now"""
    import room as R; str(R.SCANNER) in sys.path or sys.path.insert(0, str(R.SCANNER)); os.environ.update(XDG_RUNTIME_DIR=h.env['XDG_RUNTIME_DIR']); from shared import monado, pose
    m = h.mark(); new = pose.turned(math.radians(degrees), shift); monado.Monado(str(OUT/'monado-build/src/xrt/targets/libmonado/libmonado.so')).set(new); h.wait('scanspace changed', m); check(True, 'the runtime moved the coordinates, and the app noticed'); return pose.inverse(new)['position']
def touch(h, spots):
    for n, (q, steps) in enumerate(spots):
        for _ in range(steps): h.push('right', 1)
        h.move(.4, right=q); time.sleep(.3); h.press('right', 'a'); time.sleep(.8)
def drawn(h, spot, green):
    x, y = h_at(h, spot); a = h.picture().eye(0)[int(y)-25:int(y)+25, int(x)-25:int(x)+25, :3].reshape(-1, 3).astype(int); a = a[a.max(1) > 60]; return len(a) > 5 and (a[:, 1].mean() > a[:, 2].mean()+15) == green
def h_at(h, spot): return h.picture().at(spot)

@test
def pc_whole():
    """with the real PC side: record, save, touch points, share boxes, restart the app: everything is found again by itself"""
    h, room, screen, pc = loop(layouts(HOME[:1])); page(h, 'Room'); mark(h, HOME[1]); m, q = start_scan(h); pc.wait('recording until'); time.sleep(3.2); look_around(h, 24); k = pc.mark(); h.press('right', 'a'); print('  '+pc.wait('recorded', k, 90)[1]); h.wait('to settings', m); h.move(1, head=(0, 1.6, 0), look=(0, 0)); m = h.mark(); k = pc.mark(); h.show('Save', (900, 600)); h.click('Save'); pc.wait('room saved', k, 90); name = h.wait(r'Saved room (\S+), 2 boxes', m)[1]
    shutil.rmtree(SAVED, ignore_errors=True); shutil.copytree(pc.dir/'room', SAVED, ignore=lambda *_: ['shared', 'position.json']); check(h.config()['box_room']['name'] == name == pc.scans()[-1].name, f'the app knows the saved room, {name}')
    t = until(lambda: (t := things(pc)).get('box-cutout') and t, 'the room service has the boxes'); [near(t['box-'+b['name'].lower()]['pose']['position'], middle(b), .002, f'{b["name"]} is in the right place there') for b in HOME]; check(ask(pc, op='get')['position']['status'] == 'known', 'the service knows where the room is')
    spots = [(-.25, 1.3, -.9), (.3, 1.35, -.9)]; h.show('Touch points', (900, 600)); h.click('Touch points'); h.wait('scanpoints start', m); h.move(.3, head=[0, 1.5, 0], look=(0, -8)); k = pc.mark(); touch(h, [(spots[0], 0), (spots[1], 1)]); pc.wait('point 2: saved', k); h.press('right', 'b'); h.wait('scanpoints stop', m); time.sleep(.5); m = h.mark(); h.show('Touch points', (900, 600)); h.click('Touch points'); h.wait('scanpoints start', m); until(lambda: drawn(h, spots[0], True) and drawn(h, spots[1], False), 'both saved points are drawn, the chosen one green'); save(h, 'points'); h.press('right', 'b'); time.sleep(.5)
    ask(pc, op='put', thing=dict(id='monitor', name='Monitor', type='rect', pose=dict(position=[.9, 1.2, -1.5], orientation=[0, 0, 0, 1]), size=[.6, .34])); m = h.mark(); h.menu(); time.sleep(.6); page(h, 'Room'); h.show('Add', (900, 600)); h.click('Add'); h.wait('Added 1 of 1', m); near([boxes(h)['Monitor'][k] for k in 'xyz'], [.9, 1.03, -1.48], .005, 'a rectangle of the service is a box in the headset now'); until(lambda: 'box-monitor' in things(pc), 'and the service hears about that box')
    # The app starts again, and the headset has the room somewhere else
    before = {k: t['pose']['position'] for k, t in things(pc).items() if k.startswith('box-')}; keep = h.config(); (h.dir/'pid').unlink(); h.app.terminate(); h.app.wait(); until(lambda: ask(pc, op='get')['position']['status'] == 'stale', 'the service notices that the app is gone'); room.place(math.radians(35), (.6, .15, -.4)); h.head = room.to_headset((0, 1.5, .3)); h.look = quat(35, -10); m = h.mark(); k = pc.mark(); h.server.poll() is None and h.server.terminate(); h.server.wait(); h.server = h._start('server', h.server.args); time.sleep(.3)
    h.app = h._start('app', [OUT/'client/bin/wivrn', 'wivrn+tcp://127.0.0.1:9757'], stdout=sp.PIPE); (h.dir/'pid').write_text(str(h.app.pid)); threading.Thread(target=h._read, daemon=True).start(); q = h.wait(START, m, 40); check(int(q[1]) == 20, 'the new run looks for the room by itself'); time.sleep(3); look_for(h, room); v = pc.wait('room found', k, 40); print('  '+v[1]); h.wait('Room found', m); time.sleep(.5); all_right(h, room, 'found'); save(h, 'found')
    until(lambda: ask(pc, op='get')['position']['status'] == 'known', 'the service knows the place again'); time.sleep(1.5); after = things(pc); [near(after[k]['pose']['position'], p, .003, f'{k} has not moved in the room') for k, p in before.items()]; near(ask(pc, op='get')['position']['spaces']['headset_stage']['position'], room.shift, .02, 'the service has the right place of the room')
    page(h, 'Debug'); m = h.mark(); h.show('Touch points', (900, 600)); h.click('Touch points'); h.wait('scanpoints start', m); h.move(.5, head=room.to_headset((0, 1.5, 0)), look=(35, -8)); until(lambda: drawn(h, room.to_headset(spots[0]), True) and drawn(h, room.to_headset(spots[1]), False), 'the saved points are drawn at the new place'); save(h, 'points_after'); check('Traceback' not in pc.text(), 'no errors in the recorder')

@test
def pc_restarts():
    """the headset moves its coordinates; then the recorder restarts, also during a recording (needs the room of pc_whole)"""
    h, room, screen, pc = loop(layouts(HOME, room=(0., 0., 0., 0.)) | dict(box_room=dict(name=json.loads((SAVED/'things.json').read_text())['scan'], yaw=0, x=0, y=0, z=0)), SAVED); q = h.wait(START, 0, 15); time.sleep(3); look_for(h, room); pc.wait('room found', 0, 40); h.wait('Room found'); time.sleep(.5); all_right(h, room, 'first')
    # the real event of the runtime: the coordinates are turned by 20 degrees and shifted
    m = h.mark(); old = boxes(h); room.place(-math.radians(20), shift_stage(h, 20, (.5, 0, -.3)))
    until(lambda: ask(pc, op='get')['position']['status'] == 'stale', 'the service knows that its position is worthless'); h.wait('suggesting', m, 15); check(boxes(h) == old and not h.seen('scanrec start', m), 'nothing moved, only a suggestion'); save(h, 'suggestion'); h.menu(); h.wait('to settings', m); time.sleep(.5); k = pc.mark(); h.click('Find my room'); h.wait('scanrec start', m); time.sleep(3)
    for yaw in (20, -20, 0): h.move(1.2, look=(yaw, -18))
    pc.wait('room found', k, 60); h.wait('Room found', m); time.sleep(.5); all_right(h, room, 'after the change')
    # recorder restarted
    pc.p.terminate(); pc.p.wait(); time.sleep(1); pc.start(); m = h.mark(); time.sleep(7); check(not h.seen('scanrec start', m), 'a restarted recorder does not start a search'); page(h, 'Debug'); h.show('Touch points', (900, 600)); h.click('Touch points'); pc.wait('use Find my room first'); h.press('right', 'b'); h.wait('scanpoints stop', m); time.sleep(.5); m = h.mark(); k = pc.mark(); h.show('Find', (900, 600)); h.click('Find'); h.wait('scanrec start', m); time.sleep(3)
    for yaw in (20, -20, 0): h.move(1.2, look=(yaw, -18))
    pc.wait('room found', k, 60); h.wait('Room found', m); until(lambda: ask(pc, op='get')['position']['status'] == 'known', 'found again with the new recorder'); all_right(h, room, 'after the restart')
    page(h, 'Debug'); m = h.mark(); h.show('Record', (900, 600)); h.click('Record'); h.wait('scanrec start', m); time.sleep(5); pc.p.terminate(); pc.p.wait(); time.sleep(1); pc.start(); pc.wait('was restarted. Stop, and record again'); check(not h.seen('scanrec (stop|cancel)', m), 'the recording itself goes on until the user stops it'); h.press('right', 'a'); h.wait('scanrec stop', m)

@test
def pc_old_recorder():
    """the recorder from before piano12 (WIVRN_SIM_OLD_SCANNER): only by hand, only the piano, nothing breaks (needs the room of pc_whole)"""
    old = os.environ.get('WIVRN_SIM_OLD_SCANNER')
    if not old: return print('  skipped: no old recorder given')
    place = math.radians(35), (.6, .15, -.4); h, room, screen, pc = loop(layouts(HOME), SAVED, old, place, service=False); time.sleep(8); check(not h.seen('scanrec start'), 'no search by itself'); before = boxes(h); page(h, 'Debug'); m = h.mark(); k = pc.mark(); h.show('Find', (900, 600)); h.click('Find'); h.wait('scanrec start', m); time.sleep(3); look_for(h, room); pc.wait('room found', k, 40); h.wait('Room found', m); time.sleep(.5); b = boxes(h); near([b['Piano'][k] for k in 'xyz'], [room.box()[k] for k in 'xyz'], .02, 'the piano is found'); near_box(b['Cutout'], before['Cutout'], 'the other box stays where it was, there is no place for it'); check(bool(h.seen('Not known where in the room "Cutout" is', m)), 'and the app says so'); save(h, 'found')
    h.move(.5, head=(0, 1.6, 0), look=(0, 0)); page(h, 'Debug'); h.show('Touch points', (900, 600)); h.click('Touch points'); time.sleep(1); h.press('right', 'a'); pc.wait('point 1', k); h.press('right', 'b'); check('Traceback' not in pc.text() and 'error' not in pc.text(), 'no errors in the recorder')

@test
def pc_old_app():
    """piano11 (WIVRN_SIM_OLD_APP) with the new recorder: record, save, find, points (makes a room of its own)"""
    old = os.environ.get('WIVRN_SIM_OLD_APP')
    if not old: return print('  skipped: no old app given')
    h, room, screen, pc = loop(BOX, app=old); m, q = start_scan(h); check(int(q[1]) == 3600, 'this is piano11'); pc.wait('recording until'); time.sleep(3.2); look_around(h, 24); k = pc.mark(); h.press('right', 'a'); print('  '+pc.wait('recorded', k, 90)[1]); h.wait('to settings', m); h.move(1, head=(0, 1.6, 0), look=(0, 0)); k = pc.mark(); h.show('Save', (900, 600)); h.click('Save'); pc.wait('room saved', k, 90); until(lambda: ask(pc, op='get')['position']['status'] == 'known', 'the service knows the room')
    room.place(math.radians(35), (.6, .15, -.4)); m = h.mark(); k = pc.mark(); h.show('Find', (900, 600)); h.click('Find'); h.wait('scanrec start', m); look_for(h, room); print('  '+pc.wait('room found', k, 40)[1]); h.wait('Room found', m); time.sleep(.5); b = saved_box(h); near([b[k] for k in 'xyz'], [room.box()[k] for k in 'xyz'], .02, 'the piano is found'); near(ask(pc, op='get')['position']['spaces']['headset_stage']['position'], room.shift, .02, 'and the service has the new place')
    h.move(.5, head=(0, 1.6, 0), look=(0, 0)); page(h, 'Debug')      # the menu is still where it was first opened
    m = h.mark(); h.show('Touch points', (900, 600)); h.click('Touch points'); h.wait('to foveation_settings', m); time.sleep(.5); k = pc.mark(); h.press('right', 'a'); pc.wait('point 1: saved', k); h.press('right', 'b'); time.sleep(.5); m = h.mark(); h.show('Show', (900, 600)); h.click('Show'); pc.wait('saved room: ', k); h.press('right', 'b'); h.wait('scanview stop', m); check('Traceback' not in pc.text(), 'no errors in the recorder')

@test
def pc_limit():
    """a recording ends by itself at the limit, with a message a minute before, and is kept (75 seconds here instead of 30 minutes)"""
    os.environ['WIVRN_SIM_RECORDING_SECONDS'] = '75'; h, room, screen, pc = loop(BOX, service=False); m, q = start_scan(h); check(int(q[1]) == 75, 'shortened for the test'); t = time.time()+3; pc.wait('recording until'); k = pc.mark(); a = threading.Thread(target=look_around, args=(h, 60)); a.start(); h.wait('The recording ends in 60 seconds', m, 30); check(13 < time.time()-t < 18, f'the message comes after {time.time()-t:.0f} s'); time.sleep(1); save(h, 'warning')
    v = h.wait(r'scanrec stop (\d+)', m, 90); check(abs((int(v[1])-int(q[2]))/1e9-75) < .5, 'ends at the limit'); h.wait('to hidden', m); time.sleep(.5); save(h, 'ended'); r = pc.wait(r'recorded (\d+) s', k, 90); print('  '+r[1]); check(70 < int(re.search(r'recorded (\d+)', r[0])[1]) <= 75 and (pc.scans()[-1]/'room.ply').exists(), 'all of it is kept'); a.join()

@test
def pc_lost():
    """the screen recording stops, the stream drops, the app is closed: a recording goes on if it can, and is always kept"""
    h, room, screen, pc = loop(BOX, service=False); m, q = start_scan(h); pc.wait('recording until'); time.sleep(4); k = pc.mark(); a = screen.frames; look_around(h, 5); screen.encoder.kill(); time.sleep(1.5); b = screen.frames; look_around(h, 8); d = pc.scans()[-1]; check('starting it again' in (d/'live.log').read_text() and screen.frames > b+60, 'the screen recording is started again'); check(not h.seen('scanrec (stop|cancel)', m), 'the recording goes on'); h.server.terminate(); h.wait('scanrec stop', m, 40); print('  '+pc.wait('recorded', k, 90)[1]); check((d/'room.ply').exists(), 'the stream dropped: what was recorded is kept')
    pc.p.terminate(); h.close(); HEADSETS.clear(); h, room, screen, pc = loop(BOX, service=False); m, q = start_scan(h); pc.wait('recording until'); time.sleep(3.2); look_around(h, 8); k = pc.mark(); (h.dir/'pid').unlink(); h.app.kill(); h.app.wait(); pc.wait('the app was closed', k, 30); print('  '+pc.wait('recorded', k, 90)[1]); check((pc.scans()[-1]/'room.ply').exists(), 'the app was closed: what was recorded is kept'); HEADSETS.clear(); [p.terminate() for p in h.procs]
