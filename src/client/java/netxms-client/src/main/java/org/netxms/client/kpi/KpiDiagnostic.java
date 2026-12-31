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

import java.util.Date;

/**
 * Diagnostic entry of computation (refusal or degradation)
 */
public class KpiDiagnostic
{
   private String code;
   private String component;
   private Long dciId;
   private Date from;
   private Date to;
   private Double detail;
   private String inputName;

   /**
    * @return diagnostic code
    */
   public String getCode()
   {
      return code;
   }

   /**
    * @return energy component or null for series-level diagnostic
    */
   public String getComponent()
   {
      return component;
   }

   /**
    * @return DCI ID of series-level diagnostic or null
    */
   public Long getDciId()
   {
      return dciId;
   }

   /**
    * @return start of affected interval or null
    */
   public Date getFrom()
   {
      return from;
   }

   /**
    * @return end of affected interval or null
    */
   public Date getTo()
   {
      return to;
   }

   /**
    * @return code-specific detail or null
    */
   public Double getDetail()
   {
      return detail;
   }

   /**
    * @return name of missing input (context slot or model parameter) or null
    */
   public String getInputName()
   {
      return inputName;
   }
}
