#pragma once
#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace shfile::native {
// Reject device names even with extensions, spaces before the extension or
// superscript digits. The caller must never silently rename an archive item.
inline void checkComponent(const std::filesystem::path& part){
#ifdef _WIN32
    const auto& name=part.native();
#elif defined(__linux__)
    // libstdc++ path::wstring depends on the locale. Archive names are UTF-8.
    const auto chars=part.u32string();
    const std::wstring name(chars.begin(),chars.end());
#else
    const auto name=part.wstring();
#endif
    if(name.empty()||name.back()==L'.'||name.back()==L' '||
       name.find_first_of(L"<>:\"/\\|?*")!=std::wstring::npos||
       std::any_of(name.begin(),name.end(),[](wchar_t c){return c<32;}))
        throw std::runtime_error("Windows 不支持此名称："+part.u8string());
    auto stem=name.substr(0,name.find(L'.'));
    while(!stem.empty()&&stem.back()==L' ')stem.pop_back();
    for(auto& c:stem)if(c>=L'a'&&c<=L'z')c-=L'a'-L'A';
    if(stem==L"CON"||stem==L"PRN"||stem==L"AUX"||stem==L"NUL"||
       stem==L"CONIN$"||stem==L"CONOUT$"||
       (stem.size()==4&&(stem.compare(0,3,L"COM")==0||stem.compare(0,3,L"LPT")==0)&&
        std::wstring_view(L"0123456789¹²³").find(stem[3])!=std::wstring_view::npos))
        throw std::runtime_error("Windows 保留设备名："+part.u8string());
}
}
