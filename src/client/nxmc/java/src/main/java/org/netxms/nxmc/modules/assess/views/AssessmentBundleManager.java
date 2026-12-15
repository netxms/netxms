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

import java.io.File;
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
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.FileDialog;
import org.eclipse.swt.widgets.Text;
import org.netxms.client.NXCSession;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.assess.AdvisoryDataStatus;
import org.netxms.client.assess.AssessmentBundle;
import org.netxms.client.assess.BundleEnrichmentState;
import org.netxms.client.assess.BundleImportResult;
import org.netxms.client.assess.BundleType;
import org.netxms.client.constants.ObjectStatus;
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
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Assessment bundle manager: advisory data in use (bundles it came from, its size, firmware platforms it covers),
 * history of bundle imports with import reports, and import of bundles
 */
public class AssessmentBundleManager extends ConfigurationView implements SessionListener
{
   private final I18n i18n = LocalizationHelper.getI18n(AssessmentBundleManager.class);

   public static final int COL_ID = 0;
   public static final int COL_IMPORT_TIME = 1;
   public static final int COL_RESULT = 2;
   public static final int COL_TYPE = 3;
   public static final int COL_PUBLISHER = 4;
   public static final int COL_SEQUENCE = 5;
   public static final int COL_CREATION_TIME = 6;
   public static final int COL_RECORDS = 7;
   public static final int COL_SKIPPED = 8;
   public static final int COL_ENRICHMENT = 9;
   public static final int COL_USER = 10;
   public static final int COL_KEY_ID = 11;

   public static final int COL_PLATFORM_ID = 0;
   public static final int COL_PLATFORM_NAME = 1;
   public static final int COL_PLATFORM_VENDOR = 2;
   public static final int COL_PLATFORM_SCHEME = 3;
   public static final int COL_PLATFORM_ENTRIES = 4;
   public static final int COL_PLATFORM_ORIGIN = 5;
   public static final int COL_PLATFORM_STATE = 6;

   private NXCSession session;
   private boolean canManage;
   private Text status;
   private SortableTableViewer bundleViewer;
   private BundleFilter filter = new BundleFilter();
   private Text report;
   private SortableTableViewer platformViewer;
   private int reportOwner = 0;   // ID of import record whose report is shown
   private Action actionImport;
   private Action actionForcedImport;

   /**
    * Create assessment bundle manager view
    */
   public AssessmentBundleManager()
   {
      super(LocalizationHelper.getI18n(AssessmentBundleManager.class).tr("Assessment Bundles"), ResourceManager.getImageDescriptor("icons/package.png"),
            "config.assessment-bundles", true);
      session = Registry.getSession();
      canManage = (session.getUserSystemRights() & UserAccessRights.SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES) != 0;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   public void createContent(Composite parent)
   {
      GridLayout layout = new GridLayout();
      layout.marginHeight = 0;
      layout.marginWidth = 0;
      layout.verticalSpacing = 0;
      parent.setLayout(layout);

      status = new Text(parent, SWT.MULTI | SWT.READ_ONLY | SWT.WRAP);
      GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.horizontalIndent = WidgetHelper.INNER_SPACING;
      gd.verticalIndent = WidgetHelper.INNER_SPACING;
      status.setLayoutData(gd);
      status.setBackground(parent.getBackground());

      SashForm sashForm = new SashForm(parent, SWT.VERTICAL);
      sashForm.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      final String[] bundleColumns = { i18n.tr("ID"), i18n.tr("Import time"), i18n.tr("Result"), i18n.tr("Type"), i18n.tr("Publisher"), i18n.tr("Sequence"), i18n.tr("Created"),
            i18n.tr("Records"), i18n.tr("Skipped"), i18n.tr("Enrichment data"), i18n.tr("Imported by"), i18n.tr("Key ID") };
      final int[] bundleColumnWidths = { 70, 150, 260, 110, 180, 100, 150, 90, 90, 200, 150, 270 };
      bundleViewer = new SortableTableViewer(sashForm, bundleColumns, bundleColumnWidths, COL_ID, SWT.DOWN, SWT.SINGLE | SWT.FULL_SELECTION, "AssessmentBundleManager.Bundles");
      bundleViewer.setContentProvider(new ArrayContentProvider());
      bundleViewer.setLabelProvider(new BundleLabelProvider());
      bundleViewer.setComparator(new BundleComparator());
      bundleViewer.addFilter(filter);
      setFilterClient(bundleViewer, filter);
      bundleViewer.addSelectionChangedListener((event) -> onBundleSelectionChange());

      SashForm detailsArea = new SashForm(sashForm, SWT.HORIZONTAL);
      report = new Text(detailsArea, SWT.MULTI | SWT.READ_ONLY | SWT.WRAP | SWT.V_SCROLL);

      final String[] platformColumns = { i18n.tr("Platform"), i18n.tr("Name"), i18n.tr("Vendor"), i18n.tr("Version scheme"), i18n.tr("Affects entries"), i18n.tr("Defined by"),
            i18n.tr("State") };
      final int[] platformColumnWidths = { 150, 220, 180, 130, 120, 110, 250 };
      platformViewer = new SortableTableViewer(detailsArea, platformColumns, platformColumnWidths, COL_PLATFORM_ID, SWT.UP, SWT.SINGLE | SWT.FULL_SELECTION,
            "AssessmentBundleManager.Platforms");
      platformViewer.setContentProvider(new ArrayContentProvider());
      platformViewer.setLabelProvider(new PlatformLabelProvider());
      platformViewer.setComparator(new PlatformComparator());
      detailsArea.setWeights(new int[] { 40, 60 });

      sashForm.setWeights(new int[] { 55, 45 });

      createActions();

      MenuManager menuManager = new MenuManager();
      menuManager.setRemoveAllWhenShown(true);
      menuManager.addMenuListener((m) -> fillLocalMenu(m));
      bundleViewer.getControl().setMenu(menuManager.createContextMenu(bundleViewer.getControl()));

      session.addListener(this);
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
      bundleViewer.getControl().setFocus();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#dispose()
    */
   @Override
   public void dispose()
   {
      session.removeListener(this);
      super.dispose();
   }

   /**
    * @see org.netxms.client.SessionListener#notificationHandler(org.netxms.client.SessionNotification)
    */
   @Override
   public void notificationHandler(SessionNotification n)
   {
      if (n.getCode() == SessionNotification.ADVISORY_DATA_CHANGED)
      {
         getDisplay().asyncExec(() -> {
            if (!bundleViewer.getControl().isDisposed())
               refresh();
         });
      }
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionImport = new Action(i18n.tr("&Import bundle..."), SharedIcons.IMPORT) {
         @Override
         public void run()
         {
            importBundle(false);
         }
      };
      actionImport.setEnabled(canManage);

      actionForcedImport = new Action(i18n.tr("Import bundle with &rollback protection turned off...")) {
         @Override
         public void run()
         {
            importBundle(true);
         }
      };
      actionForcedImport.setEnabled(canManage);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionImport);
      manager.add(actionForcedImport);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionImport);
   }

   /**
    * Import bundle from file selected by user.
    *
    * @param force true to turn off rollback protection
    */
   private void importBundle(final boolean force)
   {
      if (force && !MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Import Assessment Bundle"),
            i18n.tr("Rollback protection refuses a bundle that is not newer than the bundle of the same publisher imported last. Without it advisory data in use can be replaced by older data.\n\nDo you want to import a bundle with rollback protection turned off?")))
         return;

      FileDialog dlg = new FileDialog(getWindow().getShell(), SWT.OPEN);
      WidgetHelper.setFileDialogFilterExtensions(dlg, new String[] { "*.nxab", "*.*" });
      WidgetHelper.setFileDialogFilterNames(dlg, new String[] { i18n.tr("Assessment bundles"), i18n.tr("All files") });
      final String fileName = dlg.open();
      if (fileName == null)
         return;

      new Job(i18n.tr("Importing assessment bundle"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final BundleImportResult result = session.importAssessmentBundle(new File(fileName), force, null);
            runInUIThread(() -> {
               if (bundleViewer.getControl().isDisposed())
                  return;
               showImportResult(result);
               if (result.getBundle() != null)
                  reportOwner = result.getBundle().getId();
               refresh();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot import assessment bundle");
         }
      }.start();
   }

   /**
    * Tell user what was done with the bundle.
    *
    * @param result import result
    */
   private void showImportResult(BundleImportResult result)
   {
      final String title = i18n.tr("Import Assessment Bundle");
      if (!result.isVerified())
      {
         MessageDialogHelper.openError(getWindow().getShell(), title, String.format(i18n.tr("File is not accepted as assessment bundle: %s"), result.getMessage()));
         return;
      }

      AssessmentBundle bundle = result.getBundle();
      if (!result.isImported())
      {
         MessageDialogHelper.openWarning(getWindow().getShell(), title,
               String.format(i18n.tr("Bundle of publisher \"%s\" with sequence number %d is authentic but was not imported: %s"), bundle.getPublisher(), bundle.getSequence(), result.getMessage()));
         return;
      }

      StringBuilder sb = new StringBuilder();
      sb.append(String.format(i18n.tr("Bundle of publisher \"%s\" with sequence number %d is imported. Records: %d, skipped as not valid: %d."), bundle.getPublisher(),
            bundle.getSequence(), bundle.getRecordCount(), bundle.getSkippedRecordCount()));
      if (bundle.getEnrichmentState() == BundleEnrichmentState.OUTDATED)
         sb.append("\n\n").append(i18n.tr("Enrichment data of the bundle is older than enrichment data in use and was not imported."));
      if (result.isPublisherChanged())
         sb.append("\n\n").append(i18n.tr("Publisher of the data differs from publisher of the data that was in use before."));
      sb.append("\n\n").append(i18n.tr("Details are in the import report."));
      MessageDialogHelper.openInformation(getWindow().getShell(), title, sb.toString());
   }

   /**
    * Handle change of bundle selection: show import report of selected record
    */
   private void onBundleSelectionChange()
   {
      IStructuredSelection selection = bundleViewer.getStructuredSelection();
      final int id = (selection.size() == 1) ? ((AssessmentBundle)selection.getFirstElement()).getId() : 0;
      if (id == reportOwner)
         return;

      reportOwner = id;
      report.setText("");
      if (id != 0)
         loadReport(id);
   }

   /**
    * Load import report. Report is shown only if its import record is still the selected one.
    *
    * @param id ID of import record
    */
   private void loadReport(final int id)
   {
      new Job(i18n.tr("Loading import report"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final AssessmentBundle bundle = session.getAssessmentBundle(id);
            runInUIThread(() -> {
               if (!report.isDisposed() && (id == reportOwner))
                  report.setText(formatReport(bundle));
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load import report");
         }
      }.start();
   }

   /**
    * Get number from import report
    */
   private static int getCount(JsonObject report, String name)
   {
      JsonElement e = report.get(name);
      return ((e != null) && e.isJsonPrimitive() && e.getAsJsonPrimitive().isNumber()) ? e.getAsInt() : 0;
   }

   /**
    * Format import report of a bundle as text.
    *
    * @param bundle import record with report
    * @return report text
    */
   private String formatReport(AssessmentBundle bundle)
   {
      JsonObject json;
      try
      {
         json = JsonParser.parseString(bundle.getImportReport()).getAsJsonObject();
      }
      catch(Exception e)
      {
         return bundle.getImportReport();
      }

      StringBuilder sb = new StringBuilder();
      sb.append(String.format(i18n.tr("Import report of bundle %d"), bundle.getId())).append('\n');

      JsonElement error = json.get("error");
      if ((error != null) && error.isJsonPrimitive())
         sb.append('\n').append(String.format(i18n.tr("Bundle was not imported: %s"), error.getAsString())).append('\n');

      sb.append('\n').append(String.format(i18n.tr("Vendors: %d (%d skipped)"), getCount(json, "vendors"), getCount(json, "vendorsSkipped")));
      sb.append('\n').append(String.format(i18n.tr("Platforms: %d (%d skipped, %d not usable by this server)"), getCount(json, "platforms"), getCount(json, "platformsSkipped"),
            getCount(json, "platformsDisabled")));
      sb.append('\n').append(String.format(i18n.tr("Vulnerability records: %d (%d skipped, %d affects entries not supported)"), getCount(json, "records"),
            getCount(json, "recordsSkipped"), getCount(json, "unsupportedEntries")));
      sb.append('\n').append(String.format(i18n.tr("Rules: %d (%d skipped, %d with condition that is not supported)"), getCount(json, "rules"), getCount(json, "rulesSkipped"),
            getCount(json, "rulesUnsupported")));
      sb.append('\n').append(String.format(i18n.tr("Enrichment records: %d (%d skipped)"), getCount(json, "enrichment"), getCount(json, "enrichmentSkipped")));

      JsonElement messages = json.get("messages");
      if ((messages != null) && messages.isJsonArray() && (messages.getAsJsonArray().size() > 0))
      {
         sb.append("\n\n").append(i18n.tr("Messages:"));
         for(JsonElement m : messages.getAsJsonArray())
            if (m.isJsonPrimitive())
               sb.append('\n').append(m.getAsString());
         int dropped = getCount(json, "droppedMessages");
         if (dropped > 0)
            sb.append('\n').append(String.format(i18n.tr("(%d more messages are not recorded)"), dropped));
      }
      return sb.toString();
   }

   /**
    * Describe bundle that data in use came from
    */
   private String describeSource(AssessmentBundle bundle)
   {
      return String.format(i18n.tr("publisher \"%s\", sequence number %d, created %s, imported %s"), bundle.getPublisher(), bundle.getSequence(),
            AssessmentLabels.formatDateTime(bundle.getCreationTime()), AssessmentLabels.formatDateTime(bundle.getImportTime()));
   }

   /**
    * Describe advisory data in use.
    *
    * @param data status of advisory data
    * @return description
    */
   private String formatStatus(AdvisoryDataStatus data)
   {
      StringBuilder sb = new StringBuilder();
      if (data.getDatasetBundle() != null)
      {
         sb.append(String.format(i18n.tr("Advisory data in use: %s"), describeSource(data.getDatasetBundle())));
         sb.append('\n').append(String.format(i18n.tr("Vulnerability records: %d, affects entries: %d, vendors: %d, platforms: %d"), data.getVulnerabilityCount(),
               data.getAffectsEntryCount(), data.getVendorCount(), data.getPlatforms().size()));
      }
      else
      {
         sb.append(i18n.tr("No advisory data is imported."));
      }
      sb.append('\n').append(String.format(i18n.tr("Advisory rules: %d, active: %d"), data.getRuleCount(), data.getActiveRuleCount()));
      if (data.getEnrichmentBundle() != null)
      {
         sb.append('\n').append(String.format(i18n.tr("Enrichment data in use: %s"), describeSource(data.getEnrichmentBundle())));
         sb.append('\n').append(String.format(i18n.tr("Enrichment records: %d, vulnerabilities known to be exploited: %d"), data.getEnrichmentRecordCount(), data.getKnownExploitedCount()));
      }
      else
      {
         sb.append('\n').append(i18n.tr("No enrichment data is imported."));
      }
      if (!canManage)
         sb.append('\n').append(i18n.tr("Import history is shown to users who have the right to manage compliance policies."));
      return sb.toString();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      new Job(i18n.tr("Loading assessment bundles"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final AdvisoryDataStatus data = session.getAdvisoryDataStatus();
            // Import history is available only to users who can import bundles
            final List<AssessmentBundle> bundles = canManage ? session.getAssessmentBundles() : new ArrayList<AssessmentBundle>(0);
            runInUIThread(() -> {
               if (bundleViewer.getControl().isDisposed())
                  return;

               status.setText(formatStatus(data));
               status.getParent().layout(true, true);
               platformViewer.setInput(data.getPlatforms().toArray());

               int selectedId = reportOwner;
               reportOwner = 0;
               bundleViewer.setInput(bundles.toArray());
               for(AssessmentBundle b : bundles)
               {
                  if (b.getId() == selectedId)
                  {
                     bundleViewer.setSelection(new StructuredSelection(b), true);
                     break;
                  }
               }
               onBundleSelectionChange();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load assessment bundles");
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
    * Get name of user who imported the bundle
    */
   private String getUserName(AssessmentBundle b)
   {
      AbstractUserObject user = session.findUserDBObjectById(b.getUserId(), new ViewerElementUpdater(bundleViewer, b));
      return (user != null) ? user.getName() : ("[" + b.getUserId() + "]");
   }

   /**
    * Describe result of import
    */
   private String getResultText(AssessmentBundle b)
   {
      if (!b.isImported())
         return i18n.tr("Rejected");
      return b.isForced() ? i18n.tr("Imported (rollback protection turned off)") : i18n.tr("Imported");
   }

   /**
    * Describe what was done with enrichment data of the bundle
    */
   private String getEnrichmentText(AssessmentBundle b)
   {
      switch(b.getEnrichmentState())
      {
         case IMPORTED:
            return i18n.tr("Imported");
         case OUTDATED:
            return i18n.tr("Not imported (older than data in use)");
         default:
            return "";
      }
   }

   /**
    * Label provider for import history
    */
   private class BundleLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         if (columnIndex != COL_RESULT)
            return null;
         return StatusDisplayInfo.getStatusImage(((AssessmentBundle)element).isImported() ? ObjectStatus.NORMAL : ObjectStatus.MAJOR);
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         AssessmentBundle b = (AssessmentBundle)element;
         switch(columnIndex)
         {
            case COL_ID:
               return Integer.toString(b.getId());
            case COL_IMPORT_TIME:
               return AssessmentLabels.formatDateTime(b.getImportTime());
            case COL_RESULT:
               return getResultText(b);
            case COL_TYPE:
               return AssessmentLabels.getBundleTypeName(b);
            case COL_PUBLISHER:
               return (b.getType() == BundleType.POLICY_PACK) ? (b.getPublisher() + " (" + b.getPackId() + ")") : b.getPublisher();
            case COL_SEQUENCE:
               return Long.toString(b.getSequence());
            case COL_CREATION_TIME:
               return AssessmentLabels.formatDateTime(b.getCreationTime());
            case COL_RECORDS:
               return Integer.toString(b.getRecordCount());
            case COL_SKIPPED:
               return Integer.toString(b.getSkippedRecordCount());
            case COL_ENRICHMENT:
               return getEnrichmentText(b);
            case COL_USER:
               return getUserName(b);
            case COL_KEY_ID:
               return b.getKeyId();
         }
         return null;
      }
   }

   /**
    * Comparator for import history
    */
   private class BundleComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         AssessmentBundle b1 = (AssessmentBundle)e1;
         AssessmentBundle b2 = (AssessmentBundle)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_RESULT:
               result = getResultText(b1).compareToIgnoreCase(getResultText(b2));
               break;
            case COL_TYPE:
               result = b1.getType().getValue() - b2.getType().getValue();
               break;
            case COL_PUBLISHER:
               result = b1.getPublisher().compareToIgnoreCase(b2.getPublisher());
               break;
            case COL_SEQUENCE:
               result = Long.compare(b1.getSequence(), b2.getSequence());
               break;
            case COL_CREATION_TIME:
               result = b1.getCreationTime().compareTo(b2.getCreationTime());
               break;
            case COL_RECORDS:
               result = b1.getRecordCount() - b2.getRecordCount();
               break;
            case COL_SKIPPED:
               result = b1.getSkippedRecordCount() - b2.getSkippedRecordCount();
               break;
            case COL_ENRICHMENT:
               result = b1.getEnrichmentState().getValue() - b2.getEnrichmentState().getValue();
               break;
            case COL_USER:
               result = getUserName(b1).compareToIgnoreCase(getUserName(b2));
               break;
            case COL_KEY_ID:
               result = b1.getKeyId().compareToIgnoreCase(b2.getKeyId());
               break;
            default:
               result = 0;
               break;
         }
         // Records are numbered in the order of import
         if (result == 0)
            result = b1.getId() - b2.getId();
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }

   /**
    * Filter for import history
    */
   private class BundleFilter extends ViewerFilter implements AbstractViewerFilter
   {
      private TokenizedFilter filter = new TokenizedFilter(null);

      /**
       * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         AssessmentBundle b = (AssessmentBundle)element;
         return filter.matches(b.getPublisher() + " " + b.getPackId() + " " + AssessmentLabels.getBundleTypeName(b) + " " + getResultText(b) + " " + b.getKeyId() + " " + b.getSequence());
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

   /**
    * Describe state of a platform of advisory data
    */
   private String getPlatformState(AdvisoryDataStatus.Platform p)
   {
      return p.isEnabled() ? i18n.tr("In use") : i18n.tr("Not usable (version scheme is not supported)");
   }

   /**
    * Label provider for platform list
    */
   private class PlatformLabelProvider extends LabelProvider implements ITableLabelProvider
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
         AdvisoryDataStatus.Platform p = (AdvisoryDataStatus.Platform)element;
         switch(columnIndex)
         {
            case COL_PLATFORM_ID:
               return p.getId();
            case COL_PLATFORM_NAME:
               return p.getName();
            case COL_PLATFORM_VENDOR:
               return p.getVendorName().isEmpty() ? p.getVendorId() : p.getVendorName();
            case COL_PLATFORM_SCHEME:
               return p.getVersionSchemeName();
            case COL_PLATFORM_ENTRIES:
               return Integer.toString(p.getAffectsEntryCount());
            case COL_PLATFORM_ORIGIN:
               return p.isDefinedByBundle() ? i18n.tr("Bundle") : i18n.tr("Server");
            case COL_PLATFORM_STATE:
               return getPlatformState(p);
         }
         return null;
      }
   }

   /**
    * Comparator for platform list
    */
   private class PlatformComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         AdvisoryDataStatus.Platform p1 = (AdvisoryDataStatus.Platform)e1;
         AdvisoryDataStatus.Platform p2 = (AdvisoryDataStatus.Platform)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_PLATFORM_NAME:
               result = p1.getName().compareToIgnoreCase(p2.getName());
               break;
            case COL_PLATFORM_VENDOR:
               result = p1.getVendorName().compareToIgnoreCase(p2.getVendorName());
               break;
            case COL_PLATFORM_SCHEME:
               result = p1.getVersionSchemeName().compareToIgnoreCase(p2.getVersionSchemeName());
               break;
            case COL_PLATFORM_ENTRIES:
               result = p1.getAffectsEntryCount() - p2.getAffectsEntryCount();
               break;
            case COL_PLATFORM_ORIGIN:
               result = Boolean.compare(p1.isDefinedByBundle(), p2.isDefinedByBundle());
               break;
            case COL_PLATFORM_STATE:
               result = Boolean.compare(p2.isEnabled(), p1.isEnabled());
               break;
            default:
               result = 0;
               break;
         }
         if (result == 0)
            result = p1.getId().compareToIgnoreCase(p2.getId());
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }
}
