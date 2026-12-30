#include <install/CryptoUtils.hpp>
#include <install/NcaStructs.hpp>

#include <algorithm>
#include <cstring>

#include <switch.h>
#include <mbedtls/bignum.h>

namespace pinx::install {

constexpr unsigned char kHeaderKekSource[0x10] = {
    0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D,
    0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A
};

constexpr unsigned char kHeaderKeySource[0x20] = {
    0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26,
    0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0,
    0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D,
    0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2
};

// Of the applications, the first of the three.
constexpr unsigned char kKeyAreaSource[0x10] = {
    0x7F, 0x59, 0x97, 0x1E, 0x62, 0x9F, 0x36, 0xA1,
    0x30, 0x98, 0x06, 0x6F, 0x21, 0x44, 0xC3, 0x0D
};

bool DeriveSectionKey(const NcaHeader &header, unsigned char (&out)[0x10]) {
    if(header.kaek_index != 0) return false;
    u8 kek[0x10] = {};
    const u32 generation = std::max(header.crypto_type, header.crypto_type2);
    return R_SUCCEEDED(splCryptoGenerateAesKek(kKeyAreaSource, generation, 0, kek)) &&
           R_SUCCEEDED(splCryptoGenerateAesKey(kek, header.encrypted_keys[2], out));
}

bool DeriveHeaderKey(HeaderKey &out) {
    u8 kek[0x10] = {};

    Result rc = splCryptoGenerateAesKek(kHeaderKekSource, 0, 0, kek);
    if(R_FAILED(rc)) {
        return false;
    }

    rc = splCryptoGenerateAesKey(kek, kHeaderKeySource, out.key);
    if(R_FAILED(rc)) {
        return false;
    }

    rc = splCryptoGenerateAesKey(kek, kHeaderKeySource + 0x10, out.key + 0x10);
    return R_SUCCEEDED(rc);
}

void DecryptNcaHeader(void *header, std::size_t length, const HeaderKey &key) {
    Aes128XtsContext ctx;
    aes128XtsContextCreate(&ctx, key.key, key.key + 0x10, false);

    auto *bytes = static_cast<std::uint8_t *>(header);
    const std::size_t sector_count = length / kNcaSectorSize;
    for(std::size_t sector = 0; sector < sector_count; sector++) {
        aes128XtsContextResetSector(&ctx, sector, true);
        aes128XtsDecrypt(&ctx, bytes + sector * kNcaSectorSize,
                         bytes + sector * kNcaSectorSize, kNcaSectorSize);
    }
}

void EncryptNcaHeader(void *header, std::size_t length, const HeaderKey &key) {
    Aes128XtsContext ctx;
    aes128XtsContextCreate(&ctx, key.key, key.key + 0x10, true);

    auto *bytes = static_cast<std::uint8_t *>(header);
    const std::size_t sector_count = length / kNcaSectorSize;
    for(std::size_t sector = 0; sector < sector_count; sector++) {
        aes128XtsContextResetSector(&ctx, sector, true);
        aes128XtsEncrypt(&ctx, bytes + sector * kNcaSectorSize,
                         bytes + sector * kNcaSectorSize, kNcaSectorSize);
    }
}

}
