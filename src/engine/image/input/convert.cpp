// Shared image-format selection and system decoder handoff.
#include "readers.hpp"
#include "../codecs/jxl.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace shp {
namespace {
using namespace input;
std::string extension(const std::string& name) {
    const auto dot=name.rfind('.');
    if(dot==std::string::npos || name.size()-dot>5) return {};
    std::string ext=name.substr(dot+1);
    for(char& c:ext) if(c>='A' && c<='Z') c=char(c-'A'+'a');
    return ext;
}

void readSystem(const Bytes& f,const std::string& ext,Raster& im) {
    const auto* src=f.data();
    if(ext=="heic" || ext=="heif" || ext=="avif") {
        im.hasStraightAlpha=hasHeifAlpha(f);
    } else if(ext=="gif") require(tag(src,"GIF8"));
    else if(ext=="bmp") require(src[0]=='B' && src[1]=='M');
    else if(ext=="tif" || ext=="tiff") require(tag(src,"II*\0") || tag(src,"MM\0*"));
    else throw damaged;

    system_image::decode(f,im);
    if(ext=="gif")checkGifFrame(f,im);
}

} // namespace

const std::vector<std::string>& imageExtensions() {
    static const std::vector<std::string> names={
        "png","jpg","jpeg","jpe","jfif","webp","jxl",
#ifdef __linux__
        "bmp" // Only the built-in pixel readers. GSC source archives have a separate format list.
#else
        "tif","tiff","bmp","gif","heic","heif","avif"
#endif
    };
    return names;
}
bool canConvert(const std::string& path) {
    const auto& names=imageExtensions();
    return std::find(names.begin(),names.end(),extension(path))!=names.end();
}

bool imagePixels(const Bytes& file,const std::string& path,RasterData& out,std::string& reason) {
    if(&file==&out.rgba) { reason="缓冲区重叠"; return false; }
    out={};
    reason.clear();
    try {
        require(canConvert(path),"未支持的图片类型");
        require(file.size()>=12 && file.size()<=maxBytes,"图片文件大小异常");
        Raster im;im.fileBytes=file.size();
        if(isPng(file)) readPng(file,im);
        else if(file[0]==255 && file[1]==216) readJpeg(file,im);
        else if(tag(file.data(),"RIFF") && tag(file.data()+8,"WEBP")) readWebp(file,im);
        else if(shjxl::matches(file.data(),file.size())){
            if(!shjxl::decode(file.data(),file.size(),im.w,im.h,im.rgba,reason))return false;
        }
        else if(!bitmapPixels(file,im)) readSystem(file,extension(path),im);
        out=std::move(im);
        return true;
    } catch(const char* message) { reason=message; }
      catch(const std::runtime_error& error) { reason=error.what(); }
      catch(...) { reason="图像解码或内存分配失败"; }
    return false;
}

} // namespace shp
