/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.client.kpi;

import java.time.LocalDate;
import java.util.Date;
import java.util.List;
import java.util.Map;

/**
 * Gap map of a facility: what KPI computation has and lacks for a window
 */
public class KpiGapMap
{
   private long facilityId;
   private String facilityName;
   private Date from;
   private Date to;
   private LocalDate firstDay;
   private LocalDate lastDay;
   private KpiEngineStatus engine;
   private List<Day> days;
   private List<Slot> slots;
   private EitBasis eitBasis;
   private List<KpiLedgerContribution> ledger;
   private DefinitionSet definitionSet;
   private List<KpiSnapshotStatus> snapshots;
   private List<String> missingDeclarations;
   private List<ModelParameter> modelParameters;

   /**
    * @return facility ID
    */
   public long getFacilityId()
   {
      return facilityId;
   }

   /**
    * @return facility name
    */
   public String getFacilityName()
   {
      return facilityName;
   }

   /**
    * @return start of the window
    */
   public Date getFrom()
   {
      return from;
   }

   /**
    * @return end of the window (exclusive)
    */
   public Date getTo()
   {
      return to;
   }

   /**
    * @return first facility-local day of the window
    */
   public LocalDate getFirstDay()
   {
      return firstDay;
   }

   /**
    * @return last facility-local day of the window
    */
   public LocalDate getLastDay()
   {
      return lastDay;
   }

   /**
    * @return state of the engine (without snapshot states)
    */
   public KpiEngineStatus getEngine()
   {
      return engine;
   }

   /**
    * @return daily records of each day of the window
    */
   public List<Day> getDays()
   {
      return days;
   }

   /**
    * @return first-class slots (and other slots with tagged DCIs)
    */
   public List<Slot> getSlots()
   {
      return slots;
   }

   /**
    * @return achieved IT energy measurement basis or null
    */
   public EitBasis getEitBasis()
   {
      return eitBasis;
   }

   /**
    * @return energy attribute ledger entries covering the window
    */
   public List<KpiLedgerContribution> getLedger()
   {
      return ledger;
   }

   /**
    * @return reportable data points of definition set
    */
   public DefinitionSet getDefinitionSet()
   {
      return definitionSet;
   }

   /**
    * @return state of annual snapshot of each reporting year the window touches
    */
   public List<KpiSnapshotStatus> getSnapshots()
   {
      return snapshots;
   }

   /**
    * @return facility declarations without value on the last day of the window
    */
   public List<String> getMissingDeclarations()
   {
      return missingDeclarations;
   }

   /**
    * @return model parameters declared by computation provider of the facility with values in force on the last day of the window
    */
   public List<ModelParameter> getModelParameters()
   {
      return modelParameters;
   }

   /**
    * Daily records of one day
    */
   public static class Day
   {
      private LocalDate day;
      private String state;
      private Map<String, String> components;
      private List<KpiDiagnostic> diagnostics;

      /**
       * @return facility-local day
       */
      public LocalDate getDay()
      {
         return day;
      }

      /**
       * @return state of the day (PROVISIONAL, SETTLED) or null if day has no records
       */
      public String getState()
      {
         return state;
      }

      /**
       * @return quality by energy component name or null
       */
      public Map<String, String> getComponents()
      {
         return components;
      }

      /**
       * @return diagnostics of the day or null
       */
      public List<KpiDiagnostic> getDiagnostics()
      {
         return diagnostics;
      }
   }

   /**
    * Slot of the gap map
    */
   public static class Slot
   {
      private String tag;
      private String unit;
      private boolean retired;
      private boolean deferred;
      private boolean context;
      private boolean requiredByProvider;
      private KpiMeteringProfileRecord profile;
      private EffectiveProfile effective;
      private List<String> issues;
      private int primaryBindings;
      private List<Binding> bindings;
      private List<RejectedBinding> rejected;
      private List<Proxy> proxies;

      /**
       * @return slot tag
       */
      public String getTag()
      {
         return tag;
      }

      /**
       * @return canonical unit
       */
      public String getUnit()
      {
         return unit;
      }

      /**
       * @return true if slot is retired
       */
      public boolean isRetired()
      {
         return retired;
      }

      /**
       * @return true if slot is deferred
       */
      public boolean isDeferred()
      {
         return deferred;
      }

      /**
       * @return true for context slot (feeds no energy component, is used only as additional input of computation provider)
       */
      public boolean isContext()
      {
         return context;
      }

      /**
       * @return true if computation provider of the facility declares the slot as additional input
       */
      public boolean isRequiredByProvider()
      {
         return requiredByProvider;
      }

      /**
       * @return stored metering profile record or null
       */
      public KpiMeteringProfileRecord getProfile()
      {
         return profile;
      }

      /**
       * @return effective profile entry or null for slots that are not first-class
       */
      public EffectiveProfile getEffective()
      {
         return effective;
      }

      /**
       * @return issues of the slot
       */
      public List<String> getIssues()
      {
         return issues;
      }

      /**
       * @return number of primary bindings
       */
      public int getPrimaryBindings()
      {
         return primaryBindings;
      }

      /**
       * @return valid bindings
       */
      public List<Binding> getBindings()
      {
         return bindings;
      }

      /**
       * @return rejected candidate bindings
       */
      public List<RejectedBinding> getRejected()
      {
         return rejected;
      }

      /**
       * @return proxy declarations in force within the window
       */
      public List<Proxy> getProxies()
      {
         return proxies;
      }
   }

   /**
    * Effective metering profile entry of a slot
    */
   public static class EffectiveProfile
   {
      private String state;
      private int expectedBindings;
      private KpiLevel summingLevel;
      private boolean summingLevelDeclared;
      private Integer measurementBasis;

      /**
       * @return effective state
       */
      public String getState()
      {
         return state;
      }

      /**
       * @return expected number of primary bindings
       */
      public int getExpectedBindings()
      {
         return expectedBindings;
      }

      /**
       * @return summing level or null
       */
      public KpiLevel getSummingLevel()
      {
         return summingLevel;
      }

      /**
       * @return true if summing level is declared in metering profile
       */
      public boolean isSummingLevelDeclared()
      {
         return summingLevelDeclared;
      }

      /**
       * @return measurement basis of the summing level or null
       */
      public Integer getMeasurementBasis()
      {
         return measurementBasis;
      }
   }

   /**
    * Valid binding of a DCI to a slot. Names are null for objects the user cannot read.
    */
   public static class Binding
   {
      private long dciId;
      private String dciName;
      private long ownerId;
      private String ownerName;
      private long bindingObjectId;
      private String bindingObjectName;
      private String qualifier;
      private String role;
      private String kind;
      private double unitFactor;
      private int nominalInterval;
      private Integer measurementBasis;
      private Integer ratedPower;
      private SamplePresence samples;
      private List<String> warnings;

      /**
       * @return DCI ID
       */
      public long getDciId()
      {
         return dciId;
      }

      /**
       * @return DCI name or null
       */
      public String getDciName()
      {
         return dciName;
      }

      /**
       * @return ID of DCI owner
       */
      public long getOwnerId()
      {
         return ownerId;
      }

      /**
       * @return name of DCI owner or null
       */
      public String getOwnerName()
      {
         return ownerName;
      }

      /**
       * @return ID of the object the series is bound to
       */
      public long getBindingObjectId()
      {
         return bindingObjectId;
      }

      /**
       * @return name of the object the series is bound to or null
       */
      public String getBindingObjectName()
      {
         return bindingObjectName;
      }

      /**
       * @return feed qualifier or null
       */
      public String getQualifier()
      {
         return qualifier;
      }

      /**
       * @return role (PRIMARY, AUXILIARY)
       */
      public String getRole()
      {
         return role;
      }

      /**
       * @return series kind (RATE, COUNTER, INTERVAL)
       */
      public String getKind()
      {
         return kind;
      }

      /**
       * @return factor to canonical unit
       */
      public double getUnitFactor()
      {
         return unitFactor;
      }

      /**
       * @return nominal collection interval in seconds (0 for event-driven series)
       */
      public int getNominalInterval()
      {
         return nominalInterval;
      }

      /**
       * @return measurement basis or null
       */
      public Integer getMeasurementBasis()
      {
         return measurementBasis;
      }

      /**
       * @return rated power of binding object in W or null
       */
      public Integer getRatedPower()
      {
         return ratedPower;
      }

      /**
       * @return sample presence or null if not available
       */
      public SamplePresence getSamples()
      {
         return samples;
      }

      /**
       * @return warnings or null if not available
       */
      public List<String> getWarnings()
      {
         return warnings;
      }
   }

   /**
    * Sample presence of bound series in the window
    */
   public static class SamplePresence
   {
      private Long expected;
      private Long observed;
      private Map<String, Long> quality;

      /**
       * @return expected number of samples or null for event-driven series
       */
      public Long getExpected()
      {
         return expected;
      }

      /**
       * @return number of stored values or null if not available
       */
      public Long getObserved()
      {
         return observed;
      }

      /**
       * @return number of samples by quality or null
       */
      public Map<String, Long> getQuality()
      {
         return quality;
      }
   }

   /**
    * Candidate binding rejected by binding resolution
    */
   public static class RejectedBinding
   {
      private String systemTag;
      private long dciId;
      private long ownerId;
      private String ownerName;
      private long bindingObjectId;
      private String bindingObjectName;
      private String reason;

      /**
       * @return system tag as set on the DCI
       */
      public String getSystemTag()
      {
         return systemTag;
      }

      /**
       * @return DCI ID
       */
      public long getDciId()
      {
         return dciId;
      }

      /**
       * @return ID of DCI owner
       */
      public long getOwnerId()
      {
         return ownerId;
      }

      /**
       * @return name of DCI owner or null
       */
      public String getOwnerName()
      {
         return ownerName;
      }

      /**
       * @return ID of the object the series would be bound to (0 if none)
       */
      public long getBindingObjectId()
      {
         return bindingObjectId;
      }

      /**
       * @return name of that object or null
       */
      public String getBindingObjectName()
      {
         return bindingObjectName;
      }

      /**
       * @return rejection reason
       */
      public String getReason()
      {
         return reason;
      }
   }

   /**
    * Proxy declaration in force within the window
    */
   public static class Proxy
   {
      private long id;
      private String kind;
      private double dailyEffect;
      private LocalDate validFrom;
      private LocalDate validTo;
      private int daysInForce;
      private String justification;

      /**
       * @return declaration ID
       */
      public long getId()
      {
         return id;
      }

      /**
       * @return kind (ADD, DEDUCT)
       */
      public String getKind()
      {
         return kind;
      }

      /**
       * @return signed daily quantity in unit of the slot
       */
      public double getDailyEffect()
      {
         return dailyEffect;
      }

      /**
       * @return first day
       */
      public LocalDate getValidFrom()
      {
         return validFrom;
      }

      /**
       * @return last day or null if open
       */
      public LocalDate getValidTo()
      {
         return validTo;
      }

      /**
       * @return number of days of the window the declaration is in force
       */
      public int getDaysInForce()
      {
         return daysInForce;
      }

      /**
       * @return justification
       */
      public String getJustification()
      {
         return justification;
      }
   }

   /**
    * Model parameter declared by computation provider of the facility
    */
   public static class ModelParameter
   {
      private String name;
      private String unit;
      private String description;
      private String scope;
      private boolean missing;
      private List<ModelParameterValue> values;

      /**
       * @return parameter name
       */
      public String getName()
      {
         return name;
      }

      /**
       * @return unit of the value or null if dimensionless
       */
      public String getUnit()
      {
         return unit;
      }

      /**
       * @return description
       */
      public String getDescription()
      {
         return description;
      }

      /**
       * @return object described by the parameter (FACILITY, POWER_DOMAIN)
       */
      public String getScope()
      {
         return scope;
      }

      /**
       * @return true if there is no value in force
       */
      public boolean isMissing()
      {
         return missing;
      }

      /**
       * @return values in force
       */
      public List<ModelParameterValue> getValues()
      {
         return values;
      }
   }

   /**
    * Value of model parameter in force
    */
   public static class ModelParameterValue
   {
      private long setId;
      private Long objectId;
      private String objectName;
      private LocalDate effectiveFrom;
      private double value;

      /**
       * @return ID of the set the value belongs to
       */
      public long getSetId()
      {
         return setId;
      }

      /**
       * @return power domain ID or null for the facility as a whole
       */
      public Long getObjectId()
      {
         return objectId;
      }

      /**
       * @return power domain name or null for the facility as a whole or if object is not accessible
       */
      public String getObjectName()
      {
         return objectName;
      }

      /**
       * @return first day in force
       */
      public LocalDate getEffectiveFrom()
      {
         return effectiveFrom;
      }

      /**
       * @return value
       */
      public double getValue()
      {
         return value;
      }
   }

   /**
    * Achieved IT energy measurement basis estimated from stored samples
    */
   public static class EitBasis
   {
      private Integer lowest;
      private double estimatedEnergy;
      private double[] share;

      /**
       * @return lowest basis or null
       */
      public Integer getLowest()
      {
         return lowest;
      }

      /**
       * @return estimated IT energy, kWh
       */
      public double getEstimatedEnergy()
      {
         return estimatedEnergy;
      }

      /**
       * @return energy share at basis 0..3
       */
      public double[] getShare()
      {
         return share;
      }
   }

   /**
    * Reportable data points of regulatory definition set
    */
   public static class DefinitionSet
   {
      private String setId;
      private String setVersion;
      private List<DataPoint> dataPoints;

      /**
       * @return set ID
       */
      public String getSetId()
      {
         return setId;
      }

      /**
       * @return set version
       */
      public String getSetVersion()
      {
         return setVersion;
      }

      /**
       * @return data points
       */
      public List<DataPoint> getDataPoints()
      {
         return dataPoints;
      }
   }

   /**
    * Reportable data point
    */
   public static class DataPoint
   {
      private String id;
      private String slot;
      private String deductedSlot;
      private String ledger;
      private boolean satisfied;

      /**
       * @return data point ID
       */
      public String getId()
      {
         return id;
      }

      /**
       * @return slot that provides the data point or null
       */
      public String getSlot()
      {
         return slot;
      }

      /**
       * Get slot deducted from the data point. Data point is not satisfied until this slot also has a source of data.
       *
       * @return slot deducted from the data point or null
       */
      public String getDeductedSlot()
      {
         return deductedSlot;
      }

      /**
       * @return kind of ledger entries that provide the data point or null
       */
      public String getLedger()
      {
         return ledger;
      }

      /**
       * @return true if data point is satisfied
       */
      public boolean isSatisfied()
      {
         return satisfied;
      }
   }
}
