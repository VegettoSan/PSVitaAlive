#pragma once

#include "network/community_beta_profile.hpp"
#include <array>
#include <cstring>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

namespace psvitaalive::beta_session_store {
constexpr std::size_t secretSize=64, nonceSize=12, tagSize=16, magicSize=4;
using ConsoleId=std::array<unsigned char,16>;
using Record=std::array<unsigned char,magicSize+nonceSize+secretSize+tagSize>;
using Key=std::array<unsigned char,32>;
constexpr unsigned char magic[magicSize]={'P','S','V',2};

// OpenPSID is available to local software, not a hardware-protected key.
// It keeps a copied file from exposing the bearer by itself; privileged
// software on the same Vita can still read the device identifier.
inline bool deriveKey(const ConsoleId& id,Key& key){
    constexpr unsigned char scope[]="PSVitaAlive private beta Vita session v2";
    unsigned int n=0;
    return HMAC(EVP_sha256(),id.data(),static_cast<int>(id.size()),scope,sizeof(scope)-1,key.data(),&n)!=nullptr&&n==key.size();
}

inline bool seal(const std::string& token,const ConsoleId& id,Record& record){
    if(!beta_profile::secretFormat(token))return false;
    Key key{};
    std::memcpy(record.data(),magic,magicSize);
    auto* nonce=record.data()+magicSize;
    auto* ciphertext=nonce+nonceSize;
    auto* tag=ciphertext+secretSize;
    auto* ctx=EVP_CIPHER_CTX_new();
    int n=0,tail=0;
    const bool ok=ctx&&deriveKey(id,key)&&RAND_bytes(nonce,nonceSize)==1&&
        EVP_EncryptInit_ex(ctx,EVP_aes_256_gcm(),nullptr,key.data(),nonce)==1&&
        EVP_EncryptUpdate(ctx,nullptr,&n,magic,magicSize)==1&&
        EVP_EncryptUpdate(ctx,ciphertext,&n,reinterpret_cast<const unsigned char*>(token.data()),secretSize)==1&&n==secretSize&&
        EVP_EncryptFinal_ex(ctx,tag,&tail)==1&&tail==0&&
        EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_GCM_GET_TAG,tagSize,tag)==1;
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key.data(),key.size());
    if(!ok)OPENSSL_cleanse(record.data(),record.size());
    return ok;
}

inline bool unseal(const Record& record,const ConsoleId& id,std::string& out){
    beta_profile::clear(out);
    if(std::memcmp(record.data(),magic,magicSize)!=0)return false;
    Key key{};
    std::array<unsigned char,secretSize+EVP_MAX_BLOCK_LENGTH> plaintext{};
    std::array<unsigned char,tagSize> tag{};
    const auto* nonce=record.data()+magicSize;
    const auto* ciphertext=nonce+nonceSize;
    std::memcpy(tag.data(),ciphertext+secretSize,tag.size());
    auto* ctx=EVP_CIPHER_CTX_new();
    int n=0,tail=0;
    const bool ok=ctx&&deriveKey(id,key)&&
        EVP_DecryptInit_ex(ctx,EVP_aes_256_gcm(),nullptr,key.data(),nonce)==1&&
        EVP_DecryptUpdate(ctx,nullptr,&n,magic,magicSize)==1&&
        EVP_DecryptUpdate(ctx,plaintext.data(),&n,ciphertext,secretSize)==1&&n==secretSize&&
        EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_GCM_SET_TAG,tagSize,tag.data())==1&&
        EVP_DecryptFinal_ex(ctx,plaintext.data()+secretSize,&tail)==1&&tail==0;
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key.data(),key.size());
    if(ok)out.assign(reinterpret_cast<const char*>(plaintext.data()),secretSize);
    OPENSSL_cleanse(plaintext.data(),plaintext.size());
    if(ok&&beta_profile::secretFormat(out))return true;
    beta_profile::clear(out);
    return false;
}
}
