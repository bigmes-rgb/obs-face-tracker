# Distribution of the X70-STATS minute lines in an OBS log (docs/AUDIT.md Section 5.5). Usage: python3 logstats.py obslog.txt
import re,sys,statistics as S
rows=[]
for line in open(sys.argv[1],encoding='utf-8-sig',errors='replace'):
    m=re.search(r'^(\d\d:\d\d:\d\d)\.\d+: .*X70-STATS (.*)$',line)
    if not m: continue
    d={'time':m.group(1)}
    for kv in m.group(2).split():
        k,v=kv.split('=');v=v.rstrip('%').replace('%/s','')
        try: d[k]=float(v.replace('/s',''))
        except: d[k]=v
    rows.append(d)
print(len(rows),'minutes', rows[0]['time'],'->',rows[-1]['time'])
keys=['seen','off_avg','off_max','v_max','moving','cmd_max','people_max','gain_pan','look_age_ms','zone','strength','lost']
for k in keys:
    v=[r[k] for r in rows if isinstance(r.get(k),float)]
    v.sort()
    q=lambda p: v[min(len(v)-1,int(p*len(v)))]
    print(f"{k:12s} min {v[0]:7.2f} p10 {q(.1):7.2f} med {q(.5):7.2f} p90 {q(.9):7.2f} max {v[-1]:7.2f}")
# moving share in minutes where v_max small (he barely moved)
calm=[r for r in rows if r['v_max']<=10]
print('minutes with v_max<=10%/s:',len(calm),' moving% median',S.median([r['moving'] for r in calm]) if calm else None, ' off_avg median', S.median([r['off_avg'] for r in calm]) if calm else None)
for r in rows[::10]: print(r['time'],'mov',r['moving'],'off',r['off_avg'],'offmax',r['off_max'],'vmax',r['v_max'],'cmd',r['cmd_max'],'gain',r['gain_pan'],'age',r['look_age_ms'],'zone',r['zone'],'str',r['strength'],'ppl',r['people_max'])
print('---- excluding blocked stretch (off_avg>=35 and v_max<=8: camera not obeying)')
ok=[r for r in rows if not (r['off_avg']>=35 and r['v_max']<=8)]
print('kept',len(ok),'of',len(rows))
for z in (20.0,):
    pass
import itertools
def summ(sel,name):
    if not sel: return
    m=lambda k: S.median([r[k] for r in sel])
    print(f"{name}: n={len(sel)} moving med {m('moving')} off_avg med {m('off_avg')} off_max med {m('off_max')} vmax med {m('v_max')} age med {m('look_age_ms')}")
summ([r for r in ok if r['zone']<30],'zone 20%')
summ([r for r in ok if r['zone']>=60],'zone 69-79%')
summ([r for r in ok if r['zone']<30 and r['v_max']<=10],'zone 20%, calm minutes (vmax<=10)')
summ([r for r in ok if r['zone']>=60 and r['v_max']<=10],'zone 79%, calm minutes')
summ([r for r in ok if r['v_max']>=25],'walking minutes (vmax>=25)')
