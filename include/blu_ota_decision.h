#pragma once

#include <cstdint>

namespace sfm {

enum class BluOtaDecisionStatus : uint8_t {
  Supported,
  NotSupported,
  ResearchRequired
};

struct BluOtaModel {
  uint16_t deviceTypeId = 0;
  const char* name = nullptr;
  const char* modelCode = nullptr;
};

struct BluOtaDecision {
  const BluOtaModel* model = nullptr;
  BluOtaDecisionStatus status = BluOtaDecisionStatus::ResearchRequired;
};

const BluOtaModel* bluModelForDeviceTypeId(uint16_t deviceTypeId);
BluOtaDecision bluOtaDecision(uint16_t deviceTypeId);
const char* bluOtaDecisionName(BluOtaDecisionStatus status);
const char* bluOtaDecisionMessage(BluOtaDecisionStatus status);
const char* bluOfficialOtaPath(const BluOtaDecision& decision);

}  // namespace sfm
