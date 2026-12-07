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
         if (level.ambiguous)
            ConsolePrintf(console, L"   %-24s LEVEL_AMBIGUOUS (bound at several levels, no primary bindings)\n", level.slot->tag);
         else
            ConsolePrintf(console, L"   %-24s %s\n", level.slot->tag, LevelName(level.summingClass, level.summingDomainType).cstr());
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
   else
   {
      ConsoleWrite(console, L"ERROR: Invalid KPI subcommand\nValid subcommands are:\n   bindings <facility>\n\n");
   }
}
