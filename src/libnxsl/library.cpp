/*
** NetXMS - Network Management System
** NetXMS Scripting Language Interpreter
** Copyright (C) 2003-2025 Raden Solutions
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
** File: library.cpp
**
**/

#include "libnxsl.h"

/**
 * Constructor
 */
NXSL_Library::NXSL_Library() : m_scripts(16, 16)
{
}

/**
 * Get index of first script with given name (-1 if there is no such script). Should be called with lock held.
 */
int NXSL_Library::indexOf(const TCHAR *name) const
{
   for(int i = 0; i < m_scripts.size(); i++)
      if (!_tcsicmp(m_scripts.get(i)->getName(), name))
         return i;
   return -1;
}

/**
 * Get index of script with given ID (-1 if there is no such script). Should be called with lock held.
 */
int NXSL_Library::indexOf(uint32_t id) const
{
   for(int i = 0; i < m_scripts.size(); i++)
      if (m_scripts.get(i)->getId() == id)
         return i;
   return -1;
}

/**
 * Delete script at given position in script list. Should be called with write lock held.
 */
void NXSL_Library::deleteInternal(int index)
{
   bool stdlib = (m_scripts.get(index) == m_stdlib.get());
   m_scripts.remove(index);
   if (stdlib)
   {
      int i = indexOf(NXSL_STDLIB_NAME);
      m_stdlib = (i != -1) ? m_scripts.getShared(i) : shared_ptr<NXSL_LibraryScript>();
   }
}

/**
 * Add script to library. Script with same ID, if library has one, is removed from library.
 */
void NXSL_Library::addScript(const shared_ptr<NXSL_LibraryScript>& script)
{
   m_lock.writeLock();
   int index = indexOf(script->getId());
   if (index != -1)
      deleteInternal(index);
   m_scripts.add(script);
   if ((m_stdlib == nullptr) && !_tcsicmp(script->getName(), NXSL_STDLIB_NAME))
      m_stdlib = script;
   m_lock.unlock();
}

/**
 * Replace all scripts in library with given set of scripts
 */
void NXSL_Library::setScripts(const SharedObjectArray<NXSL_LibraryScript>& scripts)
{
   m_lock.writeLock();
   m_scripts.clear();
   m_scripts.addAll(scripts);
   int index = indexOf(NXSL_STDLIB_NAME);
   m_stdlib = (index != -1) ? m_scripts.getShared(index) : shared_ptr<NXSL_LibraryScript>();
   m_lock.unlock();
}

/**
 * Delete script by name
 */
void NXSL_Library::deleteScript(const TCHAR *name)
{
   m_lock.writeLock();
   int index = indexOf(name);
   if (index != -1)
      deleteInternal(index);
   m_lock.unlock();
}

/**
 * Delete script by id
 */
void NXSL_Library::deleteScript(uint32_t id)
{
   m_lock.writeLock();
   int index = indexOf(id);
   if (index != -1)
      deleteInternal(index);
   m_lock.unlock();
}

/**
 * Find compiled NXSL program by name. Returned pointer keeps library script that owns the program.
 */
shared_ptr<NXSL_Program> NXSL_Library::findNxslProgram(const TCHAR *name) const
{
   shared_ptr<NXSL_Program> program;
   m_lock.readLock();
   int index = indexOf(name);
   if ((index != -1) && m_scripts.get(index)->isValid())
      program = shared_ptr<NXSL_Program>(m_scripts.getShared(index), m_scripts.get(index)->getProgram());
   m_lock.unlock();
   return program;
}

/**
 * Get compiled NXSL program that is loaded into every VM as module "stdlib" (program of first script with
 * that name, null if that script is not valid). Returned pointer keeps library script that owns the program.
 */
shared_ptr<NXSL_Program> NXSL_Library::getStdlib() const
{
   shared_ptr<NXSL_Program> program;
   m_lock.readLock();
   if ((m_stdlib != nullptr) && m_stdlib->isValid())
      program = shared_ptr<NXSL_Program>(m_stdlib, m_stdlib->getProgram());
   m_lock.unlock();
   return program;
}

/**
 * Find script object by ID
 */
shared_ptr<NXSL_LibraryScript> NXSL_Library::findScript(uint32_t id) const
{
   shared_ptr<NXSL_LibraryScript> script;
   m_lock.readLock();
   int index = indexOf(id);
   if (index != -1)
      script = m_scripts.getShared(index);
   m_lock.unlock();
   return script;
}

/**
 * Find script by name
 */
shared_ptr<NXSL_LibraryScript> NXSL_Library::findScript(const TCHAR *name) const
{
   shared_ptr<NXSL_LibraryScript> script;
   m_lock.readLock();
   int index = indexOf(name);
   if (index != -1)
      script = m_scripts.getShared(index);
   m_lock.unlock();
   return script;
}

/**
 * Call given function for each script in library. Library is locked for the time of the call, so function
 * should not call methods of the library.
 */
void NXSL_Library::forEach(std::function<void (const shared_ptr<NXSL_LibraryScript>&)> callback) const
{
   m_lock.readLock();
   for(int i = 0; i < m_scripts.size(); i++)
      callback(m_scripts.getShared(i));
   m_lock.unlock();
}

/**
 * Create ready to run VM for given script using provided environment creator and script validator.
 * Library is not locked while VM is being created.
 * VM must be deleted by caller when no longer needed.
 */
ScriptVMHandle NXSL_Library::createVM(const TCHAR *name, std::function<NXSL_Environment *()> environmentCreator, std::function<ScriptVMFailureReason (NXSL_LibraryScript*)> scriptValidator) const
{
   shared_ptr<NXSL_LibraryScript> script = findScript(name);
   if (script == nullptr)
      return ScriptVMHandle(ScriptVMFailureReason::SCRIPT_NOT_FOUND);

   if (!script->isValid())
      return ScriptVMHandle(ScriptVMFailureReason::SCRIPT_VALIDATION_ERROR);

   ScriptVMFailureReason reason = (scriptValidator != nullptr) ? scriptValidator(script.get()) : ScriptVMFailureReason::SUCCESS;
   if (reason != ScriptVMFailureReason::SUCCESS)
      return ScriptVMHandle(reason);

   NXSL_VM *vm = new NXSL_VM(environmentCreator());
   if (!vm->load(script->getProgram()))
   {
      delete vm;
      return ScriptVMHandle(ScriptVMFailureReason::SCRIPT_LOAD_ERROR);
   }
   return ScriptVMHandle(vm);
}

/**
 * Create ready to run VM for given script. Library is not locked while VM is being created.
 * VM must be deleted by caller when no longer needed. Environment is deleted if VM cannot be created.
 */
NXSL_VM *NXSL_Library::createVM(const TCHAR *name, NXSL_Environment *env) const
{
   shared_ptr<NXSL_Program> program = findNxslProgram(name);
   if (program == nullptr)
   {
      delete env;
      return nullptr;
   }

   NXSL_VM *vm = new NXSL_VM(env);
   if (!vm->load(program.get()))
   {
      delete vm;
      vm = nullptr;
   }
   return vm;
}

/**
 * Get script dependencies
 */
StringList *NXSL_Library::getScriptDependencies(const TCHAR *name) const
{
   shared_ptr<NXSL_Program> program = findNxslProgram(name);
   return (program != nullptr) ? program->getRequiredModules() : nullptr;
}

/**
 * Fill message with script library
 */
void NXSL_Library::fillMessage(NXCPMessage *msg) const
{
   m_lock.readLock();
   msg->setField(VID_NUM_SCRIPTS, m_scripts.size());
   uint32_t fieldId = VID_SCRIPT_LIST_BASE;
   for(int i = 0; i < m_scripts.size(); i++, fieldId += 2)
   {
      m_scripts.get(i)->fillMessage(msg, fieldId);
   }
   m_lock.unlock();
}

/**
 * Create empty NXSL Script
 */
NXSL_LibraryScript::NXSL_LibraryScript()
{
   m_id = 0;
   _tcslcpy(m_name, _T(""), 1);
   m_source = nullptr;
   m_program = new NXSL_Program();
}

/**
 * Create NXSL Script
 */
NXSL_LibraryScript::NXSL_LibraryScript(uint32_t id, uuid guid, const TCHAR *name, TCHAR *source, NXSL_Environment *env)
{
   m_id = id;
   m_guid = guid;
   _tcslcpy(m_name, name, 1024);
   m_source = source;
   m_program = NXSLCompile(m_source, env, &m_diag);
}

/**
 * NXSL Script destructor
 */
NXSL_LibraryScript::~NXSL_LibraryScript()
{
   MemFree(m_source);
   delete m_program;
}

/**
 * Fill message with script id and name for list
 */
void NXSL_LibraryScript::fillMessage(NXCPMessage *msg, uint32_t base) const
{
   msg->setField(base, m_id);
   msg->setField(base + 1, m_name);
}

/**
 * Fill message with script data
 */
void NXSL_LibraryScript::fillMessage(NXCPMessage *msg) const
{
   msg->setField(VID_SCRIPT_ID, m_id);
   msg->setField(VID_NAME, m_name);
   msg->setField(VID_SCRIPT_CODE, m_source);
}
