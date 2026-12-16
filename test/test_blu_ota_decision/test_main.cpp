#include <unity.h>

#include "blu_ota_decision.h"

void test_known_model_is_not_supported_for_direct_ota() {
  const sfm::BluOtaDecision decision = sfm::bluOtaDecision(0x0001);

  TEST_ASSERT_NOT_NULL(decision.model);
  TEST_ASSERT_EQUAL_STRING("Shelly BLU Button1", decision.model->name);
  TEST_ASSERT_EQUAL(sfm::BluOtaDecisionStatus::NotSupported, decision.status);
  TEST_ASSERT_EQUAL_STRING("not_supported", sfm::bluOtaDecisionName(decision.status));
  TEST_ASSERT_NOT_NULL(sfm::bluOfficialOtaPath(decision));
}

void test_unknown_model_requires_research_without_official_path() {
  const sfm::BluOtaDecision decision = sfm::bluOtaDecision(0xFFFF);

  TEST_ASSERT_NULL(decision.model);
  TEST_ASSERT_EQUAL(sfm::BluOtaDecisionStatus::ResearchRequired, decision.status);
  TEST_ASSERT_EQUAL_STRING("research_required", sfm::bluOtaDecisionName(decision.status));
  TEST_ASSERT_NULL(sfm::bluOfficialOtaPath(decision));
}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_known_model_is_not_supported_for_direct_ota);
  RUN_TEST(test_unknown_model_requires_research_without_official_path);
  return UNITY_END();
}
