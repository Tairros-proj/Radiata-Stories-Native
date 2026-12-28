#include "runtime/radiata_audio_synthesis.h"
#include "runtime/radiata_movie_resource.h"
#if __has_include("radiata_synthesis_kernel.cpp") && defined(_M_X64)
#include "offline_csi.h"
#endif
#include <fstream>
#include <iostream>
#include <vector>

namespace {
void word(std::ostream& out,uint32_t value){for(unsigned i=0;i<4;++i)out.put(char(value>>(i*8)));}
void newFile(const std::filesystem::path& path){if(std::filesystem::exists(path))throw std::runtime_error("Refusing to overwrite media asset");}
void music(const std::filesystem::path& source,const std::filesystem::path& target,bool general=false){
    newFile(target);std::ifstream in(source,std::ios::binary);if(!in)throw std::runtime_error("Cannot open source CSI");
    radiata::audio::CsiSynthesis synthesis;std::vector<int16_t> samples;uint64_t loopStart=0;bool first=true,looping=true;
    radiata::audio::CsiStream stream([&](const auto& format,const auto& frame,std::stop_token){
        if(first){
            if(!general&&(format.rateField!=0x889d9||format.loopStartFrame<1))throw std::runtime_error("Uncharacterized title music format");
            // Music in the working mixer retains the initial synthesis block,
            // including tiny priming values. Do not replace it with silence or
            // apply the movie track's initial trim to this different use case.
            looping=format.loopStartFrame!=0;loopStart=looping?uint64_t(format.loopStartFrame-1)*1024:0;
            if(general&&looping)loopStart+=format.startTrim;first=false;
        }
        auto musicFormat=format;musicFormat.startTrim=0;
        auto pcm=synthesis.decode(musicFormat,frame,12402);samples.insert(samples.end(),pcm.begin(),pcm.end());
    });
    std::array<uint8_t,4096> buffer;
    while(in){in.read(reinterpret_cast<char*>(buffer.data()),buffer.size());stream.feed(std::span(buffer).first(size_t(in.gcount())));}
    if(in.bad())throw std::runtime_error("CSI input read failed");stream.finish();
    if(!stream.complete()||samples.empty()||(looping&&loopStart>=samples.size()/2)||samples.size()>32000000)throw std::runtime_error("Invalid decoded music");
    const auto bytes=uint32_t(samples.size()*2);std::ofstream out(target,std::ios::binary);
    out.write("RIFF",4);word(out,bytes+(looping?104:36));out.write("WAVEfmt ",8);word(out,16);word(out,0x20001);word(out,48000);word(out,192000);word(out,0x100004);
    if(looping){out.write("smpl",4);word(out,60);word(out,0);word(out,0);word(out,20833);word(out,60);word(out,0);word(out,0);word(out,0);word(out,1);word(out,0);
        word(out,0);word(out,0);word(out,uint32_t(loopStart));word(out,uint32_t(samples.size()/2-1));word(out,0);word(out,0);}
    out.write("data",4);word(out,bytes);out.write(reinterpret_cast<char*>(samples.data()),bytes);out.close();if(!out)throw std::runtime_error("WAV write failed");
    std::cout<<"music_source_decoded frames="<<samples.size()/2<<" loop_start="<<loopStart<<" gain=12402\n";
}
void movie(const std::filesystem::path& source,const std::filesystem::path& target){
    newFile(target);std::ifstream in(source,std::ios::binary);std::ofstream out(target,std::ios::binary);if(!in||!out)throw std::runtime_error("Cannot open movie files");
    std::array<uint8_t,65536> buffer;uint64_t offset=0;
    while(in){in.read(reinterpret_cast<char*>(buffer.data()),buffer.size());const auto count=size_t(in.gcount());if(!count)break;
        if(count%2048)throw std::runtime_error("Movie resource is not sector aligned");auto bytes=std::span(buffer).first(count);
        radiata::movie::decodeResourceBlocks(bytes,offset,radiata::movie::slus21262MovieKey);
        if(!offset&&(bytes[0]||bytes[1]||bytes[2]!=1||bytes[3]!=0xba))throw std::runtime_error("Movie resource/key mismatch");
        out.write(reinterpret_cast<const char*>(bytes.data()),count);offset+=count;
    }
    if(in.bad())throw std::runtime_error("Movie source read failed");out.close();if(!out)throw std::runtime_error("Movie export failed");
    std::cout<<"movie_source_decoded bytes="<<offset<<" transcode=false\n";
}
}
int main(int argc,char** argv){try{
    if(argc!=4)throw std::runtime_error("usage: radiata_export_media music|story-music|movie SOURCE NEW-OUTPUT");
    const std::string mode=argv[1];if(mode=="music"||mode=="story-music")music(argv[2],argv[3],mode=="story-music");else if(mode=="movie")movie(argv[2],argv[3]);else throw std::runtime_error("Unknown export mode");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
