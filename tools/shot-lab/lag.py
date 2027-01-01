# The measures for a picture that is not held back (after tools/motor_sim_score.py on the plugin's branch, with three
# additions): from a trace at 30 rows a second (rec, t, him, picture; degrees) and the picture's width W.
#   lag      s by which the picture's speed comes after the person's own (where the two go together best), all moves
#   lag_s    the same for small moves by themselves (under 12 % of the width from start to end)
#   off/big  how far from the middle on average, % of the width; share of the time more than 12 % off
#   un       picture travel beyond their own, % of the width a minute ("late travel")
#   hard     pushes over 0.35 widths / s2 a minute, split: h_with (the way they are going or setting off), h_ag
#            (against it), h_st (while they stand: slower than 3 % a second for a quarter second either side)
#   stmv     share of the time they stand during which the picture moves faster than 1 % of the width a second
#   drift    how fast the picture moves while they stand, % of the width a second: mean, and drift90 its 90th percentile
#   moves    picture moves begun, a minute
import numpy as np
def score2(P,W):
    """P: rows rec,t,him,picture (degrees) at 30 a second"""
    C={};Cs={};o=[];T=0;un=st=mv=mo=0;hw=ha=hs=0;drift=[]
    k=np.hanning(11)[1:-1];k/=k.sum();sm=lambda x:np.convolve(np.pad(x,4,'edge'),k,'valid')
    for r in np.unique(P[:,0]):
        d=P[P[:,0]==r]
        if len(d)<90: continue
        p=d[:,2];c=d[:,3]
        v=np.gradient(sm(c))*30/W;vp=sm(np.gradient(sm(p))*30/W);a=np.gradient(sm(v))*30;ap=np.gradient(sm(vp))*30;e=(p-c)/W;o.append(abs(e));T+=len(d)/30
        x=np.maximum(0,abs(v)-np.maximum(.025,1.1*np.sign(v)*vp));un+=x.sum()/30
        q=abs(vp)<.03;st+=q.sum();mv+=(q&(abs(v)>.01)).sum();m=abs(v)>.01;mo+=(m[1:]&~m[:-1]).sum();drift.append(abs(v)[q])
        # hard pushes: while he stands (slower than 3 % a second for a quarter second either side), with him (the push goes the
        # way he is going or setting off, within 0.4 s), or against him
        on=np.flatnonzero((abs(a)[1:]>.35)&(abs(a)[:-1]<=.35))+1
        for i in on:
            w=slice(max(0,i-8),i+9);w2=slice(max(0,i-12),i+13)
            if np.all(abs(vp[w])<.03): hs+=1
            elif np.sign(a[i])*vp[w2][np.argmax(abs(vp[w2]))]>0 and np.sign(a[i])*np.sign(v[min(len(v)-1,i+6)])>=0: hw+=1
            else: ha+=1
        # his moves: stretches faster than 3 % of the width a second; small: under 12 % of the width from start to end
        g=abs(vp)>.03;ed=np.flatnonzero(np.diff(np.r_[0,g.astype(int),0]));small=np.zeros(len(p),bool)
        for a_,b in zip(ed[::2],ed[1::2]):
            if abs(p[min(b,len(p)-1)]-p[a_])/W<.12: small[max(0,a_-9):min(len(p),b+30)]=True
        for L in range(0,50):
            n=len(vp)-L
            C.setdefault(L,[]).append(np.c_[vp[:n],v[L:L+n]]);Cs.setdefault(L,[]).append(np.c_[vp[:n][small[:n]],v[L:L+n][small[:n]]])
    cr=lambda C:[np.corrcoef(np.concatenate(C[L]).T)[0,1] for L in range(50)]
    r=cr(C);rs=cr(Cs);o=np.concatenate(o);m=T/60;dr=np.concatenate(drift)
    return dict(lag=int(np.argmax(r))/30,lag_s=int(np.argmax(rs))/30,off=100*o.mean(),big=100*(o>.12).mean(),hard=(hw+ha+hs)/m,h_with=hw/m,h_ag=ha/m,h_st=hs/m,un=100*un/m,
                stmv=100*mv/max(1,st),drift=100*dr.mean(),drift90=100*np.percentile(dr,90),moves=mo/m)
K2=('lag','lag_s','off','big','un','hard','h_with','h_ag','h_st','stmv','drift','drift90','moves')
HEAD2='%-46s | lag  small | off >12%% | late | hard = with + against + standing | moves while he stands: %% of time, mean and 90th %%W/s | moves/min'%''
def line2(n,f): return '%-46s | %.2f %.2f | %4.1f %4.1f | %4.0f | %4.1f = %4.1f + %4.1f + %4.1f | %4.0f  %4.2f %4.2f | %4.0f'%((n,)+tuple(f[k] for k in K2))
def pool2(L):
    return {k:np.average([f[k] for f,_ in L],weights=[w for _,w in L]) for k in K2}
