#include "littlefs_backup_metadata_file_system.h"

#include <Arduino.h>
#include <LittleFS.h>

namespace sfm {

bool LittleFsBackupMetadataFileSystem::mount() {
  if (mounted_) return true;
  mounted_ = LittleFS.begin(false);
  return mounted_;
}

bool LittleFsBackupMetadataFileSystem::exists(const char* path) {
  return LittleFS.exists(path);
}

bool LittleFsBackupMetadataFileSystem::readFile(const char* path,
                                               std::string& contents,
                                               size_t maxBytes) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;
  const size_t length = file.size();
  if (!length || length > maxBytes) {
    file.close();
    return false;
  }
  std::string readContents(length, '\0');
  const size_t bytesRead = file.readBytes(&readContents[0], length);
  file.close();
  if (bytesRead != length) return false;
  contents.swap(readContents);
  return true;
}

bool LittleFsBackupMetadataFileSystem::writeFile(const char* path,
                                                const char* contents,
                                                size_t length,
                                                size_t& bytesWritten) {
  bytesWritten = 0;
  File file = LittleFS.open(path, "w");
  if (!file) return false;
  bytesWritten = file.write(
    reinterpret_cast<const uint8_t*>(contents), length);
  file.flush();
  file.close();
  return true;
}

bool LittleFsBackupMetadataFileSystem::remove(const char* path) {
  return !LittleFS.exists(path) || LittleFS.remove(path);
}

bool LittleFsBackupMetadataFileSystem::rename(const char* from,
                                              const char* to) {
  return LittleFS.rename(from, to);
}

}  // namespace sfm
