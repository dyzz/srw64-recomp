#pragma once
// The intro text pages (@intro:<resource>) a locale standing on another (Hong Kong on
// Taiwan, Korean on English) starts from when load_text lays the text again
// (native_dialogue.cpp), with or without prepared data (src/native/app/console_data.cpp).
#include <map>
#include <string>

namespace srw64::dialogue {
using Pages=std::map<std::string,std::map<std::string,std::string>>;   // locale -> key -> page

// The fallback's pages as they are now, under the locale's own. Prepared data holds the
// locale's own pages, already laid over the fallback's, and has no files to read them
// again; a prepared page the same as the fallback's prepared one was the fallback's, and
// takes the fallback's update or override instead.
inline void stand_on(Pages& pages,const Pages& prepared,const std::string& locale,const std::string& fallback) {
    auto own=std::move(pages[locale]);
    const auto was=prepared.find(fallback);
    pages[locale]=pages[fallback];
    for(auto& [key,text]:own) {
        if(was!=prepared.end()) {
            const auto same=was->second.find(key);
            if(same!=was->second.end() && same->second==text)continue;
        }
        pages[locale][key]=std::move(text);
    }
}
}
