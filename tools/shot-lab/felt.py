# What a viewer notices, from a trace (rows: rec, t, him, picture, ...; degrees; 30 rows a second).
#   off    how far from the middle on average, % of the width
#   big    share of the time more than 12 % off, %
#   un     picture travel beyond his own, % of the width a minute ("late travel")
#   push   rms acceleration of the picture, % of the width / s2
#   hard   pushes over 0.35 widths / s2, a minute
#   nb     a picture move of 2 % or more followed within 2.5 s by one the other way, a minute (back: their size)
#   r8     share of the time the picture stands with him more than 8 % off, %
#   calm   share of the time he stands during which the picture moves, %
import numpy as np
def per(t,s,c,W,BH):
    dt=np.median(np.diff(t));sm=lambda x,n:np.convolve(np.pad(x,n//2,'edge'),np.ones(n)/n,'valid')
    n=int(round(.2/dt))//2*2+1
    v=sm(np.gradient(c,t),n)/W;a=sm(np.gradient(v,t),n);vs=sm(np.gradient(s,t),2*n+1)/W;e=np.abs(s-c)/W
    # camera speed that is not him going that way: more than he does (10% spared), above what the eye picks up (2.5% of the width / s)
    un=np.maximum(0,np.abs(v)-np.maximum(.025,1.1*np.sign(v)*vs));un[np.abs(v)<.025]=0
    # moves out and back: a move of 2% of the width or more, and within 2.5 s of its end one the other way
    mv=np.abs(v)>.012;ed=np.flatnonzero(np.diff(np.r_[0,(mv*np.sign(v)).astype(int),0]));M=[]
    for a_,b in zip(ed[:-1],ed[1:]):
        if b>a_ and mv[a_]:
            amp=(c[min(b,len(c)-1)]-c[a_])/W
            if M and np.sign(amp)==np.sign(M[-1][2]) and t[a_]-M[-1][1]<.4: M[-1]=(M[-1][0],t[b-1],M[-1][2]+amp)
            else: M.append((t[a_],t[b-1],amp))
    M=[m for m in M if abs(m[2])>.02]
    P=[min(abs(p[2]),abs(q[2]),.25) for p,q in zip(M,M[1:]) if p[2]*q[2]<0 and q[0]-p[1]<2.5]
    back=sum(P);nb=len(P)
    st=np.abs(sm(np.gradient(s,t),n))<.08*BH;stand=st.sum()*dt;stmv=(st&(np.abs(np.gradient(c,t))>.02*BH)).sum()*dt;run_=sm(np.abs(v)>.012,1);starts=len(M)
    q=st&(np.abs(v)<.012);rs=np.r_[e[q],0.]
    return dict(rt=q.sum()*dt,re=e[q].sum()*dt,r8=(e[q]>.08).sum()*dt,stand=stand,stmv=stmv,starts=starts,T=(t[-1]-t[0])/60,off=e.sum()*dt,off2=(np.maximum(0,e-.05)**2).sum()*dt,big=(e>.12).sum()*dt,un=un.sum()*dt,push=(a**2).sum()*dt,hard=((np.abs(a)[1:]>.35)&(np.abs(a)[:-1]<=.35)).sum(),back=back,nb=nb,n=len(t)*dt)
def felt(D,W,BH):
    S={}
    for r in np.unique(D[:,0]):
        d=D[D[:,0]==r]
        if len(d)<90: continue
        for k,x in per(d[:,1],d[:,2],d[:,3],W,BH).items(): S[k]=S.get(k,0)+x
    m=S['T'];n=S['n']
    return dict(off=100*S['off']/n,offr=100*np.sqrt(S['off2']/n),big=100*S['big']/n,un=100*S['un']/m,push=100*np.sqrt(S['push']/n),hard=S['hard']/m,back=100*S['back']/m,nb=S['nb']/m,calm=100*S['stmv']/max(1,S['stand']),starts=S['starts']/m,rest=100*S['re']/max(1,S['rt']),r8=100*S['r8']/max(1,S['rt']))
KEYS=('off','offr','big','un','push','hard','back','nb','calm','starts','rest','r8')
HEAD='off-centre mean  beyond5%rms  time>12% | after-the-fact travel %W/min | push rms  hard/min | out-and-back %W/min  n/min | moves while he stands %  moves/min | rests off-centre %  >8% of the time'
fmt=lambda f:'%8.1f %10.1f %11.1f | %14.0f %12s | %8.1f %8.1f | %12.0f %10.1f | %12.1f %12.1f | %8.1f %8.1f'%(f['off'],f['offr'],f['big'],f['un'],'',f['push'],f['hard'],f['back'],f['nb'],f['calm'],f['starts'],f['rest'],f['r8'])
REF=dict(off=4.8,offr=4.4,un=60.,push=12.,hard=12.,back=25.,calm=8.)
def cost(f): return 1.0*f['off']/REF['off']+1.0*f['offr']/REF['offr']+1.2*f['un']/REF['un']+.8*f['push']/REF['push']+.4*f['hard']/REF['hard']+1.0*f['back']/REF['back']
