#include <unity.h>

#include <ArduinoJson.h>
#include <cstring>
#include <vector>

#include "backup_metadata_codec.h"
#include "backup_model.h"
#include "backup_restore_service.h"
#include "backup_transport.h"
#include "blu_ota_decision.h"
#include "bthome_decoder.h"
#include "device_discovery.h"
#include "device_store_codec.h"
#include "firmware_check_schedule.h"
#include "shelly_adapter.h"
#include "update_job_codec.h"

using namespace sfm;

class MockBackupRestoreTransport : public BackupRestoreTransport {
 public:
  MockBackupRestoreTransport() {
    responseManifest.model = "SNSN-10138";
    responseManifest.appName = "Plus1PM";
    responseManifest.firmwareVersion = "1.2.3";
    responseManifest.encrypted = false;
  }

  struct UploadedChunk {
    uint64_t offset;
    std::vector<uint8_t> bytes;
    bool finalChunk;
  };

  BackupErrorCode inspectRestoreTarget(const Device&, std::string& appName,
                                       uint32_t) override {
    ++inspectCalls;
    appName = "Plus1PM";
    return inspectError;
  }

  BackupErrorCode uploadRestoreChunk(
      const Device&, uint64_t offset, const uint8_t* bytes, size_t length,
      bool finalChunk, BackupRestoreManifest* manifest,
      uint32_t) override {
    UploadedChunk chunk;
    chunk.offset = offset;
    chunk.bytes.assign(bytes, bytes + length);
    chunk.finalChunk = finalChunk;
    chunks.push_back(chunk);
    if (finalChunk && manifest) *manifest = responseManifest;
    return uploadError;
  }

  BackupErrorCode restoreBackup(const Device&, const std::string& key,
                                uint32_t) override {
    ++restoreCalls;
    restoreKey = key;
    return restoreError;
  }

  BackupErrorCode inspectError = BackupErrorCode::None;
  BackupErrorCode uploadError = BackupErrorCode::None;
  BackupErrorCode restoreError = BackupErrorCode::None;
  BackupRestoreManifest responseManifest;
  std::vector<UploadedChunk> chunks;
  std::string restoreKey;
  uint32_t inspectCalls = 0;
  uint32_t restoreCalls = 0;
};

void test_bthome_decoder_works_without_network_or_license_state() {
  const uint8_t packet[] = {0x40, 0x01, 100, 0x02, 0x10, 0x27};
  const BTHomeData decoded = decodeBTHomeV2(packet, sizeof(packet));

  TEST_ASSERT_EQUAL(BTHomeStatus::Decoded, decoded.status);
  TEST_ASSERT_TRUE(decoded.hasBattery);
  TEST_ASSERT_EQUAL_UINT8(100, decoded.batteryPercent);
  TEST_ASSERT_TRUE(decoded.hasTemperature);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 100.0f, decoded.temperatureC);
}

void test_bthome_decoder_rejects_malformed_and_encrypted_packets() {
  const uint8_t invalid[] = {0x40, 0x01, 101};
  const uint8_t encrypted[] = {0x41, 0x01, 50};

  TEST_ASSERT_EQUAL(BTHomeStatus::Unknown,
                    decodeBTHomeV2(invalid, sizeof(invalid)).status);
  TEST_ASSERT_EQUAL(BTHomeStatus::Encrypted,
                    decodeBTHomeV2(encrypted, sizeof(encrypted)).status);
  TEST_ASSERT_EQUAL(BTHomeStatus::Unknown,
                    decodeBTHomeV2(invalid, sizeof(invalid), true).status);
}

void test_firmware_schedule_has_no_external_service_dependency() {
  FirmwareCheckSchedule schedule(100, 20);
  schedule.start(1000);

  TEST_ASSERT_FALSE(schedule.isDue(1019));
  TEST_ASSERT_TRUE(schedule.begin(1020));
  TEST_ASSERT_TRUE(schedule.running());
  TEST_ASSERT_FALSE(schedule.begin(1020));

  schedule.finish(1050);
  TEST_ASSERT_FALSE(schedule.isDue(1149));
  TEST_ASSERT_TRUE(schedule.isDue(1150));
}

void test_bluetooth_model_decisions_are_local() {
  const BluOtaDecision known = bluOtaDecision(0x0001);
  const BluOtaDecision unknown = bluOtaDecision(0xFFFF);

  TEST_ASSERT_NOT_NULL(known.model);
  TEST_ASSERT_EQUAL(BluOtaDecisionStatus::NotSupported, known.status);
  TEST_ASSERT_NULL(unknown.model);
  TEST_ASSERT_EQUAL(BluOtaDecisionStatus::ResearchRequired, unknown.status);
}

void test_gen2_device_info_reads_only_supported_integer_generations() {
  const char* payloads[] = {
    "{\"id\":\"shellyplus1-abc\",\"model\":\"SNSW-001P16EU\","
      "\"gen\":2,\"ver\":\"1.0.0\"}",
    "{\"id\":\"shelly1-abc\",\"model\":\"SNSW-001X16EU\","
      "\"gen\":3,\"ver\":\"1.0.0\"}",
    "{\"id\":\"shelly1-abc\",\"model\":\"SNSW-001X16EU\","
      "\"gen\":4,\"ver\":\"1.0.0\"}"
  };
  const HardwareGeneration expected[] = {
    HardwareGeneration::Gen2,
    HardwareGeneration::Gen3,
    HardwareGeneration::Gen4
  };

  for (size_t i = 0; i < sizeof(payloads) / sizeof(payloads[0]); ++i) {
    const AdapterResult parsed = parseGen2DeviceInfo(payloads[i]);
    TEST_ASSERT_EQUAL(DeviceError::None, parsed.error);
    TEST_ASSERT_EQUAL(Generation::Gen2Plus, parsed.device.generation);
    TEST_ASSERT_EQUAL(expected[i], parsed.device.hardwareGeneration);
  }
}

void test_gen2_device_info_keeps_compatibility_for_unknown_generation_values() {
  const char* payloads[] = {
    "{\"id\":\"shellyplus1-abc\",\"model\":\"SNSW-001P16EU\","
      "\"ver\":\"1.0.0\"}",
    "{\"id\":\"shellyplus1-abc\",\"model\":\"SNSW-001P16EU\","
      "\"gen\":\"3\",\"ver\":\"1.0.0\"}",
    "{\"id\":\"shellyplus1-abc\",\"model\":\"SNSW-001P16EU\","
      "\"gen\":2.5,\"ver\":\"1.0.0\"}",
    "{\"id\":\"shellyplus1-abc\",\"model\":\"SNSW-001P16EU\","
      "\"gen\":5,\"ver\":\"1.0.0\"}"
  };

  for (const char* payload : payloads) {
    const AdapterResult parsed = parseGen2DeviceInfo(payload);
    TEST_ASSERT_EQUAL(DeviceError::None, parsed.error);
    TEST_ASSERT_EQUAL(Generation::Gen2Plus, parsed.device.generation);
    TEST_ASSERT_EQUAL(HardwareGeneration::Unknown,
                      parsed.device.hardwareGeneration);
  }
}

void test_device_store_codec_migrates_missing_hardware_generation_and_roundtrips() {
  const char legacy[] =
    "{\"schemaVersion\":3,\"devices\":[{\"id\":\"shellyplus1-abc\","
    "\"ip\":\"192.168.1.10\",\"generation\":\"gen2+\"}]}";
  std::vector<Device> devices;
  StoreError error = StoreError::None;

  TEST_ASSERT_TRUE(decodeDevices(legacy, sizeof(legacy) - 1, devices, error));
  TEST_ASSERT_EQUAL(StoreError::None, error);
  TEST_ASSERT_EQUAL_UINT(1, devices.size());
  TEST_ASSERT_EQUAL(HardwareGeneration::Unknown,
                    devices[0].hardwareGeneration);

  devices[0].hardwareGeneration = HardwareGeneration::Gen3;
  JsonDocument document;
  TEST_ASSERT_TRUE(encodeDevices(devices, document));
  TEST_ASSERT_EQUAL(DEVICE_SCHEMA_VERSION, document["schemaVersion"].as<uint8_t>());
  TEST_ASSERT_EQUAL_STRING("gen3",
                           document["devices"][0]["hardwareGeneration"].as<const char*>());

  std::vector<char> encoded(measureJson(document) + 1);
  const size_t length = serializeJson(document, encoded.data(), encoded.size());
  std::vector<Device> restored;
  TEST_ASSERT_TRUE(decodeDevices(encoded.data(), length, restored, error));
  TEST_ASSERT_EQUAL(StoreError::None, error);
  TEST_ASSERT_EQUAL(HardwareGeneration::Gen3, restored[0].hardwareGeneration);
}

void test_discovery_merge_preserves_unknown_and_updates_known_hardware_generation() {
  Device existing;
  existing.stableId = "shellyplus1-abc";
  existing.ip = "192.168.1.10";
  existing.generation = Generation::Gen2Plus;
  existing.hardwareGeneration = HardwareGeneration::Gen3;
  std::vector<Device> devices(1, existing);

  Device discovered;
  discovered.stableId = existing.stableId;
  discovered.ip = existing.ip;
  discovered.generation = Generation::Gen2Plus;
  size_t index = 0;
  TEST_ASSERT_TRUE(upsertDiscoveredDevice(devices, discovered, index));
  TEST_ASSERT_EQUAL(HardwareGeneration::Gen3,
                    devices[index].hardwareGeneration);

  discovered.hardwareGeneration = HardwareGeneration::Gen4;
  TEST_ASSERT_TRUE(upsertDiscoveredDevice(devices, discovered, index));
  TEST_ASSERT_EQUAL(HardwareGeneration::Gen4,
                    devices[index].hardwareGeneration);
}

void test_update_job_codec_migrates_schema_v1_without_inventing_source_version() {
  const char legacy[] =
    "{\"schemaVersion\":1,\"nextId\":8,\"jobs\":[{"
    "\"id\":7,\"deviceId\":\"shelly-1\",\"deviceIp\":\"192.168.1.10\","
    "\"deviceLabel\":\"Kitchen\",\"targetVersion\":\"2.2.3\","
    "\"channel\":\"stable\",\"generation\":\"gen2+\","
    "\"state\":\"succeeded\",\"message\":\"Installed\","
    "\"createdMs\":10,\"updatedMs\":20,\"startedMs\":15}]}";
  std::vector<UpdateJob> jobs;
  uint32_t nextId = 0;
  UpdateStoreError error = UpdateStoreError::None;

  TEST_ASSERT_TRUE(decodeUpdateJobs(legacy, sizeof(legacy) - 1, jobs, nextId,
                                    error));
  TEST_ASSERT_EQUAL(UpdateStoreError::None, error);
  TEST_ASSERT_EQUAL_UINT32(8, nextId);
  TEST_ASSERT_EQUAL_UINT(1, jobs.size());
  TEST_ASSERT_TRUE(jobs[0].sourceVersion.empty());
  TEST_ASSERT_EQUAL_STRING("2.2.3", jobs[0].targetVersion.c_str());
  TEST_ASSERT_EQUAL(UpdateJobState::Succeeded, jobs[0].state);
  TEST_ASSERT_EQUAL_STRING("Installed", jobs[0].message.c_str());
  TEST_ASSERT_EQUAL_UINT32(10, jobs[0].createdMs);
  TEST_ASSERT_EQUAL_UINT32(20, jobs[0].updatedMs);

  JsonDocument encoded;
  TEST_ASSERT_TRUE(encodeUpdateJobs(jobs, nextId, encoded));
  TEST_ASSERT_EQUAL_UINT8(2, encoded["schemaVersion"].as<uint8_t>());
  TEST_ASSERT_TRUE(encoded["jobs"][0]["sourceVersion"].isUnbound());
}

void test_update_job_codec_roundtrips_source_and_target_versions() {
  UpdateJob job;
  job.id = 1;
  job.deviceId = "shelly-1";
  job.deviceIp = "192.168.1.10";
  job.deviceLabel = "Kitchen";
  job.sourceVersion = "2.2.2";
  job.targetVersion = "2.2.3";
  job.channel = "stable";
  job.generation = Generation::Gen2Plus;
  job.state = UpdateJobState::Succeeded;
  job.message = "Installed";
  job.createdMs = 10;
  job.updatedMs = 20;
  std::vector<UpdateJob> jobs(1, job);
  JsonDocument encoded;
  TEST_ASSERT_TRUE(encodeUpdateJobs(jobs, 2, encoded));

  std::vector<char> json(measureJson(encoded) + 1);
  const size_t length = serializeJson(encoded, json.data(), json.size());
  std::vector<UpdateJob> decoded;
  uint32_t nextId = 0;
  UpdateStoreError error = UpdateStoreError::None;
  TEST_ASSERT_TRUE(decodeUpdateJobs(json.data(), length, decoded, nextId,
                                    error));
  TEST_ASSERT_EQUAL(UpdateStoreError::None, error);
  TEST_ASSERT_EQUAL_UINT32(2, nextId);
  TEST_ASSERT_EQUAL_UINT(1, decoded.size());
  TEST_ASSERT_EQUAL_STRING("2.2.2", decoded[0].sourceVersion.c_str());
  TEST_ASSERT_EQUAL_STRING("2.2.3", decoded[0].targetVersion.c_str());
}

void test_update_job_codec_rejects_non_string_source_version() {
  const char invalid[] =
    "{\"schemaVersion\":2,\"nextId\":2,\"jobs\":[{"
    "\"id\":1,\"deviceId\":\"shelly-1\",\"deviceIp\":\"192.168.1.10\","
    "\"targetVersion\":\"2.2.3\",\"sourceVersion\":222,"
    "\"channel\":\"stable\",\"generation\":\"gen2+\","
    "\"state\":\"queued\",\"createdMs\":10,\"updatedMs\":10}]}";
  std::vector<UpdateJob> jobs;
  uint32_t nextId = 0;
  UpdateStoreError error = UpdateStoreError::None;

  TEST_ASSERT_FALSE(decodeUpdateJobs(invalid, sizeof(invalid) - 1, jobs,
                                     nextId, error));
  TEST_ASSERT_EQUAL(UpdateStoreError::InvalidDocument, error);
}

void test_backup_filename_is_portable_bounded_and_has_one_zip_suffix() {
  const std::string normalized = normalizeBackupFileName(
    "Ráw/Name:\"\\..ZIP.zip", "device/42", 7);
  TEST_ASSERT_EQUAL_STRING("R-w-Name.zip", normalized.c_str());
  TEST_ASSERT_TRUE(isValidBackupFileName(normalized));

  const std::string fallback = normalizeBackupFileName("", "device/42", 7);
  TEST_ASSERT_EQUAL_STRING("shelly-device-42-backup-7.zip", fallback.c_str());
  TEST_ASSERT_TRUE(isValidBackupFileName(fallback));
  TEST_ASSERT_EQUAL_STRING(fallback.c_str(),
    normalizeBackupFileName(".ZIP ", "device/42", 7).c_str());

  const std::string longName = normalizeBackupFileName(
    std::string(200, 'a'), "device/42", 7);
  TEST_ASSERT_EQUAL_UINT(MAX_BACKUP_FILENAME_LENGTH, longName.size());
  TEST_ASSERT_TRUE(isValidBackupFileName(longName));
  TEST_ASSERT_FALSE(isValidBackupFileName("unsafe\"name.zip"));
  TEST_ASSERT_FALSE(isValidBackupFileName("name.zip.zip"));
}

void test_backup_metadata_v1_migrates_with_safe_filename_fallback() {
  const char json[] =
    "{\"schemaVersion\":1,\"nextId\":8,\"jobs\":[{"
    "\"id\":7,\"deviceId\":\"device/42\",\"deviceLabel\":\"Shelly\","
    "\"model\":\"Plus 1\",\"firmwareVersion\":\"1.0\","
    "\"generation\":\"gen2+\",\"trigger\":\"manual\","
    "\"updateJobId\":0,\"state\":\"failed\","
    "\"errorCode\":\"manager_restarted\","
    "\"timestampKind\":\"uptime_milliseconds\",\"timestampValue\":123,"
    "\"updatedUptimeMs\":123,\"sizeBytes\":0,\"checksumSha256\":\"\"}]}";
  std::vector<BackupJob> jobs;
  uint32_t nextId = 0;
  BackupMetadataCodecError error = BackupMetadataCodecError::None;
  bool migrated = false;

  TEST_ASSERT_TRUE(decodeBackupJobs(json, strlen(json), jobs, nextId, error,
                                    &migrated));
  TEST_ASSERT_TRUE(error == BackupMetadataCodecError::None);
  TEST_ASSERT_TRUE(migrated);
  TEST_ASSERT_EQUAL_UINT32(8, nextId);
  TEST_ASSERT_EQUAL_UINT(1, jobs.size());
  TEST_ASSERT_EQUAL_STRING("shelly-device-42-backup-7.zip",
                           jobs[0].fileName.c_str());

  std::string missingV2Filename(json);
  const size_t versionField = missingV2Filename.find("\"schemaVersion\":1");
  TEST_ASSERT_TRUE(versionField != std::string::npos);
  missingV2Filename.replace(versionField,
    sizeof("\"schemaVersion\":1") - 1, "\"schemaVersion\":2");
  TEST_ASSERT_FALSE(decodeBackupJobs(missingV2Filename.c_str(),
    missingV2Filename.size(), jobs, nextId, error));
  TEST_ASSERT_TRUE(error == BackupMetadataCodecError::InvalidDocument);
}

void test_backup_metadata_v2_persists_filename() {
  BackupJob job;
  job.id = 7;
  job.deviceId = "device-42";
  job.fileName = "kitchen-plus-1-backup.zip";
  job.model = "Plus 1";
  job.firmwareVersion = "1.0";
  job.generation = Generation::Gen2Plus;
  job.state = BackupState::Failed;
  job.errorCode = BackupErrorCode::ManagerRestarted;
  std::vector<BackupJob> source(1, job);
  JsonDocument document;
  TEST_ASSERT_TRUE(encodeBackupJobs(source, 8, document));

  std::vector<char> encoded(measureJson(document) + 1);
  const size_t length = serializeJson(document, encoded.data(), encoded.size());
  std::vector<BackupJob> decoded;
  uint32_t nextId = 0;
  BackupMetadataCodecError error = BackupMetadataCodecError::None;
  bool migrated = true;

  TEST_ASSERT_TRUE(decodeBackupJobs(encoded.data(), length, decoded, nextId,
                                    error, &migrated));
  TEST_ASSERT_FALSE(migrated);
  TEST_ASSERT_EQUAL_UINT(1, decoded.size());
  TEST_ASSERT_EQUAL_STRING(job.fileName.c_str(), decoded[0].fileName.c_str());
}

void test_backup_restore_upload_protocol_encodes_and_marks_final_chunk() {
  const uint8_t bytes[] = {0x50, 0x4b, 0x03, 0x04, 0xff};
  const std::string request = makeUploadBackupRpcRequest(
    9, 1024, bytes, sizeof(bytes), true);
  JsonDocument document;
  TEST_ASSERT_FALSE(deserializeJson(document, request));
  TEST_ASSERT_EQUAL_STRING("Sys.UploadBackup",
                           document["method"].as<const char*>());
  TEST_ASSERT_EQUAL_UINT64(1024, document["params"]["offset"].as<uint64_t>());
  TEST_ASSERT_EQUAL_STRING("UEsDBP8=",
                           document["params"]["data"].as<const char*>());
  TEST_ASSERT_TRUE(document["params"]["final"].as<bool>());
}

void test_backup_create_requests_encryption_and_extracts_generated_key() {
  const std::string encryptedRequest = makeCreateBackupRpcRequest(4, true);
  JsonDocument encryptedDocument;
  TEST_ASSERT_FALSE(deserializeJson(encryptedDocument, encryptedRequest));
  TEST_ASSERT_EQUAL_STRING("Sys.CreateBackup",
                           encryptedDocument["method"].as<const char*>());
  TEST_ASSERT_TRUE(encryptedDocument["params"]["encrypt"].as<bool>());

  const char encryptedResponse[] =
    "{\"id\":4,\"result\":{\"restart_required\":true,\"key\":\"Shelly-key-42\"}}";
  std::string key;
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    parseBackupCreateResponse(encryptedResponse, strlen(encryptedResponse),
                              true, key));
  TEST_ASSERT_EQUAL_STRING("Shelly-key-42", key.c_str());

  const char missingKey[] =
    "{\"id\":4,\"result\":{\"restart_required\":true}}";
  TEST_ASSERT_EQUAL(BackupErrorCode::CreateFailed,
    parseBackupCreateResponse(missingKey, strlen(missingKey), true, key));
  TEST_ASSERT_TRUE(key.empty());

  const char invalidKey[] =
    "{\"id\":4,\"result\":{\"restart_required\":true,"
    "\"key\":\"bad\\r\\nkey\"}}";
  TEST_ASSERT_EQUAL(BackupErrorCode::CreateFailed,
    parseBackupCreateResponse(invalidKey, strlen(invalidKey), true, key));
  TEST_ASSERT_TRUE(key.empty());

  const std::string unencryptedRequest = makeCreateBackupRpcRequest(5, false);
  JsonDocument unencryptedDocument;
  TEST_ASSERT_FALSE(deserializeJson(unencryptedDocument, unencryptedRequest));
  TEST_ASSERT_FALSE(unencryptedDocument["params"]["encrypt"].as<bool>());
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    parseBackupCreateResponse(missingKey, strlen(missingKey), false, key));
}

void test_backup_download_accepts_result_and_direct_payload_shapes() {
  const char wrapped[] =
    "{\"id\":1,\"result\":{\"data\":\"UEsDBA==\",\"left\":17485}}";
  BackupRpcChunkResult wrappedResult =
    parseBackupDownloadChunk(wrapped, strlen(wrapped));
  TEST_ASSERT_EQUAL(BackupErrorCode::None, wrappedResult.errorCode);
  TEST_ASSERT_EQUAL_UINT(4, wrappedResult.chunk.bytes.size());
  TEST_ASSERT_EQUAL_UINT64(17485, wrappedResult.chunk.remainingBytes);

  const char direct[] =
    "{\"data\":\"UEsDBA==\",\"left\":17485}";
  BackupRpcChunkResult directResult =
    parseBackupDownloadChunk(direct, strlen(direct));
  TEST_ASSERT_EQUAL(BackupErrorCode::None, directResult.errorCode);
  TEST_ASSERT_EQUAL_UINT(4, directResult.chunk.bytes.size());
  TEST_ASSERT_EQUAL_UINT64(17485, directResult.chunk.remainingBytes);
}

void test_backup_ready_status_requires_backup_metadata() {
  const char ready[] = "{\"id\":1,\"result\":{\"backup\":{\"size\":17485}}}";
  const char direct[] = "{\"backup\":{\"size\":17485}}";
  const char notReady[] = "{\"id\":1,\"result\":{\"restart_required\":false}}";
  TEST_ASSERT_TRUE(parseBackupReadyStatusResponse(ready, strlen(ready)));
  TEST_ASSERT_TRUE(parseBackupReadyStatusResponse(direct, strlen(direct)));
  TEST_ASSERT_FALSE(parseBackupReadyStatusResponse(notReady, strlen(notReady)));
}

void test_backup_restore_manifest_is_required_and_bounded() {
  const char uploadAck[] = "{\"id\":1,\"result\":null}";
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    parseBackupUploadResponse(uploadAck, strlen(uploadAck), false, nullptr));
  TEST_ASSERT_EQUAL(BackupErrorCode::IntegrityCheckFailed,
    parseBackupUploadResponse("{\"id\":1}", 8, false, nullptr));

  const char valid[] =
    "{\"id\":1,\"result\":{\"manifest\":{\"model\":\"SNSN-10138\","
    "\"app_name\":\"Plus1PM\",\"fw_ver\":\"1.2.3\","
    "\"encrypt\":true}}}";
  BackupRestoreManifest manifest;
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    parseBackupUploadResponse(valid, strlen(valid), true, &manifest));
  TEST_ASSERT_EQUAL_STRING("SNSN-10138", manifest.model.c_str());
  TEST_ASSERT_EQUAL_STRING("Plus1PM", manifest.appName.c_str());
  TEST_ASSERT_EQUAL_STRING("1.2.3", manifest.firmwareVersion.c_str());
  TEST_ASSERT_TRUE(manifest.encrypted);

  const char malformed[] =
    "{\"id\":1,\"result\":{\"manifest\":{\"model\":\"SNSN-10138\","
    "\"app_name\":\"Plus1PM\",\"encrypt\":false}}}";
  TEST_ASSERT_EQUAL(BackupErrorCode::IntegrityCheckFailed,
    parseBackupUploadResponse(malformed, strlen(malformed), true, &manifest));
  const char rpcError[] =
    "{\"id\":1,\"error\":{\"code\":-32601,\"message\":\"Unavailable\"}}";
  TEST_ASSERT_EQUAL(BackupErrorCode::MethodUnavailable,
    parseBackupUploadResponse(rpcError, strlen(rpcError), true, &manifest));
}

void test_backup_restore_acknowledges_rpc_result_even_when_null() {
  const char response[] = "{\"id\":1,\"result\":null}";
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    parseBackupRestoreResponse(response, strlen(response)));
  TEST_ASSERT_EQUAL(BackupErrorCode::DownloadFailed,
    parseBackupRestoreResponse("{\"id\":1}", 8));
}

void test_backup_restore_requests_never_require_or_log_a_key() {
  const std::string withoutKey = makeRestoreBackupRpcRequest(4, "");
  JsonDocument noKeyDocument;
  TEST_ASSERT_FALSE(deserializeJson(noKeyDocument, withoutKey));
  TEST_ASSERT_EQUAL_STRING("Sys.RestoreBackup",
                           noKeyDocument["method"].as<const char*>());
  TEST_ASSERT_TRUE(noKeyDocument["params"].isUnbound());

  const std::string withKey = makeRestoreBackupRpcRequest(5, "safe-key");
  JsonDocument keyDocument;
  TEST_ASSERT_FALSE(deserializeJson(keyDocument, withKey));
  TEST_ASSERT_EQUAL_STRING("safe-key",
                           keyDocument["params"]["key"].as<const char*>());
}

void test_backup_restore_service_streams_in_order_and_checks_manifest() {
  MockBackupRestoreTransport transport;
  BackupRestoreService service(transport);
  Device device;
  device.stableId = "shelly-1";
  device.generation = Generation::Gen2Plus;
  device.model = "SNSN-10138";
  device.firmware = "1.2.3";
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.begin(device, "", 1000));

  std::vector<uint8_t> archive(MAX_BACKUP_CHUNK_BYTES + 1, 0x2a);
  archive[0] = 'P';
  archive[1] = 'K';
  archive[2] = 0x03;
  archive[3] = 0x04;
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.append(archive.data(), archive.size(), 1000));
  TEST_ASSERT_EQUAL_UINT64(archive.size(), service.receivedBytes());
  TEST_ASSERT_EQUAL_UINT(1, transport.chunks.size());
  TEST_ASSERT_EQUAL_UINT64(0, transport.chunks[0].offset);
  TEST_ASSERT_FALSE(transport.chunks[0].finalChunk);
  TEST_ASSERT_EQUAL(BackupErrorCode::None, service.finish(1000));
  TEST_ASSERT_EQUAL_UINT(2, transport.chunks.size());
  TEST_ASSERT_EQUAL_UINT64(MAX_BACKUP_CHUNK_BYTES,
                           transport.chunks[1].offset);
  TEST_ASSERT_TRUE(transport.chunks[1].finalChunk);
  TEST_ASSERT_EQUAL_UINT32(1, transport.restoreCalls);

  service.reset();
  transport.chunks.clear();
  transport.restoreCalls = 0;
  transport.responseManifest.model = "different-model";
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.begin(device, "", 1000));
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.append(archive.data(), archive.size(), 1000));
  TEST_ASSERT_EQUAL(BackupErrorCode::CompatibilityUnknown,
                   service.finish(1000));
  TEST_ASSERT_EQUAL_UINT32(0, transport.restoreCalls);
}

void test_backup_restore_service_requires_key_and_enforces_size_limit() {
  MockBackupRestoreTransport transport;
  BackupRestoreService service(transport);
  Device device;
  device.stableId = "shelly-1";
  device.generation = Generation::Gen2Plus;
  device.model = "SNSN-10138";
  device.firmware = "1.2.3";
  transport.responseManifest.encrypted = true;
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.begin(device, "", 1000));
  const uint8_t archive[] = {'P', 'K', 0x03, 0x04, 0x01};
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.append(archive, sizeof(archive), 1000));
  TEST_ASSERT_EQUAL(BackupErrorCode::AuthenticationRequired,
                   service.finish(1000));
  TEST_ASSERT_EQUAL_UINT32(0, transport.restoreCalls);

  service.reset();
  std::vector<uint8_t> tooLarge(MAX_BACKUP_RESTORE_ARCHIVE_BYTES + 1, 0);
  TEST_ASSERT_EQUAL(BackupErrorCode::None,
    service.begin(device, "decryption-key", 1000));
  TEST_ASSERT_EQUAL(BackupErrorCode::TransferLimitExceeded,
    service.append(tooLarge.data(), tooLarge.size(), 1000));
}

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_bthome_decoder_works_without_network_or_license_state);
  RUN_TEST(test_bthome_decoder_rejects_malformed_and_encrypted_packets);
  RUN_TEST(test_firmware_schedule_has_no_external_service_dependency);
  RUN_TEST(test_bluetooth_model_decisions_are_local);
  RUN_TEST(test_gen2_device_info_reads_only_supported_integer_generations);
  RUN_TEST(test_gen2_device_info_keeps_compatibility_for_unknown_generation_values);
  RUN_TEST(test_device_store_codec_migrates_missing_hardware_generation_and_roundtrips);
  RUN_TEST(test_discovery_merge_preserves_unknown_and_updates_known_hardware_generation);
  RUN_TEST(test_update_job_codec_migrates_schema_v1_without_inventing_source_version);
  RUN_TEST(test_update_job_codec_roundtrips_source_and_target_versions);
  RUN_TEST(test_update_job_codec_rejects_non_string_source_version);
  RUN_TEST(test_backup_filename_is_portable_bounded_and_has_one_zip_suffix);
  RUN_TEST(test_backup_metadata_v1_migrates_with_safe_filename_fallback);
  RUN_TEST(test_backup_metadata_v2_persists_filename);
  RUN_TEST(test_backup_restore_upload_protocol_encodes_and_marks_final_chunk);
  RUN_TEST(test_backup_create_requests_encryption_and_extracts_generated_key);
  RUN_TEST(test_backup_download_accepts_result_and_direct_payload_shapes);
  RUN_TEST(test_backup_ready_status_requires_backup_metadata);
  RUN_TEST(test_backup_restore_manifest_is_required_and_bounded);
  RUN_TEST(test_backup_restore_acknowledges_rpc_result_even_when_null);
  RUN_TEST(test_backup_restore_requests_never_require_or_log_a_key);
  RUN_TEST(test_backup_restore_service_streams_in_order_and_checks_manifest);
  RUN_TEST(test_backup_restore_service_requires_key_and_enforces_size_limit);
  return UNITY_END();
}
