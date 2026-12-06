#pragma once
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace micfilter::cli {
// Choices remembered between launches. Plain "key=value" text in the user's own folder.
struct Config {
    std::string microphone;      // device name, only to preselect it next time
    unsigned voice=0;            // 0 Natural, 1 Clear, 2 Broadcast, 3 Deep
    unsigned silencePermille=0;  // 0 Off, 600 Balanced, 850 Strict
    unsigned wetPermille=1000;   // 1000 = 0% original sound, 850 = 15%
    // Linux: the default microphone before MicFilter's virtual one replaced it. Kept only while
    // the virtual microphone exists, so a run that was force-closed can put it back next time.
    std::string previousDefaultSource;
};
inline std::filesystem::path configDirectory(){
    const char* home=std::getenv("HOME");
#if defined(__APPLE__)
    return std::filesystem::path(home?home:".")/"Library"/"Application Support"/"MicFilter";
#else
    const char* xdg=std::getenv("XDG_CONFIG_HOME");
    if(xdg&&*xdg)return std::filesystem::path(xdg)/"micfilter";
    return std::filesystem::path(home?home:".")/".config"/"micfilter";
#endif
}
inline unsigned boundedNumber(const std::string& text,unsigned fallback,unsigned maximum){
    try{const unsigned long value=std::stoul(text);return value<=maximum?static_cast<unsigned>(value):fallback;}
    catch(...){return fallback;}
}
// Drops control characters and surrounding spaces, so a value always stays on one line.
inline std::string cleanValue(const std::string& text){
    std::string result;
    for(const unsigned char c:text)if(!std::iscntrl(c))result+=static_cast<char>(c);
    const auto first=result.find_first_not_of(' '),last=result.find_last_not_of(' ');
    return first==std::string::npos?std::string():result.substr(first,last-first+1);
}
inline Config loadConfig(const std::filesystem::path& directory=configDirectory()){
    Config config;std::ifstream file(directory/"config");std::string line;
    while(std::getline(file,line)){
        const auto split=line.find('=');if(split==std::string::npos)continue;
        const auto key=line.substr(0,split),value=line.substr(split+1);
        if(key=="microphone")config.microphone=value;
        else if(key=="voice")config.voice=boundedNumber(value,0,3);
        else if(key=="silence"){const auto v=boundedNumber(value,0,1000);config.silencePermille=(v==600||v==850)?v:0;}
        else if(key=="original")config.wetPermille=boundedNumber(value,0,1000)==150?850:1000;
        else if(key=="previous_default_source")config.previousDefaultSource=cleanValue(value);
    }
    return config;
}
// Writes a temporary file beside the settings and renames it over them, so a crash or a full
// disk mid-write leaves the previous settings intact instead of a cut-off file.
inline bool saveConfig(const Config& config,const std::filesystem::path& directory=configDirectory()){
    std::error_code error;std::filesystem::create_directories(directory,error);
    const auto target=directory/"config";
    auto temporary=target;temporary+=".tmp."+std::to_string(getpid());
    bool written=false;
    {
        std::ofstream file(temporary,std::ios::trunc);
        if(file){
            file<<"microphone="<<config.microphone<<"\nvoice="<<config.voice<<"\nsilence="<<config.silencePermille
                <<"\noriginal="<<(config.wetPermille==850?150:0)<<"\n";
            const auto previous=cleanValue(config.previousDefaultSource);
            if(!previous.empty())file<<"previous_default_source="<<previous<<"\n";
            file.flush();written=file.good();file.close();written=written&&!file.fail();
        }
    }
    if(written){std::filesystem::rename(temporary,target,error);written=!error;}
    if(!written)std::filesystem::remove(temporary,error);
    return written;
}
// Records (or, with an empty name, forgets) the default microphone to restore later.
inline bool rememberPreviousSource(const std::string& source,const std::filesystem::path& directory=configDirectory()){
    auto config=loadConfig(directory);const auto value=cleanValue(source);
    if(config.previousDefaultSource==value)return true;
    config.previousDefaultSource=value;return saveConfig(config,directory);
}
}
