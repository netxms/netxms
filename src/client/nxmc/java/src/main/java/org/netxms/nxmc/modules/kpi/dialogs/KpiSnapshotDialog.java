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
package org.netxms.nxmc.modules.kpi.dialogs;

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiSnapshotInfo;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.widgets.KpiWindowSummary;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog showing KPI window of annual snapshot as it was frozen
 */
public class KpiSnapshotDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiSnapshotDialog.class);

   private KpiSnapshotInfo info;
   private int format;
   private KpiWindow window;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param info snapshot header
    * @param format format of snapshot content
    * @param window KPI window from snapshot content
    */
   public KpiSnapshotDialog(Shell parentShell, KpiSnapshotInfo info, int format, KpiWindow window)
   {
      super(parentShell);
      this.info = info;
      this.format = format;
      this.window = window;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Annual Snapshot {0} Version {1}", Integer.toString(info.getReportingYear()), Integer.toString(info.getVersion())));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#isResizable()
    */
   @Override
   protected boolean isResizable()
   {
      return true;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, IDialogConstants.OK_ID, i18n.tr("Close"), true);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      Composite header = new Composite(dialogArea, SWT.NONE);
      layout = new GridLayout();
      layout.numColumns = 4;
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      layout.horizontalSpacing = WidgetHelper.OUTER_SPACING;
      header.setLayout(layout);
      header.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));

      addHeaderField(header, i18n.tr("Reporting year"), Integer.toString(info.getReportingYear()));
      addHeaderField(header, i18n.tr("Version"), (info.getSupersedes() != null) ? i18n.tr("{0} (supersedes snapshot {1})", Integer.toString(info.getVersion()), info.getSupersedes().toString())
            : Integer.toString(info.getVersion()));
      addHeaderField(header, i18n.tr("Frozen at"), KpiDisplay.formatTimestamp(info.getFrozenAt()));
      addHeaderField(header, i18n.tr("Frozen by"), KpiDisplay.getFrozenByText(info.getFrozenBy(), null));
      addHeaderField(header, i18n.tr("Definition set"), ((info.getSetId() != null) ? info.getSetId() : "") + ((info.getSetVersion() != null) ? " " + info.getSetVersion() : ""));
      addHeaderField(header, i18n.tr("Snapshot ID / format"), Long.toString(info.getId()) + " / " + Integer.toString(format));
      if ((info.getReason() != null) && !info.getReason().isEmpty())
      {
         Label label = addHeaderField(header, i18n.tr("Reason"), info.getReason());
         ((GridData)label.getLayoutData()).horizontalSpan = 3;
      }

      KpiWindowSummary summary = new KpiWindowSummary(dialogArea, SWT.NONE);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 900;
      gd.heightHint = 600;
      summary.setLayoutData(gd);
      summary.setWindow(window);

      return dialogArea;
   }

   /**
    * Add field to header.
    *
    * @param parent parent composite
    * @param name field name
    * @param value field value
    * @return label with value
    */
   private static Label addHeaderField(Composite parent, String name, String value)
   {
      Label label = new Label(parent, SWT.NONE);
      label.setText(name + ":");
      label = new Label(parent, SWT.WRAP);
      label.setText(value);
      label.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      return label;
   }
}
