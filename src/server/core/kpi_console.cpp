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

   BindingSet bindings = ResolveFacilityBindings(*facility);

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

   json_t *map = BuildGapMap(*facility, from, to);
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

   uint32_t rcc = SetMeteringProfileRecord(*facility, record, nullptr);
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Metering profile record for slot %s set\n\n", record.slotTag);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsoleWrite(console, L"ERROR: Record is not valid (unknown slot, state not allowed for the slot, missing expected binding count for metered slot, or summing level at which the slot cannot be bound)\n\n");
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
   uint32_t rcc = DeleteMeteringProfileRecord(*facility, buffer, nullptr);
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

   uint32_t rcc = SetFacilityDeclaration(*facility, key, day, value, nullptr);
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Declaration %s set to \"%s\", effective from %d\n\n", key, value.cstr(), day);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsoleWrite(console, L"ERROR: Declaration is not valid (unknown key, value not accepted for the key, or invalid day)\n\n");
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
static void ReportProxyResult(ServerConsole *console, uint32_t rcc, uint32_t id, const wchar_t *invalidArgumentText)
{
   if (rcc == RCC_SUCCESS)
      ConsolePrintf(console, L"Proxy declaration [%u] created\n\n", id);
   else if (rcc == RCC_INVALID_ARGUMENT)
      ConsolePrintf(console, L"ERROR: %s\n\n", invalidArgumentText);
   else if (rcc == RCC_INVALID_OBJECT_ID)
      ConsoleWrite(console, L"ERROR: Facility of this declaration does not exist\n\n");
   else
      ConsolePrintf(console, L"ERROR: Cannot store proxy declaration (RCC %u)\n\n", rcc);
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
   uint32_t rcc = AddProxyDeclaration(*facility, slotTag, kind, quantity, validFrom, validTo, justification, nullptr, &id);
   ReportProxyResult(console, rcc, id,
      L"Declaration is not valid (slot that feeds no component, negative quantity, invalid days, missing justification, or deduction on slot that is not metered in facility profile)");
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

   uint32_t newId = 0;
   uint32_t rcc = SupersedeProxyDeclaration(id, quantity, validFrom, validTo, justification, nullptr, &newId);
   ReportProxyResult(console, rcc, newId, L"Declaration does not exist, is already superseded, or new content is not valid");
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

   uint32_t newId = 0;
   uint32_t rcc = EndProxyDeclaration(id, lastDay, nullptr, &newId);
   ReportProxyResult(console, rcc, newId, L"Declaration does not exist, is already superseded, or last day is not valid (it cannot precede the first day)");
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
         L"   declarations <facility>\n"
         L"   declare <facility> <key> <value> [<from-day>]\n"
         L"   gapmap <facility> [<from-day> [<to-day>]]\n"
         L"   profile <facility>\n"
         L"   profile set <facility> <slot> metered|proxied|absent|not_applicable [expected=<n>] [level=<class>[:<domain-type>]] [\"<comment>\"]\n"
         L"   profile clear <facility> <slot>\n"
         L"   proxy list <facility>\n"
         L"   proxy add <facility> <slot> add|deduct <quantity> <from-day> [<to-day>] \"<justification>\"\n"
         L"   proxy supersede <id> <quantity> <from-day> [<to-day>] \"<justification>\"\n"
         L"   proxy end <id> <last-day>\n\n");
   }
}
