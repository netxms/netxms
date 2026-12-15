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
** File: nxassess.h
**
**/

#ifndef _nxassess_h_
#define _nxassess_h_

#include <string>

/**
 * Maximum length of finding source ID and sub-ID
 */
#define MAX_FINDING_SOURCE_ID_LENGTH   128

/**
 * Source of assessment finding
 */
enum class FindingSourceType
{
   POLICY = 0,    // Compliance policy; source ID is policy ID
   ADVISORY = 1   // Vulnerability advisory; source ID is ID of vulnerability record, sub-ID is ID of its affects entry
};

/**
 * Computed result of assessment
 */
enum class FindingResult
{
   PASS = 0,
   FAIL = 1,
   UNKNOWN = 2
};

/**
 * Effective state of assessment finding: what is shown to the user and what events are generated from.
 * Unlike result, it takes suppression into account and can be adjusted by server modules.
 */
enum class FindingState
{
   COMPLIANT = 0,
   VIOLATION = 1,
   NOT_ASSESSABLE = 2,
   SUPPRESSED = 3
};

/**
 * Assessment finding: result of checking an object against single source (compliance policy or affects entry of
 * vulnerability record)
 */
struct AssessmentFinding
{
   int64_t id;
   uint32_t objectId;
   int32_t componentIndex;    // -1 = object itself
   FindingSourceType sourceType;
   wchar_t sourceId[MAX_FINDING_SOURCE_ID_LENGTH];
   wchar_t sourceSubId[MAX_FINDING_SOURCE_ID_LENGTH];
   FindingResult result;
   int32_t reason;            // Why result is unknown (0 if there is no reason)
   int32_t severity;
   int32_t confidence;        // Confidence that the finding applies to the object (0 = exact, 1 = probable, 2 = possible)
   int32_t priority;          // Sort key, higher is more urgent
   bool reported;             // Advisory finding counts as open exposure reported by event
   std::string evidence;      // JSON document, UTF-8
   time_t firstSeen;
   time_t lastChanged;
   time_t lastEvaluated;
};

/**
 * Assessment finding as it is presented to users and scripts: finding with its effective state, description of
 * its source and suppression (if finding source is marked as false positive for the object). Finding of a
 * vulnerability advisory also has properties of the vulnerability and of the affects entry that applies.
 */
struct FindingDetails
{
   AssessmentFinding finding;
   FindingState state;
   MutableString title;          // Title of finding source (policy title or title of vulnerability record)
   MutableString reason;         // Name of the reason why result is unknown (empty if there is no reason)
   bool suppressionDefined;      // Suppression can be defined for finding in any state
   uint32_t suppressionUserId;
   time_t suppressionTime;
   MutableString suppressionComments;
   MutableString platform;       // Advisory: firmware platform of the affects entry
   StringList fixedVersions;     // Advisory: versions with the fix, as given by the source of the entry
   int32_t cvssScore;            // Advisory: highest CVSS score of the vulnerability multiplied by 10, -1 if there is no score
   MutableString cvssVector;
   bool knownExploited;          // Advisory: vulnerability is listed as known exploited
   time_t knownExploitedDueDate; // Advisory: date remediation of known exploited vulnerability is due (0 if not set)
   int32_t epssScore;            // Advisory: probability of exploitation multiplied by 100000, -1 if there is no score
   int32_t epssPercentile;       // Advisory: multiplied by 100000, -1 if not set

   FindingDetails()
   {
      state = FindingState::COMPLIANT;
      suppressionDefined = false;
      suppressionUserId = 0;
      suppressionTime = 0;
      cvssScore = -1;
      knownExploited = false;
      knownExploitedDueDate = 0;
      epssScore = -1;
      epssPercentile = -1;
   }
};

FindingState NXCORE_EXPORTABLE AdjustFindingState(const AssessmentFinding& finding, FindingState state);
void NXCORE_EXPORTABLE GetObjectFindings(uint32_t objectId, ObjectArray<FindingDetails> *findings);

const wchar_t NXCORE_EXPORTABLE *FindingSourceTypeName(FindingSourceType type);
const wchar_t NXCORE_EXPORTABLE *FindingResultName(FindingResult result);
const wchar_t NXCORE_EXPORTABLE *FindingStateName(FindingState state);
const wchar_t NXCORE_EXPORTABLE *FindingConfidenceName(int32_t confidence);

#endif
