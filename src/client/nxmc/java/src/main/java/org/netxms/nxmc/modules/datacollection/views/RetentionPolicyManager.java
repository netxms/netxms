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
package org.netxms.nxmc.modules.datacollection.views;

import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Menu;
import org.netxms.client.NXCSession;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.datacollection.RetentionPolicy;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.ConfigurationView;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.datacollection.dialogs.RetentionPolicyEditDialog;
import org.netxms.nxmc.modules.datacollection.views.helpers.RetentionPolicyComparator;
import org.netxms.nxmc.modules.datacollection.views.helpers.RetentionPolicyLabelProvider;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.xnap.commons.i18n.I18n;

/**
 * DCI retention policy manager
 */
public class RetentionPolicyManager extends ConfigurationView
{
   private final I18n i18n = LocalizationHelper.getI18n(RetentionPolicyManager.class);

   public static final int COLUMN_NAME = 0;
   public static final int COLUMN_RAW = 1;
   public static final int COLUMN_HOURLY = 2;
   public static final int COLUMN_DAILY = 3;
   public static final int COLUMN_DESCRIPTION = 4;

   private NXCSession session = Registry.getSession();
   private SessionListener sessionListener;
   private SortableTableViewer viewer;
   private Action actionCreate;
   private Action actionEdit;
   private Action actionDelete;

   /**
    * Create retention policy manager view
    */
   public RetentionPolicyManager()
   {
      super(LocalizationHelper.getI18n(RetentionPolicyManager.class).tr("DCI Retention Policies"), SharedIcons.CALENDAR, "configuration.dci-retention-policies", false);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   public void createContent(Composite parent)
   {
      final String[] names = { i18n.tr("Name"), i18n.tr("Raw data (days)"), i18n.tr("Hourly aggregates (days)"), i18n.tr("Daily aggregates (days)"), i18n.tr("Description") };
      final int[] widths = { 250, 130, 170, 170, 500 };
      viewer = new SortableTableViewer(parent, names, widths, COLUMN_NAME, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION, "RetentionPolicyManager");
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new RetentionPolicyLabelProvider());
      viewer.setComparator(new RetentionPolicyComparator());
      viewer.addSelectionChangedListener((e) -> {
         IStructuredSelection selection = viewer.getStructuredSelection();
         actionEdit.setEnabled(selection.size() == 1);
         actionDelete.setEnabled(!selection.isEmpty() && selection.toList().stream().noneMatch(o -> ((RetentionPolicy)o).isDefault()));
      });
      viewer.addDoubleClickListener((e) -> editPolicy());

      createActions();
      createContextMenu();

      sessionListener = (n) -> {
         if ((n.getCode() == SessionNotification.DCI_RETENTION_POLICY_CHANGED) || (n.getCode() == SessionNotification.DCI_RETENTION_POLICY_DELETED))
            viewer.getControl().getDisplay().asyncExec(() -> {
               if (!viewer.getControl().isDisposed())
                  viewer.setInput(session.getCachedRetentionPolicies());
            });
      };
      session.addListener(sessionListener);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#postContentCreate()
    */
   @Override
   protected void postContentCreate()
   {
      super.postContentCreate();
      viewer.setInput(session.getCachedRetentionPolicies());
   }

   /**
    * @see org.netxms.nxmc.base.views.View#dispose()
    */
   @Override
   public void dispose()
   {
      session.removeListener(sessionListener);
      super.dispose();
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
      actionCreate = new Action(i18n.tr("&New..."), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            createPolicy();
         }
      };
      addKeyBinding("M1+N", actionCreate);

      actionEdit = new Action(i18n.tr("&Edit..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            editPolicy();
         }
      };
      actionEdit.setEnabled(false);

      actionDelete = new Action(i18n.tr("&Delete"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deletePolicies();
         }
      };
      actionDelete.setEnabled(false);
      addKeyBinding("M1+D", actionDelete);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionCreate);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionCreate);
      manager.add(actionEdit);
      manager.add(actionDelete);
   }

   /**
    * Create context menu for policy list
    */
   private void createContextMenu()
   {
      MenuManager menuMgr = new MenuManager();
      menuMgr.setRemoveAllWhenShown(true);
      menuMgr.addMenuListener((m) -> {
         m.add(actionCreate);
         m.add(actionEdit);
         m.add(actionDelete);
      });
      Menu menu = menuMgr.createContextMenu(viewer.getControl());
      viewer.getControl().setMenu(menu);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      new Job(i18n.tr("Loading DCI retention policies"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.syncRetentionPolicies();
            runInUIThread(() -> viewer.setInput(session.getCachedRetentionPolicies()));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load DCI retention policies");
         }
      }.start();
   }

   /**
    * Create new policy
    */
   private void createPolicy()
   {
      RetentionPolicy defaultPolicy = session.findRetentionPolicyById(RetentionPolicy.DEFAULT_POLICY_ID);
      final RetentionPolicy policy = new RetentionPolicy("", defaultPolicy.getRetentionTime(), defaultPolicy.getHourlyRetention(), defaultPolicy.getDailyRetention());
      if (new RetentionPolicyEditDialog(getWindow().getShell(), policy).open() == Window.OK)
         savePolicy(policy, i18n.tr("Creating DCI retention policy"), i18n.tr("Cannot create DCI retention policy"));
   }

   /**
    * Edit selected policy
    */
   private void editPolicy()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() != 1)
         return;

      final RetentionPolicy policy = new RetentionPolicy((RetentionPolicy)selection.getFirstElement());
      if (new RetentionPolicyEditDialog(getWindow().getShell(), policy).open() == Window.OK)
         savePolicy(policy, i18n.tr("Updating DCI retention policy"), i18n.tr("Cannot update DCI retention policy"));
   }

   /**
    * Save policy on server. View is updated from change notification.
    */
   private void savePolicy(final RetentionPolicy policy, String jobName, final String errorMessage)
   {
      new Job(jobName, this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.modifyRetentionPolicy(policy);
         }

         @Override
         protected String getErrorMessage()
         {
            return errorMessage;
         }
      }.start();
   }

   /**
    * Delete selected policies
    */
   private void deletePolicies()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.isEmpty())
         return;

      if (!MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Delete Retention Policies"),
            i18n.tr("Selected retention policies will be deleted. Data collection items using them will be switched to retention policy \"default\". Are you sure?")))
         return;

      final int[] deleteList = selection.toList().stream().mapToInt(o -> ((RetentionPolicy)o).getId()).toArray();
      new Job(i18n.tr("Deleting DCI retention policies"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(int id : deleteList)
               session.deleteRetentionPolicy(id);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete DCI retention policy");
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
}
