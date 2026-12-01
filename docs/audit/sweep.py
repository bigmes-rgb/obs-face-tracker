# Current law vs proposed structure on standard moves; video-delay and head-ramp sweeps (docs/AUDIT.md Section 5.3).
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np, loopsim as L, synth
S=L.SIZE; dt=synth.dt
def summary(name, design='cur', law_kw=None, **kw):
    t,x,stop=synth.scen(name); cfg=L.Cfg(**kw); r=L.run(x,dt,cfg,design,law_kw=law_kw); v=r['v']; e=r['err']
    after=t>stop; m=np.abs(v)>0.005*S; last=np.where(m)[0][-1]
    sv=np.sign(v[after][np.abs(v[after])>0.01*S]); rev=int(np.sum(sv[1:]!=sv[:-1])) if len(sv)>1 else 0
    sgn=np.sign(x[-1]-x[0])
    return dict(start=t[np.where(m)[0][0]]-2, after_s=min(t[last]-stop, t[-1]-stop), after_pct=100*np.sum(np.abs(v[after]))*dt/S,
                moved_pct=100*abs(x[-1]-x[0])/S, reversals=rev, overshoot_pct=100*max(0,-np.min(sgn*e[after]))/S,
                err_walk_pct=100*np.max(np.abs(e[(t>2)&(t<stop)]))/S, final_pct=100*abs(e[-1])/S)
def fmt(d): return 'start %.2f s | still moving %.1f s after stop | travel after stop %.0f%% (he moved %.0f%%) | reversals %d | overshoot %.1f%% | worst lag in walk %.0f%% | final %.1f%%'%(d['start'],d['after_s'],d['after_pct'],d['moved_pct'],d['reversals'],d['overshoot_pct'],d['err_walk_pct'],d['final_pct'])
if __name__=='__main__':
    for fol in (True, False):
      print('CURRENT LAW,', 'follower (build 40)' if fol else 'detector only, look 0.25 s (build 37)')
      for vd in (0.0,0.06,0.10,0.16):
        print('  video %3.0f ms: %s'%(vd*1000, fmt(summary('step and stop', video_delay=vd, follower=fol))))
    print('CURRENT LAW, follower, video 0.10, head trackRamp sweep')
    for tr in (0.2,0.5,1.0):
        print('  ramp %.1f s: %s'%(tr, fmt(summary('step and stop', video_delay=0.10, track_ramp=tr))))
