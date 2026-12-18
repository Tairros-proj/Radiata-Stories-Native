"""Compile the normal, clustered and injured field-monster selectors.

Each row: actor, low-health % threshold, low mode (0 none, 1 withdraw,
2 change decision table, 3 guard/ranged), near/far limits, cluster count/radius, retreat
distance; then near/far, alert near/far, injured near/far and injured
alert near/far. Each tuple holds three exclusive roll bounds (idle, attack,
control; remainder checks utility) and two exclusive timer limits (idle,
after attack). Unused tuples are zero. In withdraw mode the first injured
interval instead tries to flee or control, and the attack has no post-wait.
V2 appends a response chance for the direct incoming-contact -> selector
108 hook. Zero denotes no such direct lane, not "no reactions of any kind".
V3 appends guard clip, pre-strike withdrawal distance/ticks, reactive
withdrawal distance/ticks/guard ticks, guarded reaction roll ends for
withdraw/attack and critical attack, critical retreat ticks, guard ticks
and return clip. Mode 3's ordinary idle is timed facing guard. Its
critical far lane has no direct strike. No property-10 fallback is
exported unless selector 104 is available.

US BCB component 8/1: 1020/1022 0xb00..13c4 and 0x13c8..16a8;
1008 0x23c..618, 1046 0x4a0..974. Follow the actual branch destinations,
not an opcode or random-value search. The multi-branch interruption and
order hooks remain separate from the direct contact response.
"""
import struct

from native_combat_action_profile import action_profile, selection_key
from native_combat_behavior import behavior
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset


EMPTY = (0, 0, 0, 0, 0)
G0, G1, G2 = 0xff0001, 0xff0101, 0xff0201
TIMER, TARGET, RESULT, C0, C1 = 0xff0002, 0xff0004, 0xff0005, 0xff0006, 0xff0106
SELF = 0xfffffffe


class Selector:
    def __init__(self, data):
        graph = behavior(data)
        self.rows = graph['instructions']
        self.index = {r['offset']:i for i,r in enumerate(self.rows)}
        self.groups = graph['groups']
        self.start = self.index[graph['hooks'][1]]
        self.incoming = self.index.get(graph['hooks'][3])

    def check(self, i, opcode, flags=0, *args):
        require(0 <= i < len(self.rows), 'Truncated field AI selector')
        r = self.rows[i]
        words = r['operands']
        require((r['opcode'],r['flags'],len(words)) == (opcode,flags,len(args)) and
                all(a is None or a==w for a,w in zip(args,words)),
                f"Unsupported field AI selector at {r['offset']:#x}")
        return words

    def jump(self, i, flags, destination=None, test=C0):
        ptr, _ = self.check(i,0x1009,flags,None,1 if flags==1 else test)
        target = self.index[ptr]
        require(destination is None or target==destination, 'Changed field AI jump target')
        return target

    def health(self):
        i=self.start
        if len(self.groups)==1:
            self.check(i,4,0,0)
            self.check(i+1,0)
            return 0,0
        require(len(self.groups)==2, 'Unexpected field AI groups')
        mode=2
        if self.rows[i]['operands']==[2,SELF]:
            # A state-mask interrupt can also force this injured group.
            self.check(i,0x2016,5,2,SELF)
            self.check(i+1,0x1000,0,C0,RESULT)
            self.check(i+2,0x1005,1,C0,256)
            self.jump(i+3,4,i+5)
            self.check(i+4,4,0,1)
            i+=5
            mode=1
        self.check(i,0x2016,5,0,SELF)
        self.check(i+1,0x1000,0,C0,RESULT)
        self.check(i+2,0x1002,1,C0,1)
        threshold=self.check(i+3,0x1007,1,0x04ff0106,C0,None)[2]
        require(0<threshold<100, 'Invalid field AI health threshold')
        for j,low,high,dest in ((i+3,threshold,100,i+12),(i+7,0,threshold,i+14)):
            self.check(j,0x1007,1,0x04ff0106,C0,low)
            self.check(j+1,0x1007,1,0x03ff0206,C0,high)
            self.check(j+2,0x1005,0,C1,0xff0206)
            self.jump(j+3,0,dest,C1)
        self.jump(i+11,1,i+15)
        self.check(i+12,4,0,0)
        self.jump(i+13,1,i+15)
        self.check(i+14,4,0,1)
        self.check(i+15,0)
        return threshold,mode

    def intervals(self, i, count, *, catch_all=False):
        limits,targets=[],[]
        base=0
        for j in range(i,i+4*count,4):
            if catch_all and j==i+4*(count-1):
                base=0x80000000
            self.check(j,0x1007,1,0x04ff0006,RESULT,base)
            top=self.check(j+1,0x1007,1,0x03ff0106,RESULT,None)[2]
            self.check(j+2,0x1005,0,C0,C1)
            targets.append(self.jump(j+3,0))
            require(base<top or (base==0x80000000 and top==0x7fffffff),'Invalid field AI interval')
            limits.append(top)
            base=top
        return limits,targets,self.jump(i+4*count,1)

    def timer(self, i):
        limit=self.check(i,6,0,0,None)[1]
        require(0<limit<=65535,'Invalid field AI wait')
        return limit

    def timeout(self, i):
        self.check(i,0x1007,1,0x02ff0006,TIMER,0)
        self.jump(i+1,4,i+3)
        self.check(i+2,1)
        self.check(i+3,0)

    def verify_states(self, group, strike, withdraw, *, guarded=False):
        states=group['states']
        if not withdraw and not guarded:
            start,end=map(self.index.get,states[1]['steps'])
            self.check(start,0x2000)
            self.check(start+1,0x1000,0,TIMER,G0)
            self.check(start+2,2)
            self.check(start+3,0)
            self.timeout(end)
        elif withdraw:
            start=self.index[states[1]['hooks'][0]]
            self.check(start,0x2001,0x17d,0,0x3f800000,0x43340000,0xfffffffd,3)
            self.check(start+1,0x1000,1,TIMER,120)
            end=self.index[states[1]['steps'][0]]
            self.check(end,0x201b,1,0xfffffffd)
            self.check(end+1,0x1007,0,0x03ff0006,G0,RESULT)
            self.check(end+2,0x1007,1,0x02ff0106,TIMER,0)
            self.check(end+3,0x1006,0,C0,C1)
            self.jump(end+4,4,end+7)
            self.check(end+5,0x1000,1,G0,60)
            self.check(end+6,4,0,0x60001)
            self.check(end+7,0)
        if strike==3:
            guard=self.index[states[2]['steps'][0]]
            self.check(guard,0x200f,1,1)
            self.check(guard+1,6,0,60,120)
            self.check(guard+2,0x1000,0,TIMER,RESULT)
        steps=[self.index[k] for k in states[strike]['steps']]
        require(len(steps)==11, 'Unknown field AI action lifecycle')
        self.check(steps[2]+4,0x13,0,G0)
        self.check(steps[3]+16,0x2005,4,G0,0)
        # 1022: 0x2324 waits for the attack to leave status 6/7.
        i=steps[7]
        self.check(i,0x2015,1,SELF)
        self.check(i+1,0x1007,1,C0,RESULT,6)
        self.check(i+2,0x1007,1,C1,RESULT,7)
        self.check(i+3,0x1006,0,C0,C1)
        self.jump(i+4,4,i+6)
        self.check(i+5,0)
        self.check(i+6,2)
        # 0x23a0..24a4: g1 & 36 gates the timer. A category-3 call
        # writes g1=0, so never transfer a previous strike's delay to it.
        i=steps[9]
        self.check(i,0x2015,1,SELF)
        self.check(i+1,0x1007,1,C0,RESULT,3)
        self.jump(i+2,4,i+4)
        self.check(i+3,0)
        self.check(i+4,0x1000,0,C0,G1)
        self.check(i+5,0x1005,1,C0,36)
        self.jump(i+6,4,i+20)
        self.check(i+18,0x1000,0,TIMER,G2)
        self.check(i+19,2)
        self.check(i+20,1)
        self.check(i+21,0)
        self.timeout(steps[10])
        if withdraw:
            i=steps[8]
            self.check(i,0x1000,0,C0,G1)
            self.check(i+1,0x1005,1,C0,1)
            self.jump(i+2,4,i+4)
            self.check(i+3,0x2009)
            self.check(i+4,2)
            self.check(i+5,0)

    def control(self, i, group):
        self.check(i,0x2016,5,11,SELF)
        self.check(i+1,0x1007,1,C0,RESULT,1)
        self.jump(i+2,4,i+5)
        self.check(i+3,0x200b,0,TARGET)
        self.check(i+4,4,0,0x20000|group)

    def contact_response(self, group, strike):
        """The simple group hook uses the last incoming record once, at age 0.

        3ddc48 reads v11c (updated by 39d59c); 3d7278 resets the self-age
        on a new timestamp. It isn't a per-frame roll during hit stun.
        """
        i=self.index.get(group['hooks'][1])
        require(i is not None,'Missing field response hook')
        if strike!=2:
            # More complex families test a different flag and a number of
            # distinct outcomes. Don't grant them a generic retaliation.
            self.check(i,0x1007,1,C0,0x30800,0)
            self.check(i+4,0x201a,1,SELF)
            return 0
        require(len(self.groups)==1 and self.incoming is not None,
                'Unresolved group-dependent contact response')
        actor,kind,age=RESULT+256,RESULT+512,RESULT+768
        attacker=TARGET+256
        self.check(i,0x201a,1,SELF)
        self.check(i+1,0x1007,1,C0,age,0)
        self.check(i+2,0x1007,1,0x01000000|C1,actor,0xffffffff)
        self.check(i+3,0x1005,0,C0,C1)
        self.jump(i+4,4,i+20)
        self.check(i+5,0x1007,1,0x03000000|C0,kind,2)
        self.jump(i+6,4,i+8)
        self.check(i+7,0)
        self.check(i+8,0x1000,0,attacker,actor)
        self.check(i+9,0xe002,4,attacker,SELF)
        self.check(i+10,0x1007,1,C0,RESULT,1)
        self.jump(i+11,4,i+13)
        self.check(i+12,0)
        self.check(i+13,6,0,0,100)
        chance=self.check(i+14,0x1007,1,0x03000000|C0,RESULT,None)[2]
        require(0<chance<=100,'Invalid contact response chance')
        self.jump(i+15,4,i+20)
        self.check(i+16,0x200b,0,attacker)
        self.check(i+17,0x1000,1,G0,108)
        self.check(i+18,0x1000,1,G1,0)
        self.check(i+19,4,0,(strike<<16)|group['index'])
        self.check(i+20,0)
        # The program-level contact callback resets non-strike decisions;
        # it does not cut the current animation short. Step 1 waits for
        # action eligibility. Flag zero skips both 2009 and the post timer.
        h=self.incoming
        self.check(h,0x1007,1,C0,0x10800,0)
        self.jump(h+1,4,h+3)
        self.check(h+2,1)
        self.check(h+3,0)
        state=group['states'][strike]
        self.check(self.index[state['hooks'][0]],0x1000,1,0x10800,1)
        self.check(self.index[state['hooks'][2]]+1,0x1000,1,0x10800,0)
        for step,mask in ((1,2),(8,1)):
            j=self.index[state['steps'][step]]
            if step==1:
                self.check(j,0x2015,1,SELF)
                self.check(j+1,0x1007,1,C0,kind,0)  # 2015 cell 2: ready
                self.jump(j+2,4,j+4)
                self.check(j+3,0)
                j+=4
            self.check(j,0x1000,0,C0,G1)
            self.check(j+1,0x1005,1,C0,mask)
            self.jump(j+2,4,j+4)
            self.check(j+3,0x2009)
            self.check(j+4,2)
            self.check(j+5,0)
        return chance

    def roll(self, i, group, strike, *, alert=False, withdraw=False, guarded=False,
             prestrike=False, no_attack=False):
        self.check(i,6,0,0,100)
        has_wait=not alert
        has_control=strike==3 and not guarded
        limits,targets,end=self.intervals(i+1,2+has_wait+has_control-no_attack)
        require(limits.pop()==100,'Incomplete field AI roll')
        action=(strike<<16)|group
        wait=idle=post=distance=0
        if has_wait:
            wait=limits.pop(0)
            p=targets.pop(0)
            if withdraw:
                self.check(p,0x2018,1,SELF)
                self.check(p+1,0x1007,1,0x02ff0006,0xff0205,1)
                self.jump(p+2,4,p+9)
                self.control(p+3,group)
                self.jump(p+8,1,p+12)
                distance=self.check(p+9,0x1000,1,G0,None)[1]
                require(0<distance<65536,'Invalid retreat distance')
                self.check(p+10,0x200b,0,TARGET)
                self.check(p+11,4,0,0x10000|group)
                self.jump(p+12,1,end)
            else:
                if guarded:
                    self.check(p,0x200b,0,TARGET)
                    p+=1
                idle=self.timer(p)
                self.check(p+1,0x1000,0,G0,RESULT)
                self.check(p+2,4,0,(0x70000 if guarded else 0x10000)|group)
                self.jump(p+3,1,end)
        attack=wait
        if not no_attack:
            p=targets.pop(0)
            attack=limits.pop(0)
            self.check(p,0x200b,0,TARGET)
            self.check(p+1,0x1000,1,G0,108)
            self.check(p+2,0x1000,1,G1,1 if withdraw else 4)
            if not withdraw:
                post=self.timer(p+3)
                self.check(p+4,0x1000,0,G2,RESULT)
                p+=2
            self.check(p+3,4,0,0x50000 if prestrike else action)
            self.jump(p+4,1,end)
        control=attack
        if has_control:
            control=limits.pop(0)
            p=targets.pop(0)
            self.control(p,group)
            self.jump(p+5,1,end)
        p,=targets
        self.check(p,0x2016,5,7,SELF)
        self.check(p+1,0x1007,1,C0,RESULT,1)
        self.jump(p+2,4,end)
        self.check(p+3,0x1000,1,G0,103)
        self.check(p+4,0x1000,1,G1,0)
        self.check(p+5,4,0,action)
        require(p+6==end, 'Changed field AI utility exit')
        return (wait,attack,control,idle,post),distance,end

    def _withdrawal(self,state,prestrike):
        i=self.index[state['hooks'][0]]
        self.check(i,0x2001,0x17d,0,0x3f800000,0x43340000,0xfffffffd,3)
        def positive(n, *, floating=False):
            if floating:
                n,=struct.unpack('<f',struct.pack('<I',n))
            require(0<n<=65535 and int(n)==n,'Invalid withdrawal parameter')
            return int(n)
        ticks=positive(self.check(i+1,0x1000,3 if prestrike else 1,TIMER,None)[1],floating=prestrike)
        self.check(i+2,0)
        i=self.index[state['steps'][0]]
        self.check(i,0x201b,1,0xfffffffd)
        distance=positive(self.check(i+1,0x1007,3,0x05ff0006,RESULT,None)[2],floating=True)
        self.check(i+2,0x1007,1,0x02ff0106,TIMER,0)
        self.check(i+3,0x1006,0,C0,C1)
        guard=0
        if not prestrike:
            guard=positive(self.check(i+5,0x1000,1,G0,None)[1])
        self.jump(i+4,4,i+6+(not prestrike))
        self.check(i+5+(not prestrike),4,0,0x30000 if prestrike else 0x70000)
        self.check(i+6+(not prestrike),0)
        return distance,ticks,guard

    def _guard_reaction(self,state,near,g):
        i=self.index[state['hooks'][0]]
        self.check(i,0x200f,1,1)
        self.check(i+1,0x2006,7,0,0xfffffffd)
        self.check(i+2,0x1000,0,TIMER,G0)
        self.check(i+3,0)
        self.timeout(self.index[state['hooks'][1]])
        i,j=map(self.index.get,state['steps'])
        self.check(i,0x201b,1,0xfffffffd)
        self.check(i+1,0x1007,3,0x02ff0006,RESULT,struct.unpack('<I',struct.pack('<f',near))[0])
        self.check(i+3,0x2015,1,0xfffffffd)
        self.check(i+4,0x1007,1,C0,RESULT,6)
        self.jump(i+2,4,j-1)
        self.jump(i+5,4,j-1)
        self.check(i+6,6,0,0,100)
        if g==0:
            limits,(a,b),end=self.intervals(i+7,2)
            self.check(a,4,0,0x10000)
            self.jump(a+1,1,end)
        else:
            limits=[self.check(i+7,0x1007,1,0x03ff0006,RESULT,None)[2]]
            end=self.jump(i+8,4)
            b=i+9
        require(0<limits[-1]<=100 and b+3==end==j-2,'Changed guard response lane')
        self.check(b,0x1000,1,G0,108)
        self.check(b+1,0x1000,1,G1,0)
        self.check(b+2,4,0,0x30000|g)
        self.check(end,2)
        self.check(end+1,0)
        self.check(j,0x2015,1,0xfffffffd)
        self.check(j+1,0x1007,1,0x01ff0006,RESULT,6)
        self.jump(j+2,4,j+4)
        self.check(j+3,3,0,0)
        self.check(j+4,0)
        return limits

    def _guarded_ranges(self,i,g,tables):
        # Property 6 is nonzero, so jump over the melee-only table.
        self.check(i,0x2016,5,6,SELF)
        self.check(i+1,0x1007,1,C0,RESULT,0)
        p=self.jump(i+2,4)
        self.check(p,0x201b,0,TARGET)
        bounds,targets,end=self.intervals(p+1,3,catch_all=True)
        near,far,catch=bounds
        require(0<near<far<65536 and catch==0x7fffffff,'Changed ranged distance bounds')
        distance=0
        for band,t in enumerate(targets[:2]):
            row,d,finish=self.roll(t,g,3,guarded=not g,withdraw=bool(g),
                                   prestrike=not g and not band,no_attack=bool(g and band))
            tables[4*g+band]=row
            self.jump(finish,1,end)
            require(not distance or distance==d,'Inconsistent critical retreat distance')
            distance=d
        j=targets[2]
        self.check(j,0x2016,5,10,SELF)
        self.check(j+1,0x1007,1,C0,RESULT,1)
        self.jump(j+2,4,end)
        self.check(j+3,0x200b,0,TARGET)
        self.check(j+4,0x1000,1,G0,104)
        self.check(j+5,0x1000,1,G1,0)
        self.check(j+6,4,0,0x30000|g)
        require(j+7==end,'Changed ranged selector exit')
        self.check(end,0)
        return near,far,distance

    def profile(self):
        low,mode=self.health()
        guarded=[len(g['states']) for g in self.groups]==[8,7]
        extra=(0,)*12
        if guarded:
            require(mode==1,'Unknown guarded health selector')
            mode=3
        elif mode==1:
            extra=(0,)*9+(120,60,0)
        near=far=count=radius=distance=0
        tables=[EMPTY]*8
        responses=set()
        for group in self.groups:
            g=group['index']
            withdraw=mode in (1,3) and g==1
            strike=2 if len(group['states'])==3 else 3
            self.verify_states(group,strike,withdraw,guarded=guarded)
            responses.add(self.contact_response(group,strike))
            i=self.index[group['states'][0]['hooks'][1]]
            self.check(i,0x201f,21,15,0,0)
            self.check(i+1,0x201f,21,0x10006,0,0)
            self.check(i+2,0x1007,1,C0,RESULT,0xffffffff)
            self.jump(i+3,4,i+5)
            self.check(i+4,0)
            self.check(i+5,0x1000,0,TARGET,RESULT)
            i+=6
            if guarded:
                n,f,distance=self._guarded_ranges(i,g,tables)
                require(not near or (near,far)==(n,f),'Range changes in guarded group')
                near,far=n,f
                states=group['states']
                reaction=self._guard_reaction(states[-1],near,g)
                if not g:
                    early=self._withdrawal(states[5],True)
                    react=self._withdrawal(states[1],False)
                    extra=(8,*early[:2],*react,*reaction)
                else:
                    extra+=(*reaction,120,60,10)
                continue
            if withdraw:
                # Both rat profiles have no second attack category. Property
                # six is zero, so the ranged-only branch is not applicable.
                self.check(i,0x2016,5,6,SELF)
                self.check(i+1,0x1007,1,C0,RESULT,0)
                other=self.jump(i+2,4)
                self.check(i+3,0x201b,0,TARGET)
                self.check(i+4,0x1007,1,0x03ff0006,RESULT,near)
                self.jump(i+5,4,other-1)
                tables[4],distance,end=self.roll(i+6,g,strike,withdraw=True)
                require(end==other-1,'Low-health dispatch mismatch')
                self.check(self.jump(end,1),0)
                continue
            ranges=[i]
            if group['hooks'][0]:
                watch=self.index[group['hooks'][0]]
                _,_,bits,count=self.check(watch,0x2026,0x75,2,0,None,None)
                radius,=struct.unpack('<f',struct.pack('<I',bits))
                require(0<count<=5 and 0<radius<65536,'Invalid cluster rule')
                self.check(i,0x2027,1,2)
                self.check(i+1,0x1007,1,C0,0xff0105,0)
                ranges=[i+3,self.jump(i+2,4)]
            for alert,at in enumerate(ranges):
                self.check(at,0x201b,0,TARGET)
                bounds,targets,finish=self.intervals(at+1,2)
                require(0<bounds[0]<bounds[1]<65536 and (not near or bounds==[near,far]),
                        'Inconsistent field AI distance bounds')
                near,far=bounds
                for band,p in enumerate(targets):
                    index=g*4+2*alert+band
                    tables[index],_,end=self.roll(p,g,strike,alert=bool(alert))
                    if not band:
                        self.jump(end,1,finish)
                    else:
                        require(end==finish,'Changed field AI range exit')
                if not alert and len(ranges)>1:
                    self.check(self.jump(finish,1),0)
                else:
                    self.check(finish,0)
        require(len(responses)==1,'Field contact response changes across health bands')
        return (low,mode,near,far,count,radius,distance,*(x for t in tables for x in t),responses.pop(),*extra)


def _roster(src):
    from iso_mission_visual import ROAD_BATTLE, road_fighters
    # 1149 uses a different movement/retreat graph.
    actors=sorted({(key&65535,model,slot) for key,model,slot in road_fighters(src,ROAD_BATTLE)
                   if 1000<=key&65535<2000 and key&65535!=1149})
    require(actors and len({a for a,_,_ in actors})==len(actors),'Ambiguous field AI roster')
    tech=unpack_asset(src.read(183))
    for actor,model,slot in actors:
        pages=techniques(unpack_asset(member(tech,actor)))['sections']
        key=selection_key(model,None)
        matches=[p for p in pages if all(x in (0,k) for x,k in zip(p['selectors'],key))]
        require(len(matches)==1,'Unresolved monster technique page')
        page,=matches
        require(page['default_actions']==[255]*5,'Revisit equipped monster commands')
        profile=action_profile(page['actions'],page['default_actions'])
        yield actor,profile,members(src.component(actor,3,slot))


def options(src):
    """Actor, count108, count103, selector-108 clips, then selector-103 clips.

    386770..386d94 builds a profile, skipping effect-53 successors and
    equipped continuations. 108 draws from categories 0+1, 103 from 3.
    Preserve source order even for actions not yet playable by this host.
    """
    lines=[]
    for actor,profile,bank in _roster(src):
        primary=[e['source_action'] for e in profile['entries'] if e['category'] in (0,1)]
        utility=[e['source_action'] for e in profile['entries'] if e['category']==3]
        require(primary and primary[0]==25 and
                all(25<=clip<35 and 2*clip in bank and 2*clip+1 in bank for clip in primary+utility),
                'Unbound field AI action')
        lines.append(' '.join(map(str,(actor,len(primary),len(utility),*primary,*utility))))
    return ('\n'.join([f'RADIATA_ROAD_OPTIONS_V1 {len(lines)}',*lines])+'\n').encode('ascii')


def decisions(src):
    lines=[]
    for actor,profile,bank in _roster(src):
        row=Selector(src.component(actor,8,1)).profile()
        if row[1]==1:
            require(profile['property6']==0,'Unresolved low-health attack availability')
        if row[1]==3:
            require(profile['property6']!=0 and not profile['category_counts'][4],
                    'Unresolved ranged attack availability')
            require(all(k in bank for k in (16,17,20,21)),'Missing guard/return motion')
        else:
            require(16 not in bank, 'Revisit field AI control motion')
        lines.append(' '.join(map(str,(actor,*row))))
    return ('\n'.join([f'RADIATA_ROAD_DECISIONS_V3 {len(lines)}',*lines])+'\n').encode('ascii')
