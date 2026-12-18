// Included by road_battle.cpp. Helpers are battle bodies, not recruits,
// equipped allies, inventory owners or independent sources of victory XP.
unsigned RoadBattle::entryMarker(const RoadCalls::Call& rule){
    return rule.marker(rng_,[&](unsigned k){
        if(!markers_.contains(k))return false;
        const auto p=markers_.at(k).position;
        return std::none_of(bodies_.begin(),bodies_.end(),[&](const auto& other){
            return other.live.hp&&dist(p,other.pos)<65;
        });
    });
}

void RoadBattle::reserveSummons(const AssetProfiles& assets){
    for(const auto& [caller,rule]:summons_){
        const auto* source=partyMoves_.find(caller,rule.clip);
        check(source&&source->kind==3&&source->duration==rule.duration&&!source->attack(),"Unbound companion call");
        std::ifstream in(assets.resolve(std::format("Combat/Summons/{:04}/fighter.txt",rule.helper)).path);
        unsigned copies,element;
        std::string tag;
        Fighter f{};
        check(bool(in>>tag>>f.actor>>f.model>>f.slot>>copies>>std::quoted(f.name))&&
              tag=="RADIATA_SUMMON_FIGHTER_V1"&&f.actor==rule.helper&&copies==rule.cap-2&&f.model&&f.slot,
              "Invalid summoned fighter");
        check(bool(in>>f.maxHp>>f.level>>f.strength>>f.defense>>f.evade>>f.luck>>f.radius>>element)&&
              f.maxHp&&f.maxHp<=999999&&f.level&&f.level<=99&&f.radius>0&&f.radius<=1024&&element<=4,
              "Invalid summoned fighter stats");
        RoadConditions conditions{};
        conditions.duration=conditions_.at(1).duration;
        for(unsigned n=1;n<=10;++n)
            check(bool(in>>conditions.resist[n])&&conditions.resist[n]<=100,"Invalid summon resistance");
        check(conditions_.emplace(f.actor,conditions).second,"Duplicate summon resistance");

        scene::CombatTechniqueAction action{};
        PartyActions::Move move{};
        auto& param=action.parameters.emplace_back();
        check(bool(in>>action.id>>move.duration>>f.first>>f.last>>action.metadata[2]>>action.metadata[4]
                     >>param.damageKind>>param.power14>>param.flags02>>param.property1a>>param.angle06
                     >>param.extent10>>param.property18)&&action.id==25&&!action.metadata[2]&&action.metadata[4]<=255&&
              f.first<f.last&&f.last<=move.duration&&move.duration<65536&&param.damageKind==1&&
              param.power14>0&&param.power14<=100&&param.flags02<=255&&param.property1a<=65535&&
              param.angle06<=65535&&param.extent10>=0&&param.extent10<=1e6f&&param.property18<=65535,
              "Invalid summon strike");
        for(auto& effect:param.effects)check(bool(in>>effect),"Missing summon effect");
        f.alternate=move.id=move.clip=action.id;
        f.second=f.first;f.finish=f.last;
        move.params=action.parameters;
        move.windows.push_back({f.first,f.last,0,7});
        decisions_.readMonster(in,f.actor,action.id);
        check(!(in>>tag),"Trailing summon data");
        attacks_.addContact(f.actor,std::move(action));
        f.instance=1;
        auto& profile=partyMoves_.profiles[f.actionPage()];
        profile.ordinary.push_back(f.alternate);
        check(profile.moves.emplace(f.alternate,std::move(move)).second&&
              strikes_.emplace(std::pair{f.actionPage(),f.alternate},Strike{f.first,f.last}).second,
              "Duplicate summon attack");
        for(f.instance=1;f.instance<=copies;++f.instance){
            const auto prefix=std::format("combat/{}/3/{}/",f.key(),f.slot);
            check(anim_.motionDuration(prefix+"1")&&anim_.motionDuration(prefix+"25"),"Missing summon motion");
            f.recoil=anim_.motionDuration(prefix+"24").has_value();
            f.reverseRecoil=anim_.motionDuration(prefix+"74").has_value();
            auto& dormant=bodies_.emplace_back();
            dormant.info=f;
            dormant.node=world_.find(std::format("Actor/{}:{}",f.actor,f.instance));
            dormant.live.stats.defenseElement=element;
            dormant.live.stats.maxHp=f.maxHp;
            dormant.live.hp=0;
        }
    }
}

void RoadBattle::summon(size_t caller,const RoadCalls::Call& rule){
    if(caller>=partySize_||!bodies_[caller].live.hp||!bodies_[0].live.hp||ended())return;
    const auto living=std::count_if(bodies_.begin(),bodies_.begin()+allies_,[](const auto& b){return b.live.hp>0;});
    if(living>=rule.cap)return;
    for(size_t i=partySize_;i<allies_;++i){
        auto& previous=bodies_[i];
        if(previous.info.actor!=rule.helper||previous.live.hp||(previous.joined&&previous.down<60))continue;
        const auto marker=entryMarker(rule);
        if(!marker)return; // Failed placement is not a spawn at world zero.
        const auto& entry=markers_.at(marker);
        Body b{};
        b.info=previous.info;b.node=previous.node;b.pos=entry.position;b.yaw=entry.yaw;
        b.conditions=conditions_.at(b.info.actor);
        b.live.stats.defenseElement=previous.live.stats.defenseElement;
        b.live.hp=b.live.stats.maxHp=b.info.maxHp;
        b.fade=b.fadeDuration=rule.entryDuration;
        b.joined=tick_;
        anim_.selectModel(tick_,b.node,b.info.model);
        anim_.enable(tick_,b.node,true);anim_.opacity(tick_,b.node,0.f);
        anim_.position(tick_,b.node,b.pos);anim_.rotation(tick_,b.node,{0,b.yaw,0});
        play(b,rule.entryClip);
        previous=std::move(b);
        previous.target=target(i);
        return;
    }
}

void RoadBattle::retireSummons(){
    for(size_t i=partySize_;i<allies_;++i){
        auto& b=bodies_[i];
        if(!b.joined)continue;
        anim_.enable(tick_,b.node,false);
        b.live.hp=0;b.joined=0;
    }
}
