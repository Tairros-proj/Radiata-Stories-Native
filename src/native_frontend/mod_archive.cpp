#include "mod_archive.h"
#include <miniz.h>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace radiata::frontend {
namespace {
constexpr size_t MiB=1024*1024;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}

// Restrict the internal namespace instead of normalizing aliases. On Windows
// two spellings of one file can otherwise look like different authoring inputs.
std::string memberKey(std::string_view name){
    if(name.ends_with('/'))name.remove_suffix(1);
    std::string key(name);
    for(char& c:key){
        check(c>=32&&c<=126&&std::string_view("\\:\"*?<>|").find(c)==std::string_view::npos,
              "Unsafe mod ZIP member name");
        if(c>='A'&&c<='Z')c=char(c-'A'+'a');
    }
    for(;;){
        const auto separator=name.find('/');
        const auto part=name.substr(0,separator);
        check(!part.empty()&&part.back()!='.'&&part.back()!=' ',"Unsafe mod ZIP path");
        if(separator==name.npos)break;
        name.remove_prefix(separator+1);
    }
    return key;
}
}
struct ModArchive::Reader {
    std::vector<uint8_t> bytes;
    mz_zip_archive zip{};
    struct Entry {mz_uint index;size_t size;};
    std::map<std::string,Entry> files;
    ~Reader(){if(zip.m_pState)mz_zip_reader_end(&zip);}
};
ModArchive::~ModArchive()=default;

ModArchive::ModArchive(const std::filesystem::path& path):reader_(std::make_unique<Reader>()){
    namespace fs=std::filesystem;
    check(fs::is_regular_file(fs::symlink_status(path)),"Mod ZIP must be a regular file");
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    const std::streamoff length=file.tellg();
    check(length>=22&&length<=64*std::streamoff(MiB),"Unreadable or oversized mod ZIP");
    auto& bytes=reader_->bytes;
    bytes.resize(size_t(length));
    check(bool(file.seekg(0).read(reinterpret_cast<char*>(bytes.data()),length)),"Truncated mod ZIP");
    auto& zip=reader_->zip;
    check(mz_zip_reader_init_mem(&zip,bytes.data(),bytes.size(),MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY),
          "Invalid mod ZIP directory");
    const auto count=mz_zip_reader_get_num_files(&zip);
    check(count&&count<=256&&!mz_zip_is_zip64(&zip),"Expected 1-256 ordinary ZIP entries");
    uint64_t total=0;
    std::set<std::string> keys;
    for(mz_uint i=0;i<count;++i){
        mz_zip_archive_file_stat stat{};
        check(mz_zip_reader_file_stat(&zip,i,&stat)&&stat.m_is_supported&&
              (stat.m_bit_flag&~0x080eu)==0,"Unsupported mod ZIP encoding");
        const auto mode=(stat.m_external_attr>>16)&0170000u;
        check(!mode||mode==0100000u||mode==0040000u,"Links and special files not allowed in mods");
        const std::string name=stat.m_filename;
        check(name.size()<=240&&name.size()+1==mz_zip_reader_get_filename(&zip,i,nullptr,0),
              "Truncated mod ZIP member name");
        check(keys.insert(memberKey(name)).second,"Duplicate mod ZIP member");
        check(stat.m_uncomp_size<=32*MiB&&stat.m_comp_size<=bytes.size()&&
              stat.m_local_header_ofs<zip.m_central_directory_file_ofs&&
              stat.m_comp_size<=zip.m_central_directory_file_ofs-stat.m_local_header_ofs&&
              (!stat.m_uncomp_size||stat.m_comp_size)&&
              (stat.m_method||stat.m_comp_size==stat.m_uncomp_size),"Invalid mod ZIP member size");
        total+=stat.m_uncomp_size;
        check(total<=96*MiB,"Oversized expanded mod ZIP");
        check(mz_zip_validate_file(&zip,i,MZ_ZIP_FLAG_VALIDATE_HEADERS_ONLY),"Inconsistent mod ZIP headers");
        if(stat.m_is_directory){
            check(name.ends_with('/')&&!stat.m_uncomp_size,"Invalid mod ZIP directory");
            continue;
        }
        check(stat.m_uncomp_size||!stat.m_crc32,"Invalid empty mod ZIP member");
        reader_->files.emplace(name,Reader::Entry{i,size_t(stat.m_uncomp_size)});
    }
}

std::vector<uint8_t> ModArchive::read(const std::string& entry)const{
    const auto it=reader_->files.find(entry);
    check(it!=reader_->files.end(),"Missing mod ZIP member");
    const auto [index,size]=it->second;
    std::vector<uint8_t> result(size);
    uint8_t empty=0;
    check(mz_zip_reader_extract_to_mem(&reader_->zip,index,size?result.data():&empty,size,0),
          "Corrupt mod ZIP member");
    return result;
}
}
