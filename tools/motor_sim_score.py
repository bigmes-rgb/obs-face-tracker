"""How a camera path does against the person's: how long it sets off after them, how far off, pushes, moves.

    python3 tools/motor_sim_score.py out.csv      (rows of tools/motor_sim.cpp: piece, t, person, camera, width; degrees)
"""
import numpy as np,sys
def sc(fn):
    D=np.loadtxt(fn,delimiter=',');o=[];T=0;hard=un=st=mv=mo=0;C={}
    for n in np.unique(D[:,0]):
        d=D[D[:,0]==n];dt=np.median(np.diff(d[:,1]));s=max(1,int(round(1/30./dt)));d=d[::s];W=d[0,4];P=d[:,2];c=d[:,3];k=np.hanning(11)[1:-1];k/=k.sum();sm=lambda x:np.convolve(np.pad(x,4,'edge'),k,'valid')
        v=np.gradient(sm(c))*30/W;vp=sm(np.gradient(sm(P))*30/W);a=np.gradient(sm(v))*30;e=(P-c)/W;o.append(abs(e));T+=len(d)/30
        x=np.maximum(0,abs(v)-np.maximum(.025,1.1*np.sign(v)*vp));un+=x.sum()/30;hard+=((abs(a)[1:]>.35)&(abs(a)[:-1]<=.35)).sum();q=abs(vp)<.03;st+=q.sum();mv+=(q&(abs(v)>.01)).sum();m=abs(v)>.01;mo+=(m[1:]&~m[:-1]).sum()
        for L in range(0,50): C.setdefault(L,[]).append(np.c_[vp[:len(vp)-L or None][:len(vp)-L],v[L:]])
    r=[np.corrcoef(np.concatenate(C[L]).T)[0,1] for L in range(50)];i=int(np.argmax(r));o=np.concatenate(o);m=T/60
    return 'sets off %.2f s after him | off centre %.1f %%, over 12 %%: %.1f %% | hard %.1f/min | unneeded %.2f w/min | moving while he stands %.0f %% | moves %.0f/min'%(i/30,100*o.mean(),100*(o>.12).mean(),hard/m,un/m,100*mv/st,mo/m)
print(sc(sys.argv[1]))
