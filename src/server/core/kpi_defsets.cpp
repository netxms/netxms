/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: kpi_defsets.cpp
**
**/

#include "nxcore.h"
#include <cmath>

#define DEBUG_TAG L"kpi.derive"

/**
 * Names of regulatory quantities (index = RegQuantity)
 */
static const wchar_t *s_quantityNames[REG_QUANTITY_COUNT] =
{
   L"EDC", L"EIT", L"WIN", L"WIN_FRE", L"REUSE", L"ERES_OS", L"ERES_PPA", L"ERES_GOO", L"ERES_TOT",
   L"ENUC_OS", L"ENUC_PPA", L"ENUC_GOO", L"ELE_TOT", L"ERES_PPA_NC", L"ERES_GOO_NC", L"ENUC_PPA_NC", L"ENUC_GOO_NC"
};

/**
 * Names of KPI (index = KpiId)
 */
static const wchar_t *s_kpiNames[KPI_COUNT] = { L"PUE", L"WUE", L"ERF", L"REF", L"LEEF" };

/**
 * Get name of regulatory quantity
 */
const wchar_t *RegQuantityName(RegQuantity quantity)
{
   int index = static_cast<int>(quantity);
   return ((index >= 0) && (index < REG_QUANTITY_COUNT)) ? s_quantityNames[index] : L"UNKNOWN";
}

/**
 * Get name of KPI
 */
const wchar_t *KpiName(KpiId kpi)
{
   int index = static_cast<int>(kpi);
   return ((index >= 0) && (index < KPI_COUNT)) ? s_kpiNames[index] : L"UNKNOWN";
}

/**
 * Number of thresholds in rating scale (classes A to F have an upper threshold, class G is everything above)
 */
#define RATING_THRESHOLD_COUNT 6

/**
 * Definition set EED-2026: Delegated Regulation (EU) 2024/1364 with data centre rating scheme
 */
class Eed2026DefinitionSet : public RegulatoryDefinitionSet
{
private:
   DefinitionSetParameters m_parameters;

public:
   Eed2026DefinitionSet()
   {
      m_parameters.minimumEitBasis = 2;
      m_parameters.wueUnitScale = 1000;   // m3/kWh to L/kWh
      m_parameters.classRoundingDecimals = -1;
      m_parameters.capLeef = false;
      m_parameters.ncMaxAssetAgeYears = 10;
   }

   virtual const wchar_t *id() const override { return L"EED-2026"; }
   virtual const wchar_t *version() const override { return L"2"; }
   virtual const wchar_t *displayName() const override { return L"Delegated Regulation (EU) 2024/1364 with data centre rating scheme"; }
   virtual const DefinitionSetParameters& parameters() const override { return m_parameters; }

   virtual void compose(const ComponentTotal *raw, const LedgerTotals& ledger, KpiWindow *out) const override
   {
      ComposeEed2026(m_parameters, raw, ledger, out);
   }

   virtual LedgerQualification qualify(const LedgerEntry& entry, int reportYear, const std::vector<FacilityDeclaration>& declarations) const override
   {
      return QualifyEed2026(m_parameters, entry, reportYear, declarations);
   }

   virtual char classify(KpiId kpi, double value, double *margin) const override;
   virtual const DataPoint *dataPoints(int *count) const override;
};

/**
 * Get reportable data points. Energy for upgrade of reused heat is deducted from total energy consumption (see
 * ComposeEed2026), so E_DC needs both slots. Nuclear energy generated on site comes only from ledger adjustments.
 */
const DataPoint *Eed2026DefinitionSet::dataPoints(int *count) const
{
   static const DataPoint dataPoints[] =
   {
      { L"E_DC", L"eed.edc", L"eed.reuse_upgrade", nullptr, -1, false },
      { L"E_IT", L"eed.eit", nullptr, nullptr, -1, false },
      { L"E_DC_BG", L"eed.edc_bg", nullptr, nullptr, -1, false },
      { L"W_IN", L"eed.win", nullptr, nullptr, -1, false },
      { L"W_IN_FRE", L"eed.win_fre", nullptr, nullptr, -1, false },
      { L"E_REUSE", L"eed.reuse", nullptr, nullptr, -1, false },
      { L"E_RES_OS", L"eed.res_os", nullptr, nullptr, -1, false },
      { L"E_RES_PPA", nullptr, nullptr, L"PPA", static_cast<int16_t>(RegQuantity::ERES_PPA), false },
      { L"E_RES_PPA_NC", nullptr, nullptr, L"PPA", static_cast<int16_t>(RegQuantity::ERES_PPA), true },
      { L"E_RES_GOO", nullptr, nullptr, L"GOO", static_cast<int16_t>(RegQuantity::ERES_GOO), false },
      { L"E_RES_GOO_NC", nullptr, nullptr, L"GOO", static_cast<int16_t>(RegQuantity::ERES_GOO), true },
      { L"E_NUC_OS", nullptr, nullptr, L"OS_ADJ", static_cast<int16_t>(RegQuantity::ENUC_OS), false },
      { L"E_NUC_PPA", nullptr, nullptr, L"PPA", static_cast<int16_t>(RegQuantity::ENUC_PPA), false },
      { L"E_NUC_PPA_NC", nullptr, nullptr, L"PPA", static_cast<int16_t>(RegQuantity::ENUC_PPA), true },
      { L"E_NUC_GOO", nullptr, nullptr, L"GOO", static_cast<int16_t>(RegQuantity::ENUC_GOO), false },
      { L"E_NUC_GOO_NC", nullptr, nullptr, L"GOO", static_cast<int16_t>(RegQuantity::ENUC_GOO), true }
   };
   *count = static_cast<int>(sizeof(dataPoints) / sizeof(dataPoints[0]));
   return dataPoints;
}

/**
 * Get rating class for given value of PUE or WUE. Thresholds are inclusive upper bounds of classes A to F.
 */
char Eed2026DefinitionSet::classify(KpiId kpi, double value, double *margin) const
{
   static const double pueThresholds[RATING_THRESHOLD_COUNT] = { 1.15, 1.25, 1.35, 1.5, 1.7, 1.9 };
   static const double wueThresholds[RATING_THRESHOLD_COUNT] = { 0.1, 0.2, 0.4, 0.6, 0.8, 1.0 };

   const double *thresholds;
   switch(kpi)
   {
      case KpiId::PUE:
         thresholds = pueThresholds;
         break;
      case KpiId::WUE:
         thresholds = wueThresholds;
         break;
      default:
         return 0;
   }

   if (m_parameters.classRoundingDecimals >= 0)
   {
      double scale = pow(10.0, m_parameters.classRoundingDecimals);
      value = round(value * scale) / scale;
   }

   char ratingClass = 'A' + RATING_THRESHOLD_COUNT;
   double distance = fabs(value - thresholds[0]);
   for(int i = RATING_THRESHOLD_COUNT - 1; i >= 0; i--)
   {
      if (value <= thresholds[i])
         ratingClass = 'A' + i;
      if (fabs(value - thresholds[i]) < distance)
         distance = fabs(value - thresholds[i]);
   }
   if (margin != nullptr)
      *margin = distance;
   return ratingClass;
}

/**
 * Definition sets compiled into the server
 */
static Eed2026DefinitionSet s_eed2026;
static const RegulatoryDefinitionSet *s_definitionSets[] = { &s_eed2026 };

/**
 * Find definition set by ID. Returns nullptr if there is no such set.
 */
const RegulatoryDefinitionSet *FindDefinitionSet(const wchar_t *id)
{
   for(const RegulatoryDefinitionSet *set : s_definitionSets)
      if (!wcsicmp(set->id(), id))
         return set;
   return nullptr;
}

/**
 * Get definition set in force for given reporting year
 */
const RegulatoryDefinitionSet *DefaultDefinitionSet(int reportYear)
{
   return &s_eed2026;
}

/**
 * Create JSON document from parameters of definition set
 */
json_t *DefinitionSetParametersToJson(const DefinitionSetParameters& p)
{
   json_t *parameters = json_object();
   json_object_set_new(parameters, "minimumEitBasis", json_integer(p.minimumEitBasis));
   json_object_set_new(parameters, "wueUnitScale", json_real(p.wueUnitScale));
   json_object_set_new(parameters, "classRoundingDecimals", json_integer(p.classRoundingDecimals));
   json_object_set_new(parameters, "capLeef", json_boolean(p.capLeef));
   json_object_set_new(parameters, "ncMaxAssetAgeYears", json_integer(p.ncMaxAssetAgeYears));
   return parameters;
}

/**
 * Record set of definitions with given ID and version in the registry (kpi_definition_sets) if it is not there yet.
 * Registry rows are never updated or deleted. Reference to parameters is taken over.
 */
static void RegisterDefinitions(DB_HANDLE hdb, const wchar_t *id, const wchar_t *version, const wchar_t *displayName, json_t *parameters)
{
   bool registered = true;   // nothing is written if registry cannot be read
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT set_id FROM kpi_definition_sets WHERE set_id=? AND version=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, id, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, version, DB_BIND_STATIC);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         registered = (DBGetNumRows(hResult) > 0);
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   if (registered)
   {
      json_decref(parameters);
      return;
   }

   bool success = false;
   hStmt = DBPrepare(hdb, L"INSERT INTO kpi_definition_sets (set_id,version,display_name,parameters,registered_at) VALUES (?,?,?,?,?)");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, id, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, version, DB_BIND_STATIC);
      DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, displayName, DB_BIND_STATIC);
      DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, parameters, DB_BIND_TRANSIENT);
      DBBind(hStmt, 5, DB_SQLTYPE_BIGINT, static_cast<int64_t>(time(nullptr)));
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   json_decref(parameters);

   if (success)
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, L"Definition set %s version %s registered", id, version);
   else
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Cannot register definition set %s version %s", id, version);
}

/**
 * Record definition sets and carbon derivation method compiled into the server in the registry, so that results
 * stay attributable to the definitions and version they were derived with
 */
void RegisterDefinitionSets()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   for(const RegulatoryDefinitionSet *set : s_definitionSets)
      RegisterDefinitions(hdb, set->id(), set->version(), set->displayName(), DefinitionSetParametersToJson(set->parameters()));

   json_t *parameters = json_object();
   json_object_set_new(parameters, "emissionFactorUnit", json_string("gCO2eq/kWh"));
   json_object_set_new(parameters, "onSiteRenewableEmissionFactor", json_integer(0));
   json_object_set_new(parameters, "heatUpgradeEnergyDeducted", json_true());
   json_object_set_new(parameters, "negativeDailyGridEnergyAsZero", json_true());
   RegisterDefinitions(hdb, KPI_CARBON_METHOD_ID, KPI_CARBON_METHOD_VERSION,
      L"Carbon usage effectiveness (ISO/IEC 30134-8), location-based with declared emission factors", parameters);
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Create JSON array describing definition sets compiled into the server
 */
json_t *DefinitionSetsToJson()
{
   json_t *array = json_array();
   for(const RegulatoryDefinitionSet *set : s_definitionSets)
   {
      json_t *json = json_object();
      json_object_set_new(json, "id", json_string_w(set->id()));
      json_object_set_new(json, "version", json_string_w(set->version()));
      json_object_set_new(json, "displayName", json_string_w(set->displayName()));
      json_object_set_new(json, "parameters", DefinitionSetParametersToJson(set->parameters()));
      json_array_append_new(array, json);
   }
   return array;
}
