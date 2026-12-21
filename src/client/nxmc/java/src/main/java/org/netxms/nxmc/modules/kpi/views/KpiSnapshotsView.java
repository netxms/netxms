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

import java.nio.file.Files;
import java.nio.file.Paths;
import java.time.LocalDate;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.jface.resource.JFaceResources;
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
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Font;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Menu;
import org.netxms.client.kpi.KpiSnapshot;
import org.netxms.client.kpi.KpiSnapshotInfo;
import org.netxms.client.kpi.KpiSnapshotStatus;
import org.netxms.client.kpi.KpiSnapshots;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTreeViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiSnapshotComparisonDialog;
import org.netxms.nxmc.modules.kpi.dialogs.KpiSnapshotDialog;
import org.netxms.nxmc.modules.kpi.dialogs.KpiSnapshotFreezeDialog;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Annual KPI snapshots of facility: state of each reporting year with all frozen versions
 */
public class KpiSnapshotsView extends ObjectView
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiSnapshotsView.class);

   private SortableTreeViewer viewer;
   private boolean canManage;
   private boolean refreshPending = true;
   private Action actionFreeze;
   private Action actionRefreeze;
   private Action actionOpen;
   private Action actionSave;
   private Action actionCompare;

   /**
    * Reporting year row
    */
   private static class YearRow
   {
      KpiSnapshotStatus status;
      KpiSnapshotInfo latest;
      List<VersionRow> versions = new ArrayList<>();

      YearRow(KpiSnapshotStatus status)
      {
         this.status = status;
      }
   }

   /**
    * Snapshot version row
    */
   private static class VersionRow
   {
      YearRow parent;
      KpiSnapshotInfo info;

      VersionRow(YearRow parent, KpiSnapshotInfo info)
      {
         this.parent = parent;
         this.info = info;
      }
   }

   /**
    * Create view
    */
   public KpiSnapshotsView()
   {
      super(LocalizationHelper.getI18n(KpiSnapshotsView.class).tr("Annual Snapshots"), ResourceManager.getImageDescriptor("icons/object-views/history-view.png"), "objects.kpi.snapshots", false);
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
      return 50;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      final String[] names = { i18n.tr("Reporting year"), i18n.tr("State"), i18n.tr("Version"), i18n.tr("Frozen at"), i18n.tr("Frozen by"), i18n.tr("Stale"),
            i18n.tr("First unsettled day"), i18n.tr("Definition set"), i18n.tr("Reason") };
      final int[] widths = { 140, 110, 70, 150, 120, 70, 130, 150, 300 };
      viewer = new SortableTreeViewer(parent, names, widths, 0, SWT.DOWN, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new SnapshotContentProvider());
      viewer.setLabelProvider(new SnapshotLabelProvider());
      viewer.setComparator(new ViewerComparator() {
         @Override
         public int compare(Viewer v, Object e1, Object e2)
         {
            int rc;
            if ((e1 instanceof YearRow) && (e2 instanceof YearRow))
               rc = Integer.compare(((YearRow)e1).status.getYear(), ((YearRow)e2).status.getYear());
            else if ((e1 instanceof VersionRow) && (e2 instanceof VersionRow))
               rc = Integer.compare(((VersionRow)e1).info.getVersion(), ((VersionRow)e2).info.getVersion());
            else
               rc = 0;
            return (viewer.getTree().getSortDirection() == SWT.UP) ? rc : -rc;
         }
      });
      viewer.addSelectionChangedListener((e) -> updateActions());
      viewer.addDoubleClickListener((e) -> {
         if (actionOpen.isEnabled())
            openSnapshot();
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
      actionFreeze = new Action(i18n.tr("&Freeze...")) {
         @Override
         public void run()
         {
            freezeSnapshot();
         }
      };

      actionRefreeze = new Action(i18n.tr("&Re-freeze...")) {
         @Override
         public void run()
         {
            freezeSnapshot();
         }
      };

      actionOpen = new Action(i18n.tr("&Open"), SharedIcons.PREVIEW) {
         @Override
         public void run()
         {
            openSnapshot();
         }
      };

      actionSave = new Action(i18n.tr("&Save raw JSON..."), SharedIcons.SAVE) {
         @Override
         public void run()
         {
            saveSnapshot();
         }
      };

      actionCompare = new Action(i18n.tr("&Compare with live data")) {
         @Override
         public void run()
         {
            compareSnapshot();
         }
      };
   }

   /**
    * Create context menu for snapshot tree
    */
   private void createContextMenu()
   {
      MenuManager menuMgr = new MenuManager();
      menuMgr.setRemoveAllWhenShown(true);
      menuMgr.addMenuListener((m) -> fillMenu(m));
      Menu menu = menuMgr.createContextMenu(viewer.getControl());
      viewer.getControl().setMenu(menu);
   }

   /**
    * Fill context or view menu.
    *
    * @param manager menu manager
    */
   private void fillMenu(IMenuManager manager)
   {
      manager.add(actionOpen);
      manager.add(actionCompare);
      manager.add(actionSave);
      manager.add(new Separator());
      manager.add(actionFreeze);
      manager.add(actionRefreeze);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionOpen);
      manager.add(actionSave);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      fillMenu(manager);
   }

   /**
    * Get selected element if exactly one element is selected.
    *
    * @return selected element or null
    */
   private Object getSingleSelection()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      return (selection.size() == 1) ? selection.getFirstElement() : null;
   }

   /**
    * Get selected reporting year.
    *
    * @return selected reporting year row (year of selected version if version is selected) or null
    */
   private YearRow getSelectedYear()
   {
      Object element = getSingleSelection();
      if (element instanceof YearRow)
         return (YearRow)element;
      if (element instanceof VersionRow)
         return ((VersionRow)element).parent;
      return null;
   }

   /**
    * Get selected snapshot.
    *
    * @return header of selected version (latest version if year is selected) or null
    */
   private KpiSnapshotInfo getSelectedSnapshot()
   {
      Object element = getSingleSelection();
      if (element instanceof YearRow)
         return ((YearRow)element).latest;
      if (element instanceof VersionRow)
         return ((VersionRow)element).info;
      return null;
   }

   /**
    * Update enabled state of actions
    */
   private void updateActions()
   {
      YearRow year = getSelectedYear();
      if ((year != null) && (year.status == null))
         year = null;
      actionFreeze.setEnabled(canManage && (year != null) && "NONE".equals(year.status.getStatus()));
      actionRefreeze.setEnabled(canManage && (year != null) && "FROZEN".equals(year.status.getStatus()));
      boolean snapshotSelected = getSelectedSnapshot() != null;
      actionOpen.setEnabled(snapshotSelected);
      actionSave.setEnabled(snapshotSelected);
      actionCompare.setEnabled(snapshotSelected);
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
         viewer.setInput(new ArrayList<YearRow>());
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
      new Job(i18n.tr("Reading annual KPI snapshots"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiSnapshots snapshots = session.getKpiSnapshots(objectId);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || (getObjectId() != objectId))
                  return;
               viewer.setInput(buildRows(snapshots));
               updateActions();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read annual KPI snapshots of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }

   /**
    * Build rows of reporting years with their versions.
    *
    * @param snapshots annual snapshots
    * @return reporting year rows
    */
   private static List<YearRow> buildRows(KpiSnapshots snapshots)
   {
      List<YearRow> rows = new ArrayList<>();
      Map<Integer, YearRow> byYear = new HashMap<>();
      if (snapshots.getYears() != null)
      {
         for(KpiSnapshotStatus s : snapshots.getYears())
         {
            YearRow row = new YearRow(s);
            rows.add(row);
            byYear.put(s.getYear(), row);
         }
      }
      if (snapshots.getSnapshots() != null)
      {
         for(KpiSnapshotInfo info : snapshots.getSnapshots())
         {
            YearRow row = byYear.get(info.getReportingYear());
            if (row == null)
            {
               // Snapshot of a year outside of reported range
               row = new YearRow(null);
               rows.add(row);
               byYear.put(info.getReportingYear(), row);
            }
            row.versions.add(new VersionRow(row, info));
            boolean latest = ((row.status != null) && (row.status.getSnapshotId() != null)) ? (row.status.getSnapshotId() == info.getId())
                  : ((row.latest == null) || (row.latest.getVersion() < info.getVersion()));
            if (latest)
               row.latest = info;
         }
      }
      return rows;
   }

   /**
    * Freeze new snapshot or new version of snapshot for selected year
    */
   private void freezeSnapshot()
   {
      final YearRow year = getSelectedYear();
      if ((year == null) || (year.status == null))
         return;

      KpiSnapshotFreezeDialog dlg = new KpiSnapshotFreezeDialog(getWindow().getShell(), year.status.getYear(), "FROZEN".equals(year.status.getStatus()) ? year.status.getVersion() : null);
      if (dlg.open() != Window.OK)
         return;

      final long objectId = getObjectId();
      final int reportingYear = year.status.getYear();
      final String reason = dlg.getReason();
      new KpiUpdateJob(i18n.tr("Freezing annual KPI snapshot"), getWindow().getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.freezeKpiSnapshot(objectId, reportingYear, reason);
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> {
               if (!viewer.getControl().isDisposed() && (getObjectId() == objectId))
                  refresh();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot freeze annual KPI snapshot of reporting year {0}", Integer.toString(reportingYear));
         }
      }.start();
   }

   /**
    * Open selected snapshot
    */
   private void openSnapshot()
   {
      final KpiSnapshotInfo info = getSelectedSnapshot();
      if (info == null)
         return;

      final long objectId = getObjectId();
      new Job(i18n.tr("Reading annual KPI snapshot"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiSnapshot snapshot = session.getKpiSnapshot(objectId, info.getId());
            final int format = snapshot.getFormat();
            final KpiWindow window = snapshot.getWindow();
            runInUIThread(() -> {
               if (!viewer.getControl().isDisposed())
                  new KpiSnapshotDialog(getWindow().getShell(), snapshot.getInfo(), format, window).open();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read annual KPI snapshot {0}", Long.toString(info.getId()));
         }
      }.start();
   }

   /**
    * Save content of selected snapshot to file exactly as stored
    */
   private void saveSnapshot()
   {
      final KpiSnapshotInfo info = getSelectedSnapshot();
      if (info == null)
         return;

      final long objectId = getObjectId();
      String fileName = "kpi-snapshot-" + objectId + "-" + info.getReportingYear() + "-v" + info.getVersion() + ".json";
      WidgetHelper.exportFile(this, fileName, new String[] { "*.json", "*.*" }, new String[] { i18n.tr("JSON files"), i18n.tr("All files") }, "application/json", (f) -> {
         KpiSnapshot snapshot = session.getKpiSnapshot(objectId, info.getId());
         Files.write(Paths.get(f), snapshot.getContent());
      });
   }

   /**
    * Compare selected snapshot with KPI window derived from current data for the same reporting year and definition set
    */
   private void compareSnapshot()
   {
      final KpiSnapshotInfo info = getSelectedSnapshot();
      if (info == null)
         return;

      final long objectId = getObjectId();
      new Job(i18n.tr("Comparing annual KPI snapshot with live data"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiSnapshot snapshot = session.getKpiSnapshot(objectId, info.getId());
            final KpiWindow snapshotWindow = snapshot.getWindow();
            int year = info.getReportingYear();
            final KpiWindow liveWindow = session.deriveKpiWindow(objectId, LocalDate.of(year, 1, 1), LocalDate.of(year, 12, 31), info.getSetId());
            runInUIThread(() -> {
               if (!viewer.getControl().isDisposed())
                  new KpiSnapshotComparisonDialog(getWindow().getShell(), snapshot.getInfo(), snapshotWindow, liveWindow).open();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot compare annual KPI snapshot {0} with live data", Long.toString(info.getId()));
         }
      }.start();
   }

   /**
    * Content provider for snapshot tree
    */
   private static class SnapshotContentProvider implements ITreeContentProvider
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
         return (parentElement instanceof YearRow) ? ((YearRow)parentElement).versions.toArray() : new Object[0];
      }

      /**
       * @see org.eclipse.jface.viewers.ITreeContentProvider#getParent(java.lang.Object)
       */
      @Override
      public Object getParent(Object element)
      {
         return (element instanceof VersionRow) ? ((VersionRow)element).parent : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITreeContentProvider#hasChildren(java.lang.Object)
       */
      @Override
      public boolean hasChildren(Object element)
      {
         return (element instanceof YearRow) && !((YearRow)element).versions.isEmpty();
      }
   }

   /**
    * Label provider for snapshot tree
    */
   private class SnapshotLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider, ITableFontProvider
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
         if (element instanceof YearRow)
            return getYearColumnText((YearRow)element, columnIndex);
         return getVersionColumnText((VersionRow)element, columnIndex);
      }

      /**
       * Get column text for reporting year row.
       *
       * @param row reporting year row
       * @param columnIndex column index
       * @return column text
       */
      private String getYearColumnText(YearRow row, int columnIndex)
      {
         KpiSnapshotStatus s = row.status;
         KpiSnapshotInfo latest = row.latest;
         switch(columnIndex)
         {
            case 0:
               return Integer.toString((s != null) ? s.getYear() : latest.getReportingYear());
            case 1:
               return (s != null) ? KpiDisplay.getSnapshotStateText(s.getStatus()) : "";
            case 2:
               return (latest != null) ? Integer.toString(latest.getVersion()) : "";
            case 3:
               return (latest != null) ? KpiDisplay.formatTimestamp(latest.getFrozenAt()) : "";
            case 4:
               return (latest != null) ? KpiDisplay.getFrozenByText(latest.getFrozenBy(), new ViewerElementUpdater(viewer, row)) : "";
            case 5:
               return ((s != null) && (s.getStale() != null)) ? (s.getStale() ? i18n.tr("Yes") : i18n.tr("No")) : "";
            case 6:
               return (s != null) ? KpiDisplay.formatDay(s.getFirstUnsettledDay()) : "";
            case 7:
               return (latest != null) ? formatSet(latest) : "";
            default:
               return "";
         }
      }

      /**
       * Get column text for snapshot version row.
       *
       * @param row snapshot version row
       * @param columnIndex column index
       * @return column text
       */
      private String getVersionColumnText(VersionRow row, int columnIndex)
      {
         KpiSnapshotInfo info = row.info;
         switch(columnIndex)
         {
            case 0:
               return i18n.tr("Version {0}", Integer.toString(info.getVersion()));
            case 1:
               return (info == row.parent.latest) ? i18n.tr("Current") : i18n.tr("Superseded");
            case 2:
               return Integer.toString(info.getVersion());
            case 3:
               return KpiDisplay.formatTimestamp(info.getFrozenAt());
            case 4:
               return KpiDisplay.getFrozenByText(info.getFrozenBy(), new ViewerElementUpdater(viewer, row));
            case 7:
               return formatSet(info);
            case 8:
               return (info.getReason() != null) ? info.getReason().replace('\n', ' ') : "";
            default:
               return "";
         }
      }

      /**
       * Format definition set of snapshot.
       *
       * @param info snapshot header
       * @return formatted definition set
       */
      private String formatSet(KpiSnapshotInfo info)
      {
         return ((info.getSetId() != null) ? info.getSetId() : "") + ((info.getSetVersion() != null) ? " " + info.getSetVersion() : "");
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         if (element instanceof YearRow)
         {
            KpiSnapshotStatus s = ((YearRow)element).status;
            if ((s != null) && (((columnIndex == 5) && Boolean.TRUE.equals(s.getStale())) || ((columnIndex == 1) && "BLOCKED".equals(s.getStatus()))))
               return ThemeEngine.getForegroundColor("List.Error");
            return null;
         }
         VersionRow row = (VersionRow)element;
         return (row.info != row.parent.latest) ? ThemeEngine.getForegroundColor("List.DisabledItem") : null;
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
         return (element instanceof YearRow) ? JFaceResources.getFontRegistry().getBold(JFaceResources.DEFAULT_FONT) : null;
      }
   }
}
