/**
 * NetXMS - open source network management system
 * Copyright (C) 2026 Raden Solutions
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
package org.netxms.nxmc.modules.assess.dialogs;

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for adding public key of a bundle publisher to the trust store
 */
public class TrustedBundleKeyAddDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(TrustedBundleKeyAddDialog.class);

   private String publisher;
   private String publicKey;
   private LabeledText publisherText;
   private LabeledText publicKeyText;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param publisher publisher name to start with
    * @param publicKey public key to start with
    */
   public TrustedBundleKeyAddDialog(Shell parentShell, String publisher, String publicKey)
   {
      super(parentShell);
      this.publisher = publisher;
      this.publicKey = publicKey;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Add Trusted Key"));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      publisherText = new LabeledText(dialogArea, SWT.NONE);
      publisherText.setLabel(i18n.tr("Publisher"));
      publisherText.getTextControl().setTextLimit(63);
      publisherText.setText(publisher);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 500;
      publisherText.setLayoutData(gd);

      publicKeyText = new LabeledText(dialogArea, SWT.NONE);
      publicKeyText.setLabel(i18n.tr("Public key (Ed25519, base64 encoded)"));
      publicKeyText.setText(publicKey);
      publicKeyText.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      Label hint = new Label(dialogArea, SWT.WRAP);
      hint.setText(i18n.tr("Bundles signed with this key will be accepted only if they name this publisher. Take the key from the publisher over a channel you trust."));
      gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.widthHint = 500;
      hint.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      publisher = publisherText.getText().trim();
      publicKey = publicKeyText.getText().trim();
      if (publisher.isEmpty() || publicKey.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Publisher and public key cannot be empty"));
         return;
      }
      super.okPressed();
   }

   /**
    * @return publisher name
    */
   public String getPublisher()
   {
      return publisher;
   }

   /**
    * @return public key (base64 encoded)
    */
   public String getPublicKey()
   {
      return publicKey;
   }
}
