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
package org.netxms.nxmc.modules.kpi.widgets;

import java.time.LocalDate;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.DateTime;
import org.eclipse.swt.widgets.Label;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Selector of reporting window (range of facility-local days) for KPI views
 */
public class KpiWindowSelector extends Composite
{
   private static final int MODE_CURRENT_YEAR = 0;
   private static final int MODE_PREVIOUS_YEAR = 1;
   private static final int MODE_LAST_12_MONTHS = 2;
   private static final int MODE_CUSTOM = 3;

   private final I18n i18n = LocalizationHelper.getI18n(KpiWindowSelector.class);

   private Combo modeSelector;
   private Composite customArea;
   private DateTime dateFrom;
   private DateTime dateTo;
   private Runnable changeListener;

   /**
    * Create selector.
    *
    * @param parent parent composite
    * @param style widget style
    */
   public KpiWindowSelector(Composite parent, int style)
   {
      super(parent, style);

      GridLayout layout = new GridLayout();
      layout.numColumns = 3;
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      setLayout(layout);

      Label label = new Label(this, SWT.NONE);
      label.setText(i18n.tr("Window:"));
      label.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

      modeSelector = new Combo(this, SWT.READ_ONLY | SWT.DROP_DOWN);
      modeSelector.add(i18n.tr("Current reporting year"));
      modeSelector.add(i18n.tr("Previous year"));
      modeSelector.add(i18n.tr("Last 12 months"));
      modeSelector.add(i18n.tr("Custom"));
      modeSelector.select(MODE_CURRENT_YEAR);
      modeSelector.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));
      modeSelector.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            onModeChange();
         }
      });

      customArea = new Composite(this, SWT.NONE);
      layout = new GridLayout();
      layout.numColumns = 4;
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      customArea.setLayout(layout);
      GridData gd = new GridData(SWT.LEFT, SWT.CENTER, false, false);
      gd.exclude = true;
      customArea.setLayoutData(gd);
      customArea.setVisible(false);

      SelectionAdapter dateListener = new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            fireChangeIfValid();
         }
      };

      LocalDate yesterday = LocalDate.now().minusDays(1);
      LocalDate firstDay = LocalDate.of(yesterday.getYear(), 1, 1);

      label = new Label(customArea, SWT.NONE);
      label.setText(i18n.tr("From:"));
      dateFrom = new DateTime(customArea, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER);
      setDate(dateFrom, firstDay);
      dateFrom.addSelectionListener(dateListener);

      label = new Label(customArea, SWT.NONE);
      label.setText(i18n.tr("To:"));
      dateTo = new DateTime(customArea, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER);
      setDate(dateTo, yesterday);
      dateTo.addSelectionListener(dateListener);
   }

   /**
    * Handle change of selection mode
    */
   private void onModeChange()
   {
      boolean custom = (modeSelector.getSelectionIndex() == MODE_CUSTOM);
      customArea.setVisible(custom);
      ((GridData)customArea.getLayoutData()).exclude = !custom;
      getParent().layout(true, true);
      fireChangeIfValid();
   }

   /**
    * Call change listener if selected window is valid
    */
   private void fireChangeIfValid()
   {
      if ((changeListener != null) && isValidWindow())
         changeListener.run();
   }

   /**
    * Set date of date selector.
    *
    * @param control date selector
    * @param date date to set
    */
   private static void setDate(DateTime control, LocalDate date)
   {
      control.setDate(date.getYear(), date.getMonthValue() - 1, date.getDayOfMonth());
   }

   /**
    * Get date from date selector.
    *
    * @param control date selector
    * @return selected date
    */
   private static LocalDate getDate(DateTime control)
   {
      return LocalDate.of(control.getYear(), control.getMonth() + 1, control.getDay());
   }

   /**
    * Check if selected window is valid (first day not after last day).
    *
    * @return true if selected window is valid
    */
   public boolean isValidWindow()
   {
      if (modeSelector.getSelectionIndex() != MODE_CUSTOM)
         return true;
      return !getDate(dateFrom).isAfter(getDate(dateTo));
   }

   /**
    * Get first day of selected window.
    *
    * @return first day or null for server default (January 1 of the year of the last day)
    */
   public LocalDate getFrom()
   {
      switch(modeSelector.getSelectionIndex())
      {
         case MODE_PREVIOUS_YEAR:
            return LocalDate.of(LocalDate.now().getYear() - 1, 1, 1);
         case MODE_LAST_12_MONTHS:
            return LocalDate.now().minusDays(1).minusYears(1).plusDays(1);
         case MODE_CUSTOM:
            return getDate(dateFrom);
         default:
            return null;
      }
   }

   /**
    * Get last day of selected window.
    *
    * @return last day or null for server default (day before current facility-local day)
    */
   public LocalDate getTo()
   {
      switch(modeSelector.getSelectionIndex())
      {
         case MODE_PREVIOUS_YEAR:
            return LocalDate.of(LocalDate.now().getYear() - 1, 12, 31);
         case MODE_LAST_12_MONTHS:
            return LocalDate.now().minusDays(1);
         case MODE_CUSTOM:
            return getDate(dateTo);
         default:
            return null;
      }
   }

   /**
    * Set listener called when selected window changes.
    *
    * @param changeListener listener to call
    */
   public void setChangeListener(Runnable changeListener)
   {
      this.changeListener = changeListener;
   }
}
