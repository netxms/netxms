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
** File: logparser.cpp
**
** Unit tests for creation of log parser rules from XML definition.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <nxlpapi.h>
#include <testtools.h>

/**
 * First rule sets repeat options and agent action arguments, second has neither <match> nor action arguments,
 * third has its own action arguments
 */
static const char *s_parserDefinition =
   "<parser processAll=\"true\">\n"
   "   <rules>\n"
   "      <rule>\n"
   "         <match repeatCount=\"5\" repeatInterval=\"60\" reset=\"false\">^test</match>\n"
   "         <event>1</event>\n"
   "         <agentAction action=\"action1\">a b</agentAction>\n"
   "      </rule>\n"
   "      <rule>\n"
   "         <event>2</event>\n"
   "         <agentAction action=\"action2\"></agentAction>\n"
   "      </rule>\n"
   "      <rule>\n"
   "         <match>^test</match>\n"
   "         <event>3</event>\n"
   "         <agentAction action=\"action3\">c</agentAction>\n"
   "      </rule>\n"
   "   </rules>\n"
   "</parser>\n";

/**
 * Settings of one rule should not be inherited by rules that follow it
 */
void TestLogParserRuleIsolation()
{
   StartTest(L"Log parser - rule settings not inherited from previous rule");

   wchar_t errorText[256] = L"";
   ObjectArray<LogParser> *parsers = LogParser::createFromXml(s_parserDefinition, -1, errorText, 256);
   AssertNotNullEx(parsers, errorText);
   AssertEquals(parsers->size(), 1);
   LogParser *parser = parsers->get(0);

   int eventCount[4] = { 0, 0, 0, 0 };
   parser->setCallback(
      [&eventCount] (const LogParserCallbackData& data) -> void
      {
         AssertTrue((data.eventCode >= 1) && (data.eventCode <= 3));
         eventCount[data.eventCode]++;
      });

   StringList actions;
   parser->setActionCallback(
      [&actions] (const wchar_t *action, const StringList& args, void *userData) -> void
      {
         StringBuffer sb(action);
         for(int i = 0; i < args.size(); i++)
         {
            sb.append(L"/");
            sb.append(args.get(i));
         }
         actions.add(sb);
      });

   // Rule 1 needs 5 matches, rules 2 and 3 should react to the first one
   AssertTrue(parser->matchLine(L"test line", L"test.log"));
   AssertEquals(eventCount[1], 0);
   AssertEquals(eventCount[2], 1);
   AssertEquals(eventCount[3], 1);
   AssertEquals(actions.size(), 2);
   AssertEquals(actions.get(0), L"action2");
   AssertEquals(actions.get(1), L"action3/c");

   for(int i = 0; i < 4; i++)
      parser->matchLine(L"test line", L"test.log");
   AssertEquals(eventCount[1], 1);
   AssertEquals(eventCount[2], 5);
   AssertEquals(eventCount[3], 5);
   AssertEquals(actions.size(), 11);
   AssertEquals(actions.get(8), L"action1/a/b");

   delete parser;
   delete parsers;

   EndTest();
}
