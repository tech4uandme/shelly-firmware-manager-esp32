#include "blu_ota_decision.h"

namespace sfm {
namespace {

const BluOtaModel BLU_MODELS[] = {
  {0x0001, "Shelly BLU Button1", "SBBT-002C"},
  {0x0002, "Shelly BLU DoorWindow", "SBDW-002C"},
  {0x0003, "Shelly BLU HT", "SBHT-003C"},
  {0x0005, "Shelly BLU Motion", "SBMO-003Z"},
  {0x0006, "Shelly BLU Wall Switch 4", "SBBT-004CEU"},
  {0x0007, "Shelly BLU RC Button 4", "SBBT-004CUS"},
  {0x0008, "Shelly BLU TRV", "SBTR-001AEU"},
  {0x0009, "Shelly BLU Remote", "SBRC-005B"},
  {0x000B, "Shelly BLU Weather Station", "SBWS-90CM"},
  {0x000C, "Shelly BLU H&T Display ZB", "SBHT-103C"}
};

}  // namespace

const BluOtaModel* bluModelForDeviceTypeId(uint16_t deviceTypeId) {
  for (const BluOtaModel& model : BLU_MODELS) {
    if (model.deviceTypeId == deviceTypeId) return &model;
  }
  return nullptr;
}

BluOtaDecision bluOtaDecision(uint16_t deviceTypeId) {
  BluOtaDecision decision;
  decision.model = bluModelForDeviceTypeId(deviceTypeId);
  decision.status = decision.model
    ? BluOtaDecisionStatus::NotSupported
    : BluOtaDecisionStatus::ResearchRequired;
  return decision;
}

const char* bluOtaDecisionName(BluOtaDecisionStatus status) {
  switch (status) {
    case BluOtaDecisionStatus::Supported: return "supported";
    case BluOtaDecisionStatus::NotSupported: return "not_supported";
    default: return "research_required";
  }
}

const char* bluOtaDecisionMessage(BluOtaDecisionStatus status) {
  switch (status) {
    case BluOtaDecisionStatus::Supported:
      return "A documented direct OTA path is available.";
    case BluOtaDecisionStatus::NotSupported:
      return "OTA not supported: Direct updates through this manager are not documented.";
    default:
      return "Further research required: Model or direct update path is not mapped.";
  }
}

const char* bluOfficialOtaPath(const BluOtaDecision& decision) {
  return decision.model
    ? "Shelly BLE Debug or Shelly Smart Control"
    : nullptr;
}

}  // namespace sfm
