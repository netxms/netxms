/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: kpi_console.cpp
**
**/

#include "nxcore.h"
#include <cmath>
#include <algorithm>

/**
 * Find facility by ID or name given as console command argument. Reports error to console if facility cannot be found.
 */
static shared_ptr<Facility> FindFacility(ServerConsole *console, const wchar_t *arg)
{
   if (*arg == 0)
   {
      ConsoleWrite(console, L"ERROR: Missing facility ID or name\n\n");
      return shared_ptr<Facility>();
   }

   wchar_t *eptr;
   uint32_t id = wcstoul(arg, &eptr, 0);
   shared_ptr<NetObj> object = ((id != 0) && (*eptr == 0)) ? FindObjectById(id, OBJECT_FACILITY) : FindObjectByName(arg, OBJECT_FACILITY);
   if ((object == nullptr) || (object->getObjectClass() != OBJECT_FACILITY))
   {
      ConsolePrintf(console, L"ERROR: Facility \"%s\" does not exist\n\n", arg);
      return shared_ptr<Facility>();
   }
   return static_pointer_cast<Facility>(object);
}

/**
 * Format object reference as "name [id]"
 */
static StringBuffer ObjectReference(uint32_t id)
{
   StringBuffer text;
   if (id == 0)
   {
      text.append(L"-");
   }
   else
   {
      shared_ptr<NetObj> object = FindObjectById(id);
      text.append((object != nullptr) ? object->getName() : L"<deleted>");
      text.append(L" [");
      text.append(id);
      text.append(L"]");
   }
   return text;
}

/**
 * Format level (object class and power domain type) as text
 */
static StringBuffer LevelName(int32_t objectClass, int32_t domainType)
{
   StringBuffer text(NetObj::getObjectClassName(objectClass));
   if (domainType != -1)
   {
      text.append(L"(");
      text.appendUtf8String(PowerDomainTypeName(static_cast<PowerDomainType>(domainType)));
      text.append(L")");
   }
   return text;
}

/**
 * Show resolved and rejected bindings of facility: kpi bindings <facility>
 */
static void ShowBindings(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   static const wchar_t *roleNames[] = { L"PRIMARY", L"AUXILIARY" };
   static const wchar_t *kindNames[] = { L"RATE", L"COUNTER", L"INTERVAL" };

   BindingSet bindings;
   if (!ResolveFacilityBindings(*facility, &bindings))
   {
      ConsoleWrite(console, L"ERROR: Cannot resolve bindings (metering profile cannot be read from database)\n\n");
      return;
   }

   ConsolePrintf(console, L"Bindings of facility %s [%u]\n\n", facility->getName(), facility->getId());
   if (bindings.bindings.empty())
   {
      ConsoleWrite(console, L"No valid bindings\n");
   }
   else
   {
      ConsoleWrite(console,
         L"Tag                      | DCI ID     | Owner                    | Bound to                 | Role      | Kind     | Factor   | Interval | Basis\n"
         L"-------------------------+------------+--------------------------+--------------------------+-----------+----------+----------+----------+------\n");
      for(const ResolvedBinding& b : bindings.bindings)
      {
         StringBuffer tag(b.slotTag);
         if (b.qualifier[0] != 0)
         {
            tag.append(L"/");
            tag.append(b.qualifier);
         }
         wchar_t basis[16] = L"-";
         if (b.measurementBasis != -1)
            nx_swprintf(basis, 16, L"%d", b.measurementBasis);
         ConsolePrintf(console, L"%-24s | %-10u | %-24s | %-24s | %-9s | %-8s | %-8g | %-8d | %s\n", tag.cstr(), b.dciId,
            ObjectReference(b.ownerId).cstr(), ObjectReference(b.bindingObjectId).cstr(), roleNames[static_cast<int>(b.role)],
            kindNames[static_cast<int>(b.kind)], b.unitFactor, b.nominalInterval, basis);
      }

      ConsoleWrite(console, L"\nSumming levels:\n");
      for(const SlotLevel& level : bindings.levels)
      {
         StringBuffer text;
         if (level.ambiguous)
            text.append(L"LEVEL_AMBIGUOUS (bound at several levels, no primary bindings)");
         else
            text.append(LevelName(level.summingClass, level.summingDomainType)).append(level.declared ? L" (declared)" : L" (inferred)");
         if (level.profileContradiction)
            text.append(L", PROFILE_CONTRADICTION");
         if (level.basisBelowMinimum)
            text.append(L", BASIS_BELOW_MINIMUM");
         if (level.waterUnclassified)
            text.append(L", WATER_UNCLASSIFIED");
         if (level.nuclearUnmetered)
            text.append(L", NUCLEAR_GENERATION_UNMETERED");
         ConsolePrintf(console, L"   %-24s %s\n", level.slot->tag, text.cstr());
      }
   }

   if (!bindings.rejected.empty())
   {
      ConsoleWrite(console,
         L"\nRejected:\n"
         L"Tag                      | DCI ID     | Owner                    | Bound to                 | Reason\n"
         L"-------------------------+------------+--------------------------+--------------------------+-------------------------\n");
      for(const RejectedBinding& r : bindings.rejected)
      {
         ConsolePrintf(console, L"%-24s | %-10u | %-24s | %-24s | %hs\n", r.systemTag, r.dciId,
            ObjectReference(r.ownerId).cstr(), ObjectReference(r.bindingObjectId).cstr(), BindingReasonName(r.reason));
      }
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Parse facility-local day given as YYYYMMDD and get its start time. Returns false if text is not a valid day.
 */
static bool ParseDay(const Facility& facility, const wchar_t *text, int32_t *day, time_t *start)
{
   wchar_t *eptr;
   *day = wcstol(text, &eptr, 10);
   if (*eptr != 0)
      return false;
   *start = GetFacilityLocalDayStart(facility, *day);
   return *start != static_cast<time_t>(-1);
}

/**
 * Show gap map of facility as JSON document: kpi gapmap <facility> [<from-day> [<to-day>]]
 * Default window is the previous facility-local day; with only the first day given the window is that day.
 */
static void ShowGapMap(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   int32_t firstDay, lastDay;
   time_t from, lastDayStart;
   args = ExtractWord(args, buffer);
   if (buffer[0] != 0)
   {
      if (!ParseDay(*facility, buffer, &firstDay, &from))
      {
         ConsoleWrite(console, L"ERROR: Invalid first day (expected YYYYMMDD)\n\n");
         return;
      }
      ExtractWord(args, buffer);
      if (buffer[0] != 0)
      {
         if (!ParseDay(*facility, buffer, &lastDay, &lastDayStart) || (lastDay < firstDay))
         {
            ConsoleWrite(console, L"ERROR: Invalid last day (expected YYYYMMDD, not before the first day)\n\n");
            return;
         }
      }
      else
      {
         lastDay = firstDay;
         lastDayStart = from;
      }
   }
   else
   {
      // Local day is 23 to 25 hours long, so 12 hours before start of current day is always within the previous one
      time_t today = GetFacilityLocalDayStart(*facility, GetFacilityLocalDay(*facility, time(nullptr)));
      firstDay = lastDay = GetFacilityLocalDay(*facility, today - 12 * 3600);
      from = lastDayStart = GetFacilityLocalDayStart(*facility, firstDay);
   }

   // Window ends at the start of the day following the last one
   time_t to = GetFacilityLocalDayStart(*facility, GetFacilityLocalDay(*facility, lastDayStart + 36 * 3600));
   if (from >= time(nullptr))
   {
      ConsoleWrite(console, L"ERROR: First day is in the future\n\n");
      return;
   }

   const GenericClientSession *session = console->getClientSession();
   json_t *map = BuildGapMap(*facility, from, to, (session != nullptr) ? session->getUserId() : 0);
   if (map == nullptr)
   {
      ConsoleWrite(console, L"ERROR: Cannot build gap map (database failure)\n\n");
      return;
   }

   char *text = json_dumps(map, JSON_INDENT(3) | JSON_PRESERVE_ORDER);
   json_decref(map);
   wchar_t *wtext = WideStringFromUTF8String(text);
   MemFree(text);
   ConsoleWrite(console, wtext);
   ConsoleWrite(console, L"\n\n");
   MemFree(wtext);
}

/**
 * Show metering profile of facility: kpi profile <facility>
 */
static void ShowProfile(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   std::vector<MeteringProfileRecord> profile;
   if (!LoadMeteringProfile(facility->getId(), &profile))
   {
      ConsoleWrite(console, L"ERROR: Cannot read metering profile from database\n\n");
      return;
   }

   ConsolePrintf(console, L"Metering profile of facility %s [%u]\n\n", facility->getName(), facility->getId());
   if (profile.empty())
   {
      ConsoleWrite(console, L"No profile records\n\n");
      return;
   }

   ConsoleWrite(console,
      L"Slot                     | State          | Expected | Summing level            | Comments\n"
      L"-------------------------+----------------+----------+--------------------------+---------------------------\n");
   for(const MeteringProfileRecord& r : profile)
   {
      ConsolePrintf(console, L"%-24s | %-14s | %-8d | %-24s | %s\n", r.slotTag, SlotStateName(r.state), r.expectedBindings,
         (r.summingClass != 0) ? LevelName(r.summingClass, r.summingDomainType).cstr() : L"-", r.comments);
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Parse summing level given as <class>[:<domain-type>] (class is facility, powerdomain, coolingzone, or rack)
 */
static bool ParseLevel(const wchar_t *text, int32_t *summingClass, int32_t *summingDomainType)
{
   wchar_t className[64];
   wcslcpy(className, text, 64);
   wchar_t *separator = wcschr(className, L':');
   if (separator != nullptr)
      *separator = 0;

   int objectClass = NetObj::getObjectClassByName(className);
   if (SlotBindingClassBit(objectClass) == 0)
      return false;
   *summingClass = objectClass;
   *summingDomainType = -1;
   if (separator == nullptr)
      return true;

   char typeName[64];
   wchar_to_utf8(separator + 1, -1, typeName, 63);
   typeName[63] = 0;
   PowerDomainType type;
   if ((objectClass != OBJECT_POWERDOMAIN) || !PowerDomainTypeFromName(typeName, &type))
      return false;
   *summingDomainType = type;
   return true;
}

/**
 * Set metering profile record:
 * kpi profile set <facility> <slot> metered|proxied|absent|not_applicable [expected=<n>] [level=<class>[:<domain-type>]] ["<comment>"]
 */
static void SetProfileRecord(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   MeteringProfileRecord record;
   memset(&record, 0, sizeof(record));
   record.summingDomainType = -1;

   args = ExtractWord(args, buffer);
   wcslcpy(record.slotTag, buffer, MAX_DCI_TAG_LENGTH);

   args = ExtractWord(args, buffer);
   if (!wcsicmp(buffer, L"metered"))
      record.state = SlotState::METERED;
   else if (!wcsicmp(buffer, L"proxied"))
      record.state = SlotState::PROXIED;
   else if (!wcsicmp(buffer, L"absent"))
      record.state = SlotState::ABSENT;
   else if (!wcsicmp(buffer, L"not_applicable"))
      record.state = SlotState::NOT_APPLICABLE;
   else
   {
      ConsoleWrite(console, L"ERROR: Slot tag and state (metered, proxied, absent, or not_applicable) are required\n\n");
      return;
   }

   // Options, then comment as the rest of the line
   while(true)
   {
      const wchar_t *next = ExtractWord(args, buffer);
      if (!wcsnicmp(buffer, L"expected=", 9))
      {
         wchar_t *eptr;
         record.expectedBindings = wcstol(&buffer[9], &eptr, 10);
         if ((buffer[9] == 0) || (*eptr != 0))
         {
            ConsoleWrite(console, L"ERROR: Invalid expected binding count\n\n");
            return;
         }
      }
      else if (!wcsnicmp(buffer, L"level=", 6))
      {
         if (!ParseLevel(&buffer[6], &record.summingClass, &record.summingDomainType))
         {
            ConsoleWrite(console, L"ERROR: Invalid summing level (expected facility, coolingzone, rack, or powerdomain:<domain type>)\n\n");
            return;
         }
      }
      else
      {
         break;
      }
      args = next;
   }

   while(*args == L' ')
      args++;
   size_t length = wcslen(args);
   if ((length >= 2) && (args[0] == L'"') && (args[length - 1] == L'"'))
   {
      args++;
      length -= 2;
   }
   if (length > 255)
   {
      ConsoleWrite(console, L"ERROR: Comment is too long\n\n");
      return;
   }
   wcsncpy(record.comments, args, length);

   StringBuffer errorText;
   uint32_t rcc = SetMeteringProfileRecord(*facility, record, console->getClientSession(), &errorText);
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Metering profile record for slot %s set\n\n", record.slotTag);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsolePrintf(console, L"ERROR: %s\n\n", errorText.cstr());
   else
      ConsolePrintf(console, L"ERROR: Cannot set metering profile record (RCC %u)\n\n", rcc);
}

/**
 * Delete metering profile record: kpi profile clear <facility> <slot>
 */
static void ClearProfileRecord(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   ExtractWord(args, buffer);
   uint32_t rcc = DeleteMeteringProfileRecord(*facility, buffer, console->getClientSession());
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Metering profile record for slot %s deleted\n\n", buffer);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsolePrintf(console, L"ERROR: Facility has no metering profile record for slot \"%s\"\n\n", buffer);
   else
      ConsolePrintf(console, L"ERROR: Cannot delete metering profile record (RCC %u)\n\n", rcc);
}

/**
 * Declare facility attribute: kpi declare <facility> <key> <value> [<from-day>]
 * Value can be quoted; unquoted value extends to the end of line, with trailing 8 digit word taken as day.
 * Without day declaration is effective from the current facility-local day.
 */
static void DeclareFacilityAttribute(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256], key[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   args = ExtractWord(args, key);
   while(*args == L' ')
      args++;

   StringBuffer value;
   wchar_t lastWordBuffer[16];
   const wchar_t *dayText = nullptr;
   const wchar_t *closingQuote = (*args == L'"') ? wcsrchr(args + 1, L'"') : nullptr;
   if (closingQuote != nullptr)
   {
      value.append(args + 1, static_cast<size_t>(closingQuote - args - 1));
      dayText = closingQuote + 1;
      while(*dayText == L' ')
         dayText++;
   }
   else
   {
      value.append(args);
      value.trim();
      const wchar_t *lastWord = wcsrchr(value.cstr(), L' ');
      if ((lastWord != nullptr) && (wcslen(lastWord + 1) == 8) && (wcsspn(lastWord + 1, L"0123456789") == 8))
      {
         wcslcpy(lastWordBuffer, lastWord + 1, 16);
         dayText = lastWordBuffer;
         value.shrink(9);
         value.trim();
      }
   }

   int32_t day;
   if ((dayText != nullptr) && (*dayText != 0))
   {
      wchar_t *eptr;
      day = wcstol(dayText, &eptr, 10);
      while(*eptr == L' ')
         eptr++;
      if (*eptr != 0)
      {
         ConsoleWrite(console, L"ERROR: Invalid day (expected YYYYMMDD)\n\n");
         return;
      }
   }
   else
   {
      day = GetFacilityLocalDay(*facility, time(nullptr));
   }

   StringBuffer errorText;
   uint32_t rcc = SetFacilityDeclaration(*facility, key, day, value, console->getClientSession(), &errorText);
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Declaration %s set to \"%s\", effective from %d\n\n", key, value.cstr(), day);
   else if ((rcc == RCC_INVALID_ARGUMENT) || (rcc == RCC_INCOMPATIBLE_OPERATION))
      ConsolePrintf(console, L"ERROR: %s\n\n", errorText.cstr());
   else
      ConsolePrintf(console, L"ERROR: Cannot set declaration (RCC %u)\n\n", rcc);
}

/**
 * Show facility declarations: kpi declarations <facility>
 */
static void ShowDeclarations(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   std::vector<FacilityDeclaration> declarations;
   if (!LoadFacilityDeclarations(facility->getId(), &declarations))
   {
      ConsoleWrite(console, L"ERROR: Cannot read facility declarations from database\n\n");
      return;
   }

   int32_t today = GetFacilityLocalDay(*facility, time(nullptr));
   ConsolePrintf(console, L"Declarations of facility %s [%u] (facility-local day %d)\n\n", facility->getName(), facility->getId(), today);
   ConsoleWrite(console,
      L"Key                  | From     | Value                                    | Declared             | By\n"
      L"---------------------+----------+------------------------------------------+----------------------+-----------\n");

   size_t keyCount;
   const wchar_t * const *keys = GetFacilityDeclarationKeys(&keyCount);
   for(size_t i = 0; i < keyCount; i++)
   {
      // Record in force today is the last one not after today
      const FacilityDeclaration *inForce = nullptr;
      for(const FacilityDeclaration& d : declarations)
         if (!wcscmp(d.key, keys[i]) && (d.effectiveFrom <= today))
            inForce = &d;

      bool found = false;
      for(const FacilityDeclaration& d : declarations)
      {
         if (wcscmp(d.key, keys[i]) != 0)
            continue;
         found = true;
         wchar_t timeText[32];
         ConsolePrintf(console, L"%-20s | %-8d | %-40s | %s | %u%s\n", d.key, d.effectiveFrom, d.value,
            FormatTimestamp(d.createdAt, timeText), d.createdBy, (&d == inForce) ? L"  (in force)" : L"");
      }
      if (!found)
         ConsolePrintf(console, L"%-20s | -        | <not declared>\n", keys[i]);
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Show proxy declarations of facility: kpi proxy list <facility>
 */
static void ShowProxyDeclarations(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   std::vector<ProxyDeclarationRecord> declarations;
   if (!LoadProxyDeclarations(facility->getId(), &declarations))
   {
      ConsoleWrite(console, L"ERROR: Cannot read proxy declarations from database\n\n");
      return;
   }

   int32_t today = GetFacilityLocalDay(*facility, time(nullptr));
   ConsolePrintf(console, L"Proxy declarations of facility %s [%u] (facility-local day %d)\n\n", facility->getName(), facility->getId(), today);
   if (declarations.empty())
   {
      ConsoleWrite(console, L"No proxy declarations\n\n");
      return;
   }

   ConsoleWrite(console,
      L"ID       | Slot                 | Kind   | Quantity/day | From     | To       | State             | Justification\n"
      L"---------+----------------------+--------+--------------+----------+----------+-------------------+---------------------------\n");
   for(const ProxyDeclarationRecord& r : declarations)
   {
      wchar_t state[32], validTo[16];
      if (r.supersededBy != 0)
         nx_swprintf(state, 32, L"superseded by %u", r.supersededBy);
      else
         wcscpy(state, r.isInForce(today) ? L"in force" : ((r.validFrom > today) ? L"not yet in force" : L"ended"));
      if (r.validTo != 0)
         nx_swprintf(validTo, 16, L"%d", r.validTo);
      else
         wcscpy(validTo, L"open");
      const SlotDefinition *slot = FindSlotDefinition(r.slotTag);
      ConsolePrintf(console, L"%-8u | %-20s | %-6s | %-8g %-3s | %-8d | %-8s | %-17s | %s\n", r.id, r.slotTag,
         (r.kind == ProxyKind::DEDUCT) ? L"deduct" : L"add", r.dailyQuantity, (slot != nullptr) ? slot->canonicalUnit : L"", r.validFrom, validTo, state, r.justification);
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Parse common tail of proxy declaration commands: <quantity> <from-day> [<to-day>] "<justification>"
 * Reports error to console and returns false if arguments are not valid.
 */
static bool ParseProxyArguments(ServerConsole *console, const wchar_t *args, double *quantity, int32_t *validFrom, int32_t *validTo, StringBuffer *justification)
{
   wchar_t buffer[256];
   wchar_t *eptr;

   args = ExtractWord(args, buffer);
   *quantity = wcstod(buffer, &eptr);
   if ((buffer[0] == 0) || (*eptr != 0))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing quantity\n\n");
      return false;
   }

   args = ExtractWord(args, buffer);
   *validFrom = wcstol(buffer, &eptr, 10);
   if ((buffer[0] == 0) || (*eptr != 0))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing first day (expected YYYYMMDD)\n\n");
      return false;
   }

   // Optional last day: a word of 8 digits before the justification
   *validTo = 0;
   const wchar_t *next = ExtractWord(args, buffer);
   if ((wcslen(buffer) == 8) && (wcsspn(buffer, L"0123456789") == 8))
   {
      *validTo = wcstol(buffer, nullptr, 10);
      args = next;
   }

   justification->append(args);
   justification->trim();
   if ((justification->length() >= 2) && (justification->charAt(0) == L'"') && (justification->charAt(justification->length() - 1) == L'"'))
   {
      justification->shrink(1);
      justification->removeRange(0, 1);
   }
   return true;
}

/**
 * Report result of proxy declaration command
 */
static void ReportProxyResult(ServerConsole *console, uint32_t rcc, uint32_t id, const StringBuffer& errorText)
{
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Proxy declaration [%u] created\n\n", id);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsolePrintf(console, L"ERROR: %s\n\n", errorText.cstr());
   else
      ConsolePrintf(console, L"ERROR: Cannot store proxy declaration (RCC %u)\n\n", rcc);
}

/**
 * Find facility of proxy declaration given by ID. Reports errors to console.
 */
static shared_ptr<Facility> FindProxyFacility(ServerConsole *console, uint32_t id)
{
   ProxyDeclarationRecord record;
   bool found;
   if (!FindProxyDeclaration(id, &record, &found))
   {
      ConsoleWrite(console, L"ERROR: Cannot read proxy declaration (database failure)\n\n");
      return shared_ptr<Facility>();
   }
   shared_ptr<NetObj> facility = found ? FindObjectById(record.facilityId, OBJECT_FACILITY) : shared_ptr<NetObj>();
   if (facility == nullptr)
   {
      ConsolePrintf(console, L"ERROR: Proxy declaration [%u] does not exist\n\n", id);
      return shared_ptr<Facility>();
   }
   return static_pointer_cast<Facility>(facility);
}

/**
 * Add proxy declaration: kpi proxy add <facility> <slot> add|deduct <quantity> <from-day> [<to-day>] "<justification>"
 */
static void AddProxy(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256], slotTag[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   args = ExtractWord(args, slotTag);
   args = ExtractWord(args, buffer);
   ProxyKind kind;
   if (!wcsicmp(buffer, L"add"))
      kind = ProxyKind::ADD;
   else if (!wcsicmp(buffer, L"deduct"))
      kind = ProxyKind::DEDUCT;
   else
   {
      ConsoleWrite(console, L"ERROR: Slot tag and kind (add or deduct) are required\n\n");
      return;
   }

   double quantity;
   int32_t validFrom, validTo;
   StringBuffer justification;
   if (!ParseProxyArguments(console, args, &quantity, &validFrom, &validTo, &justification))
      return;

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = AddProxyDeclaration(*facility, slotTag, kind, quantity, validFrom, validTo, justification, console->getClientSession(), &id, &errorText);
   ReportProxyResult(console, rcc, id, errorText);
}

/**
 * Supersede proxy declaration: kpi proxy supersede <id> <quantity> <from-day> [<to-day>] "<justification>"
 */
static void SupersedeProxy(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   uint32_t id = wcstoul(buffer, nullptr, 0);

   double quantity;
   int32_t validFrom, validTo;
   StringBuffer justification;
   if (!ParseProxyArguments(console, args, &quantity, &validFrom, &validTo, &justification))
      return;

   shared_ptr<Facility> facility = FindProxyFacility(console, id);
   if (facility == nullptr)
      return;

   uint32_t newId = 0;
   StringBuffer errorText;
   uint32_t rcc = SupersedeProxyDeclaration(*facility, id, quantity, validFrom, validTo, justification, console->getClientSession(), &newId, &errorText);
   ReportProxyResult(console, rcc, newId, errorText);
}

/**
 * End proxy declaration: kpi proxy end <id> <last-day>
 */
static void EndProxy(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   uint32_t id = wcstoul(buffer, nullptr, 0);

   wchar_t *eptr;
   ExtractWord(args, buffer);
   int32_t lastDay = wcstol(buffer, &eptr, 10);
   if ((buffer[0] == 0) || (*eptr != 0))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing last day (expected YYYYMMDD)\n\n");
      return;
   }

   shared_ptr<Facility> facility = FindProxyFacility(console, id);
   if (facility == nullptr)
      return;

   uint32_t newId = 0;
   StringBuffer errorText;
   uint32_t rcc = EndProxyDeclaration(*facility, id, lastDay, console->getClientSession(), &newId, &errorText);
   ReportProxyResult(console, rcc, newId, errorText);
}

/**
 * Show sets of model parameters of facility: kpi parameters list <facility>
 */
static void ShowModelParameterSets(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   std::vector<ModelParameterSetRecord> sets;
   if (!LoadModelParameterSets(facility->getId(), &sets))
   {
      ConsoleWrite(console, L"ERROR: Cannot read sets of model parameters from database\n\n");
      return;
   }

   int32_t today = GetFacilityLocalDay(*facility, time(nullptr));
   ConsolePrintf(console, L"Sets of model parameters of facility %s [%u] (facility-local day %d)\n\n", facility->getName(), facility->getId(), today);
   if (sets.empty())
   {
      ConsoleWrite(console, L"No model parameters\n\n");
      return;
   }

   for(const ModelParameterSetRecord& r : sets)
   {
      wchar_t state[32];
      if (r.supersededBy != 0)
      {
         nx_swprintf(state, 32, L"superseded by %u", r.supersededBy);
      }
      else if (r.effectiveFrom > today)
      {
         wcscpy(state, L"not yet in force");
      }
      else
      {
         std::vector<const ModelParameterSetRecord*> inForce = GetModelParameterSetsInForce(sets, r.providerId, today);
         wcscpy(state, (std::find(inForce.begin(), inForce.end(), &r) != inForce.end()) ? L"in force" : L"not in force");
      }
      ConsolePrintf(console, L"[%u] provider %s, %s, from %d, %s: %s\n", r.id, r.providerId, (r.objectId != 0) ? ObjectReference(r.objectId).cstr() : L"facility",
         r.effectiveFrom, state, r.justification);
      if (r.values.empty())
         ConsoleWrite(console, L"   no values (ends previous set)\n");
      for(const ModelParameterValue& v : r.values)
         ConsolePrintf(console, L"   %s = %.15g\n", v.name, v.value);
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Parse common tail of model parameter commands: <from-day> [<name>=<value> ...] "<justification>"
 * Reports error to console and returns false if arguments are not valid.
 */
static bool ParseModelParameterArguments(ServerConsole *console, const wchar_t *args, int32_t *effectiveFrom, std::vector<ModelParameterValue> *values, StringBuffer *justification)
{
   wchar_t buffer[256];
   wchar_t *eptr;
   args = ExtractWord(args, buffer);
   *effectiveFrom = wcstol(buffer, &eptr, 10);
   if ((buffer[0] == 0) || (*eptr != 0))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing effective day (expected YYYYMMDD)\n\n");
      return false;
   }

   // Values are given until the quoted justification
   while(true)
   {
      while(iswspace(*args))
         args++;
      if ((*args == 0) || (*args == L'"'))
         break;
      args = ExtractWord(args, buffer);
      wchar_t *separator = wcschr(buffer, L'=');
      if ((separator == nullptr) || (separator == buffer) || (separator - buffer >= MAX_MODEL_PARAMETER_NAME))
      {
         ConsolePrintf(console, L"ERROR: Invalid argument \"%s\" (expected <name>=<value> or justification in quotes)\n\n", buffer);
         return false;
      }
      *separator = 0;
      ModelParameterValue v;
      wcslcpy(v.name, buffer, MAX_MODEL_PARAMETER_NAME);
      v.value = wcstod(separator + 1, &eptr);
      if ((separator[1] == 0) || (*eptr != 0))
      {
         ConsolePrintf(console, L"ERROR: Value of model parameter \"%s\" is not a number\n\n", v.name);
         return false;
      }
      values->push_back(v);
   }

   justification->append(args);
   justification->trim();
   if ((justification->length() >= 2) && (justification->charAt(0) == L'"') && (justification->charAt(justification->length() - 1) == L'"'))
   {
      justification->shrink(1);
      justification->removeRange(0, 1);
   }
   return true;
}

/**
 * Check that number of values matches the command: ending a set takes no values, other commands need them
 */
static bool CheckModelParameterCount(ServerConsole *console, const std::vector<ModelParameterValue>& values, bool end)
{
   if (values.empty() == end)
      return true;
   ConsoleWrite(console, end ? L"ERROR: Values cannot be given when set of model parameters is ended\n\n" : L"ERROR: Values of model parameters are required\n\n");
   return false;
}

/**
 * Report result of model parameter command
 */
static void ReportModelParameterResult(ServerConsole *console, uint32_t rcc, uint32_t id, const StringBuffer& errorText)
{
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Set of model parameters [%u] created\n\n", id);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsolePrintf(console, L"ERROR: %s\n\n", errorText.cstr());
   else
      ConsolePrintf(console, L"ERROR: Cannot store set of model parameters (RCC %u)\n\n", rcc);
}

/**
 * Add set of model parameters, or end the one in force by adding a set without values:
 *    kpi parameters add <facility> <provider> facility|<power-domain-id> <from-day> <name>=<value> [...] "<justification>"
 *    kpi parameters end <facility> <provider> facility|<power-domain-id> <from-day> "<justification>"
 */
static void AddModelParameters(ServerConsole *console, const wchar_t *args, bool end)
{
   wchar_t buffer[256], providerId[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   args = ExtractWord(args, providerId);
   args = ExtractWord(args, buffer);
   uint32_t objectId = 0;
   if (wcsicmp(buffer, L"facility"))
   {
      wchar_t *eptr;
      objectId = wcstoul(buffer, &eptr, 0);
      if ((objectId == 0) || (*eptr != 0))
      {
         ConsoleWrite(console, L"ERROR: Provider ID and object (\"facility\" or ID of a power domain) are required\n\n");
         return;
      }
   }

   int32_t effectiveFrom;
   std::vector<ModelParameterValue> values;
   StringBuffer justification;
   if (!ParseModelParameterArguments(console, args, &effectiveFrom, &values, &justification) || !CheckModelParameterCount(console, values, end))
      return;

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = AddModelParameterSet(*facility, providerId, objectId, effectiveFrom, values, justification, console->getClientSession(), &id, &errorText);
   ReportModelParameterResult(console, rcc, id, errorText);
}

/**
 * Supersede set of model parameters: kpi parameters supersede <facility> <id> <from-day> <name>=<value> [...] "<justification>"
 */
static void SupersedeModelParameters(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   args = ExtractWord(args, buffer);
   uint32_t id = wcstoul(buffer, nullptr, 0);

   int32_t effectiveFrom;
   std::vector<ModelParameterValue> values;
   StringBuffer justification;
   if (!ParseModelParameterArguments(console, args, &effectiveFrom, &values, &justification) || !CheckModelParameterCount(console, values, false))
      return;

   uint32_t newId = 0;
   StringBuffer errorText;
   uint32_t rcc = SupersedeModelParameterSet(*facility, id, effectiveFrom, values, justification, console->getClientSession(), &newId, &errorText);
   ReportModelParameterResult(console, rcc, newId, errorText);
}

/**
 * Read facility and range of days from command arguments: <facility> <from-day> <to-day>. Reports errors to console.
 * Returns rest of arguments or nullptr on error.
 */
static const wchar_t *ParseFacilityAndDays(ServerConsole *console, const wchar_t *args, shared_ptr<Facility> *facility, int32_t *dayFrom, int32_t *dayTo)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   *facility = FindFacility(console, buffer);
   if (*facility == nullptr)
      return nullptr;

   time_t start;
   args = ExtractWord(args, buffer);
   if (!ParseDay(**facility, buffer, dayFrom, &start))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing first day (expected YYYYMMDD)\n\n");
      return nullptr;
   }
   args = ExtractWord(args, buffer);
   if (!ParseDay(**facility, buffer, dayTo, &start) || (*dayTo < *dayFrom))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing last day (expected YYYYMMDD, not before the first day)\n\n");
      return nullptr;
   }
   return args;
}

/**
 * Report failure of computation request
 */
static void ReportComputationError(ServerConsole *console, const Facility& facility, uint32_t rcc)
{
   if (rcc == RCC_INCOMPATIBLE_OPERATION)
   {
      KpiEngineStatus status;
      GetKpiEngineStatus(facility, &status);
      ConsolePrintf(console, L"ERROR: Days of this facility cannot be computed (%s)\n\n", KpiSkipReasonName(status.skipReason));
   }
   else if (rcc == RCC_INVALID_ARGUMENT)
   {
      ConsolePrintf(console, L"ERROR: Invalid range of days (at most %d days in one request)\n\n", KPI_MAX_DAYS_PER_REQUEST);
   }
   else if (rcc == RCC_OPERATION_IN_PROGRESS)
   {
      ConsoleWrite(console, L"ERROR: Computation of daily KPI records is already running for this facility\n\n");
   }
   else if (rcc == RCC_INTERNAL_ERROR)
   {
      ConsoleWrite(console, L"ERROR: Computation provider could not compute a day (days before it are processed)\n\n");
   }
   else
   {
      ConsolePrintf(console, L"ERROR: Request failed (RCC %u)\n\n", rcc);
   }
}

/**
 * Show state of the engine for one facility
 */
static void ShowFacilityEngineStatus(ServerConsole *console, const Facility& facility)
{
   KpiEngineStatus status;
   if (!GetKpiEngineStatus(facility, &status))
   {
      ConsolePrintf(console, L"%-6u %-24s cannot read engine state (database failure)\n", facility.getId(), facility.getName());
      return;
   }

   wchar_t provider[128] = L"-", clipDay[16] = L"-", lastComputed[16] = L"-", lastSettled[16] = L"-";
   if (status.enabled)
      nx_swprintf(provider, 128, (status.methodId != 0) ? L"%s %s" : L"%s", status.providerId, status.methodVersion);
   if (status.clipDay > 0)
      nx_swprintf(clipDay, 16, L"%d", status.clipDay);
   if (status.lastComputedDay != 0)
      nx_swprintf(lastComputed, 16, L"%d", status.lastComputedDay);
   if (status.lastSettledDay != 0)
      nx_swprintf(lastSettled, 16, L"%d", status.lastSettledDay);
   ConsolePrintf(console, L"%-6u %-24s %-8s %-24s %-24s %-8s %-9s %-9s %d\n", facility.getId(), facility.getName(), status.enabled ? L"yes" : L"no", provider,
      (status.enabled && (status.skipReason != KpiSkipReason::NONE)) ? KpiSkipReasonName(status.skipReason) : L"-", clipDay, lastComputed, lastSettled, status.provisionalDays);
}

/**
 * Show state of the engine: kpi status [<facility>]
 */
static void ShowEngineStatus(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);

   shared_ptr<Facility> facility;
   if (buffer[0] != 0)
   {
      facility = FindFacility(console, buffer);
      if (facility == nullptr)
         return;
   }

   ConsoleWrite(console, L"ID     Facility                 Enabled  Provider                 Skip reason              Clip day Computed  Settled   Provisional days\n");
   if (facility != nullptr)
   {
      ShowFacilityEngineStatus(console, *facility);
   }
   else
   {
      unique_ptr<SharedObjectArray<NetObj>> facilities = g_idxObjectById.getObjects(OBJECT_FACILITY);
      for(int i = 0; i < facilities->size(); i++)
         ShowFacilityEngineStatus(console, static_cast<const Facility&>(*facilities->get(i)));
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Format number for console output
 */
static const wchar_t *FormatNumber(double value, wchar_t *buffer)
{
   nx_swprintf(buffer, 32, L"%.6g", value);
   return buffer;
}

/**
 * Show daily records of facility: kpi records <facility> [<from-day> [<to-day>]]
 * All records are shown without days; with only the first day given, records from that day on.
 */
static void ShowRecords(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   int32_t dayFrom = 0, dayTo = 99991231;
   time_t start;
   args = ExtractWord(args, buffer);
   if (buffer[0] != 0)
   {
      if (!ParseDay(*facility, buffer, &dayFrom, &start))
      {
         ConsoleWrite(console, L"ERROR: Invalid first day (expected YYYYMMDD)\n\n");
         return;
      }
      ExtractWord(args, buffer);
      if ((buffer[0] != 0) && (!ParseDay(*facility, buffer, &dayTo, &start) || (dayTo < dayFrom)))
      {
         ConsoleWrite(console, L"ERROR: Invalid last day (expected YYYYMMDD, not before the first day)\n\n");
         return;
      }
   }

   std::vector<KpiDailyRecord> records;
   if (!ReadKpiDailyRecords(facility->getId(), dayFrom, dayTo, &records))
   {
      ConsoleWrite(console, L"ERROR: Cannot read daily records (database failure)\n\n");
      return;
   }

   ConsolePrintf(console, L"Daily records of facility %s [%u]\n\n", facility->getName(), facility->getId());
   ConsoleWrite(console, L"Day      State       Component  Value        Quality      Lower        Upper        Compl. Method Basis Digest\n");
   for(const KpiDailyRecord& r : records)
   {
      wchar_t value[32] = L"-", lower[32] = L"-", upper[32] = L"-", basis[64] = L"-";
      if (r.attributes.quality != SampleQuality::MISSING)
         FormatNumber(r.value, value);
      if (r.attributes.bounded)
      {
         FormatNumber(r.attributes.lower, lower);
         FormatNumber(r.attributes.upper, upper);
      }
      if (r.component == EnergyComponent::EIT)
         nx_swprintf(basis, 64, L"%d (%.3f/%.3f/%.3f/%.3f)", r.basis.lowest, r.basis.share[0], r.basis.share[1], r.basis.share[2], r.basis.share[3]);
      ConsolePrintf(console, L"%d %-11s %-10s %-12s %-12s %-12s %-12s %-6.3f %-6u %-5s %.12hs\n", r.day,
         (r.state == KpiDayState::SETTLED) ? L"SETTLED" : L"PROVISIONAL", EnergyComponentName(r.component), value, SampleQualityName(r.attributes.quality),
         lower, upper, r.attributes.completeness, r.attributes.methodId, basis, r.inputDigest);
   }
   ConsolePrintf(console, L"\n%d records\n\n", static_cast<int>(records.size()));
}

/**
 * Show stored diagnostics of one day: kpi diagnostics <facility> <day>
 */
static void ShowDiagnostics(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   int32_t day;
   time_t start;
   ExtractWord(args, buffer);
   if (!ParseDay(*facility, buffer, &day, &start))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing day (expected YYYYMMDD)\n\n");
      return;
   }

   std::vector<ComputationDiagnostic> diagnostics;
   if (!ReadKpiDailyDiagnostics(facility->getId(), day, &diagnostics))
   {
      ConsoleWrite(console, L"ERROR: Cannot read diagnostics (database failure)\n\n");
      return;
   }

   ConsolePrintf(console, L"Diagnostics of facility %s [%u] for day %d\n\n", facility->getName(), facility->getId(), day);
   ConsoleWrite(console, L"Code                           Component  DCI        From                 To                   Detail\n");
   for(const ComputationDiagnostic& d : diagnostics)
   {
      wchar_t dci[16] = L"-", detail[MAX_MODEL_PARAMETER_NAME] = L"-";
      if (d.dciId != 0)
         nx_swprintf(dci, 16, L"%u", d.dciId);
      if (!std::isnan(d.detail))
         FormatNumber(d.detail, detail);
      else if (d.inputName[0] != 0)
         wcslcpy(detail, d.inputName, MAX_MODEL_PARAMETER_NAME);
      ConsolePrintf(console, L"%-30s %-10s %-10s %-20s %-20s %s\n", ComputationDiagnosticCodeName(d.code),
         (d.component >= 0) ? EnergyComponentName(static_cast<EnergyComponent>(d.component)) : L"-", dci,
         (d.from != 0) ? FormatTimestamp(d.from).cstr() : L"-", (d.to != 0) ? FormatTimestamp(d.to).cstr() : L"-", detail);
   }
   ConsolePrintf(console, L"\n%d entries\n\n", static_cast<int>(diagnostics.size()));
}

/**
 * Compute days without records: kpi compute <facility> <from-day> <to-day>
 */
static void ComputeDays(ServerConsole *console, const wchar_t *args)
{
   shared_ptr<Facility> facility;
   int32_t dayFrom, dayTo;
   if (ParseFacilityAndDays(console, args, &facility, &dayFrom, &dayTo) == nullptr)
      return;

   int32_t computedDays;
   uint32_t rcc = ComputeKpiDays(*facility, dayFrom, dayTo, &computedDays);
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"%d days computed\n\n", computedDays);
   else
      ReportComputationError(console, *facility, rcc);
}

/**
 * Recompute days: kpi recompute <facility> <from-day> <to-day> "<reason>"
 */
static void RecomputeDays(ServerConsole *console, const wchar_t *args)
{
   shared_ptr<Facility> facility;
   int32_t dayFrom, dayTo;
   args = ParseFacilityAndDays(console, args, &facility, &dayFrom, &dayTo);
   if (args == nullptr)
      return;

   StringBuffer reason(args);
   reason.trim();
   if ((reason.length() >= 2) && (reason.charAt(0) == L'"') && (reason.charAt(reason.length() - 1) == L'"'))
   {
      reason.shrink(1);
      reason.removeRange(0, 1);
      reason.trim();
   }
   if (reason.isEmpty())
   {
      ConsoleWrite(console, L"ERROR: Missing reason\n\n");
      return;
   }

   uint32_t rcc = RecomputeKpiDays(*facility, dayFrom, dayTo, reason, console->getClientSession());
   if (rcc == RCC_SUCCESS)
      ConsoleWrite(console, L"Days recomputed\n\n");
   else
      ReportComputationError(console, *facility, rcc);
}

/**
 * Show derived value with bounds
 */
static void ShowDerivedValue(ServerConsole *console, const wchar_t *name, const KpiValue& value)
{
   static const wchar_t *reasons[] = { L"", L"undefined: missing input", L"undefined: zero denominator", L"not defined by the set", L"undefined: emission factor not declared" };
   wchar_t buffer[32], lower[32], upper[32];
   if (value.undefined != Undefined::NONE)
      ConsolePrintf(console, L"   %-12s %s\n", name, reasons[static_cast<int>(value.undefined)]);
   else if (value.bounded)
      ConsolePrintf(console, L"   %-12s %-12s [%s .. %s]\n", name, FormatNumber(value.value, buffer), FormatNumber(value.lower, lower), FormatNumber(value.upper, upper));
   else
      ConsolePrintf(console, L"   %-12s %s\n", name, FormatNumber(value.value, buffer));
}

/**
 * Show rating class
 */
static void ShowRatingClass(ServerConsole *console, const wchar_t *name, const RatingClass& ratingClass)
{
   wchar_t buffer[32];
   if (ratingClass.defined)
      ConsolePrintf(console, L"   %-12s %c (%c .. %c), margin to nearest threshold %s\n", name, ratingClass.value, ratingClass.low, ratingClass.high, FormatNumber(ratingClass.margin, buffer));
   else
      ConsolePrintf(console, L"   %-12s undefined\n", name);
}

/**
 * Show emission factors applied to days of a window
 */
static void ShowEmissionFactors(ServerConsole *console, const wchar_t *name, const std::vector<EmissionFactorPeriod>& periods)
{
   wchar_t buffer[32];
   for(const EmissionFactorPeriod& p : periods)
      ConsolePrintf(console, L"   %s %s gCO2eq/kWh on days %d..%d\n", name, FormatNumber(p.factor, buffer), p.dayFrom, p.dayTo);
}

/**
 * Derive KPIs for a window: kpi derive <facility> <from-day> <to-day> [<set-id>]
 */
static void DeriveWindow(ServerConsole *console, const wchar_t *args)
{
   shared_ptr<Facility> facility;
   int32_t dayFrom, dayTo;
   args = ParseFacilityAndDays(console, args, &facility, &dayFrom, &dayTo);
   if (args == nullptr)
      return;

   wchar_t buffer[256];
   ExtractWord(args, buffer);
   const RegulatoryDefinitionSet *set = nullptr;
   if (buffer[0] != 0)
   {
      set = FindDefinitionSet(buffer);
      if (set == nullptr)
      {
         ConsolePrintf(console, L"ERROR: Definition set \"%s\" does not exist\n\n", buffer);
         return;
      }
   }

   KpiWindow window;
   if (!DeriveKpiWindow(*facility, dayFrom, dayTo, set, &window))
   {
      ConsoleWrite(console, L"ERROR: Cannot derive KPIs (facility is in design or not in operation within the window, or database failure)\n\n");
      return;
   }

   wchar_t value[32], lower[32], upper[32];
   ConsolePrintf(console, L"KPIs of facility %s [%u] for days %d..%d by definition set %s version %s\n\n", facility->getName(), facility->getId(),
      window.dayFrom, window.dayTo, window.setId, window.setVersion);

   ConsoleWrite(console, L"Components:\n");
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      const ComponentTotal& c = window.components[i];
      StringBuffer text;
      if (c.quality != SampleQuality::MISSING)
      {
         text.append(FormatNumber(c.value, value));
         if (c.bounded)
            text.append(L" [").append(FormatNumber(c.lower, lower)).append(L" .. ").append(FormatNumber(c.upper, upper)).append(L"]");
      }
      else
      {
         text.append(L"-");
      }
      ConsolePrintf(console, L"   %-12s %-40s %-12s completeness %.3f, %d of %d days missing\n", EnergyComponentName(static_cast<EnergyComponent>(i)), text.cstr(),
         SampleQualityName(c.quality), c.completeness, c.daysMissing, c.daysTotal);
   }

   ConsoleWrite(console, L"\nQuantities:\n");
   for(int i = 0; i < REG_QUANTITY_COUNT; i++)
      ShowDerivedValue(console, RegQuantityName(static_cast<RegQuantity>(i)), window.quantities[i]);

   ConsoleWrite(console, L"\nKPIs:\n");
   for(int i = 0; i < KPI_COUNT; i++)
      ShowDerivedValue(console, KpiName(static_cast<KpiId>(i)), window.kpis[i]);

   ConsolePrintf(console, L"\nIT energy measurement basis: %d (shares %.3f/%.3f/%.3f/%.3f)%s\n", window.eitBasis.lowest, window.eitBasis.share[0], window.eitBasis.share[1],
      window.eitBasis.share[2], window.eitBasis.share[3], window.nonConformantBasis ? L" - below minimum of the definition set" : L"");
   if (window.negativeOnSiteRenewable)
      ConsoleWrite(console, L"\nWARNING: On-site adjustments deduct more than on-site renewable generation of the window\n");

   if (window.classApplicable)
   {
      ConsoleWrite(console, L"\nIndicative rating classes:\n");
      ShowRatingClass(console, L"PUE", window.pueClass);
      ShowRatingClass(console, L"WUE", window.wueClass);
   }
   else
   {
      ConsoleWrite(console, L"\nRating classes are given only for a calendar year or 12 months ending on the last day\n");
   }

   const CarbonWindow& carbon = window.carbon;
   ConsoleWrite(console, L"\nCarbon emissions by method " KPI_CARBON_METHOD_ID L" version " KPI_CARBON_METHOD_VERSION L" (energy in kWh, emissions in kgCO2eq, CUE in kgCO2eq/kWh):\n");
   ShowDerivedValue(console, L"E_GRID", carbon.gridEnergy);
   ShowDerivedValue(console, L"E_BG", carbon.generatorEnergy);
   ShowDerivedValue(console, L"CO2_GRID", carbon.gridEmissions);
   ShowDerivedValue(console, L"CO2_BG", carbon.generatorEmissions);
   ShowDerivedValue(console, L"CO2_DC", carbon.emissions);
   ShowDerivedValue(console, L"CUE", carbon.cue);
   ShowEmissionFactors(console, L"Grid emission factor", carbon.gridFactors);
   ShowEmissionFactors(console, L"Generator emission factor", carbon.generatorFactors);
   if (carbon.factorBasis[0] != 0)
      ConsolePrintf(console, L"   Basis of emission factors: %s\n", carbon.factorBasis);
   if (carbon.negativeGridEnergy)
      ConsoleWrite(console, L"\nWARNING: Generation on site and heat upgrade exceed gross energy supply on at least one day (grid energy of such day is taken as zero)\n");
   ConsoleWrite(console, L"\n");
}

/**
 * Parse reporting year. Reports error to console and returns false if year is missing or not valid.
 */
static bool ParseReportingYear(ServerConsole *console, const wchar_t *text, int32_t *year)
{
   wchar_t *eptr;
   *year = wcstol(text, &eptr, 10);
   if ((text[0] == 0) || (*eptr != 0) || (*year < 1900) || (*year > 9999))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing reporting year\n\n");
      return false;
   }
   return true;
}

/**
 * Read facility and optional reporting year from command arguments: <facility> [<year>]. Year is 0 if not given.
 * Reports errors to console. Returns null facility on error.
 */
static shared_ptr<Facility> ParseFacilityAndOptionalYear(ServerConsole *console, const wchar_t *args, int32_t *year)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return facility;

   ExtractWord(args, buffer);
   *year = 0;
   if ((buffer[0] != 0) && !ParseReportingYear(console, buffer, year))
      return shared_ptr<Facility>();
   return facility;
}

/**
 * Show energy attribute ledger of facility, superseded entries included: kpi ledger list <facility> [<year>]
 * If year is given, only entries with covered period that overlaps that year are shown.
 */
static void ShowLedger(ServerConsole *console, const wchar_t *args)
{
   int32_t year;
   shared_ptr<Facility> facility = ParseFacilityAndOptionalYear(console, args, &year);
   if (facility == nullptr)
      return;

   std::vector<LedgerEntry> entries;
   if (!LoadKpiLedgerEntries(facility->getId(), &entries))
   {
      ConsoleWrite(console, L"ERROR: Cannot read ledger entries from database\n\n");
      return;
   }

   if (year != 0)
   {
      entries.erase(std::remove_if(entries.begin(), entries.end(),
         [year] (const LedgerEntry& e) { return (e.periodFrom > year * 10000 + 1231) || (e.periodTo < year * 10000 + 101); }), entries.end());
      ConsolePrintf(console, L"Energy attribute ledger of facility %s [%u], entries covering days of year %d\n\n", facility->getName(), facility->getId(), year);
   }
   else
   {
      ConsolePrintf(console, L"Energy attribute ledger of facility %s [%u]\n\n", facility->getName(), facility->getId());
   }
   if (entries.empty())
   {
      ConsoleWrite(console, L"No ledger entries\n\n");
      return;
   }

   ConsoleWrite(console,
      L"ID       | Kind   | Type      | Quantity, kWh | From     | To       | Asset    | Production [zone]      | State             | Reference            | Justification\n"
      L"---------+--------+-----------+---------------+----------+----------+----------+------------------------+-------------------+----------------------+---------------------------\n");
   for(const LedgerEntry& e : entries)
   {
      wchar_t state[32], asset[16], production[32];
      if (e.supersededBy != 0)
         nx_swprintf(state, 32, L"superseded by %u", e.supersededBy);
      else
         wcscpy(state, L"current");
      if (e.assetCommissioned != 0)
         nx_swprintf(asset, 16, L"%d", e.assetCommissioned);
      else
         wcscpy(asset, L"-");
      if (e.productionFrom != 0)
         nx_swprintf(production, 32, L"%d-%d%s", e.productionFrom, e.productionTo, e.sameZone ? L" zone" : L"");
      else
         wcscpy(production, e.sameZone ? L"zone" : L"-");
      ConsolePrintf(console, L"%-8u | %-6s | %-9s | %-13g | %-8d | %-8d | %-8s | %-22s | %-17s | %-20s | %s\n", e.id, LedgerEntryKindName(e.kind),
         (e.energyType == LedgerEnergyType::NUCLEAR) ? L"nuclear" : L"renewable", e.quantity, e.periodFrom, e.periodTo, asset, production, state, e.externalRef, e.justification);
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Parse content of ledger entry:
 *    ppa|goo|os_adj renewable|nuclear <quantity> <from-day> <to-day> [asset=<day>] [production=<from-day>-<to-day>] [zone=same] [ref=<reference>] "<justification>"
 * Quantity can be negative for on-site adjustment; zone=same states that production of guarantee of origin is located in the
 * bidding zone or Member State of the facility.
 * Reports error to console and returns false if arguments are not valid.
 */
static bool ParseLedgerEntry(ServerConsole *console, const wchar_t *args, LedgerEntry *entry)
{
   memset(entry, 0, sizeof(LedgerEntry));

   wchar_t buffer[256];
   wchar_t *eptr;

   args = ExtractWord(args, buffer);
   if (!wcsicmp(buffer, L"ppa"))
      entry->kind = LedgerEntryKind::PPA;
   else if (!wcsicmp(buffer, L"goo"))
      entry->kind = LedgerEntryKind::GOO;
   else if (!wcsicmp(buffer, L"os_adj"))
      entry->kind = LedgerEntryKind::OS_ADJ;
   else
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing kind (expected ppa, goo, or os_adj)\n\n");
      return false;
   }

   args = ExtractWord(args, buffer);
   if (!wcsicmp(buffer, L"renewable"))
      entry->energyType = LedgerEnergyType::RENEWABLE;
   else if (!wcsicmp(buffer, L"nuclear"))
      entry->energyType = LedgerEnergyType::NUCLEAR;
   else
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing energy type (expected renewable or nuclear)\n\n");
      return false;
   }

   args = ExtractWord(args, buffer);
   entry->quantity = wcstod(buffer, &eptr);
   if ((buffer[0] == 0) || (*eptr != 0))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing quantity\n\n");
      return false;
   }

   args = ExtractWord(args, buffer);
   entry->periodFrom = wcstol(buffer, &eptr, 10);
   bool valid = (buffer[0] != 0) && (*eptr == 0);
   args = ExtractWord(args, buffer);
   entry->periodTo = wcstol(buffer, &eptr, 10);
   if (!valid || (buffer[0] == 0) || (*eptr != 0))
   {
      ConsoleWrite(console, L"ERROR: Invalid or missing first or last day of covered period (expected YYYYMMDD)\n\n");
      return false;
   }

   // Optional attributes before the justification
   while(true)
   {
      const wchar_t *next = ExtractWord(args, buffer);
      if (!wcsnicmp(buffer, L"asset=", 6))
      {
         entry->assetCommissioned = wcstol(&buffer[6], &eptr, 10);
         valid = (buffer[6] != 0) && (*eptr == 0) && (entry->assetCommissioned != 0);
      }
      else if (!wcsnicmp(buffer, L"production=", 11))
      {
         entry->productionFrom = wcstol(&buffer[11], &eptr, 10);
         valid = (*eptr == L'-') && (entry->productionFrom != 0);
         if (valid)
         {
            entry->productionTo = wcstol(eptr + 1, &eptr, 10);
            valid = (*eptr == 0) && (entry->productionTo != 0);
         }
      }
      else if (!wcsicmp(buffer, L"zone=same"))
      {
         entry->sameZone = true;
      }
      else if (!wcsnicmp(buffer, L"ref=", 4))
      {
         valid = (wcslen(&buffer[4]) < 128);
         wcslcpy(entry->externalRef, &buffer[4], 128);
      }
      else
      {
         break;
      }
      if (!valid)
      {
         ConsolePrintf(console, L"ERROR: Invalid attribute \"%s\" (expected asset=<day>, production=<from-day>-<to-day>, zone=same, or ref=<reference of at most 127 characters>)\n\n", buffer);
         return false;
      }
      args = next;
   }

   StringBuffer justification(args);
   justification.trim();
   if ((justification.length() >= 2) && (justification.charAt(0) == L'"') && (justification.charAt(justification.length() - 1) == L'"'))
   {
      justification.shrink(1);
      justification.removeRange(0, 1);
   }
   if (justification.length() > 1023)
   {
      ConsoleWrite(console, L"ERROR: Justification is too long (at most 1023 characters)\n\n");
      return false;
   }
   wcslcpy(entry->justification, justification, 1024);
   return true;
}

/**
 * Report result of ledger command
 */
static void ReportLedgerResult(ServerConsole *console, uint32_t rcc, uint32_t id, const StringBuffer& errorText)
{
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Ledger entry [%u] created\n\n", id);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsolePrintf(console, L"ERROR: %s\n\n", errorText.cstr());
   else
      ConsolePrintf(console, L"ERROR: Cannot store ledger entry (RCC %u)\n\n", rcc);
}

/**
 * Add ledger entry: kpi ledger add <facility> <content> (see ParseLedgerEntry)
 */
static void AddLedgerEntry(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   LedgerEntry entry;
   if (!ParseLedgerEntry(console, args, &entry))
      return;

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = AddKpiLedgerEntry(*facility, entry, console->getClientSession(), &id, &errorText);
   ReportLedgerResult(console, rcc, id, errorText);
}

/**
 * Supersede ledger entry: kpi ledger supersede <id> <content> (see ParseLedgerEntry)
 */
static void SupersedeLedgerEntry(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   uint32_t id = wcstoul(buffer, nullptr, 0);

   LedgerEntry current;
   bool found;
   if (!FindKpiLedgerEntry(id, &current, &found))
   {
      ConsoleWrite(console, L"ERROR: Cannot read ledger entry (database failure)\n\n");
      return;
   }
   shared_ptr<NetObj> facility = found ? FindObjectById(current.facilityId, OBJECT_FACILITY) : shared_ptr<NetObj>();
   if (facility == nullptr)
   {
      ConsolePrintf(console, L"ERROR: Ledger entry [%u] does not exist\n\n", id);
      return;
   }

   LedgerEntry entry;
   if (!ParseLedgerEntry(console, args, &entry))
      return;

   uint32_t newId = 0;
   StringBuffer errorText;
   uint32_t rcc = SupersedeKpiLedgerEntry(static_cast<Facility&>(*facility), id, entry, console->getClientSession(), &newId, &errorText);
   ReportLedgerResult(console, rcc, newId, errorText);
}

/**
 * Read facility and reporting year from command arguments: <facility> <year>. Reports errors to console.
 * Returns rest of arguments or nullptr on error.
 */
static const wchar_t *ParseFacilityAndYear(ServerConsole *console, const wchar_t *args, shared_ptr<Facility> *facility, int32_t *year)
{
   wchar_t buffer[256];
   args = ExtractWord(args, buffer);
   *facility = FindFacility(console, buffer);
   if (*facility == nullptr)
      return nullptr;

   args = ExtractWord(args, buffer);
   return ParseReportingYear(console, buffer, year) ? args : nullptr;
}

/**
 * Show qualification of current ledger entries for a reporting year: kpi ledger qualify <facility> <year> [<set-id>]
 * Days of the year before entry of the facility into operation are not counted, as in the annual snapshot.
 */
static void ShowLedgerQualification(ServerConsole *console, const wchar_t *args)
{
   shared_ptr<Facility> facility;
   int32_t year;
   args = ParseFacilityAndYear(console, args, &facility, &year);
   if (args == nullptr)
      return;

   wchar_t setId[256];
   ExtractWord(args, setId);
   json_t *document;
   uint32_t rcc = QualifyKpiLedger(*facility, year, setId, &document);
   if (rcc == RCC_INVALID_ARGUMENT)
   {
      ConsolePrintf(console, L"ERROR: Definition set \"%s\" does not exist\n\n", setId);
      return;
   }
   if (rcc != RCC_SUCCESS)
   {
      ConsoleWrite(console, L"ERROR: Cannot read ledger entries or declarations from database\n\n");
      return;
   }

   int32_t dayFrom, dayTo;
   if (!KpiDayFromJson(document, "dayFrom", &dayFrom) || !KpiDayFromJson(document, "dayTo", &dayTo))
   {
      ConsolePrintf(console, L"Facility %s [%u] is not in operation in year %d (in design, or enters operation later)\n\n", facility->getName(), facility->getId(), year);
      json_decref(document);
      return;
   }

   String set = json_object_get_string(document, "setId", L"");
   String version = json_object_get_string(document, "setVersion", L"");
   ConsolePrintf(console, L"Qualification of ledger entries of facility %s [%u] for year %d (days %d - %d in operation) by definition set %s version %s\n\n",
      facility->getName(), facility->getId(), year, dayFrom, dayTo, set.cstr(), version.cstr());
   json_t *contributions = json_object_get(document, "contributions");
   if (json_array_size(contributions) == 0)
   {
      ConsoleWrite(console, L"No current ledger entries cover days of this year\n\n");
      json_decref(document);
      return;
   }

   ConsoleWrite(console,
      L"ID       | Kind   | Type      | Quantity, kWh | Qualifies as | NC           | Year, kWh     | Counted, kWh  | Remark\n"
      L"---------+--------+-----------+---------------+--------------+--------------+---------------+---------------+---------------------------\n");
   size_t i;
   json_t *c;
   json_array_foreach(contributions, i, c)
   {
      json_t *entry = json_object_get(c, "entry");
      String kind = json_object_get_string(entry, "kind", L"");
      String type = json_object_get_string(entry, "energyType", L"");
      String quantity = json_object_get_string(c, "quantity", L"-");
      String reason = json_object_get_string(c, "reason", L"");
      ConsolePrintf(console, L"%-8u | %-6s | %-9s | %-13g | %-12s | %-12s | %-13g | %-13g | %s\n", json_object_get_uint32(entry, "id", 0), kind.cstr(),
         !wcscmp(type, L"NUCLEAR") ? L"nuclear" : L"renewable", json_real_value(json_object_get(entry, "quantity")),
         quantity.cstr(), json_is_true(json_object_get(c, "nc")) ? L"yes" : L"no", json_real_value(json_object_get(c, "volume")),
         json_real_value(json_object_get(c, "windowVolume")), wcscmp(reason, L"NONE") ? reason.cstr() : L"");
   }

   json_t *volumes = json_object_get(document, "volumes");
   wchar_t value[32], nc[32];
   ConsoleWrite(console, L"\nQualifying volumes counted for days in operation, kWh (of them meeting _NC requirements):\n");
   static const char *quantities[] = { "ERES_PPA", "ERES_GOO", "ENUC_PPA", "ENUC_GOO" };
   for(const char *q : quantities)
   {
      char ncKey[32];
      snprintf(ncKey, sizeof(ncKey), "%s_NC", q);
      ConsolePrintf(console, L"   %-12hs %s (%s)\n", q, FormatNumber(json_real_value(json_object_get(volumes, q)), value),
         FormatNumber(json_real_value(json_object_get(volumes, ncKey)), nc));
   }
   ConsolePrintf(console, L"   %-12s %s\n", L"ERES_OS adj.", FormatNumber(json_real_value(json_object_get(volumes, "ERES_OS_ADJ")), value));
   ConsolePrintf(console, L"   %-12s %s\n\n", L"ENUC_OS adj.", FormatNumber(json_real_value(json_object_get(volumes, "ENUC_OS_ADJ")), value));
   json_decref(document);
}

/**
 * Show annual snapshots of facility, all versions: kpi snapshot list <facility> [<year>]
 */
static void ShowSnapshots(ServerConsole *console, const wchar_t *args)
{
   int32_t year;
   shared_ptr<Facility> facility = ParseFacilityAndOptionalYear(console, args, &year);
   if (facility == nullptr)
      return;

   std::vector<KpiSnapshotInfo> snapshots;
   if (!ReadKpiSnapshots(facility->getId(), &snapshots))
   {
      ConsoleWrite(console, L"ERROR: Cannot read snapshots from database\n\n");
      return;
   }

   if (year != 0)
   {
      snapshots.erase(std::remove_if(snapshots.begin(), snapshots.end(), [year] (const KpiSnapshotInfo& s) { return s.reportingYear != year; }), snapshots.end());
      ConsolePrintf(console, L"Annual snapshots of facility %s [%u] for year %d\n\n", facility->getName(), facility->getId(), year);
   }
   else
   {
      ConsolePrintf(console, L"Annual snapshots of facility %s [%u]\n\n", facility->getName(), facility->getId());
   }
   if (snapshots.empty())
   {
      ConsoleWrite(console, L"No snapshots\n\n");
      return;
   }

   ConsoleWrite(console,
      L"ID       | Year | Version | Supersedes | Definition set       | Frozen at            | By       | State      | Reason\n"
      L"---------+------+---------+------------+----------------------+----------------------+----------+------------+---------------------------\n");
   for(size_t i = 0; i < snapshots.size(); i++)
   {
      const KpiSnapshotInfo& s = snapshots[i];
      const wchar_t *state = L"superseded";
      if ((i + 1 == snapshots.size()) || (snapshots[i + 1].reportingYear != s.reportingYear))
      {
         KpiSnapshotStatus status;
         state = !GetKpiSnapshotStatus(*facility, s.reportingYear, &status) ? L"unknown" : (status.stale ? L"stale" : L"current");
      }
      wchar_t set[64], timeText[64];
      nx_swprintf(set, 64, L"%s/%s", s.setId, s.setVersion);
      ConsolePrintf(console, L"%-8u | %-4d | %-7d | %-10u | %-20s | %-20s | %-8u | %-10s | %s\n", s.id, s.reportingYear, s.version, s.supersedes, set,
         FormatTimestamp(s.frozenAt, timeText), s.frozenBy, state, s.reason);
   }
   ConsoleWrite(console, L"\n");
}

/**
 * Show content of annual snapshot as JSON document: kpi snapshot show <id>
 */
static void ShowSnapshot(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   uint32_t id = wcstoul(buffer, nullptr, 0);

   KpiSnapshotInfo info;
   char *content;
   if (!ReadKpiSnapshot(id, &info, &content))
   {
      ConsolePrintf(console, L"ERROR: Snapshot [%u] does not exist or cannot be read\n\n", id);
      return;
   }

   wchar_t timeText[64];
   ConsolePrintf(console, L"Snapshot [%u] of facility [%u] for year %d, version %d, frozen at %s by definition set %s version %s\n\n", info.id, info.facilityId,
      info.reportingYear, info.version, FormatTimestamp(info.frozenAt, timeText), info.setId, info.setVersion);

   // Stored document is compact; it is shown indented
   json_t *json = json_loads(content, 0, nullptr);
   MemFree(content);
   if (json == nullptr)
   {
      ConsoleWrite(console, L"ERROR: Content of the snapshot is not a valid JSON document\n\n");
      return;
   }
   char *text = json_dumps(json, JSON_INDENT(3) | JSON_SORT_KEYS);
   json_decref(json);
   wchar_t *wtext = WideStringFromUTF8String(text);
   MemFree(text);
   ConsoleWrite(console, wtext);
   ConsoleWrite(console, L"\n\n");
   MemFree(wtext);
}

/**
 * Freeze annual snapshot: kpi snapshot freeze <facility> <year> ["<reason>"]
 * Reason is mandatory if the year already has a snapshot.
 */
static void FreezeSnapshot(ServerConsole *console, const wchar_t *args)
{
   shared_ptr<Facility> facility;
   int32_t year;
   args = ParseFacilityAndYear(console, args, &facility, &year);
   if (args == nullptr)
      return;

   StringBuffer reason(args);
   reason.trim();
   if ((reason.length() >= 2) && (reason.charAt(0) == L'"') && (reason.charAt(reason.length() - 1) == L'"'))
   {
      reason.shrink(1);
      reason.removeRange(0, 1);
   }

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = FreezeKpiSnapshot(*facility, year, reason, console->getClientSession(), &id, &errorText);
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Snapshot [%u] frozen\n\n", id);
   else if ((rcc == RCC_INCOMPATIBLE_OPERATION) || (rcc == RCC_INVALID_ARGUMENT) || (rcc == RCC_OPERATION_IN_PROGRESS))
      ConsolePrintf(console, L"ERROR: %s\n\n", errorText.cstr());
   else
      ConsolePrintf(console, L"ERROR: Cannot freeze snapshot (RCC %u)\n\n", rcc);
}

/**
 * Rebuild mirrored DCIs from daily records: kpi resync-dci <facility>
 */
static void ResyncDcis(ServerConsole *console, const wchar_t *args)
{
   wchar_t buffer[256];
   ExtractWord(args, buffer);
   shared_ptr<Facility> facility = FindFacility(console, buffer);
   if (facility == nullptr)
      return;

   uint32_t rcc = ResyncKpiDcis(*facility);
   if (rcc == RCC_SUCCESS)
      ConsoleWrite(console, L"DCIs rebuilt from daily records\n\n");
   else
      ReportComputationError(console, *facility, rcc);
}

/**
 * Run one engine cycle: kpi cycle
 */
static void RunEngineCycle(ServerConsole *console)
{
   RunKpiEngineCycle(time(nullptr));
   ConsoleWrite(console, L"Engine cycle completed\n\n");
}

/**
 * Handler for "kpi" console command
 */
void HandleKpiCommand(ServerConsole *console, const wchar_t *args)
{
   wchar_t subcommand[256];
   args = ExtractWord(args, subcommand);

   if (IsCommand(L"BINDINGS", subcommand, 1))
   {
      ShowBindings(console, args);
   }
   else if (IsCommand(L"COMPUTE", subcommand, 2))
   {
      ComputeDays(console, args);
   }
   else if (IsCommand(L"CYCLE", subcommand, 2))
   {
      RunEngineCycle(console);
   }
   else if (IsCommand(L"DERIVE", subcommand, 2))
   {
      DeriveWindow(console, args);
   }
   else if (IsCommand(L"DIAGNOSTICS", subcommand, 2))
   {
      ShowDiagnostics(console, args);
   }
   else if (IsCommand(L"RECOMPUTE", subcommand, 3))
   {
      RecomputeDays(console, args);
   }
   else if (IsCommand(L"RECORDS", subcommand, 3))
   {
      ShowRecords(console, args);
   }
   else if (IsCommand(L"RESYNC-DCI", subcommand, 3))
   {
      ResyncDcis(console, args);
   }
   else if (IsCommand(L"STATUS", subcommand, 1))
   {
      ShowEngineStatus(console, args);
   }
   else if (IsCommand(L"DECLARATIONS", subcommand, 8))
   {
      ShowDeclarations(console, args);
   }
   else if (IsCommand(L"DECLARE", subcommand, 7))
   {
      DeclareFacilityAttribute(console, args);
   }
   else if (IsCommand(L"GAPMAP", subcommand, 1))
   {
      ShowGapMap(console, args);
   }
   else if (IsCommand(L"LEDGER", subcommand, 1))
   {
      wchar_t action[256];
      const wchar_t *next = ExtractWord(args, action);
      if (IsCommand(L"LIST", action, 1))
         ShowLedger(console, next);
      else if (IsCommand(L"ADD", action, 1))
         AddLedgerEntry(console, next);
      else if (IsCommand(L"SUPERSEDE", action, 1))
         SupersedeLedgerEntry(console, next);
      else if (IsCommand(L"QUALIFY", action, 1))
         ShowLedgerQualification(console, next);
      else
         ConsoleWrite(console, L"ERROR: Invalid ledger subcommand (expected list, add, supersede, or qualify)\n\n");
   }
   else if (IsCommand(L"SNAPSHOT", subcommand, 2))
   {
      wchar_t action[256];
      const wchar_t *next = ExtractWord(args, action);
      if (IsCommand(L"LIST", action, 1))
         ShowSnapshots(console, next);
      else if (IsCommand(L"SHOW", action, 1))
         ShowSnapshot(console, next);
      else if (IsCommand(L"FREEZE", action, 1))
         FreezeSnapshot(console, next);
      else
         ConsoleWrite(console, L"ERROR: Invalid snapshot subcommand (expected list, show, or freeze)\n\n");
   }
   else if (IsCommand(L"PROXY", subcommand, 3))
   {
      wchar_t action[256];
      const wchar_t *next = ExtractWord(args, action);
      if (IsCommand(L"LIST", action, 1))
         ShowProxyDeclarations(console, next);
      else if (IsCommand(L"ADD", action, 1))
         AddProxy(console, next);
      else if (IsCommand(L"SUPERSEDE", action, 1))
         SupersedeProxy(console, next);
      else if (IsCommand(L"END", action, 1))
         EndProxy(console, next);
      else
         ConsoleWrite(console, L"ERROR: Invalid proxy subcommand (expected list, add, supersede, or end)\n\n");
   }
   else if (IsCommand(L"PARAMETERS", subcommand, 3))
   {
      wchar_t action[256];
      const wchar_t *next = ExtractWord(args, action);
      if (IsCommand(L"LIST", action, 1))
         ShowModelParameterSets(console, next);
      else if (IsCommand(L"ADD", action, 1))
         AddModelParameters(console, next, false);
      else if (IsCommand(L"SUPERSEDE", action, 1))
         SupersedeModelParameters(console, next);
      else if (IsCommand(L"END", action, 1))
         AddModelParameters(console, next, true);
      else
         ConsoleWrite(console, L"ERROR: Invalid model parameters subcommand (expected list, add, supersede, or end)\n\n");
   }
   else if (IsCommand(L"PROFILE", subcommand, 3))
   {
      wchar_t action[256];
      const wchar_t *next = ExtractWord(args, action);
      if (IsCommand(L"SET", action, 3))
         SetProfileRecord(console, next);
      else if (IsCommand(L"CLEAR", action, 5))
         ClearProfileRecord(console, next);
      else
         ShowProfile(console, args);
   }
   else
   {
      ConsoleWrite(console,
         L"ERROR: Invalid KPI subcommand\n"
         L"Valid subcommands are:\n"
         L"   bindings <facility>\n"
         L"   compute <facility> <from-day> <to-day>\n"
         L"   cycle\n"
         L"   declarations <facility>\n"
         L"   declare <facility> <key> <value> [<from-day>]\n"
         L"   derive <facility> <from-day> <to-day> [<set-id>]\n"
         L"   diagnostics <facility> <day>\n"
         L"   gapmap <facility> [<from-day> [<to-day>]]\n"
         L"   ledger list <facility> [<year>]\n"
         L"   ledger add <facility> ppa|goo|os_adj renewable|nuclear <kWh> <from-day> <to-day> [asset=<day>] [production=<from-day>-<to-day>] [zone=same] [ref=<reference>] \"<justification>\"\n"
         L"   ledger supersede <id> ppa|goo|os_adj renewable|nuclear <kWh> <from-day> <to-day> [asset=<day>] [production=<from-day>-<to-day>] [zone=same] [ref=<reference>] \"<justification>\"\n"
         L"   ledger qualify <facility> <year> [<set-id>]\n"
         L"   parameters list <facility>\n"
         L"   parameters add <facility> <provider> facility|<power-domain-id> <from-day> <name>=<value> [...] \"<justification>\"\n"
         L"   parameters supersede <facility> <id> <from-day> <name>=<value> [...] \"<justification>\"\n"
         L"   parameters end <facility> <provider> facility|<power-domain-id> <from-day> \"<justification>\"\n"
         L"   profile <facility>\n"
         L"   profile set <facility> <slot> metered|proxied|absent|not_applicable [expected=<n>] [level=<class>[:<domain-type>]] [\"<comment>\"]\n"
         L"   profile clear <facility> <slot>\n"
         L"   proxy list <facility>\n"
         L"   proxy add <facility> <slot> add|deduct <quantity> <from-day> [<to-day>] \"<justification>\"\n"
         L"   proxy supersede <id> <quantity> <from-day> [<to-day>] \"<justification>\"\n"
         L"   proxy end <id> <last-day>\n"
         L"   recompute <facility> <from-day> <to-day> \"<reason>\"\n"
         L"   records <facility> [<from-day> [<to-day>]]\n"
         L"   resync-dci <facility>\n"
         L"   snapshot list <facility> [<year>]\n"
         L"   snapshot show <id>\n"
         L"   snapshot freeze <facility> <year> [\"<reason>\"]\n"
         L"   status [<facility>]\n\n");
   }
}
