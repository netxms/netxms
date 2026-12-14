/*
** NetXMS database manager library
** Copyright (C) 2004-2026 Victor Kirhenshtein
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
** File: confirm.cpp
**
**/

#include "libnxdbmgr.h"

#ifdef _WIN32
#include <conio.h>
#endif

/**
 * "Operation in progress" flag
 */
static bool m_operationInProgress = false;

/**
 * Set "operation in progress" flag
 */
void SetOperationInProgress(bool inProgress)
{
   m_operationInProgress = inProgress;
}

/**
 * GUI mode
 */
static bool s_guiMode = false;

/**
 * Set GUI mode
 */
void LIBNXDBMGR_EXPORTABLE SetDBMgrGUIMode(bool guiMode)
{
   s_guiMode = guiMode;
}

/**
 * Forced confirmation mode
 */
static bool s_forcedConfirmation = false;

/**
 * Set force configrmation mode
 */
void LIBNXDBMGR_EXPORTABLE SetDBMgrForcedConfirmationMode(bool forced)
{
   s_forcedConfirmation = forced;
}

/**
 * Bulk answer used by GetYesNoEx without caller-supplied bulk answer
 */
static BulkAnswer s_bulkAnswer;

/**
 * Fail on fix mode: every confirmation is answered "No" without asking (nxdbmgr check stops at first error found)
 */
static bool s_failOnFix = false;

/**
 * Set fail on fix mode
 */
void LIBNXDBMGR_EXPORTABLE SetDBMgrFailOnFixMode(bool fail)
{
   s_failOnFix = fail;
}

/**
 * Check if fail on fix mode is set
 */
bool LIBNXDBMGR_EXPORTABLE IsDBMgrFailOnFixMode()
{
   return s_failOnFix;
}

/**
 * Get Yes or No answer from keyboard. Bulk answers ("All" / "Skip") are offered only when bulkAnswer is not null.
 */
static bool GetYesNoInternal(BulkAnswer *bulkAnswer, const TCHAR *format, va_list args)
{
   if (s_guiMode)
   {
      if (s_failOnFix)
         return false;
      if (s_forcedConfirmation || ((bulkAnswer != nullptr) && bulkAnswer->yesForAll))
         return true;
      if ((bulkAnswer != nullptr) && bulkAnswer->noForAll)
         return false;

      TCHAR message[8192];
      _vsntprintf(message, 8192, format, args);

#ifdef _WIN32
      return MessageBox(nullptr, message, _T("NetXMS Database Manager"), MB_YESNO | MB_ICONQUESTION) == IDYES;
#else
      return false;
#endif
   }
   else
   {
      if (m_operationInProgress)
         _tprintf(_T("\n"));
      _vtprintf(format, args);
      _tprintf((bulkAnswer != nullptr) ? _T(" (Yes/No/All/Skip) ") : _T(" (Yes/No) "));

      if (s_failOnFix)
      {
         _tprintf(_T("N\n"));
         return false;
      }
      if (s_forcedConfirmation || ((bulkAnswer != nullptr) && bulkAnswer->yesForAll))
      {
         _tprintf(_T("Y\n"));
         return true;
      }
      else if ((bulkAnswer != nullptr) && bulkAnswer->noForAll)
      {
         _tprintf(_T("N\n"));
         return false;
      }
      else
      {
#ifdef _WIN32
         while(true)
         {
            int ch = _getch();
            if ((ch == 'y') || (ch == 'Y'))
            {
               _tprintf(_T("Y\n"));
               return true;
            }
            if ((bulkAnswer != nullptr) && ((ch == 'a') || (ch == 'A')))
            {
               _tprintf(_T("A\n"));
               bulkAnswer->yesForAll = true;
               return true;
            }
            if ((ch == 'n') || (ch == 'N'))
            {
               _tprintf(_T("N\n"));
               return false;
            }
            if ((bulkAnswer != nullptr) && ((ch == 's') || (ch == 'S')))
            {
               _tprintf(_T("S\n"));
               bulkAnswer->noForAll = true;
               return false;
            }
         }
#else
         fflush(stdout);
         TCHAR buffer[16];
         if (_fgetts(buffer, 16, stdin) == nullptr)
         {
            if (bulkAnswer != nullptr)
               bulkAnswer->noForAll = true;
            return false;
         }

         Trim(buffer);
         if (bulkAnswer != nullptr)
         {
            if ((buffer[0] == 'a') || (buffer[0] == 'A'))
            {
               bulkAnswer->yesForAll = true;
               return true;
            }
            if ((buffer[0] == 's') || (buffer[0] == 'S'))
            {
               bulkAnswer->noForAll = true;
               return false;
            }
         }
         return ((buffer[0] == 'y') || (buffer[0] == 'Y'));
#endif
      }
   }
}

/**
 * Get Yes or No answer from keyboard
 */
bool LIBNXDBMGR_EXPORTABLE GetYesNo(const TCHAR *format, ...)
{
   va_list args;
   va_start(args, format);
   bool result = GetYesNoInternal(nullptr, format, args);
   va_end(args);
   return result;
}

/**
 * Get Yes or No answer from keyboard (with bulk answer options). Bulk answer is shared by all such prompts
 * until reset by ResetBulkYesNo() (StartStage() and EndStage() reset it).
 */
bool LIBNXDBMGR_EXPORTABLE GetYesNoEx(const TCHAR *format, ...)
{
   va_list args;
   va_start(args, format);
   bool result = GetYesNoInternal(&s_bulkAnswer, format, args);
   va_end(args);
   return result;
}

/**
 * Get Yes or No answer from keyboard (with bulk answer options). Bulk answer is kept in caller-supplied object,
 * so prompts of different kinds within one stage do not answer each other.
 */
bool LIBNXDBMGR_EXPORTABLE GetYesNoEx(BulkAnswer& bulkAnswer, const TCHAR *format, ...)
{
   va_list args;
   va_start(args, format);
   bool result = GetYesNoInternal(&bulkAnswer, format, args);
   va_end(args);
   return result;
}

/**
 * Reset bulk yes/no answer
 */
void LIBNXDBMGR_EXPORTABLE ResetBulkYesNo()
{
   s_bulkAnswer.yesForAll = false;
   s_bulkAnswer.noForAll = false;
}
