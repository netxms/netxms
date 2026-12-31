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

import java.util.ArrayList;
import java.util.List;

/**
 * KPI catalog: slots, registered computation providers, regulatory definition sets and facility declaration keys
 */
public class KpiCatalog
{
   private List<Slot> slots = new ArrayList<>();
   private List<Provider> providers = new ArrayList<>();
   private List<DefinitionSet> definitionSets = new ArrayList<>();
   private List<DeclarationKey> declarationKeys = new ArrayList<>();

   /**
    * Find slot by tag (without feed qualifier).
    *
    * @param tag slot tag
    * @return slot or null if tag is not in catalog
    */
   public Slot findSlot(String tag)
   {
      for(Slot s : slots)
         if (s.tag.equals(tag))
            return s;
      return null;
   }

   /**
    * Find registered computation provider by ID.
    *
    * @param id provider ID
    * @return provider or null if it is not registered
    */
   public Provider findProvider(String id)
   {
      for(Provider p : providers)
         if (p.id.equals(id))
            return p;
      return null;
   }

   /**
    * @return slots in catalog order
    */
   public List<Slot> getSlots()
   {
      return slots;
   }

   /**
    * @return registered computation providers ordered by ID
    */
   public List<Provider> getProviders()
   {
      return providers;
   }

   /**
    * @return regulatory definition sets
    */
   public List<DefinitionSet> getDefinitionSets()
   {
      return definitionSets;
   }

   /**
    * @return facility declaration keys in order of presentation
    */
   public List<DeclarationKey> getDeclarationKeys()
   {
      return declarationKeys;
   }

   /**
    * Slot of KPI catalog (DCI system tag that feeds the KPI engine)
    */
   public static class Slot
   {
      private String tag;
      private String kind;
      private String unit;
      private String tier;
      private String component;
      private List<String> bindableAt;
      private List<String> qualifierRequiredAt;
      private String parent;

      /**
       * @return tag (DCI system tag without feed qualifier)
       */
      public String getTag()
      {
         return tag;
      }

      /**
       * @return physical quantity (ENERGY, POWER, VOLUME, FLOW, TEMPERATURE, HUMIDITY)
       */
      public String getKind()
      {
         return kind;
      }

      /**
       * @return canonical unit
       */
      public String getUnit()
      {
         return unit;
      }

      /**
       * @return tier (FIRST_CLASS, DEFERRED, RETIRED, CONTEXT)
       */
      public String getTier()
      {
         return tier;
      }

      /**
       * @return true if slot is retired (tag is no longer in use)
       */
      public boolean isRetired()
      {
         return "RETIRED".equals(tier);
      }

      /**
       * @return true if slot is computed by the engine
       */
      public boolean isFirstClass()
      {
         return "FIRST_CLASS".equals(tier);
      }

      /**
       * @return energy component fed by the slot or null
       */
      public String getComponent()
      {
         return component;
      }

      /**
       * @return object classes the slot can be bound at
       */
      public List<String> getBindableAt()
      {
         return bindableAt;
      }

      /**
       * @return object classes at which feed qualifier is mandatory
       */
      public List<String> getQualifierRequiredAt()
      {
         return qualifierRequiredAt;
      }

      /**
       * @return slot this one is a subset of, or null
       */
      public String getParent()
      {
         return parent;
      }
   }

   /**
    * Registered computation provider
    */
   public static class Provider
   {
      private String id;
      private String version;
      private String displayName;
      private boolean commercial;
      private Double coverageLevel;
      private List<String> contextSlots = new ArrayList<>();
      private List<ModelParameter> modelParameters = new ArrayList<>();

      /**
       * @return provider (method) ID
       */
      public String getId()
      {
         return id;
      }

      /**
       * @return method version
       */
      public String getVersion()
      {
         return version;
      }

      /**
       * @return display name
       */
      public String getDisplayName()
      {
         return displayName;
      }

      /**
       * @return true for commercial provider
       */
      public boolean isCommercial()
      {
         return commercial;
      }

      /**
       * @return coverage level of produced bounds or null if provider produces no bounds
       */
      public Double getCoverageLevel()
      {
         return coverageLevel;
      }

      /**
       * @return tags of context slots declared by the provider as additional input
       */
      public List<String> getContextSlots()
      {
         return contextSlots;
      }

      /**
       * @return model parameters declared by the provider
       */
      public List<ModelParameter> getModelParameters()
      {
         return modelParameters;
      }

      /**
       * Find declared model parameter by name.
       *
       * @param name parameter name
       * @return parameter or null if provider does not declare it
       */
      public ModelParameter findModelParameter(String name)
      {
         for(ModelParameter p : modelParameters)
            if (p.name.equals(name))
               return p;
         return null;
      }
   }

   /**
    * Model parameter declared by computation provider
    */
   public static class ModelParameter
   {
      private String name;
      private String unit;
      private String description;
      private String scope;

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
       * @return true if parameter describes a power domain
       */
      public boolean isPowerDomainScope()
      {
         return "POWER_DOMAIN".equals(scope);
      }
   }

   /**
    * Regulatory definition set
    */
   public static class DefinitionSet
   {
      private String id;
      private String version;
      private String displayName;

      /**
       * @return set ID
       */
      public String getId()
      {
         return id;
      }

      /**
       * @return set version
       */
      public String getVersion()
      {
         return version;
      }

      /**
       * @return display name
       */
      public String getDisplayName()
      {
         return displayName;
      }
   }

   /**
    * Facility declaration key
    */
   public static class DeclarationKey
   {
      private String key;
      private String format;
      private List<String> values;

      /**
       * @return declaration key
       */
      public String getKey()
      {
         return key;
      }

      /**
       * @return value format (TEXT, NUTS3, ENTRY_INTO_OPERATION, CERTIFICATION, YES_NO, ENUM, EMISSION_FACTOR)
       */
      public String getFormat()
      {
         return format;
      }

      /**
       * @return allowed values for enumerated formats or null
       */
      public List<String> getValues()
      {
         return values;
      }
   }
}
