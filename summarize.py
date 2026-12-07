import json
from collections import Counter
L=[json.loads(l) for l in open('/root/subway-bot/bot.jsonl')]
print(Counter(m.get('kind') for m in L))
errs=Counter(str(m)[:260] for m in L if m.get('kind') in ('err',None))
for e,c in errs.most_common(4): print(c,e)
T=[m for m in L if m.get('kind')=='tick']
if T: print('ticks z %s..%s v %s..%s frames %s ms/frame %s rays %s'%(T[0]['z'],T[-1]['z'],T[0]['v'],T[-1]['v'],T[-1]['f'],max(t.get('ms',0) for t in T),T[-1].get('rays')))
A=[m for m in L if m.get('kind')=='act']
print('acts',Counter(m['a'] for m in A))
for m in A[-6:]: print(' act f%s %s %s | z%s %s'%(m['f'],m['a'],m['why'],m['z'],m['s']))
for m in L:
    if m.get('kind')=='death':
        print('DEATH f%s state=%s active=%s'%(m['f'],m['state'],m['active']))
        for h in m['hist']: print('   ',h)
        for h in m.get('near',[]): print('    NEAR',h)
print('layer13 ignored:', sorted(set(m['n'] for m in L if m.get('kind')=='l13')))
