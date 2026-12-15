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
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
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
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Text;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.assess.AssessmentFinding;
import org.netxms.client.assess.FindingSourceType;
import org.netxms.client.assess.FindingState;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.client.objects.AbstractNode;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.AbstractViewerFilter;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.AssessmentLabels;
import org.netxms.nxmc.modules.assess.FindingActions;
import org.netxms.nxmc.modules.assess.dialogs.AdvisoryRuleEditDialog;
import org.netxms.nxmc.modules.assess.dialogs.VulnerabilityDetailsDialog;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.xnap.commons.i18n.I18n;

/**
 * Vulnerabilities of an object: findings of vulnerability records whose affects entries match firmware of the object
 */
public class ObjectVulnerabilitiesView extends ObjectView
{
   public static final int COL_VULNERABILITY = 0;
   public static final int COL_TITLE = 1;
   public static final int COL_STATE = 2;
   public static final int COL_SEVERITY = 3;
   public static final int COL_CVSS = 4;
   public static final int COL_KNOWN_EXPLOITED = 5;
   public static final int COL_EPSS = 6;
   public static final int COL_PRIORITY = 7;
   public static final int COL_CONFIDENCE = 8;
   public static final int COL_PLATFORM = 9;
   public static final int COL_INSTALLED_VERSION = 10;
   public static final int COL_FIXED_IN = 11;
   public static final int COL_DETAILS = 12;
   public static final int COL_LAST_CHANGED = 13;
   public static final int COL_FIRST_SEEN = 14;

   private final I18n i18n = LocalizationHelper.getI18n(ObjectVulnerabilitiesView.class);

   private boolean componentRegistered;
   private boolean canManageRules;
   private Map<Long, String> installedVersions = new HashMap<>();
   private SortableTableViewer viewer;
   private FindingFilter filter = new FindingFilter();
   private Text description;
   private JsonViewer evidence;
   private SessionListener sessionListener;
   private boolean refreshPending = false;
   private Action actionSuppress;
   private Action actionUnsuppress;
   private Action actionShowDetails;
   private Action actionCreateRule;

   /**
    * Default constructor
    */
   public ObjectVulnerabilitiesView()
   {
      super(LocalizationHelper.getI18n(ObjectVulnerabilitiesView.class).tr("Vulnerabilities"), ResourceManager.getImageDescriptor("icons/vulnerabilities.png"),
            "objects.vulnerabilities", true);
      componentRegistered = Registry.getSession().isServerComponentRegistered(AssessmentLabels.COMPONENT_ID);
      canManageRules = (Registry.getSession().getUserSystemRights() & UserAccessRights.SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES) != 0;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      return componentRegistered && (context instanceof AbstractNode);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 63;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      SashForm sashForm = new SashForm(parent, SWT.VERTICAL);

      final String[] names = { i18n.tr("Vulnerability"), i18n.tr("Title"), i18n.tr("State"), i18n.tr("Severity"), i18n.tr("CVSS"), i18n.tr("Known exploited"), i18n.tr("EPSS"),
            i18n.tr("Priority"), i18n.tr("Confidence"), i18n.tr("Platform"), i18n.tr("Installed version"), i18n.tr("Fixed in"), i18n.tr("Details"), i18n.tr("Last changed"), i18n.tr("First seen") };
      final int[] widths = { 160, 350, 140, 100, 70, 130, 80, 80, 100, 120, 130, 200, 300, 150, 150 };
      viewer = new SortableTableViewer(sashForm, names, widths, COL_STATE, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION, getBaseId());
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new FindingLabelProvider());
      viewer.setComparator(new FindingComparator());
      viewer.addFilter(filter);
      setFilterClient(viewer, filter);
      viewer.addSelectionChangedListener((event) -> onSelectionChange());
      viewer.addDoubleClickListener((event) -> showDetails());

      SashForm detailsArea = new SashForm(sashForm, SWT.HORIZONTAL);
      description = new Text(detailsArea, SWT.MULTI | SWT.READ_ONLY | SWT.WRAP | SWT.V_SCROLL);
      evidence = new JsonViewer(detailsArea, SWT.NONE);
      detailsArea.setWeights(new int[] { 50, 50 });

      sashForm.setWeights(new int[] { 60, 40 });

      createActions();

      MenuManager menuManager = new MenuManager();
      menuManager.setRemoveAllWhenShown(true);
      menuManager.addMenuListener((m) -> fillLocalMenu(m));
      viewer.getControl().setMenu(menuManager.createContextMenu(viewer.getControl()));

      sessionListener = (n) -> {
         if (((n.getCode() == SessionNotification.ASSESSMENT_FINDINGS_CHANGED) && (n.getSubCode() == getObjectId())) ||
             (n.getCode() == SessionNotification.ADVISORY_DATA_CHANGED))
         {
            getDisplay().asyncExec(() -> scheduleRefresh());
         }
      };
      session.addListener(sessionListener);
   }

   /**
    * Schedule refresh of the view. Change of advisory data is followed by change of findings, so notifications
    * received while refresh is pending are served by that refresh.
    */
   private void scheduleRefresh()
   {
      if (refreshPending || viewer.getControl().isDisposed())
         return;
      refreshPending = true;
      getDisplay().timerExec(500, () -> {
         refreshPending = false;
         if (!viewer.getControl().isDisposed() && (getObject() != null))
            refresh();
      });
   }

   /**
    * @see org.netxms.nxmc.base.views.View#dispose()
    */
   @Override
   public void dispose()
   {
      if (sessionListener != null)
         session.removeListener(sessionListener);
      super.dispose();
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionSuppress = new Action(i18n.tr("&Suppress as false positive...")) {
         @Override
         public void run()
         {
            FindingActions.suppress(ObjectVulnerabilitiesView.this, getSelectedFindings(false));
         }
      };

      actionUnsuppress = new Action(i18n.tr("&Remove suppression")) {
         @Override
         public void run()
         {
            FindingActions.unsuppress(ObjectVulnerabilitiesView.this, getSelectedFindings(true));
         }
      };

      actionShowDetails = new Action(i18n.tr("Vulnerability &details...")) {
         @Override
         public void run()
         {
            showDetails();
         }
      };

      actionCreateRule = new Action(i18n.tr("&Create advisory rule...")) {
         @Override
         public void run()
         {
            IStructuredSelection selection = viewer.getStructuredSelection();
            if (selection.size() != 1)
               return;
            AssessmentFinding f = (AssessmentFinding)selection.getFirstElement();
            AdvisoryRuleEditDialog.createRule(ObjectVulnerabilitiesView.this, f.getSourceId(), f.getSourceSubId());
         }
      };

      updateActionState();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionShowDetails);
      manager.add(new Separator());
      manager.add(actionSuppress);
      manager.add(actionUnsuppress);
      manager.add(new Separator());
      manager.add(actionCreateRule);
   }

   /**
    * Update state of actions according to current selection and access rights
    */
   private void updateActionState()
   {
      AbstractObject object = getObject();
      boolean canModify = (object != null) && ((object.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_MODIFY) != 0);
      boolean canSuppress = false, canUnsuppress = false;
      IStructuredSelection selection = viewer.getStructuredSelection();
      for(Object o : selection.toList())
      {
         if (((AssessmentFinding)o).isSuppressionDefined())
            canUnsuppress = true;
         else
            canSuppress = true;
      }
      actionSuppress.setEnabled(canModify && canSuppress);
      actionUnsuppress.setEnabled(canModify && canUnsuppress);
      actionShowDetails.setEnabled(selection.size() == 1);
      actionCreateRule.setEnabled(canManageRules && (selection.size() == 1));
   }

   /**
    * Handle change of selection: show description of the vulnerability and evidence of selected finding
    */
   private void onSelectionChange()
   {
      updateActionState();

      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() != 1)
      {
         description.setText("");
         evidence.setContent("", false);
         return;
      }

      AssessmentFinding f = (AssessmentFinding)selection.getFirstElement();
      StringBuilder sb = new StringBuilder();
      if (f.getVulnerability() != null)
         sb.append(AssessmentLabels.getVulnerabilityDescription(f.getVulnerability()));
      else
         sb.append(f.getSourceId());
      sb.append("\n\n").append(AssessmentLabels.getExposureDescription(f));
      description.setText(sb.toString());
      evidence.setContent(f.getEvidence(), true);
   }

   /**
    * Show details of the vulnerability of selected finding
    */
   private void showDetails()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() == 1)
         VulnerabilityDetailsDialog.open(this, ((AssessmentFinding)selection.getFirstElement()).getSourceId());
   }

   /**
    * Get selected findings.
    *
    * @param suppressionDefined select findings with suppression (true) or without it (false)
    * @return selected findings
    */
   private List<AssessmentFinding> getSelectedFindings(boolean suppressionDefined)
   {
      List<AssessmentFinding> findings = new ArrayList<>();
      for(Object o : viewer.getStructuredSelection().toList())
         if (((AssessmentFinding)o).isSuppressionDefined() == suppressionDefined)
            findings.add((AssessmentFinding)o);
      return findings;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#onObjectChange(org.netxms.client.objects.AbstractObject)
    */
   @Override
   protected void onObjectChange(AbstractObject object)
   {
      viewer.setInput(new Object[0]);
      onSelectionChange();
      if (object != null)
         refresh();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      final long objectId = getObjectId();
      new Job(i18n.tr("Loading vulnerabilities of the object"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<AssessmentFinding> findings = session.getAssessmentFindings(objectId);
            findings.removeIf((f) -> f.getSourceType() != FindingSourceType.ADVISORY);
            final Map<Long, String> versions = new HashMap<>();
            for(AssessmentFinding f : findings)
               versions.put(f.getId(), AssessmentLabels.getMatchedVersion(f));
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || (objectId != getObjectId()))
                  return;

               List<Long> selectedIds = new ArrayList<>();
               for(Object o : viewer.getStructuredSelection().toList())
                  selectedIds.add(((AssessmentFinding)o).getId());

               installedVersions = versions;
               viewer.setInput(findings.toArray());

               List<AssessmentFinding> selection = new ArrayList<>();
               for(AssessmentFinding f : findings)
                  if (selectedIds.contains(f.getId()))
                     selection.add(f);
               viewer.setSelection(new StructuredSelection(selection));
               onSelectionChange();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load vulnerabilities of the object");
         }
      }.start();
   }

   /**
    * Get title of the vulnerability of a finding.
    *
    * @param f finding
    * @return title or empty string if it is not known
    */
   private static String getTitle(AssessmentFinding f)
   {
      return (f.getVulnerability() != null) ? f.getVulnerability().getTitle() : "";
   }

   /**
    * Get firmware version of the object that matched affects entry of a finding.
    *
    * @param f finding
    * @return firmware version or empty string if it is not known
    */
   private String getInstalledVersion(AssessmentFinding f)
   {
      String version = installedVersions.get(f.getId());
      return (version != null) ? version : "";
   }

   /**
    * Check if vulnerability of a finding is known to be exploited.
    *
    * @param f finding
    * @return true if vulnerability is known to be exploited
    */
   private static boolean isKnownExploited(AssessmentFinding f)
   {
      return (f.getVulnerability() != null) && f.getVulnerability().isKnownExploited();
   }

   /**
    * Get short explanation of finding state.
    *
    * @param f finding
    * @return explanation
    */
   private static String getDetails(AssessmentFinding f)
   {
      if (f.getState() == FindingState.SUPPRESSED)
         return f.getSuppressionComments();
      return AssessmentLabels.getReasonText(f.getReason());
   }

   /**
    * Label provider for finding list
    */
   private class FindingLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         AssessmentFinding f = (AssessmentFinding)element;
         switch(columnIndex)
         {
            case COL_STATE:
               return AssessmentLabels.getStateImage(f);
            case COL_SEVERITY:
               return StatusDisplayInfo.getStatusImage(f.getSeverity());
            default:
               return null;
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         AssessmentFinding f = (AssessmentFinding)element;
         switch(columnIndex)
         {
            case COL_VULNERABILITY:
               return f.getSourceId();
            case COL_TITLE:
               return getTitle(f);
            case COL_STATE:
               return AssessmentLabels.getExposureStateName(f.getState());
            case COL_SEVERITY:
               return StatusDisplayInfo.getStatusText(f.getSeverity());
            case COL_CVSS:
               return AssessmentLabels.getCvssScoreText(f.getVulnerability());
            case COL_KNOWN_EXPLOITED:
               return isKnownExploited(f) ? i18n.tr("Yes") : "";
            case COL_EPSS:
               return AssessmentLabels.getEpssScoreText(f.getVulnerability());
            case COL_PRIORITY:
               return Integer.toString(f.getPriority());
            case COL_CONFIDENCE:
               return AssessmentLabels.getConfidenceName(f.getConfidence());
            case COL_PLATFORM:
               return f.getPlatform();
            case COL_INSTALLED_VERSION:
               return getInstalledVersion(f);
            case COL_FIXED_IN:
               return String.join(", ", f.getFixedVersions());
            case COL_DETAILS:
               return getDetails(f);
            case COL_LAST_CHANGED:
               return AssessmentLabels.formatDateTime(f.getLastChanged());
            case COL_FIRST_SEEN:
               return AssessmentLabels.formatDateTime(f.getFirstSeen());
         }
         return null;
      }
   }

   /**
    * Comparator for finding list
    */
   private class FindingComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         AssessmentFinding f1 = (AssessmentFinding)e1;
         AssessmentFinding f2 = (AssessmentFinding)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_TITLE:
               result = getTitle(f1).compareToIgnoreCase(getTitle(f2));
               break;
            case COL_STATE:
               // What needs attention comes first, most urgent on top
               result = AssessmentLabels.getStateOrder(f1.getState()) - AssessmentLabels.getStateOrder(f2.getState());
               if (result == 0)
                  result = f2.getPriority() - f1.getPriority();
               if (result == 0)
                  result = f1.getSourceId().compareToIgnoreCase(f2.getSourceId());
               break;
            case COL_SEVERITY:
               result = f1.getSeverity().getValue() - f2.getSeverity().getValue();
               break;
            case COL_CVSS:
               result = Double.compare(AssessmentLabels.getCvssScore(f1.getVulnerability()), AssessmentLabels.getCvssScore(f2.getVulnerability()));
               break;
            case COL_KNOWN_EXPLOITED:
               result = Boolean.compare(isKnownExploited(f1), isKnownExploited(f2));
               break;
            case COL_EPSS:
               result = Double.compare(AssessmentLabels.getEpssScore(f1.getVulnerability()), AssessmentLabels.getEpssScore(f2.getVulnerability()));
               break;
            case COL_PRIORITY:
               result = f1.getPriority() - f2.getPriority();
               break;
            case COL_CONFIDENCE:
               result = f2.getConfidence().getValue() - f1.getConfidence().getValue();
               break;
            case COL_PLATFORM:
               result = f1.getPlatform().compareToIgnoreCase(f2.getPlatform());
               break;
            case COL_INSTALLED_VERSION:
               result = getInstalledVersion(f1).compareToIgnoreCase(getInstalledVersion(f2));
               break;
            case COL_FIXED_IN:
               result = String.join(", ", f1.getFixedVersions()).compareToIgnoreCase(String.join(", ", f2.getFixedVersions()));
               break;
            case COL_DETAILS:
               result = getDetails(f1).compareToIgnoreCase(getDetails(f2));
               break;
            case COL_LAST_CHANGED:
               result = f1.getLastChanged().compareTo(f2.getLastChanged());
               break;
            case COL_FIRST_SEEN:
               result = f1.getFirstSeen().compareTo(f2.getFirstSeen());
               break;
            default:
               result = f1.getSourceId().compareToIgnoreCase(f2.getSourceId());
               break;
         }
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }

   /**
    * Filter for finding list
    */
   private class FindingFilter extends ViewerFilter implements AbstractViewerFilter
   {
      private TokenizedFilter filter = new TokenizedFilter(null);

      /**
       * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         AssessmentFinding f = (AssessmentFinding)element;
         return filter.matches(f.getSourceId() + " " + getTitle(f) + " " + AssessmentLabels.getExposureStateName(f.getState()) + " " + f.getPlatform() + " " + getInstalledVersion(f) + " " + getDetails(f));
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
