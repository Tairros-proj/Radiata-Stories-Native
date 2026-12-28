// Included by road_battle.cpp. Menus and special sequences borrow the battle's
// clocks, combatants and UI; neither writes a second copy of the field save.
bool RoadBattle::orderAllowed(unsigned cmd,size_t owner)const{
    if(!orders_.commands.contains(cmd)||owner>=partySize_)return false;
    const auto& c=orders_.commands.at(cmd);
    const auto& b=bodies_[owner];
    if(!c.known(save_.progress)||bool(c.group)!=(owner==0)||!b.live.hp||
       bodies_[0].live.volty.meter<int(c.payment()))return false;
    if((cmd==1||cmd==4||cmd==8)&&!std::any_of(bodies_.begin()+allies_,bodies_.end(),
        [](const auto& e){return e.live.hp&&!e.fade;}))return false;
    if(cmd==2&&!decisions_.support.has(b.info.actor)&&partyMoves_.profiles.at(b.info.actor).aid.empty())return false;
    if(cmd==8)return !b.swing&&!b.stun&&!b.fall.stage&&!b.support&&!b.conditions.has(RoadConditions::Petrify)&&
        !b.conditions.has(RoadConditions::Bind)&&!b.conditions.has(RoadConditions::Freeze)&&orders_.blasts.contains(b.info.actor);
    if(cmd==27)return std::any_of(bodies_.begin(),bodies_.begin()+partySize_,[&](const auto& a){
        return orders_.goblins.contains(a.info.actor);});
    return cmd<=9||(!c.params.empty()&&(cmd==13||cmd==15||cmd==16||cmd==18||
        (cmd>=20&&cmd<=27)||cmd==29||cmd==30));
}
void RoadBattle::orderPage(unsigned page){
    bag_={};bag_.orderPage=orders_.page=page;bag_.heading=orders_.prompts.at(page-1);
    if(page==2){
        for(const auto& [id,c]:orders_.commands){
            if(bool(c.group)!=(orders_.recipient==0)||!c.known(save_.progress))continue;
            auto label=c.name;
            if(c.payment())label+=std::format("  {} VP",c.payment());
            if(id==orders_.selected)bag_.item=unsigned(bag_.stacks.size());
            bag_.stacks.push_back({id,1,orderAllowed(id,orders_.recipient),std::move(label)});
        }
        if(bag_.item>=bag_.visible)bag_.first=bag_.item+1-bag_.visible;
        return;
    }
    bag_.stacks.push_back({orders_.selected,1,true});
    bag_.hostile=page==3&&orders_.commands.at(orders_.selected).target==3;
    for(size_t j=bag_.hostile?allies_:page==1?1:0;j<(bag_.hostile?bodies_.size():partySize_);++j){
        const auto& b=bodies_[j];
        if(bag_.hostile&&(b.fade||!b.live.hp))continue;
        const bool enabled=b.live.hp&&!(page==3&&orders_.selected==3&&orders_.recipient==j);
        if((page==1&&orders_.recipient==j)||(bag_.hostile&&j==bodies_[0].target))
            bag_.target=unsigned(bag_.targets.size());
        bag_.targets.push_back({unsigned(j),1,enabled,b.info.name});
    }
    if(page==1){
        const bool learned=std::any_of(orders_.commands.begin(),orders_.commands.end(),[&](auto& entry){
            return entry.second.group&&entry.second.known(save_.progress);});
        if(orders_.recipient==0&&orders_.selected)bag_.target=unsigned(bag_.targets.size());
        bag_.targets.push_back({0,1,learned,orders_.prompts[3]});
    }
    if(bag_.target>=bag_.visible)bag_.first=bag_.target+1-bag_.visible;
}
bool RoadBattle::selectBattleRow(uint32_t pressed){
    auto& cursor=bag_.choosing()?bag_.target:bag_.item;
    const auto prev=cursor;
    const int count=int(bag_.rows().size());
    if(!count)return false;
    auto pick=mouse_.activate?mouse_.activate:mouse_.focus;
    if(pick&&*pick<unsigned(count))cursor=*pick;
    else{
        const int shift=(pressed&Down?1:0)-(pressed&Up?1:0)+mouse_.steps%count;
        cursor=unsigned((int(cursor)+shift+2*count)%count);
    }
    if(cursor<bag_.first)bag_.first=cursor;
    if(cursor>=bag_.first+bag_.visible)bag_.first=cursor+1-bag_.visible;
    if(cursor!=prev)menuSound(0);
    return (pressed&Cross)||(mouse_.activate&&cursor==*mouse_.activate);
}
void RoadBattle::orderStep(uint32_t pressed){
    if(!orders_.page){
        if(partySize_<=1||!bodies_[0].live.hp){menuSound(2);return;}
        command_.clear();orderPage(1);menuSound(1);return;
    }
    ++bag_.age;
    const auto close=[&]{bag_={};orders_.page=0;input_.reset();};
    if((pressed&(L2|Circle))||mouse_.back){
        if(orders_.page>1&&!(pressed&L2))orderPage(orders_.page-1);
        else close();
        menuSound(3);return;
    }
    if(bag_.rows().empty()){close();return;}
    if(!selectBattleRow(pressed))return;
    auto& cursor=bag_.choosing()?bag_.target:bag_.item;
    const auto choice=bag_.rows().at(cursor);
    if(!choice.enabled){menuSound(2);return;}
    if(orders_.page==1){
        if(orders_.recipient!=choice.id)orders_.selected=0;
        orders_.recipient=choice.id;orderPage(2);menuSound(1);return;
    }
    if(orders_.page==2){
        orders_.selected=choice.id;
        if(orders_.commands.at(choice.id).target){orderPage(3);menuSound(1);return;}
    }
    auto on=orders_.page==3?size_t(choice.id):bodies_[0].target;
    if(orders_.selected==8&&(on<allies_||!bodies_[on].live.hp||bodies_[on].fade))on=target(0);
    if(!issue(orders_.selected,orders_.recipient,on)){
        menuSound(2);return;
    }
    menuSound(1);close();
}
bool RoadBattle::issue(unsigned cmd,size_t owner,size_t on){
    if(!orderAllowed(cmd,owner))return false;
    const auto& c=orders_.commands.at(cmd);
    if(c.target||cmd==8){
        if(on>=bodies_.size()||!bodies_[on].live.hp||bodies_[on].fade||
           (on>=partySize_&&on<allies_)||(c.target==1)!=(on<allies_)||(cmd==3&&owner==on))return false;
    }
    if(links_.active.id)setLink(0);
    auto& vp=bodies_[0].live.volty.meter;
    // 396a68: the issuer pays for a normal order. 3cf2f0: the
    // Volty Blast is debited using its performer's own modifier.
    vp-=bodies_[cmd==8?owner:0].conditions.voltyCharge(c.payment());
    if(cmd==8)startVolty(owner,on);
    else if(cmd>9)song(c);
    else for(size_t i=owner?owner:1;i<(owner?owner+1:partySize_);++i){
        auto& b=bodies_[i];
        b.orders.clear();b.assignment={};b.plan={};
        if(!b.swing)b.decided=false;
        if(cmd!=7&&cmd!=9){
            b.orders.order=cmd;b.orders.on=on;
            if(cmd==2||cmd==3)b.assignment={cmd,i,on};
        }
        if(b.live.hp)dialogue_->acceptsOrder(speakers_[i]);
    }
    return true;
}
// Group 3, command 4. Enter range once; the retreat step loops back to
// facing, not approach. 3d5f70 -> 3df068 -> 39f120 -> 392640 maps the
// 107 selector to motion 23, which has its own duration on every rig.
void RoadBattle::bait(Body& b,float separation,float facing){
    using Phase=RoadOrders::Actor::Bait;
    auto& phase=b.orders.bait;
    setRoadGuard(b.reaction,b.guard,false);
    if(phase==Phase::Taunt){
        if(b.clip!=23)phase=Phase::Approach; // interrupted by a reaction
        else if(!anim_.motionComplete(b.node,double(tick_)))return;
        else phase=Phase::Withdraw;
    }
    if(phase==Phase::Approach&&separation>=500){
        b.yaw=facing;play(b,4);move(b,b.yaw,b.stride);return;
    }
    if(phase==Phase::Withdraw&&separation<700){
        b.yaw=facing+3.14159265f;play(b,4);move(b,b.yaw,b.stride);return;
    }
    phase=Phase::Face;
    // BCB 201d (3dd7f0) returns an absolute difference in degrees.
    constexpr float radians=3.14159265f/180.f;
    const float turn=diff(b.yaw,facing);
    if(std::abs(turn)>5*radians){
        play(b,1);b.yaw+=std::clamp(turn,-.4f,.4f);return;
    }
    b.yaw=facing;
    play(b,23,false);phase=Phase::Taunt;
}
void RoadBattle::song(const RoadOrders::Command& c){
    const auto& row=c.params.front();
    if(c.id==29){
        RoadCritical songCritical;
        for(size_t i=allies_;i<bodies_.size();++i)
            if(!protectedTarget(0,bodies_[i],(row[0]>>16)&255))
                commandHit(0,i,1,std::bit_cast<float>(row[4]),row[6]&65535,(row[0]>>16)&255,songCritical);
        return;
    }
    if(c.id==30){
        for(size_t i=0;i<bodies_.size();++i)if(bodies_[i].live.hp&&!bodies_[i].fade)
            inflict(0,i,row[7]&4095,std::bit_cast<float>(row[8]));
        return;
    }
    int drain=0;
    for(size_t i=0;i<partySize_;++i){
        auto& b=bodies_[i];
        if(!b.live.hp)continue;
        if(c.visual)effects_.cast(c.visual,tick_,b.pos,b.yaw,false);
        if(c.id==23&&i){
            const int amount=std::min(b.live.hp-1,b.live.stats.maxHp*int(row[3]&65535)/100);
            b.live.hp-=amount;speakers_[i].hp=b.live.hp;drain+=amount;
        }
        for(const auto& p:c.params)for(unsigned j=7;j<15;j+=2){
            const unsigned code=p[j]&4095,value=p[j+1]&65535,duration=p[j+1]>>16;
            switch(code){
            case 11:case 14:case 15:case 19:case 61:b.conditions.apply(code,duration);break;
            case 23:recover(0,i,b.live.stats.maxHp*int(value)/100);break;
            case 26:b.orders.strength={value,tick_+duration};break;
            case 27:b.orders.lastResort={value,tick_+duration};break;
            case 31:b.orders.defense={value,tick_+duration};break;
            case 57:b.orders.speed={value,tick_+duration};break;
            }
        }
    }
    if(drain)recover(0,0,drain);
}
scene::CombatDamageStats RoadBattle::attackStats(const Body& b)const{
    scene::CombatRosterStats roster;
    const auto& f=b.info;roster.level=f.level;roster.base={f.strength,f.defense,f.evade,f.luck};
    if(b.conditions.has(RoadConditions::Blind))roster.base[2]=roster.base[3]=0;
    b.orders.modify(roster,tick_);
    if(links_.active.id&&size_t(&b-bodies_.data())<partySize_){
        if(&b!=&bodies_[0])roster.base[0]=std::min(999,roster.base[0]*(100+int(links_.modifier(0x1b)))/100);
        roster.base[1]=std::min(999,roster.base[1]*(100+int(links_.modifier(0x58)))/100);
    }
    roster.additive[0]=b.supportStrength;
    const auto s=scene::calculateCombatStats(roster,{},b.orders.lastResort.at(tick_)?scene::CombatDefenseZeroEffect:0);
    return {s.attack,s.defense,s.flatDamageA8,s.level,s.baseD,s.baseL};
}
void RoadBattle::commandHit(size_t from,size_t to,unsigned kind,float power,unsigned sound,unsigned flags,RoadCritical& critical){
    auto& a=bodies_[from];auto& b=bodies_[to];
    if(!b.live.hp||b.fade)return;
    // Same pre-damage displacement roll as an ordinary strike. Suppressing
    // the reaction (bit 3) takes precedence over the forced fall (bit 0).
    const bool resisted=damageRandom_.modulo(100)<b.info.passives.displacementResistance;
    scene::CombatDamageContext ctx{};ctx.special=true;ctx.hasRootAttacker=true;
    ctx.criticalBonus=a.conditions.bonus(0x6f);
    const auto raw=scene::combatParameterDamage(attackStats(a),attackStats(b),
        {kind,power,0,0,a.conditions.bonus(0x6e)},ctx,damageRandom_);
    const int damage=scene::combatPostParameterDamage(raw.damage,{critical.accept(raw.criticalCandidate)});
    // A scripted Volty still clears a fall-curable ailment, but it never
    // rolls for an age-based cure. Earthquake uses the ordinary rule.
    if(kind&&!raw.missed)b.conditions.recoverOnContact(!resisted&&(flags&9u)==1u,bool(orders_.sequence),damageRandom_);
    b.live.hp=scene::combatApplyHpDamage(b.live.hp,b.live.stats.maxHp,damage,
        {false,false,b.conditions.bonus(0x49)},damageRandom_).hp;
    if(!b.live.hp){
        if(to>=allies_)lastDefeated_=to;
        if(!from&&to>=allies_)++weaponFinishes_;
        winner_=from;dialogue_->knockout(speakers_[from]);
        if(b.swing||b.calling)attacks_.cancel(*sound_,unsigned(to));
        b.swing=0;b.calling=false;b.fall={};play(b,16,false);
    }
    scene::CombatBattleEvent e{};e.sequence=++hits_;e.target=uint32_t(to);e.attacker=uint32_t(from);
    e.kind=orders_.sequence?scene::CombatBattleEventKind::SpecialDamage:scene::CombatBattleEventKind::NormalContactTail;
    e.damage=damage;e.targetHp=b.live.hp;
    hud_->contact(e,false);
    if(sound!=65535&&sound_->hasEffect(0,sound))sound_->effect(0,sound,110,64,0);
}
void RoadBattle::startVolty(size_t caster,size_t victim){
    blastCritical_={};
    auto& q=orders_.sequence;
    const auto& spec=orders_.blasts.at(bodies_[caster].info.actor);
    q.caster=caster;q.target=victim;q.pose=std::make_unique<scene::AnimationController>(anim_);
    hud_->update(hudClock_,bodies_[0].live,true);
    auto& a=*q.pose;
    for(size_t i=0;i<bodies_.size();++i){
        const auto& b=bodies_[i];
        if(i!=caster&&i!=victim){a.enable(tick_,b.node,false);continue;}
        a.stopMotion(tick_,b.node);
        a.position(tick_,b.node,{0,0,i==caster?0.f:spec.distance});
        a.rotation(tick_,b.node,{0,i==caster?0.f:3.14159265f,0});
        scene::MotionRequest request;
        if(i==caster){
            request.rootTranslation=request.rootRotation=true;
            a.requestMotion(tick_,spec.motion(),request);
        }else{
            request.repeats=-1;
            a.requestMotion(tick_,std::format("combat/{}/3/{}/1",b.info.key(),b.info.slot),request);
        }
    }
    a.resetCameraMovement(tick_,camera_);
    a.positionKeys(tick_,camera_,spec.camera[0],false,scene::PathTangents::WeightedChord);
    a.positionKeys(tick_,world_.nodes[camera_].cameraTarget,spec.camera[1],false,scene::PathTangents::WeightedChord);
    a.cameraParameterKeys(tick_,camera_,scene::LensProperty::Roll,spec.camera[2]);
    if(!spec.camera[3].empty())a.cameraParameterKeys(tick_,camera_,scene::LensProperty::FieldOfView,spec.camera[3]);
}
void RoadBattle::advanceVolty(){
    auto& q=orders_.sequence;
    const auto& spec=orders_.blasts.at(bodies_[q.caster].info.actor);
    const double now=double(tick_+(++q.age));
    hud_->update(++hudClock_,bodies_[0].live,true);
    q.pose->advanceMotions(now);
    while(q.cue<spec.cues.size()&&spec.cues[q.cue].at<=q.age){
        const auto& c=spec.cues[q.cue++];
        const bool voice=c.selector==0xf||c.selector==0x6f;
        const auto bank=voice?10000+spec.actor:0;
        if((!voice||voicesEnabled_)&&sound_->hasEffect(bank,c.id))
            sound_->effect(bank,c.id,uint8_t(c.gain),64,0);
    }
    auto& b=bodies_[q.target];
    while(q.hit<spec.hits.size()&&spec.hits[q.hit].at<=q.age){
        const auto& h=spec.hits[q.hit++];
        if(!b.live.hp)continue;
        // Scripted action 12 (39b694) bypasses the normal contact gate.
        commandHit(q.caster,q.target,h.kind,h.power,h.sound,h.flags,blastCritical_);
        const auto key=std::format("combat/{}/3/{}/{}",b.info.key(),b.info.slot,b.live.hp?24:16);
        if(q.pose->motionDuration(key))q.pose->requestMotion(now,key,{});
    }
    if(q.age<spec.duration)return;
    q={};input_.reset();
    hud_->update(hudClock_,bodies_[0].live,false);
    if(std::none_of(bodies_.begin()+allies_,bodies_.end(),[](const auto& e){return e.live.hp;}))finish(true);
    // Do not step cloth, camera or facial dynamics twice on the same
    // suspended battle tick. The next ordinary update advances all three.
}
