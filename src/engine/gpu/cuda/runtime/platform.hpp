#pragma once
// Only the loader, calling convention and embedded data depend on the host.
// No CUDA headers, import library or runtime compiler are needed by the CLI.
#include "../../common/runtime/types.hpp"
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <strings.h>
#endif

namespace mica::gsc::cuda {
#ifdef _WIN32
template<typename... Args> using Function = int (WINAPI *)(Args...);
inline bool equal(const char* a, const char* b) { return !_stricmp(a,b); }

inline const void* image(int id) {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res || !SizeofResource(nullptr, res)) return nullptr;
    return LockResource(LoadResource(nullptr, res));
}
#else
template<typename... Args> using Function = int (*)(Args...);
inline bool equal(const char* a, const char* b) { return !strcasecmp(a,b); }

// Defined by the Linux ELF resource object linked once per executable.
const void* image(int id);
#endif

class Library {
#ifdef _WIN32
    HMODULE handle = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
    void* handle = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
public:
    Library() {
#ifdef _WIN32
        if (!handle) throw BackendUnavailable("NVIDIA CUDA driver unavailable (nvcuda.dll)");
#else
        if (!handle) {
            const char* why = dlerror();
            throw BackendUnavailable(std::string("NVIDIA CUDA driver unavailable (libcuda.so.1). "
                        "Check the NVIDIA driver and GPU access. ") + (why ? why : ""));
        }
#endif
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    ~Library() {
#ifdef _WIN32
        FreeLibrary(handle);
#else
        dlclose(handle);
#endif
    }
    template<typename Fn> Fn load(const char* name) const {
#ifdef _WIN32
        auto address = GetProcAddress(handle, name);
#else
        auto address = dlsym(handle, name);
#endif
        if (!address) throw BackendUnavailable(std::string("CUDA driver entry point unavailable: ") + name);
        return reinterpret_cast<Fn>(address);
    }
};
}
