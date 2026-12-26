"""What a run costs: processor and graphics seconds of each part, and what the script waits for. test.py --profile"""
import json, os, re, subprocess as sp, sys, threading, time
TICK = os.sysconf('SC_CLK_TCK')
PARTS = (('pretend game', r'/fake_server '), ('app', r'/bin/wivrn '), ('Monado', r'/monado-service '), ('live pictures', r'/view\.py '), ('video encoder', r'^ffmpeg .*nvenc'), ('scanner', r'/(recorder|live)\.py |^ffmpeg '), ('adb stand-in', r'/adb |room\.py '), ('test script, room camera', r'/test\.py '))


def processes():
    """parent, processor seconds and command of every process"""
    out = {}
    for n in filter(str.isdigit, os.listdir('/proc')):
        try: v = open(f'/proc/{n}/stat').read().rsplit(')', 1)[1].split(); out[int(n)] = int(v[1]), (int(v[11])+int(v[12]))/TICK, int(v[21])*4096/2**20
        except OSError: pass
    return out
class Watch:
    """looks at a process and everything below it, from outside of the sandbox, ten times a second"""
    def __init__(s, pid):
        s.pid, s.cpu, s.name, s.ram, s.gpu, s.enc, s.end = pid, {}, {}, {}, {}, {}, False; s.T = time.time(); s.t = [threading.Thread(target=f, daemon=True) for f in (s.look, s.graphics)]; [t.start() for t in s.t]
    def look(s):
        while not s.end:
            all_ = processes(); mine = {s.pid}; new = True
            while new: new = {p for p, v in all_.items() if v[0] in mine and p not in mine}; mine |= new
            for p in mine & set(all_):
                s.cpu[p], s.ram[p] = all_[p][1], max(s.ram.get(p, 0), all_[p][2])
                try: s.name[p] = open(f'/proc/{p}/cmdline').read().replace('\0', ' ') or s.name.get(p, '')       # a process can change its program
                except OSError: pass
            time.sleep(.1)
    def graphics(s):
        """nvidia-smi: share of each second, for each process"""
        try: s.smi = sp.Popen(['nvidia-smi', 'pmon', '-s', 'u', '-d', '1'], stdout=sp.PIPE, text=True)
        except OSError: return
        for l in s.smi.stdout:
            v = l.split()
            if l[0] != '#' and v[1].isdigit(): p = int(v[1]); s.gpu[p] = s.gpu.get(p, 0)+float(v[3].replace('-', '0'))/100; s.enc[p] = s.enc.get(p, 0)+float(v[5].replace('-', '0'))/100
    def done(s, waits=None):
        wall = time.time()-s.T; s.end = True; s.t[0].join(); hasattr(s, 'smi') and (s.smi.terminate(), s.smi.wait()); rows = {}
        for p, c in s.cpu.items(): k = next((k for k, r in PARTS if re.search(r, s.name.get(p, ''))), 'other'); r = rows.setdefault(k, [0, 0, 0, 0]); r[0] += c; r[1] += s.gpu.get(p, 0); r[2] += s.enc.get(p, 0); r[3] += s.ram[p]
        q = dict(wall=round(wall, 1), parts={k: [round(x, 2) for x in v] for k, v in rows.items()})
        try: q['waits'] = json.loads(open(waits).read())
        except (OSError, TypeError, ValueError): pass
        return q
def table(q):
    out = [f'  {"seconds":26} processor  graphics  encoder  memory MB']+[f'  {k:26}{c:10.1f}{g:10.1f}{e:9.1f}{m:11.0f}' for k, (c, g, e, m) in sorted(q['parts'].items(), key=lambda x: -x[1][0])]; t = [sum(x) for x in zip(*q['parts'].values())]; out.append(f'  {"all":26}{t[0]:10.1f}{t[1]:10.1f}{t[2]:9.1f}{t[3]:11.0f}   in {q["wall"]:.1f} s')
    if 'waits' in q: out.append('  the script waited: '+', '.join(f'{v:.1f} s {k}' for k, v in sorted(q['waits'].items(), key=lambda x: -x[1]) if v > .05))
    return '\n'.join(out)


WHAT = dict(wait='for the app', move='moving', press='pressing', push='pressing', menu='pressing', picture='for pictures', point='pointing', find='for buttons', go='pointing', ui='for buttons', look_around='walking', settle='for a still picture')
def count(path):
    """in the test itself: adds up what its main thread sleeps for, into a file"""
    main, sleep, total = threading.main_thread(), time.sleep, {}
    def note(t, frame):
        k = 'in fixed pauses'; f = frame
        while f:
            if f.f_code.co_name in WHAT: k = 'for the scanner' if f.f_code.co_filename.endswith('room.py') else WHAT[f.f_code.co_name]; break
            f = f.f_back
        total[k] = total.get(k, 0)+t
    def slow(t):
        a = time.time(); sleep(t); threading.current_thread() is main and note(time.time()-a, sys._getframe(1))
    time.sleep = slow; wait = threading.Condition.wait
    def cond(s, timeout=None):
        a = time.time(); r = wait(s, timeout); threading.current_thread() is main and note(time.time()-a, sys._getframe(1)); return r
    threading.Condition.wait = cond
    def write(): open(path, 'w').write(json.dumps(total))
    return write
