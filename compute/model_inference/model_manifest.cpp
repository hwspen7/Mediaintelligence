#include "model_inference/model_manifest.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#include <openssl/core_names.h>
#include <openssl/params.h>
#include <openssl/ecdsa.h>
#include <openssl/bn.h>
#endif
namespace media {
namespace {
std::string canonical(const ModelManifest& manifest){
    const auto& a=manifest.artifact;
    if(!a.bytes||a.sha256.size()!=64||
       !std::ranges::all_of(a.sha256,[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})||
       manifest.profile.empty()||manifest.profile.size()>128||
       !std::ranges::all_of(manifest.profile,[](char c){
           return (c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='-'||c=='_'||c=='.';
       }))throw std::invalid_argument("Invalid signed model manifest");
    return "MEDIA_MODEL_MANIFEST\n"+std::to_string(a.bytes)+"\n"+a.sha256+"\n"+manifest.profile+"\n";
}
#ifdef _WIN32
struct Algorithm {
    BCRYPT_ALG_HANDLE value{};
    ~Algorithm(){if(value)BCryptCloseAlgorithmProvider(value,0);}
};
struct Key {
    BCRYPT_KEY_HANDLE value{};
    ~Key(){if(value)BCryptDestroyKey(value);}
};
void checked(NTSTATUS status,const char* message){if(status<0)throw std::runtime_error(message);}
#endif
}
void verify_model_manifest(const ModelManifest& manifest,const ModelPublicKey& trusted_key){
    auto message=canonical(manifest);
#ifdef _WIN32
    const auto hex=sha256_bytes(std::as_writable_bytes(std::span(message)));
    std::array<UCHAR,32> digest{};
    const auto digit=[](char c)->unsigned{return c<='9'?static_cast<unsigned>(c-'0'):static_cast<unsigned>(c-'a'+10);};
    for(std::size_t i=0;i<digest.size();++i)digest[i]=static_cast<UCHAR>(digit(hex[2*i])*16+digit(hex[2*i+1]));
    Algorithm algorithm;
    checked(BCryptOpenAlgorithmProvider(&algorithm.value,BCRYPT_ECDSA_P256_ALGORITHM,nullptr,0),"Open model signature provider");
    BCRYPT_ECCKEY_BLOB header{BCRYPT_ECDSA_PUBLIC_P256_MAGIC,32};
    std::array<UCHAR,sizeof(header)+64> blob{};
    std::memcpy(blob.data(),&header,sizeof(header));
    std::copy(trusted_key.begin(),trusted_key.end(),blob.begin()+sizeof(header));
    Key key;
    checked(BCryptImportKeyPair(algorithm.value,nullptr,BCRYPT_ECCPUBLIC_BLOB,&key.value,blob.data(),
                               static_cast<ULONG>(blob.size()),0),"Invalid model trust anchor");
    auto signature=manifest.signature;
    checked(BCryptVerifySignature(key.value,nullptr,digest.data(),static_cast<ULONG>(digest.size()),
                                 signature.data(),static_cast<ULONG>(signature.size()),0),"Model signature rejected");
#else
    using Context=std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)>;
    using PublicKey=std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>;
    Context build(EVP_PKEY_CTX_new_from_name(nullptr,"EC",nullptr),EVP_PKEY_CTX_free);
    if(!build||EVP_PKEY_fromdata_init(build.get())!=1)throw std::runtime_error("Initialize model trust anchor");
    char group[]="prime256v1";
    std::array<unsigned char,65> point{};
    point[0]=4;std::copy(trusted_key.begin(),trusted_key.end(),point.begin()+1);
    OSSL_PARAM params[]{OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME,group,0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY,point.data(),point.size()),
        OSSL_PARAM_construct_end()};
    EVP_PKEY* raw{};
    const auto imported=EVP_PKEY_fromdata(build.get(),&raw,EVP_PKEY_PUBLIC_KEY,params);
    PublicKey key(raw,EVP_PKEY_free);
    if(imported!=1||!key)throw std::runtime_error("Invalid model trust anchor");
    Context check(EVP_PKEY_CTX_new(key.get(),nullptr),EVP_PKEY_CTX_free);
    if(!check||EVP_PKEY_public_check(check.get())!=1)throw std::runtime_error("Invalid EC public point");
    using Signature=std::unique_ptr<ECDSA_SIG,decltype(&ECDSA_SIG_free)>;
    using Number=std::unique_ptr<BIGNUM,decltype(&BN_free)>;
    Signature signature(ECDSA_SIG_new(),ECDSA_SIG_free);
    Number rr(BN_bin2bn(manifest.signature.data(),32,nullptr),BN_free),
        ss(BN_bin2bn(manifest.signature.data()+32,32,nullptr),BN_free);
    if(!signature||!rr||!ss||ECDSA_SIG_set0(signature.get(),rr.get(),ss.get())!=1)
        throw std::runtime_error("Invalid model signature");
    static_cast<void>(rr.release());static_cast<void>(ss.release());
    std::array<unsigned char,80> der{};
    auto* cursor=der.data();
    const auto length=i2d_ECDSA_SIG(signature.get(),nullptr);
    if(length<=0||static_cast<std::size_t>(length)>der.size()||
       i2d_ECDSA_SIG(signature.get(),&cursor)!=length)throw std::runtime_error("Encode signature");
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> verify(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    if(!verify||EVP_DigestVerifyInit(verify.get(),nullptr,EVP_sha256(),nullptr,key.get())!=1||
       EVP_DigestVerify(verify.get(),der.data(),static_cast<std::size_t>(length),
          reinterpret_cast<const unsigned char*>(message.data()),message.size())!=1)
        throw std::runtime_error("Model signature rejected");
#endif
}
Fingerprint verify_signed_model(const std::filesystem::path& path,const ModelManifest& manifest,
    const ModelPublicKey& key,std::stop_token stop){
    if(stop.stop_requested())throw Cancelled{};
    verify_model_manifest(manifest,key);
    return verify_artifact(path,manifest.artifact,stop);
}
}
