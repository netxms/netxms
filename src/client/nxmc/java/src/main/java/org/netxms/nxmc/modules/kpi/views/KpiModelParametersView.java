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
import java.util.Collections;
import java.util.Map;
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
import org.netxms.client.kpi.KpiModelParameterSet;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.nxmc.base.actions.ExportToCsvAction;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.MessageArea;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiModelParameterSetDialog;
import org.netxms.nxmc.modules.kpi.dialogs.KpiModelParameterSetEndDialog;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.xnap.commons.i18n.I18n;

/**
 * Sets of model parameters of facility
 */
public class KpiModelParametersView extends ObjectView
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiModelParametersView.class);

   private SortableTableViewer viewer;
   private KpiCatalog catalog;
   private boolean canManage;
   private boolean refreshPending = true;
   private int providerMessageId = -1;
   private Action actionAdd;
   private Action actionSupersede;
   private Action actionEnd;
   private Action actionShowHistory;
   private Action actionExportToCsv;
   private Action actionExportAllToCsv;

   /**
    * Create view
    */
   public KpiModelParametersView()
   {
      super(LocalizationHelper.getI18n(KpiModelParametersView.class).tr("KPI Model Parameters"), ResourceManager.getImageDescriptor("icons/object-views/table-value.png"), "objects.kpi.model-parameters", false);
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
      return 49;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      final String[] names = { i18n.tr("ID"), i18n.tr("Provider"), i18n.tr("Object"), i18n.tr("Effective from"), i18n.tr("In force"), i18n.tr("Values"),
            i18n.tr("Justification"), i18n.tr("Created by"), i18n.tr("Created at"), i18n.tr("Superseded by") };
      final int[] widths = { 60, 140, 180, 110, 70, 400, 300, 120, 150, 100 };
      viewer = new SortableTableViewer(parent, names, widths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new ArrayContentProvider());
      ParameterSetLabelProvider labelProvider = new ParameterSetLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider) {
         @Override
         public int compare(Viewer v, Object e1, Object e2)
         {
            // ID column is numeric
            if ((viewer.getTable().getSortColumn() != null) && ((Integer)viewer.getTable().getSortColumn().getData("ID") == 0))
            {
               int rc = Long.compare(((KpiModelParameterSet)e1).getId(), ((KpiModelParameterSet)e2).getId());
               return (viewer.getTable().getSortDirection() == SWT.UP) ? rc : -rc;
            }
            return super.compare(v, e1, e2);
         }
      });
      viewer.addFilter(new ViewerFilter() {
         @Override
         public boolean select(Viewer v, Object parentElement, Object element)
         {
            return actionShowHistory.isChecked() || ((KpiModelParameterSet)element).isCurrent();
         }
      });
      viewer.addSelectionChangedListener((e) -> updateActions());
      viewer.addDoubleClickListener((e) -> {
         if (actionSupersede.isEnabled())
            supersedeSet();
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
            addSet();
         }
      };

      actionSupersede = new Action(i18n.tr("&Supersede..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            supersedeSet();
         }
      };

      actionEnd = new Action(i18n.tr("&End...")) {
         @Override
         public void run()
         {
            endSet();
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
    * Create context menu for list of sets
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
    * Get selected set if it is the only one selected and it is current.
    *
    * @return selected current set or null
    */
   private KpiModelParameterSet getSelectedCurrentSet()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() != 1)
         return null;
      KpiModelParameterSet s = (KpiModelParameterSet)selection.getFirstElement();
      return s.isCurrent() ? s : null;
   }

   /**
    * Check if there is a registered computation provider that has model parameters.
    *
    * @return true if there is such provider
    */
   private boolean hasModelParameters()
   {
      return (catalog != null) && catalog.getProviders().stream().anyMatch((p) -> !p.getModelParameters().isEmpty());
   }

   /**
    * Update enabled state of actions
    */
   private void updateActions()
   {
      boolean editable = canManage && (catalog != null);
      actionAdd.setEnabled(editable && hasModelParameters());
      KpiModelParameterSet current = editable ? getSelectedCurrentSet() : null;
      KpiCatalog.Provider provider = (current != null) ? catalog.findProvider(current.getProviderId()) : null;
      actionSupersede.setEnabled((provider != null) && !provider.getModelParameters().isEmpty());
      actionEnd.setEnabled((current != null) && !current.getValues().isEmpty());
   }

   /**
    * Show message if there is no computation provider that has model parameters
    */
   private void updateProviderMessage()
   {
      if (providerMessageId != -1)
      {
         deleteMessage(providerMessageId);
         providerMessageId = -1;
      }
      if (!hasModelParameters())
         providerMessageId = addMessage(MessageArea.INFORMATION, i18n.tr("Computation providers registered on the server have no model parameters"), true);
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
      new Job(i18n.tr("Reading KPI model parameters"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiCatalog c = session.getKpiCatalog();
            final KpiConfiguration configuration = session.getKpiConfiguration(objectId);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || (getObjectId() != objectId))
                  return;
               catalog = c;
               viewer.setInput((configuration.getModelParameterSets() != null) ? configuration.getModelParameterSets() : new ArrayList<KpiModelParameterSet>());
               updateProviderMessage();
               updateActions();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read KPI model parameters of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }

   /**
    * Add new set of model parameters
    */
   private void addSet()
   {
      KpiModelParameterSetDialog dlg = new KpiModelParameterSetDialog(getWindow().getShell(), catalog, (Facility)getObject(), null);
      if (dlg.open() != Window.OK)
         return;

      storeSet(dlg.getParameterSet(), i18n.tr("Adding KPI model parameters"), i18n.tr("Cannot add model parameters"));
   }

   /**
    * Supersede selected set
    */
   private void supersedeSet()
   {
      final KpiModelParameterSet current = getSelectedCurrentSet();
      if (current == null)
         return;

      KpiModelParameterSetDialog dlg = new KpiModelParameterSetDialog(getWindow().getShell(), catalog, (Facility)getObject(), current);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      final KpiModelParameterSet set = dlg.getParameterSet();
      new KpiUpdateJob(i18n.tr("Superseding KPI model parameters"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.supersedeKpiModelParameterSet(objectId, current.getId(), set.getEffectiveFrom(), set.getValues(), set.getJustification());
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot supersede set of model parameters {0}", Long.toString(current.getId()));
         }
      }.start();
   }

   /**
    * End selected set
    */
   private void endSet()
   {
      final KpiModelParameterSet current = getSelectedCurrentSet();
      if (current == null)
         return;

      KpiModelParameterSetEndDialog dlg = new KpiModelParameterSetEndDialog(getWindow().getShell(), current);
      if (dlg.open() != Window.OK)
         return;

      // Set is ended by the next one that has no values
      storeSet(new KpiModelParameterSet(current.getProviderId(), current.getObjectId(), dlg.getEffectiveFrom(), Collections.emptyMap(), dlg.getJustification()),
            i18n.tr("Ending KPI model parameters"), i18n.tr("Cannot end set of model parameters {0}", Long.toString(current.getId())));
   }

   /**
    * Send new set to server.
    *
    * @param set new set
    * @param jobName job name
    * @param errorMessage error message
    */
   private void storeSet(final KpiModelParameterSet set, String jobName, final String errorMessage)
   {
      final long objectId = getObjectId();
      new KpiUpdateJob(jobName, getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.addKpiModelParameterSet(objectId, set);
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return errorMessage;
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
    * Format values of set with units declared by computation provider.
    *
    * @param s set of model parameters
    * @return formatted values
    */
   private String formatValues(KpiModelParameterSet s)
   {
      if (s.getValues().isEmpty())
         return i18n.tr("none (ends previous set)");
      KpiCatalog.Provider provider = (catalog != null) ? catalog.findProvider(s.getProviderId()) : null;
      StringBuilder sb = new StringBuilder();
      for(Map.Entry<String, Double> e : s.getValues().entrySet())
      {
         if (sb.length() > 0)
            sb.append(", ");
         sb.append(e.getKey()).append(" = ").append(e.getValue());
         KpiCatalog.ModelParameter p = (provider != null) ? provider.findModelParameter(e.getKey()) : null;
         if ((p != null) && (p.getUnit() != null))
            sb.append(' ').append(p.getUnit());
      }
      return sb.toString();
   }

   /**
    * Label provider for sets of model parameters
    */
   private class ParameterSetLabelProvider extends LabelProvider implements ITableLabelProvider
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
         KpiModelParameterSet s = (KpiModelParameterSet)element;
         switch(columnIndex)
         {
            case 0:
               return Long.toString(s.getId());
            case 1:
               return s.getProviderId();
            case 2:
               return KpiDisplay.formatModelParameterObject(s.getObjectId(), s.getObjectName());
            case 3:
               return KpiDisplay.formatDay(s.getEffectiveFrom());
            case 4:
               return s.isInForce() ? i18n.tr("Yes") : i18n.tr("No");
            case 5:
               return formatValues(s);
            case 6:
               return (s.getJustification() != null) ? s.getJustification().replace('\n', ' ') : "";
            case 7:
               AbstractUserObject user = session.findUserDBObjectById(s.getCreatedBy(), new ViewerElementUpdater(viewer, element));
               return (user != null) ? user.getName() : ("[" + s.getCreatedBy() + "]");
            case 8:
               return KpiDisplay.formatTimestamp(s.getCreatedAt());
            case 9:
               return (s.getSupersededBy() != null) ? s.getSupersededBy().toString() : "";
            default:
               return "";
         }
      }
   }
}
