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
package org.netxms.nxmc.modules.ai.dialogs;

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.layout.RowLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.ai.AiChatInfo;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.ai.widgets.AiChatList;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for selecting saved AI assistant chat. Chats can also be renamed, pinned, and deleted here.
 */
public class AiChatHistoryDialog extends Dialog
{
   private static final String CONFIG_PREFIX = "AiChatHistoryDialog";

   private final I18n i18n = LocalizationHelper.getI18n(AiChatHistoryDialog.class);

   private long incidentId;
   private AiChatList chatList;
   private Button buttonRename;
   private Button buttonPin;
   private Button buttonDelete;
   private long selectedChatId = 0;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param incidentId if not 0, show only chats bound to this incident
    */
   public AiChatHistoryDialog(Shell parentShell, long incidentId)
   {
      super(parentShell);
      this.incidentId = incidentId;
      setShellStyle(getShellStyle() | SWT.RESIZE);
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("AI Assistant Chats"));
      try
      {
         newShell.setSize(PreferenceStore.getInstance().getAsPoint(CONFIG_PREFIX + ".size", 700, 450));
      }
      catch(NumberFormatException e)
      {
      }
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, IDialogConstants.OK_ID, i18n.tr("&Open"), true);
      createButton(parent, IDialogConstants.CANCEL_ID, i18n.tr("Close"), false);
      updateButtons();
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
      dialogArea.setLayout(layout);

      chatList = new AiChatList(dialogArea, SWT.NONE, null, incidentId, false);
      chatList.setOpenHandler((chat) -> okPressed());
      chatList.addSelectionChangedListener((e) -> updateButtons());
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 300;
      chatList.setLayoutData(gd);

      Composite buttons = new Composite(dialogArea, SWT.NONE);
      RowLayout buttonLayout = new RowLayout(SWT.HORIZONTAL);
      buttonLayout.marginLeft = 0;
      buttonLayout.marginRight = 0;
      buttonLayout.pack = false;
      buttons.setLayout(buttonLayout);
      buttons.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

      buttonRename = new Button(buttons, SWT.PUSH);
      buttonRename.setText(i18n.tr("&Rename..."));
      buttonRename.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            chatList.renameSelectedChat();
         }
      });

      buttonPin = new Button(buttons, SWT.PUSH);
      buttonPin.setText(i18n.tr("Un&pin"));
      buttonPin.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            IStructuredSelection selection = chatList.getSelection();
            if (selection.size() == 1)
               chatList.setSelectedChatPinned(!((AiChatInfo)selection.getFirstElement()).isPinned());
         }
      });

      buttonDelete = new Button(buttons, SWT.PUSH);
      buttonDelete.setText(i18n.tr("&Delete"));
      buttonDelete.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            chatList.deleteSelectedChats();
         }
      });

      return dialogArea;
   }

   /**
    * Update state of buttons according to selection
    */
   private void updateButtons()
   {
      if (buttonRename == null)
         return;

      IStructuredSelection selection = chatList.getSelection();
      buttonRename.setEnabled(selection.size() == 1);
      buttonPin.setEnabled(selection.size() == 1);
      buttonDelete.setEnabled(!selection.isEmpty());
      buttonPin.setText(((selection.size() == 1) && ((AiChatInfo)selection.getFirstElement()).isPinned()) ? i18n.tr("Un&pin") : i18n.tr("&Pin"));
      Button okButton = getButton(IDialogConstants.OK_ID);
      if (okButton != null)
         okButton.setEnabled(selection.size() == 1);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      IStructuredSelection selection = chatList.getSelection();
      if (selection.size() != 1)
         return;
      selectedChatId = ((AiChatInfo)selection.getFirstElement()).getId();
      saveSettings();
      super.okPressed();
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#cancelPressed()
    */
   @Override
   protected void cancelPressed()
   {
      saveSettings();
      super.cancelPressed();
   }

   /**
    * Save dialog settings
    */
   private void saveSettings()
   {
      Point size = getShell().getSize();
      PreferenceStore.getInstance().set(CONFIG_PREFIX + ".size", size);
   }

   /**
    * Get ID of selected chat.
    *
    * @return ID of selected chat
    */
   public long getSelectedChatId()
   {
      return selectedChatId;
   }
}
