/* 
** NetXMS - Network Management System
** NetXMS Scripting Language Interpreter
** Copyright (C) 2003-2021 Victor Kirhenshtein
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
** File: variable.cpp
**
**/

#include "libnxsl.h"

/**
 * Create variable with NULL value
 */
NXSL_Variable::NXSL_Variable(NXSL_VM *vm, const NXSL_Identifier& name) : NXSL_RuntimeObject(vm), m_name(name)
{
   m_value = vm->createValue();    // Create NULL value
   m_value->onVariableSet();
	m_constant = false;
}

/**
 * Create variable with given value
 */
NXSL_Variable::NXSL_Variable(NXSL_VM *vm, const NXSL_Identifier& name, NXSL_Value *value, bool constant) : NXSL_RuntimeObject(vm), m_name(name)
{
   if (value->isValidForVariableStorage())
   {
      m_value = value;
   }
   else
   {
      m_value = vm->createValue(value);
      vm->destroyValue(value);
   }
   m_value->onVariableSet();
	m_constant = constant;
}

/**
 * Variable destructor
 */
NXSL_Variable::~NXSL_Variable()
{
   m_vm->destroyValue(m_value);
}

/**
 * Calculate hash of variable name (FNV-1a)
 */
static inline uint32_t HashIdentifier(const NXSL_Identifier& name)
{
   uint32_t h = 2166136261u;
   for(int i = 0; i < name.length; i++)
      h = (h ^ static_cast<BYTE>(name.value[i])) * 16777619u;
   return h;
}

/**
 * Put variable into hash index. Variable replaces variable with same name that is already in the index,
 * so most recently created variable is the one found by name.
 */
static inline void AddToIndex(NXSL_Variable **index, uint32_t indexSize, NXSL_Variable *v)
{
   uint32_t mask = indexSize - 1;
   uint32_t i = HashIdentifier(v->getName()) & mask;
   while((index[i] != nullptr) && !index[i]->getName().equals(v->getName()))
      i = (i + 1) & mask;
   index[i] = v;
}

/**
 * Create new variable system
 */
NXSL_VariableSystem::NXSL_VariableSystem(NXSL_VM *vm, NXSL_VariableSystemType type) : NXSL_RuntimeObject(vm), m_pool(4096)
{
   m_type = type;
   m_count = 0;
   m_capacity = NXSL_VS_INLINE_VARIABLES;
   m_inlineUsed = 0;
   m_variables = m_inlineVariableList;
   m_index = nullptr;
   m_indexSize = 0;
   m_restorePointCount = 0;
   m_restorePointCapacity = NXSL_VS_INLINE_RESTORE_POINTS;
   m_restorePoints = m_inlineRestorePoints;
   m_base = nullptr;
}

/**
 * Clone existing variable system
 */
NXSL_VariableSystem::NXSL_VariableSystem(NXSL_VM *vm, const NXSL_VariableSystem *src) : NXSL_VariableSystem(vm, src->m_type)
{
   for(int i = 0; i < src->m_count; i++)
   {
      NXSL_Variable *v = src->m_variables[i];
      create(v->getName(), vm->createValue(v->getValue()));
   }
}

/**
 * Variable system destructor
 */
NXSL_VariableSystem::~NXSL_VariableSystem()
{
   clear();
   if (m_variables != m_inlineVariableList)
      MemFree(m_variables);
   for(int i = 0; i < m_restorePointCount; i++)
      m_vm->destroyIdentifier(m_restorePoints[i].identifier);
   if (m_restorePoints != m_inlineRestorePoints)
      MemFree(m_restorePoints);
}

/**
 * Clear variable system (destroy all variables and detach from base variable system without copying variables from it)
 */
void NXSL_VariableSystem::clear()
{
   for(int i = 0; i < m_count; i++)
      m_variables[i]->~NXSL_Variable();
   m_count = 0;
   m_inlineUsed = 0;
   MemFreeAndNull(m_index);
   m_indexSize = 0;
   m_pool.clear();
   m_base = nullptr;
}

/**
 * Create copy of variable from base variable system. Returns nullptr if there is no such variable in the base.
 */
NXSL_Variable *NXSL_VariableSystem::copyFromBase(const NXSL_Identifier& name)
{
   NXSL_Variable *v = m_base->find(name);
   return (v != nullptr) ? create(v->getName(), m_vm->createValue(v->getValue())) : nullptr;
}

/**
 * Detach from base variable system. Copies of all variables from the base that were not copied yet are created
 * in this variable system, so that set of variables that can be found does not change.
 */
void NXSL_VariableSystem::detachFromBase()
{
   if (m_base == nullptr)
      return;

   NXSL_VariableSystem *base = m_base;
   m_base = nullptr;
   for(int i = 0; i < base->m_count; i++)
   {
      NXSL_Variable *v = base->m_variables[i];
      // Second check skips variable hidden by more recently created variable with same name
      if ((find(v->getName()) == nullptr) && (base->find(v->getName()) == v))
         create(v->getName(), m_vm->createValue(v->getValue()));
   }
}

/**
 * Build hash index for current set of variables
 */
void NXSL_VariableSystem::buildIndex()
{
   uint32_t size = 64;
   while(size < static_cast<uint32_t>(m_count) * 4)
      size *= 2;

   MemFree(m_index);
   m_index = MemAllocArray<NXSL_Variable*>(size);
   m_indexSize = size;
   for(int i = 0; i < m_count; i++)
      AddToIndex(m_index, m_indexSize, m_variables[i]);
}

/**
 * Merge with another variable system
 */
void NXSL_VariableSystem::merge(NXSL_VariableSystem *src, bool overwrite)
{
   for(int i = 0; i < src->m_count; i++)
   {
      NXSL_Variable *var = src->m_variables[i];
      NXSL_Variable *targetVar = find(var->getName());
      if (targetVar == nullptr)
      {
         create(var->getName(), m_vm->createValue(var->getValue()));
      }
      else if (overwrite)
      {
         targetVar->setValue(m_vm->createValue(var->getValue()));
      }
   }
}

/**
 * Callback for adding variables
 */
static EnumerationCallbackResult AddVariableCallback(const void *key, void *value, void *data)
{
   if (static_cast<NXSL_VariableSystem*>(data)->find(*static_cast<const NXSL_Identifier*>(key)) == nullptr)
   {
      static_cast<NXSL_VariableSystem*>(data)->create(*static_cast<const NXSL_Identifier*>(key),
               static_cast<NXSL_VariableSystem*>(data)->vm()->createValue(static_cast<NXSL_Value*>(value)));
   }
   return _CONTINUE;
}

/**
 * Add all values from given map
 */
void NXSL_VariableSystem::addAll(const NXSL_ValueHashMap<NXSL_Identifier>& src)
{
   src.forEach(AddVariableCallback, this);
}

/**
 * Find variable by name. If there are variables with same name, most recently created one is returned.
 * Variable that is found only in base variable system is copied from there.
 */
NXSL_Variable *NXSL_VariableSystem::find(const NXSL_Identifier& name)
{
   if (m_index != nullptr)
   {
      uint32_t mask = m_indexSize - 1;
      for(uint32_t i = HashIdentifier(name) & mask; m_index[i] != nullptr; i = (i + 1) & mask)
      {
         if (m_index[i]->m_name.equals(name))
            return m_index[i];
      }
   }
   else
   {
      for(int i = m_count - 1; i >= 0; i--)
      {
         NXSL_Variable *v = m_variables[i];
         if ((v->m_name.length == name.length) && (v->m_name.value[0] == name.value[0]) && !memcmp(v->m_name.value, name.value, name.length))
            return v;
      }
   }
   return (m_base != nullptr) ? copyFromBase(name) : nullptr;
}

/**
 * Create variable
 */
NXSL_Variable *NXSL_VariableSystem::create(const NXSL_Identifier& name, NXSL_Value *value)
{
   void *p;
   if (m_inlineUsed < NXSL_VS_INLINE_VARIABLES)
      p = &m_inlineVariables[sizeof(NXSL_Variable) * m_inlineUsed++];
   else
      p = m_pool.allocate(sizeof(NXSL_Variable));
   NXSL_Variable *v = new (p) NXSL_Variable(m_vm, name, (value != nullptr) ? value : m_vm->createValue(), isConstant());

   if (m_count == m_capacity)
   {
      m_capacity *= 2;
      if (m_variables == m_inlineVariableList)
      {
         m_variables = MemAllocArrayNoInit<NXSL_Variable*>(m_capacity);
         memcpy(m_variables, m_inlineVariableList, sizeof(NXSL_Variable*) * m_count);
      }
      else
      {
         m_variables = MemReallocArray(m_variables, m_capacity);
      }
   }
   m_variables[m_count++] = v;

   if (m_index != nullptr)
   {
      if (static_cast<uint32_t>(m_count) * 2 > m_indexSize)
         buildIndex();
      else
         AddToIndex(m_index, m_indexSize, v);
   }
   else if (m_count > NXSL_VS_LINEAR_SEARCH_LIMIT)
   {
      buildIndex();
   }
   return v;
}

/**
 * Remove variable. Variable system is detached from base variable system, because variable
 * with given name would be found there again otherwise.
 */
void NXSL_VariableSystem::remove(const NXSL_Identifier& name)
{
   detachFromBase();

   NXSL_Variable *v = find(name);
   if (v == nullptr)
      return;

   int i = m_count - 1;
   while(m_variables[i] != v)
      i--;
   m_count--;
   memmove(&m_variables[i], &m_variables[i + 1], sizeof(NXSL_Variable*) * (m_count - i));
   v->~NXSL_Variable();

   if (m_index != nullptr)
      buildIndex();
}

/**
 * Create restore point for variable reference
 */
bool NXSL_VariableSystem::createVariableReferenceRestorePoint(uint32_t addr, NXSL_Identifier *identifier)
{
   if ((m_restorePointCount >= MAX_VREF_RESTORE_POINTS) || (m_type == NXSL_VariableSystemType::CONTEXT))
      return false;

   if (m_restorePointCount == m_restorePointCapacity)
   {
      m_restorePointCapacity = std::min(m_restorePointCapacity * 2, MAX_VREF_RESTORE_POINTS);
      if (m_restorePoints == m_inlineRestorePoints)
      {
         m_restorePoints = MemAllocArrayNoInit<VREF_RESTORE_POINT>(m_restorePointCapacity);
         memcpy(m_restorePoints, m_inlineRestorePoints, sizeof(VREF_RESTORE_POINT) * m_restorePointCount);
      }
      else
      {
         m_restorePoints = MemReallocArray(m_restorePoints, m_restorePointCapacity);
      }
   }

   m_restorePoints[m_restorePointCount].addr = addr;
   m_restorePoints[m_restorePointCount].identifier = identifier;
   m_restorePointCount++;
   return true;
}

/**
 * Restore saved variable references
 */
void NXSL_VariableSystem::restoreVariableReferences(StructArray<NXSL_Instruction> *instructions)
{
   for(int i = 0; i < m_restorePointCount; i++)
      instructions->get(m_restorePoints[i].addr)->restoreVariableReference(m_restorePoints[i].identifier);
   m_restorePointCount = 0;
}

/**
 * Enumerate all variables
 */
void NXSL_VariableSystem::forEach(void (*callback)(const NXSL_Identifier&, NXSL_Value*, void*), void *context) const
{
   for(int i = 0; i < m_count; i++)
      callback(m_variables[i]->getName(), m_variables[i]->getValue(), context);
}

/**
 * Enumerate all variables
 */
void NXSL_VariableSystem::forEach(std::function<void (const NXSL_Identifier&, NXSL_Value*)> callback) const
{
   for(int i = 0; i < m_count; i++)
      callback(m_variables[i]->getName(), m_variables[i]->getValue());
}

/**
 * Dump all variables
 */
void NXSL_VariableSystem::dump(FILE *fp) const
{
   for(int i = 0; i < m_count; i++)
      _ftprintf(fp, _T("   %-16hs = \"%s\"\n"), m_variables[i]->getName().value, m_variables[i]->getValue()->getValueAsCString());
}
