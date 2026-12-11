import numpy as np, sys
sys.path.insert(0,'/home/claude/ctl'); import sim
def load(fn):
    R=[]
    for l in open(fn):
        p=l.split()
        if len(p)<8+51: R.append([float(p[0])]+[np.nan]*57); continue
        R.append([float(p[0])]+[float(v) for v in p[2:8]]+[float(v) for v in p[8:59]])
    return np.array(R)
def cands(R):
    t=R[:,0]; x0,y0,x1,y1=R[:,1],R[:,2],R[:,3],R[:,4]; k=R[:,7:].reshape(-1,17,3)
    def mid(idx,need):
        c=k[:,idx,2]>=0.35; n=c.sum(1); x=np.where(c,k[:,idx,0],0).sum(1)/np.maximum(n,1); y=np.where(c,k[:,idx,1],0).sum(1)/np.maximum(n,1)
        bad=n<need; x[bad]=np.nan; y[bad]=np.nan; return x,y
    hx,hy=mid([0,1,2,3,4],3); sx,sy=mid([5,6],2); px,py=mid([11,12],2)
    tor=np.where(np.isnan(px),sx,(sx+px)/2)
    return t,{'box centre':(x0+x1)/2,'head':hx,'shoulders':sx,'hips':px,'torso (shoulders+hips)':tor},{'box top':y0,'head':hy,'shoulders':sy},(y1-y0)
def smooth(v,n):
    m=~np.isnan(v); vv=np.interp(np.arange(len(v)),np.where(m)[0],v[m]); k=np.ones(n)/n; return np.convolve(np.pad(vv,(n//2,n//2),mode='edge'),k,'valid')[:len(v)],vv
def report(fn,name,W=640.,H=360.,virt=None):
    R=load(fn); t,X,Y,bh=cands(R); n=len(t)
    print('\n== %s: %d frames, person found in %.1f%%, body box %.0f px tall (median)'%(name,n,100*np.mean(~np.isnan(R[:,1])),np.nanmedian(bh)))
    print('   flicker = how much the point jumps around its own half-second average, in %% of the picture; found = how often it is available')
    for nm,v in X.items():
        s,vv=smooth(v,15); print('   left-right  %-24s flicker %.2f%%   found %5.1f%%'%(nm,100*np.sqrt(np.nanmean((vv-s)**2))/W,100*np.mean(~np.isnan(v))))
    for nm,v in Y.items():
        s,vv=smooth(v,15); print('   up-down     %-24s flicker %.2f%%   found %5.1f%%'%(nm,100*np.sqrt(np.nanmean((vv-s)**2))/H,100*np.mean(~np.isnan(v))))
    if virt:
        # A pretend camera with a tighter picture follows each candidate through the movement law in the plugin.
        print('   pretend camera (picture %.0f%% of this one), same movement law, looking 10 times a second:'%(virt*100))
        for nm,v in X.items():
            s,vv=smooth(v,3); p=vv/(virt*W)
            for label,mk in (('new',lambda:sim.New(twalk=0.5,catch=1.0,tau=0.06,dwell=0.6)),('old',lambda:sim.Old())):
                ctl=mk(); dt=1/30.; cam=p[0]; rate=0; rd=0; wh=9.5; xm=0; vm=0; prev=None; last=-1; hist=[]; camh=[]; mv=0; st=0; was=False; errs=[]; ego=0
                for i in range(n):
                    hist.append(p[i]-cam); camh.append(cam)
                    if t[i]-last>=0.1:
                        last=t[i]; kk=max(0,i-3); z=hist[kk]
                        if prev is not None: vm+=0.5*((z-prev[1])/(t[i]-prev[0])-vm); ego=(camh[kk]-prev[2])/(t[i]-prev[0])
                        prev=(t[i],z,camh[kk]); xm=z
                    for _ in range(3):                                   # three small steps a frame: the law needs a short step
                        h=dt/3; u=ctl.step(xm+vm*0.09,vm+ego,h); a=wh*wh*(u-rate)-2*wh*rd; rd+=a*h; rate+=rd*h; cam+=rate*h
                    m=abs(rate)>0.004; mv+=m; st+=(m and not was); was=m; errs.append(p[i]-cam)
                e=np.abs(np.array(errs))
                print('      %s law, aim at %-24s camera moving %4.1f%% of the time, %4.1f starts a minute, person off-centre %4.1f%% typical / %4.1f%% worst'%(label,nm,100*mv/n,st*60/(n/30.),100*np.median(e),100*e.max()))
if __name__=='__main__':
    report('wide.txt','WIDE SHOT (still camera, he walks and gestures)',virt=0.4)
    report('tight.txt','TIGHT SHOT (operator on the camera)')
