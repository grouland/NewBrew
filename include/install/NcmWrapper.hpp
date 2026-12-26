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

        // A placeholder that stays for the next try (see Leftovers) and is not in the note
        // of what died before finishing.
        void KeepPlaceholder();
        void FlushPlaceholders();  // what was written is on the storage
        bool HasPlaceholder(const NcmContentId &id, std::uint64_t size);  // still there, and of that size
        bool ResumePlaceholder(const NcmContentId &id, std::uint64_t size);  // to go on writing it
        void DropPlaceholder(const NcmContentId &id);

        // What the console answered to the last call that failed: "2005-0004".
        const std::string &LastError() const { return last_error_; }

    private:
        NcmContentStorage storage_{};
        NcmStorageId id_;
        bool open_ = false;
        std::string last_error_;
        bool Check(Result rc);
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
        const std::string &LastError() const { return last_error_; }

    private:
        NcmContentMetaDatabase db_{};
        bool open_ = false;
        std::string last_error_;
        bool Check(Result rc);
};

// False where the content services do nothing, as in Ryujinx: there a package is
// saved in |kGamesFolder|, for the emulator to list. Checked once.
bool CanInstall();
inline constexpr const char *kGamesFolder = "sdmc:/games";

// As the console shows it: "2005-0004".
std::string ErrorCode(Result rc);

// No installed title uses this content. False also when the console does not say.
bool IsOrphan(NcmStorageId storage, const NcmContentId &id);

// The highest version of the title |id| that is installed, in any storage.
bool InstalledVersion(std::uint64_t application_id, std::uint64_t id, NcmContentMetaType type, std::uint32_t &version);
// The console has the game itself, also in a card that was used in it.
bool HasBaseGame(std::uint64_t application_id);

// After installing |installed| in |where|: the versions before it, in both storages, and
// the same one in the other, except for what is in |keep| there.
void RemoveOlderVersions(std::uint64_t application_id, const NcmContentMetaKey &installed, NcmStorageId where, const std::vector<NcmContentId> &keep);

bool PushApplicationRecord(std::uint64_t base_title_id,
                           NcmStorageId storage_id,
                           const NcmContentMetaKey &key, std::string &error);

// Drops the placeholder of an install of this app that died before finishing. Those
// of other installers, and of the eShop, are left alone.
void CleanupStalePlaceholders();

bool ImportTicket(const void *tik_data, std::size_t tik_size,
                  const void *cert_data, std::size_t cert_size);

}
