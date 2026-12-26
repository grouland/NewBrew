#pragma once

#include <cstddef>
#include <cstdint>

namespace pinx::install {

extern const unsigned char kHeaderKekSource[0x10];
extern const unsigned char kHeaderKeySource[0x20];

struct HeaderKey {
    unsigned char key[0x20];
};

struct NcaHeader;

bool DeriveHeaderKey(HeaderKey &out);
// The key of the sections of an NCA without a ticket, from its decrypted header.
bool DeriveSectionKey(const NcaHeader &header, unsigned char (&out)[0x10]);
void DecryptNcaHeader(void *header, std::size_t length, const HeaderKey &key);
void EncryptNcaHeader(void *header, std::size_t length, const HeaderKey &key);

}
