#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The whole chain without a headset: the changed server, the headset app in Monado's simulated headset, a pretend game and WayVR, all in a sandbox with a network and folders of its own.
Checks that layer-depth.json works while everything runs. Usage: run_all.py OUT      Needs: build-depth.sh (wivrn-server openxr_wivrn still_game), the simulator of WiVRn Piano (PIANO_SIM, built),
the changed WayVR (WAYVR_BIN, folder with wayvr and wayvrctl), and Python with numpy, opencv, cupy"""
import json, math, os, pathlib, shutil, subprocess as sp, sys, tempfile, time
HERE = pathlib.Path(__file__).resolve(); ROOT = HERE.parents[2]; SIM = pathlib.Path(os.environ.get('PIANO_SIM', '~/Projects/wivrn-piano-sim')).expanduser(); BIN = pathlib.Path(os.environ.get('WAYVR_BIN', '~/.cache/room-project/wayvr-room-depth')).expanduser(); SERVER = ROOT/'build-server'
# /dev/uinput is closed off: WayVR's virtual mouse and keyboard would move the real pointer
if not os.environ.get('DEPTH_SANDBOX'):
    os.environ['DEPTH_SANDBOX'] = tempfile.mkdtemp(prefix='depth-bus-')     # a message bus that starts nothing
    (pathlib.Path(os.environ['DEPTH_SANDBOX'])/'bus.conf').write_text('<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd"><busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>')
    os.execvp('unshare', ['unshare', '--user', '--map-current-user', '--keep-caps', '--net', '--pid', '--fork', '--kill-child', '--mount-proc', 'sh', '-c', 'mount --bind /dev/null /dev/uinput && ip link set lo up && exec dbus-run-session --config-file="$DEPTH_SANDBOX/bus.conf" -- "$@"', 'sh', sys.executable, *sys.argv])
sys.path[:0] = [str(SIM/'tools/sim'), str(HERE.parent)]
import cv2, numpy as np, headset as H
from world import *
from estimate import PLAIN
class Chain(H.Headset):
    def __init__(s, out, world):
        s.dir = pathlib.Path(out).resolve(); shutil.rmtree(s.dir, ignore_errors=True); s.run = pathlib.Path(f'/run/user/{os.getuid()}/ld{os.urandom(4).hex()}'); s.old = s.closed = False; s.direct = True; s.props = s.dir/'properties'
        for d in ('home', 'config/monado', 'config/wivrn', 'config/wayvr', 'cache', 'data', 'state', 'properties', 'game'): (s.dir/d).mkdir(parents=True)
        for d in (s.run, s.run/'headset', s.run/'pc'): d.mkdir(mode=0o700)
        w, h = H.EYE; (s.dir/'config/monado/config_v0.json').write_text(json.dumps(dict(active='remote', remote=dict(version=0, port=4242, view_count=2, w_pixels=2*w, h_pixels=h, w_meters=.13, h_meters=.07)))); (s.dir/'config/wivrn/client.json').write_text(json.dumps(dict(servers=[], first_run=False)))
        (s.dir/'config/wivrn/config.json').write_text(json.dumps(dict(encoder=dict(encoder=os.environ.get('ENCODER', 'nvenc'), codec='h264')))); s.settings = s.dir/'config/wivrn/layer-depth.json'
        env = {k: os.environ[k] for k in ('PATH', 'USER', 'DBUS_SESSION_BUS_ADDRESS') if k in os.environ}
        s.env = dict(env, HOME=str(s.dir/'home'), LANG='C.UTF-8', XDG_CONFIG_HOME=str(s.dir/'config'), XDG_CACHE_HOME=str(s.dir/'cache'), XDG_DATA_HOME=str(s.dir/'data'), XDG_STATE_HOME=str(s.dir/'state'), XDG_RUNTIME_DIR=str(s.run/'headset'), XR_RUNTIME_JSON=str(H.OUT/'monado-build/openxr_monado-dev.json'),
            SIM_CAPTURE=str(s.dir/'capture'), SIM_FOV=' '.join(map(str, H.FOV)), XRT_COMPOSITOR_COMPUTE='0', XRT_COMPOSITOR_SCALE_PERCENTAGE='100', XRT_COMPOSITOR_DEFAULT_FRAMERATE='60', WIVRN_SIM_PROPERTIES=str(s.props), __GL_SHADER_DISK_CACHE_PATH=str(H.OUT/'run'))
        s.pc = dict(s.env, XDG_RUNTIME_DIR=str(s.run/'pc'), XR_RUNTIME_JSON=str(SERVER/'openxr_wivrn-dev.json'), WAYVR_LOGFILE=str(s.dir/'wayvr-file.log')); s.pc.pop('SIM_CAPTURE')
        s.head = np.array([0, 1.6, 0.]); s.look = H.quat(); s.left, s.right = H.Hand(-.2), H.Hand(.2); s.lock = H.threading.RLock(); s.lines = []; s.news = H.threading.Condition(); s.procs = []; s.on_line = []; s.packed = 0; s.capture_lock = H.threading.Lock(); s.capture = H.Capture(s.dir/'capture'); (s.dir/'moves').write_bytes(bytes(168)); s.moves = np.memmap(s.dir/'moves', float, 'r+', shape=21)
        # the game's picture is drawn for where the head is, larger than the headset shows
        n = 1832, 1920; text = f'{n[0]} {n[1]}\n'
        for e, (p, f) in enumerate(zip(eyes((0, 1.6, 0)), FOVS)): c, _ = world.draw(p, f, *n); c = (host(c)*255+.5).clip(0, 255); np.dstack([c, np.full(c.shape[:2], 255)]).astype('u1').tofile(s.dir/f'game/{e}.raw'); text += ' '.join(map(str, [*p, *f]))+'\n'
        (s.dir/'game/views.txt').write_text(text)
        s.monado = s._start('monado', [H.OUT/'monado-build/src/xrt/targets/service/monado-service'], stdin=sp.PIPE); s._connect()
        s.server = s._start('server', [SERVER/'server/wivrn-server', '--no-encrypt', '--no-publish-service', '--no-manage-active-runtime', '--no-instructions'], env=s.pc); time.sleep(1)
        s.app = s._start('app', [H.OUT/'client/bin/wivrn', 'wivrn+tcp://127.0.0.1:9757'], stdout=sp.PIPE); H.threading.Thread(target=s._read, daemon=True).start()
        s.until(lambda: list(s.run.glob('pc/**/*comp_ipc*')), 'the server waits for programs'); time.sleep(1)
        s.game = s._start('game', [SERVER/'server/still_game', s.dir/'game'], env=s.pc); s.until(lambda: 'state 5' in (s.dir/'game.log').read_text(), 'the game is in front')
        s.vr = s._start('wayvr', [BIN/'wayvr', '--openxr', '--show', '--headless', '--no-autostart'], env=s.pc); s.until(lambda: 'hmd_pos' in s.ctl('input-state'), 'WayVR starts')
    def until(s, f, what, secs=25.):
        end = time.monotonic()+secs
        while True:
            try:
                if r := f(): return r
            except (OSError, ValueError, KeyError, TypeError, LookupError): pass
            if time.monotonic() > end: raise SystemExit(f'FAILED: {what}, after {secs:.0f} s; logs in {s.dir}')
            time.sleep(.05)
    def ctl(s, line): return sp.run([BIN/'wayvrctl', 'batch'], input=line+'\ninput-state\n', env=s.pc, capture_output=True, text=True, timeout=10).stdout
    def set(s, **k): s.settings.write_text(json.dumps(k)); time.sleep(1.2)
    def shot(s, name): p = s.picture().eye(0)[..., :3]; cv2.imwrite(str(s.dir/f'{name}.jpg'), p[..., ::-1]); return p.astype('i4')
    def close(s): super().close(); shutil.rmtree(s.run, ignore_errors=True); shutil.rmtree(os.environ['DEPTH_SANDBOX'], ignore_errors=True)
def main(out):
    s = Chain(out, World(ROOM+person(.1, -1.3))); wrong = 0
    def place(name, w, x, y, z, turn=0): c, d = w*math.cos(math.radians(turn)), w*math.sin(math.radians(turn)); s.ctl(f'window-state {name} set transform {c},0,{d},0,{w},0,{-d},0,{c},{x},{y},{z}'); time.sleep(.4)
    def hidden_by(what): s.ctl(f'window-state kbd set hidden_by {what}'); time.sleep(.4)
    def seen(name, on): s.ctl(f'window-set-visible {name} {on}'); time.sleep(.3)
    def patch(at, name, n=14): p = s.picture(); cv2.imwrite(str(s.dir/f'{name}.jpg'), p.eye(0)[..., 2::-1]); x, y = p.at(at); return cv2.GaussianBlur(p.eye(0)[int(y)-n:int(y)+n, int(x)-n:int(x)+n, :3], (0, 0), 1.5).astype('f4')
    def check(what, got, like, unlike):
        nonlocal wrong; a, b = (float(abs(got-v).mean()) for v in (like, unlike)); ok = a < .4*b and float(abs(like-unlike).mean()) > 8; wrong += not ok; print('ok  ' if ok else 'FAIL', what, f'(difference to what is right {a:.1f}, to what is wrong {b:.1f})', flush=True)
    try:
        chest = (.1, 1.36, -1.14); s.set(); seen('kbd', 1); place('kbd', 2., 0, 6, 0); game = patch(chest, 'game'); place('kbd', 2., 0, 1.4, -2.); window = patch(chest, 'off')
        check('off: the window covers everything', window, window, game)
        s.set(game='exact'); check('exact: a game without distances changes nothing', patch(chest, 'exact'), window, game)
        s.set(game='estimate'); check('estimate: the person is in front of the window', patch(chest, 'estimate'), game, window)
        hidden_by('nothing'); check('hidden_by nothing: the window is in front', patch(chest, 'nothing'), window, game)
        hidden_by('overlays'); check('hidden_by overlays: the window is in front of the game', patch(chest, 'overlays'), window, game); assert '"overlays"' in s.ctl('window-state kbd get hidden_by')
        hidden_by('auto'); check('hidden_by auto: the person again', patch(chest, 'auto'), game, window)
        s.set(game='off'); check('off again while running', patch(chest, 'off2'), window, game)
        # two windows, the second one once nearer and once further away
        spot = lambda z: (-.55*z/2, 1.6+(1.5-1.6)*z/2, -z); s.set(overlays=True); place('kbd', 2., 0, 6, 0); seen('whisper', 1); ref = {}
        for z in (1.2, 2.6): place('whisper', .5*z, *spot(z)); ref[z] = patch(spot(z), f'whisper{z}')
        place('kbd', 2., 0, 1.4, -2.); place('whisper', .5, 0, 6, 0); kbd = patch(spot(2.), 'kbd'); both = {}
        for z in (1.2, 2.6): place('whisper', .5*z, *spot(z)); both[z] = patch(spot(z), f'both{z}')
        check('the nearer window is in front', both[1.2], ref[1.2], kbd); check('the further window is behind', both[2.6], kbd, ref[2.6])
        # a slanted window: its middle is nearer than the other window, its left end is not. WayVR sorts by the middles
        at = (-.5, 1.42, -2.1); s.set(overlays=True); place('kbd', 2., 0, 6, 0); place('whisper', .45, *at); alone = patch(at, 'alone'); place('kbd', 2., 0, 1.4, -2., 45); front = patch(at, 'slanted'); s.set(overlays=False); behind = patch(at, 'slanted_off')
        check('slanted: the nearer part is in front', front, alone, behind)
        for n in ('server', 'app', 'wayvr', 'game'): ok = getattr(s, 'vr' if n == 'wayvr' else n).poll() is None; wrong += not ok; ok or print('FAIL', n, 'stopped')
    finally: s.close()
    print('ALL OK' if not wrong else f'{wrong} FAILED'); return wrong
if __name__ == '__main__': sys.exit(bool(main(sys.argv[1])))
