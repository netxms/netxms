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

import java.time.LocalDate;
import java.util.AbstractMap;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Map.Entry;
import java.util.TreeMap;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.jface.resource.JFaceResources;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableColorProvider;
import org.eclipse.jface.viewers.ITableFontProvider;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.ITreeContentProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Font;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Menu;
import org.eclipse.swt.widgets.TreeColumn;
import org.netxms.client.kpi.KpiLedgerContribution;
import org.netxms.client.kpi.KpiLedgerEntry;
import org.netxms.client.kpi.KpiLedgerQualification;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.base.actions.ExportToCsvAction;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.base.widgets.SortableTreeViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiLedgerEntryDialog;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.xnap.commons.i18n.I18n;

/**
 * Energy attribute ledger of facility. Current entries are grouped by reporting years their covered period touches;
 * entries superseded by an entry are shown as its children. Lower part shows qualification of current entries for
 * selected reporting year.
 */
public class KpiLedgerView extends ObjectView
{
   private static final int COLUMN_ID = 0;
   private static final int COLUMN_QUANTITY = 3;
   private static final int COLUMN_PERIOD = 4;
   private static final int COLUMN_CREATED_AT = 10;

   private final I18n i18n = LocalizationHelper.getI18n(KpiLedgerView.class);

   private SortableTreeViewer viewer;
   private Label qualificationTitle;
   private SortableTableViewer contributionViewer;
   private SortableTableViewer volumeViewer;
   private boolean canManage;
   private boolean refreshPending = true;
   private int qualificationYear = LocalDate.now().getYear();
   private Action actionAdd;
   private Action actionSupersede;
   private Action actionExportAllToCsv;

   /**
    * Reporting year node
    */
   private static class YearNode
   {
      int year;
      List<EntryNode> entries = new ArrayList<>();

      YearNode(int year)
      {
         this.year = year;
      }
   }

   /**
    * Ledger entry node (current entry under reporting year or superseded entry under its successor)
    */
   private static class EntryNode
   {
      Object parent;
      KpiLedgerEntry entry;
      List<EntryNode> predecessors = new ArrayList<>();

      EntryNode(Object parent, KpiLedgerEntry entry)
      {
         this.parent = parent;
         this.entry = entry;
      }

      /**
       * Get reporting year this node is shown under.
       *
       * @return reporting year
       */
      int getYear()
      {
         Object p = parent;
         while(p instanceof EntryNode)
            p = ((EntryNode)p).parent;
         return ((YearNode)p).year;
      }
   }

   /**
    * Create view
    */
   public KpiLedgerView()
   {
      super(LocalizationHelper.getI18n(KpiLedgerView.class).tr("Energy Attribute Ledger"), ResourceManager.getImageDescriptor("icons/object-views/maintenance_journal.png"), "objects.kpi.ledger", false);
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
      SashForm sashForm = new SashForm(parent, SWT.VERTICAL);

      final String[] names = { i18n.tr("ID"), i18n.tr("Kind"), i18n.tr("Energy type"), i18n.tr("Quantity (kWh)"), i18n.tr("Period"), i18n.tr("Asset commissioned"),
            i18n.tr("Production period"), i18n.tr("External reference"), i18n.tr("Justification"), i18n.tr("Created by"), i18n.tr("Created at"), i18n.tr("Superseded by") };
      final int[] widths = { 120, 170, 100, 130, 190, 120, 190, 160, 300, 120, 150, 100 };
      viewer = new SortableTreeViewer(sashForm, names, widths, COLUMN_ID, SWT.DOWN, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new LedgerContentProvider());
      LedgerLabelProvider labelProvider = new LedgerLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new LedgerComparator(labelProvider));
      viewer.addSelectionChangedListener((e) -> {
         updateActions();
         onSelectionChange();
      });
      viewer.addDoubleClickListener((e) -> {
         if (actionSupersede.isEnabled())
            supersedeEntry();
      });

      Composite qualificationArea = new Composite(sashForm, SWT.NONE);
      GridLayout layout = new GridLayout();
      layout.marginWidth = 0;
      qualificationArea.setLayout(layout);

      qualificationTitle = new Label(qualificationArea, SWT.NONE);
      qualificationTitle.setFont(JFaceResources.getBannerFont());
      qualificationTitle.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      SashForm qualificationSash = new SashForm(qualificationArea, SWT.HORIZONTAL);
      qualificationSash.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      final String[] contributionNames = { i18n.tr("Entry ID"), i18n.tr("Kind"), i18n.tr("Energy type"), i18n.tr("Qualifies"), i18n.tr("Regulatory quantity"),
            i18n.tr("Stricter requirements (NC)"), i18n.tr("Volume (kWh)"), i18n.tr("Reason") };
      final int[] contributionWidths = { 80, 170, 100, 80, 150, 100, 130, 300 };
      contributionViewer = new SortableTableViewer(qualificationSash, contributionNames, contributionWidths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      contributionViewer.setContentProvider(new ArrayContentProvider());
      ContributionLabelProvider contributionLabelProvider = new ContributionLabelProvider();
      contributionViewer.setLabelProvider(contributionLabelProvider);
      contributionViewer.setComparator(new ElementLabelComparator(contributionLabelProvider));

      final String[] volumeNames = { i18n.tr("Quantity"), i18n.tr("Volume (kWh)") };
      final int[] volumeWidths = { 150, 150 };
      volumeViewer = new SortableTableViewer(qualificationSash, volumeNames, volumeWidths, -1, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      volumeViewer.setContentProvider(new ArrayContentProvider());
      volumeViewer.setLabelProvider(new VolumeLabelProvider());

      qualificationSash.setWeights(new int[] { 70, 30 });
      sashForm.setWeights(new int[] { 60, 40 });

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
            addEntry();
         }
      };

      actionSupersede = new Action(i18n.tr("&Supersede..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            supersedeEntry();
         }
      };

      actionExportAllToCsv = new ExportToCsvAction(this, viewer, false);
   }

   /**
    * Create context menu for ledger tree
    */
   private void createContextMenu()
   {
      MenuManager menuMgr = new MenuManager();
      menuMgr.setRemoveAllWhenShown(true);
      menuMgr.addMenuListener((m) -> {
         m.add(actionAdd);
         m.add(actionSupersede);
         m.add(new Separator());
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
      manager.add(new Separator());
      manager.add(actionExportAllToCsv);
   }

   /**
    * Get selected entry if it is the only one selected and it is current.
    *
    * @return selected current entry or null
    */
   private KpiLedgerEntry getSelectedCurrentEntry()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if ((selection.size() != 1) || !(selection.getFirstElement() instanceof EntryNode))
         return null;
      KpiLedgerEntry e = ((EntryNode)selection.getFirstElement()).entry;
      return e.isCurrent() ? e : null;
   }

   /**
    * Update enabled state of actions
    */
   private void updateActions()
   {
      actionAdd.setEnabled(canManage);
      actionSupersede.setEnabled(canManage && (getSelectedCurrentEntry() != null));
   }

   /**
    * Handle selection change in ledger tree: show qualification for the year of selected element.
    */
   private void onSelectionChange()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.isEmpty())
         return;
      Object element = selection.getFirstElement();
      int year = (element instanceof YearNode) ? ((YearNode)element).year : ((EntryNode)element).getYear();
      if (year != qualificationYear)
      {
         qualificationYear = year;
         refreshQualification();
      }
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
         viewer.setInput(new ArrayList<YearNode>());
         clearQualification();
         qualificationYear = LocalDate.now().getYear();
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
      updateActions();
      new Job(i18n.tr("Reading energy attribute ledger"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<KpiLedgerEntry> entries = session.getKpiLedger(objectId, 0, 0);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || (getObjectId() != objectId))
                  return;
               viewer.setInput(buildTree(entries));
               updateActions();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read energy attribute ledger of facility {0}", session.getObjectName(objectId));
         }
      }.start();
      refreshQualification();
   }

   /**
    * Build tree of reporting years from ledger entries. Current entries are placed under every year their covered
    * period touches, and superseded entries under their successors. Current year is always present.
    *
    * @param entries all ledger entries
    * @return reporting year nodes
    */
   private static List<YearNode> buildTree(List<KpiLedgerEntry> entries)
   {
      Map<Long, List<KpiLedgerEntry>> predecessors = new HashMap<>();
      for(KpiLedgerEntry e : entries)
      {
         if (!e.isCurrent())
            predecessors.computeIfAbsent(e.getSupersededBy(), (k) -> new ArrayList<>()).add(e);
      }

      Map<Integer, YearNode> years = new TreeMap<>();
      int currentYear = LocalDate.now().getYear();
      years.put(currentYear, new YearNode(currentYear));
      for(KpiLedgerEntry e : entries)
      {
         if (!e.isCurrent())
            continue;
         for(int y = e.getPeriodFrom().getYear(); y <= e.getPeriodTo().getYear(); y++)
         {
            YearNode yearNode = years.computeIfAbsent(y, (k) -> new YearNode(k));
            yearNode.entries.add(createEntryNode(yearNode, e, predecessors));
         }
      }
      return new ArrayList<>(years.values());
   }

   /**
    * Create entry node with nodes of entries it superseded (recursively).
    *
    * @param parent parent node
    * @param entry ledger entry
    * @param predecessors superseded entries by ID of superseding entry
    * @return entry node
    */
   private static EntryNode createEntryNode(Object parent, KpiLedgerEntry entry, Map<Long, List<KpiLedgerEntry>> predecessors)
   {
      EntryNode node = new EntryNode(parent, entry);
      List<KpiLedgerEntry> list = predecessors.get(entry.getId());
      if (list != null)
      {
         for(KpiLedgerEntry p : list)
            node.predecessors.add(createEntryNode(node, p, predecessors));
      }
      return node;
   }

   /**
    * Clear qualification panel
    */
   private void clearQualification()
   {
      qualificationTitle.setText("");
      contributionViewer.setInput(new Object[0]);
      volumeViewer.setInput(new Object[0]);
   }

   /**
    * Read qualification of ledger entries for currently selected reporting year.
    */
   private void refreshQualification()
   {
      final long objectId = getObjectId();
      if (objectId == 0)
         return;

      final int year = qualificationYear;
      new Job(i18n.tr("Reading energy attribute ledger qualification"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiLedgerQualification qualification = session.getKpiLedgerQualification(objectId, year, null);
            runInUIThread(() -> {
               if (qualificationTitle.isDisposed() || (getObjectId() != objectId) || (qualificationYear != year))
                  return;
               showQualification(qualification);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read energy attribute ledger qualification for year {0}", Integer.toString(year));
         }
      }.start();
   }

   /**
    * Show qualification of ledger entries.
    *
    * @param qualification qualification
    */
   private void showQualification(KpiLedgerQualification qualification)
   {
      if (qualification.getSetId() != null)
         qualificationTitle.setText(i18n.tr("Qualification for reporting year {0} (definition set {1} {2})", Integer.toString(qualification.getYear()), qualification.getSetId(),
               (qualification.getSetVersion() != null) ? qualification.getSetVersion() : ""));
      else
         qualificationTitle.setText(i18n.tr("Qualification for reporting year {0}", Integer.toString(qualification.getYear())));

      contributionViewer.setInput((qualification.getContributions() != null) ? qualification.getContributions() : new ArrayList<KpiLedgerContribution>());

      List<Entry<String, Double>> volumes = new ArrayList<>();
      Map<String, Double> map = (qualification.getVolumes() != null) ? new HashMap<>(qualification.getVolumes()) : new HashMap<>();
      for(String q : KpiDisplay.LEDGER_VOLUMES)
      {
         Double v = map.remove(q);
         if (v != null)
            volumes.add(new AbstractMap.SimpleImmutableEntry<>(q, v));
      }
      for(Entry<String, Double> e : new TreeMap<>(map).entrySet())
         volumes.add(e);
      volumeViewer.setInput(volumes);
   }

   /**
    * Add new entry
    */
   private void addEntry()
   {
      KpiLedgerEntryDialog dlg = new KpiLedgerEntryDialog(getWindow().getShell(), null);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      final KpiLedgerEntry entry = dlg.getEntry();
      new KpiUpdateJob(i18n.tr("Adding energy attribute ledger entry"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.addKpiLedgerEntry(objectId, entry);
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot add energy attribute ledger entry");
         }
      }.start();
   }

   /**
    * Supersede selected entry
    */
   private void supersedeEntry()
   {
      final KpiLedgerEntry current = getSelectedCurrentEntry();
      if (current == null)
         return;

      KpiLedgerEntryDialog dlg = new KpiLedgerEntryDialog(getWindow().getShell(), current);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      final KpiLedgerEntry entry = dlg.getEntry();
      new KpiUpdateJob(i18n.tr("Superseding energy attribute ledger entry"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.supersedeKpiLedgerEntry(objectId, current.getId(), entry);
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> refreshIfSameObject(objectId));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot supersede energy attribute ledger entry {0}", Long.toString(current.getId()));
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
    * Content provider for ledger tree
    */
   private static class LedgerContentProvider implements ITreeContentProvider
   {
      /**
       * @see org.eclipse.jface.viewers.IContentProvider#inputChanged(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public void inputChanged(Viewer viewer, Object oldInput, Object newInput)
      {
      }

      /**
       * @see org.eclipse.jface.viewers.IContentProvider#dispose()
       */
      @Override
      public void dispose()
      {
      }

      /**
       * @see org.eclipse.jface.viewers.ITreeContentProvider#getElements(java.lang.Object)
       */
      @Override
      public Object[] getElements(Object inputElement)
      {
         return ((List<?>)inputElement).toArray();
      }

      /**
       * @see org.eclipse.jface.viewers.ITreeContentProvider#getChildren(java.lang.Object)
       */
      @Override
      public Object[] getChildren(Object parentElement)
      {
         if (parentElement instanceof YearNode)
            return ((YearNode)parentElement).entries.toArray();
         return ((EntryNode)parentElement).predecessors.toArray();
      }

      /**
       * @see org.eclipse.jface.viewers.ITreeContentProvider#getParent(java.lang.Object)
       */
      @Override
      public Object getParent(Object element)
      {
         return (element instanceof EntryNode) ? ((EntryNode)element).parent : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITreeContentProvider#hasChildren(java.lang.Object)
       */
      @Override
      public boolean hasChildren(Object element)
      {
         if (element instanceof YearNode)
            return !((YearNode)element).entries.isEmpty();
         return !((EntryNode)element).predecessors.isEmpty();
      }
   }

   /**
    * Label provider for ledger tree
    */
   private class LedgerLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider, ITableFontProvider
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
         if (element instanceof YearNode)
         {
            YearNode y = (YearNode)element;
            switch(columnIndex)
            {
               case 0:
                  return Integer.toString(y.year);
               case 1:
                  return i18n.tr("{0} entries", Integer.toString(y.entries.size()));
               default:
                  return "";
            }
         }

         KpiLedgerEntry e = ((EntryNode)element).entry;
         switch(columnIndex)
         {
            case 0:
               return Long.toString(e.getId());
            case 1:
               return KpiDisplay.getLedgerKindText(e.getKind());
            case 2:
               return KpiDisplay.getEnergyTypeText(e.getEnergyType());
            case 3:
               return KpiDisplay.formatNumber(e.getQuantity(), 1);
            case 4:
               return KpiDisplay.formatPeriod(e.getPeriodFrom(), e.getPeriodTo());
            case 5:
               return KpiDisplay.formatDay(e.getAssetCommissioned());
            case 6:
               if (e.getProductionFrom() == null)
                  return e.isSameZone() ? i18n.tr("same zone") : "";
               return e.isSameZone() ? i18n.tr("{0} (same zone)", KpiDisplay.formatPeriod(e.getProductionFrom(), e.getProductionTo())) :
                     KpiDisplay.formatPeriod(e.getProductionFrom(), e.getProductionTo());
            case 7:
               return (e.getExternalRef() != null) ? e.getExternalRef() : "";
            case 8:
               return (e.getJustification() != null) ? e.getJustification().replace('\n', ' ') : "";
            case 9:
               return KpiDisplay.getUserName(e.getCreatedBy(), new ViewerElementUpdater(viewer, element));
            case 10:
               return KpiDisplay.formatTimestamp(e.getCreatedAt());
            case 11:
               return (e.getSupersededBy() != null) ? e.getSupersededBy().toString() : "";
            default:
               return "";
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         return ((element instanceof EntryNode) && !((EntryNode)element).entry.isCurrent()) ? ThemeEngine.getForegroundColor("List.DisabledItem") : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
       */
      @Override
      public Color getBackground(Object element, int columnIndex)
      {
         return null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableFontProvider#getFont(java.lang.Object, int)
       */
      @Override
      public Font getFont(Object element, int columnIndex)
      {
         return (element instanceof YearNode) ? JFaceResources.getFontRegistry().getBold(JFaceResources.DEFAULT_FONT) : null;
      }
   }

   /**
    * Comparator for ledger tree
    */
   private static class LedgerComparator extends ViewerComparator
   {
      private LedgerLabelProvider labelProvider;

      /**
       * Create comparator.
       *
       * @param labelProvider label provider
       */
      LedgerComparator(LedgerLabelProvider labelProvider)
      {
         this.labelProvider = labelProvider;
      }

      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer v, Object e1, Object e2)
      {
         SortableTreeViewer treeViewer = (SortableTreeViewer)v;
         TreeColumn sortColumn = treeViewer.getTree().getSortColumn();
         int column = (sortColumn != null) ? (Integer)sortColumn.getData("ID") : COLUMN_ID;
         int rc;
         if ((e1 instanceof YearNode) && (e2 instanceof YearNode))
         {
            rc = Integer.compare(((YearNode)e1).year, ((YearNode)e2).year);
            if (column != COLUMN_ID)
               return -rc; // most recent year first when entries are sorted by other columns
         }
         else if ((e1 instanceof EntryNode) && (e2 instanceof EntryNode))
         {
            KpiLedgerEntry a = ((EntryNode)e1).entry;
            KpiLedgerEntry b = ((EntryNode)e2).entry;
            switch(column)
            {
               case COLUMN_ID:
                  rc = Long.compare(a.getId(), b.getId());
                  break;
               case COLUMN_QUANTITY:
                  rc = Double.compare(a.getQuantity(), b.getQuantity());
                  break;
               case COLUMN_PERIOD:
                  rc = a.getPeriodFrom().compareTo(b.getPeriodFrom());
                  if (rc == 0)
                     rc = a.getPeriodTo().compareTo(b.getPeriodTo());
                  break;
               case COLUMN_CREATED_AT:
                  rc = Long.compare((a.getCreatedAt() != null) ? a.getCreatedAt().getTime() : 0, (b.getCreatedAt() != null) ? b.getCreatedAt().getTime() : 0);
                  break;
               default:
                  rc = labelProvider.getColumnText(e1, column).compareToIgnoreCase(labelProvider.getColumnText(e2, column));
                  break;
            }
         }
         else
         {
            rc = 0;
         }
         return (treeViewer.getTree().getSortDirection() == SWT.UP) ? rc : -rc;
      }
   }

   /**
    * Label provider for ledger contributions
    */
   private class ContributionLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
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
         KpiLedgerContribution c = (KpiLedgerContribution)element;
         KpiLedgerEntry e = c.getEntry();
         switch(columnIndex)
         {
            case 0:
               return (e != null) ? Long.toString(e.getId()) : "";
            case 1:
               return (e != null) ? KpiDisplay.getLedgerKindText(e.getKind()) : "";
            case 2:
               return (e != null) ? KpiDisplay.getEnergyTypeText(e.getEnergyType()) : "";
            case 3:
               return c.isQualifies() ? i18n.tr("Yes") : i18n.tr("No");
            case 4:
               return (c.getQuantity() != null) ? c.getQuantity() : "";
            case 5:
               return c.isNc() ? i18n.tr("Yes") : i18n.tr("No");
            case 6:
               return KpiDisplay.formatNumber(c.getVolume(), 1);
            case 7:
               return (c.getReason() != null) ? c.getReason() : "";
            default:
               return "";
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         return ((KpiLedgerContribution)element).isQualifies() ? null : ThemeEngine.getForegroundColor("List.DisabledItem");
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
       */
      @Override
      public Color getBackground(Object element, int columnIndex)
      {
         return null;
      }
   }

   /**
    * Label provider for qualifying volumes
    */
   private static class VolumeLabelProvider extends LabelProvider implements ITableLabelProvider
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
      @SuppressWarnings("unchecked")
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         Entry<String, Double> e = (Entry<String, Double>)element;
         return (columnIndex == 0) ? e.getKey() : KpiDisplay.formatNumber(e.getValue(), 1);
      }
   }
}
