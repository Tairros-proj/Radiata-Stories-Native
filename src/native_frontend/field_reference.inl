// Opt-in diagnostics in the existing launcher log, not a separate save format.
// Only explicitly stored flags and script-assigned shifts are observations.
void StoryScene::traceField(const scene::Frame& frame,uint64_t tick)const{
    const auto& f=*field_;
    const auto& progress=f.progress();
    if(tick%12 && tick!=f.arrived() && !f.shotCamera_ && !f.encounter())return;
    const auto& c=progress.clock;
    std::ostringstream out;
    out<<"REFERENCE {\"source\":\"native\",\"tick\":"<<tick<<",\"map\":"<<f.map()
       <<",\"cue\":"<<f.cue_<<",\"day\":"<<c[0]<<",\"clock\":"<<((c[1]*60+c[2])*60+c[3])*60+c[4]
       <<",\"party\":[1";
    for(auto id:services_.companions)out<<','<<id;
    out<<"],\"flags\":{";
    bool comma=false;
    for(auto [id,value]:progress.counters){
        if(id<FieldProgress::storyKey(0)||id>FieldProgress::storyKey(8191)||value>1)continue;
        if(comma)out<<',';
        out<<'"'<<(id&8191)<<"\":"<<value;
        comma=true;
    }
    out<<"},\"routines\":{";
    comma=false;
    for(auto [id,shift]:services_.schedules){
        if(shift.second!=5)continue;
        if(comma)out<<',';
        out<<'"'<<id<<"\":"<<shift.first;
        comma=true;
    }
    out<<"},\"actors\":[";
    comma=false;
    for(size_t i=0;i<world_.nodes.size();++i){
        const auto& node=world_.nodes[i];
        if(!frame.nodes[i].visible||node.parent>=0||!node.name.starts_with("Actor/"))continue;
        const auto id=std::strtoul(node.name.c_str()+6,nullptr,10);
        if(!id||id>304)continue; // comparable person IDs only; no props or battle slots
        const auto& m=frame.hierarchy[i];
        if(comma)out<<',';
        out<<'['<<id<<','<<std::lround(m[12])<<','<<std::lround(m[14])<<",0]";
        comma=true;
    }
    out<<']';
    auto v=f.vibration_.sample(double(tick));
    auto vec=[&](const char* key,const scene::Vec3& p){
        out<<",\""<<key<<"\":["<<p[0]<<','<<p[1]<<','<<p[2]<<']';
    };
    out<<",\"shake_active\":"<<v.active;
    vec("shake_eye",v.eye);vec("shake_target",v.target);
    const auto eye=f.camera();
    const auto& a=frame.nodes[eye].world;
    const auto& b=frame.nodes[world_.nodes[eye].cameraTarget].world;
    const float x=b[12]+v.target[0]-a[12]-v.eye[0],z=b[14]+v.target[2]-a[14]-v.eye[2];
    const auto d=std::hypot(x,z);
    if(d>.001f){
        const auto dx=std::lround(x*1000/d),dz=std::lround(z*1000/d);
        out<<",\"camera\":["<<dz<<','<<-dx<<','<<dx<<','<<dz<<']';
    }
    out<<"}\n";
    std::cout<<out.str();
}
