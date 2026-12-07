import json,sys
L=[json.loads(l) for l in open('/root/subway-bot/bot.jsonl')]
from collections import Counter
N=int(sys.argv[1]) if len(sys.argv)>1 else 6
print(Counter(m.get('kind') for m in L))
for e,c in Counter(str(m)[:200] for m in L if m.get('kind') in ('err',None)).most_common(3): print(c,e)
lastz=0; lastv=0; D=[]
for m in L:
    k=m.get('kind')
    if k=='tick': lastz=m['z']; lastv=m['v']
    if k=='death': D.append((lastz,lastv,m))
print('runs:', [int(z) for z,v,m in D])
skip=('FloorBlocker','Character','PassTrigger','Blinker','CameraMod','SpawnPoint','CameraTrigger')
for z,v,m in D[-N:]:
    print('DEATH f%s z~%s v%s'%(m['f'],z,v))
    for h in m['hist'][-6:]: print('   ',h[:200])
    for h in [h for h in m.get('near',[]) if not any(s in h for s in skip)][:7]: print('    NEAR',h[:130])
print('layer13 ignored:', sorted(set(m['n'] for m in L if m.get('kind')=='l13'))[:30])
