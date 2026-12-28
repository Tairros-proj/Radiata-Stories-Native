"""Compile the two non-field decision programs from the mine formations.

These are different BCB families. One tests a rear sector, moves/waits,
then chooses a *direct* action. The other reevaluates a distance hook
throughout state zero, including during movement. The shared action state
does not imply that both actors should roll the same attack or post-wait.
"""
import struct

from iso_battle_speech import Overlay
from iso_road_decisions import Selector, C0, G0, G1, TIMER, RESULT, TARGET, SELF
from native_combat_action_profile import action_profile, selection_key
from native_combat_behavior import behavior
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset

FILE = 'Config/boss-decisions.txt'
LOCK, NONE = 0xfffffffd, 0xffffffff
NE, LE, LT = (n << 24 for n in (1,2,3))


def _whole(bits):
    value, = struct.unpack('<f',struct.pack('<I',bits))
    require(value.is_integer() and 0<value<65536, 'Invalid boss distance or angle')
    return int(value)


class BossGraph(Selector):
    def __init__(self, data):
        graph=behavior(data)
        self.rows=graph['instructions']
        self.index={r['offset']:i for i,r in enumerate(self.rows)}
        self.groups=graph['groups']
        group,=self.groups
        self.states=group['states']

    def validate_strike(self, state):
        steps=[self.index[v] for v in self.states[state]['steps']]
        require(len(steps)==11, 'Changed boss action states')
        self.check(steps[2]+4,0x13,0,G0)
        self.check(steps[3]+16,0x2005,4,G0,0)
        self.check(steps[9]+4,0x1000,0,C0,G1)
        self.check(steps[9]+5,0x1005,1,C0,0x24)
        self.jump(steps[9]+6,4,steps[10]-2)
        self.check(steps[10]-2,1)

    def direct(self, i):
        command=self.check(i,0x1000,1,G0,None)[1]
        self.check(i+1,0x1000,1,G1,0)
        self.check(i+2,4,0,0x10000)
        require(command<10,'Invalid direct command')
        return 25+command

    def sector(self, page):
        # 0430..0548: query team, retain sector matches then nearest.
        # A facing sweep, unlike the ordinary closest-target branch, has
        # no preceding "assign target". Do not rotate it before it fires.
        require(len(self.states)==2, 'Changed sector boss policy')
        self.validate_strike(1)
        i,move,moving,idle,waiting,hp=(self.index[v] for v in self.states[0]['steps'])
        self.check(i,0x201f,21,15,0,0)
        _,angle,width=self.check(i+1,0x201f,61,0x10016,None,None)
        self.check(i+2,0x201f,21,0x10000,0,0)
        self.check(i+3,0x1007,1,NE|C0,RESULT,NONE)
        self.jump(i+4,4,i+11)
        self.check(i+5,0x201b,0,RESULT)
        rear=_whole(self.check(i+6,0x1007,3,LE|C0,RESULT,None)[2])
        self.jump(i+7,4,i+11)
        sweep=self.direct(i+8)
        self.check(i+11,0x201f,21,15,0,0)
        self.check(i+12,0x201f,21,0x10006,0,0)
        self.check(i+13,0x1007,1,C0,RESULT,NONE)
        self.jump(i+14,4,i+16)
        self.check(i+15,1)
        self.check(i+16,0x200b,0,RESULT)
        self.check(i+17,0x201b,0,RESULT)
        reach=_whole(self.check(i+18,0x1007,3,LE|C0,RESULT,None)[2])
        self.jump(i+19,4,i+22)
        self.check(i+20,3,0,3)
        self.jump(i+21,1,i+23)
        self.check(i+22,3,0,1)
        self.check(i+23,0)
        # Only one of these timers runs: pursue when far, stand when near.
        self.check(move,0x2001,0x17d,0,0x3f800000,0,LOCK,3)
        move_ticks=self.check(move+1,0x1000,1,TIMER,None)[1]
        self.check(move+2,2)
        self.check(idle,0x2000)
        wait=self.timer(idle+1)
        self.check(idle+2,0x1000,0,TIMER,RESULT)
        self.check(idle+3,2)
        for j in (moving,waiting):
            self.check(j,0x1007,1,LE|C0,TIMER,0)
            self.jump(j+1,4,j+3)
            self.check(j+2,3,0,5)
            self.check(j+3,0)
        # Step 5: a low-health roll precedes the close-range roll.
        self.check(hp,0x2016,5,0,SELF)
        threshold=self.check(hp+1,0x1007,1,LE|C0,RESULT,None)[2]
        self.jump(hp+2,4,hp+9)
        self.check(hp+3,6,0,0,100)
        chance=self.check(hp+4,0x1007,1,LT|C0,RESULT,None)[2]
        self.jump(hp+5,4,hp+9)
        special=self.direct(hp+6)
        self.check(hp+9,0x201f,21,15,0,0)
        self.check(hp+10,0x201f,21,0x10000,0,0)
        self.check(hp+11,0x201b,0,RESULT)
        close=self.check(hp+12,0x1007,1,LE|C0,RESULT,None)[2]
        self.jump(hp+13,4,hp+31)
        self.check(hp+14,6,0,0,100)
        limits,(first,second),end=self.intervals(hp+15,2)
        require((first,second,end)==(hp+24,hp+28,hp+31),'Unresolved sector action targets')
        primary,alternate=self.direct(first),self.direct(second)
        self.jump(first+3,1,end)
        self.check(end,0x201f,21,15,0,0)
        # Query results are written in order, unused slots get -1
        # (3dd508..3dd58c). A valid result[2] means at least three targets.
        probe=self.check(end+1,0x1007,1,NE|C0,None,NONE)[1]
        require(probe&0xffff00ff==RESULT and (probe>>8&255)<16,'Bad opponent count selector')
        count=1+(probe>>8&255)
        self.jump(end+2,4,end+6)
        require(self.direct(end+3)==alternate and self.direct(end+6)==primary,'Changed fallback action')
        self.check(end+9,0)
        clips=[sweep,special,primary,alternate]
        require(len(set(clips))==4 and set(clips)=={p['action'] for p in page['actions']}
                and 0<move_ticks<=3600 and 0<close<=reach and 0<threshold<=100 and
                0<chance<=100 and limits[-1]<=100,'Changed sector command set')
        return (1,len(clips),*clips,_whole(angle),_whole(width),rear,reach,wait,move_ticks,
                threshold,chance,close,*limits,count)

    def guarded(self, page, bank):
        profile=action_profile(page['actions'],page['default_actions'])
        require(profile['property6']==0 and profile['property7']==0 and
                not any(profile['category_counts'][2:]) and len(self.states)==7, 'Changed guard profile')
        clips=[r['source_action'] for r in profile['entries']]
        self.validate_strike(2)
        state=self.states[0]
        i=self.index[state['hooks'][1]]
        self.check(i,0x201f,21,15,0,0)
        self.check(i+1,0x201f,21,0x10006,0,0)
        self.check(i+2,0x1007,1,C0,RESULT,NONE)
        self.jump(i+3,4,i+5)
        self.check(i+4,0)
        self.check(i+5,0x1000,0,TARGET,RESULT)
        self.check(i+6,0x2016,5,6,SELF)
        self.check(i+7,0x1007,1,C0,RESULT,0)
        self.check(i+9,0x201b,0,TARGET)
        ranges,branches,exit_at=self.intervals(i+10,2)
        self.jump(i+8,4,exit_at+1)
        self.check(self.jump(exit_at,1),0)
        lanes=[]
        for p in branches:
            self.check(p,6,0,0,100)
            bounds,(guard,attack,utility),end=self.intervals(p+1,3)
            require(bounds[2]==100,'Guarded roll bounds changed')
            self.check(guard,0x200b,0,TARGET)
            duration=self.timer(guard+1)
            self.check(guard+2,0x1000,0,G0,RESULT)
            self.check(guard+3,4,0,0x60000)
            self.jump(guard+4,1,end)
            self.check(attack,0x200b,0,TARGET)
            self.check(attack+1,0x1000,1,G0,108)
            self.check(attack+2,0x1000,1,G1,1)
            self.check(attack+3,4,0,0x20000)
            self.jump(attack+4,1,end)
            self.check(utility,0x2016,5,7,SELF)
            self.check(utility+1,0x1007,1,C0,RESULT,1)
            self.jump(utility+2,4,end)
            if end!=exit_at:
                self.jump(end,1,exit_at)
            lanes.extend([*bounds[:2],duration])
        # Watch the target's attack state once per entry while guarding.
        defend=self.states[6]
        h=self.index[defend['hooks'][0]]
        self.check(h,0x200f,1,1)
        self.check(h+1,0x2006,7,0,LOCK)
        self.check(h+2,0x1000,0,TIMER,G0)
        self.timeout(self.index[defend['hooks'][1]])
        j,k=(self.index[v] for v in defend['steps'])
        self.check(j,0x201b,1,LOCK)
        radius=_whole(self.check(j+1,0x1007,3,LE|C0,RESULT,None)[2])
        self.jump(j+2,4,k-1)
        self.check(j+3,0x2015,1,LOCK)
        self.check(j+4,0x1007,1,C0,RESULT,6)
        self.jump(j+5,4,k-1)
        self.check(j+6,6,0,0,100)
        chance=self.check(j+7,0x1007,1,LT|C0,RESULT,None)[2]
        self.jump(j+8,4,k-2)
        self.check(j+9,0x1000,1,G0,108)
        self.check(j+10,0x1000,1,G1,0)
        self.check(j+11,4,0,0x20000)
        self.check(k-2,2)
        self.check(k-1,0)
        self.check(k,0x2015,1,LOCK)
        self.check(k+1,0x1007,1,NE|C0,RESULT,6)
        self.jump(k+2,4,k+4)
        self.check(k+3,3,0,0)
        self.check(k+4,0)
        _,idle,waiting,move,moving=(self.index[v] for v in state['steps'])
        self.check(idle,0x2000)
        wait=self.timer(idle+1)
        self.check(idle+2,0x1000,0,TIMER,RESULT)
        self.check(idle+3,2)
        self.check(waiting,0x1007,1,LE|C0,TIMER,0)
        self.jump(waiting+1,4,waiting+3)
        self.check(waiting+2,3,0,3)
        self.check(move+10,0x2001,0x17d,0,0x3f800000,0,LOCK,3)
        ticks=self.check(move+11,0x1000,1,TIMER,None)[1]
        self.check(move+12,2)
        self.timeout(moving)
        require(0<chance<=100 and 0<ticks<=3600 and 2 in bank, 'Changed boss guard timings')
        # Guarding is a combat flag; the Earth Cell has no guard pose.
        return (2,len(clips),*clips,8 if 16 in bank else 1,*ranges,*lanes,radius,chance,wait,ticks)


def decisions(src):
    from iso_mine_events import battles
    from iso_mission_visual import ROAD_BATTLE, road_fighters
    overlay=Overlay(src)
    # 3d5ce0 rejects out-of-table selectors and 3d5f78 returns their
    # original command. 108, unlike 0..3, rolls a primary ordinal.
    require([overlay.get(a,'I')[0] for a in
             (0x3d5ce0,0x3d5ce4,0x3d5f78,0x3d5d5c,0x3f3bb8,0x3dd0dc,0x3dd188,0x3dd3b4)]==
            [0x2c410009,0x102000a4,0x0260102d,0x0c048e7c,0x3dd0c0,0x00021042,0x46140000,0x4600a834],
            'Changed boss action or angle dispatch')
    events={r['actor'] for _,_,setup,_,enemies in battles(src.disc) if setup['event_file']!=501 for r in enemies}
    selected={k&65535:(model,slot) for k,model,slot in road_fighters(src,ROAD_BATTLE)
              if k&65535 in events}
    # The goblin formation uses the ordinary field selector.
    require(set(selected)=={1083,160,1149}, 'Changed mine boss roster')
    table=unpack_asset(src.read(183))
    lines=[]
    for actor in sorted(events-{1083}):
        model,slot=selected[actor]
        bank=members(src.component(actor,3,slot))
        pages=techniques(unpack_asset(member(table,actor)))['sections']
        page,=(p for p in pages if all(x in (0,k) for x,k in zip(p['selectors'],selection_key(model,None))))
        graph=BossGraph(src.component(actor,8,1))
        fields=graph.sector(page) if len(graph.states)==2 else graph.guarded(page,bank)
        require(all(2*k in bank and 2*k+1 in bank for k in fields[2:fields[1]+2]),
                'Unbound boss strike')
        lines.append(' '.join(map(str,(actor,*fields))))
    return ('\n'.join([f'RADIATA_BOSS_DECISIONS_V1 {len(lines)}',*lines])+'\n').encode('ascii')
