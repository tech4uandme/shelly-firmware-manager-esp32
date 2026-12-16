#pragma once

#include "backup_metadata_store.h"

namespace sfm {

class LittleFsBackupMetadataFileSystem : public BackupMetadataFileSystem {
 public:
  bool mount() override;
  bool exists(const char* path) override;
  bool readFile(const char* path, std::string& contents,
                size_t maxBytes) override;
  bool writeFile(const char* path, const char* contents, size_t length,
                 size_t& bytesWritten) override;
  bool remove(const char* path) override;
  bool rename(const char* from, const char* to) override;

 private:
  bool mounted_ = false;
};

}  // namespace sfm
