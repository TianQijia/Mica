// Test-only encoder: width height rgb|rgba|animated|gray16. Pixels in, JXL out.
#include <jxl/encode_cxx.h>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc,char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    if(argc!=4)return 1;
    const std::string mode=argv[3];
    const bool alpha=mode=="rgba",gray=mode=="gray16",animated=mode=="animated";
    if(!alpha&&!gray&&!animated&&mode!="rgb")return 1;
    auto enc=JxlEncoderMake(nullptr);
    if(!enc)return 1;
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    info.xsize=std::atoi(argv[1]);info.ysize=std::atoi(argv[2]);
    info.uses_original_profile=JXL_TRUE;
    info.num_color_channels=gray?1:3;
    info.bits_per_sample=gray?16:8;
    info.num_extra_channels=alpha?1:0;
    info.alpha_bits=alpha?8:0;
    info.have_animation=animated;
    info.animation.tps_numerator=10;info.animation.tps_denominator=1;
    JxlColorEncoding color;
    JxlColorEncodingSetToSRGB(&color,gray);
    if(JxlEncoderUseContainer(enc.get(),alpha) ||
       JxlEncoderSetBasicInfo(enc.get(),&info) ||
       JxlEncoderSetColorEncoding(enc.get(),&color))return 2;
    auto settings=JxlEncoderFrameSettingsCreate(enc.get(),nullptr);
    if(!settings || JxlEncoderSetFrameLossless(settings,JXL_TRUE) ||
       JxlEncoderFrameSettingsSetOption(settings,JXL_ENC_FRAME_SETTING_KEEP_INVISIBLE,1))return 3;
    if(animated) {
        JxlFrameHeader frame;
        JxlEncoderInitFrameHeader(&frame);
        frame.duration=1;
        if(JxlEncoderSetFrameHeader(settings,&frame))return 4;
    }
    JxlPixelFormat format{info.num_color_channels+info.num_extra_channels,
                          gray?JXL_TYPE_UINT16:JXL_TYPE_UINT8,JXL_LITTLE_ENDIAN,0};
    std::vector<uint8_t> pixels(size_t(info.xsize)*info.ysize*format.num_channels*(gray?2:1));
    for(int i=0;i<(animated?2:1);++i) {
        if(!std::cin.read(reinterpret_cast<char*>(pixels.data()),pixels.size()) ||
           JxlEncoderAddImageFrame(settings,&format,pixels.data(),pixels.size()))return 5;
    }
    if(std::cin.peek()!=EOF)return 5;
    JxlEncoderCloseInput(enc.get());
    for(;;) {
        uint8_t block[4096],*next=block;
        size_t left=sizeof block;
        auto result=JxlEncoderProcessOutput(enc.get(),&next,&left);
        if(!std::cout.write(reinterpret_cast<char*>(block),next-block))return 6;
        if(result==JXL_ENC_SUCCESS)return 0;
        if(result!=JXL_ENC_NEED_MORE_OUTPUT)return 7;
    }
}
