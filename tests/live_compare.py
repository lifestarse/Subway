#!/usr/bin/env python3
"""Compare two live bot logs (bot-*.jsonl): event rates per 1000 frames and totals, checks against
the expectations of logs/live1-analysis-20261211.md (section 4 item 9 and the per-fix items), and
checks that the log fields added by the live1 fixes (p0-p6, bot.ts) are present in the second log.

Usage: tests/live_compare.py A.jsonl B.jsonl [--names live1,live2]
A is the reference (live1), B the run under test (live2). Exit code 0 always (a report, not a gate).

Notes on what each number is (bot.ts):
- frames: sum over runs of the last frame number seen (frame restarts at 0 on a new run).
- forced: tick.guard.forced (every plan off the 3-frame cadence). By reason: dt = tick.guard.dtF
  (exact); drift = drift/lcdiff events with fc=1 when the log has fc, else (live1) drift/lcdiff events
  off the cadence (an upper estimate, "~"); reject = reject events; hold = holdend off the cadence
  (estimate); state+other = the rest.
- loss windows: 30-frame tick windows whose guard.dtAfter (largest frame time right after a plan)
  exceeds 1.5 median frames (the live1 analysis' "88 of 748"); lost(z) estimates lost frames from
  the z run between ticks; slowframe (new) gives k periods per logged slow frame.
- boardcall without hit: no kill / stumble / revive within 120 frames after the call.
"""
import json, sys, statistics, re
from collections import Counter

PER = 1000.0
# expectations, live1 analysis section 4 item 9: "reject about 0, stumble single ones, forced 5-10x lower"
REJECT_MAX_RATIO = 0.1      # B rate at most a tenth of A's (or at most 1 event)
STUMBLE_MAX_RATIO = 0.5     # B rate at most half of A's (or at most 1 event)
FORCED_MAX_RATIO = 0.2      # 5x lower at least (10x: ratio 0.1 is reported too)

def load(path):
    ev = []
    with open(path) as fh:
        for ln in fh:
            ln = ln.strip()
            if not ln: continue
            try: ev.append(json.loads(ln))
            except ValueError: pass
    # runs: frame drops back by more than 300 frames
    run, top, maxes = 0, -1, [0]
    for o in ev:
        f = o.get('f')
        if isinstance(f, (int, float)):
            if top >= 0 and f < top - 300:
                run += 1; maxes.append(0); top = -1
            top = max(top, f); maxes[run] = max(maxes[run], f)
        o['_run'] = run
    return ev, sum(maxes), run + 1

def by(ev, k): return [o for o in ev if o.get('kind') == k]

def stats(path):
    ev, frames, runs = load(path)
    S = {'frames': frames, 'runs': runs, 'lines': len(ev)}
    K = Counter(o.get('kind') for o in ev); S['kinds'] = K
    ticks = [o for o in by(ev, 'tick') if isinstance(o.get('guard'), dict)]
    G = lambda name: sum(t['guard'].get(name, 0) or 0 for t in ticks)
    S['ticks'] = len(ticks)
    dtAfter = [float(t['guard'].get('dtAfter', 0) or 0) for t in ticks]
    pos = sorted(x for x in dtAfter if x > 0)
    dtf = statistics.median(pos) if pos else 1 / 60.0
    S['dtf'] = dtf
    rej = by(ev, 'reject'); S['reject'] = len(rej); S['reject_why'] = Counter(o.get('why') for o in rej)
    S['stumble'] = K['stumble']; S['stumplan'] = K['stumplan']; S['forkplan'] = K['forkplan']
    S['kill'] = K['kill']; S['boarddeath'] = K['boarddeath']; S['surprise'] = K['surprise']
    hits = [(o['_run'], o['f']) for o in ev if o.get('kind') in ('kill', 'stumble', 'revive') and 'f' in o]
    bc = by(ev, 'boardcall'); S['boardcall'] = len(bc)
    S['boardcall_nohit'] = sum(1 for o in bc if not any(r == o['_run'] and 0 <= f - o['f'] <= 120 for r, f in hits))
    dr = [o for o in ev if o.get('kind') in ('drift', 'lcdiff')]
    cur = [o for o in dr if not o.get('old')]
    S['drift'] = sum(1 for o in cur if o['kind'] == 'drift'); S['lcdiff'] = sum(1 for o in cur if o['kind'] == 'lcdiff')
    S['drift_old'] = len(dr) - len(cur)
    S['lcdiff_k1'] = sum(1 for o in cur if o['kind'] == 'lcdiff' and o.get('k') == 1)
    S['drift_what'] = Counter(o.get('what') for o in cur)
    S['g_drift'] = G('drift'); S['g_driftFr'] = G('driftFr') if any('driftFr' in t['guard'] for t in ticks) else None
    S['forced'] = G('forced'); S['f_dt'] = G('dtF')
    has_fc = any('fc' in o for o in dr)
    S['f_drift'] = sum(1 for o in cur if o.get('fc') == 1) if has_fc else sum(1 for o in cur if o['f'] % 3 != 0)
    S['f_drift_est'] = not has_fc
    S['f_reject'] = len(rej)
    he = by(ev, 'holdend'); S['holdend'] = len(he)
    S['f_hold'] = sum(1 for o in he if o['f'] % 3 != 0)
    S['f_rest'] = S['forced'] - S['f_dt'] - S['f_drift'] - S['f_reject'] - S['f_hold']
    S['f_act'] = Counter(m for o in by(ev, 'act') for m in re.findall(r' F:(\w+)', o.get('s', '') or ''))
    S['hold'] = G('hold'); S['hold_ev'] = K['hold']; S['hold_why'] = Counter(o.get('why') for o in by(ev, 'hold'))
    sp = by(ev, 'slowplan'); S['slowplan'] = len(sp); S['slowplan_cut'] = sum(1 for o in sp if o.get('cut'))
    sf = by(ev, 'slowframe'); S['slowframe'] = len(sf)
    S['slowframe_lost'] = sum(max(0, (o.get('k') or 1) - 1) for o in sf)
    S['slowframe_ext'] = sum(o.get('ext') or 0 for o in sf)
    S['slowframe_path'] = Counter(o.get('path') for o in sf if (o.get('k') or 1) > 1)
    S['loss_win'] = sum(1 for x in dtAfter if x > 1.5 * dtf)
    lost = 0
    for a, b in zip(ticks, ticks[1:]):
        df, dz = b['f'] - a['f'], b['z'] - a['z']
        if a['_run'] != b['_run'] or df != 30 or dz <= 0: continue   # one tick window, no origin shift
        v = (a['v'] + b['v']) / 2
        if v <= 0: continue
        lost += max(0, round(dz / (v * dtf) - df))
    S['lost_z'] = lost
    ms = [t['ms'] for t in ticks if 'ms' in t]; mm = [t['msMax'] for t in ticks if 'msMax' in t]
    S['ms'] = statistics.mean(ms) if ms else 0
    S['msMax_med'] = statistics.median(mm) if mm else 0; S['msMax'] = max(mm) if mm else 0
    late = [t['msMax'] for t in ticks if 'msMax' in t and t['f'] >= 300]
    S['msMax_late'] = max(late) if late else 0
    us = [t['us'] for t in ticks if isinstance(t.get('us'), (int, float)) and t['us'] >= 0]
    S['us'] = statistics.mean(us) if us else None
    cs = by(ev, 'coinstat')
    for k in ('seen', 'got', 'missX', 'missY', 'seenOwn', 'gotOwn', 'missXOwn', 'missYOwn'):
        S['c_' + k] = sum(o.get(k, 0) or 0 for o in cs)
    S['c_own'] = any('seenOwn' in o for o in cs)
    pw = by(ev, 'pw'); S['pw'] = len(pw); S['pw_got'] = sum(1 for o in pw if o.get('got'))
    S['ev'] = ev
    return S

def rate(S, n): return n * PER / S['frames'] if S['frames'] else 0.0

def fmt(x):
    if x is None: return '-'
    if isinstance(x, float): return '%.3f' % x if abs(x) < 10 else '%.1f' % x
    return str(x)

def table(A, B, na, nb):
    rows = [  # (label, key or value pair, per-1000 row)
        ('reject', 'reject', 1), ('stumble', 'stumble', 1), ('stumplan', 'stumplan', 1), ('forkplan', 'forkplan', 1),
        ('kill', 'kill', 1), ('boarddeath', 'boarddeath', 1), ('boardcall', 'boardcall', 1),
        ('  boardcall without hit', 'boardcall_nohit', 1), ('surprise', 'surprise', 1),
        ('drift (events)', 'drift', 1), ('lcdiff (events)', 'lcdiff', 1), ('  lcdiff at k=1', 'lcdiff_k1', 1),
        ('  drift/lcdiff old plan', 'drift_old', 1), ('guard.drift (plans)', 'g_drift', 1), ('guard.driftFr', 'g_driftFr', 1),
        ('forced', 'forced', 1), ('  F:dt', 'f_dt', 1), ('  F:drift', 'f_drift', 1), ('  F:reject', 'f_reject', 1),
        ('  F:hold (est)', 'f_hold', 1), ('  F:state+other (rest)', 'f_rest', 1),
        ('hold (guard)', 'hold', 1), ('hold (events)', 'hold_ev', 1), ('holdend', 'holdend', 1),
        ('slowplan', 'slowplan', 1), ('  slowplan cut', 'slowplan_cut', 1), ('slowframe', 'slowframe', 1),
        ('  slowframe lost periods', 'slowframe_lost', 1), ('  slowframe ext (not ours)', 'slowframe_ext', 1),
        ('loss windows (dtAfter)', 'loss_win', 0), ('lost frames (z est)', 'lost_z', 1),
        ('tick.ms mean', 'ms', 0), ('tick.msMax median', 'msMax_med', 0), ('tick.msMax max', 'msMax', 0),
        ('tick.msMax max f>=300', 'msMax_late', 0), ('tick.us mean', 'us', 0),
        ('coins seen', 'c_seen', 1), ('coins got', 'c_got', 1), ('coins missX', 'c_missX', 1), ('coins missY', 'c_missY', 1),
        ('coins seenOwn', 'c_seenOwn', 1), ('coins gotOwn', 'c_gotOwn', 1), ('coins missXOwn', 'c_missXOwn', 1),
        ('pw', 'pw', 1), ('pw got', 'pw_got', 1),
    ]
    w = 28
    out = ['%-*s %9s %9s %9s %9s %7s' % (w, 'metric', na, na + '/1k', nb, nb + '/1k', 'B/A')]
    out.append('%-*s %9s %9s %9s %9s' % (w, 'frames', A['frames'], '', B['frames'], ''))
    out.append('%-*s %9s %9s %9s %9s' % (w, 'runs / tick windows', '%d/%d' % (A['runs'], A['ticks']), '', '%d/%d' % (B['runs'], B['ticks']), ''))
    for lab, key, per in rows:
        a, b = A.get(key), B.get(key)
        if key == 'f_drift':
            lab = lab + (' (~)' if A['f_drift_est'] or B['f_drift_est'] else '')
        if per:
            ra = rate(A, a) if a is not None else None; rb = rate(B, b) if b is not None else None
            ratio = (rb / ra) if ra and rb is not None else None
            out.append('%-*s %9s %9s %9s %9s %7s' % (w, lab, fmt(a), fmt(ra), fmt(b), fmt(rb), fmt(ratio)))
        else:
            ratio = (b / a) if a and b is not None else None
            out.append('%-*s %9s %9s %9s %9s %7s' % (w, lab, fmt(a), '', fmt(b), '', fmt(ratio)))
    def share(S, k, d): return S[k] / S[d] if S[d] else None
    out.append('%-*s %9s %9s %9s %9s' % (w, 'coins got/seen', fmt(share(A, 'c_got', 'c_seen')), '', fmt(share(B, 'c_got', 'c_seen')), ''))
    out.append('%-*s %9s %9s %9s %9s' % (w, 'coins missX/seen', fmt(share(A, 'c_missX', 'c_seen')), '', fmt(share(B, 'c_missX', 'c_seen')), ''))
    out.append('%-*s %9s %9s %9s %9s' % (w, 'coins gotOwn/seenOwn', fmt(share(A, 'c_gotOwn', 'c_seenOwn')), '', fmt(share(B, 'c_gotOwn', 'c_seenOwn')), ''))
    return out

def breakdowns(A, B, na, nb):
    out = []
    for lab, key in (('reject by why', 'reject_why'), ('hold by why', 'hold_why'), ('drift what (top 8)', 'drift_what'),
                     ('F: tags in act lines', 'f_act'), ('slowframe path (k>1)', 'slowframe_path')):
        for n, S in ((na, A), (nb, B)):
            c = S[key]
            items = c.most_common(8) if key == 'drift_what' else sorted(c.items(), key=lambda t: -t[1])
            out.append('%-22s %-6s %s' % (lab, n, ', '.join('%s=%d' % (k, v) for k, v in items) or '-'))
    return out

def checks(A, B, na, nb):
    res = []
    def add(ok, name, detail):
        res.append(('PASS' if ok is True else 'FAIL' if ok is False else 'n/a ', name, detail))
    ra, rb = rate(A, A['reject']), rate(B, B['reject'])
    add(B['reject'] <= 1 or rb <= REJECT_MAX_RATIO * ra, '4.9 reject about 0',
        '%s %d (%.3f/1k) vs %s %.3f/1k; want <=1 or <=%.0f%%' % (nb, B['reject'], rb, na, ra, REJECT_MAX_RATIO * 100))
    ra, rb = rate(A, A['stumble']), rate(B, B['stumble'])
    add(B['stumble'] <= 1 or rb <= STUMBLE_MAX_RATIO * ra, '4.9 stumble single ones',
        '%s %d (%.3f/1k) vs %s %.3f/1k; want <=1 or <=%.0f%%' % (nb, B['stumble'], rb, na, ra, STUMBLE_MAX_RATIO * 100))
    ra, rb = rate(A, A['forced']), rate(B, B['forced'])
    q = rb / ra if ra else None
    add(q is not None and q <= FORCED_MAX_RATIO, '4.9 forced 5-10x lower',
        '%s %.1f/1k vs %s %.1f/1k, ratio %s (5x: 0.2, 10x: 0.1)' % (nb, rb, na, ra, fmt(q)))
    # 2.2 / 4.2: x and lcdiff are not checked before the third frame after our L/R
    dr = [o for o in B['ev'] if o.get('kind') in ('drift', 'lcdiff') and not o.get('old')]
    if any('lr' in o for o in dr):
        bad = [o['f'] for o in dr if 'x' in (o.get('what') or '').split(',') and (o.get('lr') or 999) < 3]
        add(not bad, '2.2 no x/lcdiff before lr 3', '%d breaches with x at lr<3 %s' % (len(bad), bad[:5]))
    else:
        add(None, '2.2 no x/lcdiff before lr 3', 'no lr field in %s (lcdiff k=1: %d of %d)' % (nb, B['lcdiff_k1'], B['lcdiff']))
    # fields added by p0-p6 (git diff bot.ts); n/a when the log has no such event
    ev = B['ev']
    def need(kind, fields, name, sel=lambda o: True):
        es = [o for o in ev if o.get('kind') == kind and sel(o)]
        if not es: add(None, name, 'no %s events' % kind); return es
        miss = Counter(f for o in es for f in fields if f not in o)
        add(not miss, name, '%d %s; missing: %s' % (len(es), kind, ', '.join('%s x%d' % t for t in miss.items()) or 'none'))
        return es
    su = need('surprise', ['rpPrev', 'dz'], 'surprise rpPrev/dz')
    if su:
        add(None if not su else any(o.get('dz') for o in su), 'surprise dz not always 0',
            'dz != 0 in %d of %d (live1: all 0)' % (sum(1 for o in su if o.get('dz')), len(su)))
    need('stumble', ['eh'], 'stumble.eh'); need('kill', ['eh'], 'kill.eh')
    snaps = [o['snap'] for o in ev if o.get('kind') in ('stumplan', 'forkplan', 'boardcall') and isinstance(o.get('snap'), dict)]
    sts = [s['st'] for s in snaps if isinstance(s.get('st'), list)] + [o['st'] for o in ev if o.get('kind') == 'surprise' and isinstance(o.get('st'), list)]
    if sts:
        short = sum(1 for s in sts if len(s) < 72)
        rd = sum(1 for s in sts if len(s) >= 72 and int(s[71]) & 1)
        st2 = sum(1 for s in sts if len(s) >= 72 and int(s[71]) & 2); st4 = sum(1 for s in sts if len(s) >= 72 and int(s[71]) & 4)
        add(short == 0 and rd >= 0.95 * len(sts), 'st format 72, eh read (st[71]&1)',
            '%d st: %d shorter than 72, %d read, %d eh set (&2), %d set w/o box (&4), %d with box st[70]>0'
            % (len(sts), short, rd, st2, st4, sum(1 for s in sts if len(s) >= 72 and s[70] > 0)))
    else:
        add(None, 'st format 72, eh read (st[71]&1)', 'no snaps')
    add(None if not B['kinds']['ehit'] else True, 'ehit events', '%d ehit' % B['kinds']['ehit'])
    need('drift', ['kf', 'pf', 'n', 'lr', 'thr', 'fc'], 'drift kf/pf/n/lr/thr/fc')
    need('lcdiff', ['kf', 'pf', 'n', 'lr', 'thr', 'fc'], 'lcdiff kf/pf/n/lr/thr/fc')
    need('hold', ['x'], 'hold x')
    need('hold', ['lane'], 'hold L/R lane', lambda o: o.get('a') in ('L', 'R'))
    need('hold', ['rf'], 'hold reject rf', lambda o: str(o.get('why', '')).startswith('reject'))
    lrh = sum(1 for o in ev if o.get('kind') == 'hold' and o.get('a') in ('L', 'R'))
    add(None if not lrh else B['holdend'] > 0, 'holdend after L/R holds', '%d L/R holds, %d holdend' % (lrh, B['holdend']))
    if B['hold'] or B['hold_ev']:
        add(abs(B['hold'] - B['hold_ev']) <= 2, 'every hold logged', 'guard.hold %d, hold events %d' % (B['hold'], B['hold_ev']))
    need('tick', ['us', 'usMax'], 'tick us/usMax')
    tk = [o for o in ev if o.get('kind') == 'tick' and isinstance(o.get('guard'), dict)]
    if tk: add(all('driftFr' in o['guard'] for o in tk), 'tick guard.driftFr', '%d ticks' % len(tk))
    need('coinstat', ['seenOwn', 'gotOwn', 'missXOwn', 'missYOwn'], 'coinstat own lane')
    need('pw', ['own', 'geo', 'ev'], 'pw own/geo/ev')
    if B['loss_win'] or B['slowframe']:
        add(B['slowframe'] > 0, 'slowframe logged', '%d slowframe, %d loss windows' % (B['slowframe'], B['loss_win']))
        need('slowframe', ['path', 'ms', 'dtNext', 'k', 'ext'], 'slowframe fields')
    return res

def main(argv):
    args = [a for a in argv[1:] if not a.startswith('--')]
    names = ['A', 'B']
    for a in argv[1:]:
        if a.startswith('--names='): names = a.split('=', 1)[1].split(',')
    if len(args) != 2:
        print(__doc__); return 2
    A, B = stats(args[0]), stats(args[1])
    na, nb = names[0][:9], names[1][:9]
    print('A %s: %s' % (na, args[0])); print('B %s: %s' % (nb, args[1]))
    print('median frame %.4f / %.4f s' % (A['dtf'], B['dtf'])); print()
    print('\n'.join(table(A, B, na, nb))); print()
    print('\n'.join(breakdowns(A, B, na, nb))); print()
    print('checks (B = %s; expectations: logs/live1-analysis-20261211.md 4.9, 2.2; fields: git diff bot.ts)' % nb)
    for st, name, d in checks(A, B, na, nb):
        print('%s  %-34s %s' % (st, name, d))
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv))
