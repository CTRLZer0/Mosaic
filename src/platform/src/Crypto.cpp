#include <mosaic/platform/Crypto.h>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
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

#if defined(__APPLE__)
template <typename Context, typename Update>
void updateCommonCrypto(Context& context, std::span<const uint8_t> bytes, Update update) {
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t chunk =
            std::min<size_t>(bytes.size() - offset, std::numeric_limits<CC_LONG>::max());
        update(&context, bytes.data() + offset, static_cast<CC_LONG>(chunk));
        offset += chunk;
    }
}
#endif

#if defined(_WIN32)
void bcryptDigest(std::span<const uint8_t> bytes, LPCWSTR algorithmName, std::span<uint8_t> output,
                  std::string_view label) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectLength = 0;
    DWORD resultLength = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, algorithmName, nullptr, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                          sizeof(objectLength), &resultLength, 0) < 0) {
        if (algorithm != nullptr)
            BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("unable to initialize Windows " + std::string(label) +
                                 " provider");
    }
    std::vector<UCHAR> object(objectLength);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectLength, nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("unable to create Windows " + std::string(label) + " hash");
    }
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t chunk =
            std::min<size_t>(bytes.size() - offset, std::numeric_limits<ULONG>::max());
        if (BCryptHashData(hash, const_cast<PUCHAR>(bytes.data() + offset),
                           static_cast<ULONG>(chunk), 0) < 0) {
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            throw std::runtime_error("unable to update Windows " + std::string(label) + " hash");
        }
        offset += chunk;
    }
    if (BCryptFinishHash(hash, output.data(), static_cast<ULONG>(output.size()), 0) < 0) {
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("unable to finish Windows " + std::string(label) + " hash");
    }
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
}
#elif !defined(__APPLE__)
void opensslDigest(std::span<const uint8_t> bytes, const EVP_MD* algorithm,
                   std::span<uint8_t> output, std::string_view label) {
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr || EVP_DigestInit_ex(context, algorithm, nullptr) != 1) {
        EVP_MD_CTX_free(context);
        throw std::runtime_error("unable to initialize OpenSSL " + std::string(label));
    }
    unsigned int written = 0;
    if ((!bytes.empty() && EVP_DigestUpdate(context, bytes.data(), bytes.size()) != 1) ||
        EVP_DigestFinal_ex(context, output.data(), &written) != 1 || written != output.size()) {
        EVP_MD_CTX_free(context);
        throw std::runtime_error("unable to compute OpenSSL " + std::string(label));
    }
    EVP_MD_CTX_free(context);
}
#endif

} // namespace

SHA1Digest sha1(std::span<const uint8_t> bytes) {
    SHA1Digest digest{};
#if defined(__APPLE__)
    CC_SHA1_CTX context{};
    CC_SHA1_Init(&context);
    updateCommonCrypto(context, bytes, CC_SHA1_Update);
    CC_SHA1_Final(digest.data(), &context);
#elif defined(_WIN32)
    bcryptDigest(bytes, BCRYPT_SHA1_ALGORITHM, digest, "SHA-1");
#else
    opensslDigest(bytes, EVP_sha1(), digest, "SHA-1");
#endif
    return digest;
}

SHA256Digest sha256(std::span<const uint8_t> bytes) {
    SHA256Digest digest{};
#if defined(__APPLE__)
    CC_SHA256_CTX context{};
    CC_SHA256_Init(&context);
    updateCommonCrypto(context, bytes, CC_SHA256_Update);
    CC_SHA256_Final(digest.data(), &context);
#elif defined(_WIN32)
    bcryptDigest(bytes, BCRYPT_SHA256_ALGORITHM, digest, "SHA-256");
#else
    opensslDigest(bytes, EVP_sha256(), digest, "SHA-256");
#endif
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

} // namespace mosaic::platform
