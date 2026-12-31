#pragma once
// SHPACK1 hashes both small blocks and file streams of arbitrary length.
// The two implementations below feed identical bytes to the OS SHA-256 API.
#include "../../common/picture.hpp"
#include <array>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <CommonCrypto/CommonDigest.h>
#endif

namespace shp {
using Hash=std::array<uint8_t,32>;
#ifdef _WIN32
class SHA {
    BCRYPT_HASH_HANDLE ctx=nullptr;
    static void check(NTSTATUS status){
        if(status<0)throw std::runtime_error("系统 SHA-256 计算失败");
    }
    struct Provider {
        BCRYPT_ALG_HANDLE algorithm=nullptr;
        Provider(){check(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0));}
        ~Provider(){BCryptCloseAlgorithmProvider(algorithm,0);}
    };
public:
    SHA(){
        static const Provider provider;
        check(BCryptCreateHash(provider.algorithm,&ctx,nullptr,0,nullptr,0,0));
    }
    SHA(const SHA&)=delete;
    SHA& operator=(const SHA&)=delete;
    ~SHA(){BCryptDestroyHash(ctx);}
    void add(const uint8_t* p,size_t n){
        if(n>UINT32_MAX)throw std::runtime_error("摘要数据块过大");
        if(n)check(BCryptHashData(ctx,const_cast<PUCHAR>(p),ULONG(n),0));
    }
    void add(const Bytes& b){add(b.data(),b.size());}
    Hash end(){
        Hash h;
        check(BCryptFinishHash(ctx,h.data(),ULONG(h.size()),0));
        return h;
    }
};
#else
struct SHA {
    CC_SHA256_CTX ctx;
    SHA(){CC_SHA256_Init(&ctx);}
    void add(const uint8_t* p,size_t n){
        if(n>UINT32_MAX)throw std::runtime_error("摘要数据块过大");
        if(n)CC_SHA256_Update(&ctx,p,(CC_LONG)n);
    }
    void add(const Bytes& b){add(b.data(),b.size());}
    Hash end(){Hash h;CC_SHA256_Final(h.data(),&ctx);return h;}
};
#endif
inline Hash sha(const uint8_t* p,size_t n){SHA h;h.add(p,n);return h.end();}
inline Hash sha(const Bytes& v){return sha(v.data(),v.size());}
}
