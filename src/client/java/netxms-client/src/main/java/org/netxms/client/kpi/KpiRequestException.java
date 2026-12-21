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

import org.netxms.client.NXCException;

/**
 * Exception for rejected KPI request. Message includes the specific reason given by the server (for example, why a
 * metering profile record or a declaration is not valid).
 */
public class KpiRequestException extends NXCException
{
   private static final long serialVersionUID = 1L;

   /**
    * Create exception from error code and reason given by the server.
    *
    * @param errorCode error code (RCC)
    * @param reason reason given by the server
    */
   public KpiRequestException(int errorCode, String reason)
   {
      super(errorCode, reason);
   }

   /**
    * @see org.netxms.client.NXCException#getErrorMessage(int, java.lang.String)
    */
   @Override
   protected String getErrorMessage(int code, String lang)
   {
      String message = super.getErrorMessage(code, lang);
      return ((additionalInfo != null) && !additionalInfo.isEmpty() && !message.contains(additionalInfo)) ? message + ": " + additionalInfo : message;
   }
}
