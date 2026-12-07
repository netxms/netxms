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
package org.netxms.nxmc.modules.objects.widgets.helpers;

import org.netxms.client.constants.PowerSourceKind;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Localized labels for power source kinds
 */
public final class PowerSourceKindLabels
{
   /**
    * Get labels for all power source kinds, indexed by kind value.
    *
    * @return array of localized labels
    */
   public static String[] getAll()
   {
      I18n i18n = LocalizationHelper.getI18n(PowerSourceKindLabels.class);
      String[] labels = new String[PowerSourceKind.values().length];
      labels[PowerSourceKind.UNDECLARED.getValue()] = i18n.tr("Undeclared");
      labels[PowerSourceKind.NON_LOW_EMISSION.getValue()] = i18n.tr("Non-low-emission (diesel, gas)");
      labels[PowerSourceKind.RENEWABLE.getValue()] = i18n.tr("Renewable");
      labels[PowerSourceKind.NUCLEAR.getValue()] = i18n.tr("Nuclear");
      return labels;
   }
}
