// Party actions can hand a technique parameter to a child task. Unlike
// hostile shots, their recipient is chosen independently of the AI's enemy.
void RoadBattle::loadHoming(std::istream& in){
    std::string tag;
    unsigned count;
    check(bool(in>>tag>>count)&&tag=="RADIATA_SUPPORT_FLIGHTS_V1"&&count&&count<=32,
          "Invalid ally flight catalog");
    while(count--){
        Homing r{};
        check(bool(in>>r.actor>>r.clip>>r.launch>>r.child>>r.arrival>>r.mount>>r.aim
                     >>r.speed>>r.accel>>r.limit>>r.elevation>>r.delay>>r.turn>>r.radius
                     >>r.burstDuration>>r.arrivalDuration)&&
              r.child>=4000&&r.child<5000&&r.arrival>=4000&&r.arrival<5000&&
              r.mount.size()<=16&&r.aim.size()<=16&&r.speed>0&&r.speed<=r.limit&&r.limit<=1024&&
              r.accel>0&&r.accel<r.limit&&r.elevation>0&&r.elevation<1.58f&&r.delay&&r.delay<=120&&
              r.turn>0&&r.turn<1.58f&&r.radius>0&&r.radius<=1024&&r.burstDuration&&
              r.burstDuration<=600&&r.arrivalDuration&&r.arrivalDuration<=600,"Invalid support flight");
        const auto* m=partyMoves_.find(r.actor,r.clip);
        check(m&&m->kind==3&&r.launch<m->duration&&m->params.size()==1&&m->effect(26)>0&&
              m->effect(26)<32768&&homing_.emplace(r.actor,r).second,"Unsupported ally flight payload");
    }
    check(!(in>>tag),"Trailing support flight data");
}
size_t RoadBattle::socket(const Body& b,const std::string& name)const{
    const auto prefix=world_.nodes[b.node].name+"/Model/"+std::to_string(b.info.model)+"/"+name+"@";
    for(size_t n=0;n<world_.nodes.size();++n)
        if(world_.nodes[n].name.starts_with(prefix))return n;
    return size_t(-1);
}
void RoadBattle::launchGift(size_t i,const Homing& rule,const PartyActions::Move& move){
    // 2db9d8 -> 3b6c60(-2) -> 2dbfe0. The caster is eligible too.
    std::vector<size_t> candidates;
    for(size_t j=0;j<allies_;++j){
        const auto& other=bodies_[j];
        if(other.live.hp>0&&!other.fade&&other.info.actor<2000)candidates.push_back(j);
    }
    if(candidates.empty())return;
    const size_t target=candidates[damageRandom_.modulo(unsigned(candidates.size()))];
    const auto& b=bodies_[i];
    const auto& other=bodies_[target];
    const auto port=socket(b,rule.mount);
    if(port==size_t(-1))return;
    const auto& pose=collisionFrame().nodes.at(port).world;
    const Point at={pose[12],pose[13],pose[14]};
    const float yaw=angle(at,other.pos);
    auto visual=effects_.cast(rule.child,tick_,at,yaw,true,rule.actor);
    gifts_.push_back({&rule,target,socket(other,rule.aim),at,rule.speed,yaw,rule.elevation,
                      int(move.effect(26)),visual,tick_});
}
// Jack 7/20, task 8: create one 4099 per living recipient, following
// HandBox_L. Child tasks 1,2,3,5,6 share the support flight controller.
// The launcher owns the debit, not the individual child contacts.
bool RoadBattle::launchMedicine(unsigned id,unsigned actor){
    auto rule=std::find_if(homing_.begin(),homing_.end(),[](const auto& row){return row.second.child==4099;});
    if(rule==homing_.end())return false;
    const auto& p=bodies_.front();
    const auto hand=socket(p,"HandBox_L");
    if(hand==size_t(-1))return false;
    const auto& pose=collisionFrame().nodes.at(hand).world;
    const Point at={pose[12],pose[13],pose[14]};
    const bool analysis=medicine_.analysis(id);
    auto s=snapshot();
    if(analysis){
        if(actor<allies_||actor>=bodies_.size()||!bodies_[actor].live.hp||bodies_[actor].fade||
           !medicine_.debitBattle(s,id))return false;
    }else if(!medicine_.launchMedicine(s,id,actor))return false;
    s.companions=save_.companions;save_=std::move(s);
    const auto& r=rule->second;
    for(size_t i=analysis?actor:0;i<(analysis?size_t(actor)+1:partySize_);++i){
        const auto& b=bodies_[i];
        if(!b.live.hp||b.fade||(!analysis&&!medicine_.party(id)&&b.info.actor!=actor))continue;
        const auto yaw=angle(at,b.pos);
        const auto visual=effects_.cast(r.child,tick_,at,yaw,true);
        gifts_.push_back({&r,i,socket(b,r.aim),at,r.speed,yaw,r.elevation,0,visual,tick_,id});
    }
    return true;
}
void RoadBattle::advanceGifts(bool finish){
    std::erase_if(giftsFx_,[&](const AllyLight& fx){
        const auto& target=bodies_[fx.target];
        const bool end=finish||tick_>=fx.end;
        effects_.track(fx.visual,tick_,target.pos,target.yaw,end,false);
        return end;
    });
    std::erase_if(gifts_,[&](AllyShot& f){
        auto& target=bodies_[f.target];
        const auto& r=*f.rule;
        const auto age=tick_-f.time;
        if(finish||!target.live.hp||target.fade||age>=3600){
            effects_.track(f.visual,tick_,f.pos,f.yaw,true,false);
            return true;
        }
        const bool homing=age>=r.delay;
        if(homing){
            const auto& pose=collisionFrame();
            const auto& m=pose.nodes.at(f.socket==size_t(-1)?target.hurt:f.socket).world;
            const Point goal={m[12],m[13],m[14]};
            // Task 2d / 29f340: limit turn by angular distance rather
            // than lerping coordinates, retaining acceleration in local Z.
            const float pitch=std::atan2(f.pos[1]-goal[1],dist(f.pos,goal));
            const float yaw=angle(f.pos,goal);
            const float dyaw=diff(f.yaw,yaw);
            const float dot=std::cos(f.pitch)*std::cos(pitch)*std::cos(dyaw)+std::sin(f.pitch)*std::sin(pitch);
            const float arc=std::acos(std::clamp(dot,-1.f,1.f));
            const float step=arc>r.turn?r.turn/arc:1.f;
            f.pitch+=step*(pitch-f.pitch);
            f.yaw+=step*dyaw;
        }
        f.speed=std::min(f.speed+r.accel,r.limit);
        const float forward=f.speed*std::cos(f.pitch);
        f.pos[0]+=forward*std::sin(f.yaw);
        f.pos[2]+=forward*std::cos(f.yaw);
        f.pos[1]-=f.speed*std::sin(f.pitch);
        const auto touches=[&](Point center,float radius){
            const float reach=radius+r.radius;
            float distance=0;
            for(unsigned n=0;n<3;++n)distance+=(center[n]-f.pos[n])*(center[n]-f.pos[n]);
            return distance<=reach*reach;
        };
        if(!homing||!geometry_.receives(collisionFrame(),target.info.key(),touches).value_or(false)){
            effects_.track(f.visual,tick_,f.pos,f.yaw);
            return false;
        }
        // 2e92dc/2e9450: 26 adds the signed low half directly to S.
        // Unlike 27, there is no percentage calculation. A zero upper
        // half means no deadline (2e521c). Never alter the save roster.
        if(f.medicine&&medicine_.analysis(f.medicine)){
            bag_={};bag_.stacks.push_back({f.medicine,1,true});
            inspect(f.target);menuSound(1);input_.reset();
        }else if(f.medicine)applyMedicine(f.medicine,target.info.actor,true);
        else target.supportStrength=std::max(target.supportStrength,f.additive);
        const auto flash=effects_.track(f.visual,tick_,target.pos,target.yaw,true,true,0,0,true);
        // Item child tasks 5 (protection/recovery) and 6 (analysis) do
        // not load the second sparkle actor used by the HP/cure rows.
        const auto stars=f.medicine&&(medicine_.analysis(f.medicine)||medicine_.recoveryTicks(f.medicine)||medicine_.protection(f.medicine))?
            0:effects_.cast(r.arrival,tick_,target.pos,target.yaw,true,f.medicine?0:r.actor);
        if(flash)giftsFx_.push_back({f.target,flash,tick_+r.burstDuration});
        if(stars)giftsFx_.push_back({f.target,stars,tick_+r.arrivalDuration});
        return true;
    });
}
