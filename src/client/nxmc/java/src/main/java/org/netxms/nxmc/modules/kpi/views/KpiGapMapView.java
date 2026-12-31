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
import java.util.ArrayList;
import java.util.List;
import java.util.function.BiFunction;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableColorProvider;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.CTabFolder;
import org.eclipse.swt.custom.CTabItem;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.kpi.KpiDiagnostic;
import org.netxms.client.kpi.KpiGapMap;
import org.netxms.client.kpi.KpiLevel;
import org.netxms.client.kpi.KpiSnapshotStatus;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.base.windows.MainWindow;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.xnap.commons.i18n.I18n;

/**
 * Gap map of facility: metering coverage of KPI slots, bindings, proxies, daily input quality, definition set coverage and
 * snapshot states
 */
public class KpiGapMapView extends AbstractKpiView
{
   private static final int FIRST_COMPONENT_COLUMN = 2;

   private final I18n i18n = LocalizationHelper.getI18n(KpiGapMapView.class);

   private Label statusLine;
   private Label windowInfo;
   private Label definitionSetInfo;
   private SortableTableViewer slotViewer;
   private SortableTableViewer bindingViewer;
   private SortableTableViewer rejectedViewer;
   private SortableTableViewer proxyViewer;
   private SortableTableViewer dayViewer;
   private SortableTableViewer modelParameterViewer;
   private SortableTableViewer diagnosticsViewer;
   private SortableTableViewer dataPointViewer;
   private SortableTableViewer snapshotViewer;
   private SortableTableViewer missingDeclarationViewer;

   /**
    * Create view
    */
   public KpiGapMapView()
   {
      super(LocalizationHelper.getI18n(KpiGapMapView.class).tr("KPI Gap Map"), ResourceManager.getImageDescriptor("icons/object-views/status-map.png"), "objects.kpi.gap-map");
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 47;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      Composite content = new Composite(parent, SWT.NONE);
      content.setLayout(new GridLayout());

      createWindowSelector(content);

      statusLine = new Label(content, SWT.NONE);
      statusLine.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      windowInfo = new Label(content, SWT.NONE);
      windowInfo.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      CTabFolder tabFolder = new CTabFolder(content, SWT.BORDER);
      tabFolder.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      createSlotsTab(tabFolder);
      createDaysTab(tabFolder);
      createModelParametersTab(tabFolder);
      createDefinitionSetTab(tabFolder);

      snapshotViewer = createTable(tabFolder,
            new String[] { i18n.tr("Year"), i18n.tr("Status"), i18n.tr("Version"), i18n.tr("Stale"), i18n.tr("Frozen at"), i18n.tr("First unsettled day") },
            new int[] { 70, 120, 70, 70, 160, 140 }, (element, column) -> {
               KpiSnapshotStatus s = (KpiSnapshotStatus)element;
               switch(column)
               {
                  case 0:
                     return Integer.toString(s.getYear());
                  case 1:
                     return s.getStatus();
                  case 2:
                     return (s.getVersion() != null) ? s.getVersion().toString() : "";
                  case 3:
                     return (s.getStale() != null) ? (s.getStale() ? i18n.tr("Yes") : i18n.tr("No")) : "";
                  case 4:
                     return KpiDisplay.formatTimestamp(s.getFrozenAt());
                  case 5:
                     return KpiDisplay.formatDay(s.getFirstUnsettledDay());
                  default:
                     return "";
               }
            }, null, null);
      createTab(tabFolder, i18n.tr("Snapshots"), snapshotViewer.getControl());

      missingDeclarationViewer = createTable(tabFolder, new String[] { i18n.tr("Declaration") }, new int[] { 400 }, (element, column) -> (String)element, null, null);
      createTab(tabFolder, i18n.tr("Missing declarations"), missingDeclarationViewer.getControl());

      tabFolder.setSelection(0);
   }

   /**
    * Create tab with slots and their bindings.
    *
    * @param tabFolder tab folder
    */
   private void createSlotsTab(CTabFolder tabFolder)
   {
      SashForm sashForm = new SashForm(tabFolder, SWT.VERTICAL);

      slotViewer = createTable(sashForm,
            new String[] { i18n.tr("Slot"), i18n.tr("Unit"), i18n.tr("Stored state"), i18n.tr("Effective state"), i18n.tr("Summing level"), i18n.tr("Expected bindings"),
                  i18n.tr("Primary bindings"), i18n.tr("Flags"), i18n.tr("Issues") },
            new int[] { 160, 60, 110, 110, 160, 110, 110, 180, 300 }, (element, column) -> {
               KpiGapMap.Slot s = (KpiGapMap.Slot)element;
               switch(column)
               {
                  case 0:
                     return s.getTag();
                  case 1:
                     return s.getUnit();
                  case 2:
                     return (s.getProfile() != null) ? s.getProfile().getState() : "";
                  case 3:
                     return (s.getEffective() != null) ? s.getEffective().getState() : "";
                  case 4:
                     return formatSummingLevel(s);
                  case 5:
                     return (s.getEffective() != null) ? Integer.toString(s.getEffective().getExpectedBindings()) : "";
                  case 6:
                     return Integer.toString(s.getPrimaryBindings());
                  case 7:
                     return formatSlotFlags(s);
                  case 8:
                     return KpiDisplay.join(s.getIssues());
                  default:
                     return "";
               }
            }, (element, column) -> {
               KpiGapMap.Slot s = (KpiGapMap.Slot)element;
               return ((s.getIssues() != null) && !s.getIssues().isEmpty()) ? ThemeEngine.getForegroundColor("List.Error") : null;
            }, null);
      slotViewer.addSelectionChangedListener((e) -> showSlotDetails());

      CTabFolder detailsFolder = new CTabFolder(sashForm, SWT.BORDER);

      bindingViewer = createTable(detailsFolder,
            new String[] { i18n.tr("DCI ID"), i18n.tr("DCI name"), i18n.tr("Owner"), i18n.tr("Binding object"), i18n.tr("Qualifier"), i18n.tr("Role"), i18n.tr("Kind"),
                  i18n.tr("Samples (observed / expected)"), i18n.tr("Warnings") },
            new int[] { 80, 200, 160, 160, 100, 90, 90, 160, 300 }, (element, column) -> {
               KpiGapMap.Binding b = (KpiGapMap.Binding)element;
               switch(column)
               {
                  case 0:
                     return Long.toString(b.getDciId());
                  case 1:
                     return b.getDciName();
                  case 2:
                     return formatObjectName(b.getOwnerId(), b.getOwnerName());
                  case 3:
                     return formatObjectName(b.getBindingObjectId(), b.getBindingObjectName());
                  case 4:
                     return b.getQualifier();
                  case 5:
                     return b.getRole();
                  case 6:
                     return b.getKind();
                  case 7:
                     return formatSamples(b.getSamples());
                  case 8:
                     return KpiDisplay.join(b.getWarnings());
                  default:
                     return "";
               }
            }, null, null);
      bindingViewer.addDoubleClickListener((e) -> {
         IStructuredSelection selection = bindingViewer.getStructuredSelection();
         if (selection.size() == 1)
         {
            KpiGapMap.Binding b = (KpiGapMap.Binding)selection.getFirstElement();
            MainWindow.switchToObject(b.getOwnerId(), b.getDciId());
         }
      });
      createTab(detailsFolder, i18n.tr("Bindings"), bindingViewer.getControl());

      rejectedViewer = createTable(detailsFolder,
            new String[] { i18n.tr("System tag"), i18n.tr("DCI ID"), i18n.tr("Owner"), i18n.tr("Binding object"), i18n.tr("Reason") },
            new int[] { 200, 80, 160, 160, 400 }, (element, column) -> {
               KpiGapMap.RejectedBinding b = (KpiGapMap.RejectedBinding)element;
               switch(column)
               {
                  case 0:
                     return b.getSystemTag();
                  case 1:
                     return Long.toString(b.getDciId());
                  case 2:
                     return formatObjectName(b.getOwnerId(), b.getOwnerName());
                  case 3:
                     return formatObjectName(b.getBindingObjectId(), b.getBindingObjectName());
                  case 4:
                     return b.getReason();
                  default:
                     return "";
               }
            }, null, null);
      rejectedViewer.addDoubleClickListener((e) -> {
         IStructuredSelection selection = rejectedViewer.getStructuredSelection();
         if (selection.size() == 1)
         {
            KpiGapMap.RejectedBinding b = (KpiGapMap.RejectedBinding)selection.getFirstElement();
            MainWindow.switchToObject(b.getOwnerId(), b.getDciId());
         }
      });
      createTab(detailsFolder, i18n.tr("Rejected bindings"), rejectedViewer.getControl());

      proxyViewer = createTable(detailsFolder,
            new String[] { i18n.tr("ID"), i18n.tr("Kind"), i18n.tr("Daily effect"), i18n.tr("Valid from"), i18n.tr("Valid to"), i18n.tr("Days in force"), i18n.tr("Justification") },
            new int[] { 70, 120, 110, 100, 100, 100, 400 }, (element, column) -> {
               KpiGapMap.Proxy p = (KpiGapMap.Proxy)element;
               switch(column)
               {
                  case 0:
                     return Long.toString(p.getId());
                  case 1:
                     return p.getKind();
                  case 2:
                     return KpiDisplay.formatNumber(p.getDailyEffect(), 3);
                  case 3:
                     return KpiDisplay.formatDay(p.getValidFrom());
                  case 4:
                     return KpiDisplay.formatDay(p.getValidTo());
                  case 5:
                     return Integer.toString(p.getDaysInForce());
                  case 6:
                     return p.getJustification();
                  default:
                     return "";
               }
            }, null, null);
      createTab(detailsFolder, i18n.tr("Proxies in force"), proxyViewer.getControl());
      detailsFolder.setSelection(0);

      sashForm.setWeights(new int[] { 55, 45 });
      createTab(tabFolder, i18n.tr("Slots"), sashForm);
   }

   /**
    * Create tab with quality of daily inputs.
    *
    * @param tabFolder tab folder
    */
   private void createDaysTab(CTabFolder tabFolder)
   {
      SashForm sashForm = new SashForm(tabFolder, SWT.VERTICAL);

      String[] names = new String[KpiDisplay.COMPONENTS.length + FIRST_COMPONENT_COLUMN];
      int[] widths = new int[names.length];
      names[0] = i18n.tr("Day");
      widths[0] = 100;
      names[1] = i18n.tr("State");
      widths[1] = 100;
      for(int i = 0; i < KpiDisplay.COMPONENTS.length; i++)
      {
         names[i + FIRST_COMPONENT_COLUMN] = KpiDisplay.COMPONENTS[i];
         widths[i + FIRST_COMPONENT_COLUMN] = 110;
      }
      dayViewer = createTable(sashForm, names, widths, (element, column) -> {
         KpiGapMap.Day d = (KpiGapMap.Day)element;
         if (column == 0)
            return KpiDisplay.formatDay(d.getDay());
         if (column == 1)
            return d.getState();
         return getDayQuality(d, column);
      }, (element, column) -> KpiDisplay.getQualityForeground(getDayQuality((KpiGapMap.Day)element, column)),
            (element, column) -> KpiDisplay.getQualityBackground(getDayQuality((KpiGapMap.Day)element, column)));
      dayViewer.addSelectionChangedListener((e) -> {
         IStructuredSelection selection = dayViewer.getStructuredSelection();
         KpiGapMap.Day d = (selection.size() == 1) ? (KpiGapMap.Day)selection.getFirstElement() : null;
         diagnosticsViewer.setInput(((d != null) && (d.getDiagnostics() != null)) ? d.getDiagnostics() : new ArrayList<KpiDiagnostic>());
      });

      diagnosticsViewer = createTable(sashForm,
            new String[] { i18n.tr("Code"), i18n.tr("Component"), i18n.tr("DCI ID"), i18n.tr("From"), i18n.tr("To"), i18n.tr("Detail") },
            new int[] { 200, 110, 80, 160, 160, 200 }, (element, column) -> {
               KpiDiagnostic d = (KpiDiagnostic)element;
               switch(column)
               {
                  case 0:
                     return d.getCode();
                  case 1:
                     return d.getComponent();
                  case 2:
                     return (d.getDciId() != null) ? d.getDciId().toString() : "";
                  case 3:
                     return KpiDisplay.formatTimestamp(d.getFrom());
                  case 4:
                     return KpiDisplay.formatTimestamp(d.getTo());
                  case 5:
                     return KpiDisplay.formatDiagnosticDetail(d);
                  default:
                     return "";
               }
            }, null, null);

      sashForm.setWeights(new int[] { 70, 30 });
      createTab(tabFolder, i18n.tr("Days"), sashForm);
   }

   /**
    * Create tab with model parameters of computation provider.
    *
    * @param tabFolder tab folder
    */
   private void createModelParametersTab(CTabFolder tabFolder)
   {
      modelParameterViewer = createTable(tabFolder,
            new String[] { i18n.tr("Parameter"), i18n.tr("Object"), i18n.tr("Value"), i18n.tr("Unit"), i18n.tr("Effective from"), i18n.tr("Set ID"), i18n.tr("Description") },
            new int[] { 160, 200, 160, 80, 110, 80, 400 }, (element, column) -> {
               ModelParameterRow r = (ModelParameterRow)element;
               switch(column)
               {
                  case 0:
                     return r.parameter.getName();
                  case 1:
                     return (r.value != null) ? KpiDisplay.formatModelParameterObject(r.value.getObjectId(), r.value.getObjectName()) : "";
                  case 2:
                     if (r.value != null)
                        return Double.toString(r.value.getValue());
                     return r.parameter.isMissing() ? i18n.tr("missing") : "";
                  case 3:
                     return r.parameter.getUnit();
                  case 4:
                     return (r.value != null) ? KpiDisplay.formatDay(r.value.getEffectiveFrom()) : "";
                  case 5:
                     return (r.value != null) ? Long.toString(r.value.getSetId()) : "";
                  case 6:
                     return r.parameter.getDescription();
                  default:
                     return "";
               }
            }, (element, column) -> ((ModelParameterRow)element).parameter.isMissing() ? ThemeEngine.getForegroundColor("List.Error") : null, null);
      createTab(tabFolder, i18n.tr("Model parameters"), modelParameterViewer.getControl());
   }

   /**
    * Create tab with data points of definition set.
    *
    * @param tabFolder tab folder
    */
   private void createDefinitionSetTab(CTabFolder tabFolder)
   {
      Composite area = new Composite(tabFolder, SWT.NONE);
      area.setLayout(new GridLayout());

      definitionSetInfo = new Label(area, SWT.NONE);
      definitionSetInfo.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      dataPointViewer = createTable(area, new String[] { i18n.tr("Data point"), i18n.tr("Slot"), i18n.tr("Ledger"), i18n.tr("Satisfied") },
            new int[] { 200, 200, 200, 90 }, (element, column) -> {
               KpiGapMap.DataPoint p = (KpiGapMap.DataPoint)element;
               switch(column)
               {
                  case 0:
                     return p.getId();
                  case 1:
                     return (p.getDeductedSlot() != null) ? p.getSlot() + " - " + p.getDeductedSlot() : p.getSlot();
                  case 2:
                     return p.getLedger();
                  case 3:
                     return p.isSatisfied() ? i18n.tr("Yes") : i18n.tr("No");
                  default:
                     return "";
               }
            }, (element, column) -> ((KpiGapMap.DataPoint)element).isSatisfied() ? null : ThemeEngine.getForegroundColor("List.Error"), null);
      dataPointViewer.getControl().setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      createTab(tabFolder, i18n.tr("Definition set"), area);
   }

   /**
    * Create tab.
    *
    * @param tabFolder tab folder
    * @param name tab name
    * @param control tab control
    */
   private static void createTab(CTabFolder tabFolder, String name, Control control)
   {
      CTabItem tab = new CTabItem(tabFolder, SWT.NONE);
      tab.setText(name);
      tab.setControl(control);
   }

   /**
    * Create table.
    *
    * @param parent parent composite
    * @param names column names
    * @param widths column widths
    * @param textProvider cell text provider
    * @param foregroundProvider cell foreground color provider (may be null)
    * @param backgroundProvider cell background color provider (may be null)
    * @return table viewer
    */
   private static SortableTableViewer createTable(Composite parent, String[] names, int[] widths, BiFunction<Object, Integer, String> textProvider,
         BiFunction<Object, Integer, Color> foregroundProvider, BiFunction<Object, Integer, Color> backgroundProvider)
   {
      SortableTableViewer viewer = new SortableTableViewer(parent, names, widths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new ArrayContentProvider());
      CellLabelProvider labelProvider = new CellLabelProvider(textProvider, foregroundProvider, backgroundProvider);
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider));
      return viewer;
   }

   /**
    * Format object name for display.
    *
    * @param id object ID
    * @param name object name (null if not accessible)
    * @return formatted name
    */
   private static String formatObjectName(long id, String name)
   {
      if (id == 0)
         return "";
      return (name != null) ? name : "[" + id + "]";
   }

   /**
    * Format sample presence.
    *
    * @param samples sample presence (may be null)
    * @return formatted sample presence
    */
   private static String formatSamples(KpiGapMap.SamplePresence samples)
   {
      if (samples == null)
         return "";
      return ((samples.getObserved() != null) ? samples.getObserved().toString() : "?") + " / " + ((samples.getExpected() != null) ? samples.getExpected().toString() : "?");
   }

   /**
    * Format summing level of slot.
    *
    * @param s slot
    * @return formatted summing level
    */
   private String formatSummingLevel(KpiGapMap.Slot s)
   {
      KpiLevel level = (s.getEffective() != null) ? s.getEffective().getSummingLevel() : null;
      if ((level == null) && (s.getProfile() != null))
         level = s.getProfile().getSummingLevel();
      if (level == null)
         return "";
      StringBuilder sb = new StringBuilder(KpiDisplay.formatLevel(level));
      if ((s.getEffective() != null) && !s.getEffective().isSummingLevelDeclared())
         sb.append(i18n.tr(" (default)"));
      return sb.toString();
   }

   /**
    * Format flags of slot.
    *
    * @param s slot
    * @return formatted flags
    */
   private String formatSlotFlags(KpiGapMap.Slot s)
   {
      List<String> flags = new ArrayList<>();
      if (s.isRetired())
         flags.add(i18n.tr("retired"));
      if (s.isDeferred())
         flags.add(i18n.tr("deferred"));
      if (s.isContext())
         flags.add(i18n.tr("context"));
      if (s.isRequiredByProvider())
         flags.add(i18n.tr("required by provider"));
      return KpiDisplay.join(flags);
   }

   /**
    * Get quality of component input of a day for given column.
    *
    * @param d day
    * @param column column index
    * @return quality or empty string
    */
   private static String getDayQuality(KpiGapMap.Day d, int column)
   {
      if ((column < FIRST_COMPONENT_COLUMN) || (d.getComponents() == null))
         return "";
      String quality = d.getComponents().get(KpiDisplay.COMPONENTS[column - FIRST_COMPONENT_COLUMN]);
      return (quality != null) ? quality : "";
   }

   /**
    * Show details of selected slot
    */
   private void showSlotDetails()
   {
      IStructuredSelection selection = slotViewer.getStructuredSelection();
      KpiGapMap.Slot s = (selection.size() == 1) ? (KpiGapMap.Slot)selection.getFirstElement() : null;
      bindingViewer.setInput(((s != null) && (s.getBindings() != null)) ? s.getBindings() : new ArrayList<Object>());
      rejectedViewer.setInput(((s != null) && (s.getRejected() != null)) ? s.getRejected() : new ArrayList<Object>());
      proxyViewer.setInput(((s != null) && (s.getProxies() != null)) ? s.getProxies() : new ArrayList<Object>());
   }

   /**
    * @see org.netxms.nxmc.modules.kpi.views.AbstractKpiView#clearContent()
    */
   @Override
   protected void clearContent()
   {
      showGapMap(null);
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

      final LocalDate from = windowSelector.getFrom();
      final LocalDate to = windowSelector.getTo();
      final int requestId = startRequest();
      new Job(i18n.tr("Reading KPI gap map"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiGapMap gapMap = session.getKpiGapMap(objectId, from, to);
            runInUIThread(() -> {
               if (!statusLine.isDisposed() && !isOutdatedRequest(requestId))
                  showGapMap(gapMap);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read KPI gap map of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }

   /**
    * Show gap map.
    *
    * @param gapMap gap map or null to clear
    */
   private void showGapMap(KpiGapMap gapMap)
   {
      if (gapMap == null)
      {
         statusLine.setText("");
         windowInfo.setText("");
         definitionSetInfo.setText("");
         slotViewer.setInput(new Object[0]);
         dayViewer.setInput(new Object[0]);
         modelParameterViewer.setInput(new Object[0]);
         dataPointViewer.setInput(new Object[0]);
         snapshotViewer.setInput(new Object[0]);
         missingDeclarationViewer.setInput(new Object[0]);
         showSlotDetails();
         diagnosticsViewer.setInput(new Object[0]);
         return;
      }

      if (gapMap.getEngine() != null)
      {
         statusLine.setText(KpiDisplay.formatEngineStatus(gapMap.getEngine()));
         updateEngineWarning(gapMap.getEngine());
      }
      else
      {
         statusLine.setText("");
      }

      StringBuilder sb = new StringBuilder();
      sb.append(i18n.tr("Days {0} to {1}", KpiDisplay.formatDay(gapMap.getFirstDay()), KpiDisplay.formatDay(gapMap.getLastDay())));
      KpiGapMap.EitBasis basis = gapMap.getEitBasis();
      if (basis != null)
      {
         sb.append("   ");
         sb.append(i18n.tr("Estimated IT energy: {0} kWh, lowest measurement basis {1}; shares by basis: {2}", KpiDisplay.formatNumber(basis.getEstimatedEnergy(), 1),
               (basis.getLowest() != null) ? basis.getLowest().toString() : i18n.tr("none"), KpiDisplay.formatBasisShares(basis.getShare())));
      }
      windowInfo.setText(sb.toString());

      KpiGapMap.DefinitionSet set = gapMap.getDefinitionSet();
      if (set != null)
      {
         definitionSetInfo.setText(i18n.tr("Definition set: {0} {1}", (set.getSetId() != null) ? set.getSetId() : "", (set.getSetVersion() != null) ? set.getSetVersion() : ""));
         dataPointViewer.setInput((set.getDataPoints() != null) ? set.getDataPoints() : new ArrayList<Object>());
      }
      else
      {
         definitionSetInfo.setText(i18n.tr("No definition set in force"));
         dataPointViewer.setInput(new Object[0]);
      }

      slotViewer.setInput((gapMap.getSlots() != null) ? gapMap.getSlots() : new ArrayList<Object>());
      showSlotDetails();
      dayViewer.setInput((gapMap.getDays() != null) ? gapMap.getDays() : new ArrayList<Object>());
      diagnosticsViewer.setInput(new Object[0]);
      modelParameterViewer.setInput(createModelParameterRows(gapMap));
      snapshotViewer.setInput((gapMap.getSnapshots() != null) ? gapMap.getSnapshots() : new ArrayList<Object>());
      missingDeclarationViewer.setInput((gapMap.getMissingDeclarations() != null) ? gapMap.getMissingDeclarations() : new ArrayList<Object>());
      statusLine.getParent().layout(true, true);
   }

   /**
    * Create table rows for model parameters: one for each value in force, and one for parameter without values.
    *
    * @param gapMap gap map
    * @return table rows
    */
   private static List<ModelParameterRow> createModelParameterRows(KpiGapMap gapMap)
   {
      List<ModelParameterRow> rows = new ArrayList<>();
      if (gapMap.getModelParameters() == null)
         return rows;
      for(KpiGapMap.ModelParameter p : gapMap.getModelParameters())
      {
         if ((p.getValues() == null) || p.getValues().isEmpty())
         {
            rows.add(new ModelParameterRow(p, null));
            continue;
         }
         for(KpiGapMap.ModelParameterValue v : p.getValues())
            rows.add(new ModelParameterRow(p, v));
      }
      return rows;
   }

   /**
    * Row of model parameter table
    */
   private static class ModelParameterRow
   {
      final KpiGapMap.ModelParameter parameter;
      final KpiGapMap.ModelParameterValue value;

      /**
       * Create row.
       *
       * @param parameter model parameter
       * @param value value in force or null
       */
      ModelParameterRow(KpiGapMap.ModelParameter parameter, KpiGapMap.ModelParameterValue value)
      {
         this.parameter = parameter;
         this.value = value;
      }
   }

   /**
    * Label provider with text and foreground color supplied by functions
    */
   private static class CellLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
   {
      private BiFunction<Object, Integer, String> textProvider;
      private BiFunction<Object, Integer, Color> foregroundProvider;
      private BiFunction<Object, Integer, Color> backgroundProvider;

      /**
       * Create label provider.
       *
       * @param textProvider cell text provider
       * @param foregroundProvider cell foreground color provider (may be null)
       * @param backgroundProvider cell background color provider (may be null)
       */
      CellLabelProvider(BiFunction<Object, Integer, String> textProvider, BiFunction<Object, Integer, Color> foregroundProvider, BiFunction<Object, Integer, Color> backgroundProvider)
      {
         this.textProvider = textProvider;
         this.foregroundProvider = foregroundProvider;
         this.backgroundProvider = backgroundProvider;
      }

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
         String text = textProvider.apply(element, columnIndex);
         return (text != null) ? text : "";
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         return (foregroundProvider != null) ? foregroundProvider.apply(element, columnIndex) : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
       */
      @Override
      public Color getBackground(Object element, int columnIndex)
      {
         return (backgroundProvider != null) ? backgroundProvider.apply(element, columnIndex) : null;
      }
   }
}
