/*
** NetXMS - Network Management System
** Utility Library
** Copyright (C) 2003-2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published
** by the Free Software Foundation; either version 3 of the License, or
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
** File: debug_tag_tree.cpp
**
**/

#include "libnetxms.h"
#include "debug_tag_tree.h"

/**
 * Create empty tree node
 */
DebugTagTreeNode::DebugTagTreeNode()
{
   m_value = NULL;
   m_direct = false;
   m_directLevel = 0;
   m_wildcard = true;
   m_wildcardLevel = 0;
   m_children = new StringObjectMap<DebugTagTreeNode>(Ownership::True);
}

/**
 * Create new tree node
 */
DebugTagTreeNode::DebugTagTreeNode(const TCHAR *value, size_t len)
{
   m_value = (TCHAR *)malloc(sizeof(TCHAR) * ((int)len + 1));
   memcpy(m_value, value, sizeof(TCHAR) * (int)len);
   m_value[len] = 0;
   m_direct = false;
   m_directLevel = 0;
   m_wildcard = false;
   m_wildcardLevel = 0;
   m_children = new StringObjectMap<DebugTagTreeNode>(Ownership::True);
}

/**
 * Get debug level from tree node, returns longest match (recursive). If objectSuffix is true, last element of the tag
 * is an object ID, and level set directly on the tag without it is used when neither object specific tag nor wildcard
 * matches.
 */
int DebugTagTreeNode::getDebugLevel(const TCHAR *tag, bool objectSuffix) const
{
   if (tag == nullptr)
   {
      if (m_direct)
         return m_directLevel;
      if (m_wildcard)
         return m_wildcardLevel;
      return -1;
   }

   int result = -1;
   const TCHAR *ptr = _tcschr(tag, _T('.'));
   size_t len = (ptr == NULL) ? _tcslen(tag) : (ptr - tag);

   DebugTagTreeNode *child = m_children->get(tag, len);
   if (child != NULL)
      result = child->getDebugLevel((ptr != NULL) ? ptr + 1 : NULL, objectSuffix);

   if ((result == -1) && m_wildcard)
      return m_wildcardLevel;

   // Remaining part of the tag is object ID
   if ((result == -1) && objectSuffix && (ptr == NULL) && m_direct)
      return m_directLevel;

   return result;
}

/**
 * Add new tree node to its children and grand children etc... (recursive)
 */
void DebugTagTreeNode::add(const TCHAR *tag, int level, bool replace)
{
   if ((tag != nullptr) && !_tcscmp(tag, _T("*")))
   {
      if (!m_wildcard)
      {
         m_wildcard = true;
         m_wildcardLevel = level;
      }
      else if (replace)
      {
         m_wildcardLevel = level;
      }
      return;
   }

   const TCHAR *ptr = (tag == nullptr) ? nullptr : _tcschr(tag, _T('.'));

   if (tag == nullptr)
   {
      if (!m_direct)
      {
         m_direct = true;
         m_directLevel = level;
      }
      else if (replace)
      {
         m_directLevel = level;
      }
      return;
   }

   size_t len = (ptr == nullptr) ? _tcslen(tag) : (ptr - tag);
   DebugTagTreeNode *child = m_children->get(tag, len);
   if (child == nullptr)
   {
      child = new DebugTagTreeNode(tag, len);
      m_children->set(child->getValue(), child);
   }
   child->add((ptr != nullptr) ? ptr + 1 : nullptr, level, replace);
}

/**
 * Remove entry from child list (recursive)
 */
bool DebugTagTreeNode::remove(const TCHAR *tag)
{
   if (tag != nullptr)
   {
      if (!_tcscmp(tag, _T("*")))
      {
         m_wildcard = false;
         m_wildcardLevel = 0;
      }
      else
      {
         const TCHAR *ptr = _tcschr(tag, _T('.'));
         size_t len = (ptr == nullptr) ? _tcslen(tag) : (ptr - tag);

         DebugTagTreeNode *child = m_children->get(tag, len);
         if ((child != nullptr) && child->remove((ptr != nullptr) ? ptr + 1 : nullptr))
         {
            m_children->remove(child->getValue());
         }
      }
   }
   else
   {
      m_direct = false;
      m_directLevel = 0;
   }

   return (m_children->size() == 0) && !m_wildcard;
}

/**
 * Get all tags under this node
 */
void DebugTagTreeNode::getAllTags(const TCHAR *prefix, ObjectArray<DebugTagInfo> *tags) const
{
   TCHAR name[1024];
   _tcslcpy(name, prefix, 1024);
   if (*prefix != 0)
      _tcslcat(name, _T("."), 1024);
   size_t l = _tcslen(name);
   StructArray<KeyValuePair<DebugTagTreeNode>> *c = m_children->toArray();
   for(int i = 0; i < c->size(); i++)
   {
      KeyValuePair<DebugTagTreeNode> *p = c->get(i);
      _tcslcpy(&name[l], p->key, 1024 - l);
      const DebugTagTreeNode *n = p->value;
      if (n->m_direct)
      {
         tags->add(new DebugTagInfo(name, n->m_directLevel));
      }
      if (n->m_wildcard)
      {
         _tcslcat(name, _T(".*"), 1024);
         tags->add(new DebugTagInfo(name, n->m_wildcardLevel));
         _tcslcpy(&name[l], p->key, 1024 - l);
      }
      n->getAllTags(name, tags);
   }
   delete c;
}

/**
 * Get debug level from tree, returns longest match (recursive)
 */
int DebugTagTree::getDebugLevel(const TCHAR *tags)
{
   int result;
   if (tags == nullptr)
   {
      result = m_root->getWildcardDebugLevel();
   }
   else
   {
      result = m_root->getDebugLevel(tags, false);
      if (result == -1)
         result = 0;
   }
   return result;
}

/**
 * Get debug level from tree for tag with object ID as last element. Level set on tag without object ID applies
 * unless there is more specific match (for given object ID or for all object IDs with tag.*).
 */
int DebugTagTree::getObjectDebugLevel(const TCHAR *tags)
{
   int result = m_root->getDebugLevel(tags, true);
   return (result == -1) ? 0 : result;
}

/**
 * Get all configured tags
 */
ObjectArray<DebugTagInfo> *DebugTagTree::getAllTags()
{
   ObjectArray<DebugTagInfo> *tags = new ObjectArray<DebugTagInfo>(64, 64, Ownership::True);
   m_root->getAllTags(_T(""), tags);
   return tags;
}
