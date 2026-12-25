#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <switch.h>

namespace pinx::install {

class ContentStorage {
    public:
        explicit ContentStorage(NcmStorageId storage_id);
        ~ContentStorage();

        ContentStorage(const ContentStorage &) = delete;
        ContentStorage &operator=(const ContentStorage &) = delete;

        bool IsOpen() const;
        bool Has(const NcmContentId &id);
        bool GetPath(const NcmContentId &id, std::string &out_path);
        void DeletePlaceholder(const NcmContentId &id);
        bool CreatePlaceholder(const NcmContentId &id, std::uint64_t size);
        bool WritePlaceholder(const NcmContentId &id, std::uint64_t offset,
                              const void *data, std::size_t length);
        bool Register(const NcmContentId &placeholder_id, const NcmContentId &content_id);
        bool Delete(const NcmContentId &id);
        std::uint64_t GetSize(const NcmContentId &id);  // 0 when it is not there

    private:
        NcmContentStorage storage_{};
        NcmStorageId id_;
        bool open_ = false;
};

class ContentMetaDatabase {
    public:
        explicit ContentMetaDatabase(NcmStorageId storage_id);
        ~ContentMetaDatabase();

        ContentMetaDatabase(const ContentMetaDatabase &) = delete;
        ContentMetaDatabase &operator=(const ContentMetaDatabase &) = delete;

        bool IsOpen() const;
        bool Has(const NcmContentMetaKey &key);
        bool Set(const NcmContentMetaKey &key, const void *data, std::size_t size);
        bool Remove(const NcmContentMetaKey &key);
        bool Commit();

    private:
        NcmContentMetaDatabase db_{};
        bool open_ = false;
};

// False where the content services do nothing, as in Ryujinx: there a package is
// saved in |kGamesFolder|, for the emulator to list. Checked once.
bool CanInstall();
inline constexpr const char *kGamesFolder = "sdmc:/games";

// After installing |installed| in |where|: the versions before it, in both storages,
// except for what is in |keep| there.
void RemoveOlderVersions(std::uint64_t application_id, const NcmContentMetaKey &installed, NcmStorageId where, const std::vector<NcmContentId> &keep);

bool PushApplicationRecord(std::uint64_t base_title_id,
                           NcmStorageId storage_id,
                           const NcmContentMetaKey &key);

// Drops the placeholder of an install of this app that died before finishing. Those
// of other installers, and of the eShop, are left alone.
void CleanupStalePlaceholders();

bool ImportTicket(const void *tik_data, std::size_t tik_size,
                  const void *cert_data, std::size_t cert_size);

}
