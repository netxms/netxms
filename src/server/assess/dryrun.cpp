/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** File: dryrun.cpp
**
**/

#include "assess.h"

/**
 * Time limit for dry run (seconds). Dry run is executed within client request, so it has to end before client stops waiting.
 */
#define DRY_RUN_TIME_LIMIT   60

/**
 * Maximum number of examples kept for each result
 */
#define MAX_EXAMPLES_PER_RESULT   25

/**
 * Evaluate policy against nodes accessible by given user that the policy is applicable to and that match
 * the selection (all applicable nodes if selection is not given). Nothing is stored and no events are generated.
 * Evaluation uses current data, so library scripts used by the policy and by the selection are executed.
 */
void RunPolicyDryRun(const PolicyDefinition& definition, const AssessmentSelection *selection, uint32_t userId, DryRunResult *result)
{
   int exampleCount[3] = { 0, 0, 0 };
   time_t deadline = time(nullptr) + DRY_RUN_TIME_LIMIT;
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for(int i = 0; i < nodes->size(); i++)
   {
      const shared_ptr<NetObj>& node = nodes->getShared(i);
      if (!node->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      if (time(nullptr) >= deadline)
      {
         result->notEvaluated++;
         continue;
      }

      result->examined++;
      ObjectSubject subject(node);
      if (!definition.isApplicable(subject) || ((selection != nullptr) && !selection->matches(subject)))
         continue;

      result->inScope++;
      json_t *evidence = json_array();
      ConditionOutcome outcome = definition.check(subject, evidence);
      FindingResult findingResult = ToFindingResult(outcome.result);
      switch(findingResult)
      {
         case FindingResult::PASS:
            result->passed++;
            break;
         case FindingResult::FAIL:
            result->failed++;
            break;
         default:
            result->notAssessable++;
            break;
      }
      if (exampleCount[static_cast<int>(findingResult)]++ < MAX_EXAMPLES_PER_RESULT)
         result->examples.add(new DryRunExample(node->getId(), findingResult, static_cast<int32_t>(outcome.reason), json_dumps(evidence, JSON_COMPACT)));
      json_decref(evidence);
   }
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 5, L"Dry run of compliance policy \"%s\": %d nodes examined, %d in scope, %d passed, %d failed, %d not assessable, %d not evaluated",
      definition.getId(), result->examined, result->inScope, result->passed, result->failed, result->notAssessable, result->notEvaluated);
}
