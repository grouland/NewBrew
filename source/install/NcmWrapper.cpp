#include <install/NcmWrapper.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <switch.h>
#include <install/es_ipc.h>
#include <install/ns_ext_ipc.h>

namespace pinx::install {

namespace {

// The only placeholder this app has at a time: one package is installed at once.
constexpr const char *kPlaceholderNote = "sdmc:/switch/NewBrew/placeholder.bin";
struct PlaceholderNote { std::uint8_t storage; NcmPlaceHolderId id; };

void NotePlaceholder(NcmStorageId storage, const NcmPlaceHolderId &id) {
    std::FILE *f = std::fopen(kPlaceholderNote, "wb");
    if(f == nullptr) return;
    const PlaceholderNote note{static_cast<std::uint8_t>(storage), id};
    std::fwrite(&note, sizeof(note), 1, f);
    std::fclose(f);
}

}

std::string ErrorCode(Result rc) {
    char text[16];
    std::snprintf(text, sizeof(text), "%04u-%04u", 2000 + R_MODULE(rc), R_DESCRIPTION(rc));
    return text;
}

bool ContentStorage::Check(Result rc) {
    if(R_SUCCEEDED(rc)) return true;
    last_error_ = ErrorCode(rc);
    return false;
}

bool ContentMetaDatabase::Check(Result rc) {
    if(R_SUCCEEDED(rc)) return true;
    last_error_ = ErrorCode(rc);
    return false;
}

ContentStorage::ContentStorage(NcmStorageId storage_id) : id_(storage_id) {
    open_ = Check(ncmOpenContentStorage(&storage_, storage_id));
}

ContentStorage::~ContentStorage() {
    if(open_) ncmContentStorageClose(&storage_);
}

bool ContentStorage::IsOpen() const { return open_; }

bool ContentStorage::Has(const NcmContentId &id) {
    if(!open_) return false;
    bool has = false;
    Result rc = ncmContentStorageHas(&storage_, &has, &id);
    return R_SUCCEEDED(rc) && has;
}

bool ContentStorage::GetPath(const NcmContentId &id, std::string &out_path) {
    if(!open_) return false;
    char path_buf[FS_MAX_PATH] = {};
    Result rc = ncmContentStorageGetPath(&storage_, path_buf, sizeof(path_buf), &id);
    if(R_FAILED(rc)) return false;
    out_path = path_buf;
    return true;
}

void ContentStorage::DeletePlaceholder(const NcmContentId &id) {
    if(!open_) return;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &id, sizeof(ph_id));
    ncmContentStorageDeletePlaceHolder(&storage_, &ph_id);
    std::remove(kPlaceholderNote);
}

bool ContentStorage::CreatePlaceholder(const NcmContentId &id, std::uint64_t size) {
    if(!open_) return false;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &id, sizeof(ph_id));
    NotePlaceholder(id_, ph_id);
    return Check(ncmContentStorageCreatePlaceHolder(&storage_, &id, &ph_id, static_cast<s64>(size)));
}

bool ContentStorage::WritePlaceholder(const NcmContentId &id, std::uint64_t offset,
                                       const void *data, std::size_t length) {
    if(!open_) return false;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &id, sizeof(ph_id));
    return Check(ncmContentStorageWritePlaceHolder(&storage_, &ph_id, static_cast<u64>(offset), data, length));
}

void ContentStorage::KeepPlaceholder() { std::remove(kPlaceholderNote); }

void ContentStorage::FlushPlaceholders() {
    if(open_ && hosversionAtLeast(3, 0, 0)) ncmContentStorageFlushPlaceHolder(&storage_);
}

bool ContentStorage::HasPlaceholder(const NcmContentId &id, std::uint64_t size) {
    if(!open_) return false;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &id, sizeof(ph_id));
    bool has = false;
    s64 there = 0;
    if(R_FAILED(ncmContentStorageHasPlaceHolder(&storage_, &has, &ph_id)) || !has) return false;
    // Before 4.0.0 the console does not tell the size.
    return !hosversionAtLeast(4, 0, 0) || (R_SUCCEEDED(ncmContentStorageGetSizeFromPlaceHolderId(&storage_, &there, &ph_id)) && static_cast<std::uint64_t>(there) == size);
}

bool ContentStorage::ResumePlaceholder(const NcmContentId &id, std::uint64_t size) {
    if(!HasPlaceholder(id, size)) return false;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &id, sizeof(ph_id));
    NotePlaceholder(id_, ph_id);
    return true;
}

void ContentStorage::DropPlaceholder(const NcmContentId &id) {
    if(!open_) return;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &id, sizeof(ph_id));
    ncmContentStorageDeletePlaceHolder(&storage_, &ph_id);
}

bool ContentStorage::Register(const NcmContentId &placeholder_id,
                               const NcmContentId &content_id) {
    if(!open_) return false;
    NcmPlaceHolderId ph_id;
    std::memcpy(&ph_id, &placeholder_id, sizeof(ph_id));
    return Check(ncmContentStorageRegister(&storage_, &content_id, &ph_id));
}

bool ContentStorage::Delete(const NcmContentId &id) {
    if(!open_) return false;
    Result rc = ncmContentStorageDelete(&storage_, &id);
    return R_SUCCEEDED(rc);
}

std::uint64_t ContentStorage::GetSize(const NcmContentId &id) {
    s64 size = 0;
    return open_ && R_SUCCEEDED(ncmContentStorageGetSizeFromContentId(&storage_, &size, &id)) && size > 0 ? static_cast<std::uint64_t>(size) : 0;
}

void CleanupStalePlaceholders() {
    PlaceholderNote note{};
    std::FILE *f = std::fopen(kPlaceholderNote, "rb");
    if(f == nullptr) return;
    const bool ok = std::fread(&note, sizeof(note), 1, f) == 1;
    std::fclose(f);
    std::remove(kPlaceholderNote);
    if(!ok) return;
    NcmContentStorage storage{};
    if(R_FAILED(ncmOpenContentStorage(&storage, static_cast<NcmStorageId>(note.storage)))) return;
    ncmContentStorageDeletePlaceHolder(&storage, &note.id);
    ncmContentStorageClose(&storage);
}

ContentMetaDatabase::ContentMetaDatabase(NcmStorageId storage_id) {
    open_ = Check(ncmOpenContentMetaDatabase(&db_, storage_id));
}

ContentMetaDatabase::~ContentMetaDatabase() {
    if(open_) ncmContentMetaDatabaseClose(&db_);
}

bool ContentMetaDatabase::IsOpen() const { return open_; }

bool ContentMetaDatabase::Has(const NcmContentMetaKey &key) {
    bool has = false;
    return open_ && R_SUCCEEDED(ncmContentMetaDatabaseHas(&db_, &has, &key)) && has;
}

bool ContentMetaDatabase::Set(const NcmContentMetaKey &key,
                               const void *data, std::size_t size) {
    if(!open_) return false;
    return Check(ncmContentMetaDatabaseSet(&db_, &key, data, static_cast<u64>(size)));
}

bool ContentMetaDatabase::Remove(const NcmContentMetaKey &key) {
    if(!open_) return false;
    Result rc = ncmContentMetaDatabaseRemove(&db_, &key);
    return R_SUCCEEDED(rc);
}

bool ContentMetaDatabase::Commit() {
    if(!open_) return false;
    return Check(ncmContentMetaDatabaseCommit(&db_));
}

bool IsOrphan(NcmStorageId storage, const NcmContentId &id) {
    NcmContentMetaDatabase db{};
    if(R_FAILED(ncmOpenContentMetaDatabase(&db, storage))) return false;
    bool orphan = false;
    const Result rc = ncmContentMetaDatabaseLookupOrphanContent(&db, &orphan, &id, 1);
    ncmContentMetaDatabaseClose(&db);
    return R_SUCCEEDED(rc) && orphan;
}

bool InstalledVersion(std::uint64_t application_id, std::uint64_t id, NcmContentMetaType type, std::uint32_t &version) {
    bool found = false;
    version = 0;
    for(const auto storage : {NcmStorageId_SdCard, NcmStorageId_BuiltInUser}) {
        NcmContentMetaDatabase db{};
        if(R_FAILED(ncmOpenContentMetaDatabase(&db, storage))) continue;
        NcmContentMetaKey keys[16];
        s32 total = 0, count = 0;
        if(R_SUCCEEDED(ncmContentMetaDatabaseList(&db, &total, &count, keys, 16, type, application_id, id, id, NcmContentInstallType_Full)))
            for(s32 i = 0; i < count; i++) { found = true; version = std::max(version, keys[i].version); }
        ncmContentMetaDatabaseClose(&db);
    }
    return found;
}

bool HasBaseGame(std::uint64_t application_id) {
    std::uint32_t version = 0;
    if(InstalledVersion(application_id, application_id, NcmContentMetaType_Application, version)) return true;
    NsApplicationContentMetaStatus list[8];
    s32 count = 0;
    if(R_FAILED(nsListApplicationContentMetaStatus(application_id, 0, list, 8, &count))) return false;
    return std::any_of(list, list + std::clamp<s32>(count, 0, 8), [](const auto &s) { return s.meta_type == NcmContentMetaType_Application; });
}

// The system does not do it: each update would leave the one before it on the storage,
// where nothing uses it. Only the same title (an update has always the same ID), of the
// same kind and of a lower version, or the same one in the storage not chosen now.
void RemoveOlderVersions(std::uint64_t application_id, const NcmContentMetaKey &installed, NcmStorageId where, const std::vector<NcmContentId> &keep) {
    for(const auto storage_id : {NcmStorageId_SdCard, NcmStorageId_BuiltInUser}) {
        NcmContentMetaDatabase db{};
        if(R_FAILED(ncmOpenContentMetaDatabase(&db, storage_id))) continue;
        NcmContentMetaKey keys[16];
        s32 total = 0, found = 0;
        if(R_FAILED(ncmContentMetaDatabaseList(&db, &total, &found, keys, 16, static_cast<NcmContentMetaType>(installed.type),
                                               application_id, installed.id, installed.id, NcmContentInstallType_Full))) found = 0;
        ContentStorage storage(storage_id);
        for(s32 i = 0; i < found && storage.IsOpen(); i++) {
            const auto &key = keys[i];
            if(key.id != installed.id || key.type != installed.type || key.version > installed.version || (key.version == installed.version && storage_id == where)) continue;
            NcmContentMetaHeader header{};
            u64 size = 0;
            if(R_FAILED(ncmContentMetaDatabaseGet(&db, &key, &size, &header, sizeof(header))) || size < sizeof(header) || header.content_count == 0) continue;
            std::vector<NcmContentInfo> infos(header.content_count);
            s32 count = 0;
            if(R_FAILED(ncmContentMetaDatabaseListContentInfo(&db, &count, infos.data(), header.content_count, &key, 0)) || count <= 0) continue;
            // The record first: without it nothing asks for the contents any more.
            if(R_FAILED(ncmContentMetaDatabaseRemove(&db, &key)) || R_FAILED(ncmContentMetaDatabaseCommit(&db))) continue;
            for(s32 n = 0; n < count; n++) {
                const auto &id = infos[n].content_id;
                const bool in_use = storage_id == where && std::any_of(keep.begin(), keep.end(), [&](const NcmContentId &k) { return std::memcmp(&k, &id, sizeof(k)) == 0; });
                if(!in_use) storage.Delete(id);
            }
        }
        ncmContentMetaDatabaseClose(&db);
    }
}

bool CanInstall() {
    static const bool can = [] {
        // An emulator may "open" the storage without a session behind it, so it
        // has to answer something: whether it has a content that cannot exist.
        for(const auto id : {NcmStorageId_BuiltInUser, NcmStorageId_SdCard}) {
            NcmContentStorage storage{};
            if(R_FAILED(ncmOpenContentStorage(&storage, id))) continue;
            const NcmContentId none{};
            bool has = false;
            const bool ok = R_SUCCEEDED(ncmContentStorageHas(&storage, &has, &none));
            ncmContentStorageClose(&storage);
            if(ok) return true;
        }
        return false;
    }();
    return can;
}

bool PushApplicationRecord(std::uint64_t base_title_id,
                           NcmStorageId storage_id,
                           const NcmContentMetaKey &key, std::string &error) {
    ContentStorageRecord record{};
    record.meta_key   = key;
    record.storage_id = static_cast<u64>(storage_id);
    Result rc = nsPushApplicationRecord(base_title_id,
                                         NsApplicationRecordType_Installed,
                                         &record, 1);
    if(R_FAILED(rc)) error = ErrorCode(rc);
    return R_SUCCEEDED(rc);
}

bool ImportTicket(const void *tik_data, std::size_t tik_size,
                  const void *cert_data, std::size_t cert_size) {
    Result rc = esImportTicket(tik_data, tik_size, cert_data, cert_size);
    return R_SUCCEEDED(rc);
}

}
