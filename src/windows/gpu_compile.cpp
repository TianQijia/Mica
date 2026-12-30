// Windows-only build tool. Generate the complete header before opening the
// output, so a shader error cannot leave a partially generated dependency.
#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

int wmain(int argc,wchar_t** argv) {
    if (argc!=3) return 2;
    const std::filesystem::path dir(argv[1]);
    std::ostringstream header;
    struct Kernel { const char* file; const char* entry; };
    for (auto k:{
        Kernel{"gpu_delta.hlsl","delta"},
        Kernel{"gpu_fit.hlsl","accumulate"},
        Kernel{"gpu_fit.hlsl","solve"},
        Kernel{"gpu_infer.hlsl","infer"},
        Kernel{"gpu_zstd.hlsl","buildIndex"},
        Kernel{"gpu_zstd.hlsl","findMatches"}
    }) {
        Microsoft::WRL::ComPtr<ID3DBlob> code,errors;
        HRESULT hr=D3DCompileFromFile((dir/k.file).c_str(),nullptr,D3D_COMPILE_STANDARD_FILE_INCLUDE,
            k.entry,"cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_ENABLE_STRICTNESS,
            0,&code,&errors);
        if (errors) std::cerr << static_cast<const char*>(errors->GetBufferPointer());
        if (FAILED(hr)) {
            std::cerr << k.file << " (" << k.entry << ") compilation failed, HRESULT 0x"
                      << std::hex << unsigned(hr) << '\n';
            return 1;
        }
        const auto bytes=static_cast<const unsigned char*>(code->GetBufferPointer());
        header << "alignas(4) constexpr unsigned char " << k.entry << "[]={";
        for (size_t i=0;i<code->GetBufferSize();++i) {
            if (i%32==0) header << '\n';
            header << unsigned(bytes[i]) << ',';
        }
        header << "\n};\n";
    }
    std::ofstream out(std::filesystem::path(argv[2]),std::ios::binary);
    out << header.str();
    out.close();
    return out ? 0 : 1;
}
