import json,sys
from collections import Counter
L=[json.loads(l) for l in open('/root/subway-bot/bot.jsonl')]
T=[m for m in L if m.get('kind')=='tick']
for e,c in Counter(str(m)[:200] for m in L if m.get('kind') in ('err',None)).most_common(4): print('ERR',c,e)
if T: print('run: z %d, frames %d, speed %.0f, max ms/frame %.1f'%(T[-1]['z'],T[-1]['f'],T[-1]['v'],max(t.get('ms',0) for t in T)))
seg=[(a,b) for a,b in zip(T,T[1:]) if 0<b['z']-a['z']<600]
rd=sum(b['z']-a['z'] for a,b in seg if a['y']>25 and b['y']>25); td=sum(b['z']-a['z'] for a,b in seg) or 1
print('distance (origin resets removed): %d'%td)
print('on roofs: %.0f%% of distance'%(100*rd/max(1,td)))
A=[m for m in L if m.get('kind')=='act']
k=Counter()
for a in A:
    w=a['why']; k['ramp-steer' if w.startswith('ramp in') else 'roof-hop' if w.startswith('roof ends') else 'diag' if w.startswith('diag') else 'dive-land' if w.startswith('dive: would') else 'coin-move' if w.startswith('coins') else 'gap-jump' if w.startswith('gap') else 'wall-escape' if w.startswith('wall') else w.split(' ')[0]]+=1
print('acts',dict(k))
ST=[m for m in L if m.get('kind') in ('stumble','kill')]
print('--- hits (%d stumbles, %d kills)'%(sum(m['kind']=='stumble' for m in ST),sum(m['kind']=='kill' for m in ST)))
for m in ST[-10:]:
    print(' %s f%s z%s %s'%(m['kind'].upper(),m['f'],m['z'],' | '.join(m['args'])[:330])); print('      saw: '+m['s'][:170])
    pa=[a for a in A if m['f']-90<=a['f']<=m['f']]
    for a in pa[-3:]: print('      act f%s %s %s'%(a['f'],a['a'],a['why'][:70]))
    print('      at '+m.get('pos','?'))
    for h in [h for h in m.get('near',[]) if not any(s in h for s in ('FloorBlocker','Character','PassTrigger','Blinker','CameraMod','SpawnPoint','CameraTrigger','Coin'))][:6]: print('      near '+h[:120])
skip=('FloorBlocker','Character','PassTrigger','Blinker','CameraMod','SpawnPoint','CameraTrigger')
for m in [m for m in L if m.get('kind')=='death'][-1:]:
    print('--- DEATH f%s (every 8th frame, then last 3)'%m['f'])
    for h in m['hist'][-16:]: print('   ',h[:215])
    print('  last acts:')
    for a in A[-5:]: print('    f%s %s %s'%(a['f'],a['a'],a['why'][:80]))
    for h in [h for h in m.get('near',[]) if not any(s in h for s in skip)][:9]: print('    NEAR',h[:125])

for m in [m for m in L if m.get('kind')=='surprise'][-2:]:
    print('--- SURPRISE f%s z%s'%(m['f'],m['z'])); print('   was:',m['was'][:200]); print('   now:',m['now'][:120])
    b=set(m['before']); a=set(m['after'])
    print('   ramps:',m.get('ramps'))
    for x in m['after'][:14]: print('   box',x)
