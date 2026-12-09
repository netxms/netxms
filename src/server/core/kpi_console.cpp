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
   else if (IsCommand(L"PROFILE", subcommand, 1))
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
         L"   profile <facility>\n"
         L"   profile set <facility> <slot> metered|proxied|absent|not_applicable [expected=<n>] [level=<class>[:<domain-type>]] [\"<comment>\"]\n"
         L"   profile clear <facility> <slot>\n\n");
   }
}
