# Closed-loop simulation of the camera following a presenter. Units: share of picture width; seconds.
import numpy as np, sys
SONY=[0,0.875,1.55,2.075,2.4,2.6,2.8,3.0,3.2,3.45,3.875,4.7,6.375,9.75,14.5,19.5,25.25,31.75,38.25,46.5,59.0,74.0,89.0,104.5,120.0]
TH=[0.5,1.25,1.85,2.3,2.5,2.7,2.9,3.1,3.3,3.6,4.15,5.25,7.5,12,17,22,28.5,35,42,52.5,66.5,81.5,96.5,112]
def quant(x):
    s=np.sign(x); a=abs(x); n=0
    for t in TH:
        if a>=t: n+=1
    return int(s*n)
def scenario(name,T,dt):
    t=np.arange(0,T,dt)
    if name=='stand':  p=0*t
    elif name=='sway':   p=0.05*np.sin(2*np.pi*0.25*t)+0.02*np.sin(2*np.pi*0.7*t+1)
    elif name=='lean': p=np.where((t%6)<1.6,0.16*np.sin(np.pi*(t%6)/1.6)**2,0.0)       # leans 16 % out and back every 6 s
    elif name=='walk':                                                                       # walks back and forth, pauses
        v=np.zeros_like(t); per=12.0
        ph=t%per; v=np.where(ph<4,0.18,np.where(ph<6,0,np.where(ph<10,-0.18,0))); v=np.convolve(v,np.ones(int(.5/dt))/int(.5/dt),'same'); p=np.cumsum(v)*dt
    elif name=='fast':
        ph=t%8.0; v=np.where(ph<2.5,0.35,np.where(ph<4,0,np.where(ph<6.5,-0.35,0))); v=np.convolve(v,np.ones(int(.4/dt))/int(.4/dt),'same'); p=np.cumsum(v)*dt
    return t,p
class Old:   # the law in build 23: hysteresis, proportional, speed numbers
    def __init__(s,zone=0.10,pull=1.0,ff=1.0,person=True): s.zone=zone;s.pull=pull;s.ff=ff;s.person=person;s.moving=False;s.zv=0;s.fast=0
    def step(s,x,v_subj,dt):
        s.zv+= (v_subj-s.zv)*min(1,dt/0.25) if s.person else -s.zv
        s.fast = s.fast+dt if abs(s.zv)>0.06 else 0
        if not s.moving and (abs(x)>s.zone or s.fast>0.3): s.moving=True
        elif s.moving and abs(x)<0.3*s.zone and abs(s.zv)<0.02: s.moving=False
        if not s.moving: return 0.0
        pull=s.pull*(1.6 if abs(x)>0.3 else 1)
        return float(np.clip(pull*x+s.ff*s.zv,-0.6,0.6))
class New:   # operator model
    def __init__(s,zone=0.10,pull=1.0,ff=1.0,person=True,w=10.0,tau=0.06,dwell=0.6,look=0.8,twalk=0.3,catch=2.0,safe=False,kT=0.35):
        s.twalk=twalk;s.catch=catch;s._safe=safe;s.kT=kT
        s.zone=zone;s.pull=pull;s.ff=ff;s.person=person;s.w=w;s.tau=tau;s.dwell=dwell;s.look=look
        s.xf=0;s.xd=0;s.zv=0;s.out=0;s.moving=False;s.u=0;s.ud=0;s.walk=0;s.vwalk=0.10;s.latency=0.14;s.safe=s._safe
    def step(s,x,v_subj,dt):
        wf=2.0/s.tau; a=wf*wf*(x-s.xf)-2*wf*s.xd; s.xd+=a*dt; s.xf+=s.xd*dt       # error, smoothed twice over
        s.zv+= (v_subj-s.zv)*min(1,dt/0.3) if s.person else -s.zv
        ax=abs(s.xf)
        # outside the rest zone: wait before chasing, less the further out (a lean comes back by itself)
        if ax>s.zone: s.out+=dt*(1+3*max(0,(ax-s.zone)/s.zone))
        else: s.out=max(0,s.out-2*dt)
        s.walk = s.walk+dt if abs(s.zv)>s.vwalk else max(0,s.walk-dt)              # really walking: a steady pace, held
        if not s.moving and (s.out>s.dwell or ax>0.3 or s.walk>s.twalk): s.moving=True
        elif s.moving and ax<0.25*s.zone and abs(s.zv)<0.03 and abs(s.u)<0.03: s.moving=False; s.out=0
        tgt=0.0
        if s.moving:
            pull=s.pull*(1.6 if ax>0.3 else 1)
            ffk=1.0
            if s.safe:                                                              # slow looks: the loop must be slower than what it sees
                T=s.latency+0.30; pull=min(pull,s.kT/T); ffk=min(1.0,max(0.0,(0.45-s.latency)/0.25))
            if s.xf*s.zv>0 and abs(s.zv)>0.06: pull*=s.catch                          # walking away from the middle: catch up briskly
            zv=np.sign(s.zv)*max(0,abs(s.zv)-0.02)                                  # speed, less the flicker of a standing person
            tgt=float(np.clip(pull*s.xf+s.ff*ffk*zv,-0.6,0.6))
        acc=s.w*s.w*(tgt-s.u)-2*s.w*s.ud; s.ud+=acc*dt; s.u+=s.ud*dt               # the command itself eases in and out
        return s.u
def run(ctl,scen,fine,gain=1.0,person=True,T=60,noise=0.004,seed=1,adapt=True,det=None,lat_=None,gmin=0.2,gmax=5.0):
    dt=1/60.; t,p=scenario(scen,T,dt); rng=np.random.default_rng(seed)
    cam=0.0; rate=0.0; rd=0.0; wh=9.5                       # head: eases to the asked speed (tracking smoothness 0.5 s)
    det_dt=0.1 if person else 1/12.; lat=0.09 if person else 0.12
    if det: det_dt=det
    if lat_: lat=lat_
    if hasattr(ctl,'latency'): ctl.latency=lat+det_dt/2
    hist=[]; camh=[]; xm=0.0; vm=0.0; ego=0.0; last_det=-1; prev=None; out=[]; g=1.0; ulag=0.0
    for i,ti in enumerate(t):
        hist.append(p[i]-cam); camh.append(cam)
        if ti-last_det>=det_dt:
            last_det=ti; k=max(0,i-int(lat/dt)); z=hist[k]+rng.normal(0,noise)
            if prev is not None:
                vm+=0.5*((z-prev[1])/(ti-prev[0])-vm)
                ego=(camh[k]-prev[2])/(ti-prev[0])+rng.normal(0,0.004)       # camera's own speed, seen in the background of the same two pictures
            prev=(ti,z,camh[k]); xm=z
        x=xm+vm*lat if person else xm                           # the tracker's prediction of where the person is now
        u=ctl.step(x,(vm+ego) if person else 0.0,dt)
        if person and adapt:                                    # learn how strongly the head answers
            ulag+=(u-ulag)*min(1,dt/0.45)
            if abs(ulag)>0.03 and abs(ego)>0.02: g+=(float(np.clip(ego/ulag,gmin,gmax))-g)*min(1,dt/1.5)
        cmd=u/g
        if fine: asked=cmd
        else:
            n=quant(cmd*52.0); asked=np.sign(n)*SONY[abs(n)]/52.0
        want=asked*gain
        a=wh*wh*(want-rate)-2*wh*rd; rd+=a*dt; rate+=rd*dt; cam+=rate*dt
        out.append((ti,p[i],cam,rate,rd,asked))
    o=np.array(out); err=o[:,1]-o[:,2]; acc=o[:,4]; jerk=np.gradient(acc,dt)
    starts=int(np.sum((np.abs(o[1:,3])>0.004)&(np.abs(o[:-1,3])<=0.004)))
    rev=int(np.sum(np.sign(o[1:,3])*np.sign(o[:-1,3])<0))
    return dict(err_rms=100*np.sqrt(np.mean(err**2)),err_max=100*np.abs(err).max(),acc_rms=100*np.sqrt(np.mean(acc**2)),jerk_rms=100*np.sqrt(np.mean(jerk**2)),starts=starts*60/T,rev=rev*60/T,moving=100*np.mean(np.abs(o[:,3])>0.004)),o
if __name__=='__main__':
    print('%-6s %-7s %-5s %5s | %7s %7s | %8s %9s | %7s %7s %6s'%('scene','mode','law','gain','err rms','err max','accel','jerk','starts','reverse','moving'))
    for person in (True,):
        for scen in ('stand','sway','lean','walk','fast'):
            for gain in (1.0,0.4,2.5):
                for nm,mk,fine in (('old',Old,False),('new',New,True)):
                    r=[run(mk(person=person),scen,fine,gain,person,seed=s)[0] for s in (1,2,3)]
                    m={k:np.mean([q[k] for q in r]) for k in r[0]}
                    print('%-6s %-7s %-5s %5.1f | %6.1f%% %6.1f%% | %8.2f %9.1f | %7.1f %7.1f %5.0f%%'%(scen,'person' if person else 'face',nm,gain,m['err_rms'],m['err_max'],m['acc_rms'],m['jerk_rms'],m['starts'],m['rev'],m['moving']))
