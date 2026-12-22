/* 
** NetXMS - Network Management System
** NetXMS Scripting Language Interpreter
** Copyright (C) 2003-2025 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: compiler.cpp
**
**/

#include "libnxsl.h"
#include "parser.tab.hpp"

/**
 * Externals
 */
int yyparse(yyscan_t scanner, NXSL_Lexer*, NXSL_Compiler*, NXSL_ProgramBuilder*);
void yyset_extra(NXSL_Lexer *, yyscan_t);
int yylex_init(yyscan_t *);
int yylex_destroy(yyscan_t);
int yylex(YYSTYPE *yylval_param, yyscan_t yyscanner);

/**
 * Constructor
 */
NXSL_Compiler::NXSL_Compiler() : m_addrStack(16, 16), m_breakStack(16, 16, Ownership::True), m_breakTryDepth(16, 16), m_savedTemporaryStackItems(0, 16)
{
   m_errorLineNumber = 0;
   m_warnings = nullptr;
   m_lexer = nullptr;
   m_idOpCode = 0;
   m_temporaryStackItems = 0;
   m_tryDepth = 0;
}

/**
 * Destructor
 */
NXSL_Compiler::~NXSL_Compiler()
{
   delete m_lexer;
}

/**
 * Error handler
 */
void NXSL_Compiler::error(const char *message)
{
   if (m_errorText.isEmpty())
   {
      m_errorLineNumber = m_lexer->getCurrLine();
      m_errorText.append(_T("Error in line "));
      m_errorText.append(m_errorLineNumber);
      m_errorText.append(_T(": "));
#ifdef UNICODE
      m_errorText.appendMBString(message);
#else
      m_errorText.append(message);
#endif
   }
}

/**
 * Add compilation warning
 */
void NXSL_Compiler::warning(const TCHAR *format, ...)
{
   TCHAR text[4096];
   va_list(args);
   va_start(args, format);
   _vsntprintf(text, 4096, format, args);
   va_end(args);
   m_warnings->add(new NXSL_CompilationWarning(m_lexer->getCurrLine(), text));
}

/**
 * Compile source code
 */
NXSL_Program *NXSL_Compiler::compile(const char *sourceCode, NXSL_Environment *env, ObjectArray<NXSL_CompilationWarning> *warnings)
{
   m_warnings = warnings;
   m_lexer = new NXSL_Lexer(this, sourceCode);

	yyscan_t scanner;
	yylex_init(&scanner);
	yyset_extra(m_lexer, scanner);

	NXSL_Program *code = nullptr;
   NXSL_ProgramBuilder builder(env);
   if (yyparse(scanner, m_lexer, this, &builder) == 0)
   {
      builder.assignVariableSlots();
      builder.resolveFunctions();
		builder.optimize();
		code = new NXSL_Program(&builder);
   }
	yylex_destroy(scanner);
   return code;
}

/**
 * Append token head (non-meaningful symbols before token, like spaces) to the output buffer
 */
static inline void AppendTokenHead(std::string *output, size_t lastPos, const char *sourceCode, const char *stopText)
{
   const char *s = &sourceCode[lastPos];
   size_t tlen = strlen(stopText);
   size_t len = 0;
   while(strncmp(s++, stopText, tlen))
      len++;
   output->append(&sourceCode[lastPos], len);
}

/**
 * Append token tail (non-meaningful symbols after token, like spaces) to the output buffer
 */
static inline void AppendTokenTail(std::string *output, NXSL_Lexer *lexer, size_t lastPos, const char *sourceCode, char stopChar)
{
   for(size_t i = lexer->getSourcePos() - 1; i >= lastPos; i--)
   {
      if (sourceCode[i] == stopChar)
      {
         output->append(&sourceCode[i + 1], lexer->getSourcePos() - i - 1);
         break;
      }
   }
}

/**
 * Check if string ends in specific caracter
 */
inline bool EndsWith(const std::string &str, const char *c)
{
   if (str.empty())
      return false;
   return !str.compare(str.size() - 1, 1, c, 1);
}

/**
 * Convert source code to version 5
 */
std::string NXSL_Compiler::convertToV5(const char *sourceCode)
{
   ObjectArray<NXSL_CompilationWarning> warnings(0, 16, Ownership::True);
   m_warnings = &warnings;
   m_lexer = new NXSL_Lexer(this, sourceCode);
   m_lexer->setConverterMode(true);

   yyscan_t scanner;
   yylex_init(&scanner);
   yyset_extra(m_lexer, scanner);

   std::string output;
   YYSTYPE lp;
   int token;
   size_t lastPos = 0;
   while ((token = yylex(&lp, scanner)) != 0)
   {
      switch(token)
      {
         case '.':
            if (EndsWith(output, ".")) // "." may have been read already as lookahead
            {
               output.resize(output.size() - 1);
               output.append("..");
               if (*m_lexer->getSourceArPos(lastPos) != '.')
                  output.append(m_lexer->getSourceArPos(lastPos), m_lexer->getSourcePos() - lastPos);
            }
            else
            {
               AppendTokenHead(&output, lastPos, m_lexer->getSource(), ".");
               output.append("..");
               AppendTokenTail(&output, m_lexer, lastPos, m_lexer->getSource(), '.');
            }
            break;
         case T_ARROW_REF:
            if (EndsWith(output, "-")) // "-" from "->" may have been read already as lookahead
               output.resize(output.size() - 1);
            else
               AppendTokenHead(&output, lastPos, m_lexer->getSource(), "-");
            output.append(".");
            AppendTokenTail(&output, m_lexer, lastPos, m_lexer->getSource(), '>');
            break;
         case T_SUB:
            AppendTokenHead(&output, lastPos, m_lexer->getSource(), "sub");
            output.append("function");
            AppendTokenTail(&output, m_lexer, lastPos, m_lexer->getSource(), 'b');
            break;
         case T_USE:
            AppendTokenHead(&output, lastPos, m_lexer->getSource(), "use");
            output.append("import");
            AppendTokenTail(&output, m_lexer, lastPos, m_lexer->getSource(), 'e');
            break;
         case T_V4_ASSIGN_CONCAT:
            if (EndsWith(output, ".")) // "." from ".=" may have been read already as lookahead
               output.resize(output.size() - 1);
            else
               AppendTokenHead(&output, lastPos, m_lexer->getSource(), ".=");
            output.append("..=");
            AppendTokenTail(&output, m_lexer, lastPos, m_lexer->getSource(), '=');
            break;
         case T_STRING:
         case T_FSTRING:
         case T_FSTRING_END:
            output.append(m_lexer->getSourceArPos(lastPos), m_lexer->getSourcePos() - lastPos);
            MemFree(lp.valStr);
            break;
         default:
            output.append(m_lexer->getSourceArPos(lastPos), m_lexer->getSourcePos() - lastPos);
            break;
      }
      lastPos = m_lexer->getSourcePos();
   }
   output.append(m_lexer->getSourceArPos(lastPos));

   yylex_destroy(scanner);
   return output;
}

/**
 * yyerror() for parser
 */
void yyerror(yyscan_t scanner, NXSL_Lexer *lexer, NXSL_Compiler *compiler, NXSL_ProgramBuilder *builder, const char *text)
{
   compiler->error(text);
}

/**
 * Pop loop start address. Returns INVALID_ADDRESS if not within loop.
 */
uint32_t NXSL_Compiler::popAddr()
{
   int index = m_addrStack.size() - 1;
   if (index < 0)
      return INVALID_ADDRESS;
   uint32_t addr = m_addrStack.get(index)->addr;
   m_addrStack.remove(index);
   return addr;
}

/**
 * Peek loop start address. Returns INVALID_ADDRESS if not within loop.
 */
uint32_t NXSL_Compiler::peekAddr()
{
   int index = m_addrStack.size() - 1;
   return (index >= 0) ? m_addrStack.get(index)->addr : INVALID_ADDRESS;
}

/**
 * Begin calculation block of "with" statement. Block is executed as a function, so temporary stack items of
 * the code around it do not belong to the block.
 */
void NXSL_Compiler::beginCalculationBlock()
{
   m_savedTemporaryStackItems.add(m_temporaryStackItems);
   m_temporaryStackItems = 0;
}

/**
 * End calculation block of "with" statement
 */
void NXSL_Compiler::endCalculationBlock()
{
   int index = m_savedTemporaryStackItems.size() - 1;
   m_temporaryStackItems = m_savedTemporaryStackItems.get(index);
   m_savedTemporaryStackItems.remove(index);
}

/**
 * Add "break" statement address
 */
void NXSL_Compiler::addBreakAddr(uint32_t addr)
{
   IntegerArray<uint32_t> *breakList = m_breakStack.last();
   if (breakList != nullptr)
   {
      breakList->add(addr);
   }
}

/**
 * Resolve all break statements at current level
 */
void NXSL_Compiler::closeBreakLevel(NXSL_ProgramBuilder *pScript)
{
   int index = m_breakStack.size() - 1;
   if (index < 0)
      return;

   IntegerArray<uint32_t> *breakList = m_breakStack.get(index);
   for(int i = 0; i < breakList->size(); i++)
      pScript->createJumpAt(breakList->get(i), pScript->getCodeSize());
   m_breakStack.remove(index);
   m_breakTryDepth.remove(index);
}


