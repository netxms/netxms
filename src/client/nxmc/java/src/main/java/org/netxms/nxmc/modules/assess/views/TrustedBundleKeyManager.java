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
package org.netxms.nxmc.modules.assess.views;

import java.util.ArrayList;
import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.StructuredSelection;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.assess.TrustedBundleKey;
import org.netxms.client.constants.RCC;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.AbstractViewerFilter;
import org.netxms.nxmc.base.views.ConfigurationView;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.AssessmentLabels;
import org.netxms.nxmc.modules.assess.dialogs.TrustedBundleKeyAddDialog;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.xnap.commons.i18n.I18n;

/**
 * Trust store of assessment bundles: public keys of publishers whose bundles the server accepts
 */
public class TrustedBundleKeyManager extends ConfigurationView
{
   private final I18n i18n = LocalizationHelper.getI18n(TrustedBundleKeyManager.class);

   public static final int COL_PUBLISHER = 0;
   public static final int COL_KEY_ID = 1;
   public static final int COL_PUBLIC_KEY = 2;
   public static final int COL_ENABLED = 3;
   public static final int COL_CREATED_BY = 4;
   public static final int COL_CREATION_TIME = 5;

   private NXCSession session;
   private boolean canManage;
   private SortableTableViewer viewer;
   private KeyFilter filter = new KeyFilter();
   private Action actionAdd;
   private Action actionEnable;
   private Action actionDisable;
   private Action actionDelete;

   /**
    * Create trust store view
    */
   public TrustedBundleKeyManager()
   {
      super(LocalizationHelper.getI18n(TrustedBundleKeyManager.class).tr("Bundle Signing Keys"), ResourceManager.getImageDescriptor("icons/key.png"),
            "config.bundle-signing-keys", true);
      session = Registry.getSession();
      canManage = (session.getUserSystemRights() & UserAccessRights.SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES) != 0;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   public void createContent(Composite parent)
   {
      final String[] names = { i18n.tr("Publisher"), i18n.tr("Key ID"), i18n.tr("Public key"), i18n.tr("Enabled"), i18n.tr("Added by"), i18n.tr("Added") };
      final int[] widths = { 200, 280, 380, 80, 150, 150 };
      viewer = new SortableTableViewer(parent, names, widths, COL_PUBLISHER, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION, "TrustedBundleKeyManager");
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new KeyLabelProvider());
      viewer.setComparator(new KeyComparator());
      viewer.addFilter(filter);
      setFilterClient(viewer, filter);
      viewer.addSelectionChangedListener((event) -> updateActionState());

      createActions();

      MenuManager menuManager = new MenuManager();
      menuManager.setRemoveAllWhenShown(true);
      menuManager.addMenuListener((m) -> fillLocalMenu(m));
      viewer.getControl().setMenu(menuManager.createContextMenu(viewer.getControl()));

      updateActionState();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#postContentCreate()
    */
   @Override
   protected void postContentCreate()
   {
      super.postContentCreate();
      refresh();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#setFocus()
    */
   @Override
   public void setFocus()
   {
      viewer.getControl().setFocus();
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionAdd = new Action(i18n.tr("&Add key..."), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            addKey("", "");
         }
      };
      addKeyBinding("M1+N", actionAdd);

      actionEnable = new Action(i18n.tr("&Enable")) {
         @Override
         public void run()
         {
            setKeyState(true);
         }
      };

      actionDisable = new Action(i18n.tr("D&isable")) {
         @Override
         public void run()
         {
            setKeyState(false);
         }
      };

      actionDelete = new Action(i18n.tr("&Delete"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deleteKeys();
         }
      };
      addKeyBinding("M1+D", actionDelete);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionAdd);
      manager.add(actionEnable);
      manager.add(actionDisable);
      manager.add(actionDelete);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionAdd);
   }

   /**
    * Update state of actions according to current selection and access rights
    */
   private void updateActionState()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      boolean hasEnabled = false, hasDisabled = false;
      for(Object o : selection.toList())
      {
         if (((TrustedBundleKey)o).isEnabled())
            hasEnabled = true;
         else
            hasDisabled = true;
      }
      actionAdd.setEnabled(canManage);
      actionEnable.setEnabled(canManage && hasDisabled);
      actionDisable.setEnabled(canManage && hasEnabled);
      actionDelete.setEnabled(canManage && !selection.isEmpty());
   }

   /**
    * Add key to trust store. If server rejects the key, dialog is opened again with the same values.
    *
    * @param publisher publisher name to start with
    * @param publicKey public key to start with
    */
   private void addKey(String publisher, String publicKey)
   {
      final TrustedBundleKeyAddDialog dlg = new TrustedBundleKeyAddDialog(getWindow().getShell(), publisher, publicKey);
      if (dlg.open() != Window.OK)
         return;

      new Job(i18n.tr("Adding key to trust store"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               session.addTrustedBundleKey(dlg.getPublisher(), dlg.getPublicKey());
               runInUIThread(() -> refresh());
            }
            catch(NXCException e)
            {
               final String message;
               switch(e.getErrorCode())
               {
                  case RCC.INVALID_PUBLIC_KEY:
                     message = i18n.tr("Text is not a base64 encoded Ed25519 public key.");
                     break;
                  case RCC.KEY_ALREADY_EXISTS:
                     message = i18n.tr("This key is already in the trust store.");
                     break;
                  case RCC.INVALID_ARGUMENT:
                     message = i18n.tr("Publisher name is not valid. It consists of lowercase letters, digits and hyphens.");
                     break;
                  default:
                     throw e;
               }
               runInUIThread(() -> {
                  MessageDialogHelper.openError(getWindow().getShell(), i18n.tr("Add Trusted Key"), message);
                  addKey(dlg.getPublisher(), dlg.getPublicKey());
               });
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot add key to trust store");
         }
      }.start();
   }

   /**
    * Enable or disable selected keys.
    *
    * @param enabled new state
    */
   private void setKeyState(final boolean enabled)
   {
      final List<String> keys = new ArrayList<>();
      for(Object o : viewer.getStructuredSelection().toList())
         if (((TrustedBundleKey)o).isEnabled() != enabled)
            keys.add(((TrustedBundleKey)o).getId());
      if (keys.isEmpty())
         return;

      new Job(enabled ? i18n.tr("Enabling keys in trust store") : i18n.tr("Disabling keys in trust store"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               for(String id : keys)
                  session.setTrustedBundleKeyEnabled(id, enabled);
            }
            finally
            {
               runInUIThread(() -> refresh());
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot change state of key in trust store");
         }
      }.start();
   }

   /**
    * Delete selected keys
    */
   private void deleteKeys()
   {
      final List<String> keys = new ArrayList<>();
      for(Object o : viewer.getStructuredSelection().toList())
         keys.add(((TrustedBundleKey)o).getId());
      if (keys.isEmpty())
         return;

      if (!MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Delete Keys"),
            i18n.tr("Bundles signed with deleted keys will not be accepted. Data already imported from such bundles stays in use.\n\nDo you want to delete selected keys?")))
         return;

      new Job(i18n.tr("Deleting keys from trust store"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               for(String id : keys)
                  session.deleteTrustedBundleKey(id);
            }
            finally
            {
               runInUIThread(() -> refresh());
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete key from trust store");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      new Job(i18n.tr("Loading trust store"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<TrustedBundleKey> keys = session.getTrustedBundleKeys();
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed())
                  return;

               List<String> selectedIds = new ArrayList<>();
               for(Object o : viewer.getStructuredSelection().toList())
                  selectedIds.add(((TrustedBundleKey)o).getId());

               viewer.setInput(keys.toArray());

               List<TrustedBundleKey> selection = new ArrayList<>();
               for(TrustedBundleKey k : keys)
                  if (selectedIds.contains(k.getId()))
                     selection.add(k);
               viewer.setSelection(new StructuredSelection(selection));
               updateActionState();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load trust store");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.base.views.ConfigurationView#isModified()
    */
   @Override
   public boolean isModified()
   {
      return false;
   }

   /**
    * @see org.netxms.nxmc.base.views.ConfigurationView#save()
    */
   @Override
   public void save()
   {
   }

   /**
    * Get name of user who added the key
    */
   private String getUserName(TrustedBundleKey k)
   {
      AbstractUserObject user = session.findUserDBObjectById(k.getCreatedBy(), new ViewerElementUpdater(viewer, k));
      return (user != null) ? user.getName() : ("[" + k.getCreatedBy() + "]");
   }

   /**
    * Label provider for key list
    */
   private class KeyLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         return null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         TrustedBundleKey k = (TrustedBundleKey)element;
         switch(columnIndex)
         {
            case COL_PUBLISHER:
               return k.getPublisher();
            case COL_KEY_ID:
               return k.getId();
            case COL_PUBLIC_KEY:
               return k.getPublicKey();
            case COL_ENABLED:
               return k.isEnabled() ? i18n.tr("Yes") : i18n.tr("No");
            case COL_CREATED_BY:
               return getUserName(k);
            case COL_CREATION_TIME:
               return AssessmentLabels.formatDateTime(k.getCreationTime());
         }
         return null;
      }
   }

   /**
    * Comparator for key list
    */
   private class KeyComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         TrustedBundleKey k1 = (TrustedBundleKey)e1;
         TrustedBundleKey k2 = (TrustedBundleKey)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_PUBLISHER:
               result = k1.getPublisher().compareToIgnoreCase(k2.getPublisher());
               break;
            case COL_PUBLIC_KEY:
               result = k1.getPublicKey().compareTo(k2.getPublicKey());
               break;
            case COL_ENABLED:
               result = Boolean.compare(k1.isEnabled(), k2.isEnabled());
               break;
            case COL_CREATED_BY:
               result = getUserName(k1).compareToIgnoreCase(getUserName(k2));
               break;
            case COL_CREATION_TIME:
               result = k1.getCreationTime().compareTo(k2.getCreationTime());
               break;
            default:
               result = 0;
               break;
         }
         if (result == 0)
            result = k1.getId().compareTo(k2.getId());
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }

   /**
    * Filter for key list
    */
   private class KeyFilter extends ViewerFilter implements AbstractViewerFilter
   {
      private TokenizedFilter filter = new TokenizedFilter(null);

      /**
       * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         TrustedBundleKey k = (TrustedBundleKey)element;
         return filter.matches(k.getPublisher() + " " + k.getId() + " " + k.getPublicKey());
      }

      /**
       * @see org.netxms.nxmc.base.views.AbstractViewerFilter#setFilterString(java.lang.String)
       */
      @Override
      public void setFilterString(String filterString)
      {
         filter = new TokenizedFilter(filterString);
      }
   }
}
