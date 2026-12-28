#pragma once
#include "lesson_program.h"
#include "story_scene.h"
#include "combat_hud.h"
#include "combat_visuals.h"
#include "combat_effects.h"
#include "battle_input.h"
#include "player_chain.h"
#include "attack_audio.h"
#include "attack_vocals.h"
#include <random>

namespace radiata::frontend {
class TrainingPlayer {
public:
    using State=LessonSession::State;
    using Exercise=LessonSession::Exercise;
    enum class Bag {Closed,Menu,Item,Action,Confirm,Target};
    TrainingPlayer(const AssetProfiles&,const std::filesystem::path&,std::shared_ptr<gpu::PresentationMailbox>,
                   const BattleHandoff&,FieldSave,const GameSettings&,uint32_t targetSeed=std::random_device{}());
    static bool accepts(const BattleHandoff&);
    void sample(const GamepadFrame&,uint32_t held,uint32_t pressed,const MenuActions&,bool enabled);
    void advance(double seconds);
    void draw();
    void layout(MenuPointer&)const;
    void viewport(uint32_t w,uint32_t h){if(w&&h){const auto s=worldRenderSize(w,h);renderer_.resize(s.width,s.height);}}
    const scene::Statistics& statistics()const{return renderer_.statistics();}
    void qualityTarget(WorldRenderSize s,float aspect){renderer_.setRemastered(true);renderer_.resize(s.width,s.height,aspect);}
    std::shared_ptr<AudioSource> audio()const{return sound_;}
    const auto& lessons()const{return session_;}
    int target()const{return goal_;}
    scene::Vec3 position(int i)const{return bodies_.at(i).pos;}
    int parry()const{return counter_;}
    Bag bag()const{return bag_;}
    const FieldSave& origin()const{return origin_;}
    bool finished()const{return session_.state==State::Finished;}
    gpu::Image capture(){return renderer_.capture();}
private:
    using Point=scene::Vec3;
    using Instruction=LessonProgram::Instruction;
    struct Body {
        size_t node=0;
        Point pos{},from{};
        float yaw=0,fromYaw=0;
        int wanderAge=0,clipId=0;
        float heading=0;
        int reset=0,travel=0,fade=0,appear=0,status=0,stun=0,swing=0,age=0;
        bool visible=false,connected=false;
        scene::CombatHitActor stats{};
        std::string motion;
    };
    FieldSave origin_;
    LessonProgram data_;
    LessonSession session_;
    bool voices_;
    std::array<Body,4> bodies_{};
    std::mt19937 rng_;
    std::shared_ptr<SceneAudio> sound_;
    AttackAudio attacks_;
    AttackVocals vocals_;
    PlayerChain chain_;
    scene::Scene world_;
    CombatMarker marker_,order_;
    CombatEffects effects_;
    scene::AnimationController anim_;
    scene::EquipmentController equipment_;
    scene::FaceAnimator faces_;
    scene::ProjectedShadows shadows_;
    scene::SkeletalDynamics dynamics_;
    scene::Environment environment_;
    gpu::TextureAssets artwork_,ui_,icons_,items_,panels_,paper_;
    struct Layout {int mode,nameY;std::vector<std::pair<int,int>> lines,expressions;};
    std::map<std::array<int,3>,Layout> layouts_;
    std::array<ActorPortrait,2> portraits_;
    int parryWindow_=0,protection_=0,glow_=0;
    int counterSafe_=0;
    float guardArc_=0,recoverGoal_=0,freezeGoal_=0,stickScale_=0,wobble_=0,effort_=0;
    unsigned recoveryA_=0,recoveryB_=0;
    GamepadStick previousStick_{};
    scene::GpuScene renderer_;
    BitmapFont font_;
    std::unique_ptr<CombatHud> hud_;
    std::map<int,std::string> labels_,names_;
    struct Item {unsigned tile,palette,heal;std::string name;};
    std::map<unsigned,Item> supplies_;
    unsigned item_=0;
    bool carrying_=false,quick_=false;
    Bag bag_=Bag::Closed;
    int row_=0;
    size_t camera_;
    Point eye_{0,-545,-900},aim_{0,-65,0},baseEye_{},baseAim_{},destEye_{},destAim_{};
    int tween_=0,length_=0;
    float orbit_=0;
    bool close_=false,locked_=false;
    int goal_=1,hits_=0,misses_=0,counter_=0,charge_=0,chargeTo_=0,delay_=0,pending_=0;
    int flash_=0,shake_=0;
    BackstepInput backstep_;
    bool counterStrike_=false;
    bool guard_=false;
    BattleInput input_;
    AttackCommand command_;
    MenuActions mouse_;
    unsigned serial_=0;
    uint64_t tick_=0,hitsTotal_=0;
    double remainder_=0;
    void tick(BattleInputFrame);
    void apply(const Instruction&);
    void practice(BattleInputFrame);
    void step(Body&,float yaw,float amount);
    void wander(int i);
    void finish(int result,int after=0);
    void reset(unsigned mask,int duration);
    void pose();
    void motion(int i,const std::string&,bool loop,bool restart=false);
    void clip(int i,int id,bool loop=true,bool restart=false);
    void contact(int attacker,int target,int damage);
    void startSwing(int i,int kind);
    void sound(unsigned bank,unsigned id);
    void cycle(int& focus,int count,const BattleInputFrame&);
    void items(uint32_t keys,bool confirm,bool back);
    std::vector<std::string> choices()const;
    void interface(std::vector<gpu::CanvasSprite>&,bool right)const;
};
}
