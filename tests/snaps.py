#!/usr/bin/env python3
"""Planner inputs recorded in a bot log (bot.jsonl), for offline replay.

Every event that carries a planner input (st + bx, plus rp/cn/cin when logged) becomes one case:
  boardcall.f<frame>            the input of the plan that called the board (logged alive: the event's 'alive')
  (a log of several runs: the frame count starts again at each death, so the runs after the first are named <kind>.r<run>.f<frame>...)
  flyover.f<frame>.s<snap>      the inputs 0.65/0.35/0.15 s before flying over a coin (no logged result)
  surprise.f<frame>.now/.prev   the plan that first read "dies" and the one before it (no coins in this event)
  forkplan.f<frame>, stumplan.f<frame>   the plan that first lived only through a dead-branch roof-end fork / a planned stumble
                                 (logged alive: the event's 'alive')

  snaps.py cases  bot.jsonl > tests/replay_cases.txt     one case per line, read by replay.c (the live run of 2026-12-11:
                                                         logs/bot-20261211-live1.jsonl > tests/replay_cases_live1.txt)
  snaps.py header bot.jsonl > tests/boardcall_snaps.h    the board calls as C arrays, for planner_test.c

st is written as logged (its length is the format version); replay.c / planner_test.c pad short ones with the
defaults in tests/st_format.h.
"""
import json, re, sys

def logged_alive(line, st):
    """alive steps from a status line ("ok" = the whole known world, "DIES 1.25s" = 25 steps of st[12]), -1 if unknown"""
    if not isinstance(line, str): return -1
    m = re.search(r'\| (ok|DIES (\d+\.\d+)s) ', line)
    if not m: return -1
    dt = st[12] if isinstance(st, list) and len(st) > 12 and 0.01 < st[12] < 0.2 else 0.05   # bot.ts prints alive * its step (0.04..0.07)
    return 200 if m.group(1) == 'ok' else int(round(float(m.group(2)) / dt))

def world_shift(bx_prev, bx):
    """how far the world came towards us between two plans (z units): the most common z0 difference of the standing boxes
    (speed 0) that match by x, y and length; None if none match. bx is rounded to 0.1 in the log, so the median of that bin"""
    def standing(b):
        r = {}
        for i in range(0, len(b) - 7, 8):
            if b[i + 6] == 0: r.setdefault((b[i], b[i + 1], b[i + 2], b[i + 3], round(b[i + 5] - b[i + 4])), []).append(b[i + 4])
        return r
    p, n = standing(bx_prev), standing(bx)
    ds = sorted(zp - zn for key in p if key in n for zp in p[key] for zn in n[key] if 0 <= zp - zn < 200)
    if not ds: return None
    bins = {}
    for v in ds: bins.setdefault(round(v), []).append(v)
    best = max(bins, key=lambda b: len(bins.get(b - 1, [])) + len(bins[b]) + len(bins.get(b + 1, [])))
    near = [v for v in ds if abs(v - best) <= 1.5]
    return near[len(near) // 2]

def rp_prev(d):
    """the ramps of a surprise's earlier plan: logged as rpPrev since it was added to bot.ts; before that only the later
    frame's rp was logged, so it is moved back by the world's shift between the two plans (ramps stand: their z only moves with ours)"""
    if isinstance(d.get('rpPrev'), list): return d['rpPrev']
    rp = list(d.get('rp') or [])
    dz = world_shift(d.get('bxPrev') or [], d.get('bx') or []) if rp else None
    if dz is None: return rp
    for i in range(0, len(rp) - 3, 4): rp[i + 1] += dz; rp[i + 2] += dz
    return [round(v, 1) for v in rp]

def cases(path):
    out, seen, run = [], set(), [0]
    def add(name, logged, snap, st='st', bx='bx', rp='rp', cn='cn'):
        if not isinstance(snap.get(st), list) or not snap[st] or not isinstance(snap.get(bx), list): return   # empty: stPrev of a run's first plan
        key = (run[0], name.split('.')[0], snap.get('f'), st)
        if key in seen: return   # the same ring snapshot shows up in several flyover events (of the same run)
        seen.add(key)
        if run[0]: name = name.replace('.', '.r%d.' % run[0], 1)   # the first run keeps the plain names (the committed corpus and baselines)
        out.append(dict(name=name, run=run[0], logged=logged, st=snap[st], bx=snap[bx], rp=snap.get(rp) or [], cn=snap.get(cn) or [], cin=snap.get('cin') or []))
    for line in open(path):
        try: d = json.loads(line)
        except ValueError: continue
        k = d.get('kind')
        if k == 'death': run[0] += 1   # bot.ts starts the frame count again at 0 (a board's death is not a run's: boarddeath keeps the count)
        elif k == 'boardcall' and isinstance(d.get('snap'), dict):
            add('boardcall.f%d' % d['f'], d.get('alive', -1), d['snap'])
        elif k == 'flyover':
            for s in d.get('snaps') or []:
                if isinstance(s, dict): add('flyover.f%d.s%d' % (d['f'], s.get('f', 0)), -1, s)
        elif k == 'surprise':
            add('surprise.f%d.now' % d['f'], logged_alive(d.get('now'), d.get('st')), d)
            prev = dict(f=d['f'], stPrev=d.get('stPrev'), bxPrev=d.get('bxPrev'), rpPrev=rp_prev(d))   # no coins: none logged for either plan
            add('surprise.f%d.prev' % d['f'], logged_alive(d.get('was'), d.get('stPrev')), prev, st='stPrev', bx='bxPrev', rp='rpPrev')
        elif k in ('forkplan', 'stumplan') and isinstance(d.get('snap'), dict):
            add('%s.f%d' % (k, d['f']), d.get('alive', -1), d['snap'])
    return out

def num(x): return repr(float(x)) if x != int(x) or abs(x) > 1e6 else str(int(x))

def cn_stride(st):
    """floats per item in cn: st[66] from format 68 on (lane y z x, train _speed, half-height, half-width), 4 before"""
    return int(st[66]) if len(st) > 66 and 4.5 < st[66] < 16.5 else 4

def write_cases(cs):
    print('# name logged nst nb nr nc ncin | st | bx | rp | cn | cin   (generated by tests/snaps.py)')
    for c in cs:
        nums = c['st'] + c['bx'] + c['rp'] + c['cn'] + c['cin']
        print(c['name'], c['logged'], len(c['st']), len(c['bx']) // 8, len(c['rp']) // 4, len(c['cn']) // cn_stride(c['st']), len(c['cin']), ' '.join(num(v) for v in nums))

def write_header(cs):
    bc = [c for c in cs if c['name'].startswith('boardcall.')]
    print('/* generated by tests/snaps.py header: the planner input of every board call in the run of 2026-12-09 (see logs/board-audit-20261209.md) */')
    def arr(n, v): return 'static const float %s[] = {%s};' % (n, ', '.join(repr(float(x)) + 'f' for x in v) if v else '0')
    def tag(c): return ('r%d_' % c['run'] if c['run'] else '') + c['name'].split('.f')[1]   # the runs after the first: their own names
    for c in bc:
        f = tag(c)
        for part in ('st', 'bx', 'rp', 'cn', 'cin'): print(arr('bc%s_%s' % (f, part), c[part]))
    print('typedef struct { int f, logged, nst; const float *st; int nb; const float *bx; int nr; const float *rp; int nc; const float *cn; int ncin; const float *cin; } BCSnap;')
    print('static const BCSnap BC_SNAPS[] = {')
    for c in bc:
        f = tag(c)
        print('    {%s, %d, %d, bc%s_st, %d, bc%s_bx, %d, bc%s_rp, %d, bc%s_cn, %d, bc%s_cin},' % (c['name'].split('.f')[1], c['logged'], len(c['st']), f, len(c['bx']) // 8, f, len(c['rp']) // 4, f, len(c['cn']) // cn_stride(c['st']), f, len(c['cin']), f))
    print('};')
    print('#define N_BC_SNAPS %d' % len(bc))

if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[1] not in ('cases', 'header'): sys.exit(__doc__)
    cs = cases(sys.argv[2])
    (write_cases if sys.argv[1] == 'cases' else write_header)(cs)
