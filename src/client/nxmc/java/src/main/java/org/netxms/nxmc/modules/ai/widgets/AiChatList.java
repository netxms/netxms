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
package org.netxms.nxmc.modules.ai.widgets;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.function.Consumer;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.jface.dialogs.InputDialog;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.ISelectionChangedListener;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.StructuredSelection;
import org.eclipse.jface.viewers.TableViewer;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.KeyAdapter;
import org.eclipse.swt.events.KeyEvent;
import org.eclipse.swt.events.MouseAdapter;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Menu;
import org.eclipse.swt.widgets.TableColumn;
import org.netxms.client.NXCSession;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.ai.AiChatInfo;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.base.widgets.FilterText;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * List of saved AI assistant chats with filter and chat management (rename, pin, delete). List is updated when chats are changed
 * on server. In compact mode only chat titles are shown and chat is opened on selection.
 */
public class AiChatList extends Composite implements SessionListener
{
   public static final int COLUMN_TITLE = 0;
   public static final int COLUMN_LAST_UPDATE = 1;
   public static final int COLUMN_CREATED = 2;

   private final I18n i18n = LocalizationHelper.getI18n(AiChatList.class);

   private NXCSession session = Registry.getSession();
   private View view;
   private long incidentId;
   private boolean compact;
   private long currentChatId = 0;
   private Consumer<AiChatInfo> openHandler = null;
   private FilterText filterText;
   private TableViewer viewer;
   private ChatFilter filter;
   private Action actionOpen;
   private Action actionRename;
   private Action actionPin;
   private Action actionUnpin;
   private Action actionDelete;

   /**
    * Create chat list.
    *
    * @param parent parent composite
    * @param style widget style
    * @param view owning view (can be null)
    * @param incidentId if not 0, show only chats bound to this incident
    * @param compact true to show only chat titles and open chat on selection
    */
   public AiChatList(Composite parent, int style, View view, long incidentId, boolean compact)
   {
      super(parent, style);
      this.view = view;
      this.incidentId = incidentId;
      this.compact = compact;

      GridLayout layout = new GridLayout();
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      layout.verticalSpacing = compact ? 0 : WidgetHelper.DIALOG_SPACING;
      setLayout(layout);

      filterText = new FilterText(this, SWT.NONE, null, false);
      filterText.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      filterText.addModifyListener((e) -> {
         filter.setFilter(filterText.getText());
         viewer.refresh(false);
      });

      if (compact)
      {
         new Label(this, SWT.SEPARATOR | SWT.HORIZONTAL).setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
         viewer = new TableViewer(this, SWT.FULL_SELECTION | SWT.MULTI);
         viewer.getTable().setLinesVisible(false);
         viewer.getTable().setHeaderVisible(false);
      }
      else
      {
         final String[] names = { i18n.tr("Title"), i18n.tr("Last update"), i18n.tr("Created") };
         final int[] widths = { 400, 150, 150 };
         viewer = new SortableTableViewer(this, names, widths, COLUMN_LAST_UPDATE, SWT.DOWN, SWT.FULL_SELECTION | SWT.MULTI | SWT.BORDER);
      }
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new ChatLabelProvider());
      viewer.setComparator(new ChatComparator());
      filter = new ChatFilter();
      viewer.addFilter(filter);
      viewer.getControl().setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      viewer.getTable().addMouseListener(new MouseAdapter() {
         @Override
         public void mouseDoubleClick(MouseEvent e)
         {
            openSelectedChat();
         }
      });
      viewer.getTable().addKeyListener(new KeyAdapter() {
         @Override
         public void keyPressed(KeyEvent e)
         {
            if (e.keyCode == SWT.DEL)
               deleteSelectedChats();
            else if (e.keyCode == SWT.F2)
               renameSelectedChat();
         }
      });
      if (compact)
      {
         // Selection events are generated only by user actions, so programmatic selection of current chat does not open it again
         viewer.getTable().addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               openSelectedChat();
            }
         });
      }

      createActions();
      createContextMenu();

      session.addListener(this);
      addDisposeListener((e) -> session.removeListener(this));

      refresh();
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionOpen = new Action(i18n.tr("&Open")) {
         @Override
         public void run()
         {
            openSelectedChat();
         }
      };

      actionRename = new Action(i18n.tr("&Rename..."), SharedIcons.RENAME) {
         @Override
         public void run()
         {
            renameSelectedChat();
         }
      };

      actionPin = new Action(i18n.tr("&Pin"), SharedIcons.PIN) {
         @Override
         public void run()
         {
            setSelectedChatPinned(true);
         }
      };

      actionUnpin = new Action(i18n.tr("Un&pin")) {
         @Override
         public void run()
         {
            setSelectedChatPinned(false);
         }
      };

      actionDelete = new Action(i18n.tr("&Delete"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deleteSelectedChats();
         }
      };
   }

   /**
    * Create context menu
    */
   private void createContextMenu()
   {
      MenuManager menuMgr = new MenuManager();
      menuMgr.setRemoveAllWhenShown(true);
      menuMgr.addMenuListener((m) -> fillContextMenu(m));
      Menu menu = menuMgr.createContextMenu(viewer.getControl());
      viewer.getControl().setMenu(menu);
   }

   /**
    * Fill context menu
    *
    * @param manager menu manager
    */
   private void fillContextMenu(IMenuManager manager)
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.isEmpty())
         return;

      if (selection.size() == 1)
      {
         if (openHandler != null)
         {
            manager.add(actionOpen);
            manager.add(new Separator());
         }
         manager.add(actionRename);
         manager.add(((AiChatInfo)selection.getFirstElement()).isPinned() ? actionUnpin : actionPin);
      }
      manager.add(actionDelete);
   }

   /**
    * @see org.netxms.client.SessionListener#notificationHandler(org.netxms.client.SessionNotification)
    */
   @Override
   public void notificationHandler(SessionNotification n)
   {
      if ((n.getCode() == SessionNotification.AI_CHAT_CHANGED) || (n.getCode() == SessionNotification.AI_CHAT_DELETED))
         getDisplay().asyncExec(() -> {
            if (!isDisposed())
               refresh();
         });
   }

   /**
    * Read chat list from server
    */
   public void refresh()
   {
      new Job(i18n.tr("Reading list of AI assistant chats"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<AiChatInfo> chats = session.getAiAssistantChats();
            if (incidentId != 0)
               chats.removeIf((c) -> c.getIncidentId() != incidentId);
            runInUIThread(() -> {
               if (isDisposed())
                  return;
               Set<Long> selectedIds = new HashSet<>();
               for(Object o : viewer.getStructuredSelection().toList())
                  selectedIds.add(((AiChatInfo)o).getId());
               if (selectedIds.isEmpty() && (currentChatId != 0))
                  selectedIds.add(currentChatId);
               viewer.setInput(chats);
               List<AiChatInfo> selection = new ArrayList<>();
               for(AiChatInfo c : chats)
                  if (selectedIds.contains(c.getId()))
                     selection.add(c);
               viewer.setSelection(new StructuredSelection(selection));
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read list of AI assistant chats");
         }
      }.start();
   }

   /**
    * Set handler called when user opens chat (double click, Enter, context menu, or selection in compact mode).
    *
    * @param openHandler handler for opened chat
    */
   public void setOpenHandler(Consumer<AiChatInfo> openHandler)
   {
      this.openHandler = openHandler;
   }

   /**
    * Set chat currently shown to user. It is selected in the list when present (chat is not in the list until first request is made in
    * it).
    *
    * @param chatId ID of current chat
    */
   public void setCurrentChat(long chatId)
   {
      currentChatId = chatId;
      @SuppressWarnings("unchecked")
      List<AiChatInfo> chats = (List<AiChatInfo>)viewer.getInput();
      List<AiChatInfo> selection = new ArrayList<>(1);
      if (chats != null)
      {
         for(AiChatInfo c : chats)
            if (c.getId() == chatId)
            {
               selection.add(c);
               break;
            }
      }
      viewer.setSelection(new StructuredSelection(selection), true);
   }

   /**
    * Get current selection.
    *
    * @return current selection
    */
   public IStructuredSelection getSelection()
   {
      return viewer.getStructuredSelection();
   }

   /**
    * Add selection change listener.
    *
    * @param listener listener to add
    */
   public void addSelectionChangedListener(ISelectionChangedListener listener)
   {
      viewer.addSelectionChangedListener(listener);
   }

   /**
    * Open selected chat
    */
   private void openSelectedChat()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if ((selection.size() == 1) && (openHandler != null))
         openHandler.accept((AiChatInfo)selection.getFirstElement());
   }

   /**
    * Rename selected chat
    */
   public void renameSelectedChat()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() != 1)
         return;

      final AiChatInfo chat = (AiChatInfo)selection.getFirstElement();
      InputDialog dlg = new InputDialog(getShell(), i18n.tr("Rename Chat"), i18n.tr("New title"), chat.getTitle(),
            (text) -> text.trim().isEmpty() ? i18n.tr("Title cannot be empty") : null);
      if (dlg.open() != Window.OK)
         return;

      final String title = dlg.getValue().trim();
      new Job(i18n.tr("Renaming AI assistant chat"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.renameAiAssistantChat(chat.getId(), title);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot rename AI assistant chat");
         }
      }.start();
   }

   /**
    * Pin or unpin selected chat
    *
    * @param pinned true to pin chat
    */
   public void setSelectedChatPinned(final boolean pinned)
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() != 1)
         return;

      final AiChatInfo chat = (AiChatInfo)selection.getFirstElement();
      new Job(i18n.tr("Updating AI assistant chat"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.setAiAssistantChatPinned(chat.getId(), pinned);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot update AI assistant chat");
         }
      }.start();
   }

   /**
    * Delete selected chats
    */
   public void deleteSelectedChats()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.isEmpty())
         return;

      String message = (selection.size() == 1) ?
            i18n.tr("Delete chat \"{0}\"?", ((AiChatInfo)selection.getFirstElement()).getTitle()) :
            i18n.tr("Delete {0} selected chats?", Integer.toString(selection.size()));
      if (!MessageDialogHelper.openQuestion(getShell(), i18n.tr("Delete Chats"), message))
         return;

      final List<Long> chatIds = new ArrayList<>(selection.size());
      for(Object o : selection.toList())
         chatIds.add(((AiChatInfo)o).getId());
      new Job(i18n.tr("Deleting AI assistant chats"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(Long id : chatIds)
               session.deleteAiAssistantChat(id);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete AI assistant chat");
         }
      }.start();
   }

   /**
    * @see org.eclipse.swt.widgets.Composite#setFocus()
    */
   @Override
   public boolean setFocus()
   {
      return viewer.getControl().setFocus();
   }

   /**
    * Label provider for chat list
    */
   private class ChatLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         return ((columnIndex == COLUMN_TITLE) && ((AiChatInfo)element).isPinned()) ? SharedIcons.IMG_PIN : null;
      }

      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         AiChatInfo chat = (AiChatInfo)element;
         switch(columnIndex)
         {
            case COLUMN_TITLE:
               return chat.getTitle();
            case COLUMN_LAST_UPDATE:
               return DateFormatFactory.getDateTimeFormat().format(chat.getLastUpdateTime());
            case COLUMN_CREATED:
               return DateFormatFactory.getDateTimeFormat().format(chat.getCreationTime());
            default:
               return "";
         }
      }

      @Override
      public Image getImage(Object element)
      {
         return getColumnImage(element, COLUMN_TITLE);
      }

      @Override
      public String getText(Object element)
      {
         return getColumnText(element, COLUMN_TITLE);
      }
   }

   /**
    * Comparator for chat list (pinned chats are always on top, most recently updated first unless sorted by column)
    */
   private static class ChatComparator extends ViewerComparator
   {
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         AiChatInfo c1 = (AiChatInfo)e1;
         AiChatInfo c2 = (AiChatInfo)e2;
         if (c1.isPinned() != c2.isPinned())
            return c1.isPinned() ? -1 : 1;

         TableColumn sortColumn = ((TableViewer)viewer).getTable().getSortColumn();
         if (sortColumn == null)
            return c2.getLastUpdateTime().compareTo(c1.getLastUpdateTime());

         int rc;
         switch((Integer)sortColumn.getData("ID"))
         {
            case COLUMN_TITLE:
               rc = c1.getTitle().compareToIgnoreCase(c2.getTitle());
               break;
            case COLUMN_LAST_UPDATE:
               rc = c1.getLastUpdateTime().compareTo(c2.getLastUpdateTime());
               break;
            case COLUMN_CREATED:
               rc = c1.getCreationTime().compareTo(c2.getCreationTime());
               break;
            default:
               rc = 0;
               break;
         }
         return (((TableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? rc : -rc;
      }
   }

   /**
    * Filter for chat list
    */
   private static class ChatFilter extends ViewerFilter
   {
      private TokenizedFilter tokenizedFilter = new TokenizedFilter(null);

      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         return tokenizedFilter.isEmpty() || tokenizedFilter.matches(((AiChatInfo)element).getTitle());
      }

      public void setFilter(String filterString)
      {
         tokenizedFilter = new TokenizedFilter(filterString);
      }
   }
}
