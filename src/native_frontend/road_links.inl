// Included in road_battle.cpp. The current chapter does not grant the Link
// command yet. Practice uses the normal battle clock, contacts and VP meter.
void RoadBattle::linkStep(uint32_t pressed){
    if(!links_.page){
        if(!links_.active.id&&(partySize_<links_.minimum||partySize_>4||
           bodies_[0].live.volty.meter<int(links_.required)||
           std::any_of(bodies_.begin(),bodies_.begin()+partySize_,[](const auto& b){
               return b.live.hp<=0||b.support||b.orders.hiding||PartyActions::orderBlocked(b.conditions.current);
           }))){menuSound(2);return;}
        command_.clear();links_.page=true;bag_={};bag_.orderPage=4;
        if(links_.active.id){
            bag_.heading=links_.types.at(links_.active.id).label;
            bag_.stacks.push_back({0,1,true,links_.cancel});
        }else{
            bag_.heading=links_.title;
            for(unsigned id:{RoadLinks::Wave,RoadLinks::Guard,RoadLinks::Attack})
                bag_.stacks.push_back({id,1,true,links_.types[id].label});
        }
        menuSound(1);return;
    }
    ++bag_.age;
    if((pressed&(R2|Circle))||mouse_.back)menuSound(3);
    else{
        if(!selectBattleRow(pressed))return;
        setLink(bag_.stacks.at(bag_.item).id);
        menuSound(1);
    }
    bag_={};links_.page=false;input_.reset();
}
void RoadBattle::setLink(unsigned id){
    // Overlay 3c58b8/3c58e4 reads the selected skill and tier for each
    // slot, not all learned skills. 2df830 installs a single C-type copy
    // on every member. Compare tiers, not effect words: higher ranks can
    // have *shorter* cure timers. Use each member's own unlinked defenses.
    RoadConditions::Shared shared{};
    std::array<unsigned,4> tiers{};
    std::array<unsigned,11> protection{};
    std::array<int,5> elements{};
    if(id)for(size_t i=0;i<partySize_;++i){
        const auto actor=bodies_[i].info.actor;
        const auto c=conditions_.at(actor).trained(save_.progress.counters,actor);
        bodies_[i].usedLink=true;
        if(!c.passive)continue;
        for(size_t k=0;k<shared.size();++k)if(!shared[k].first||shared[k].first==c.passive){
            if(c.tier>tiers[k]){shared[k]={c.passive,c.rankValue};tiers[k]=c.tier;}
            break;
        }
        for(size_t n=1;n<protection.size();++n)protection[n]=std::max(protection[n],c.skill[n]);
        for(size_t n=1;n<elements.size();++n)elements[n]=std::max(elements[n],c.elementResistance[n]);
    }
    for(size_t i=0;i<partySize_;++i){
        auto& b=bodies_[i];
        auto& c=b.conditions;
        const auto hour=save_.progress.clock[1];
        auto apply=[&](int sign){
            auto add=c.attributeBonus(hour);
            b.info.strength+=sign*(add[0]+c.bonus(0x1a));
            b.info.defense+=sign*(add[1]+c.bonus(0x1f));
            b.info.evade+=sign*(add[2]+c.bonus(0x1c));
            b.info.luck+=sign*(add[3]+c.bonus(0x20));
            b.info.passives.autoCure+=sign*c.bonus(0x37);
            b.info.passives.displacementResistance+=sign*c.bonus(0x4d);
        };
        apply(-1);
        const auto previousCure=c.bonus(0x36);
        const auto original=conditions_.at(b.info.actor).trained(save_.progress.counters,b.info.actor);
        c.linked=shared;
        c.skill=id?protection:original.skill;
        c.elementResistance=id?elements:original.elementResistance;
        if(previousCure!=c.bonus(0x36))c.cureTicks=0;
        apply(1);
        const int delta=c.bonus(0x6c)-original.bonus(0x6c);
        b.live.stats.maxHp=std::min(9999,int(b.info.maxHp)+int(growth_->at(b.info.actor,
            save_.progress.counters[PartyGrowth::key(b.info.actor)]).hp)+delta);
        b.live.hp=std::min(b.live.hp,b.live.stats.maxHp);
        speakers_[i].maxHp=b.live.stats.maxHp;speakers_[i].hp=b.live.hp;
    }
    links_.start(id,tick_);
    for(size_t i=1;i<partySize_;++i){
        auto& b=bodies_[i];
        if(id){b.orders.clear();b.assignment={};}
        if(!b.swing&&!b.support){
            b.plan={};b.combo=nullptr;b.decided=false;
            setRoadGuard(b.reaction,b.guard,false);
        }
        if(id&&bodies_[0].swing)links_.active.issued[i]=anim_.motionGeneration(bodies_[0].node);
    }
}
void RoadBattle::settleLink(){
    auto& vp=bodies_[0].live.volty.meter;
    links_.settle(vp,tick_);
    if(!vp||std::any_of(bodies_.begin(),bodies_.begin()+partySize_,[](const auto& b){return !b.live.hp;}))
        setLink(0);
}
bool RoadBattle::linkTurn(size_t i,const FieldDecisions::Link& policy){
    auto& b=bodies_[i];
    const auto& leader=bodies_.front();
    auto& task=links_.active;
    if(b.decided&&b.target>=allies_&&bodies_[b.target].live.hp)return false;
    b.decided=false;
    const auto swing=anim_.motionGeneration(leader.node);
    if(task.id!=RoadLinks::Guard&&leader.swing&&swing!=task.issued[i]&&
       !b.cooldown&&leader.target>=allies_&&bodies_[leader.target].live.hp){
        task.issued[i]=swing;b.target=leader.target;b.plan={};
        b.decided=true;b.combo=&policy;b.selection=policy.opener;b.postWait=0;
        return false; // The usual approach, pose contacts and recovery still apply.
    }
    const bool guard=task.id==RoadLinks::Guard;
    const auto& anchor=task.id==RoadLinks::Wave?bodies_[i-1]:leader;
    const float offset=guard?6.283185307f*float(i-1)/float(partySize_-1):
        3.14159265f+(task.id==RoadLinks::Attack?(float(i)-float(partySize_)*.5f)*.91f:0.f);
    const float facing=anchor.yaw+offset;
    const float distance=guard?220.f:std::max(100.f,anchor.info.radius+b.info.radius);
    Point goal=anchor.pos;
    goal[0]+=distance*std::sin(facing);goal[2]+=distance*std::cos(facing);
    const float gap=dist(goal,b.pos);
    if(gap>10.f){
        setRoadGuard(b.reaction,b.guard,false);b.yaw=angle(b.pos,goal);
        play(b,4);move(b,b.yaw,std::min(gap,b.stride));return true;
    }
    setRoadGuard(b.reaction,b.guard,guard||leader.guard);
    b.yaw=guard?facing:leader.yaw;play(b,b.guard?8:1);return true;
}

