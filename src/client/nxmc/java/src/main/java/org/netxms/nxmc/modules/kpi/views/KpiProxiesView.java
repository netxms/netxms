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
package org.netxms.nxmc.modules.kpi.views;

import java.util.ArrayList;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Menu;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiConfiguration;
import org.netxms.client.kpi.KpiProxyDeclaration;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.nxmc.base.actions.ExportToCsvAction;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiProxyDeclarationDialog;
import org.netxms.nxmc.modules.kpi.dialogs.KpiProxyEndDialog;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.xnap.commons.i18n.I18n;

/**
 * Static proxy declarations of facility
 */
public class KpiProxiesView extends ObjectView
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiProxiesView.class);

   private SortableTableViewer viewer;
   private KpiCatalog catalog;
   private boolean canManage;
   private boolean refreshPending = true;
   private Action actionAdd;
   private Action actionSupersede;
   private Action actionEnd;
   private Action actionShowHistory;
   private Action actionExportToCsv;
   private Action actionExportAllToCsv;

   /**
    * Create view
    */
   public KpiProxiesView()
   {
      super(LocalizationHelper.getI18n(KpiProxiesView.class).tr("KPI Proxies"), ResourceManager.getImageDescriptor("icons/object-views/maintenance_journal.png"), "objects.kpi.proxies", false);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      return context instanceof Facility;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 48;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      final String[] names = { i18n.tr("ID"), i18n.tr("Slot"), i18n.tr("Kind"), i18n.tr("Daily quantity"), i18n.tr("Valid from"), i18n.tr("Valid to"),
            i18n.tr("Justification"), i18n.tr("Created by"), i18n.tr("Created at"), i18n.tr("Superseded by") };
      final int[] widths = { 60, 120, 70, 130, 100, 100, 300, 120, 150, 100 };
      viewer = new SortableTableViewer(parent, names, widths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new ArrayContentProvider());
      ProxyLabelProvider labelProvider = new ProxyLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider) {
         @Override
         public int compare(Viewer v, Object e1, Object e2)
         {
            // ID column is numeric
            if ((viewer.getTable().getSortColumn() != null) && ((Integer)viewer.getTable().getSortColumn().getData("ID") == 0))
            {
               int rc = Long.compare(((KpiProxyDeclaration)e1).getId(), ((KpiProxyDeclaration)e2).getId());
               return (viewer.getTable().getSortDirection() == SWT.UP) ? rc : -rc;
            }
            return super.compare(v, e1, e2);
         }
      });
      viewer.addFilter(new ViewerFilter() {
         @Override
         public boolean select(Viewer v, Object parentElement, Object element)
         {
            return actionShowHistory.isChecked() || ((KpiProxyDeclaration)element).isCurrent();
         }
      });
      viewer.addSelectionChangedListener((e) -> updateActions());
      viewer.addDoubleClickListener((e) -> {
         if (actionSupersede.isEnabled())
            supersedeDeclaration();
      });

      createActions();
      createContextMenu();
      updateActions();
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionAdd = new Action(i18n.tr("&Add..."), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            addDeclaration();
         }
      };

      actionSupersede = new Action(i18n.tr("&Supersede..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            supersedeDeclaration();
         }
      };

      actionEnd = new Action(i18n.tr("&End...")) {
         @Override
         public void run()
         {
            endDeclaration();
         }
      };

      actionShowHistory = new Action(i18n.tr("Show &history"), Action.AS_CHECK_BOX) {
         @Override
         public void run()
         {
            viewer.refresh();
         }
      };
      actionShowHistory.setImageDescriptor(ResourceManager.getImageDescriptor("icons/object-views/history-view.png"));
      actionShowHistory.setChecked(false);

      actionExportToCsv = new ExportToCsvAction(this, viewer, true);
      actionExportAllToCsv = new ExportToCsvAction(this, viewer, false);
   }

   /**
    * Create context menu for declaration list
    */
   private void createContextMenu()
   {
      MenuManager menuMgr = new MenuManager();
      menuMgr.setRemoveAllWhenShown(true);
      menuMgr.addMenuListener((m) -> {
         m.add(actionAdd);
         m.add(actionSupersede);
         m.add(actionEnd);
         m.add(new Separator());
         m.add(actionExportToCsv);
         m.add(actionExportAllToCsv);
      });
      Menu menu = menuMgr.createContextMenu(viewer.getControl());
      viewer.getControl().setMenu(menu);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionAdd);
      manager.add(actionSupersede);
      manager.add(new Separator());
      manager.add(actionShowHistory);
      manager.add(actionExportAllToCsv);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionAdd);
      manager.add(actionSupersede);
      manager.add(actionEnd);
      manager.add(new Separator());
      manager.add(actionShowHistory);
      manager.add(actionExportAllToCsv);
   }

   /**
    * Get selected declaration if it is the only one selected and it is current.
    *
    * @return selected current declaration or null
    */
   private KpiProxyDeclaration getSelectedCurrentDeclaration()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() != 1)
         return null;
      KpiProxyDeclaration d = (KpiProxyDeclaration)selection.getFirstElement();
      return d.isCurrent() ? d : null;
   }

   /**
    * Update enabled state of actions
    */
   private void updateActions()
   {
      boolean editable = canManage && (catalog != null);
      actionAdd.setEnabled(editable);
      boolean currentSelected = editable && (getSelectedCurrentDeclaration() != null);
      actionSupersede.setEnabled(currentSelected);
      actionEnd.setEnabled(currentSelected);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#activate()
    */
   @Override
   public void activate()
   {
      super.activate();
      if (refreshPending)
      {
         refreshPending = false;
         refresh();
      }
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#onObjectChange(org.netxms.client.objects.AbstractObject)
    */
   @Override
   protected void onObjectChange(AbstractObject object)
   {
      if ((viewer != null) && !viewer.getControl().isDisposed())
      {
         viewer.setInput(new Object[0]);
         canManage = false;
         updateActions();
      }
      if (isActive())
         refresh();
      else
         refreshPending = true;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      final long objectId = getObjectId();
      if (objectId == 0)
         return;

      canManage = KpiDisplay.canManageKpi(getObject());
      new Job(i18n.tr("Reading KPI proxy declarations"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiCatalog c = session.getKpiCatalog();
            final KpiConfiguration configuration = session.getKpiConfiguration(objectId);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || (getObjectId() != objectId))
                  return;
               catalog = c;
               viewer.setInput((configuration.getProxies() != null) ? configuration.getProxies() : new ArrayList<KpiProxyDeclaration>());
               updateActions();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read KPI proxy declarations of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }

   /**
    * Add new declaration
    */
   private void addDeclaration()
   {
      KpiProxyDeclarationDialog dlg = new KpiProxyDeclarationDialog(getWindow().getShell(), catalog, null);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      final KpiProxyDeclaration declaration = dlg.getDeclaration();
      new KpiUpdateJob(i18n.tr("Adding KPI proxy declaration"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.addKpiProxyDeclaration(objectId, declaration);
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot add proxy declaration for slot {0}", declaration.getSlot());
         }
      }.start();
   }

   /**
    * Supersede selected declaration
    */
   private void supersedeDeclaration()
   {
      final KpiProxyDeclaration current = getSelectedCurrentDeclaration();
      if (current == null)
         return;

      KpiProxyDeclarationDialog dlg = new KpiProxyDeclarationDialog(getWindow().getShell(), catalog, current);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      final KpiProxyDeclaration declaration = dlg.getDeclaration();
      new KpiUpdateJob(i18n.tr("Superseding KPI proxy declaration"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.supersedeKpiProxyDeclaration(objectId, current.getId(), declaration.getDailyQuantity(), declaration.getValidFrom(), declaration.getValidTo(),
                  declaration.getJustification());
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot supersede proxy declaration {0}", Long.toString(current.getId()));
         }
      }.start();
   }

   /**
    * End selected declaration
    */
   private void endDeclaration()
   {
      final KpiProxyDeclaration current = getSelectedCurrentDeclaration();
      if (current == null)
         return;

      KpiProxyEndDialog dlg = new KpiProxyEndDialog(getWindow().getShell(), current);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      new KpiUpdateJob(i18n.tr("Ending KPI proxy declaration"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.endKpiProxyDeclaration(objectId, current.getId(), dlg.getLastDay());
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot end proxy declaration {0}", Long.toString(current.getId()));
         }
      }.start();
   }

   /**
    * Refresh view if it still shows given object.
    *
    * @param objectId object ID
    */
   private void refreshIfSameObject(long objectId)
   {
      if (!viewer.getControl().isDisposed() && (getObjectId() == objectId))
         refresh();
   }

   /**
    * Format daily quantity with unit of the slot.
    *
    * @param d proxy declaration
    * @return formatted quantity
    */
   private String formatQuantity(KpiProxyDeclaration d)
   {
      KpiCatalog.Slot slot = (catalog != null) ? catalog.findSlot(d.getSlot()) : null;
      String value = KpiDisplay.formatNumber(d.getDailyQuantity(), 3);
      return (slot != null) ? value + " " + slot.getUnit() : value;
   }

   /**
    * Label provider for proxy declarations
    */
   private class ProxyLabelProvider extends LabelProvider implements ITableLabelProvider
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
         KpiProxyDeclaration d = (KpiProxyDeclaration)element;
         switch(columnIndex)
         {
            case 0:
               return Long.toString(d.getId());
            case 1:
               return d.getSlot();
            case 2:
               return KpiDisplay.getProxyKindText(d.getKind());
            case 3:
               return formatQuantity(d);
            case 4:
               return KpiDisplay.formatDay(d.getValidFrom());
            case 5:
               return (d.getValidTo() != null) ? KpiDisplay.formatDay(d.getValidTo()) : i18n.tr("open");
            case 6:
               return (d.getJustification() != null) ? d.getJustification().replace('\n', ' ') : "";
            case 7:
               AbstractUserObject user = session.findUserDBObjectById(d.getCreatedBy(), new ViewerElementUpdater(viewer, element));
               return (user != null) ? user.getName() : ("[" + d.getCreatedBy() + "]");
            case 8:
               return KpiDisplay.formatTimestamp(d.getCreatedAt());
            case 9:
               return (d.getSupersededBy() != null) ? d.getSupersededBy().toString() : "";
            default:
               return "";
         }
      }
   }
}
