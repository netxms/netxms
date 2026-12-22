/* 
** NetXMS - Network Management System
** NetXMS Scripting Language Interpreter
** Copyright (C) 2003-2024 Victor Kirhenshtein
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
** File: program.cpp
**
**/

#include "libnxsl.h"
#include <netxms-regex.h>
#include <map>
#include <string>

/**
 * Constants
 */
#define MAX_ERROR_NUMBER         31
#define CONTROL_STACK_LIMIT      32768

/**
 * Command mnemonics
 */
static const char *s_nxslCommandMnemonic[] =
{
   "NOP", "RET", "JMP", "CALL", "CALL",
   "PUSH", "PUSH", "EXIT", "POP", "SET",
   "ADD", "SUB", "MUL", "DIV", "REM",
   "EQ", "NE", "LT", "LE", "GT", "GE",
   "BITAND", "BITOR", "BITXOR",
   "AND", "OR", "LSHIFT", "RSHIFT",
   "NRET", "JZ", "IDIV", "CONCAT",
   "BIND", "INC", "DEC", "NEG", "NOT",
   "BITNOT", "CAST", "AGET", "INCP", "DECP",
   "JNZ", "LIKE", "ILIKE", "MATCH",
   "IMATCH", "CASE", "ARRAY", "EGET",
	"ESET", "ASET", "NAME", "FOREACH", "NEXT",
	"GLOBAL", "GARRAY", "JZP", "JNZP", "APPEND",
	"AGETS", "CALL", "CASE", "EINC", "EDEC",
   "EINCP", "EDECP", "ABORT", "CATCH", "PUSH",
   "SETHM", "NEWARR", "NEWHM", "CPOP",
   "SREAD", "SWRITE", "SELECT", "PUSHCP",
   "SINC", "SINCP", "SDEC", "SDECP", "EPEEK",
   "PUSH", "SET", "CALL", "INC", "DEC",
   "INCP", "DECP", "IN", "PUSH", "SET",
   "UPDATE", "CLREXPR", "RANGE", "CASELT",
   "CASELT", "CASEGT", "CASEGT", "PUSH",
   "PUSH", "PUSH", "PUSH", "PUSH", "PUSH",
   "PUSH", "PUSH", "SPREAD", "ARGV", "APPEND",
   "FSTR", "CALL", "CALLS", "HASBITS", "LOCAL",
   "CONCAT", "CONCAT", "JEQ", "JNE", "JLT",
   "JLE", "JGT", "JGE", "JNLT", "JNLE",
   "JNGT", "JNGE"
};

/**
 * Constructor
 */
NXSL_ProgramBuilder::NXSL_ProgramBuilder(NXSL_Environment *env) : NXSL_ValueManager(), m_instructionSet(256, 256),
         m_requiredModules(0, 8), m_constants(this, Ownership::True), m_functions(64, 64), m_functionBounds(0, 64)
{
   m_variableSlotCount = 1;
   m_environment = env;
   m_expressionVariables = nullptr;
   m_numFStringElements = 0;
}

/**
 * Destructor
 */
NXSL_ProgramBuilder::~NXSL_ProgramBuilder()
{
   for(int i = 0; i < m_instructionSet.size(); i++)
      m_instructionSet.get(i)->dispose(this);
   delete m_expressionVariables;
}

/**
 * Add new constant. Value should be created by same program builder.
 */
bool NXSL_ProgramBuilder::addConstant(const NXSL_Identifier& name, NXSL_Value *value)
{
   bool success = false;
   if (!m_constants.contains(name))
   {
      m_constants.set(name, value);
      success = true;
   }
   else
   {
      destroyValue(value);
   }
   return success;
}

/**
 * Get value of named constant
 */
NXSL_Value *NXSL_ProgramBuilder::getConstantValue(const NXSL_Identifier& name)
{
   NXSL_Value *v = m_constants.get(name);
   if (v != nullptr)
      return createValue(v);
   return (m_environment != nullptr) ? m_environment->getConstantValue(name, this) : nullptr;
}

/**
 * Enable expression variables
 */
void NXSL_ProgramBuilder::enableExpressionVariables()
{
   m_expressionVariables = new StructArray<NXSL_IdentifierLocation>(16, 16);
}

/**
 * Disable expression variables
 */
void NXSL_ProgramBuilder::disableExpressionVariables(int line)
{
   addInstruction(line, OPCODE_JZ_PEEK, INVALID_ADDRESS);
   for(int i = 0; i < m_expressionVariables->size(); i++)
   {
      const NXSL_IdentifierLocation *l = m_expressionVariables->get(i);
      addInstruction(line, OPCODE_UPDATE_EXPRVAR, l->m_identifier, 0, l->m_addr);
      addInstruction(line, OPCODE_SET_EXPRVAR, l->m_identifier, 1);
   }
   delete_and_null(m_expressionVariables);
   resolveLastJump(OPCODE_JZ_PEEK);
   addInstruction(line, OPCODE_CLEAR_EXPRVARS);
}

/**
 * Register expression variable
 */
void NXSL_ProgramBuilder::registerExpressionVariable(const NXSL_Identifier& identifier)
{
   if (m_expressionVariables != nullptr)
      m_expressionVariables->add(NXSL_IdentifierLocation(identifier, m_instructionSet.size()));
   m_currentMetadataPrefix = identifier;
}

/**
 * Get address of expression variable code block. Will return
 * INVALID_ADDRESS if given variable is not registered as expression variable.
 */
uint32_t NXSL_ProgramBuilder::getExpressionVariableCodeBlock(const NXSL_Identifier& identifier)
{
   if (m_expressionVariables == nullptr)
      return INVALID_ADDRESS;

   for(int i = 0; i < m_expressionVariables->size(); i++)
   {
      const NXSL_IdentifierLocation *l = m_expressionVariables->get(i);
      if (l->m_identifier.equals(identifier))
      {
         return l->m_addr;
      }
   }
   return INVALID_ADDRESS;
}

/**
 * Add "push variable" instruction
 */
void NXSL_ProgramBuilder::addPushVariableInstruction(const NXSL_Identifier& name, int line)
{
   uint32_t addr = getExpressionVariableCodeBlock(name);
   if (addr == INVALID_ADDRESS)
   {
      addInstruction(line, OPCODE_PUSH_VARIABLE, name);
   }
   else
   {
      addInstruction(line, OPCODE_PUSH_EXPRVAR, name, 0, addr);
      addInstruction(line, OPCODE_SET_EXPRVAR, name);
   }
}

/**
 * Emit instructions for "var ..= expr" after the expression has been pushed.
 * For regular variables a single OPCODE_CONCAT_VAR grows the variable's value
 * in place when it's not shared, avoiding the full-string clone that would
 * otherwise happen every iteration of an accumulator loop. For expression
 * variables the classic CONCAT + SET sequence is preserved.
 *
 * Like OPCODE_SET, OPCODE_CONCAT_VAR leaves the value of the whole assignment
 * expression on the stack (stackItems == 0); in statement context the optimizer
 * merges it with the following POP into a non-pushing variant (stackItems == 1).
 */
void NXSL_ProgramBuilder::addConcatAssignInstructions(const NXSL_Identifier& name, int line)
{
   if (getExpressionVariableCodeBlock(name) != INVALID_ADDRESS)
   {
      addInstruction(line, OPCODE_CONCAT);
      addInstruction(line, OPCODE_SET, name);
   }
   else
   {
      addInstruction(line, OPCODE_CONCAT_VAR, name);
   }
}

/**
 * Resolve last jump with INVALID_ADDRESS to current address
 */
void NXSL_ProgramBuilder::resolveLastJump(int opcode, int offset)
{
   for(int i = m_instructionSet.size(); i > 0;)
   {
      i--;
      NXSL_Instruction *instr = m_instructionSet.get(i);
      if ((instr->m_opCode == opcode) &&
          (instr->m_operand.m_addr == INVALID_ADDRESS))
      {
         instr->m_operand.m_addr = m_instructionSet.size() + offset;
         break;
      }
   }
}

/**
 * Create jump at given address replacing another instruction (usually NOP)
 */
void NXSL_ProgramBuilder::createJumpAt(uint32_t opAddr, uint32_t jumpAddr)
{
	if (opAddr >= (uint32_t)m_instructionSet.size())
		return;

	NXSL_Instruction *i = m_instructionSet.get(opAddr);
	i->dispose(this);
	i->m_opCode = OPCODE_JMP;
	i->m_operand.m_addr = jumpAddr;
}

/**
 * Add new function to defined functions list
 * Will use first free address if dwAddr == INVALID_ADDRESS
 * Name must be in UTF-8
 */
bool NXSL_ProgramBuilder::addFunction(const NXSL_Identifier& name, uint32_t addr, char *errorText)
{
   // Check for duplicate function names
   for(int i = 0; i < m_functions.size(); i++)
      if (name.equals(m_functions.get(i)->m_name))
      {
         sprintf(errorText, "Duplicate function name: \"%s\"", name.value);
         return false;
      }
   NXSL_Function f(name, (addr == INVALID_ADDRESS) ? m_instructionSet.size() : addr);
   m_functions.add(f);
   return true;
}

/**
 * Add required module name (must be dynamically allocated).
 */
void NXSL_ProgramBuilder::addRequiredModule(const char *name, int lineNumber, bool removeLastElement, bool fullImport, bool optional)
{
#ifdef UNICODE
   WCHAR mname[MAX_PATH];
   size_t cch = utf8_to_wchar(name, -1, mname, MAX_PATH - 1);
#else
   char mname[MAX_PATH];
   size_t cch = utf8_to_mb(name, -1, mname, MAX_PATH);
#endif
   mname[cch] = 0;

   if (removeLastElement)
   {
      TCHAR *s = mname;
      TCHAR *p = _tcsstr(s, _T("::"));
      while(p != nullptr)
      {
         s = p;
         p = _tcsstr(s + 2, _T("::"));
      }
      *s = 0;
   }

   // Check if module already added
   for(int i = 0; i < m_requiredModules.size(); i++)
   {
      NXSL_ModuleImport *module = m_requiredModules.get(i);
      if (!_tcscmp(module->name, mname))
      {
         if ((module->flags & MODULE_IMPORT_OPTIONAL) && !optional)
            module->flags &= ~MODULE_IMPORT_OPTIONAL;
         if (!(module->flags & MODULE_IMPORT_FULL) && fullImport)
            module->flags |= MODULE_IMPORT_FULL;
         return;
      }
   }

   NXSL_ModuleImport *module = m_requiredModules.addPlaceholder();
   _tcslcpy(module->name, mname, MAX_IDENTIFIER_LENGTH);
   module->lineNumber = lineNumber;
   module->flags =
            (fullImport ? MODULE_IMPORT_FULL : 0) |
            (optional ? MODULE_IMPORT_OPTIONAL : 0) |
            ((mname[_tcslen(mname) - 1] == '*') ? MODULE_IMPORT_WILDCARD : 0);
}

/**
 * Finalize import
 */
void NXSL_ProgramBuilder::finalizeSymbolImport(const char *module)
{
   if (m_importSymbols.isEmpty())
      return;

   NXSL_FunctionImport f(module);
   for(int i = 0; i < m_importSymbols.size(); i++)
   {
      import_symbol_t *s = m_importSymbols.get(i);
      f.name = s->name;
      f.alias = s->alias;
      f.lineNumber = s->lineNumber;
      m_importedFunctions.add(f);
   }

   m_importSymbols.clear();
}

/**
 * Check if instruction with given operation code uses variable slot
 */
static inline bool IsVariableSlotUser(int16_t opCode)
{
   switch(opCode)
   {
      case OPCODE_BIND:
      case OPCODE_CONCAT_VAR:
      case OPCODE_DEC:
      case OPCODE_DECP:
      case OPCODE_INC:
      case OPCODE_INCP:
      case OPCODE_PUSH_VARIABLE:
      case OPCODE_SET:
         return true;
      default:
         return false;
   }
}

/**
 * Check if given name is a name of function argument given by position ($1, $2, ...)
 */
static inline bool IsPositionalArgumentName(const NXSL_Identifier *name)
{
   if ((name->length < 2) || (name->value[0] != '$'))
      return false;
   for(int i = 1; i < name->length; i++)
      if ((name->value[i] < '0') || (name->value[i] > '9'))
         return false;
   return true;
}

/**
 * Mark BIND instructions at the start of function body
 */
static void MarkParameterBindings(StructArray<NXSL_Instruction> *instructionSet, uint32_t start, uint32_t end)
{
   for(uint32_t i = start; (i < end) && (instructionSet->get(i)->m_opCode == OPCODE_BIND); i++)
      instructionSet->get(i)->m_stackItems = 1;
}

/**
 * Assign variable slots to instructions that access variables by name and mark BIND instructions
 * of functions where arguments can be bound to parameters by function call
 */
uint32_t NXSLAssignVariableSlots(StructArray<NXSL_Instruction> *instructionSet, const IntegerArray<uint32_t>& functionBounds)
{
   std::map<std::string, uint16_t> topLevelScope, functionScope;
   uint32_t slotCount = 1;
   int boundIndex = 0;  // Position of start address of current or next function body in function bounds list
   bool bindByCall = true;    // True if arguments of current function can be bound to parameters by function call
   for(int i = 0; i < instructionSet->size(); i++)
   {
      while((boundIndex + 1 < functionBounds.size()) && (static_cast<uint32_t>(i) >= functionBounds.get(boundIndex + 1)))
      {
         if (bindByCall)
            MarkParameterBindings(instructionSet, functionBounds.get(boundIndex), functionBounds.get(boundIndex + 1));
         boundIndex += 2;
         functionScope.clear();
         bindByCall = true;
      }

      NXSL_Instruction *instr = instructionSet->get(i);
      bool insideFunction = (boundIndex + 1 < functionBounds.size()) && (static_cast<uint32_t>(i) >= functionBounds.get(boundIndex));
      if (insideFunction && (instr->getOperandType() == OP_TYPE_IDENTIFIER) && IsPositionalArgumentName(instr->m_operand.m_identifier))
         bindByCall = false;

      if (!IsVariableSlotUser(instr->m_opCode))
      {
         instr->m_slot = 0;
         continue;
      }

      std::map<std::string, uint16_t>& scope = insideFunction ? functionScope : topLevelScope;

      std::string key(instr->m_operand.m_identifier->value, instr->m_operand.m_identifier->length);
      auto it = scope.find(key);
      if ((instr->m_opCode == OPCODE_BIND) && ((it != scope.end()) || (key[0] == '$')))
         bindByCall = false;  // Another parameter with same name, or name that can be a name of variable created for named argument
      if (it != scope.end())
      {
         instr->m_slot = it->second;
      }
      else if (scope.size() < 65535)
      {
         uint16_t slot = static_cast<uint16_t>(scope.size() + 1);
         scope.emplace(key, slot);
         instr->m_slot = slot;
         if (slot >= slotCount)
            slotCount = static_cast<uint32_t>(slot) + 1;
      }
      else
      {
         instr->m_slot = 0;   // Too many names in one scope, variable will be searched by name on each access
      }
   }
   if (bindByCall && (boundIndex + 1 < functionBounds.size()))
      MarkParameterBindings(instructionSet, functionBounds.get(boundIndex), functionBounds.get(boundIndex + 1));
   return slotCount;
}

/**
 * Resolve local functions
 */
void NXSL_ProgramBuilder::resolveFunctions()
{
   for(int i = 0; i < m_instructionSet.size(); i++)
   {
      NXSL_Instruction *instr = m_instructionSet.get(i);
      if (instr->m_opCode == OPCODE_CALL_EXTERNAL)
      {
         for(int j = 0; j < m_functions.size(); j++)
         {
            NXSL_Function *f = m_functions.get(j);
            if (instr->m_operand.m_identifier->equals(f->m_name))
            {
               destroyIdentifier(instr->m_operand.m_identifier);
               instr->m_operand.m_addr = f->m_addr;
               instr->m_opCode = OPCODE_CALL;
               break;
            }
         }
      }
   }
}

/**
 * Dump single instruction to file (as text)
 */
void NXSL_ProgramBuilder::dump(FILE *fp, uint32_t addr, const NXSL_Instruction& instruction)
{
   _ftprintf(fp, _T("%04X  %04X  %-6hs  "), addr, instruction.m_opCode, s_nxslCommandMnemonic[instruction.m_opCode]);
   switch(instruction.m_opCode)
   {
      case OPCODE_CALL_EXTERNAL:
         if (instruction.m_addr2 == OPTIONAL_FUNCTION_CALL)
            _ftprintf(fp, _T("[optional] %hs, %d\n"), instruction.m_operand.m_identifier->value, instruction.m_stackItems);
         else
            _ftprintf(fp, _T("%hs, %d\n"), instruction.m_operand.m_identifier->value, instruction.m_stackItems);
         break;
      case OPCODE_GLOBAL:
      case OPCODE_LOCAL:
      case OPCODE_SELECT:
         _ftprintf(fp, _T("%hs, %d\n"), instruction.m_operand.m_identifier->value, instruction.m_stackItems);
         break;
      case OPCODE_CALL:
         _ftprintf(fp, _T("%04X, %d\n"), instruction.m_operand.m_addr, instruction.m_stackItems);
         break;
      case OPCODE_CALL_EXTPTR:
         _ftprintf(fp, _T("%hs, %d\n"), instruction.m_operand.m_function->m_name.value, instruction.m_stackItems);
         break;
      case OPCODE_CALL_INDIRECT:
         _ftprintf(fp, _T("(%d)\n"), instruction.m_stackItems);
         break;
      case OPCODE_CALL_METHOD:
      case OPCODE_SAFE_CALL:
         _ftprintf(fp, _T("@%hs, %d\n"), instruction.m_operand.m_identifier->value, instruction.m_stackItems);
         break;
      case OPCODE_CATCH:
      case OPCODE_JMP:
      case OPCODE_JZ:
      case OPCODE_JNZ:
      case OPCODE_JZ_PEEK:
      case OPCODE_JNZ_PEEK:
      case OPCODE_JEQ:
      case OPCODE_JNE:
      case OPCODE_JLT:
      case OPCODE_JLE:
      case OPCODE_JGT:
      case OPCODE_JGE:
      case OPCODE_JNLT:
      case OPCODE_JNLE:
      case OPCODE_JNGT:
      case OPCODE_JNGE:
         _ftprintf(fp, _T("%04X\n"), instruction.m_operand.m_addr);
         break;
      case OPCODE_PUSH_CONSTREF:
      case OPCODE_PUSH_VARIABLE:
      case OPCODE_PUSH_PROPERTY:
      case OPCODE_BIND:
      case OPCODE_ARRAY:
      case OPCODE_GLOBAL_ARRAY:
      case OPCODE_SAFE_GET_ATTR:
      case OPCODE_GET_ATTRIBUTE:
      case OPCODE_SET_ATTRIBUTE:
      case OPCODE_NAME:
      case OPCODE_CASE_CONST:
      case OPCODE_CASE_CONST_LT:
      case OPCODE_CASE_CONST_GT:
         _ftprintf(fp, _T("%hs\n"), instruction.m_operand.m_identifier->value);
         break;
      case OPCODE_SET:
      case OPCODE_CONCAT_VAR:
      case OPCODE_INC:
      case OPCODE_DEC:
      case OPCODE_INCP:
      case OPCODE_DECP:
         _ftprintf(fp, _T("%hs, %d\n"), instruction.m_operand.m_identifier->value, instruction.m_stackItems);
         break;
      case OPCODE_SET_EXPRVAR:
         _ftprintf(fp, _T("(%hs), %d\n"), instruction.m_operand.m_identifier->value, instruction.m_stackItems);
         break;
      case OPCODE_PUSH_EXPRVAR:
         _ftprintf(fp, _T("(%hs), %04X\n"), instruction.m_operand.m_identifier->value, instruction.m_addr2);
         break;
      case OPCODE_UPDATE_EXPRVAR:
         _ftprintf(fp, _T("(%hs), %04X\n"), instruction.m_operand.m_identifier->value, instruction.m_addr2);
         break;
      case OPCODE_PUSH_VARPTR:
         _ftprintf(fp, _T("%hs\n"), instruction.m_operand.m_variable->getName().value);
         break;
      case OPCODE_SET_VARPTR:
      case OPCODE_CONCAT_VARPTR:
      case OPCODE_INC_VARPTR:
      case OPCODE_DEC_VARPTR:
      case OPCODE_INCP_VARPTR:
      case OPCODE_DECP_VARPTR:
         _ftprintf(fp, _T("%hs, %d\n"), instruction.m_operand.m_variable->getName().value, instruction.m_stackItems);
         break;
      case OPCODE_PUSH_CONSTANT:
      case OPCODE_CASE:
      case OPCODE_CASE_LT:
      case OPCODE_CASE_GT:
         if (instruction.m_operand.m_constant->isNull())
            _ftprintf(fp, _T("<null>\n"));
         else if (instruction.m_operand.m_constant->isArray())
            _ftprintf(fp, _T("<array>\n"));
         else if (instruction.m_operand.m_constant->isHashMap())
            _ftprintf(fp, _T("<hash map>\n"));
         else
         {
            // Use copy because constant can be shared between VMs, and conversion to string changes value object
            NXSL_ValueManager vm(1, 1);
            NXSL_Value *v = vm.createValue(instruction.m_operand.m_constant);
            _ftprintf(fp, _T("\"%s\"\n"), v->getValueAsCString());
            vm.destroyValue(v);
         }
         break;
      case OPCODE_FSTRING:
      case OPCODE_POP:
      case OPCODE_PUSHCP:
      case OPCODE_RETURN:
      case OPCODE_STORAGE_READ:
      case OPCODE_SET_ELEMENT:
         _ftprintf(fp, _T("%d\n"), instruction.m_stackItems);
         break;
      case OPCODE_CAST:
         _ftprintf(fp, _T("[%s]\n"), g_szTypeNames[instruction.m_stackItems]);
         break;
      case OPCODE_PUSH_NULL:
         _ftprintf(fp, _T("null\n"));
         break;
      case OPCODE_PUSH_TRUE:
         _ftprintf(fp, _T("true\n"));
         break;
      case OPCODE_PUSH_FALSE:
         _ftprintf(fp, _T("false\n"));
         break;
      case OPCODE_PUSH_INT32:
         _ftprintf(fp, _T("%d\n"), instruction.m_operand.m_valueInt32);
         break;
      case OPCODE_PUSH_INT64:
         _ftprintf(fp, INT64_FMT _T("L\n"), instruction.m_operand.m_valueInt64);
         break;
      case OPCODE_PUSH_UINT32:
         _ftprintf(fp, _T("%uU\n"), instruction.m_operand.m_valueUInt32);
         break;
      case OPCODE_PUSH_UINT64:
         _ftprintf(fp, UINT64_FMT _T("UL\n"), instruction.m_operand.m_valueUInt64);
         break;
      case OPCODE_APPEND:
         _ftprintf(fp, _T("ELEMENT\n"));
         break;
      case OPCODE_APPEND_ALL:
         _ftprintf(fp, _T("ALL\n"));
         break;
      default:
         _ftprintf(fp, _T("\n"));
         break;
   }
}

/**
 * Dump program to file (as text)
 */
void NXSL_ProgramBuilder::dump(FILE *fp, const StructArray<NXSL_Instruction>& instructionSet)
{
   for(int i = 0; i < instructionSet.size(); i++)
      dump(fp, i, *instructionSet.get(i));
}

/**
 * Mark instructions that can get control from anywhere but the preceding instruction (destination of a jump,
 * start of a function, or address kept by other instruction). Such instruction cannot be merged with the
 * preceding one. Provided array should have one zero initialized element for each instruction.
 */
void NXSL_ProgramBuilder::markJumpTargets(bool *jumpTargets) const
{
   uint32_t size = static_cast<uint32_t>(m_instructionSet.size());
   for(int i = 0; i < m_instructionSet.size(); i++)
   {
      const NXSL_Instruction *instr = m_instructionSet.get(i);
      if ((instr->getOperandType() == OP_TYPE_ADDR) && (instr->m_operand.m_addr < size))
         jumpTargets[instr->m_operand.m_addr] = true;
      if (instr->m_addr2 < size)
         jumpTargets[instr->m_addr2] = true;
   }
   for(int i = 0; i < m_functions.size(); i++)
   {
      uint32_t addr = m_functions.get(i)->m_addr;
      if (addr < size)
         jumpTargets[addr] = true;
   }
}

/**
 * Remove all instructions marked in given array (one element for each instruction). Address of removed
 * instruction that is kept by other instruction or by function becomes address of next instruction
 * that is not removed.
 */
void NXSL_ProgramBuilder::removeMarkedInstructions(const bool *removed)
{
   uint32_t size = static_cast<uint32_t>(m_instructionSet.size());
   Buffer<uint32_t, 4096> newAddresses(size + 1);
   uint32_t count = 0;
   for(uint32_t i = 0; i < size; i++)
   {
      newAddresses[i] = count;
      if (!removed[i])
         count++;
   }
   newAddresses[size] = count;
   if (count == size)
      return;

   uint32_t removedCount = size - count;
   for(uint32_t i = 0; i < size; i++)
   {
      NXSL_Instruction *instr = m_instructionSet.get(i);
      if (removed[i])
      {
         instr->dispose(this);
         continue;
      }

      if (instr->getOperandType() == OP_TYPE_ADDR)
         instr->m_operand.m_addr = (instr->m_operand.m_addr <= size) ? newAddresses[instr->m_operand.m_addr] : instr->m_operand.m_addr - removedCount;
      if ((instr->m_addr2 != INVALID_ADDRESS) && (instr->m_addr2 != OPTIONAL_FUNCTION_CALL))
         instr->m_addr2 = (instr->m_addr2 <= size) ? newAddresses[instr->m_addr2] : instr->m_addr2 - removedCount;
      if (newAddresses[i] != i)
         *m_instructionSet.get(newAddresses[i]) = *instr;
   }
   m_instructionSet.shrinkTo(count);

   for(int i = 0; i < m_functions.size(); i++)
   {
      NXSL_Function *f = m_functions.get(i);
      f->m_addr = (f->m_addr <= size) ? newAddresses[f->m_addr] : f->m_addr - removedCount;
   }
}

/**
 * Instructions that compare two values and jump if result of comparison is true,
 * indexed by offset of comparison instruction from OPCODE_EQ
 */
static const int16_t s_jumpIfTrue[] = { OPCODE_JEQ, OPCODE_JNE, OPCODE_JLT, OPCODE_JLE, OPCODE_JGT, OPCODE_JGE };

/**
 * Instructions that compare two values and jump if result of comparison is false,
 * indexed by offset of comparison instruction from OPCODE_EQ
 */
static const int16_t s_jumpIfFalse[] = { OPCODE_JNE, OPCODE_JEQ, OPCODE_JNLT, OPCODE_JNLE, OPCODE_JNGT, OPCODE_JNGE };

/**
 * Get final jump destination from a jump chain
 */
uint32_t NXSL_ProgramBuilder::getFinalJumpDestination(uint32_t addr, int srcJump)
{
   NXSL_Instruction *instr = m_instructionSet.get(addr);
	if ((instr->m_opCode == OPCODE_JMP) || (instr->m_opCode == srcJump))
		return getFinalJumpDestination(instr->m_operand.m_addr, srcJump);
	return addr;
}

/**
 * Check if constant represented as NXSL_Value object can be converted to numeric representation
 */
template<typename T> static inline bool ValidateConstantConversion(T intValue, const TCHAR *format, const TCHAR *strValue)
{
   TCHAR buffer[32];
   _sntprintf(buffer, 32, format, intValue);
   return !_tcscmp(buffer, strValue);
}

/**
 * Check if opcode is a single-value push that has no observable side effects.
 * Used by peephole to decide whether reordering evaluation relative to a SET
 * is safe (e.g. rewriting "s = s .. X" into an in-place append).
 * Regular variable reads are considered side-effect-free; expression variables,
 * property reads, method/function calls, and array indexing are not.
 */
static inline bool IsSideEffectFreePush(int16_t opCode)
{
   switch(opCode)
   {
      case OPCODE_PUSH_CONSTANT:
      case OPCODE_PUSH_VARIABLE:
      case OPCODE_PUSH_CONSTREF:
      case OPCODE_PUSH_INT32:
      case OPCODE_PUSH_INT64:
      case OPCODE_PUSH_UINT32:
      case OPCODE_PUSH_UINT64:
      case OPCODE_PUSH_TRUE:
      case OPCODE_PUSH_FALSE:
      case OPCODE_PUSH_NULL:
         return true;
      default:
         return false;
   }
}

/**
 * Optimize compiled program
 */
void NXSL_ProgramBuilder::optimize()
{
	int i;

	// Convert push constant followed by NEG to single push constant (NEG that is a jump destination
	// is also executed for value pushed by other instruction and has to stay)
	// Convert push integer and boolean constants to special push instructions
	// Instructions that became part of preceding instruction are marked and removed all at once after each pass
	Buffer<bool, 4096> jumpTargets(m_instructionSet.size());
	Buffer<bool, 4096> removed(m_instructionSet.size());
	markJumpTargets(jumpTargets);
	for(i = 0; (m_instructionSet.size() > 1) && (i < m_instructionSet.size() - 1); i++)
	{
      NXSL_Instruction *instr = m_instructionSet.get(i);
		if (instr->m_opCode != OPCODE_PUSH_CONSTANT)
		   continue;

		if ((m_instructionSet.get(i + 1)->m_opCode == OPCODE_NEG) &&
			 instr->m_operand.m_constant->isNumeric() &&
			 !instr->m_operand.m_constant->isUnsigned() &&
			 !jumpTargets[i + 1])
		{
			instr->m_operand.m_constant->negate();
			removed[i + 1] = true;
		}

		switch(instr->m_operand.m_constant->getDataType())
		{
		   case NXSL_DT_BOOLEAN:
		      instr->m_opCode = instr->m_operand.m_constant->isTrue() ? OPCODE_PUSH_TRUE : OPCODE_PUSH_FALSE;
            destroyValue(instr->m_operand.m_constant);
            break;
         case NXSL_DT_NULL:
            instr->m_opCode = OPCODE_PUSH_NULL;
            destroyValue(instr->m_operand.m_constant);
            break;
         case NXSL_DT_INT32:
            if (ValidateConstantConversion(instr->m_operand.m_constant->getValueAsInt32(), _T("%d"), instr->m_operand.m_constant->getValueAsCString()))
            {
               instr->m_opCode = OPCODE_PUSH_INT32;
               int32_t i32 = instr->m_operand.m_constant->getValueAsInt32();
               destroyValue(instr->m_operand.m_constant);
               instr->m_operand.m_valueInt32 = i32;
            }
            break;
         case NXSL_DT_INT64:
            if (ValidateConstantConversion(instr->m_operand.m_constant->getValueAsInt64(), INT64_FMT, instr->m_operand.m_constant->getValueAsCString()))
            {
               instr->m_opCode = OPCODE_PUSH_INT64;
               int64_t i64 = instr->m_operand.m_constant->getValueAsInt64();
               destroyValue(instr->m_operand.m_constant);
               instr->m_operand.m_valueInt64 = i64;
            }
            break;
         case NXSL_DT_UINT32:
            if (ValidateConstantConversion(instr->m_operand.m_constant->getValueAsUInt32(), _T("%u"), instr->m_operand.m_constant->getValueAsCString()))
            {
               instr->m_opCode = OPCODE_PUSH_UINT32;
               uint32_t u32 = instr->m_operand.m_constant->getValueAsUInt32();
               destroyValue(instr->m_operand.m_constant);
               instr->m_operand.m_valueInt32 = u32;
            }
            break;
         case NXSL_DT_UINT64:
            if (ValidateConstantConversion(instr->m_operand.m_constant->getValueAsUInt64(), UINT64_FMT, instr->m_operand.m_constant->getValueAsCString()))
            {
               instr->m_opCode = OPCODE_PUSH_UINT64;
               uint64_t u64 = instr->m_operand.m_constant->getValueAsUInt64();
               destroyValue(instr->m_operand.m_constant);
               instr->m_operand.m_valueUInt64 = u64;
            }
            break;
		   default:
		      break;
		}
	}
	removeMarkedInstructions(removed);

	// Convert jumps to address beyond code end to NRETs
	for(i = 0; i < m_instructionSet.size(); i++)
	{
      NXSL_Instruction *instr = m_instructionSet.get(i);
		if ((instr->m_opCode == OPCODE_JMP) && (instr->m_operand.m_addr >= static_cast<uint32_t>(m_instructionSet.size())))
		{
			instr->m_opCode = OPCODE_RET_NULL;
		}
	}

	// Fix destination address for JZP/JNZP jumps
	for(i = 0; i < m_instructionSet.size(); i++)
	{
      NXSL_Instruction *instr = m_instructionSet.get(i);
		if (((instr->m_opCode == OPCODE_JZ_PEEK) &&
			  (m_instructionSet.get(instr->m_operand.m_addr)->m_opCode == OPCODE_JNZ_PEEK)) ||
		    ((instr->m_opCode == OPCODE_JNZ_PEEK) &&
			  (m_instructionSet.get(instr->m_operand.m_addr)->m_opCode == OPCODE_JZ_PEEK)))
		{
			instr->m_operand.m_addr++;
		}
	}

	// Convert jump chains to single jump
	for(i = 0; i < m_instructionSet.size(); i++)
	{
      NXSL_Instruction *instr = m_instructionSet.get(i);
		if ((instr->m_opCode == OPCODE_JMP) ||
			 (instr->m_opCode == OPCODE_JZ) ||
			 (instr->m_opCode == OPCODE_JNZ))
		{
			instr->m_operand.m_addr = getFinalJumpDestination(instr->m_operand.m_addr, -1);
		}
		else if ((instr->m_opCode == OPCODE_JZ_PEEK) ||
			      (instr->m_opCode == OPCODE_JNZ_PEEK))
		{
			instr->m_operand.m_addr = getFinalJumpDestination(instr->m_operand.m_addr, instr->m_opCode);
		}
	}

	// Remove jumps to next instruction
	for(i = 0; i < m_instructionSet.size(); i++)
	{
      NXSL_Instruction *instr = m_instructionSet.get(i);
		if (((instr->m_opCode == OPCODE_JMP) ||
			  (instr->m_opCode == OPCODE_JZ_PEEK) ||
			  (instr->m_opCode == OPCODE_JNZ_PEEK)) &&
			 (instr->m_operand.m_addr == static_cast<uint32_t>(i + 1)))
		{
			removeInstructions(i, 1);
			i--;
		}
	}

   // Convert SET/ESET/CONCAT_VAR/INC/DEC/INCP/DECP followed by POP 1 to variant with POP
   // (for CONCAT_VAR, INC, DEC, INCP, and DECP stackItems == 1 means "do not push result value").
   // POP that is a jump destination is also executed for value pushed by other instruction and has to stay.
   memset(jumpTargets, 0, m_instructionSet.size());
   markJumpTargets(jumpTargets);
   memset(removed, 0, m_instructionSet.size());
   for(i = 0; (m_instructionSet.size() > 1) && (i < m_instructionSet.size() - 1); i++)
   {
      NXSL_Instruction *instr = m_instructionSet.get(i);
      if (((instr->m_opCode == OPCODE_SET) || (instr->m_opCode == OPCODE_SET_ELEMENT) || (instr->m_opCode == OPCODE_CONCAT_VAR) ||
           (instr->m_opCode == OPCODE_INC) || (instr->m_opCode == OPCODE_DEC) || (instr->m_opCode == OPCODE_INCP) || (instr->m_opCode == OPCODE_DECP)) &&
          (instr->m_stackItems == 0) &&
          (m_instructionSet.get(i + 1)->m_opCode == OPCODE_POP) &&
          (m_instructionSet.get(i + 1)->m_stackItems == 1) &&
          !jumpTargets[i + 1])
      {
         instr->m_stackItems = 1;
         removed[i + 1] = true;
      }
   }
   removeMarkedInstructions(removed);

   // Rewrite "s = s .. X[.. Y .. Z ...];" into in-place concat sequence.
   //
   // Matches the compiled pattern:
   //   PUSH_VARIABLE s
   //   <safe_push_1>  CONCAT
   //   <safe_push_2>  CONCAT
   //   ...
   //   <safe_push_N>  CONCAT
   //   SET s (pop)
   //
   // and rewrites to:
   //   <safe_push_1>  CONCAT_VAR s
   //   <safe_push_2>  CONCAT_VAR s
   //   ...
   //   <safe_push_N>  CONCAT_VAR s
   //
   // Only pushes that can't observe s before the assignment are allowed on the
   // RHS — otherwise mutating s between successive appends would change visible
   // behavior. Regular variable reads, constants, and literals qualify.
   for(i = 0; i < m_instructionSet.size() - 3; i++)
   {
      NXSL_Instruction *pushVar = m_instructionSet.get(i);
      if (pushVar->m_opCode != OPCODE_PUSH_VARIABLE)
         continue;

      int pos = i + 1;
      int chainLen = 0;
      bool targetReadInRHS = false;
      while (pos + 1 < m_instructionSet.size())
      {
         NXSL_Instruction *push = m_instructionSet.get(pos);
         if (!IsSideEffectFreePush(push->m_opCode))
            break;
         if (m_instructionSet.get(pos + 1)->m_opCode != OPCODE_CONCAT)
            break;
         // Track whether any RHS push reads the assignment target. This is safe
         // for a single-link chain (the read happens before any mutation), but
         // in longer chains each successive CONCAT_VAR mutates the target, so
         // a later PUSH_VARIABLE would observe the partially-appended value.
         if ((push->m_opCode == OPCODE_PUSH_VARIABLE) &&
             push->m_operand.m_identifier->equals(*pushVar->m_operand.m_identifier))
         {
            targetReadInRHS = true;
         }
         pos += 2;
         chainLen++;
      }

      if (chainLen == 0)
         continue;
      if (pos >= m_instructionSet.size())
         continue;

      NXSL_Instruction *setInstr = m_instructionSet.get(pos);
      if ((setInstr->m_opCode != OPCODE_SET) || (setInstr->m_stackItems != 1))
         continue;
      if (!pushVar->m_operand.m_identifier->equals(*setInstr->m_operand.m_identifier))
         continue;
      // Bail out of chains ≥2 that would mutate-then-read the same variable.
      if (targetReadInRHS && (chainLen > 1))
         continue;

      // Rewrite each CONCAT in the chain to CONCAT_VAR. The last one steals
      // the identifier from SET; the others get cloned copies. The pattern only
      // matches statement context (SET with pop), so mark each CONCAT_VAR with
      // stackItems = 1 ("do not push result value").
      for (int k = 0; k < chainLen; k++)
      {
         NXSL_Instruction *concat = m_instructionSet.get(i + 2 + k * 2);
         concat->m_opCode = OPCODE_CONCAT_VAR;
         concat->m_stackItems = 1;
         concat->m_slot = setInstr->m_slot;
         if (k == chainLen - 1)
         {
            concat->m_operand.m_identifier = setInstr->m_operand.m_identifier;
            setInstr->m_operand.m_identifier = nullptr;
         }
         else
         {
            concat->m_operand.m_identifier = createIdentifier(*setInstr->m_operand.m_identifier);
         }
      }

      // Detach SET's identifier (already moved) so removeInstructions disposes cleanly.
      setInstr->m_opCode = OPCODE_NOP;

      // Remove SET (now NOP) at pos, then PUSH_VAR at i. Order matters because
      // removing at lower index shifts higher indices down.
      removeInstructions(pos, 1);
      removeInstructions(i, 1);

      // After removal, the rewritten block occupies positions i..i+2*chainLen-1.
      // Skip past it; the outer for-loop will then i++ past the last CONCAT_VAR.
      i += 2 * chainLen - 1;
   }

   // Convert comparison followed by JZ or JNZ to single instruction that compares two values and jumps
   // without placing result of comparison on data stack. Jump that is a jump destination is also executed
   // for value pushed by other instruction and has to stay.
   memset(jumpTargets, 0, m_instructionSet.size());
   markJumpTargets(jumpTargets);
   memset(removed, 0, m_instructionSet.size());
   for(i = 0; (m_instructionSet.size() > 1) && (i < m_instructionSet.size() - 1); i++)
   {
      NXSL_Instruction *instr = m_instructionSet.get(i);
      if ((instr->m_opCode < OPCODE_EQ) || (instr->m_opCode > OPCODE_GE) || jumpTargets[i + 1])
         continue;

      NXSL_Instruction *jump = m_instructionSet.get(i + 1);
      if ((jump->m_opCode != OPCODE_JZ) && (jump->m_opCode != OPCODE_JNZ))
         continue;

      instr->m_opCode = (jump->m_opCode == OPCODE_JNZ) ? s_jumpIfTrue[instr->m_opCode - OPCODE_EQ] : s_jumpIfFalse[instr->m_opCode - OPCODE_EQ];
      instr->m_operand.m_addr = jump->m_operand.m_addr;
      removed[i + 1] = true;
   }
   removeMarkedInstructions(removed);
}

/**
 * Remove one or more instructions starting at given position.
 *
 * @param start start offset
 * @param count number of instructions to remove
 */
void NXSL_ProgramBuilder::removeInstructions(uint32_t start, int count)
{
	if ((count <= 0) || (start + (uint32_t)count >= (uint32_t)m_instructionSet.size()))
		return;

   int i;
	for(i = 0; i < count; i++)
	{
      m_instructionSet.get(start)->dispose(this);
      m_instructionSet.remove(start);
	}

	// Change jump destination addresses
	for(i = 0; i < m_instructionSet.size(); i++)
	{
      NXSL_Instruction *instr = m_instructionSet.get(i);
		if ((instr->getOperandType() == OP_TYPE_ADDR) && (instr->m_operand.m_addr > start))
		{
         instr->m_operand.m_addr -= count;
		}
		if ((instr->m_addr2 != INVALID_ADDRESS) && (instr->m_addr2 != OPTIONAL_FUNCTION_CALL) && (instr->m_addr2 > start))
		{
         instr->m_addr2 -= count;
		}
	}

	// Update function table
   for(i = 0; i < m_functions.size(); i++)
   {
      NXSL_Function *f = m_functions.get(i);
      if (f->m_addr > start)
      {
         f->m_addr -= count;
      }
   }
}

/**
 * Get list of required module names
 */
StringList *NXSL_ProgramBuilder::getRequiredModules() const
{
   StringList *modules = new StringList();
   for(int i = 0; i < m_requiredModules.size(); i++)
      modules->add(m_requiredModules.get(i)->name);
   return modules;
}

/**
 * Get estimated memory usage
 */
uint64_t NXSL_ProgramBuilder::getMemoryUsage() const
{
   uint64_t mem = NXSL_ValueManager::getMemoryUsage();
   mem += m_instructionSet.size() * sizeof(NXSL_Instruction) + sizeof(m_instructionSet);
   mem += m_requiredModules.size() * sizeof(NXSL_ModuleImport) + sizeof(m_requiredModules);
   mem += m_functions.size() * sizeof(NXSL_Function) + sizeof(m_functions);
   if (m_expressionVariables != nullptr)
      mem += m_expressionVariables->size() * sizeof(NXSL_IdentifierLocation);
   return mem;
}

/**
 * Create empty compiled script
 */
NXSL_Program::NXSL_Program(size_t valueRegionSize, size_t identifierRegionSize) : NXSL_ValueManager(16, 16),
         m_code(make_shared<NXSL_ProgramCode>(valueRegionSize, identifierRegionSize, 0)), m_requiredModules(0, 16), m_constants(this, Ownership::True), m_functions(0, 64)
{
}

/**
 * Constant copy callback
 */
EnumerationCallbackResult CopyConstantsCallback(const void *key, void *value, void *data)
{
   static_cast<NXSL_ValueHashMap<NXSL_Identifier>*>(data)->set(*static_cast<const NXSL_Identifier*>(key),
            static_cast<NXSL_ValueHashMap<NXSL_Identifier>*>(data)->vm()->createValue(static_cast<NXSL_Value*>(value)));
   return _CONTINUE;
}

/**
 * Create compiled script object from code builder
 */
NXSL_Program::NXSL_Program(NXSL_ProgramBuilder *builder) :
         NXSL_ValueManager(16, 16),
         m_code(make_shared<NXSL_ProgramCode>(builder->m_values.getElementCount(), builder->m_identifiers.getElementCount(), builder->m_instructionSet.size())),
         m_requiredModules(builder->m_requiredModules),
         m_importedFunctions(builder->m_importedFunctions),
         m_constants(this, Ownership::True),
         m_functions(builder->m_functions),
         m_metadata(builder->m_metadata)
{
   for(int i = 0; i < builder->m_instructionSet.size(); i++)
      m_code->m_instructionSet.addPlaceholder()->copyFrom(builder->m_instructionSet.get(i), m_code.get());
   m_code->m_variableSlotCount = builder->m_variableSlotCount;
   builder->m_constants.forEach(CopyConstantsCallback, &m_constants);
}

/**
 * Destructor
 */
NXSL_Program::~NXSL_Program()
{
}

/**
 * Get code size (number of instructions)
 */
uint32_t NXSL_Program::getCodeSize() const
{
   return static_cast<uint32_t>(m_code->m_instructionSet.size());
}

/**
 * Check if this program is empty
 */
bool NXSL_Program::isEmpty() const
{
   return m_code->m_instructionSet.isEmpty() || ((m_code->m_instructionSet.size() == 1) && (m_code->m_instructionSet.get(0)->m_opCode == OPCODE_RET_NULL));
}

/**
 * Get list of required module names
 */
StringList *NXSL_Program::getRequiredModules(bool withFlags) const
{
   StringList *modules = new StringList();
   if (withFlags)
   {
      for(int i = 0; i < m_requiredModules.size(); i++)
      {
         NXSL_ModuleImport *m = m_requiredModules.get(i);
         if (m->flags != 0)
         {
            StringBuffer s(m->name);
            s.append(_T(" ["));
            if (m->flags & MODULE_IMPORT_FULL)
               s.append(_T("full"));
            if (m->flags & MODULE_IMPORT_OPTIONAL)
            {
               if (!s.endsWith(_T("[")))
                  s.append(_T(", "));
               s.append(_T("optional"));
            }
            if (m->flags & MODULE_IMPORT_WILDCARD)
            {
               if (!s.endsWith(_T("[")))
                  s.append(_T(", "));
               s.append(_T("wildcard"));
            }
            s.append(_T("]"));
            modules->add(s);
         }
         else
         {
            modules->add(m->name);
         }
      }
   }
   else
   {
      for(int i = 0; i < m_requiredModules.size(); i++)
         modules->add(m_requiredModules.get(i)->name);
   }
   return modules;
}

/**
 * Get estimated memory usage
 */
uint64_t NXSL_Program::getMemoryUsage() const
{
   uint64_t mem = NXSL_ValueManager::getMemoryUsage() + m_code->getMemoryUsage();
   mem += m_requiredModules.size() * sizeof(NXSL_ModuleImport) + sizeof(m_requiredModules);
   mem += m_functions.size() * sizeof(NXSL_Function) + sizeof(m_functions);
   return mem;
}

/**
 * Dump program code
 */
void NXSL_Program::dump(FILE *fp) const
{
   NXSL_ProgramBuilder::dump(fp, m_code->m_instructionSet);
}

/**
 * Serialize compiled script
 */
void NXSL_Program::serialize(ByteStream& s) const
{
   ObjectRefArray<NXSL_Value> constants(64, 64);

   NXSL_FileHeader header;
   memset(&header, 0, sizeof(header));
   memcpy(header.magic, "NXSL", 4);
   header.version = NXSL_BIN_FORMAT_VERSION;
   header.valueRegionSizeHint = htonl(static_cast<uint32_t>(m_code->getValueCount()));
   header.identifierRegionSizeHint = htonl(static_cast<uint32_t>(m_code->getIdentifierCount()));
   s.write(&header, sizeof(header));

   // Serialize instructions
   header.codeSectionOffset = htonl((UINT32)s.pos());
   int i;
   for(i = 0; i < m_code->m_instructionSet.size(); i++)
   {
      NXSL_Instruction *instr = m_code->m_instructionSet.get(i);
      s.writeB(instr->m_opCode);
      s.writeB(instr->m_stackItems);
      s.writeB(instr->m_sourceLine);
      switch(instr->getOperandType())
      {
         case OP_TYPE_ADDR:
            s.writeB(instr->m_operand.m_addr);
            break;
         case OP_TYPE_CONST:
            {
               int32_t idx = -1;
               for(int i = 0; i < constants.size(); i++)
               {
                  if (constants.get(i)->equals(instr->m_operand.m_constant))
                  {
                     idx = i;
                     break;
                  }
               }

               if (idx == -1)
               {
                  idx = constants.size();
                  constants.add(instr->m_operand.m_constant);
               }

               s.writeB(idx);
            }
            break;
         case OP_TYPE_IDENTIFIER:
            s.write(instr->m_operand.m_identifier->length);
            s.write(instr->m_operand.m_identifier->value, instr->m_operand.m_identifier->length);
            break;
         case OP_TYPE_INT32:
            s.writeB(instr->m_operand.m_valueInt32);
            break;
         case OP_TYPE_INT64:
            s.writeB(instr->m_operand.m_valueInt64);
            break;
         case OP_TYPE_UINT32:
            s.writeB(instr->m_operand.m_valueUInt32);
            break;
         case OP_TYPE_UINT64:
            s.writeB(instr->m_operand.m_valueUInt64);
            break;
         default:
            break;
      }
   }

   // write constants section
   header.constSectionOffset = htonl((UINT32)s.pos());
   for(i = 0; i < constants.size(); i++)
   {
      constants.get(i)->serialize(s);
   }

   // write required modules list
   header.moduleSectionOffset = htonl((UINT32)s.pos());
   for(i = 0; i < m_requiredModules.size(); i++)
   {
      NXSL_ModuleImport *module = m_requiredModules.get(i);
      s.writeString(module->name, "UTF-8", -1, true, false);
      s.writeB(static_cast<int32_t>(module->lineNumber));
      s.write(module->flags);
   }

   // write function list
   header.functionSectionOffset = htonl((UINT32)s.pos());
   for(i = 0; i < m_functions.size(); i++)
   {
      NXSL_Function *f = m_functions.get(i);
      s.writeString(f->m_name.value, -1, true, false);
      s.writeB(f->m_addr);
   }

   // update header
   s.seek(0);
   s.write(&header, sizeof(header));
}

/**
 * Load from serialized form
 */
NXSL_Program *NXSL_Program::load(ByteStream& s, TCHAR *errMsg, size_t errMsgSize)
{
   NXSL_FileHeader header;
   if (s.read(&header, sizeof(NXSL_FileHeader)) != sizeof(NXSL_FileHeader))
   {
      _tcslcpy(errMsg, _T("Binary file is too small"), errMsgSize);
      return nullptr;  // Too small
   }
   if (memcmp(header.magic, "NXSL", 4) || (header.version != NXSL_BIN_FORMAT_VERSION))
   {
      _tcslcpy(errMsg, _T("Binary file header is invalid"), errMsgSize);
      return nullptr;  // invalid header
   }

   header.codeSectionOffset = ntohl(header.codeSectionOffset);
   header.constSectionOffset = ntohl(header.constSectionOffset);
   header.functionSectionOffset = ntohl(header.functionSectionOffset);
   header.moduleSectionOffset = ntohl(header.moduleSectionOffset);
   header.valueRegionSizeHint = ntohl(header.valueRegionSizeHint);
   header.identifierRegionSizeHint = ntohl(header.identifierRegionSizeHint);

   NXSL_Program *p = new NXSL_Program(MAX(header.valueRegionSizeHint, 4), MAX(header.identifierRegionSizeHint, 4));
   NXSL_ProgramCode *code = p->m_code.get();

   // Load constants
   ObjectRefArray<NXSL_Value> constants(64, 64);
   s.seek(header.constSectionOffset);
   while(!s.eos() && (s.pos() < header.moduleSectionOffset))
   {
      NXSL_Value *v = NXSL_Value::load(code, s);
      if (v == nullptr)
      {
         _tcslcpy(errMsg, _T("Binary file read error (constants section)"), errMsgSize);
         goto failure;   // read error
      }
      constants.add(v);
   }   

   // Load code
   s.seek(header.codeSectionOffset);
   while(!s.eos() && (s.pos() < header.constSectionOffset))
   {
      int16_t opcode = s.readInt16B();
      int16_t stackItems = s.readInt16B();
      int32_t line = s.readInt32B();
      NXSL_Instruction *instr = code->m_instructionSet.addPlaceholder();
      memset(instr, 0, sizeof(NXSL_Instruction));
      instr->m_addr2 = INVALID_ADDRESS;
      instr->m_sourceLine = line;
      instr->m_opCode = opcode;
      instr->m_stackItems = stackItems;
      switch(instr->getOperandType())
      {
         case OP_TYPE_ADDR:
            instr->m_operand.m_addr = s.readUInt32B();
            break;
         case OP_TYPE_CONST:
            {
               int32_t idx = s.readInt32B();
               NXSL_Value *v = constants.get(idx);
               if (v == nullptr)
               {
                  _sntprintf(errMsg, errMsgSize, _T("Binary file read error (instruction %04X)"), code->m_instructionSet.size());
                  delete instr;
                  goto failure;
               }
               instr->m_operand.m_constant = code->createValue(v);
            }
            break;
         case OP_TYPE_IDENTIFIER:
            instr->m_operand.m_identifier = code->createIdentifier();
            instr->m_operand.m_identifier->length = s.readByte();
            if ((instr->m_operand.m_identifier->length == 0) || (instr->m_operand.m_identifier->length > MAX_IDENTIFIER_LENGTH))
            {
               _sntprintf(errMsg, errMsgSize, _T("Binary file read error (instruction %04X)"), code->m_instructionSet.size());
               delete instr;
               goto failure;
            }
            s.read(instr->m_operand.m_identifier->value, instr->m_operand.m_identifier->length);
            break;
         case OP_TYPE_INT32:
            instr->m_operand.m_valueInt32 = s.readInt32B();
            break;
         case OP_TYPE_INT64:
            instr->m_operand.m_valueInt64 = s.readInt64B();
            break;
         case OP_TYPE_UINT32:
            instr->m_operand.m_valueUInt32 = s.readUInt32B();
            break;
         case OP_TYPE_UINT64:
            instr->m_operand.m_valueUInt64 = s.readUInt64B();
            break;
         default: 
            break;
      }
   }

   // Load module list
   s.seek(header.moduleSectionOffset);
   while(!s.eos() && (s.pos() < header.functionSectionOffset))
   {
      TCHAR *name = s.readPStringW("UTF-8");
      if (name == nullptr)
      {
         _tcslcpy(errMsg, _T("Binary file read error (modules section)"), errMsgSize);
         goto failure;
      }

      NXSL_ModuleImport *module = new NXSL_ModuleImport();
      _tcslcpy(module->name, name, MAX_IDENTIFIER_LENGTH);
      MemFree(name);
      module->lineNumber = s.readInt32B();
      module->flags = s.readByte();

      p->m_requiredModules.add(module);
   }

   // Load function list
   s.seek(header.functionSectionOffset);
   while(!s.eos())
   {
      char *name = s.readPStringA();
      if (name == nullptr)
      {
         _tcslcpy(errMsg, _T("Binary file read error (functions section)"), errMsgSize);
         goto failure;
      }
      p->m_functions.add(NXSL_Function(name, s.readUInt32B()));
      MemFree(name);
   }

   for(int i = 0; i < constants.size(); i++)
      code->destroyValue(constants.get(i));

   // Location of function bodies is not known, so all code is processed as one scope
   code->m_variableSlotCount = NXSLAssignVariableSlots(&code->m_instructionSet, IntegerArray<uint32_t>());

   return p;

failure:
   for(int i = 0; i < constants.size(); i++)
      code->destroyValue(constants.get(i));

   delete p;
   return nullptr;
}
