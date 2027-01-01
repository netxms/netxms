/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2027 Raden Solutions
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
package org.netxms.nxmc.modules.objects.dialogs;

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog to show agent token just issued for mobile device. Token cannot be retrieved from server again.
 */
public class MobileDeviceTokenDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(MobileDeviceTokenDialog.class);

   private String deviceName;
   private String token;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param deviceName name of mobile device object
    * @param token issued token
    */
   public MobileDeviceTokenDialog(Shell parentShell, String deviceName, String token)
   {
      super(parentShell);
      this.deviceName = deviceName;
      this.token = token;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Agent Token"));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.numColumns = 2;
      dialogArea.setLayout(layout);

      LabeledText tokenText = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.READ_ONLY);
      tokenText.setLabel(String.format(i18n.tr("Agent token for mobile device \"%s\""), deviceName));
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 450;
      tokenText.setLayoutData(gd);
      tokenText.setText(token);

      Button copyButton = new Button(dialogArea, SWT.PUSH);
      copyButton.setBackground(dialogArea.getBackground());
      copyButton.setImage(SharedIcons.IMG_COPY_TO_CLIPBOARD);
      copyButton.setToolTipText(i18n.tr("Copy token to clipboard"));
      gd = new GridData();
      gd.verticalAlignment = SWT.BOTTOM;
      copyButton.setLayoutData(gd);
      copyButton.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            WidgetHelper.copyToClipboard(token);
         }
      });

      Label note = new Label(dialogArea, SWT.WRAP);
      note.setText(i18n.tr("Copy the token now and set it in the configuration of the agent on the device. The server does not keep the token and it cannot be shown again."));
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false, 2, 1);
      gd.widthHint = 450;
      note.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, IDialogConstants.CANCEL_ID, i18n.tr("Close"), false);
   }
}
