#include "../../src/engine/image/input/convert.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace shp;
int main(int argc,char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    if(argc!=3) return 2;
    const std::string mode=argv[1];
    std::ifstream f(argv[2],std::ios::binary|std::ios::ate);
    if(!f || f.tellg()<0) return 3;
    Bytes data(size_t(f.tellg()));
    if(!f.seekg(0).read(reinterpret_cast<char*>(data.data()),data.size())) return 4;
    RasterData image;
    std::string why;
    if(mode=="bmp" || mode=="skip-bmp") {
        Picture p;
        Bytes recipe;
        bool ok=bmpRecipe(data,p,recipe);
        if(mode=="skip-bmp") return ok?9:0;
        if(!ok || bmpRestore(p,recipe)!=data) return 5;
        recipe[4]^=1;
        try {bmpRestore(p,recipe); return 6;}
        catch(const std::runtime_error&) {}
        std::cout<<recipe.size()<<'\n';
        return 0;
    }
    if(!imagePixels(data,argv[2],image,why)) {
        if(!image.rgba.empty() || why.empty()) return 7;
        std::cerr<<why;
        return 1;
    }
    if(!image.w || !image.h || image.rgba.size()!=size_t(image.w)*image.h*4) return 8;
    std::cout<<image.w<<" "<<image.h<<"\n";
    std::cout.write(reinterpret_cast<const char*>(image.rgba.data()),image.rgba.size());
}
