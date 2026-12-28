#pragma once
#include "story_scene.h"
#include "field_bag.h"
#include "combat_hud.h"
#include "combat_visuals.h"
#include "combat_boundary.h"
#include "road_status.h"
#include "attack_audio.h"
#include "attack_vocals.h"
#include "combat_dialogue.h"
#include "battle_victory.h"
#include "battle_defeat.h"
#include "combat_random.h"
#include "party_growth.h"
#include "combat_reaction.h"
#include "battle_input.h"
#include "player_chain.h"
#include "healing.h"
#include "road_volume.h"
#include "party_actions.h"
#include "road_theft.h"
#include "road_calls.h"
#include "road_passives.h"
#include "road_conditions.h"
#include "road_orders.h"
#include "road_links.h"
#include "map_occlusion.h"
#include "road_contact.h"
#include "road_decisions.h"
#include "road_geometry.h"
#include "road_boss.h"
#include "field_gear.h"
#include "weapon_style.h"
#include <random>
#include <set>
namespace radiata::frontend {
class RoadBattle {
public:
    RoadBattle(const AssetProfiles&,const std::filesystem::path&,std::shared_ptr<gpu::PresentationMailbox>,
               const RoadEncounter&,FieldSave,const GameSettings&,uint32_t seed,StoryScene* outgoing=nullptr,bool preparing=false);
    void takeEntry(StoryScene&,double elapsed,uint32_t seed,bool playCue=false);
    void advance(double seconds,const GamepadFrame&,uint32_t held,uint32_t pressed,bool enabled,const MenuActions& mouse={});
    bool itemsOpen()const{return !bag_.stacks.empty();}
    MenuScroll::Lane scrolling(uint32_t held)const{
        if(!itemsOpen()||bag_.report)return MenuScroll::Off;
        return MenuScroll::list(held,bag_.focus(),bag_.rows().size(),bag_.start(),bag_.visible);
    }
    bool menuAvailable()const{return tick_&&!contactHold_&&!entering()&&!ended()&&!done_&&!itemsOpen()&&!orders_.sequence&&!itemAction_.id;}
    bool canUseItem()const;
    bool discard(const struct BagRemoval&);
    void enableLinkPractice(){links_.available=true;}
    void layout(MenuPointer& pointer)const{status_->layout(pointer,bag_);}
    FieldSave beginMenu();
    bool heal(unsigned id,unsigned actor);
    void menuSound(unsigned cue);
    void draw();
    void viewport(uint32_t w,uint32_t h){if(w&&h){auto s=worldRenderSize(w,h);renderer_.resize(s.width,s.height);}}
    void qualityTarget(WorldRenderSize s,float aspect){renderer_.setRemastered(true);renderer_.resize(s.width,s.height,aspect);}
    std::shared_ptr<AudioSource> audio()const{return sound_;}
    bool done()const{return done_;}
    bool ended()const{return end_!=0;}
    bool entering()const{return entryTick_>=0;}
    bool won()const{return victory_;}
    bool fled()const{return fled_;}
    bool challenge()const{return challenger_!=0;}
    const FieldSave& rewards()const{return save_;}
    const auto& statistics()const{return renderer_.statistics();}
    auto capture(){return renderer_.capture();}
private:
    friend struct MissionProbe;
    friend struct RecruitProbe;
    using Point=scene::Vec3;
    struct Strike {
        unsigned open=0,close=0,projectile=0;
        std::vector<unsigned> repeats;
        std::vector<RoadVolume> volumes;
    };
    struct Fighter {
        unsigned actor,instance,model,slot,maxHp,first,last,second,finish,alternate,level;
        int strength,defense,evade,luck;
        unsigned coins,xp,item,qty,drop,projectile,other;
        std::array<std::vector<unsigned>,2> repeat;
        std::array<RoadVolume,2> volumes;
        std::string hurtNode;
        Point hurtCenter{};
        bool recoil=false,reverseRecoil=false;
        std::array<std::array<float,4>,2> fallEnds{};
        std::array<RoadRecovery,2> recovery{};
        RoadWake wake{};
        float radius=0;
        std::string name;
        RoadPassives passives;
        unsigned key()const{return actor|(instance<<16);}
        // Enemy copies share an action page with each other, not with
        // the recruit of the same ID (whose equipped links can differ).
        unsigned actionPage()const{return actor|(instance?0x10000u:0u);}
    };
    struct Body {
        Fighter info;
        RoadConditions conditions;
        bool usedLink=false;
        PartyActions::Theft theft;
        RoadOrders::Actor orders;
        // Live (not saved) stat-additive applied by detached ally casts.
        int supportStrength=0;
        size_t node=0,target=0,hurt=0;
        std::optional<size_t> incoming,reply;
        Point pos{};
        float yaw=0,stride=0;
        scene::CombatHitActor live{};
        scene::CombatReactionState reaction{};
        scene::CombatGroundImpulseState impulse{};
        // Relative to the live floor, not an absolute world height. The
        // actor retains the knockdown owner through the rise animation.
        struct Fall {
            scene::CombatScriptedRecoil physics{};
            float yaw=0;
            unsigned stage=0,variant=0,elapsed=0;
        } fall;
        Point anchor()const{
            auto p=pos;
            if(fall.physics.geometryState)p[1]+=std::min(0.f,fall.physics.position[1]);
            return p;
        }
        RoadCounter::State counter{};
        RoadSupport::Cast support{};
        unsigned magicHaste=0,miracleHaste=0,moveBonus=0;
        bool cleanses=false;
        unsigned castVariant=0,grabNext=0,magicTier=1;
        RoadSupport::Captain captain{};
        BossDecisions::State bossState{};
        RoadSupport::Order issued{},assignment{};
        uint64_t deliverAt=0;
        uint64_t songRelease=0;
        RoadSupport::Order song{};
        uint64_t chargeVisual=0;
        struct Maneuver {
            unsigned guard=0,idle=0,move=0,withdraw=0,separation=0,afterGuard=0;
        } plan;
        uint64_t observedSwing=0;
        unsigned returnClip=0;
        const FieldDecisions::Link* combo=nullptr;
        unsigned postWait=0,retreat=0,selection=0;
        unsigned detourTicks=0;
        // Active-window exclusion is per target, not per swing.
        std::map<size_t,unsigned> contacted;
        bool landed=false;
        unsigned clip=0,swing=0,age=0,stun=0,cooldown=0,down=0;
        bool hit=false,guard=false;
        RoadCritical critical;
        bool alert=false,decided=false,calling=false;
        unsigned fade=0,fadeDuration=0;
        uint64_t joined=0;
    };
    struct Shot {
        size_t from,to;Point position;unsigned clip;uint64_t visual;float yaw;
        RoadGeometry::Flight flight{};
        std::set<size_t> touched;
        unsigned parameter=0;
        RoadCritical critical;
        unsigned item=0;
        Point visualOffset{};
    };
    struct ItemAction {
        unsigned id=0,target=0,clip=0;
        bool turning=false,started=false,released=false;
        uint64_t motion=0;
    } itemAction_;
    bool startItem(unsigned id,unsigned target);
    bool applyMedicine(unsigned id,unsigned actor,bool delivered=false);
    bool launchMedicine(unsigned id,unsigned actor);
    void advanceItem();
    bool advanceShot(Shot&);
    struct Homing {
        unsigned actor,clip,launch,child,arrival;
        std::string mount,aim;
        float speed,accel,limit,elevation;
        unsigned delay;
        float turn,radius;
        unsigned burstDuration,arrivalDuration;
    };
    struct AllyShot {
        const Homing* rule;
        size_t target;
        size_t socket;
        Point pos;
        float speed,yaw,pitch;
        int additive;
        uint64_t visual,time;
        unsigned medicine=0;
    };
    struct AllyLight {
        size_t target;
        uint64_t visual,end;
    };
    std::map<unsigned,Homing> homing_;
    std::vector<AllyShot> gifts_;
    std::vector<AllyLight> giftsFx_;
    void loadHoming(std::istream&);
    void launchGift(size_t,const Homing&,const PartyActions::Move&);
    void advanceGifts(bool finish=false);
    size_t socket(const Body&,const std::string&)const;
    struct Cast {
        size_t from;
        uint64_t time;
        Point origin;
        float yaw;
        unsigned clip;
        const RoadVolume* volume;
        uint64_t visual;
        uint64_t ownerMotion;
        uint32_t touched=0;
        unsigned parameter=0;
        RoadCritical critical;
    };
    FieldSave save_;
    bool escapable_=false,fled_=false;
    std::map<unsigned,RoadConditions> conditions_;
    unsigned challenger_=0;
    HealingCatalog medicine_;
    RoadTheft theft_;
    struct TheftAudit {
        struct Item {unsigned actor,target,id;bool lost;};
        std::vector<Item> items;
        unsigned contacts=0,guarded=0;
        unsigned count(unsigned id,bool lost)const{
            return unsigned(std::count_if(items.begin(),items.end(),[=](const Item& item){
                return item.id==id&&item.lost==lost;
            }));
        }
    } theftAudit_;
    BattleBag bag_;
    RoadOrders orders_;
    RoadLinks links_;
    MenuActions mouse_;
    unsigned lastItem_=0;
    std::mt19937 rng_;
    scene::CombatRandom damageRandom_;
    std::shared_ptr<SceneAudio> sound_;
    AttackAudio attacks_;
    AttackVocals vocals_;
    bool voicesEnabled_=false;
    PlayerChain chain_;
    WeaponStyle style_;
    unsigned playerStep_=0;
    BattleVictory winEvent_;
    BattleDefeat lossEvent_;
    Point lossEye_{},lossAim_{};
    FieldGear gear_;
    BagCatalog bagCatalog_;
    FieldGear::Slots loadout_;
    FieldGear::Bonus equipmentDelta_;
    FieldGear::PartyEffects partyEffects_;
    unsigned weaponFinishes_=0;
    std::map<unsigned,RoadCalls::Call> summons_;
    std::vector<std::filesystem::path> partyPacks_,gearPacks_;
    scene::Scene world_;
    CombatMarker marker_;
    CombatEffects effects_;
    // Effects append nodes. Bind collision only to the completed arena.
    RoadGeometry geometry_;
    scene::AnimationController anim_;
    scene::EquipmentController equipment_;
    scene::FaceAnimator faces_;
    scene::ProjectedShadows shadows_;
    scene::SkeletalDynamics dynamics_;
    scene::Frame posed_;
    std::optional<scene::Frame> collision_;
    const scene::Frame& collisionFrame();
    scene::Environment environment_;
    gpu::TextureAssets artwork_;
    scene::GpuScene renderer_;
    std::unique_ptr<CombatHud> hud_;
    std::unique_ptr<RoadStatus> status_;
    std::unique_ptr<CombatDialogue> dialogue_;
    std::vector<scene::CombatSpeechActor> speakers_;
    size_t winner_=0;
    uint64_t resultsAt_=0;
    std::unique_ptr<PartyGrowth> growth_;
    std::unique_ptr<scene::CombatMapBoundary> walls_;
    std::optional<scene::MapOcclusion> scenery_;
    std::vector<Body> bodies_;
    RoadCalls calls_;
    RoadCounter counter_;
    unsigned playerRecoveryTicks_=0;
    scene::CombatActionPolicy transitions_;
    FieldDecisions decisions_;
    PartyActions partyMoves_;
    BossDecisions bosses_;
    std::map<unsigned,Fighter> fighters_;
    std::map<std::pair<unsigned,unsigned>,Strike> strikes_;
    const Strike& strike(const Body& b,unsigned clip)const{return strikes_.at({b.info.actionPage(),clip});}
    static std::set<std::string> motionOwners(const RoadEncounter&,const FieldSave&,const RoadCalls&,uint32_t roll);
    void loadStrikes(std::istream&,const std::set<std::string>&);
    std::map<unsigned,scene::FieldEntry> markers_;
    unsigned reinforcements_=0;
    void reinforce(const RoadCalls::Call& rule);
    unsigned entryMarker(const RoadCalls::Call& rule);
    void reserveSummons(const AssetProfiles&);
    void summon(size_t caller,const RoadCalls::Call& rule);
    void retireSummons();
    std::vector<Shot> shots_;
    std::vector<Cast> casts_;
    // [0,partySize_) are permanent members. Temporary allied fighters
    // use stable slots up to allies_, before the first hostile actor.
    size_t partySize_=0,allies_=0,camera_=0;
    std::optional<size_t> enemyVoltyOwner_;
    std::optional<size_t> lastDefeated_;
    std::vector<uint32_t> drops_;
    unsigned coins_=0,xp_=0;
    bool locked_=false,victory_=false,done_=false;
    double clock_=0;
    double entryTick_=-1;
    float entryAngle_=0;
    bool playerHit_=false;
    uint64_t tick_=0,end_=0,hits_=0,hudClock_=0;
    unsigned contactHold_=0;
    float orbit_=0;
    Point eye_{},aim_{};
    BattleInput input_;
    BackstepInput backstep_;
    RoadCritical blastCritical_;
    AttackCommand command_;
    FieldSave snapshot()const;
    void quickStep(uint32_t pressed);
    void orderStep(uint32_t pressed);
    bool selectBattleRow(uint32_t pressed);
    void linkStep(uint32_t pressed);
    void setLink(unsigned id);
    bool linkTurn(size_t i,const FieldDecisions::Link&);
    void settleLink();
    void orderPage(unsigned page);
    bool orderAllowed(unsigned cmd,size_t owner)const;
    bool issue(unsigned cmd,size_t owner,size_t target);
    void song(const RoadOrders::Command&);
    void startVolty(size_t caster,size_t target);
    void advanceVolty();
    scene::CombatDamageStats attackStats(const Body&)const;
    void commandHit(size_t from,size_t to,unsigned kind,float power,unsigned sound,unsigned flags,RoadCritical&);
    bool inflict(std::optional<size_t> from,size_t to,unsigned effect,float power);
    bool selectOpponent(unsigned item);
    void inspect(size_t index);
    void pose();
    void step(const BattleInputFrame&);
    void update(size_t,const BattleInputFrame&);
    bool partnerTurn(Body&,const FieldDecisions::Link&,float,float,float);
    bool chooseSupport(size_t,size_t ordered=RoadSupport::none,unsigned order=2);
    void advanceSupport(size_t);
    void cancelSupport(size_t);
    void applyOrder(size_t);
    void recover(size_t,size_t,int);
    bool protectedTarget(size_t from,const Body&,unsigned flags)const;
    bool contact(size_t,size_t,unsigned,unsigned parameter=0,RoadCritical* detached=nullptr);
    bool resolveTheft(size_t,size_t,unsigned clip,unsigned parameter);
    std::pair<size_t,size_t> contactRange(size_t owner,unsigned clip)const;
    void melee(size_t,unsigned,unsigned parameter=0);
    void move(Body&,float,float);
    bool navigate(Body&,float heading,float distance,float amount);
    void displace(Body&,Point);
    void play(Body&,unsigned,bool loop=true);
    void bait(Body&,float separation,float facing);
    void finish(bool);
    std::vector<RoadResultRow> partyRows()const;
    size_t target(size_t,float direction=0,bool steering=false)const;
};
}
