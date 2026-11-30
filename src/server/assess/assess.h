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
** File: assess.h
**
**/

#ifndef _assess_h_
#define _assess_h_

#include <nms_core.h>
#include <nxmodule.h>
#include "evaluator.h"

#define DEBUG_TAG_ASSESS   L"assess"

/**
 * Server component ID reported to clients when module is loaded
 */
#define ASSESSMENT_COMPONENT   L"ASSESS"

/**
 * Assessment subject backed by server object
 */
class ObjectSubject : public AssessmentSubject
{
private:
   shared_ptr<NetObj> m_object;

public:
   ObjectSubject(const shared_ptr<NetObj>& object) : m_object(object) { }

   virtual StructArray<FirmwareInfo> getFirmware() const override;
   virtual AttributeState getAttribute(const wchar_t *name, StringBuffer *value) const override;
   virtual ConfigState getConfiguration(ConfigSource source, ConfigSnapshot *snapshot) const override;
   virtual ScriptOutcome runScript(const wchar_t *name, StringBuffer *errorText) const override;
};

#endif
