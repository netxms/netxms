/*
** NetXMS - Network Management System
** NetXMS Scripting Language Interpreter
** Copyright (C) 2003-2022 Victor Kirhenshtein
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
** File: array.cpp
**
**/

#include "libnxsl.h"

/**
 * Create empty array
 */
NXSL_Array::NXSL_Array(NXSL_ValueManager *vm) : NXSL_HandleCountObject(vm)
{
   m_size = 0;
   m_allocated = 0;
   m_data = nullptr;
}

/**
 *  Create copy of given array
 */
NXSL_Array::NXSL_Array(const NXSL_Array& src) : NXSL_HandleCountObject(src.m_vm)
{
	m_size = m_allocated = src.m_size;
	if (m_size > 0)
	{
		m_data = MemAllocArrayNoInit<NXSL_ArrayElement>(m_size);
		for(int i = 0; i < m_size; i++)
		{
			m_data[i].index = src.m_data[i].index;
			m_data[i].value = m_vm->createValue(src.m_data[i].value);
		}
	}
	else
	{
		m_data = nullptr;
	}
}

/**
 * Create array populated with values from string list
 */
NXSL_Array::NXSL_Array(NXSL_ValueManager *vm, const StringList& values) : NXSL_HandleCountObject(vm)
{
	m_size = m_allocated = values.size();
	if (m_size > 0)
	{
      m_data = MemAllocArrayNoInit<NXSL_ArrayElement>(m_size);
		for(int i = 0; i < m_size; i++)
		{
			m_data[i].index = i;
			m_data[i].value = m_vm->createValue(values.get(i));
		}
	}
	else
	{
		m_data = nullptr;
	}
}

/**
 * Create array populated with values from string set
 */
NXSL_Array::NXSL_Array(NXSL_ValueManager *vm, const StringSet& values) : NXSL_HandleCountObject(vm)
{
   m_size = m_allocated = values.size();
   if (m_size > 0)
   {
      m_data = MemAllocArrayNoInit<NXSL_ArrayElement>(m_size);
      int index = 0;
      auto it = values.begin();
      while(it.hasNext())
      {
         m_data[index].index = index;
         m_data[index].value = m_vm->createValue(it.next());
         index++;
      }
   }
   else
   {
      m_data = nullptr;
   }
}

/**
 * Destructor
 */
NXSL_Array::~NXSL_Array()
{
   for(int i = 0; i < m_size; i++)
      m_vm->destroyValue(m_data[i].value);
   MemFree(m_data);
}

/**
 * Find internal position of first element with index equal to or greater than given. Returns array size if there is no such element.
 */
int NXSL_Array::findPosition(int index) const
{
   if ((m_size == 0) || (index > m_data[m_size - 1].index))
      return m_size;

   int64_t offset = static_cast<int64_t>(index) - m_data[0].index;
   if (offset <= 0)
      return 0;

   // Indexes are unique and sorted, so element cannot be located further than at given offset from first element,
   // and it is located exactly there if there are no gaps before it
   int high = (offset < m_size) ? static_cast<int>(offset) : m_size - 1;
   if (m_data[high].index == index)
      return high;

   int low = 1;
   while(low < high)
   {
      int mid = low + (high - low) / 2;
      if (m_data[mid].index < index)
         low = mid + 1;
      else
         high = mid;
   }
   return low;
}

/**
 * Insert new element at given internal position
 */
void NXSL_Array::insertAtPosition(int position, int index, NXSL_Value *value)
{
   if (m_size == m_allocated)
   {
      m_allocated = std::max(m_allocated * 2, 8);
      m_data = MemReallocArray(m_data, m_allocated);
   }
   if (position < m_size)
      memmove(&m_data[position + 1], &m_data[position], sizeof(NXSL_ArrayElement) * (m_size - position));
   m_data[position].index = index;
   m_data[position].value = value;
   m_size++;
}

/**
 * Get element by index
 */
NXSL_Value *NXSL_Array::get(int index) const
{
   int position = findPosition(index);
   return ((position < m_size) && (m_data[position].index == index)) ? m_data[position].value : nullptr;
}

/**
 * Get element by internal position (used by iterator)
 */
NXSL_Value *NXSL_Array::getByPosition(int position) const
{
   if ((position < 0) || (position >= m_size))
      return nullptr;
   return m_data[position].value;
}

/**
 * Get all elements as string list
 */
StringList NXSL_Array::toStringList() const
{
   StringList list;
   for(int i = 0; i < m_size; i++)
      list.add(m_data[i].value->getValueAsCString());
   return list;
}

/**
 * Get all elements as string list
 */
void NXSL_Array::toStringList(StringList *list) const
{
   for(int i = 0; i < m_size; i++)
      list->add(m_data[i].value->getValueAsCString());
}

/**
 * Get all elements as string set
 */
StringSet *NXSL_Array::toStringSet() const
{
   auto set = new StringSet();
   for(int i = 0; i < m_size; i++)
      set->add(m_data[i].value->getValueAsCString());
   return set;
}

/**
 * Get all elements as string set
 */
void NXSL_Array::toStringSet(StringSet *set) const
{
   for(int i = 0; i < m_size; i++)
      set->add(m_data[i].value->getValueAsCString());
}

/**
 * Set element
 */
void NXSL_Array::set(int index, NXSL_Value *value)
{
   int position = findPosition(index);
   if ((position < m_size) && (m_data[position].index == index))
   {
      m_vm->destroyValue(m_data[position].value);
      m_data[position].value = value;
   }
   else
   {
      insertAtPosition(position, index, value);
   }
   value->onVariableSet();
}

/**
 * Insert value into array
 */
void NXSL_Array::insert(int index, NXSL_Value *value)
{
   int position = findPosition(index);
   for(int i = position; i < m_size; i++)
      m_data[i].index++;
   insertAtPosition(position, index, value);
   value->onVariableSet();
}

/**
 * Remove value from array
 */
void NXSL_Array::remove(int index)
{
   if (m_size == 0)
      return;

   int i = m_size - 1;
   while((i >= 0) && (m_data[i].index > index))
   {
      m_data[i].index--;
      i--;
   }
   if ((i >= 0) && (m_data[i].index == index))
   {
      m_vm->destroyValue(m_data[i].value);
      m_size--;
      memmove(&m_data[i], &m_data[i + 1], sizeof(NXSL_ArrayElement) * (m_size - i));
   }
}

/**
 * Call method on array
 */
int NXSL_Array::callMethod(const NXSL_Identifier& name, int argc, NXSL_Value **argv, NXSL_Value **result)
{
   if (!strcmp(name.value, "append") || !strcmp(name.value, "push"))
   {
      if (argc != 1)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;
      append(m_vm->createValue(argv[0]));
      *result = m_vm->createValue(getMaxIndex());
   }
   else if (!strcmp(name.value, "appendAll"))
   {
      if (argc != 1)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      if (!argv[0]->isArray())
         return NXSL_ERR_NOT_ARRAY;

      NXSL_Array *a = argv[0]->getValueAsArray();
      int size = a->size();
      for(int i = 0; i < size; i++)
         append(m_vm->createValue(a->getByPosition(i)));
      *result = m_vm->createValue(getMaxIndex());
   }
   else if (!strcmp(name.value, "indexOf"))
   {
      if (argc != 1)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;
      NXSL_ArrayElement *e = find(argv[0]);
      *result = (e != nullptr) ? m_vm->createValue(e->index) : m_vm->createValue();
   }
   else if (!strcmp(name.value, "insert"))
   {
      if (argc != 2)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      if (!argv[0]->isInteger())
         return NXSL_ERR_NOT_INTEGER;

      insert(argv[0]->getValueAsInt32(), m_vm->createValue(argv[1]));
      *result = m_vm->createValue();
   }
   else if (!strcmp(name.value, "insertAll"))
   {
      if (argc != 2)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      if (!argv[0]->isInteger())
         return NXSL_ERR_NOT_INTEGER;

      if (!argv[1]->isArray())
         return NXSL_ERR_NOT_ARRAY;

      int index = argv[0]->getValueAsInt32();
      NXSL_Array *a = argv[1]->getValueAsArray();
      int size = a->size();

      // Source can be this array, so get all values before first insert
      Buffer<NXSL_Value*, 512> values(size);
      for(int i = 0; i < size; i++)
         values[i] = m_vm->createValue(a->getByPosition(i));
      for(int i = 0; i < size; i++)
         insert(index++, values[i]);
      *result = m_vm->createValue(getMaxIndex());
   }
   else if (!strcmp(name.value, "join"))
   {
      if (argc != 1)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      if (!argv[0]->isString())
         return NXSL_ERR_NOT_STRING;

      StringBuffer s;
      int rc = join(&s, argv[0]->getValueAsCString());
      if (rc != NXSL_ERR_SUCCESS)
         return rc;
      *result = m_vm->createValue(s);
   }
   else if (!strcmp(name.value, "pop"))
   {
      if (argc != 0)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      *result = (m_size > 0) ? m_data[--m_size].value : m_vm->createValue();
   }
   else if (!strcmp(name.value, "remove"))
   {
      if (argc != 1)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      if (!argv[0]->isInteger())
         return NXSL_ERR_NOT_INTEGER;

      remove(argv[0]->getValueAsInt32());
      *result = m_vm->createValue();
   }
   else
   {
      return NXSL_ERR_NO_SUCH_METHOD;
   }
   return 0;
}

/**
 * Check if given value is in array
 */
NXSL_ArrayElement *NXSL_Array::find(NXSL_Value *value) const
{
   for(int i = 0; i < m_size; i++)
   {
      NXSL_Value *curr = m_data[i].value;
      if ((curr->getDataType() == value->getDataType()) && curr->isNumeric())
      {
         if (curr->EQ(value))
            return &m_data[i];
      }
      else if (value->isInteger() && curr->isInteger())
      {
         if (value->getValueAsInt64() == curr->getValueAsInt64())
            return &m_data[i];
      }
      else if (value->isNumeric() && curr->isNumeric())
      {
         if (value->getValueAsReal() == curr->getValueAsReal())
            return &m_data[i];
      }
      else if (value->isString() && curr->isString())
      {
         uint32_t l1, l2;
         const TCHAR *s1 = value->getValueAsString(&l1);
         const TCHAR *s2 = curr->getValueAsString(&l2);
         if ((l1 == l2) && !memcmp(s1, s2, l1 * sizeof(TCHAR)))
            return &m_data[i];
      }
      else if (value->isNull() && curr->isNull())
      {
         return &m_data[i];
      }
   }
   return nullptr;
}

/**
 * Convert array to string in form [e1, e2, ...] (recursively for array and hash map values)
 */
void NXSL_Array::toString(StringBuffer *stringBuffer) const
{
   stringBuffer->append(_T("["));
   for(int i = 0; i < m_size; i++)
   {
      if (i > 0)
         stringBuffer->append(_T(", "));
      NXSL_Value *e = m_data[i].value;
      if (e->isArray())
      {
         e->getValueAsArray()->toString(stringBuffer);
      }
      else if (e->isHashMap())
      {
         e->getValueAsHashMap()->toString(stringBuffer);
      }
      else
      {
         stringBuffer->append(e->getValueAsCString());
      }
   }
   stringBuffer->append(_T("]"));
}

/**
 * Join array elements into string using given separator. Nested arrays and hash maps are not supported.
 */
int NXSL_Array::join(StringBuffer *stringBuffer, const TCHAR *separator) const
{
   for(int i = 0; i < m_size; i++)
   {
      NXSL_Value *e = m_data[i].value;
      if (e->isArray() || e->isHashMap())
         return NXSL_ERR_TYPE_CAST;
      if (i > 0)
         stringBuffer->append(separator);
      stringBuffer->append(e->getValueAsCString());
   }
   return NXSL_ERR_SUCCESS;
}
