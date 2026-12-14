/**
 * NetXMS - open source network management system
 * Copyright (C) 2025-2026 Raden Solutions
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
package org.netxms.nxmc.modules.ai.views;

import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.layout.FillLayout;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.ai.actions.ExportConversationAction;
import org.netxms.nxmc.modules.ai.widgets.AiAssistantChatWidget;
import org.netxms.nxmc.modules.ai.widgets.AiChatList;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.xnap.commons.i18n.I18n;

/**
 * AI assistant chat view
 */
public class AiAssistantChatView extends View
{
   private final I18n i18n = LocalizationHelper.getI18n(AiAssistantChatView.class);

   private static final String PREF_SHOW_HISTORY = "AiAssistantChatView.ShowHistory";

   private long boundIncidentId;
   private SashForm splitter;
   private Composite chatArea;
   private Label chatAreaSeparator;
   private AiChatList chatList;
   private AiAssistantChatWidget chatWidget;
   private Action actionNewChat;
   private Action actionChatHistory;
   private Action actionExportConversation;

   /**
    * Create AI assistant chat view
    */
   public AiAssistantChatView()
   {
      super(LocalizationHelper.getI18n(AiAssistantChatView.class).tr("AI Assistant"), SharedIcons.AI_ASSISTANT, "ai.ai-assistant", false);
      boundIncidentId = 0;
   }

   /**
    * Create AI assistant chat view bound to an incident
    *
    * @param incidentId the incident ID to bind the chat to
    */
   public AiAssistantChatView(long incidentId)
   {
      super(LocalizationHelper.getI18n(AiAssistantChatView.class).tr("AI Assistant - Incident #{0}", incidentId),
            SharedIcons.AI_ASSISTANT, "ai.ai-assistant." + incidentId, false);
      boundIncidentId = incidentId;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#postClone(org.netxms.nxmc.base.views.View)
    */
   @Override
   protected void postClone(View origin)
   {
      super.postClone(origin);
      chatWidget.createChatSession(false);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      parent.setLayout(new FillLayout());
      splitter = new SashForm(parent, SWT.HORIZONTAL);
      splitter.setSashWidth(3);

      Composite listArea = new Composite(splitter, SWT.NONE);
      listArea.setLayout(createPaneLayout());
      chatList = new AiChatList(listArea, SWT.NONE, this, boundIncidentId, true);
      chatList.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
      new Label(listArea, SWT.SEPARATOR | SWT.VERTICAL).setLayoutData(new GridData(SWT.CENTER, SWT.FILL, false, true));

      chatArea = new Composite(splitter, SWT.NONE);
      chatArea.setLayout(createPaneLayout());
      chatAreaSeparator = new Label(chatArea, SWT.SEPARATOR | SWT.VERTICAL);
      chatAreaSeparator.setLayoutData(new GridData(SWT.CENTER, SWT.FILL, false, true));
      chatWidget = new AiAssistantChatWidget(chatArea, SWT.NONE, this, boundIncidentId, false);
      chatWidget.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      splitter.setWeights(new int[] { 1, 4 });

      chatList.setOpenHandler((chat) -> {
         if (chat.getId() != chatWidget.getChatId())
            chatWidget.openChat(chat.getId());
      });
      chatWidget.setChatChangeListener((chatId) -> chatList.setCurrentChat(chatId));

      createActions();

      boolean showHistory = PreferenceStore.getInstance().getAsBoolean(PREF_SHOW_HISTORY, true);
      actionChatHistory.setChecked(showHistory);
      if (!showHistory)
         showHistoryPanel(false);
   }

   /**
    * Create layout for splitter pane (pane content and vertical separator line next to the sash).
    *
    * @return layout for splitter pane
    */
   private static GridLayout createPaneLayout()
   {
      GridLayout layout = new GridLayout(2, false);
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      layout.horizontalSpacing = 0;
      return layout;
   }

   /**
    * Show or hide chat history panel.
    *
    * @param show true to show history panel
    */
   private void showHistoryPanel(boolean show)
   {
      ((GridData)chatAreaSeparator.getLayoutData()).exclude = !show;
      chatAreaSeparator.setVisible(show);
      chatArea.layout(true);
      splitter.setMaximizedControl(show ? null : chatArea);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#postContentCreate()
    */
   @Override
   protected void postContentCreate()
   {
      chatWidget.createChatSession(true);
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionNewChat = new Action(i18n.tr("&New chat"), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            chatWidget.startNewChat();
         }
      };
      addKeyBinding("M1+N", actionNewChat);

      actionChatHistory = new Action(i18n.tr("Show chat &history"), Action.AS_CHECK_BOX) {
         @Override
         public void run()
         {
            boolean show = isChecked();
            showHistoryPanel(show);
            PreferenceStore.getInstance().set(PREF_SHOW_HISTORY, show);
         }
      };
      actionChatHistory.setImageDescriptor(ResourceManager.getImageDescriptor("icons/dates.png"));
      addKeyBinding("M1+H", actionChatHistory);

      actionExportConversation = new ExportConversationAction(this, chatWidget);
      addKeyBinding("M1+M2+E", actionExportConversation);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionExportConversation);
      manager.add(actionChatHistory);
      manager.add(actionNewChat);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionNewChat);
      manager.add(actionChatHistory);
      manager.add(actionExportConversation);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#setFocus()
    */
   @Override
   public void setFocus()
   {
      chatWidget.getChatInput().setFocus();
   }
}
