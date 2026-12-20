/*
** nxbundle - command line tool for creation of signed assessment bundles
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
** File: versions.cpp
**
**/

#include "ingest.h"

/**
 * Sources write versions for people, not for programs: "0" for "from the beginning", a release line in place
 * of a version ("21.2", "10.11.xxxx"), several fixed releases in one element ("22.3R2-S2, 22.3R3-S1"), plain
 * text ("10.11.1010 and below"). Functions in this file turn the forms that are regular enough to be read
 * without guessing into versions and ranges in canonical form of the platform's version scheme. Anything else
 * is reported to the caller, which leaves the statement out and lists it in the report of the run.
 */

/**
 * Convert to lowercase (ASCII only)
 */
std::string ToLowerCase(const std::string& text)
{
   std::string result(text);
   for(size_t i = 0; i < result.length(); i++)
   {
      if ((result[i] >= 'A') && (result[i] <= 'Z'))
         result[i] += 'a' - 'A';
   }
   return result;
}

/**
 * Check for whitespace character
 */
static inline bool IsSpace(char ch)
{
   return (ch == ' ') || (ch == '\t') || (ch == '\r') || (ch == '\n');
}

/**
 * Check for decimal digit
 */
static inline bool IsDigit(char ch)
{
   return (ch >= '0') && (ch <= '9');
}

/**
 * Check for ASCII letter
 */
static inline bool IsLetter(char ch)
{
   return ((ch >= 'a') && (ch <= 'z')) || ((ch >= 'A') && (ch <= 'Z'));
}

/**
 * Remove surrounding whitespace
 */
std::string Trim(const std::string& text)
{
   size_t start = 0, end = text.length();
   while((start < end) && IsSpace(text[start]))
      start++;
   while((end > start) && IsSpace(text[end - 1]))
      end--;
   return text.substr(start, end - start);
}

/**
 * Replace every run of whitespace with one space and remove surrounding whitespace
 */
std::string CollapseWhitespace(const char *text)
{
   std::string result;
   for(const char *p = text; *p != 0; p++)
   {
      if (!IsSpace(*p))
         result.push_back(*p);
      else if (!result.empty() && (result.back() != ' '))
         result.push_back(' ');
   }
   while(!result.empty() && (result.back() == ' '))
      result.pop_back();
   return result;
}

/**
 * Bring text of several lines to common form: every run of whitespace with a line break in it becomes one line break,
 * any other run one space; surrounding whitespace is removed
 */
std::string NormalizeText(const char *text)
{
   std::string result;
   bool space = false, lineBreak = false;
   for(const char *p = text; *p != 0; p++)
   {
      if (IsSpace(*p))
      {
         space = true;
         if ((*p == '\n') || (*p == '\r'))
            lineBreak = true;
         continue;
      }
      if (space && !result.empty())
         result.push_back(lineBreak ? '\n' : ' ');
      space = false;
      lineBreak = false;
      result.push_back(*p);
   }
   return result;
}

/**
 * Add value to list if it is not there yet
 */
void AddUnique(std::vector<std::string> *list, const std::string& value)
{
   for(const std::string& element : *list)
   {
      if (element == value)
         return;
   }
   list->push_back(value);
}

/**
 * Add version to version set
 */
void IngestVersionSet::addVersion(const std::string& version)
{
   AddUnique(&versions, version);
}

/**
 * Add range to version set
 */
void IngestVersionSet::addRange(const std::string& introduced, const std::string& fixed, const std::string& lastAffected)
{
   IngestRange range;
   range.introduced = introduced;
   range.fixed = fixed;
   range.lastAffected = lastAffected;
   for(const IngestRange& r : ranges)
   {
      if (r == range)
         return;
   }
   ranges.push_back(range);
}

/**
 * Check if text ends with given suffix
 */
static bool EndsWith(const std::string& text, const char *suffix)
{
   size_t length = strlen(suffix);
   return (text.length() >= length) && (text.compare(text.length() - length, length, suffix) == 0);
}

/**
 * Check if text starts with given prefix
 */
static bool StartsWith(const std::string& text, const char *prefix)
{
   return text.compare(0, strlen(prefix), prefix) == 0;
}

/**
 * Parse timestamp as written by sources: date, optionally followed by time with optional seconds, fraction
 * of a second and time zone (UTC is assumed if there is none)
 */
bool ParseSourceTimestamp(const char *text, time_t *timestamp)
{
   int year, month, day, hour = 0, minute = 0, second = 0, consumed = 0;
   if ((sscanf(text, "%4d-%2d-%2d%n", &year, &month, &day, &consumed) != 3) || (consumed != 10))
      return false;
   if ((year < 1970) || (year > 9999) || (month < 1) || (month > 12) || (day < 1) || (day > 31))
      return false;

   const char *p = text + consumed;
   int offset = 0;
   if ((*p == 'T') || (*p == 't') || (*p == ' '))
   {
      p++;
      if ((sscanf(p, "%2d:%2d%n", &hour, &minute, &consumed) != 2) || (consumed != 5))
         return false;
      p += consumed;
      if (*p == ':')
      {
         if ((sscanf(p + 1, "%2d%n", &second, &consumed) != 1) || (consumed != 2))
            return false;
         p += 3;
      }
      if (*p == '.')
      {
         p++;
         while(IsDigit(*p))
            p++;
      }
      if ((*p == '+') || (*p == '-'))
      {
         int offsetHours, offsetMinutes = 0;
         if (sscanf(p + 1, "%2d:%2d", &offsetHours, &offsetMinutes) < 1)
            return false;
         offset = (offsetHours * 60 + offsetMinutes) * 60;
         if (*p == '-')
            offset = -offset;
      }
      else if ((*p != 0) && (*p != 'Z') && (*p != 'z'))
      {
         return false;
      }
      if ((hour > 23) || (minute > 59) || (second > 60))
         return false;
   }
   else if (*p != 0)
   {
      return false;
   }

   struct tm t;
   memset(&t, 0, sizeof(t));
   t.tm_year = year - 1900;
   t.tm_mon = month - 1;
   t.tm_mday = day;
   t.tm_hour = hour;
   t.tm_min = minute;
   t.tm_sec = second;
   *timestamp = timegm(&t) - offset;
   return true;
}

/**
 * Get part of affects entry ID that identifies hardware the entry is limited to: names of hardware as
 * written by the source, in lowercase with hyphens for anything that is not a letter or digit, sorted.
 * Long list is replaced by its digest, because entry ID becomes part of rule IDs.
 */
std::string GetHardwareKey(const std::vector<std::string>& names)
{
   std::set<std::string> parts;
   for(const std::string& name : names)
   {
      std::string part;
      for(char ch : ToLowerCase(name))
      {
         if (IsDigit(ch) || IsLetter(ch))
            part.push_back(ch);
         else if (!part.empty() && (part.back() != '-'))
            part.push_back('-');
      }
      while(!part.empty() && (part.back() == '-'))
         part.pop_back();
      if (!part.empty())
         parts.insert(part);
   }

   std::string key;
   for(const std::string& part : parts)
   {
      if (!key.empty())
         key.push_back('+');
      key.append(part);
   }
   if (key.length() > 40)
   {
      BYTE digest[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(key.c_str(), key.length(), digest);
      char text[16];
      BinToStrExA(digest, 4, text, 0, 0);
      key = "hw-";
      key.append(ToLowerCase(text));
   }
   return key;
}

/**
 * Check if text stands for "no particular version": lower bound of a range that starts from the first
 * version, or all versions when it is the only thing said
 */
bool IsVersionPlaceholder(const std::string& text)
{
   static const char *placeholders[] = { "", "0", "*", "-", "n/a", "na", "none", "unspecified", "unknown", "all", "all versions", nullptr };
   std::string value = ToLowerCase(Trim(text));
   for(int i = 0; placeholders[i] != nullptr; i++)
   {
      if (value == placeholders[i])
         return true;
   }
   return false;
}

/**
 * Compare two versions in canonical form
 */
static FirmwareVersionOrder CompareVersions(FirmwareVersionScheme scheme, const std::string& a, const std::string& b)
{
   wchar_t *wa = WideStringFromUTF8String(a.c_str());
   wchar_t *wb = WideStringFromUTF8String(b.c_str());
   FirmwareVersionOrder order = CompareFirmwareVersions(scheme, wa, wb);
   MemFree(wa);
   MemFree(wb);
   return order;
}

/**
 * Convert version as written by a source to canonical form of given scheme, with normalizer of the scheme
 * that device drivers use. On top of what normalizers do, this function removes punctuation at the end,
 * list of image prefixes in front of dot-separated numbers ("KB/WC/YA.16.11.0012") and release channel
 * written after RouterOS version without parentheses ("6.49.7 Stable").
 */
bool NormalizeSourceVersion(FirmwareVersionScheme scheme, const std::string& text, std::string *version)
{
   std::string value = Trim(text);
   while(!value.empty() && ((value.back() == '.') || (value.back() == ',') || (value.back() == ';')))
      value.pop_back();
   if (value.empty())
      return false;

   if (scheme == FirmwareVersionScheme::INTDOT)
   {
      // Normalizer removes one prefix made of letters; list of prefixes is removed here
      size_t start = 0;
      while((start < value.length()) && (IsLetter(value[start]) || (value[start] == '/') || (value[start] == '.')))
         start++;
      if ((start > 0) && (start < value.length()) && IsDigit(value[start]))
         value = value.substr(start);
   }
   else if (scheme == FirmwareVersionScheme::ROUTEROS)
   {
      size_t space = value.find(' ');
      if ((space != std::string::npos) && (value.find('(') == std::string::npos))
      {
         std::string channel = ToLowerCase(Trim(value.substr(space)));
         if ((channel != "stable") && (channel != "long-term") && (channel != "testing") && (channel != "development"))
            return false;
         value = value.substr(0, space);
      }
      if ((value[0] == 'v') || (value[0] == 'V'))
         value = value.substr(1);
   }
   else if (scheme == FirmwareVersionScheme::SEMVER)
   {
      if ((value[0] == 'v') || (value[0] == 'V'))
         value = value.substr(1);
   }

   // A version does not have spaces inside; text with spaces is something else
   if ((scheme != FirmwareVersionScheme::ROUTEROS) && (value.find(' ') != std::string::npos))
      return false;

   wchar_t *raw = WideStringFromUTF8String(value.c_str());
   wchar_t buffer[64];
   bool success;
   switch(scheme)
   {
      case FirmwareVersionScheme::EXACT:
         success = NormalizeExactFirmwareVersion(raw, buffer, 64);
         break;
      case FirmwareVersionScheme::INTDOT:
         success = NormalizeIntDotFirmwareVersion(raw, buffer, 64);
         break;
      case FirmwareVersionScheme::JUNOS:
      {
         bool evolved;
         success = NormalizeJunosFirmwareVersion(raw, buffer, 64, &evolved);
         break;
      }
      case FirmwareVersionScheme::ROUTEROS:
         success = NormalizeRouterOSFirmwareVersion(raw, buffer, 64);
         break;
      default:
         success = (wcslen(raw) < 64) && IsValidFirmwareVersion(scheme, raw);
         if (success)
            wcscpy(buffer, raw);
         break;
   }
   MemFree(raw);
   if (!success)
      return false;

   char *utf8 = UTF8StringFromWideString(buffer);
   *version = utf8;
   MemFree(utf8);
   return true;
}

/**
 * Remove wildcard from the end of release line designation ("21.1*", "21.*", "7.20.x", "10.11.xxxx",
 * "15.xx.xxxx", "10.4.x.x"). Returns true if there was one. Mark of Junos OS Evolved at the end is removed
 * in any case: platform is known from the product, not from the version.
 */
static bool StripWildcard(std::string *text)
{
   // Mark of Junos OS Evolved is written after the wildcard ("21.1*-EVO")
   if ((text->length() > 4) && (text->compare(text->length() - 4, 4, "-EVO") == 0))
      text->erase(text->length() - 4);

   bool found = false;
   while(!text->empty())
   {
      char last = text->back();
      if (last == '*')
      {
         text->pop_back();
         found = true;
      }
      else if ((last == 'x') || (last == 'X'))
      {
         size_t start = text->length();
         while((start > 0) && (((*text)[start - 1] == 'x') || ((*text)[start - 1] == 'X')))
            start--;
         if ((start == 0) || ((*text)[start - 1] != '.'))
            break;
         text->erase(start - 1);
         found = true;
      }
      else if ((last == '.') && found)
      {
         text->pop_back();
      }
      else
      {
         break;
      }
   }
   return found;
}

/**
 * Read dot-separated numbers; returns false if text is anything else
 */
static bool ParseNumbers(const std::string& text, std::vector<uint32_t> *numbers)
{
   if (text.empty() || !IsDigit(text[0]) || !IsDigit(text.back()))
      return false;
   uint64_t value = 0;
   for(char ch : text)
   {
      if (ch == '.')
      {
         numbers->push_back(static_cast<uint32_t>(value));
         value = 0;
      }
      else if (IsDigit(ch))
      {
         value = value * 10 + (ch - '0');
         if (value > 999999999)
            return false;
      }
      else
      {
         return false;
      }
   }
   numbers->push_back(static_cast<uint32_t>(value));
   return text.find("..") == std::string::npos;
}

/**
 * Format dot-separated numbers
 */
static std::string FormatNumbers(const std::vector<uint32_t>& numbers)
{
   std::string text;
   for(size_t i = 0; i < numbers.size(); i++)
   {
      if (i > 0)
         text.push_back('.');
      char buffer[16];
      snprintf(buffer, 16, "%u", numbers[i]);
      text.append(buffer);
   }
   return text;
}

/**
 * Get first version of a release line and first version of the line after it. Release line is given as its
 * numbers without wildcard: "21.2" for Junos (versions 21.2R1 up to, but not including, 21.3R1), "10.11" for
 * dot-separated numbers (10.11 up to 10.12). Returns false if text is not a release line of given scheme.
 */
static bool GetReleaseLine(FirmwareVersionScheme scheme, const std::string& text, std::string *first, std::string *next)
{
   std::string line = Trim(text);
   if ((scheme == FirmwareVersionScheme::JUNOS) && EndsWith(line, "-EVO"))
      line.erase(line.length() - 4);

   std::vector<uint32_t> numbers;
   if (!ParseNumbers(line, &numbers))
      return false;

   std::vector<uint32_t> following(numbers);
   following.back()++;
   switch(scheme)
   {
      case FirmwareVersionScheme::JUNOS:
         // Release numbers within a year start from 1
         if (numbers.size() > 2)
            return false;
         if (numbers.size() == 1)
         {
            numbers.push_back(1);
            following.push_back(1);
         }
         *first = FormatNumbers(numbers) + "R1";
         *next = FormatNumbers(following) + "R1";
         return true;
      case FirmwareVersionScheme::INTDOT:
      case FirmwareVersionScheme::ROUTEROS:
         *first = FormatNumbers(numbers);
         *next = FormatNumbers(following);
         return true;
      case FirmwareVersionScheme::SEMVER:
         if (numbers.size() > 2)
            return false;
         while(numbers.size() < 3)
         {
            numbers.push_back(0);
            following.push_back(0);
         }
         *first = FormatNumbers(numbers);
         *next = FormatNumbers(following);
         return true;
      default:
         return false;
   }
}

/**
 * Find release line in descriptive text: a word that is dot-separated numbers with wildcard at the end
 * ("ArubaOS 10.4.x.x", "AOS-CX 10.11.xxxx")
 */
static bool FindReleaseLine(FirmwareVersionScheme scheme, const std::string& text, std::string *first, std::string *next)
{
   size_t start = 0;
   while(start < text.length())
   {
      size_t end = text.find(' ', start);
      if (end == std::string::npos)
         end = text.length();
      std::string word = text.substr(start, end - start);
      while(!word.empty() && ((word.back() == ':') || (word.back() == ',')))
         word.pop_back();
      if (StripWildcard(&word) && GetReleaseLine(scheme, word, first, next))
         return true;
      start = end + 1;
   }
   return false;
}

/**
 * Find version in descriptive text: first word with a dot in it that is a version ("Version 10.10.0000: ...").
 * A number without a dot is not taken, because it is as likely part of a product name ("iLO 5").
 */
static bool FindVersion(FirmwareVersionScheme scheme, const std::string& text, std::string *version)
{
   size_t start = 0;
   while(start < text.length())
   {
      size_t end = text.find(' ', start);
      if (end == std::string::npos)
         end = text.length();
      std::string word = text.substr(start, end - start);
      while(!word.empty() && ((word.back() == ':') || (word.back() == ',')))
         word.pop_back();
      if (!word.empty() && IsDigit(word[0]) && (word.find('.') != std::string::npos) && NormalizeSourceVersion(scheme, word, version))
         return true;
      start = end + 1;
   }
   return false;
}

/**
 * Get Junos release without service release and respin: 22.3R3 for 22.3R3-S1.2
 */
static std::string GetJunosBaseRelease(const std::string& version)
{
   size_t i = 0;
   while((i < version.length()) && !IsLetter(version[i]))
      i++;
   if (i < version.length())
      i++;
   while((i < version.length()) && IsDigit(version[i]))
      i++;
   return version.substr(0, i);
}

/**
 * Get first version of release line a Junos version belongs to: 22.3R1 for 22.3R3-S1
 */
static bool GetJunosLineStart(const std::string& version, std::string *first)
{
   size_t i = 0;
   while((i < version.length()) && !IsLetter(version[i]))
      i++;
   std::string next;
   return GetReleaseLine(FirmwareVersionScheme::JUNOS, version.substr(0, i), first, &next);
}

/**
 * Format problem description
 */
static bool Problem(std::string *problem, const char *reason, const std::string& text)
{
   *problem = reason;
   if (!text.empty())
   {
      problem->append(" \"");
      problem->append(text);
      problem->append("\"");
   }
   return false;
}

/**
 * Add range after checking that it is not empty because of bounds in wrong order, which is what comes out
 * of text that was taken for a version by mistake
 */
static bool AddCheckedRange(FirmwareVersionScheme scheme, const std::string& introduced, const std::string& bound, bool inclusive,
      IngestVersionSet *set, std::string *problem)
{
   if (!introduced.empty() && !bound.empty())
   {
      FirmwareVersionOrder order = CompareVersions(scheme, introduced, bound);
      if ((order == FirmwareVersionOrder::EQUAL) && !inclusive)
         return true;   // "From the first release of the line up to that release": nothing that was released
      if (order == FirmwareVersionOrder::GREATER)
         return Problem(problem, "version range is empty: lower bound", introduced + "\" is above upper bound \"" + bound);
   }
   if (inclusive)
      set->addRange(introduced, "", bound);
   else
      set->addRange(introduced, bound, "");
   return true;
}

/**
 * Add range given by its bounds as written by the source. Lower bound can be a placeholder (range starts from
 * the first version), a version, a release line, or text with one of the two in it. Upper bound can be empty
 * or "*" (no upper bound), "all" (all versions of release line given as lower bound), a version, a release line
 * with wildcard (all versions of that line), and for Junos a list of fixed releases, where every release after
 * the first one is the fix for versions of its own release ("22.3R2-S2, 22.3R3-S1": affected are versions before
 * 22.3R2-S2 and versions from 22.3R3 before 22.3R3-S1). Upper bounds that are excluded from the range are added
 * to the list of fixed versions.
 */
bool AddVersionRange(FirmwareVersionScheme scheme, const std::string& lower, const std::string& upper, bool upperInclusive,
      IngestVersionSet *set, std::vector<std::string> *fixedIn, std::string *problem)
{
   if (scheme == FirmwareVersionScheme::EXACT)
      return Problem(problem, "version range cannot be used: versions of the platform have no order", "");

   std::string upperText = Trim(upper);
   if (StartsWith(upperText, "<="))
   {
      upperInclusive = true;
      upperText = Trim(upperText.substr(2));
   }
   else if (StartsWith(upperText, "<"))
   {
      upperInclusive = false;
      upperText = Trim(upperText.substr(1));
   }

   std::string lowerText = Trim(lower);
   std::string introduced, lineNext;
   bool lowerKnown = true, lowerIsLine = false;
   if (!IsVersionPlaceholder(lowerText))
   {
      std::string line(lowerText);
      bool wildcard = StripWildcard(&line);
      if ((wildcard || (scheme == FirmwareVersionScheme::JUNOS)) && GetReleaseLine(scheme, line, &introduced, &lineNext))
      {
         lowerIsLine = true;
      }
      else if (!NormalizeSourceVersion(scheme, lowerText, &introduced))
      {
         // Descriptive text: release line in it, or a version
         lowerIsLine = FindReleaseLine(scheme, lowerText, &introduced, &lineNext);
         lowerKnown = lowerIsLine || FindVersion(scheme, lowerText, &introduced);
      }
   }

   std::string upperKeyword = ToLowerCase(upperText);
   bool allOfLine = (upperKeyword == "all") || (upperKeyword == "all versions");
   if (upperText.empty() || (upperText == "*") || allOfLine)
   {
      if (!lowerKnown)
         return Problem(problem, "cannot read version", lowerText);
      set->addRange(introduced, (allOfLine && lowerIsLine) ? lineNext : std::string(), "");
      return true;
   }

   // Upper bounds are read before anything is added, so that a statement is either taken whole or left out
   std::vector<std::string> bounds;
   bool firstIsLine = false;
   size_t start = 0;
   while(start <= upperText.length())
   {
      size_t end = (scheme == FirmwareVersionScheme::JUNOS) ? upperText.find(',', start) : std::string::npos;
      if (end == std::string::npos)
         end = upperText.length();
      std::string part = Trim(upperText.substr(start, end - start));
      start = end + 1;
      if (part.empty())
         continue;

      std::string bound, line(part), lineFirst;
      if (StripWildcard(&line))
      {
         if (!bounds.empty() || !GetReleaseLine(scheme, line, &lineFirst, &bound))
            return Problem(problem, "cannot read version", part);
         firstIsLine = true;
      }
      else if ((scheme == FirmwareVersionScheme::JUNOS) && bounds.empty() && GetReleaseLine(scheme, line, &lineFirst, &bound))
      {
         // Release line without wildcard: up to the line when bound is excluded, all of the line when it is included
         if (!upperInclusive)
            bound = lineFirst;
         firstIsLine = true;
      }
      else if (!NormalizeSourceVersion(scheme, part, &bound))
      {
         return Problem(problem, "cannot read version", part);
      }
      bounds.push_back(bound);
   }
   if (bounds.empty())
      return Problem(problem, "cannot read version", upperText);

   if (!lowerKnown)
   {
      // Juniper gives ranges by release line, so line of the fixed release stands in for a lower bound that cannot be read
      if ((scheme != FirmwareVersionScheme::JUNOS) || !GetJunosLineStart(bounds[0], &introduced))
         return Problem(problem, "cannot read version", lowerText);
   }

   // All versions of a release line: first version of the next line is the bound, whatever the kind of bound was
   bool inclusive = upperInclusive && !firstIsLine;
   IngestVersionSet ranges;
   if (!AddCheckedRange(scheme, introduced, bounds[0], inclusive, &ranges, problem))
      return false;
   for(size_t i = 1; i < bounds.size(); i++)
   {
      std::string base = GetJunosBaseRelease(bounds[i]);
      if (base != bounds[i])
      {
         if (!AddCheckedRange(scheme, base, bounds[i], upperInclusive, &ranges, problem))
            return false;
      }
   }

   for(const IngestRange& r : ranges.ranges)
      set->addRange(r.introduced, r.fixed, r.lastAffected);
   if (!upperInclusive && (fixedIn != nullptr))
   {
      for(size_t i = firstIsLine ? 1 : 0; i < bounds.size(); i++)
         AddUnique(fixedIn, bounds[i]);
   }
   return true;
}

/**
 * Forms of text around a version that say which versions are meant (lowercase): all versions up to it,
 * all versions from it, all versions before it
 */
static const char *s_upToForms[] = { " and below", " or below", " and earlier", " or earlier", " and prior", " and older", " and lower", " and before", nullptr };
static const char *s_fromForms[] = { " and later", " or later", " and above", " or above", " and newer", " and higher", nullptr };
static const char *s_beforeForms[] = { "<=", "<", "prior to ", "before ", "earlier than ", "less than ", nullptr };

/**
 * Remove name of the product from text that has it next to the version ("Prior to iLO 4 version 2.80",
 * "iLO 5 v2.98", "Integrated Lights-Out 6 (iLO 6)"). Result is the version (with "v" in front of it removed)
 * with form words in front of it and after it kept ("Prior to 2.80", "2.98"), or empty string if text has no
 * version. Version is a word with a dot in it that starts with a digit. Returns false if text has more than
 * one version: what it says about them cannot be told from the words around them.
 */
bool RemoveProductName(FirmwareVersionScheme scheme, const std::string& text, std::string *expression)
{
   std::string value = Trim(text);
   std::string version;
   size_t start = 0;
   while(start < value.length())
   {
      size_t end = value.find(' ', start);
      if (end == std::string::npos)
         end = value.length();
      std::string word = value.substr(start, end - start);
      start = end + 1;

      while(!word.empty() && ((word.front() == '(') || (word.front() == '[')))
         word.erase(0, 1);
      while(!word.empty() && ((word.back() == ',') || (word.back() == ';') || (word.back() == ':') || (word.back() == ')') || (word.back() == ']') || (word.back() == '.')))
         word.pop_back();
      if ((word.length() > 1) && ((word[0] == 'v') || (word[0] == 'V')) && IsDigit(word[1]))
         word.erase(0, 1);

      std::string normalized;
      if (word.empty() || !IsDigit(word[0]) || (word.find('.') == std::string::npos) || !NormalizeSourceVersion(scheme, word, &normalized))
         continue;
      if (!version.empty())
         return false;
      version = word;
   }

   expression->clear();
   if (version.empty())
      return true;

   std::string keywords = ToLowerCase(value);
   for(int i = 0; s_beforeForms[i] != nullptr; i++)
   {
      if (StartsWith(keywords, s_beforeForms[i]))
      {
         expression->append(value, 0, strlen(s_beforeForms[i]));
         break;
      }
   }
   expression->append(version);
   for(int i = 0; s_upToForms[i] != nullptr; i++)
   {
      if (EndsWith(keywords, s_upToForms[i]))
         expression->append(value, value.length() - strlen(s_upToForms[i]), std::string::npos);
   }
   for(int i = 0; s_fromForms[i] != nullptr; i++)
   {
      if (EndsWith(keywords, s_fromForms[i]))
         expression->append(value, value.length() - strlen(s_fromForms[i]), std::string::npos);
   }
   return true;
}

/**
 * Add what a source wrote in place of a single version: a placeholder (all versions), a version, a release
 * line ("22.3" for Junos, with wildcard for other schemes), or one of the forms of text vendors use:
 *    <label with release line>: <version> and below        (also "and earlier", "and prior", "or earlier", ...)
 *    <label with release line>: all versions
 *    <version> and later                                   (also "and above", "or later", ...)
 *    prior to <version>                                    (also "before", "earlier than", "<")
 *    <= <version>
 */
bool AddVersionExpression(FirmwareVersionScheme scheme, const std::string& text, IngestVersionSet *set, std::string *problem)
{
   std::string value = Trim(text);
   while(!value.empty() && (value.back() == '.'))
      value.pop_back();

   bool ordered = (scheme != FirmwareVersionScheme::EXACT);
   if (IsVersionPlaceholder(value))
   {
      if (!ordered)
         return Problem(problem, "source names no versions, and \"all versions\" cannot be written for a platform with versions that have no order", "");
      set->addRange("", "", "");
      return true;
   }

   // Label in front of a colon names the release line the statement is about
   std::string body(value), lineFirst, lineNext;
   bool hasLine = false;
   size_t colon = value.find(':');
   if (colon != std::string::npos)
   {
      hasLine = FindReleaseLine(scheme, value.substr(0, colon), &lineFirst, &lineNext);
      if (hasLine)
         body = Trim(value.substr(colon + 1));
   }

   std::string keywords = ToLowerCase(body);
   if (ordered)
   {
      if ((keywords == "all") || (keywords.find("all versions") != std::string::npos))
      {
         set->addRange(hasLine ? lineFirst : std::string(), hasLine ? lineNext : std::string(), "");
         return true;
      }

      for(int i = 0; s_upToForms[i] != nullptr; i++)
      {
         if (EndsWith(keywords, s_upToForms[i]))
         {
            std::string version;
            if (!NormalizeSourceVersion(scheme, body.substr(0, body.length() - strlen(s_upToForms[i])), &version))
               return Problem(problem, "cannot read version", body);
            return AddCheckedRange(scheme, hasLine ? lineFirst : std::string(), version, true, set, problem);
         }
      }

      for(int i = 0; s_fromForms[i] != nullptr; i++)
      {
         if (EndsWith(keywords, s_fromForms[i]))
         {
            std::string version;
            if (!NormalizeSourceVersion(scheme, body.substr(0, body.length() - strlen(s_fromForms[i])), &version))
               return Problem(problem, "cannot read version", body);
            set->addRange(version, hasLine ? lineNext : std::string(), "");
            return true;
         }
      }

      for(int i = 0; s_beforeForms[i] != nullptr; i++)
      {
         if (StartsWith(keywords, s_beforeForms[i]))
         {
            std::string version;
            if (!NormalizeSourceVersion(scheme, body.substr(strlen(s_beforeForms[i])), &version))
               return Problem(problem, "cannot read version", body);
            return AddCheckedRange(scheme, hasLine ? lineFirst : std::string(), version, i == 0, set, problem);
         }
      }

      // Release line in place of a version means all versions of that line
      std::string line(body), first, next;
      bool wildcard = StripWildcard(&line);
      if ((wildcard || (scheme == FirmwareVersionScheme::JUNOS)) && GetReleaseLine(scheme, line, &first, &next))
      {
         set->addRange(first, next, "");
         return true;
      }
   }

   std::string version;
   if (!NormalizeSourceVersion(scheme, body, &version))
      return Problem(problem, "cannot read version", value);
   set->addVersion(version);
   return true;
}

/**
 * Add version range of CSAF document: version range specifier ("vers:<scheme>/<constraint>|<constraint>...")
 * or, as vendors also write it, plain text. Constraints are versions with optional comparison operator; a lower
 * bound makes a range with the upper bound that follows it. Versioning scheme named in the specifier is not
 * looked at: versions are read by the scheme of the platform.
 */
bool AddVersConstraints(FirmwareVersionScheme scheme, const std::string& text, IngestVersionSet *set, std::vector<std::string> *fixedIn, std::string *problem)
{
   std::string value = Trim(text);
   size_t slash = value.find('/');
   if (!StartsWith(ToLowerCase(value), "vers:") || (slash == std::string::npos))
      return AddVersionExpression(scheme, value, set, problem);

   IngestVersionSet result;
   std::vector<std::string> fixed;
   std::string lower;
   bool hasLower = false;
   size_t start = slash + 1;
   while(start <= value.length())
   {
      size_t end = value.find('|', start);
      if (end == std::string::npos)
         end = value.length();
      std::string constraint = Trim(value.substr(start, end - start));
      start = end + 1;
      if (constraint.empty())
         continue;

      if (StartsWith(constraint, ">"))
      {
         // Range that starts after a version is taken as starting from it: there is no way to say "the version after"
         if (hasLower)
            result.addRange(lower, "", "");
         if (!NormalizeSourceVersion(scheme, constraint.substr(StartsWith(constraint, ">=") ? 2 : 1), &lower))
            return Problem(problem, "cannot read version", constraint);
         hasLower = true;
      }
      else if (StartsWith(constraint, "<"))
      {
         if (!AddVersionRange(scheme, hasLower ? lower : std::string("0"), constraint, false, &result, &fixed, problem))
            return false;
         hasLower = false;
      }
      else if (StartsWith(constraint, "!="))
      {
         continue;
      }
      else
      {
         if (!AddVersionExpression(scheme, StartsWith(constraint, "=") ? constraint.substr(1) : constraint, &result, problem))
            return false;
      }
   }
   if (hasLower)
   {
      if (scheme == FirmwareVersionScheme::EXACT)
         return Problem(problem, "version range cannot be used: versions of the platform have no order", "");
      result.addRange(lower, "", "");
   }
   if (result.isEmpty())
      return Problem(problem, "cannot read version range", value);

   for(const std::string& v : result.versions)
      set->addVersion(v);
   for(const IngestRange& r : result.ranges)
      set->addRange(r.introduced, r.fixed, r.lastAffected);
   if (fixedIn != nullptr)
   {
      for(const std::string& v : fixed)
         AddUnique(fixedIn, v);
   }
   return true;
}
