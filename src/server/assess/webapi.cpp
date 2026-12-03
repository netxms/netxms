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
** File: webapi.cpp
**
**/

#include "assess.h"

/**
 * Create JSON object for finding
 */
static json_t *FindingToJson(const FindingDetails& d)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(d.finding.id));
   json_object_set_new(json, "objectId", json_integer(d.finding.objectId));
   json_object_set_new(json, "componentIndex", json_integer(d.finding.componentIndex));
   json_object_set_new(json, "sourceType", json_string_t(FindingSourceTypeName(d.finding.sourceType)));
   json_object_set_new(json, "sourceId", json_string_t(d.finding.sourceId));
   json_object_set_new(json, "sourceSubId", json_string_t(d.finding.sourceSubId));
   json_object_set_new(json, "title", json_string_t(d.title));
   json_object_set_new(json, "state", json_string_t(FindingStateName(d.state)));
   json_object_set_new(json, "result", json_string_t(FindingResultName(d.finding.result)));
   json_object_set_new(json, "reason", d.reason.isEmpty() ? json_null() : json_string_t(d.reason));
   json_object_set_new(json, "severity", json_string(PolicySeverityName(d.finding.severity)));

   json_error_t error;
   json_t *evidence = json_loads(d.finding.evidence.c_str(), 0, &error);
   json_object_set_new(json, "evidence", (evidence != nullptr) ? evidence : json_array());

   json_object_set_new(json, "firstSeen", json_time_string(d.finding.firstSeen));
   json_object_set_new(json, "lastChanged", json_time_string(d.finding.lastChanged));
   json_object_set_new(json, "lastEvaluated", json_time_string(d.finding.lastEvaluated));

   if (d.suppressionDefined)
   {
      json_t *suppression = json_object();
      json_object_set_new(suppression, "userId", json_integer(d.suppressionUserId));
      json_object_set_new(suppression, "time", json_time_string(d.suppressionTime));
      json_object_set_new(suppression, "comments", json_string_t(d.suppressionComments));
      json_object_set_new(json, "suppression", suppression);
   }
   else
   {
      json_object_set_new(json, "suppression", json_null());
   }
   return json;
}

/**
 * Create JSON object for policy
 */
static json_t *PolicyToJson(const Policy& policy, const PolicyFindingCounts *counts)
{
   static const PolicyFindingCounts noFindings;
   if (counts == nullptr)
      counts = &noFindings;

   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(policy.getId()));
   json_object_set_new(json, "enabled", json_boolean(policy.isEnabled()));
   json_object_set(json, "definition", policy.getDefinition().getJson());

   json_t *assignments = json_array();
   for(int i = 0; i < policy.getAssignments().size(); i++)
   {
      const PolicyAssignment *a = policy.getAssignments().get(i);
      json_t *assignment = json_object();
      json_object_set_new(assignment, "id", json_integer(a->id));
      json_object_set(assignment, "selection", a->selectionJson);
      json_object_set_new(assignment, "severityOverride", (a->severityOverride != -1) ? json_string(PolicySeverityName(a->severityOverride)) : json_null());
      json_object_set_new(assignment, "enabled", json_boolean(a->enabled));
      json_object_set_new(assignment, "createdBy", json_integer(a->createdBy));
      json_array_append_new(assignments, assignment);
   }
   json_object_set_new(json, "assignments", assignments);

   json_t *findings = json_object();
   json_object_set_new(findings, "total", json_integer(counts->total));
   json_object_set_new(findings, "compliant", json_integer(counts->compliant));
   json_object_set_new(findings, "violations", json_integer(counts->violations));
   json_object_set_new(findings, "notAssessable", json_integer(counts->notAssessable));
   json_object_set_new(findings, "suppressed", json_integer(counts->suppressed));
   json_object_set_new(json, "findings", findings);
   return json;
}

/**
 * Handler for GET /v1/objects/:object-id/assessment-findings
 */
static int H_ObjectFindings(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object == nullptr) || object->isDeleted())
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   ObjectArray<FindingDetails> details(0, 32, Ownership::True);
   if (!LoadObjectFindingDetails(objectId, &details))
      return 500;

   json_t *output = json_array();
   for(int i = 0; i < details.size(); i++)
      json_array_append_new(output, FindingToJson(*details.get(i)));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/compliance-policies
 */
static int H_Policies(Context *context)
{
   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(&counts))
      return 500;

   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   json_t *output = json_array();
   for(int i = 0; i < policies->size(); i++)
      json_array_append_new(output, PolicyToJson(*policies->get(i), counts.get(policies->get(i)->getId())));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/compliance-policies/:policy-id
 */
static int H_PolicyDetails(Context *context)
{
   shared_ptr<Policy> policy = FindPolicy(context->getPlaceholderValue(L"policy-id"));
   if (policy == nullptr)
      return 404;

   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(&counts))
      return 500;

   json_t *output = PolicyToJson(*policy, counts.get(policy->getId()));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/compliance-policies/:policy-id/findings
 */
static int H_PolicyFindings(Context *context)
{
   shared_ptr<Policy> policy = FindPolicy(context->getPlaceholderValue(L"policy-id"));
   if (policy == nullptr)
      return 404;

   ObjectArray<FindingDetails> details(0, 256, Ownership::True);
   if (!LoadPolicyFindingDetails(policy->getId(), &details))
      return 500;

   // Findings of objects that are not accessible by the user are left out
   json_t *output = json_array();
   for(int i = 0; i < details.size(); i++)
   {
      const FindingDetails *d = details.get(i);
      shared_ptr<NetObj> object = FindObjectById(d->finding.objectId);
      if ((object != nullptr) && object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
         json_array_append_new(output, FindingToJson(*d));
   }
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Register read-only WebAPI routes
 */
void RegisterWebAPIRoutes()
{
   RouteBuilder("v1/objects/:object-id/assessment-findings")
      .GET(H_ObjectFindings)
      .build();

   RouteBuilder("v1/compliance-policies")
      .GET(H_Policies)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id")
      .GET(H_PolicyDetails)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id/findings")
      .GET(H_PolicyFindings)
      .build();
}
