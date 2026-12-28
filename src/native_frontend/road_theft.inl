// 2e0aa0..2e0d70. A hostile thief takes from the controlled player,
// never from a companion. A friendly thief takes the preselected item
// of one hostile instance. Both checks run before committing HP damage.
bool RoadBattle::resolveTheft(size_t i,size_t j,unsigned clip,unsigned parameter){
    auto& a=bodies_[i];auto& b=bodies_[j];
    const float power=theft_.power(a.info.actor,clip,parameter);
    if(!power)return false;
    ++theftAudit_.contacts;
    const int potential=a.conditions.has(RoadConditions::Blind)?0:a.info.luck/8;
    const int resistance=b.conditions.has(RoadConditions::Blind)?0:b.info.evade/10+b.info.luck/20;
    if(!PartyActions::Theft::succeeds(power,potential,resistance,b.conditions.bonus(0x4b),damageRandom_))
        return false;
    const bool lost=i>=allies_;
    if(lost?(j!=0||b.info.instance):(i>=partySize_||j<allies_))return false;
    auto& speaker=speakers_[lost?j:i];
    auto& queue=(lost?b:a).theft;
    queue.carried=dialogue_->pendingItems(speaker.handle);
    unsigned item=0;
    if(lost){
        auto pool=medicine_.theftTargets(save_);
        if(pool.empty())return false;
        item=pool[damageRandom_.modulo(unsigned(pool.size()))];
        if(queue.carried>=5||!medicine_.loseItem(save_,item))return false;
        ++queue.carried;
    }else{
        // Monster drops are validated as one slot by iso_road_fighters.
        // The ordinary NPC reward shares this slot; growth grants do not.
        item=b.info.actor<=304?b.theft.personal:b.info.item;
        if(!medicine_.stealable(item)||!bagCatalog_.space(save_,loadout_,item)||
           !queue.take(b.theft,item,save_.progress.inventory))return false;
    }
    dialogue_->theft(speaker,lost,item,medicine_.itemName(item));
    theftAudit_.items.push_back({a.info.actor,b.info.actor,item,lost});
    std::cout<<"battle_theft actor="<<a.info.actor<<" target="<<b.info.actor<<" item="<<item
             <<" lost="<<lost<<" tick="<<tick_<<'\n';
    return true;
}
