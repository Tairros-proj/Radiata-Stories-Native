#pragma once
#include "script.h"
#include <map>

namespace radiata::scene {
struct DialogueActor {uint32_t character=0,variant=0;};
struct DialogueCue {enum class Kind:uint32_t{Voice,Expression};Kind kind;std::array<uint32_t,3> arguments;};
struct DialoguePage {uint32_t id;DialogueActor speaker;std::string text;std::vector<DialogueCue> cues;};
class DialogueCatalog {
public:
    explicit DialogueCatalog(const std::filesystem::path &path);
    std::map<uint32_t,DialoguePage> pages;
};
// The event owns page completion. This is a request service, NOT an invented
// duration for the source's wait controls. Voice/expression consumers must be
// present before begin; unknown cues or absent assets are fatal, never no-ops.
struct DialogueHost {
    virtual ~DialogueHost()=default;
    virtual void validate(const DialoguePage &page)=0;
    virtual void cue(const DialogueCue &cue,double tick)=0;
    virtual bool voiceBusy()const=0;
    virtual bool voicePending()const{return false;} // Submitted, callback has not accepted this generation yet.
    virtual void cancelVoice()=0;
};
class DialogueService {
public:
    DialogueService(const DialogueCatalog &catalog,DialogueHost &host):catalog_(catalog),host_(host){}
    void begin(uint32_t id,double tick);
    bool complete(); // Explicit event acknowledgement; voice must have drained.
    void cancel();
    const DialoguePage *page()const{return current_;}
    bool busy()const{return current_!=nullptr;}
private:
    const DialogueCatalog &catalog_;DialogueHost &host_;const DialoguePage *current_=nullptr;
};
// Adapter composes dialogue with the existing movie/audio service owner.
// It does not take ownership of or alter the working title/movie/audio paths.
class StoryServices : public ScriptHost {
public:
    StoryServices(ScriptHost &other,DialogueService &dialogue):other_(other),dialogue_(dialogue){}
    void request(const std::string &service,std::span<const int32_t> args,double tick)override;
    bool busy(const std::string &service,uint32_t selector,double tick)override;
    int32_t query(const std::string& service,uint32_t selector,double tick)override{return other_.query(service,selector,tick);}
private:ScriptHost &other_;DialogueService &dialogue_;
};
}
