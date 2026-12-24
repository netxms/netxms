/*
** NetXMS - Network Management System
** SPDX-License-Identifier: MIT
**
** Tests for consecutive activation and deactivation samples on DCI thresholds
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Check one successful poll against a threshold that needs no value history
 */
static ThresholdCheckResult CheckValue(Threshold& threshold, int32_t sample)
{
   ItemValue value, functionValue, thresholdValue;
   value = sample;
   return threshold.check(value, nullptr, functionValue, thresholdValue, nullptr, nullptr);
}

/**
 * A match during pending deactivation must restart the count of consecutive non-matches
 */
void TestDCIThresholds()
{
   StartTest(L"DCI threshold - interrupted activation and deactivation");
   Threshold threshold;
   json_t *config = json_pack("{s:s,s:i,s:i}", "value", "1", "sampleCount", 5, "deactivationSampleCount", 5);
   threshold.updateFromJson(config);
   json_decref(config);

   for(int i = 0; i < 4; i++)
      AssertTrue(CheckValue(threshold, 1) == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(CheckValue(threshold, 0) == ThresholdCheckResult::ALREADY_INACTIVE);
   for(int i = 0; i < 4; i++)
      AssertTrue(CheckValue(threshold, 1) == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(CheckValue(threshold, 1) == ThresholdCheckResult::ACTIVATED);

   for(int i = 0; i < 4; i++)
      AssertTrue(CheckValue(threshold, 0) == ThresholdCheckResult::ALREADY_ACTIVE);
   AssertTrue(CheckValue(threshold, 1) == ThresholdCheckResult::ALREADY_ACTIVE);
   for(int i = 0; i < 4; i++)
      AssertTrue(CheckValue(threshold, 0) == ThresholdCheckResult::ALREADY_ACTIVE);
   AssertTrue(CheckValue(threshold, 0) == ThresholdCheckResult::DEACTIVATED);
   AssertTrue(CheckValue(threshold, 1) == ThresholdCheckResult::ALREADY_INACTIVE);
   EndTest();

   StartTest(L"DCI error threshold - interrupted deactivation");
   Threshold errorThreshold;
   config = json_pack("{s:s,s:i,s:i}", "function", "error", "sampleCount", 3, "deactivationSampleCount", 2);
   errorThreshold.updateFromJson(config);
   json_decref(config);

   AssertTrue(errorThreshold.checkError(1) == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(errorThreshold.checkError(2) == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(errorThreshold.checkError(3) == ThresholdCheckResult::ACTIVATED);
   AssertTrue(CheckValue(errorThreshold, 0) == ThresholdCheckResult::ALREADY_ACTIVE);
   // A successful poll resets the item's error count, so the next error starts at 1.
   AssertTrue(errorThreshold.checkError(1) == ThresholdCheckResult::ALREADY_ACTIVE);
   AssertTrue(CheckValue(errorThreshold, 0) == ThresholdCheckResult::ALREADY_ACTIVE);
   AssertTrue(CheckValue(errorThreshold, 0) == ThresholdCheckResult::DEACTIVATED);
   EndTest();
}
