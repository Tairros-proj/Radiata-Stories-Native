#include "combat_behavior.h"
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
uint32_t number(std::istream& in,uint32_t maximum=65535){
    int64_t value=-1;require(bool(in>>value)&&value>=0&&value<=maximum,"Invalid combat behavior index");return uint32_t(value);
}
CombatBehaviorRegister reg(std::istream& in){
    std::string bank;require(bool(in>>bank),"Missing combat behavior register");CombatBehaviorRegister r;
    const bool bit=bank=="bit";if(bit)require(bool(in>>bank),"Missing combat behavior bit bank");
    if(bank=="actor")r.bank=CombatBehaviorBank::ActorValues;
    else if(bank=="group")r.bank=CombatBehaviorBank::GroupValues;
    else if(bank=="single")r.bank=CombatBehaviorBank::SingleValue;
    else if(bank=="shared")r.bank=CombatBehaviorBank::SharedValues;
    else if(bank=="result")r.bank=CombatBehaviorBank::Results;
    else if(bank=="condition")r.bank=CombatBehaviorBank::Conditions;
    else throw std::runtime_error("Unknown native behavior register bank");
    r.index=number(in);if(bit)r.bit=number(in,31);return r;
}
CombatBehaviorOperand operand(std::istream& in){
    std::string type;require(bool(in>>type),"Missing combat behavior operand");CombatBehaviorOperand result;
    if(type=="register")result.value=reg(in);
    else if(type=="integer"){
        int64_t v;require(bool(in>>v)&&v>=INT32_MIN&&v<=INT32_MAX,"Invalid combat behavior integer");result.value=CombatBehaviorValue{int32_t(v)};
    }else if(type=="float"){
        float v;require(bool(in>>v)&&std::isfinite(v),"Invalid combat behavior float");result.value=CombatBehaviorValue{v};
    }else throw std::runtime_error("Unknown native behavior operand");
    return result;
}
void validateRegister(const CombatBehaviorRegister& r){
    uint32_t capacity=0;
    switch(r.bank){case CombatBehaviorBank::ActorValues:capacity=12;break;case CombatBehaviorBank::GroupValues:capacity=8;break;
    case CombatBehaviorBank::SingleValue:capacity=1;break;case CombatBehaviorBank::SharedValues:capacity=8;break;case CombatBehaviorBank::Results:capacity=16;break;case CombatBehaviorBank::Conditions:capacity=8;break;
    default:throw std::runtime_error("Invalid native behavior register bank");}
    require(r.index<capacity,"Combat behavior register out of bounds");
    require(r.bit==255||r.bit<32,"Combat behavior bit out of bounds");
}
CombatBehaviorValue& access(CombatBehaviorState& state,CombatBehaviorShared& shared,const CombatBehaviorRegister& r){
    validateRegister(r);
    switch(r.bank){case CombatBehaviorBank::ActorValues:return state.actorValues[r.index];case CombatBehaviorBank::GroupValues:return state.groupValues[r.index];
    case CombatBehaviorBank::SingleValue:return state.singleValue[r.index];case CombatBehaviorBank::SharedValues:return shared.values[r.index];case CombatBehaviorBank::Results:return shared.results[r.index];
    case CombatBehaviorBank::Conditions:return shared.conditions[r.index];}
    throw std::runtime_error("Invalid native behavior register bank");
}
uint32_t rawBits(const CombatBehaviorValue& value){
    if(const auto* bits=std::get_if<CombatBehaviorBits>(&value))return bits->value;
    if(const auto* integer=std::get_if<int32_t>(&value))return std::bit_cast<uint32_t>(*integer);
    return std::bit_cast<uint32_t>(std::get<float>(value));
}
CombatBehaviorValue read(CombatBehaviorState& s,CombatBehaviorShared& h,const CombatBehaviorOperand& o){
    CombatBehaviorValue result;
    if(const auto* r=std::get_if<CombatBehaviorRegister>(&o.value)){
        result=access(s,h,*r);
        if(r->bit!=255)return int32_t((rawBits(result)>>r->bit)&1);
        // Whole-cell reads of bitfields are integers in source3d9fcc.
        if(const auto* bits=std::get_if<CombatBehaviorBits>(&result))return std::bit_cast<int32_t>(bits->value);
    }else result=std::get<CombatBehaviorValue>(o.value);
    require(!std::holds_alternative<float>(result)||std::isfinite(std::get<float>(result)),"Nonfinite behavior value");return result;
}
void write(CombatBehaviorState& s,CombatBehaviorShared& h,const CombatBehaviorRegister& r,const CombatBehaviorValue& value){
    auto& target=access(s,h,r);
    if(r.bit==255){target=value;return;}
    // Source3daeb0 and3da5a0 preserve the other bits and normalize truth.
    const uint32_t mask=uint32_t(1)<<r.bit;
    target=CombatBehaviorBits{(rawBits(target)&~mask)|(rawBits(value)!=0?mask:0)};
}
int32_t integer(const CombatBehaviorValue& value){require(std::holds_alternative<int32_t>(value),"Combat behavior requires integer operand");return std::get<int32_t>(value);}
bool compare(CombatBehaviorCompare comparison,const CombatBehaviorValue& a,const CombatBehaviorValue& b){
    // Source3da478 promotes the integer operand to binary32 if either side
    // is float. Timer countdown changes its cell to float at3d7b8c.
    auto apply=[&](auto lhs,auto rhs){switch(comparison){
        case CombatBehaviorCompare::Equal:return lhs==rhs;case CombatBehaviorCompare::NotEqual:return lhs!=rhs;
        case CombatBehaviorCompare::LessEqual:return lhs<=rhs;case CombatBehaviorCompare::Less:return lhs<rhs;
        case CombatBehaviorCompare::GreaterEqual:return lhs>=rhs;case CombatBehaviorCompare::Greater:return lhs>rhs;}
        throw std::runtime_error("Invalid behavior comparison");};
    if(std::holds_alternative<int32_t>(a)&&std::holds_alternative<int32_t>(b))return apply(std::get<int32_t>(a),std::get<int32_t>(b));
    auto numeric=[](const CombatBehaviorValue& v){return std::holds_alternative<int32_t>(v)?float(std::get<int32_t>(v)):std::get<float>(v);};
    return apply(numeric(a),numeric(b));
}
}
CombatBehavior::CombatBehavior(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=16*1024*1024,"Combat behavior catalog exceeds budget");
    std::ifstream in(path);std::string word;require(bool(in>>word)&&word=="RADIATA_COMBAT_BEHAVIOR_V1","Invalid native behavior catalog");
    require(bool(in>>word)&&word=="instructions","Missing behavior instruction section");const auto count=number(in,65536);
    for(uint32_t n=0;n<count;++n){
        require(bool(in>>word),"Truncated behavior catalog");CombatBehaviorInstruction i;
        if(word=="return")i.operation=CombatBehaviorOp::Return;
        else if(word=="reset_behavior")i.operation=CombatBehaviorOp::ResetBehavior;
        else if(word=="watch_priority_targets")i.operation=CombatBehaviorOp::WatchPriorityTargets;
        else if(word=="clear_behavior_conditions")i.operation=CombatBehaviorOp::ClearConditions;
        else if(word=="query_targets"){
            i.operation=CombatBehaviorOp::QueryTargets;require(bool(in>>word),"Missing native target filter");
            if(word=="distance")i.query.filter=CombatBehaviorTargetFilter::Distance;
            else if(word=="shuffle")i.query.filter=CombatBehaviorTargetFilter::Shuffle;
            else if(word=="unfiltered")i.query.filter=CombatBehaviorTargetFilter::Unfiltered;
            else if(word=="targets_origin")i.query.filter=CombatBehaviorTargetFilter::TargetsOrigin;
            else if(word=="same_team_others")i.query.filter=CombatBehaviorTargetFilter::SameTeamOthers;
            else if(word=="same_team")i.query.filter=CombatBehaviorTargetFilter::SameTeam;
            else if(word=="different_team")i.query.filter=CombatBehaviorTargetFilter::DifferentTeam;
            else if(word=="least_targeted")i.query.filter=CombatBehaviorTargetFilter::LeastTargeted;
            else if(word=="status")i.query.filter=CombatBehaviorTargetFilter::Status;
            else if(word=="active_player")i.query.filter=CombatBehaviorTargetFilter::ActivePlayer;
            else throw std::runtime_error("Unknown native target filter");
            i.query.retain=number(in,1)!=0;i.query.invert=number(in,1)!=0;i.query.sharedOrigin=number(in,1)!=0;i.query.relaxed=number(in,1)!=0;
            if(i.query.filter==CombatBehaviorTargetFilter::Status)i.rhs=operand(in);
        }else if(word=="assign_target"||word=="read_target_gap"||word=="validate_action_choice"){
            i.operation=word=="assign_target"?CombatBehaviorOp::AssignTarget:word=="read_target_gap"?CombatBehaviorOp::ReadTargetGap:CombatBehaviorOp::ValidateActionChoice;
            i.rhs=operand(in);
        }else if(word=="read_action_availability")i.operation=CombatBehaviorOp::ReadActionAvailability;
        else if(word=="read_category3_availability")i.operation=CombatBehaviorOp::ReadCategory3Availability;
        else if(word=="read_attack_result")i.operation=CombatBehaviorOp::ReadAttackResult;
        else if(word=="read_team_info"){i.operation=CombatBehaviorOp::ReadTeamInfo;
            require(bool(in>>word),"Missing team actor scope");require(word=="self"||word=="target","Invalid team actor scope");
            i.actorScope=word=="self"?CombatBehaviorActorScope::Self:CombatBehaviorActorScope::CurrentTarget;}
        else if(word=="read_control_response_chance"||word=="read_normal_response_chance"){
            i.operation=CombatBehaviorOp::ReadControlResponseChance;i.invert=word=="read_control_response_chance";}
        else if(word=="raise_combo_chance"){i.operation=CombatBehaviorOp::RaiseComboChance;i.rhs=operand(in);}
        else if(word=="face_current_target"){i.operation=CombatBehaviorOp::FaceCurrentTarget;i.rhs=operand(in);i.invert=true;}
        else if(word=="face_target"){i.operation=CombatBehaviorOp::FaceCurrentTarget;i.rhs=operand(in);i.lhs=operand(in);}
        else if(word=="read_same_team"){i.operation=CombatBehaviorOp::ReadSameTeam;i.rhs=operand(in);}
        else if(word=="read_profile_support"){
            i.operation=CombatBehaviorOp::ReadProfileSupport;
            if(!(in>>i.target)||i.target<12||i.target>15)throw std::runtime_error("Invalid profile support property");
        }
        else if(word=="read_action_metric"||word=="read_interaction_history"){
            i.operation=word=="read_action_metric"?CombatBehaviorOp::ReadActionMetric:CombatBehaviorOp::ReadInteractionHistory;
            require(bool(in>>word),"Missing native behavior actor scope");
            if(word=="self")i.actorScope=CombatBehaviorActorScope::Self;
            else if(word=="target")i.actorScope=CombatBehaviorActorScope::CurrentTarget;
            else throw std::runtime_error("Unsupported native behavior actor scope");
        }
        else if(word=="advance_step")i.operation=CombatBehaviorOp::AdvanceStep;
        else if(word=="set_step"){i.operation=CombatBehaviorOp::SetStep;i.step=number(in);}
        else if(word=="set_state"){i.operation=CombatBehaviorOp::SetState;i.group=number(in);i.state=number(in);}
        else if(word=="set_state_indexed"){i.operation=CombatBehaviorOp::SetStateIndexed;i.group=number(in);i.lhs=operand(in);i.rhs=operand(in);}
        else if(word=="assign"||word=="bitwise_and"||word=="bitwise_or"||word=="add"||word=="subtract"){
            i.operation=word=="assign"?CombatBehaviorOp::Assign:word=="bitwise_and"?CombatBehaviorOp::BitwiseAnd:word=="bitwise_or"?CombatBehaviorOp::BitwiseOr:word=="add"?CombatBehaviorOp::Add:CombatBehaviorOp::Subtract;
            i.destination=reg(in);i.rhs=operand(in);
        }else if(word=="compare"){
            i.operation=CombatBehaviorOp::Compare;i.destination=reg(in);require(bool(in>>word),"Missing behavior comparison");
            if(word=="eq")i.comparison=CombatBehaviorCompare::Equal;else if(word=="ne")i.comparison=CombatBehaviorCompare::NotEqual;
            else if(word=="le")i.comparison=CombatBehaviorCompare::LessEqual;else if(word=="lt")i.comparison=CombatBehaviorCompare::Less;
            else if(word=="ge")i.comparison=CombatBehaviorCompare::GreaterEqual;else if(word=="gt")i.comparison=CombatBehaviorCompare::Greater;
            else throw std::runtime_error("Unknown behavior comparison");i.lhs=operand(in);i.rhs=operand(in);
        }else if(word=="branch"){
            i.operation=CombatBehaviorOp::Branch;i.target=number(in);i.invert=number(in,1)!=0;i.lhs=operand(in);
        }else if(word=="random_result"){i.operation=CombatBehaviorOp::RandomResult;i.lhs=operand(in);i.rhs=operand(in);}
        else if(word=="read_special_readiness")i.operation=CombatBehaviorOp::ReadSpecialReadiness;
        else if(word=="read_action_status")i.operation=CombatBehaviorOp::ReadActionStatus;
        else if(word=="read_target_action_status"){i.operation=CombatBehaviorOp::ReadActionStatus;i.actorScope=CombatBehaviorActorScope::CurrentTarget;}
        else if(word=="read_target")i.operation=CombatBehaviorOp::ReadTarget;
        else if(word=="cancel_special_orders")i.operation=CombatBehaviorOp::CancelSpecialOrders;
        else if(word=="read_health_percent")i.operation=CombatBehaviorOp::ReadHealthPercent;
        else if(word=="read_identity")i.operation=CombatBehaviorOp::ReadIdentity;
        else if(word=="read_state_mask")i.operation=CombatBehaviorOp::ReadStateMask;
        else if(word=="read_active_order")i.operation=CombatBehaviorOp::ReadActiveOrder;
        else if(word=="read_selection_eligibility")i.operation=CombatBehaviorOp::ReadSelectionEligibility;
        else if(word=="read_alternate_eligibility")i.operation=CombatBehaviorOp::ReadAlternateEligibility;
        else if(word=="run_selection_hook")i.operation=CombatBehaviorOp::RunSelectionHook;
        else if(word=="stop_movement")i.operation=CombatBehaviorOp::StopMovement;
        else if(word=="set_action_control"){i.operation=CombatBehaviorOp::SetActionControl;i.rhs=operand(in);}
        else if(word=="request_target_action")i.operation=CombatBehaviorOp::RequestTargetAction;
        else if(word=="stage_action_selection"){i.operation=CombatBehaviorOp::StageActionSelection;i.rhs=operand(in);}
        else if(word=="lookup_result"){
            i.operation=CombatBehaviorOp::LookupResult;i.lhs=operand(in);const auto size=number(in,256);
            for(uint32_t element=0;element<size;++element){int64_t value;require(bool(in>>value)&&value>=INT32_MIN&&value<=INT32_MAX,"Invalid behavior lookup value");i.lookup.push_back(int32_t(value));}
        }
        else if(word=="request_special_attack"){i.operation=CombatBehaviorOp::RequestSpecialAttack;i.rhs=operand(in);}
        else if(word=="request_attack"){i.operation=CombatBehaviorOp::RequestAttack;i.rhs=operand(in);}
        else if(word=="request_movement"){i.operation=CombatBehaviorOp::RequestMovement;for(auto& value:i.movement)value=operand(in);}
        else if(word=="unsupported"){
            i.operation=CombatBehaviorOp::Unsupported;require(bool(in>>std::quoted(i.diagnostic)),"Missing unsupported behavior diagnostic");
        }else throw std::runtime_error("Unknown native behavior instruction");
        instructions_.push_back(std::move(i));
    }
    require(bool(in>>word)&&word=="entries","Missing behavior entry section");const auto entries=number(in,4096);
    for(uint32_t n=0;n<entries;++n){CombatBehaviorEntry e;require(bool(in>>word),"Truncated behavior entries");
        if(word=="step")e.kind=CombatBehaviorEntryKind::Step;else if(word=="program_hook")e.kind=CombatBehaviorEntryKind::ProgramHook;
        else if(word=="group_hook")e.kind=CombatBehaviorEntryKind::GroupHook;else if(word=="state_hook")e.kind=CombatBehaviorEntryKind::StateHook;
        else throw std::runtime_error("Unknown native behavior entry kind");
        e.group=number(in);e.state=number(in);e.slot=number(in);const auto target=number(in);
        require(entries_.emplace(e,target).second,"Duplicate behavior entry");
    }
    require(bool(in>>word)&&word=="end"&&!(in>>word),"Trailing/truncated behavior catalog");validate();
}
CombatBehavior::CombatBehavior(std::vector<CombatBehaviorInstruction> i,std::map<CombatBehaviorEntry,uint32_t> e):instructions_(std::move(i)),entries_(std::move(e)){validate();}
void CombatBehavior::validate()const{
    require(!instructions_.empty()&&instructions_.size()<=65536&&!entries_.empty()&&entries_.size()<=4096,"Invalid behavior program bounds");
    auto validOperand=[](const CombatBehaviorOperand& o){
        if(const auto* r=std::get_if<CombatBehaviorRegister>(&o.value))validateRegister(*r);
        else {const auto& v=std::get<CombatBehaviorValue>(o.value);require(!std::holds_alternative<CombatBehaviorBits>(v),"Bitfields are cells, not behavior literals");require(!std::holds_alternative<float>(v)||std::isfinite(std::get<float>(v)),"Nonfinite behavior literal");}
    };
    for(const auto& i:instructions_){
        require(i.group<=65535&&i.state<=65535&&i.step<=65535,"Behavior state index exceeds limit");
        switch(i.operation){
        case CombatBehaviorOp::Assign:validateRegister(i.destination);validOperand(i.rhs);break;
        case CombatBehaviorOp::BitwiseAnd:case CombatBehaviorOp::BitwiseOr:case CombatBehaviorOp::Add:case CombatBehaviorOp::Subtract:
            validateRegister(i.destination);require(i.destination.bit==255,"Bit-addressed arithmetic is not supported");validOperand(i.rhs);break;
        case CombatBehaviorOp::Compare:validateRegister(i.destination);validOperand(i.lhs);validOperand(i.rhs);
            require(i.comparison>=CombatBehaviorCompare::Equal&&i.comparison<=CombatBehaviorCompare::Greater,"Invalid behavior comparison");break;
        case CombatBehaviorOp::Branch:require(i.target<instructions_.size(),"Behavior branch outside program");validOperand(i.lhs);break;
        case CombatBehaviorOp::RandomResult:validOperand(i.lhs);validOperand(i.rhs);break;
        case CombatBehaviorOp::SetStateIndexed:validOperand(i.lhs);validOperand(i.rhs);break;
        case CombatBehaviorOp::LookupResult:validOperand(i.lhs);require(!i.lookup.empty()&&i.lookup.size()<=256,"Invalid behavior lookup table");break;
        case CombatBehaviorOp::RequestSpecialAttack:case CombatBehaviorOp::RequestAttack:
        case CombatBehaviorOp::StageActionSelection:case CombatBehaviorOp::SetActionControl:case CombatBehaviorOp::RaiseComboChance:case CombatBehaviorOp::ReadSameTeam:validOperand(i.rhs);break;
        case CombatBehaviorOp::FaceCurrentTarget:validOperand(i.rhs);if(!i.invert)validOperand(i.lhs);break;
        case CombatBehaviorOp::RequestMovement:for(const auto& value:i.movement)validOperand(value);break;
        case CombatBehaviorOp::AssignTarget:case CombatBehaviorOp::ReadTargetGap:case CombatBehaviorOp::ValidateActionChoice:validOperand(i.rhs);break;
        case CombatBehaviorOp::QueryTargets:require(i.query.filter>=CombatBehaviorTargetFilter::Distance&&i.query.filter<=CombatBehaviorTargetFilter::ActivePlayer,"Invalid target filter");validOperand(i.rhs);break;
        case CombatBehaviorOp::ReadActionStatus:case CombatBehaviorOp::ReadActionMetric:case CombatBehaviorOp::ReadInteractionHistory:case CombatBehaviorOp::ReadTeamInfo:
            require(i.actorScope==CombatBehaviorActorScope::Self||i.actorScope==CombatBehaviorActorScope::CurrentTarget,"Invalid native behavior actor scope");break;
        case CombatBehaviorOp::Unsupported:require(!i.diagnostic.empty()&&i.diagnostic.size()<=256,"Invalid unsupported behavior diagnostic");break;
        case CombatBehaviorOp::SetState:require(entries_.contains({CombatBehaviorEntryKind::Step,i.group,i.state,0}),"Behavior state destination missing");break;
        case CombatBehaviorOp::ReadProfileSupport:
            if(i.target<12||i.target>15)throw std::runtime_error("Invalid profile support property");
            break;
        case CombatBehaviorOp::Return:case CombatBehaviorOp::ResetBehavior:case CombatBehaviorOp::WatchPriorityTargets:case CombatBehaviorOp::ClearConditions:
        case CombatBehaviorOp::ReadAttackResult:case CombatBehaviorOp::ReadControlResponseChance:
        case CombatBehaviorOp::ReadActionAvailability:case CombatBehaviorOp::ReadCategory3Availability:
        case CombatBehaviorOp::RequestTargetAction:
        case CombatBehaviorOp::AdvanceStep:case CombatBehaviorOp::SetStep:
        case CombatBehaviorOp::ReadSpecialReadiness:case CombatBehaviorOp::ReadTarget:
        case CombatBehaviorOp::CancelSpecialOrders:case CombatBehaviorOp::ReadHealthPercent:case CombatBehaviorOp::ReadIdentity:
        case CombatBehaviorOp::ReadStateMask:case CombatBehaviorOp::ReadActiveOrder:
        case CombatBehaviorOp::ReadSelectionEligibility:case CombatBehaviorOp::ReadAlternateEligibility:case CombatBehaviorOp::RunSelectionHook:case CombatBehaviorOp::StopMovement:break;
        default:throw std::runtime_error("Invalid native behavior operation");}
    }
    for(const auto& [e,target]:entries_){
        require(e.group<=65535&&e.state<=65535&&e.slot<=65535&&target<instructions_.size(),"Behavior entry outside program");
        switch(e.kind){case CombatBehaviorEntryKind::Step:break;
        case CombatBehaviorEntryKind::ProgramHook:require(e.group==0&&e.state==0&&e.slot<11,"Invalid program behavior hook");break;
        case CombatBehaviorEntryKind::GroupHook:require(e.state==0&&e.slot<2,"Invalid group behavior hook");break;
        case CombatBehaviorEntryKind::StateHook:require(e.slot<3,"Invalid state behavior hook");break;
        default:throw std::runtime_error("Invalid behavior entry kind");}
    }
}
CombatBehaviorRun CombatBehavior::invokeStep(CombatBehaviorState& s,CombatBehaviorShared& h,CombatBehaviorHost& host,uint32_t budget)const{
    return invoke({CombatBehaviorEntryKind::Step,s.selection.group,s.selection.state,s.selection.step},s,h,host,budget);
}
CombatBehaviorRun CombatBehavior::leaveState(CombatBehaviorState& s,CombatBehaviorShared& h,CombatBehaviorHost& host,uint32_t budget)const{
    CombatBehaviorRun result;result.outcome=CombatBehaviorOutcome::Returned;
    if(!s.selectionActive)return result;
    if(s.executingExitHook){s.faulted=true;result.outcome=CombatBehaviorOutcome::Failed;result.diagnostic="Recursive state-exit lifecycle is unsupported";return result;}
    const CombatBehaviorEntry exit{CombatBehaviorEntryKind::StateHook,s.selection.group,s.selection.state,2};
    if(entries_.contains(exit)){
        if(budget==0){s.faulted=true;result.outcome=CombatBehaviorOutcome::BudgetExceeded;result.diagnostic="State-exit instruction budget exhausted";return result;}
        const auto values=h.values,conditions=h.conditions;
        s.executingExitHook=true;result=invoke(exit,s,h,host,budget);
        s.executingExitHook=false;h.values=values;h.conditions=conditions;
        if(result.outcome!=CombatBehaviorOutcome::Returned)return result;
    }
    // Source3d6fec disables control after restoring scratch/condition banks,
    // then releases positive temporary suspension.
    try{host.setActionControl(false);}
    catch(const std::exception& error){s.faulted=true;result.outcome=CombatBehaviorOutcome::Failed;result.diagnostic=error.what();return result;}
    if(s.suspensionFrames>0){s.suspensionFrames=0;s.suspensionLevel=0;}
    return result;
}
CombatBehaviorRun CombatBehavior::resetSelection(CombatBehaviorState& s,CombatBehaviorShared& h,CombatBehaviorHost& host,uint32_t budget,bool stopMovement)const{
    auto result=leaveState(s,h,host,budget);
    if(result.outcome!=CombatBehaviorOutcome::Returned)return result;
    // Preserve-group reset leaves the remembered group unchanged when the
    // current selection is already invalid (source3d86d4 ->3d86f0).
    if(s.selectionActive)s.retainedGroup=int32_t(s.selection.group);
    s.selectionActive=false;s.selection={};s.selectorPending=true;
    s.groupEntryPending=true;s.stateEntryPending=true;
    s.suspensionFrames=0;s.suspensionLevel=0;
    for(auto& value:s.groupValues)value=int32_t(0);
    try{if(stopMovement)host.stopMovement();}
    catch(const std::exception& error){s.faulted=true;result.outcome=CombatBehaviorOutcome::Failed;result.diagnostic=error.what();return result;}
    result.outcome=CombatBehaviorOutcome::Transition;return result;
}
CombatBehaviorRun CombatBehavior::tick(CombatBehaviorState& s,CombatBehaviorShared& h,CombatBehaviorHost& host,float elapsedFrames,uint32_t budget)const{
    CombatBehaviorRun result;result.outcome=CombatBehaviorOutcome::Returned;
    auto fail=[&](CombatBehaviorOutcome outcome,const char* diagnostic){s.faulted=true;result.outcome=outcome;result.diagnostic=diagnostic;return result;};
    if(s.faulted)return fail(CombatBehaviorOutcome::Failed,"Behavior instance is faulted; explicit reset required");
    if(!std::isfinite(elapsedFrames)||elapsedFrames<0||elapsedFrames>4096||budget==0||budget>65536||
       s.suspensionLevel>3||!std::isfinite(s.suspensionFrames))
        return fail(CombatBehaviorOutcome::Failed,"Invalid native behavior tick input");
    if(!s.schedulerStarted){
        s.schedulerStarted=true;s.selectionActive=false;s.selectorPending=true;
        s.groupEntryPending=true;s.stateEntryPending=true;s.retainedGroup=-1;
    }
    bool selectionChanged=false;
    auto run=[&](CombatBehaviorEntry entry,bool optional=true){
        if(!entries_.contains(entry)&&optional)return true;
        if(result.instructions>=budget){fail(CombatBehaviorOutcome::BudgetExceeded,"Combat behavior tick budget exhausted");return false;}
        const auto invocation=invoke(entry,s,h,host,budget-result.instructions);
        result.instructions+=invocation.instructions;result.instruction=invocation.instruction;
        result.groupChanged=result.groupChanged||invocation.groupChanged;
        result.selectionChanged=result.selectionChanged||invocation.selectionChanged;
        selectionChanged=selectionChanged||invocation.selectionChanged;
        if(invocation.outcome==CombatBehaviorOutcome::Transition)result.outcome=CombatBehaviorOutcome::Transition;
        else if(invocation.outcome!=CombatBehaviorOutcome::Returned){result.outcome=invocation.outcome;result.diagnostic=invocation.diagnostic;return false;}
        return true;
    };
    // Source3d6320 evaluates registered conditions before the regular lane.
    // Every response3 uses the override value captured BEFORE this loop;
    // duplicate active registrations are therefore not silently deduplicated.
    const bool previouslyOverridden=s.priorityTargetOverride;
    s.priorityTargetOverride=false;
    for(auto& watch:s.targetWatches){
        if(!watch.active)continue;
        bool present=false;
        try{present=host.hasPriorityTarget();}
        catch(const std::exception& error){s.faulted=true;result.outcome=CombatBehaviorOutcome::Failed;result.diagnostic=error.what();return result;}
        if(present){
            if(!previouslyOverridden){
                const auto reset=resetSelection(s,h,host,budget-result.instructions,false);
                result.instructions+=reset.instructions;result.instruction=reset.instruction;
                if(reset.outcome!=CombatBehaviorOutcome::Transition){result.outcome=reset.outcome;result.diagnostic=reset.diagnostic;return result;}
                result.outcome=CombatBehaviorOutcome::Transition;
            }
            s.priorityTargetOverride=true;watch.everTriggered=true;
        }
        watch.current=present;
    }
    //3d7448..757c: a newly observed incoming interaction invokes hook3 before
    // the regular lane with the same five result cells as the history query.
    try{if(s.suspensionLevel<3){if(const auto event=host.incomingEvent()){
        require(event->ageFrames==0&&event->actor>=-1&&event->kind<=255,"Invalid incoming behavior event");
        h.results[0]=event->value;h.results[1]=event->actor;h.results[2]=int32_t(event->kind);
        h.results[3]=int32_t(0);h.results[4]=event->count;
        if(!run({CombatBehaviorEntryKind::ProgramHook,0,0,3}))return result;
    }}}
    catch(const std::exception& error){s.faulted=true;result.outcome=CombatBehaviorOutcome::Failed;result.diagnostic=error.what();return result;}
    // Source3d77c0..3d7a38 regular lane. The loader swaps the source entry/
    // update pointer positions; native slot0 remains the authored entry hook.
    if(s.suspensionLevel<2){
        if(s.selectorPending){
            s.selectorPending=false;
            if(!run({CombatBehaviorEntryKind::ProgramHook,0,0,1}))return result;
            if(!s.selectionActive){
                s.selection={};s.selectionActive=true;
                if(!entries_.contains({CombatBehaviorEntryKind::Step,0,0,0}))
                    return fail(CombatBehaviorOutcome::Failed,"Default behavior state is absent");
            }
            // Source3d7838 clears the changed-selection flag after selection.
            selectionChanged=false;
        }
        const auto selected=s.selection;
        if(s.groupEntryPending){
            s.groupEntryPending=false;
            if(s.retainedGroup<0||uint32_t(s.retainedGroup)!=selected.group){
                s.targetWatches={};s.priorityTargetOverride=false;
                if(!run({CombatBehaviorEntryKind::GroupHook,selected.group,0,0}))return result;
            }
        }
        if(!selectionChanged){
            if(s.suspensionLevel==0){
                if(s.stateEntryPending){
                    s.stateEntryPending=false;
                    if(!run({CombatBehaviorEntryKind::StateHook,selected.group,selected.state,0}))return result;
                }
                if(!selectionChanged&&!run({CombatBehaviorEntryKind::Step,selected.group,selected.state,selected.step},false))return result;
            }
            if(!selectionChanged){
                if(!run({CombatBehaviorEntryKind::StateHook,selected.group,selected.state,1}))return result;
                // Source does not re-check the changed flag between these
                // two update hooks: the old group's update still executes.
                if(!run({CombatBehaviorEntryKind::GroupHook,selected.group,0,1}))return result;
            }
        }
        if(!run({CombatBehaviorEntryKind::ProgramHook,0,0,0}))return result;
    }
    try{host.advanceMovementController(elapsedFrames);host.advanceActionControl();}
    catch(const std::exception& error){s.faulted=true;result.outcome=CombatBehaviorOutcome::Failed;result.diagnostic=error.what();return result;}
    if(s.suspensionFrames>0){
        s.suspensionFrames-=elapsedFrames;
        if(s.suspensionFrames<=0)s.suspensionLevel=0;
    }
    if(s.suspensionLevel==0){
        const auto& wait=s.singleValue[0];
        if(std::holds_alternative<CombatBehaviorBits>(wait))return fail(CombatBehaviorOutcome::Failed,"Bitfield cannot be a behavior wait timer");
        const float value=std::holds_alternative<int32_t>(wait)?float(std::get<int32_t>(wait)):std::get<float>(wait);
        const float next=value-elapsedFrames;
        if(!std::isfinite(next))return fail(CombatBehaviorOutcome::Failed,"Invalid behavior wait timer");
        s.singleValue[0]=next;
    }
    return result;
}
CombatBehaviorRun CombatBehavior::invoke(const CombatBehaviorEntry& entry,CombatBehaviorState& s,CombatBehaviorShared& h,CombatBehaviorHost& host,uint32_t budget)const{
    CombatBehaviorRun result;
    auto fail=[&](CombatBehaviorOutcome outcome,std::string diagnostic){s.faulted=true;result.outcome=outcome;result.diagnostic=std::move(diagnostic);return result;};
    if(s.faulted)return fail(CombatBehaviorOutcome::Failed,"Behavior instance is faulted; explicit reset required");
    if(budget==0||budget>65536)return fail(CombatBehaviorOutcome::Failed,"Invalid behavior invocation budget");
    const auto found=entries_.find(entry);if(found==entries_.end())return fail(CombatBehaviorOutcome::Failed,"Missing behavior entry");
    uint32_t pc=found->second;
    struct NestedFrame {uint32_t returnInstruction;std::array<CombatBehaviorValue,8> values,conditions;int32_t selection=-1;};
    std::optional<NestedFrame> nested;
    auto restoreNested=[&](){if(nested){h.values=nested->values;h.conditions=nested->conditions;nested.reset();}};
    auto finishNested=[&](){
        require(nested.has_value(),"Missing native nested behavior frame");const auto frame=*nested;
        restoreNested();
        if(frame.selection>=0)host.applyActionSelection(frame.selection);
        const auto selected=host.selectedAction();require(selected>=0,"Invalid host selected-action identity");
        h.results[0]=int32_t(selected!=0);pc=frame.returnInstruction;
    };
    try{
        while(result.instructions<budget){
            result.instruction=pc;require(pc<instructions_.size(),"Behavior fell through end of program");
            const auto& i=instructions_[pc];++result.instructions;
            switch(i.operation){
            case CombatBehaviorOp::Return:
                if(nested){finishNested();continue;}
                result.outcome=CombatBehaviorOutcome::Returned;return result;
            case CombatBehaviorOp::ResetBehavior:{
                require(!nested&&!s.executingExitHook,"Nested reset lifecycle is unsupported");
                // Source op1 ->3d86a0(preserve-group=true), then stopMovement.
                // It does NOT set the scheduler's changed-selection bit.
                const auto reset=resetSelection(s,h,host,budget-result.instructions,true);
                result.instructions+=reset.instructions;result.outcome=reset.outcome;result.diagnostic=reset.diagnostic;
                if(reset.outcome!=CombatBehaviorOutcome::Transition)result.instruction=reset.instruction;
                return result;}
            case CombatBehaviorOp::AdvanceStep:case CombatBehaviorOp::SetStep:case CombatBehaviorOp::SetState:case CombatBehaviorOp::SetStateIndexed:{
                require(!nested&&!s.executingExitHook,"Nested state-transition hook lifecycle is unresolved");
                auto selection=s.selection;
                if(i.operation==CombatBehaviorOp::SetState){selection={i.group,i.state,0};}
                else if(i.operation==CombatBehaviorOp::SetStateIndexed){
                    const int64_t group=int64_t(i.group)+integer(read(s,h,i.lhs));const auto state=integer(read(s,h,i.rhs));
                    // Invalid source indices report an error before clamping.
                    // The native core fails closed until that error policy is
                    // explicitly requested; valid authored destinations match.
                    require(group>=0&&group<=65535&&state>=0&&state<=65535,"Indexed behavior transition out of range");
                    selection={uint32_t(group),uint32_t(state),0};
                }
                else selection.step=i.operation==CombatBehaviorOp::AdvanceStep?selection.step+1:i.step;
                require(entries_.contains({CombatBehaviorEntryKind::Step,selection.group,selection.state,selection.step}),"Behavior transition destination missing");
                const bool stateCommand=i.operation==CombatBehaviorOp::SetState||i.operation==CombatBehaviorOp::SetStateIndexed;
                if(stateCommand){
                    const auto cleanup=leaveState(s,h,host,budget-result.instructions);result.instructions+=cleanup.instructions;
                    if(cleanup.outcome!=CombatBehaviorOutcome::Returned){result.instruction=cleanup.instruction;return fail(cleanup.outcome,cleanup.diagnostic);}
                }
                result.groupChanged=!s.selectionActive||selection.group!=s.selection.group;
                // Source3d9cd0..3d9d1c clears group cells only on group change.
                if(result.groupChanged)for(auto& value:s.groupValues)value=int32_t(0);
                if(stateCommand){s.groupEntryPending=s.groupEntryPending||result.groupChanged;s.stateEntryPending=true;result.selectionChanged=true;}
                s.selectionActive=true;s.selection=selection;result.outcome=CombatBehaviorOutcome::Transition;return result;}
            case CombatBehaviorOp::Assign:write(s,h,i.destination,read(s,h,i.rhs));break;
            case CombatBehaviorOp::BitwiseAnd:case CombatBehaviorOp::BitwiseOr:{
                auto& target=access(s,h,i.destination);require(!std::holds_alternative<float>(target),"Float-to-integer bitwise rounding is unresolved");
                const auto left=rawBits(target),right=std::bit_cast<uint32_t>(integer(read(s,h,i.rhs)));
                target=std::bit_cast<int32_t>(i.operation==CombatBehaviorOp::BitwiseAnd?left&right:left|right);break;}
            case CombatBehaviorOp::Add:case CombatBehaviorOp::Subtract:{
                auto& target=access(s,h,i.destination);const auto a=std::bit_cast<uint32_t>(integer(target));
                const auto b=std::bit_cast<uint32_t>(integer(read(s,h,i.rhs)));
                target=std::bit_cast<int32_t>(i.operation==CombatBehaviorOp::Add?a+b:a-b);break;}
            case CombatBehaviorOp::LookupResult:{const auto index=integer(read(s,h,i.lhs));
                require(index>=0&&uint32_t(index)<i.lookup.size(),"Behavior lookup index out of range");h.results[0]=i.lookup[size_t(index)];break;}
            case CombatBehaviorOp::Compare:write(s,h,i.destination,int32_t(compare(i.comparison,read(s,h,i.lhs),read(s,h,i.rhs))));break;
            case CombatBehaviorOp::Branch:{const bool condition=integer(read(s,h,i.lhs))!=0;if(condition!=i.invert){pc=i.target;continue;}break;}
            case CombatBehaviorOp::RandomResult:{const auto low=integer(read(s,h,i.lhs)),high=integer(read(s,h,i.rhs));
                require(low<=high,"Invalid behavior random range");const auto value=low==high?low:host.randomInteger(low,high);
                require(value>=low&&(value<high||low==high),"Behavior host returned out-of-range random value");h.results[0]=value;break;}
            case CombatBehaviorOp::ReadSpecialReadiness:{const auto value=host.readSpecialReadinessPercent();
                require(value>=0&&value<=100,"Behavior host returned invalid readiness percentage");h.results[0]=value;break;}
            case CombatBehaviorOp::ReadActionStatus:{const auto status=i.actorScope==CombatBehaviorActorScope::CurrentTarget?host.readTargetActionStatus():host.readActionStatus();h.results[0]=status.authoredState;h.results[1]=status.variant;h.results[2]=int32_t(status.ready);break;}
            case CombatBehaviorOp::ReadTarget:{const auto target=host.readTarget();require(target>=-1,"Behavior host returned invalid target");h.results[0]=target;break;}
            case CombatBehaviorOp::RequestSpecialAttack:{const auto parameter=integer(read(s,h,i.rhs));
                require(parameter==0,"Nonzero source attack scalar is outside the certified native form");
                host.stopMovement();h.results[0]=int32_t(host.requestSpecialAttack(0));break;}
            case CombatBehaviorOp::RequestAttack:{const auto selector=integer(read(s,h,i.rhs));
                require(selector>=0,"Negative behavior attack selector");host.stopMovement();
                if(selector==106)h.results[0]=int32_t(host.requestSpecialAttack(0));
                else if(selector<100||selector==103||selector==108)h.results[0]=int32_t(host.requestNormalAttack(selector));
                else return fail(CombatBehaviorOutcome::Unsupported,"Native attack selector dispatch is unresolved");
                break;}
            case CombatBehaviorOp::CancelSpecialOrders:host.cancelSpecialAttackOrders();break;
            case CombatBehaviorOp::ReadHealthPercent:{const auto value=host.readHealthPercent();require(value>=0&&value<=100,"Behavior host returned invalid health percentage");h.results[0]=value;break;}
            case CombatBehaviorOp::ReadIdentity:{const auto value=host.readIdentity();require(value.actor>=0&&value.instance>=0&&value.instance<=255,"Behavior host returned invalid identity");
                h.results[0]=value.actor;h.results[1]=value.instance;break;}
            case CombatBehaviorOp::ReadStateMask:h.results[0]=host.readStateMask();break;
            case CombatBehaviorOp::ReadActiveOrder:{const auto order=host.readActiveOrder();require(order.kind>=0&&order.kind<31&&order.target>=-1,"Behavior host returned invalid active order");
                h.results[0]=order.kind;h.results[1]=order.target;break;}
            case CombatBehaviorOp::ReadSelectionEligibility:{const auto selected=host.selectedAction();require(selected>=0,"Invalid host selected-action identity");
                h.results[0]=int32_t(selected==0&&host.canSelectAction());break;}
            case CombatBehaviorOp::ReadAlternateEligibility:h.results[0]=int32_t(host.canBeginAlternateAction());break;
            case CombatBehaviorOp::RunSelectionHook:{
                require(!nested&&!s.executingExitHook,"Recursive source selection hooks are unsupported");
                nested=NestedFrame{pc+1,h.values,h.conditions,-1};
                const auto hook=entries_.find({CombatBehaviorEntryKind::ProgramHook,0,0,10});
                if(hook==entries_.end())finishNested();else pc=hook->second;
                continue;}
            case CombatBehaviorOp::StageActionSelection:{
                require(nested.has_value(),"Action selection requires a nested selection hook");
                const auto selection=integer(read(s,h,i.rhs));require(selection>=0&&selection<11,"Invalid staged action selection");nested->selection=selection;break;}
            case CombatBehaviorOp::RequestMovement:{
                const auto mode=integer(read(s,h,i.movement[0]));
                auto numeric=[&](const CombatBehaviorOperand& operand){const auto value=read(s,h,operand);
                    return std::holds_alternative<int32_t>(value)?float(std::get<int32_t>(value)):std::get<float>(value);};
                const float scalar=numeric(i.movement[1]),angle=numeric(i.movement[2]);
                auto target=integer(read(s,h,i.movement[3]));const auto flags=integer(read(s,h,i.movement[4]));
                require(mode>=0&&mode<5&&scalar>=0&&std::isfinite(scalar)&&std::isfinite(angle),"Invalid native behavior movement request");
                // Literal-3 is current target; register values are already
                // native IDs and must never be reinterpreted as source IDs.
                if(std::holds_alternative<CombatBehaviorValue>(i.movement[3].value)){
                    require(target==-3,"Unresolved literal movement target");target=host.readTarget();}
                require(target>=0,"Native movement target unresolved");
                host.requestMovement(mode,scalar,angle,target,std::bit_cast<uint32_t>(flags));break;
            }
            case CombatBehaviorOp::StopMovement:host.stopMovement();break;
            case CombatBehaviorOp::FaceCurrentTarget:{const auto value=read(s,h,i.rhs);
                const float degrees=std::holds_alternative<int32_t>(value)?float(std::get<int32_t>(value)):std::get<float>(value);
                const auto target=i.invert?host.readTarget():integer(read(s,h,i.lhs));
                require(std::isfinite(degrees)&&target>=0,"Invalid facing offset/target");host.faceTarget(degrees,target);break;}
            case CombatBehaviorOp::SetActionControl:host.setActionControl(integer(read(s,h,i.rhs))!=0);break;
            case CombatBehaviorOp::RequestTargetAction:host.requestTargetAction();break;
            case CombatBehaviorOp::WatchPriorityTargets:
                for(auto& watch:s.targetWatches)if(!watch.active){watch={true,false,false};break;}
                break;
            case CombatBehaviorOp::ClearConditions:s.targetWatches={};s.priorityTargetOverride=false;break;
            case CombatBehaviorOp::QueryTargets:{
                std::optional<int32_t> origin;
                if(i.query.sharedOrigin){origin=integer(read(s,h,CombatBehaviorOperand{CombatBehaviorRegister{CombatBehaviorBank::SharedValues,0}}));
                    require(*origin>=-1,"Shared target origin is not a native handle");}
                auto query=i.query;if(query.filter==CombatBehaviorTargetFilter::Status)query.statusMask=std::bit_cast<uint32_t>(integer(read(s,h,i.rhs)));
                const auto targets=host.queryTargets(query,origin);
                for(const auto target:targets)require(target>=-1,"Target query returned invalid native handle");
                for(size_t index=0;index<targets.size();++index)h.results[index]=targets[index];
                break;}
            case CombatBehaviorOp::AssignTarget:{const auto target=integer(read(s,h,i.rhs));require(target>=-1,"Target assignment is not a native handle");
                h.results[0]=int32_t(host.assignTarget(target,s.priorityTargetOverride));break;}
            case CombatBehaviorOp::ReadTargetGap:{auto target=integer(read(s,h,i.rhs));
                if(std::holds_alternative<CombatBehaviorValue>(i.rhs.value)&&target==-3)target=host.readTarget();
                require(target>=0,"Target gap requires a native handle");
                const auto gap=host.targetSurfaceGap(target);require(std::isfinite(gap),"Target gap is not finite");h.results[0]=gap;break;}
            case CombatBehaviorOp::ReadActionAvailability:{const auto mode=host.readActionAvailabilityMode();require(mode>=0&&mode<=3,"Invalid profile availability mode");h.results[0]=mode;break;}
            case CombatBehaviorOp::ReadCategory3Availability:h.results[0]=int32_t(host.hasCategory3Action());break;
            case CombatBehaviorOp::ReadProfileSupport:h.results[0]=host.readProfileSupport(i.target);break;
            case CombatBehaviorOp::ReadAttackResult:h.results[0]=host.readAttackResult();break;
            case CombatBehaviorOp::ReadTeamInfo:{const auto info=host.teamInfo(i.actorScope);
                for(unsigned n=0;n<3;++n)h.results[n]=info[n];h.results[4]=info[3];break;}
            case CombatBehaviorOp::ReadControlResponseChance:h.results[0]=host.readControlResponseChance(i.invert);break;
            case CombatBehaviorOp::ReadSameTeam:h.results[0]=int32_t(host.sameTeam(integer(read(s,h,i.rhs))));break;
            case CombatBehaviorOp::RaiseComboChance:{const auto value=integer(read(s,h,i.rhs));
                require(value>=0&&value<=100,"Invalid native combo probability");host.raiseComboChance(uint8_t(value));break;}
            case CombatBehaviorOp::ReadActionMetric:h.results[0]=host.readActionMetric(i.actorScope);break;
            case CombatBehaviorOp::ReadInteractionHistory:{
                const auto record=host.readInteractionHistory(i.actorScope);
                require(record.actor>=-1&&record.kind<=255&&std::isfinite(record.ageFrames),"Invalid behavior interaction history");
                // EE CVT.W.S is truncation with signed saturation, not the
                // host cast's undefined out-of-range behavior. The source
                // initial self-age is2^31 and therefore becomes INT_MAX.
                const auto age=record.ageFrames>=2147483648.f?INT32_MAX:
                    record.ageFrames<=-2147483648.f?INT32_MIN:int32_t(record.ageFrames);
                h.results[0]=record.value;h.results[1]=record.actor;h.results[2]=int32_t(record.kind);
                h.results[3]=age;h.results[4]=record.count;break;}
            case CombatBehaviorOp::ValidateActionChoice:{const auto selector=integer(read(s,h,i.rhs));
                if(selector!=103&&selector!=108&&selector!=106)return fail(CombatBehaviorOutcome::Unsupported,"Action-choice selector adapter is unresolved");
                const bool valid=host.validateActionChoice(selector==106?CombatBehaviorActionChoice::Special:selector==103?CombatBehaviorActionChoice::Category3:CombatBehaviorActionChoice::Primary);
                h.results[0]=int32_t(valid?selector:0);h.results[1]=int32_t(valid);break;}
            case CombatBehaviorOp::Unsupported:restoreNested();return fail(CombatBehaviorOutcome::Unsupported,i.diagnostic);
            }
            ++pc;
        }
        result.instruction=pc;restoreNested();return fail(CombatBehaviorOutcome::BudgetExceeded,"Combat behavior instruction budget exhausted");
    }catch(const std::exception& error){restoreNested();return fail(CombatBehaviorOutcome::Failed,error.what());}
}
}
