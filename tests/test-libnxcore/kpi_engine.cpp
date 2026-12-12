/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: kpi_engine.cpp
**
** Unit tests for KPI engine parts that work without a server: bounds of facility-local days,
** selection of days for engine cycle, and skip of days with unchanged input.
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

#define TZ_RULE "EET-2EEST,M3.5.0/3,M10.5.0/4"

#define START_20260328  1774648800   // 2026-03-27 22:00:00 UTC
#define START_20260329  1774735200   // 2026-03-28 22:00:00 UTC
#define START_20260330  1774818000   // 2026-03-29 21:00:00 UTC
#define START_20260331  1774904400   // 2026-03-30 21:00:00 UTC

typedef std::vector<std::pair<int32_t, KpiDayState>> DayStates;

/**
 * Plan engine days with margin of one hour and settlement lag of 5 days
 */
static std::vector<KpiDayPlan> Plan(const TimeZoneRule& rule, time_t now, int32_t clipDay, const DayStates& existingDays)
{
   std::vector<KpiDayPlan> plan;
   PlanKpiEngineDays(rule, now, 3600, 5, clipDay, existingDays, &plan);
   return plan;
}

/**
 * Test day enumeration and selection of days for engine cycle
 */
void TestKpiEngineDays()
{
   TimeZoneRule rule(TZ_RULE);
   AssertTrue(rule.isValid());

   StartTest(_T("KPI engine - day bounds"));
   {
      AssertEquals(AddDaysToKpiDay(20260228, 1), 20260301);
      AssertEquals(AddDaysToKpiDay(20240228, 1), 20240229);
      AssertEquals(AddDaysToKpiDay(20260101, -1), 20251231);
      AssertEquals(AddDaysToKpiDay(20260230, 1), 0);

      KpiDayPlan plan;
      GetKpiDayPlan(rule, 20260328, START_20260331, 5, &plan);
      AssertEquals(plan.day, 20260328);
      AssertEquals(static_cast<int64_t>(plan.start), static_cast<int64_t>(START_20260328));
      AssertEquals(static_cast<int64_t>(plan.end - plan.start), static_cast<int64_t>(24 * 3600));
      AssertFalse(plan.settle);

      GetKpiDayPlan(rule, 20260329, START_20260331, 5, &plan);   // switch to daylight saving time
      AssertEquals(static_cast<int64_t>(plan.start), static_cast<int64_t>(START_20260329));
      AssertEquals(static_cast<int64_t>(plan.end - plan.start), static_cast<int64_t>(23 * 3600));
      AssertEquals(static_cast<int64_t>(plan.end), static_cast<int64_t>(START_20260330));

      GetKpiDayPlan(rule, 20261025, START_20260331, 5, &plan);   // switch to standard time
      AssertEquals(static_cast<int64_t>(plan.start), static_cast<int64_t>(1792875600));
      AssertEquals(static_cast<int64_t>(plan.end - plan.start), static_cast<int64_t>(25 * 3600));

      // Settlement point is reached given number of days after the end of the day
      GetKpiDayPlan(rule, 20260328, START_20260329 + 5 * 86400 - 1, 5, &plan);
      AssertFalse(plan.settle);
      GetKpiDayPlan(rule, 20260328, START_20260329 + 5 * 86400, 5, &plan);
      AssertTrue(plan.settle);
      GetKpiDayPlan(rule, 20260328, START_20260329, 0, &plan);
      AssertTrue(plan.settle);
   }
   EndTest();

   StartTest(_T("KPI engine - computable days"));
   {
      // Day is computable when the margin has passed after its end
      AssertEquals(GetLastComputableKpiDay(rule, START_20260330 + 3599, 3600), 20260328);
      AssertEquals(GetLastComputableKpiDay(rule, START_20260330 + 3600, 3600), 20260329);
      AssertEquals(GetLastComputableKpiDay(rule, START_20260330, 0), 20260329);
      AssertEquals(GetLastComputableKpiDay(rule, START_20260331 + 7199, 7200), 20260329);
      AssertEquals(GetLastComputableKpiDay(rule, START_20260331 + 7200, 7200), 20260330);
   }
   EndTest();

   time_t now = START_20260331 + 3600;

   StartTest(_T("KPI engine - cycle days of facility without records"));
   {
      // Last "settlement lag + 1" computable days
      std::vector<KpiDayPlan> plan = Plan(rule, now, 0, DayStates());
      AssertEquals(static_cast<int>(plan.size()), 6);
      AssertEquals(plan[0].day, 20260325);
      AssertEquals(plan[5].day, 20260330);
      AssertEquals(static_cast<int64_t>(plan[4].end - plan[4].start), static_cast<int64_t>(23 * 3600));
      AssertTrue(plan[0].settle);    // its end was exactly 5 * 86400 seconds ago
      AssertFalse(plan[1].settle);

      // Nothing is computable before the margin has passed
      plan = Plan(rule, now - 1, 0, DayStates());
      AssertEquals(static_cast<int>(plan.size()), 6);
      AssertEquals(plan[5].day, 20260329);
   }
   EndTest();

   StartTest(_T("KPI engine - clip day and facility in design"));
   {
      std::vector<KpiDayPlan> plan = Plan(rule, now, 20260329, DayStates());
      AssertEquals(static_cast<int>(plan.size()), 2);
      AssertEquals(plan[0].day, 20260329);
      AssertEquals(plan[1].day, 20260330);

      plan = Plan(rule, now, 20260331, DayStates());
      AssertTrue(plan.empty());

      plan = Plan(rule, now, 20260101, DayStates());
      AssertEquals(static_cast<int>(plan.size()), 6);

      // Records made before the clip day was declared do not bring days before it back
      DayStates existingDays;
      existingDays.push_back(std::make_pair(20260320, KpiDayState::PROVISIONAL));
      plan = Plan(rule, now, 20260329, existingDays);
      AssertEquals(static_cast<int>(plan.size()), 2);
      AssertEquals(plan[0].day, 20260329);

      plan = Plan(rule, now, -1, existingDays);
      AssertTrue(plan.empty());
   }
   EndTest();

   StartTest(_T("KPI engine - settled days and catch-up"));
   {
      DayStates existingDays;
      existingDays.push_back(std::make_pair(20260326, KpiDayState::SETTLED));
      existingDays.push_back(std::make_pair(20260327, KpiDayState::SETTLED));
      existingDays.push_back(std::make_pair(20260328, KpiDayState::PROVISIONAL));
      std::vector<KpiDayPlan> plan = Plan(rule, now, 0, existingDays);
      AssertEquals(static_cast<int>(plan.size()), 3);
      AssertEquals(plan[0].day, 20260328);
      AssertEquals(plan[2].day, 20260330);

      // Everything is settled and nothing new is computable
      existingDays[2].second = KpiDayState::SETTLED;
      existingDays.push_back(std::make_pair(20260329, KpiDayState::SETTLED));
      existingDays.push_back(std::make_pair(20260330, KpiDayState::SETTLED));
      plan = Plan(rule, now, 0, existingDays);
      AssertTrue(plan.empty());

      // Gap after downtime: every day after the last record is caught up, days past their settlement point are to be settled
      existingDays.clear();
      existingDays.push_back(std::make_pair(20260318, KpiDayState::SETTLED));
      existingDays.push_back(std::make_pair(20260319, KpiDayState::PROVISIONAL));
      plan = Plan(rule, now, 0, existingDays);
      AssertEquals(static_cast<int>(plan.size()), 12);
      AssertEquals(plan[0].day, 20260319);
      AssertEquals(plan[11].day, 20260330);
      AssertTrue(plan[0].settle);
      AssertTrue(plan[6].settle);     // 20260325
      AssertFalse(plan[7].settle);

      // Gap within records is filled as well
      existingDays.clear();
      existingDays.push_back(std::make_pair(20260326, KpiDayState::SETTLED));
      existingDays.push_back(std::make_pair(20260329, KpiDayState::SETTLED));
      plan = Plan(rule, now, 0, existingDays);
      AssertEquals(static_cast<int>(plan.size()), 3);
      AssertEquals(plan[0].day, 20260327);
      AssertEquals(plan[1].day, 20260328);
      AssertEquals(plan[2].day, 20260330);
   }
   EndTest();

   StartTest(_T("KPI engine - limit of days per cycle"));
   {
      DayStates existingDays;
      existingDays.push_back(std::make_pair(20260101, KpiDayState::SETTLED));
      existingDays.push_back(std::make_pair(20260102, KpiDayState::PROVISIONAL));
      std::vector<KpiDayPlan> plan = Plan(rule, now, 0, existingDays);
      AssertEquals(static_cast<int>(plan.size()), KPI_MAX_DAYS_PER_CYCLE);
      AssertEquals(plan[0].day, 20260102);
      AssertEquals(plan[30].day, 20260201);

      // Days settled in one cycle make room for the following ones in the next cycle
      existingDays.clear();
      existingDays.push_back(std::make_pair(20260101, KpiDayState::SETTLED));
      for(const KpiDayPlan& p : plan)
         existingDays.push_back(std::make_pair(p.day, KpiDayState::SETTLED));
      plan = Plan(rule, now, 0, existingDays);
      AssertEquals(static_cast<int>(plan.size()), KPI_MAX_DAYS_PER_CYCLE);
      AssertEquals(plan[0].day, 20260202);
   }
   EndTest();

   StartTest(_T("KPI engine - skip on equal digest"));
   {
      static const char *digest1 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
      static const char *digest2 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

      std::vector<KpiDailyRecord> stored;
      AssertFalse(IsKpiDayUpToDate(stored, digest1, 7));

      for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      {
         KpiDailyRecord r;
         r.facilityId = 1;
         r.day = 20260328;
         r.component = static_cast<EnergyComponent>(i);
         r.value = i;
         r.attributes.methodId = 7;
         r.state = KpiDayState::PROVISIONAL;
         r.basis.lowest = -1;
         memset(r.basis.share, 0, sizeof(r.basis.share));
         strcpy(r.inputDigest, digest1);
         r.computedAt = 0;
         stored.push_back(r);
      }
      AssertTrue(IsKpiDayUpToDate(stored, digest1, 7));
      AssertFalse(IsKpiDayUpToDate(stored, digest2, 7));   // input changed
      AssertFalse(IsKpiDayUpToDate(stored, digest1, 8));   // another version of the method
   }
   EndTest();
}
