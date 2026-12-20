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
import org.netxms.client.assess.CompliancePolicy;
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
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.xnap.commons.i18n.I18n;

/**
 * Compliance of an object: findings of compliance policies the object is in scope of
 */
public class AssessmentFindingsView extends ObjectView
{
   public static final int COL_POLICY = 0;
   public static final int COL_POLICY_ID = 1;
   public static final int COL_STATE = 2;
   public static final int COL_SEVERITY = 3;
   public static final int COL_DETAILS = 4;
   public static final int COL_LAST_CHANGED = 5;
   public static final int COL_LAST_EVALUATED = 6;
   public static final int COL_FIRST_SEEN = 7;

   private final I18n i18n = LocalizationHelper.getI18n(AssessmentFindingsView.class);

   private boolean componentRegistered;
   private Map<String, CompliancePolicy> policies = new HashMap<>();
   private SortableTableViewer viewer;
   private FindingFilter filter = new FindingFilter();
   private Text description;
   private JsonViewer evidence;
   private SessionListener sessionListener;
   private Action actionSuppress;
   private Action actionUnsuppress;

   /**
    * Default constructor
    */
   public AssessmentFindingsView()
   {
      super(LocalizationHelper.getI18n(AssessmentFindingsView.class).tr("Compliance"), ResourceManager.getImageDescriptor("icons/object-views/report.png"),
            "objects.assessment-findings", true);
      componentRegistered = Registry.getSession().isServerComponentRegistered(AssessmentLabels.COMPONENT_ID);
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
      return 62;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      SashForm sashForm = new SashForm(parent, SWT.VERTICAL);

      final String[] names = { i18n.tr("Policy"), i18n.tr("Policy ID"), i18n.tr("State"), i18n.tr("Severity"), i18n.tr("Details"), i18n.tr("Last changed"),
            i18n.tr("Last evaluated"), i18n.tr("First seen") };
      final int[] widths = { 350, 200, 130, 100, 350, 150, 150, 150 };
      viewer = new SortableTableViewer(sashForm, names, widths, COL_STATE, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION, getBaseId());
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new FindingLabelProvider());
      viewer.setComparator(new FindingComparator());
      viewer.addFilter(filter);
      setFilterClient(viewer, filter);
      viewer.addSelectionChangedListener((event) -> onSelectionChange());

      SashForm detailsArea = new SashForm(sashForm, SWT.HORIZONTAL);
      description = new Text(detailsArea, SWT.MULTI | SWT.READ_ONLY | SWT.WRAP | SWT.V_SCROLL);
      evidence = new JsonViewer(detailsArea, SWT.NONE);
      detailsArea.setWeights(new int[] { 50, 50 });

      sashForm.setWeights(new int[] { 60, 40 });

      createActions();

      MenuManager menuManager = new MenuManager();
      menuManager.setRemoveAllWhenShown(true);
      menuManager.addMenuListener((m) -> {
         m.add(actionSuppress);
         m.add(actionUnsuppress);
      });
      viewer.getControl().setMenu(menuManager.createContextMenu(viewer.getControl()));

      sessionListener = (n) -> {
         if (((n.getCode() == SessionNotification.ASSESSMENT_FINDINGS_CHANGED) && (n.getSubCode() == getObjectId())) ||
             (n.getCode() == SessionNotification.COMPLIANCE_POLICY_CHANGED))
         {
            getDisplay().asyncExec(() -> {
               if (!viewer.getControl().isDisposed() && (getObject() != null))
                  refresh();
            });
         }
      };
      session.addListener(sessionListener);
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
            FindingActions.suppress(AssessmentFindingsView.this, getSelectedFindings(false));
         }
      };

      actionUnsuppress = new Action(i18n.tr("&Remove suppression")) {
         @Override
         public void run()
         {
            FindingActions.unsuppress(AssessmentFindingsView.this, getSelectedFindings(true));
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
      manager.add(actionSuppress);
      manager.add(actionUnsuppress);
   }

   /**
    * Update state of actions according to current selection and access rights
    */
   private void updateActionState()
   {
      AbstractObject object = getObject();
      boolean canModify = (object != null) && ((object.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_MODIFY) != 0);
      boolean canSuppress = false, canUnsuppress = false;
      for(Object o : viewer.getStructuredSelection().toList())
      {
         if (((AssessmentFinding)o).isSuppressionDefined())
            canUnsuppress = true;
         else
            canSuppress = true;
      }
      actionSuppress.setEnabled(canModify && canSuppress);
      actionUnsuppress.setEnabled(canModify && canUnsuppress);
   }

   /**
    * Handle change of selection: show policy description and evidence of selected finding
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
      CompliancePolicy p = policies.get(f.getSourceId());
      StringBuilder sb = new StringBuilder();
      if (p != null)
      {
         sb.append(p.getTitle());
         if (!p.getDescription().isEmpty())
            sb.append("\n\n").append(p.getDescription());
         List<String> links = p.getRemediationLinks();
         if (!p.getRemediation().isEmpty() || !links.isEmpty())
         {
            sb.append("\n\n").append(i18n.tr("Remediation:"));
            if (!p.getRemediation().isEmpty())
               sb.append('\n').append(p.getRemediation());
            for(String l : links)
               sb.append('\n').append(l);
         }
      }
      else
      {
         sb.append(f.getSourceId());
      }
      String reason = AssessmentLabels.getReasonText(f.getReason());
      if (!reason.isEmpty())
         sb.append("\n\n").append(i18n.tr("Cannot be assessed:")).append(' ').append(reason);
      if (f.isSuppressionDefined())
         sb.append("\n\n").append(AssessmentLabels.getSuppressionDescription(f));
      description.setText(sb.toString());
      evidence.setContent(f.getEvidence(), true);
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
      new Job(i18n.tr("Loading assessment findings"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<AssessmentFinding> findings = session.getAssessmentFindings(objectId);
            findings.removeIf((f) -> f.getSourceType() != FindingSourceType.POLICY);
            final Map<String, CompliancePolicy> policyMap = new HashMap<>();
            for(CompliancePolicy p : session.getCompliancePolicies())
               policyMap.put(p.getId(), p);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || (objectId != getObjectId()))
                  return;

               List<Long> selectedIds = new ArrayList<>();
               for(Object o : viewer.getStructuredSelection().toList())
                  selectedIds.add(((AssessmentFinding)o).getId());

               policies = policyMap;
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
            return i18n.tr("Cannot load assessment findings");
         }
      }.start();
   }

   /**
    * Get title of policy the finding belongs to.
    *
    * @param f finding
    * @return policy title or policy ID if policy is not known
    */
   private String getPolicyTitle(AssessmentFinding f)
   {
      CompliancePolicy p = policies.get(f.getSourceId());
      return ((p != null) && !p.getTitle().isEmpty()) ? p.getTitle() : f.getSourceId();
   }

   /**
    * Get short explanation of finding state.
    *
    * @param f finding
    * @return explanation
    */
   private String getDetails(AssessmentFinding f)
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
            case COL_POLICY:
               return getPolicyTitle(f);
            case COL_POLICY_ID:
               return f.getSourceId();
            case COL_STATE:
               return AssessmentLabels.getStateName(f.getState());
            case COL_SEVERITY:
               return StatusDisplayInfo.getStatusText(f.getSeverity());
            case COL_DETAILS:
               return getDetails(f);
            case COL_LAST_CHANGED:
               return AssessmentLabels.formatDateTime(f.getLastChanged());
            case COL_LAST_EVALUATED:
               return AssessmentLabels.formatDateTime(f.getLastEvaluated());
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
            case COL_POLICY:
               result = getPolicyTitle(f1).compareToIgnoreCase(getPolicyTitle(f2));
               break;
            case COL_STATE:
               result = AssessmentLabels.getStateOrder(f1.getState()) - AssessmentLabels.getStateOrder(f2.getState());
               if (result == 0)
                  result = f2.getSeverity().getValue() - f1.getSeverity().getValue();
               if (result == 0)
                  result = f1.getSourceId().compareToIgnoreCase(f2.getSourceId());
               break;
            case COL_SEVERITY:
               result = f1.getSeverity().getValue() - f2.getSeverity().getValue();
               break;
            case COL_DETAILS:
               result = getDetails(f1).compareToIgnoreCase(getDetails(f2));
               break;
            case COL_LAST_CHANGED:
               result = f1.getLastChanged().compareTo(f2.getLastChanged());
               break;
            case COL_LAST_EVALUATED:
               result = f1.getLastEvaluated().compareTo(f2.getLastEvaluated());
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
         return filter.matches(f.getSourceId() + " " + getPolicyTitle(f) + " " + AssessmentLabels.getStateName(f.getState()) + " " + getDetails(f));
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
