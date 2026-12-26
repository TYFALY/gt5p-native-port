"""Compare the driving physics levels: same timed inputs, the player's car read from the simulation.
  RACE_DIR=racetest SPAWN_DIR=racetest RACE_EXE=... python -u tools/drivetest.py TRACK 1 2 3     (knob 11: 1 = console, 2 = realistic, 3 = no aids)
Writes RACE_DIR/drive_<k>.txt: time, speed m/s | velocity x y z, heading | grip of the 4 tyres | load of the 4 tyres in N"""
import sys,os,time,struct,re; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import gt5,spawn
D=os.environ['RACE_DIR']; tr=sys.argv[1]; ks=sys.argv[2:]
W=lambda a:struct.unpack('>I',gt5.read(a,4))[0]
def log(): return open(D+'/game.log' if os.path.exists(D+'/game.log') and not os.path.exists(D+'/race.log') else max([D+'/'+f for f in os.listdir(D) if f.endswith('.log')],key=os.path.getmtime),errors='replace').read().replace('\0','')
def ctl(st):   # the player has control: the car's steering/gas come from the pad (state byte 3 leaves 1/2 = driven by the computer)
    return gt5.read(st+3,1)[0] not in (1,2) and gt5.read(st+4,1)[0]==0
def one(k,first):
    if not first: spawn.leave()
    gt5.cmd('knob 11 '+k); n0=log().count('[PHYS]'); spawn.race(tr)
    P=[q for q in re.findall(r'\[PHYS\] car (\d+) at (\w+) (level)',log()) if q[0]!='0']; car=int(P[-1][1],16); st=W(car+0xc); print('knob',k,'car',P[-1],'state %08x'%st,'pro',gt5.read(st+9,2).hex(),flush=True)
    f=open(D+'/drive_%s.txt'%k,'w'); t0=None; tw=time.perf_counter(); stage=0
    S=[(0,'C 60000 128 128'),(2,'Q 60000 128 128'),(3.5,'C 60000 128 128'),(6,'Q 60000 128 128'),(6.7,'CR 60000 128 128'),(9.2,'')]
    gt5.cmd('pad '+S[0][1])
    while time.perf_counter()-tw<75:
        b=gt5.read(st+0x680,0x60); v=struct.unpack('>24f',b); wh=[struct.unpack('>f',gt5.read(st+0x74+i*0x114+0x68,4))[0] for i in range(4)]; ld=[struct.unpack('>f',gt5.read(st+0x74+i*0x114+0x58,4))[0] for i in range(4)]
        sp=v[6]; now=time.perf_counter()
        if t0 is None:
            if ctl(st) and now-tw>1: t0=now; stage=1
            time.sleep(.02); continue
        t=now-t0
        if stage<len(S) and t>=S[stage][0]:
            if stage==len(S)-1: break
            gt5.cmd('pad '+S[stage][1]); stage+=1
        f.write('%.3f %.2f | %s | %s | %s\n'%(t,sp,' '.join('%.3f'%x for x in v[8:12]),' '.join('%.3f'%x for x in wh),' '.join('%.0f'%x for x in ld))); time.sleep(.03)
    f.close(); print('  rows done, stage',stage,flush=True)
for i,k in enumerate(ks): one(k,False)
