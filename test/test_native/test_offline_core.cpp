#include <unity.h>

#include "blu_ota_decision.h"
#include "bthome_decoder.h"
#include "firmware_check_schedule.h"

using namespace sfm;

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

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_bthome_decoder_works_without_network_or_license_state);
  RUN_TEST(test_bthome_decoder_rejects_malformed_and_encrypted_packets);
  RUN_TEST(test_firmware_schedule_has_no_external_service_dependency);
  RUN_TEST(test_bluetooth_model_decisions_are_local);
  return UNITY_END();
}
