#include <mosaic/platform/Crypto.h>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>

#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace mosaic::platform {

namespace {

constexpr size_t kDigestSize = 32;

}  // namespace
SHA256Digest sha256(std::span<const uint8_t> bytes) {
    SHA256Digest digest{};
#if defined(__APPLE__)
    CC_SHA256_CTX context{};
    CC_SHA256_Init(&context);
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t chunk = std::min<size_t>(
            bytes.size() - offset, std::numeric_limits<CC_LONG>::max());
        CC_SHA256_Update(&context, bytes.data() + offset,
                         static_cast<CC_LONG>(chunk));
        offset += chunk;
    }
    CC_SHA256_Final(digest.data(), &context);
#elif defined(_WIN32)
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectLength = 0;
    DWORD resultLength = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                    nullptr, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&objectLength),
                          sizeof(objectLength), &resultLength, 0) < 0) {
        if (algorithm != nullptr) BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("unable to initialize Windows SHA-256 provider");
    }
    std::vector<UCHAR> object(objectLength);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectLength,
                         nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("unable to create Windows SHA-256 hash");
    }
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t chunk = std::min<size_t>(
            bytes.size() - offset, std::numeric_limits<ULONG>::max());
        if (BCryptHashData(hash,
                           const_cast<PUCHAR>(bytes.data() + offset),
                           static_cast<ULONG>(chunk), 0) < 0) {
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            throw std::runtime_error("unable to update Windows SHA-256 hash");
        }
        offset += chunk;
    }
    if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) {
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("unable to finish Windows SHA-256 hash");
    }
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
#else
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr || EVP_DigestInit_ex(context, EVP_sha256(), nullptr) != 1) {
        EVP_MD_CTX_free(context);
        throw std::runtime_error("unable to initialize OpenSSL SHA-256");
    }
    if ((!bytes.empty() &&
         EVP_DigestUpdate(context, bytes.data(), bytes.size()) != 1) ||
        EVP_DigestFinal_ex(context, digest.data(), nullptr) != 1) {
        EVP_MD_CTX_free(context);
        throw std::runtime_error("unable to compute OpenSSL SHA-256");
    }
    EVP_MD_CTX_free(context);
#endif
    static_assert(SHA256Digest{}.size() == kDigestSize);
    return digest;
}

std::string sha256Hex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    const auto digest = sha256(bytes);
    std::string result(digest.size() * 2U, '\0');
    for (size_t index = 0; index < digest.size(); ++index) {
        result[index * 2U] = kHex[digest[index] >> 4U];
        result[index * 2U + 1U] = kHex[digest[index] & 0x0fU];
    }
    return result;
}

}  // namespace mosaic::platform
