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
   POLICY = 0     // Compliance policy; source ID is policy ID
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
 * Assessment finding: result of checking an object against single source (compliance policy)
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
   std::string evidence;      // JSON document, UTF-8
   time_t firstSeen;
   time_t lastChanged;
   time_t lastEvaluated;
};

FindingState NXCORE_EXPORTABLE AdjustFindingState(const AssessmentFinding& finding, FindingState state);

#endif
