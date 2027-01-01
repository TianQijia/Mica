#pragma once
#include "../../engine/gpu/common/runtime/backend.hpp"
#include <iostream>
#include <optional>

namespace mica::gsc::cli {
enum class Tool { studio, archive, unified };

// Consume only the option prefix. A member name or path after "--" may
// legally have the same spelling as a selection flag.
struct Selection {
    std::optional<Backend> explicitBackend;
    size_t firstPath=2;
    Selection(std::vector<std::string>& args, Tool tool) {
        size_t i=args.size()>2 && args[2]=="gsc1" && tool==Tool::studio ? 3 : 2;
        while (i<args.size() && args[i].rfind("--",0)==0) {
            const std::string flag=args[i];
            if (flag=="--") {++i;break;}
            if (flag=="--backend" || (tool!=Tool::studio && (flag=="--cuda" || flag=="--metal")) ||
                (tool==Tool::unified && flag=="--cpu")) {
                check(!explicitBackend,"Repeated GSC1/GSA1 backend selection");
                size_t end=i+1;
                if (flag=="--backend") {
                    check(end<args.size(),"Missing --backend value");
                    explicitBackend=parseBackend(args[end++]);
                } else explicitBackend=parseBackend(flag.substr(2));
                args.erase(args.begin()+i,args.begin()+end);
                continue;
            }
            ++i;
            if (flag=="--jobs" || flag=="--budget" || flag=="--codec") ++i;
        }
        firstPath=i;
    }
    Backend request() const {
        return explicitBackend?*explicitBackend:environmentBackend();
    }
    Backend select() const {
        const auto backend=request();
        if (backend!=Backend::automatic) (void)resolveBackend(backend);
        // Preserve auto until the one real codec initialization. Otherwise
        // enumerated-but-unusable hardware becomes an implicit explicit GPU.
        return backend;
    }
};
inline void stringValue(const std::string& value) {
    auto& out=std::cout;
    out.put('"');
    for (unsigned char c:value) {
        if (c=='"' || c=='\\') out.put('\\');
        if (c<32) {
            constexpr char hex[]="0123456789abcdef";
            out<<"\\u00"<<hex[c>>4]<<hex[c&15];
        } else out.put(char(c));
    }
    out.put('"');
}
inline int devices(Backend requested) {
    const auto list=std::array<Capability,3>{
        capability(Backend::metal,true),capability(Backend::cuda,true),capability(Backend::cpu)};
    Backend selected=Backend::automatic;
    for (auto& device:list)
        if (device.available && (requested==Backend::automatic || requested==device.backend)) {
            selected=device.backend;break;
        }
    std::cout<<"{\"schema\":1,\"requested\":\""<<backendKey(requested)<<"\",\"selected\":";
    if (selected==Backend::automatic) std::cout<<"null";
    else stringValue(backendKey(selected));
    std::cout<<",\"devices\":[";
    bool first=true;
    for (auto& device:list) {
        if (!first) std::cout<<',';
        first=false;
        std::cout<<"{\"backend\":\""<<device.key<<"\",\"name\":";
        stringValue(device.name);
        std::cout<<",\"compiled\":"<<(device.compiled?"true":"false")
                 <<",\"available\":"<<(device.available?"true":"false")<<",\"reason\":";
        stringValue(device.reason);
        std::cout<<'}';
    }
    std::cout<<"]}\n";
    if (selected==Backend::automatic) {
        std::cerr<<backendKey(requested)<<" backend unavailable\n";
        return 1;
    }
    return 0;
}
} // namespace mica::gsc::cli
