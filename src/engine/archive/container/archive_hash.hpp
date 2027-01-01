#pragma once
// SHPACK1 hashes both small blocks and file streams of arbitrary length.
// All platforms stream the same bytes into their SHA-256 provider.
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
#elif defined(__linux__)
#include <memory>
#include <openssl/evp.h>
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
#elif defined(__linux__)
class SHA {
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(),EVP_MD_CTX_free};
    static void check(bool ok) {
        if(!ok)throw std::runtime_error("OpenSSL SHA-256 failed");
    }
public:
    SHA(){check(ctx && EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1);}
    void add(const uint8_t* p,size_t n){if(n)check(EVP_DigestUpdate(ctx.get(),p,n)==1);}
    void add(const Bytes& b){add(b.data(),b.size());}
    Hash end(){
        Hash h;
        unsigned size=0;
        check(EVP_DigestFinal_ex(ctx.get(),h.data(),&size)==1 && size==h.size());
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
