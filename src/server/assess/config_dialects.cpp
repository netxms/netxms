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
** File: config_dialects.cpp
**
**/

#include "evaluator.h"

/**
 * Check for whitespace character within a line
 */
static inline bool IsBlank(wchar_t ch)
{
   return (ch == L' ') || (ch == L'\t') || (ch == L'\r');
}

/**
 * Reader of physical lines of configuration text. Returned line has no leading and trailing whitespace.
 */
class LineReader
{
private:
   const wchar_t *m_next;

public:
   LineReader(const wchar_t *text) { m_next = text; }

   /**
    * Get next line. Returns false at the end of text.
    */
   bool next(const wchar_t **start, size_t *length, int *indent)
   {
      if (*m_next == 0)
         return false;

      const wchar_t *p = m_next;
      const wchar_t *eol = wcschr(p, L'\n');
      const wchar_t *end = (eol != nullptr) ? eol : p + wcslen(p);
      m_next = (eol != nullptr) ? eol + 1 : end;

      const wchar_t *s = p;
      while((s < end) && IsBlank(*s))
         s++;
      while((end > s) && IsBlank(*(end - 1)))
         end--;
      *start = s;
      *length = end - s;
      *indent = static_cast<int>(s - p);
      return true;
   }
};

/**
 * Dialect "flat": every non-empty line is top level
 */
static void ParseFlat(const wchar_t *text, ParsedConfig *config)
{
   LineReader reader(text);
   const wchar_t *line;
   size_t length;
   int indent;
   while(reader.next(&line, &length, &indent))
   {
      if (length > 0)
         config->add(line, length, -1);
   }
}

/**
 * Dialect "indent": a line opens a block for every following line with greater indentation.
 * Comment lines (starting with ! or #) are dropped.
 */
static void ParseIndent(const wchar_t *text, ParsedConfig *config)
{
   struct Level
   {
      int indent;
      int line;
   };
   StructArray<Level> stack(0, 16);

   LineReader reader(text);
   const wchar_t *line;
   size_t length;
   int indent;
   while(reader.next(&line, &length, &indent))
   {
      if ((length == 0) || (*line == L'!') || (*line == L'#'))
         continue;

      while((stack.size() > 0) && (stack.get(stack.size() - 1)->indent >= indent))
         stack.remove(stack.size() - 1);

      Level level;
      level.indent = indent;
      level.line = config->add(line, length, (stack.size() > 0) ? stack.get(stack.size() - 1)->line : -1);
      stack.add(level);
   }
}

/**
 * Dialect "routeros": "/path" header lines open blocks, following command lines belong to them.
 * Lines ending with backslash are joined with next line; comment lines (starting with #) are dropped.
 */
static void ParseRouterOS(const wchar_t *text, ParsedConfig *config)
{
   LineReader reader(text);
   const wchar_t *line;
   size_t length;
   int indent;
   int header = -1;
   StringBuffer joined;
   bool continuation = false;
   while(reader.next(&line, &length, &indent))
   {
      if (!continuation)
      {
         if ((length == 0) || (*line == L'#'))
            continue;
         joined.clear();
      }

      continuation = (length > 0) && (line[length - 1] == L'\\');
      joined.append(line, continuation ? length - 1 : length);
      if (continuation)
         continue;

      if (joined.isEmpty())
         continue;
      if (joined.charAt(0) == L'/')
         header = config->add(joined, joined.length(), -1);
      else
         config->add(joined, joined.length(), header);
   }
   if (continuation && !joined.isEmpty())
      config->add(joined, joined.length(), (joined.charAt(0) == L'/') ? -1 : header);
}

/**
 * Check if character range starts with given keyword followed by whitespace
 */
static inline bool StartsWithKeyword(const wchar_t *line, size_t length, const wchar_t *keyword)
{
   size_t klen = wcslen(keyword);
   return (length > klen) && !wcsncmp(line, keyword, klen) && IsBlank(line[klen]);
}

/**
 * Check if "set" line is within deactivated path (path is statement text after "deactivate" keyword)
 */
static bool IsDeactivated(const wchar_t *statement, const StringList& deactivated)
{
   for(int i = 0; i < deactivated.size(); i++)
   {
      const wchar_t *path = deactivated.get(i);
      size_t len = wcslen(path);
      if (!wcsncmp(statement, path, len) && ((statement[len] == 0) || (statement[len] == L' ')))
         return true;
   }
   return false;
}

/**
 * Junos configuration in "set" form: used as is, with deactivated statements removed
 */
static void ParseJunosSetForm(const wchar_t *text, ParsedConfig *config)
{
   StringList deactivated;
   const wchar_t *line;
   size_t length;
   int indent;

   LineReader scanner(text);
   while(scanner.next(&line, &length, &indent))
   {
      if (StartsWithKeyword(line, length, L"deactivate"))
      {
         const wchar_t *path = line + 10;
         while(IsBlank(*path))
            path++;
         deactivated.add(String(path, length - (path - line)));
      }
   }

   LineReader reader(text);
   while(reader.next(&line, &length, &indent))
   {
      if (!StartsWithKeyword(line, length, L"set"))
         continue;
      const wchar_t *statement = line + 3;
      while(IsBlank(*statement))
         statement++;
      String s(statement, length - (statement - line));
      if (!IsDeactivated(s, deactivated))
         config->add(line, length, -1);
   }
}

/**
 * Converter of Junos brace-form configuration to "set" lines
 */
class JunosConverter
{
private:
   const wchar_t *m_curr;
   ParsedConfig *m_config;
   StringList m_path;               // Tokens of enclosing blocks
   IntegerArray<int32_t> m_levels;  // Number of path tokens before each enclosing block
   IntegerArray<int32_t> m_emitted; // Number of lines emitted when each enclosing block was opened
   StringList m_statement;          // Tokens of statement being read
   int m_skipDepth;                 // Nesting depth within inactive block, 0 if not skipping
   bool m_inactive;                 // Statement being read is marked as inactive

   bool nextToken(StringBuffer *token);
   void emit(const StringList& tokens);
   void endStatement();
   void openBlock();
   void closeBlock();

public:
   JunosConverter(const wchar_t *text, ParsedConfig *config) : m_levels(0, 16), m_emitted(0, 16)
   {
      m_curr = text;
      m_config = config;
      m_skipDepth = 0;
      m_inactive = false;
   }

   void run();
};

/**
 * Read next token: structural character ({, }, ;, [ or ]), quoted string (with quotes) or word.
 * Comments (from # to end of line and between slash-asterisk pairs) are skipped.
 */
bool JunosConverter::nextToken(StringBuffer *token)
{
   while(true)
   {
      while(IsBlank(*m_curr) || (*m_curr == L'\n'))
         m_curr++;
      if (*m_curr == L'#')
      {
         while((*m_curr != 0) && (*m_curr != L'\n'))
            m_curr++;
      }
      else if ((*m_curr == L'/') && (*(m_curr + 1) == L'*'))
      {
         const wchar_t *end = wcsstr(m_curr + 2, L"*/");
         m_curr = (end != nullptr) ? end + 2 : m_curr + wcslen(m_curr);
      }
      else
      {
         break;
      }
   }
   if (*m_curr == 0)
      return false;

   token->clear();
   if (wcschr(L"{};[]", *m_curr) != nullptr)
   {
      token->append(*m_curr++);
      return true;
   }

   if (*m_curr == L'"')
   {
      const wchar_t *start = m_curr++;
      while((*m_curr != 0) && (*m_curr != L'"'))
      {
         if ((*m_curr == L'\\') && (*(m_curr + 1) != 0))
            m_curr++;
         m_curr++;
      }
      if (*m_curr == L'"')
         m_curr++;
      token->append(start, m_curr - start);
      return true;
   }

   const wchar_t *start = m_curr;
   while((*m_curr != 0) && !IsBlank(*m_curr) && (*m_curr != L'\n') && (wcschr(L"{};[]\"", *m_curr) == nullptr))
      m_curr++;
   token->append(start, m_curr - start);
   return true;
}

/**
 * Emit "set" line for current path followed by given tokens
 */
void JunosConverter::emit(const StringList& tokens)
{
   StringBuffer line(L"set");
   for(int i = 0; i < m_path.size(); i++)
   {
      line.append(L' ');
      line.append(m_path.get(i));
   }
   for(int i = 0; i < tokens.size(); i++)
   {
      line.append(L' ');
      line.append(tokens.get(i));
   }
   m_config->add(line, line.length(), -1);
}

/**
 * End of statement (;). List in square brackets gives one line per element.
 */
void JunosConverter::endStatement()
{
   if ((m_skipDepth == 0) && !m_inactive && (m_statement.size() > 0))
   {
      int open = m_statement.indexOf(L"[");
      if (open == -1)
      {
         emit(m_statement);
      }
      else
      {
         StringList tokens;
         for(int i = 0; i < open; i++)
            tokens.add(m_statement.get(i));
         for(int i = open + 1; (i < m_statement.size()) && (wcscmp(m_statement.get(i), L"]") != 0); i++)
         {
            tokens.add(m_statement.get(i));
            emit(tokens);
            tokens.remove(tokens.size() - 1);
         }
      }
   }
   m_statement.clear();
   m_inactive = false;
}

/**
 * Start of block ({)
 */
void JunosConverter::openBlock()
{
   if ((m_skipDepth > 0) || m_inactive)
   {
      m_skipDepth++;
   }
   else
   {
      m_levels.add(m_path.size());
      m_emitted.add(m_config->size());
      m_path.addAll(&m_statement);
   }
   m_statement.clear();
   m_inactive = false;
}

/**
 * End of block (}). Block without statements gives line for the block itself.
 */
void JunosConverter::closeBlock()
{
   m_statement.clear();
   m_inactive = false;
   if (m_skipDepth > 0)
   {
      m_skipDepth--;
      return;
   }
   if (m_levels.size() == 0)
      return;

   int level = m_levels.size() - 1;
   if (m_emitted.get(level) == m_config->size())
      emit(m_statement);
   while(m_path.size() > m_levels.get(level))
      m_path.remove(m_path.size() - 1);
   m_levels.remove(level);
   m_emitted.remove(level);
}

/**
 * Run conversion
 */
void JunosConverter::run()
{
   StringBuffer token;
   while(nextToken(&token))
   {
      if (token.equals(L";"))
      {
         endStatement();
      }
      else if (token.equals(L"{"))
      {
         openBlock();
      }
      else if (token.equals(L"}"))
      {
         closeBlock();
      }
      else if (m_statement.isEmpty() && token.equals(L"inactive:"))
      {
         m_inactive = true;
      }
      else if (m_statement.isEmpty() && (token.equals(L"protect:") || token.equals(L"replace:")))
      {
         // Markers that do not change effective configuration
      }
      else
      {
         m_statement.add(token);
      }
   }
}

/**
 * Dialect "junos": configuration stored in "set" form is used as is, brace form is converted to "set" lines.
 * Statements and blocks marked as inactive are removed. There are no blocks: every line is top level.
 */
static void ParseJunos(const wchar_t *text, ParsedConfig *config)
{
   // Form is determined by first line that is not empty and is not a comment
   LineReader reader(text);
   const wchar_t *line;
   size_t length;
   int indent;
   while(reader.next(&line, &length, &indent))
   {
      if ((length == 0) || (*line == L'#'))
         continue;
      if (StartsWithKeyword(line, length, L"set") || StartsWithKeyword(line, length, L"deactivate"))
      {
         ParseJunosSetForm(text, config);
         return;
      }
      break;
   }

   JunosConverter converter(text, config);
   converter.run();
}

/**
 * Add line to parsed configuration. Returns index of new line.
 */
int ParsedConfig::add(const wchar_t *text, size_t length, int parent)
{
   m_lines.add(String(text, length));
   m_parents.add(parent);
   return m_lines.size() - 1;
}

/**
 * Parse device configuration text into lines and blocks according to dialect
 */
void ParseDeviceConfiguration(ConfigDialect dialect, const wchar_t *text, ParsedConfig *config)
{
   switch(dialect)
   {
      case ConfigDialect::INDENT:
         ParseIndent(text, config);
         break;
      case ConfigDialect::JUNOS:
         ParseJunos(text, config);
         break;
      case ConfigDialect::ROUTEROS:
         ParseRouterOS(text, config);
         break;
      case ConfigDialect::FLAT:
         ParseFlat(text, config);
         break;
      default:
         break;
   }
}
