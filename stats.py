import json,sys
from collections import Counter
L=[json.loads(l) for l in open('/root/subway-bot/bot.jsonl')]
T=[m for m in L if m.get('kind')=='tick']
roof=sum(1 for t in T if t['y']>25 and ' g1 ' in t['s'])
print('ticks',len(T),'roof share %.0f%%'%(100*roof/max(1,len(T))), 'max ms',max([t.get('ms',0) for t in T] or [0]))
rd=0; td=0; pz=None; py=0
for m in L:
    if m.get('kind')=='death': pz=None
    if m.get('kind')=='tick':
        if pz is not None and 0 < m['z']-pz < 400:
            td+=m['z']-pz
            if m['y']>25 and py>25: rd+=m['z']-pz
        pz=m['z']; py=m['y']
print('roof by distance %.0f%% of %d'%(100*rd/max(1,td), td))
A=[m for m in L if m.get('kind')=='act']
kinds=Counter()
for a in A:
    w=a['why']
    kinds['ramp-steer' if w.startswith('ramp in') else 'roof-hop' if w.startswith('roof ends') else 'coin-move' if w.startswith('coins') else 'gap-jump' if w.startswith('gap') else 'wall-escape' if w.startswith('wall') else w.split(' ')[0]]+=1
print('acts',dict(kinds))
ST=[m for m in L if m.get('kind') in ('stumble','kill')]
print('stumbles',sum(1 for m in ST if m['kind']=='stumble'),'kills',sum(1 for m in ST if m['kind']=='kill'))
for k,c in Counter((m['kind'],' | '.join(m['args'])[:110]) for m in ST).most_common(12): print('  ',c,k)
for m in [m for m in ST if m['kind']=='stumble'][-6:]: print('   stumble f%s z%s %s || %s'%(m['f'],m['z'],' | '.join(m['args'])[:90],m['s'][:150]))
for e,c in Counter(str(m)[:160] for m in L if m.get('kind') in ('err',None)).most_common(3): print('ERR',c,e)
lastz=0;lastv=0;D=[]
for m in L:
    if m.get('kind')=='tick': lastz=m['z']; lastv=m['v']
    if m.get('kind')=='death': D.append((lastz,lastv,m))
print('runs z:',[int(z) for z,v,m in D])
skip=('FloorBlocker','Character','PassTrigger','Blinker','CameraMod','SpawnPoint','CameraTrigger')
N=int(sys.argv[1]) if len(sys.argv)>1 else 3
for z,v,m in D[-N:]:
    print('DEATH f%s z~%s v%s'%(m['f'],z,v))
    for h in m['hist'][-5:]: print('   ',h[:210])
    for h in [h for h in m.get('near',[]) if not any(s in h for s in skip)][:6]: print('    NEAR',h[:120])
