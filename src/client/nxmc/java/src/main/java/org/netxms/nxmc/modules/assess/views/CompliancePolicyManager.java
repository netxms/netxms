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
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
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
import org.eclipse.jface.viewers.StructuredSelection;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.FileDialog;
import org.netxms.client.FirmwarePlatform;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.assess.CompliancePolicy;
import org.netxms.client.assess.PolicyAssignment;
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
import org.netxms.nxmc.modules.assess.PolicyExportFile;
import org.netxms.nxmc.modules.assess.dialogs.CompliancePolicyEditDialog;
import org.netxms.nxmc.modules.assess.dialogs.PolicyAssignmentEditDialog;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Compliance policy manager: list of policies with number of findings by state, coverage and compliance, and assignments of
 * selected policy
 */
public class CompliancePolicyManager extends ConfigurationView implements SessionListener
{
   private final I18n i18n = LocalizationHelper.getI18n(CompliancePolicyManager.class);

   public static final int COL_ID = 0;
   public static final int COL_TITLE = 1;
   public static final int COL_SEVERITY = 2;
   public static final int COL_REVISION = 3;
   public static final int COL_ENABLED = 4;
   public static final int COL_ASSIGNMENTS = 5;
   public static final int COL_OBJECTS = 6;
   public static final int COL_COMPLIANT = 7;
   public static final int COL_VIOLATIONS = 8;
   public static final int COL_NOT_ASSESSABLE = 9;
   public static final int COL_SUPPRESSED = 10;
   public static final int COL_COVERAGE = 11;
   public static final int COL_COMPLIANCE = 12;

   public static final int COL_ASSIGNMENT_ID = 0;
   public static final int COL_ASSIGNMENT_SELECTION = 1;
   public static final int COL_ASSIGNMENT_SEVERITY = 2;
   public static final int COL_ASSIGNMENT_ENABLED = 3;
   public static final int COL_ASSIGNMENT_CREATED_BY = 4;

   private NXCSession session;
   private boolean canManage;
   private List<CompliancePolicy> policies = new ArrayList<>();
   private List<FirmwarePlatform> firmwarePlatforms = new ArrayList<>();
   private SortableTableViewer policyViewer;
   private SortableTableViewer assignmentViewer;
   private PolicyFilter filter = new PolicyFilter();
   private boolean refreshPending = false;
   private Action actionNewPolicy;
   private Action actionEditPolicy;
   private Action actionEnablePolicy;
   private Action actionDisablePolicy;
   private Action actionDeletePolicy;
   private Action actionExportPolicies;
   private Action actionImportPolicies;
   private Action actionNewAssignment;
   private Action actionEditAssignment;
   private Action actionDeleteAssignment;

   /**
    * Create compliance policy manager view
    */
   public CompliancePolicyManager()
   {
      super(LocalizationHelper.getI18n(CompliancePolicyManager.class).tr("Compliance Policies"), ResourceManager.getImageDescriptor("icons/config-views/reports.png"),
            "config.compliance-policies", true);
      session = Registry.getSession();
      canManage = (session.getUserSystemRights() & UserAccessRights.SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES) != 0;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   public void createContent(Composite parent)
   {
      SashForm sashForm = new SashForm(parent, SWT.VERTICAL);

      final String[] policyColumns = { i18n.tr("ID"), i18n.tr("Title"), i18n.tr("Severity"), i18n.tr("Revision"), i18n.tr("Enabled"), i18n.tr("Assignments"),
            i18n.tr("Objects"), i18n.tr("Compliant"), i18n.tr("Violations"), i18n.tr("Not assessable"), i18n.tr("Suppressed"), i18n.tr("Coverage"),
            i18n.tr("Compliance") };
      final int[] policyColumnWidths = { 250, 400, 100, 80, 80, 100, 90, 90, 90, 110, 100, 90, 100 };
      policyViewer = new SortableTableViewer(sashForm, policyColumns, policyColumnWidths, COL_ID, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION, "CompliancePolicyManager.Policies");
      policyViewer.setContentProvider(new ArrayContentProvider());
      policyViewer.setLabelProvider(new PolicyLabelProvider());
      policyViewer.setComparator(new PolicyComparator());
      policyViewer.addFilter(filter);
      setFilterClient(policyViewer, filter);
      policyViewer.addSelectionChangedListener((event) -> onPolicySelectionChange());
      policyViewer.addDoubleClickListener((event) -> editPolicy());

      final String[] assignmentColumns = { i18n.tr("ID"), i18n.tr("Objects"), i18n.tr("Severity"), i18n.tr("Enabled"), i18n.tr("Created by") };
      final int[] assignmentColumnWidths = { 80, 700, 150, 80, 150 };
      assignmentViewer = new SortableTableViewer(sashForm, assignmentColumns, assignmentColumnWidths, COL_ASSIGNMENT_ID, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION,
            "CompliancePolicyManager.Assignments");
      assignmentViewer.setContentProvider(new ArrayContentProvider());
      assignmentViewer.setLabelProvider(new AssignmentLabelProvider());
      assignmentViewer.setComparator(new AssignmentComparator());
      assignmentViewer.addSelectionChangedListener((event) -> updateActionState());
      assignmentViewer.addDoubleClickListener((event) -> editAssignment());

      sashForm.setWeights(new int[] { 65, 35 });

      createActions();
      createContextMenus();
      updateActionState();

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
      policyViewer.getControl().setFocus();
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
      if (n.getCode() == SessionNotification.COMPLIANCE_POLICY_CHANGED)
         getDisplay().asyncExec(() -> scheduleRefresh(200));
      else if (n.getCode() == SessionNotification.ASSESSMENT_FINDINGS_CHANGED)
         getDisplay().asyncExec(() -> scheduleRefresh(3000));
   }

   /**
    * Schedule refresh of the view. Change of a policy is followed by many finding change notifications, so
    * notifications received while refresh is pending are served by that refresh.
    *
    * @param delay delay in milliseconds
    */
   private void scheduleRefresh(int delay)
   {
      if (refreshPending || policyViewer.getControl().isDisposed())
         return;
      refreshPending = true;
      getDisplay().timerExec(delay, () -> {
         refreshPending = false;
         if (!policyViewer.getControl().isDisposed())
            refresh();
      });
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionNewPolicy = new Action(i18n.tr("&New policy..."), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            createPolicy(null);
         }
      };
      addKeyBinding("M1+N", actionNewPolicy);

      actionEditPolicy = new Action(i18n.tr("&Edit policy..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            editPolicy();
         }
      };
      addKeyBinding("M3+ENTER", actionEditPolicy);

      actionEnablePolicy = new Action(i18n.tr("En&able")) {
         @Override
         public void run()
         {
            setPolicyState(true);
         }
      };

      actionDisablePolicy = new Action(i18n.tr("D&isable")) {
         @Override
         public void run()
         {
            setPolicyState(false);
         }
      };

      actionDeletePolicy = new Action(i18n.tr("&Delete policy"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deletePolicies();
         }
      };
      addKeyBinding("M1+D", actionDeletePolicy);

      actionExportPolicies = new Action(i18n.tr("E&xport..."), SharedIcons.EXPORT) {
         @Override
         public void run()
         {
            exportPolicies();
         }
      };

      actionImportPolicies = new Action(i18n.tr("I&mport..."), SharedIcons.IMPORT) {
         @Override
         public void run()
         {
            importPolicies();
         }
      };

      actionNewAssignment = new Action(i18n.tr("New &assignment..."), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            IStructuredSelection selection = policyViewer.getStructuredSelection();
            if (selection.size() == 1)
               editAssignment(new PolicyAssignment(((CompliancePolicy)selection.getFirstElement()).getId(), null), null);
         }
      };

      actionEditAssignment = new Action(i18n.tr("&Edit assignment..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            editAssignment();
         }
      };

      actionDeleteAssignment = new Action(i18n.tr("&Delete assignment"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deleteAssignments();
         }
      };
   }

   /**
    * Create context menus
    */
   private void createContextMenus()
   {
      MenuManager policyMenuManager = new MenuManager();
      policyMenuManager.setRemoveAllWhenShown(true);
      policyMenuManager.addMenuListener((m) -> {
         m.add(actionNewPolicy);
         m.add(actionEditPolicy);
         m.add(actionEnablePolicy);
         m.add(actionDisablePolicy);
         m.add(actionDeletePolicy);
         m.add(new Separator());
         m.add(actionExportPolicies);
         m.add(actionImportPolicies);
         m.add(new Separator());
         m.add(actionNewAssignment);
      });
      policyViewer.getControl().setMenu(policyMenuManager.createContextMenu(policyViewer.getControl()));

      MenuManager assignmentMenuManager = new MenuManager();
      assignmentMenuManager.setRemoveAllWhenShown(true);
      assignmentMenuManager.addMenuListener((m) -> {
         m.add(actionNewAssignment);
         m.add(actionEditAssignment);
         m.add(actionDeleteAssignment);
      });
      assignmentViewer.getControl().setMenu(assignmentMenuManager.createContextMenu(assignmentViewer.getControl()));
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionNewPolicy);
      manager.add(actionEditPolicy);
      manager.add(actionEnablePolicy);
      manager.add(actionDisablePolicy);
      manager.add(actionDeletePolicy);
      manager.add(new Separator());
      manager.add(actionExportPolicies);
      manager.add(actionImportPolicies);
      manager.add(new Separator());
      manager.add(actionNewAssignment);
      manager.add(actionEditAssignment);
      manager.add(actionDeleteAssignment);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionNewPolicy);
   }

   /**
    * Handle change of policy selection
    */
   private void onPolicySelectionChange()
   {
      IStructuredSelection selection = policyViewer.getStructuredSelection();
      if (selection.size() == 1)
         assignmentViewer.setInput(((CompliancePolicy)selection.getFirstElement()).getAssignments().toArray());
      else
         assignmentViewer.setInput(new Object[0]);
      updateActionState();
   }

   /**
    * Update state of actions according to current selection and access rights
    */
   private void updateActionState()
   {
      IStructuredSelection policySelection = policyViewer.getStructuredSelection();
      IStructuredSelection assignmentSelection = assignmentViewer.getStructuredSelection();
      boolean hasEnabled = false, hasDisabled = false;
      for(Object o : policySelection.toList())
      {
         if (((CompliancePolicy)o).isEnabled())
            hasEnabled = true;
         else
            hasDisabled = true;
      }
      actionNewPolicy.setEnabled(canManage);
      actionEditPolicy.setEnabled(policySelection.size() == 1);
      actionEnablePolicy.setEnabled(canManage && hasDisabled);
      actionDisablePolicy.setEnabled(canManage && hasEnabled);
      actionDeletePolicy.setEnabled(canManage && !policySelection.isEmpty());
      actionExportPolicies.setEnabled(!policies.isEmpty());
      actionImportPolicies.setEnabled(canManage);
      actionNewAssignment.setEnabled(canManage && (policySelection.size() == 1));
      actionEditAssignment.setEnabled(assignmentSelection.size() == 1);
      actionDeleteAssignment.setEnabled(canManage && !assignmentSelection.isEmpty());
   }

   /**
    * Find loaded policy by ID.
    *
    * @param id policy ID
    * @return policy or null
    */
   private CompliancePolicy findPolicy(String id)
   {
      for(CompliancePolicy p : policies)
         if (p.getId().equals(id))
            return p;
      return null;
   }

   /**
    * Create new policy.
    *
    * @param definition definition to start with or null to start with template
    */
   private void createPolicy(String definition)
   {
      CompliancePolicyEditDialog dlg = new CompliancePolicyEditDialog(getWindow().getShell(), definition, true, true, firmwarePlatforms);
      if (dlg.open() != Window.OK)
         return;

      CompliancePolicy policy = new CompliancePolicy(dlg.getDefinition());
      policy.setEnabled(dlg.isEnabled());
      if ((findPolicy(policy.getId()) != null) &&
          !MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Replace Policy"),
               String.format(i18n.tr("Compliance policy \"%s\" already exists. Do you want to replace it?"), policy.getId())))
      {
         createPolicy(dlg.getDefinition());
         return;
      }
      savePolicy(policy, true);
   }

   /**
    * Edit selected policy
    */
   private void editPolicy()
   {
      IStructuredSelection selection = policyViewer.getStructuredSelection();
      if (selection.size() != 1)
         return;
      CompliancePolicy policy = (CompliancePolicy)selection.getFirstElement();
      editPolicy(policy.getDefinition(), policy.isEnabled());
   }

   /**
    * Edit policy definition. Policy is identified by ID within the definition, so changing ID creates another policy.
    *
    * @param definition policy definition
    * @param enabled true if policy is enabled
    */
   private void editPolicy(String definition, boolean enabled)
   {
      CompliancePolicyEditDialog dlg = new CompliancePolicyEditDialog(getWindow().getShell(), definition, enabled, false, firmwarePlatforms);
      if ((dlg.open() != Window.OK) || !canManage)
         return;

      CompliancePolicy policy = new CompliancePolicy(dlg.getDefinition());
      policy.setEnabled(dlg.isEnabled());
      savePolicy(policy, false);
   }

   /**
    * Save policy on server. If server rejects the definition, editor is opened again with the same text.
    *
    * @param policy policy to save
    * @param create true if policy was entered as new one
    */
   private void savePolicy(final CompliancePolicy policy, final boolean create)
   {
      new Job(i18n.tr("Updating compliance policy"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               session.updateCompliancePolicy(policy);
            }
            catch(NXCException e)
            {
               if (e.getErrorCode() != RCC.INVALID_POLICY_DEFINITION)
                  throw e;
               runInUIThread(() -> {
                  MessageDialogHelper.openError(getWindow().getShell(), i18n.tr("Invalid Policy Definition"),
                        String.format(i18n.tr("Policy definition was rejected by the server: %s"), e.getAdditionalInfo()));
                  if (create)
                     createPolicy(policy.getDefinition());
                  else
                     editPolicy(policy.getDefinition(), policy.isEnabled());
               });
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot update compliance policy");
         }
      }.start();
   }

   /**
    * Enable or disable selected policies.
    *
    * @param enabled new state
    */
   private void setPolicyState(final boolean enabled)
   {
      final List<CompliancePolicy> changes = new ArrayList<>();
      for(Object o : policyViewer.getStructuredSelection().toList())
      {
         CompliancePolicy p = (CompliancePolicy)o;
         if (p.isEnabled() != enabled)
         {
            CompliancePolicy update = new CompliancePolicy(p.getDefinition());
            update.setEnabled(enabled);
            changes.add(update);
         }
      }
      if (changes.isEmpty())
         return;

      new Job(enabled ? i18n.tr("Enabling compliance policies") : i18n.tr("Disabling compliance policies"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(CompliancePolicy p : changes)
               session.updateCompliancePolicy(p);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot change state of compliance policy");
         }
      }.start();
   }

   /**
    * Delete selected policies
    */
   private void deletePolicies()
   {
      IStructuredSelection selection = policyViewer.getStructuredSelection();
      if (selection.isEmpty())
         return;

      if (!MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Delete Compliance Policies"),
            i18n.tr("Selected compliance policies will be deleted together with their assignments, findings and suppressions. Are you sure?")))
         return;

      final List<String> idList = new ArrayList<>();
      for(Object o : selection.toList())
         idList.add(((CompliancePolicy)o).getId());

      new Job(i18n.tr("Deleting compliance policies"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(String id : idList)
               session.deleteCompliancePolicy(id);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete compliance policy");
         }
      }.start();
   }

   /**
    * Export selected policies (all policies if nothing is selected) to file. Only policy definitions are exported.
    */
   private void exportPolicies()
   {
      List<CompliancePolicy> exportList = new ArrayList<>();
      for(Object o : policyViewer.getStructuredSelection().toList())
         exportList.add((CompliancePolicy)o);
      if (exportList.isEmpty())
         exportList.addAll(policies);
      if (exportList.isEmpty())
         return;

      String fileName = (exportList.size() == 1) ? exportList.get(0).getId().replaceAll("[^A-Za-z0-9._-]", "_") + ".json" : "compliance-policies.json";
      WidgetHelper.saveTextToFile(this, fileName, new String[] { "*.json", "*.*" }, new String[] { i18n.tr("JSON files"), i18n.tr("All files") },
            PolicyExportFile.build(exportList));
   }

   /**
    * Import policies from file. Existing policy keeps its state and assignments; new policy is created enabled and without
    * assignments. Definitions rejected by the server are reported after import of remaining ones.
    */
   private void importPolicies()
   {
      FileDialog dlg = new FileDialog(getWindow().getShell(), SWT.OPEN);
      WidgetHelper.setFileDialogFilterExtensions(dlg, new String[] { "*.json", "*.*" });
      WidgetHelper.setFileDialogFilterNames(dlg, new String[] { i18n.tr("JSON files"), i18n.tr("All files") });
      String fileName = dlg.open();
      if (fileName == null)
         return;

      List<String> definitions;
      try
      {
         definitions = PolicyExportFile.parse(new String(Files.readAllBytes(new File(fileName).toPath()), StandardCharsets.UTF_8));
      }
      catch(IOException e)
      {
         MessageDialogHelper.openError(getWindow().getShell(), i18n.tr("Import Compliance Policies"),
               String.format(i18n.tr("Cannot import compliance policies: %s"), e.getLocalizedMessage()));
         return;
      }

      final List<CompliancePolicy> importList = new ArrayList<>();
      List<String> existing = new ArrayList<>();
      for(String d : definitions)
      {
         CompliancePolicy policy = new CompliancePolicy(d);
         CompliancePolicy current = findPolicy(policy.getId());
         if (current != null)
         {
            policy.setEnabled(current.isEnabled());
            existing.add(policy.getId());
         }
         importList.add(policy);
      }
      if (importList.isEmpty())
      {
         MessageDialogHelper.openWarning(getWindow().getShell(), i18n.tr("Import Compliance Policies"), i18n.tr("File contains no compliance policies"));
         return;
      }

      if (!existing.isEmpty())
      {
         int answer = MessageDialogHelper.openQuestionWithCancel(getWindow().getShell(), i18n.tr("Import Compliance Policies"),
               String.format(i18n.tr("The following compliance policies already exist: %s\n\nDo you want to replace them? Click \"No\" to import only new policies."),
                     String.join(", ", existing)));
         if (answer == MessageDialogHelper.CANCEL)
            return;
         if (answer == MessageDialogHelper.NO)
         {
            importList.removeIf((p) -> existing.contains(p.getId()));
            if (importList.isEmpty())
               return;
         }
      }

      new Job(i18n.tr("Importing compliance policies"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final StringBuilder errors = new StringBuilder();
            int failures = 0;
            for(CompliancePolicy p : importList)
            {
               try
               {
                  session.updateCompliancePolicy(p);
               }
               catch(NXCException e)
               {
                  if (e.getErrorCode() != RCC.INVALID_POLICY_DEFINITION)
                     throw e;
                  failures++;
                  errors.append("\n").append(p.getId()).append(": ").append(e.getAdditionalInfo());
               }
            }
            if (failures > 0)
            {
               final String message = String.format(i18n.tr("%d of %d compliance policies were rejected by the server:\n%s"), failures, importList.size(), errors.toString());
               runInUIThread(() -> MessageDialogHelper.openError(getWindow().getShell(), i18n.tr("Import Compliance Policies"), message));
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot import compliance policies");
         }
      }.start();
   }

   /**
    * Edit selected assignment
    */
   private void editAssignment()
   {
      IStructuredSelection selection = assignmentViewer.getStructuredSelection();
      if (selection.size() == 1)
         editAssignment(new PolicyAssignment((PolicyAssignment)selection.getFirstElement()), null);
   }

   /**
    * Edit assignment and save it on server. If server rejects the selection, editor is opened again with the same text.
    *
    * @param assignment assignment to edit (copy of assignment from the list or new assignment)
    * @param selection text of selection to show or null to show selection from assignment
    */
   private void editAssignment(final PolicyAssignment assignment, String selection)
   {
      CompliancePolicy policy = findPolicy(assignment.getPolicyId());
      if (policy == null)
         return;

      PolicyAssignmentEditDialog dlg = new PolicyAssignmentEditDialog(getWindow().getShell(), assignment, selection, policy.getDefinition());
      if ((dlg.open() != Window.OK) || !canManage)
         return;

      new Job(i18n.tr("Updating policy assignment"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               session.updatePolicyAssignment(assignment);
            }
            catch(NXCException e)
            {
               if (e.getErrorCode() != RCC.INVALID_POLICY_DEFINITION)
                  throw e;
               runInUIThread(() -> {
                  MessageDialogHelper.openError(getWindow().getShell(), i18n.tr("Invalid Selection"),
                        String.format(i18n.tr("Selection was rejected by the server: %s"), e.getAdditionalInfo()));
                  editAssignment(assignment, assignment.getSelection());
               });
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot update policy assignment");
         }
      }.start();
   }

   /**
    * Delete selected assignments
    */
   private void deleteAssignments()
   {
      IStructuredSelection selection = assignmentViewer.getStructuredSelection();
      if (selection.isEmpty())
         return;

      if (!MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Delete Policy Assignments"),
            i18n.tr("Selected assignments will be deleted. Objects that are not selected by other assignments of the policy will no longer be assessed against it. Are you sure?")))
         return;

      final List<Integer> idList = new ArrayList<>();
      for(Object o : selection.toList())
         idList.add(((PolicyAssignment)o).getId());

      new Job(i18n.tr("Deleting policy assignments"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(Integer id : idList)
               session.deletePolicyAssignment(id);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete policy assignment");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      new Job(i18n.tr("Loading compliance policies"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<CompliancePolicy> list = session.getCompliancePolicies();
            final List<FirmwarePlatform> platforms = session.getFirmwarePlatforms();
            runInUIThread(() -> {
               if (policyViewer.getControl().isDisposed())
                  return;

               firmwarePlatforms = platforms;

               List<String> selectedPolicies = new ArrayList<>();
               for(Object o : policyViewer.getStructuredSelection().toList())
                  selectedPolicies.add(((CompliancePolicy)o).getId());
               List<Integer> selectedAssignments = new ArrayList<>();
               for(Object o : assignmentViewer.getStructuredSelection().toList())
                  selectedAssignments.add(((PolicyAssignment)o).getId());

               policies = list;
               policyViewer.setInput(policies.toArray());

               List<CompliancePolicy> policySelection = new ArrayList<>();
               for(CompliancePolicy p : policies)
                  if (selectedPolicies.contains(p.getId()))
                     policySelection.add(p);
               policyViewer.setSelection(new StructuredSelection(policySelection));
               onPolicySelectionChange();

               if (policySelection.size() == 1)
               {
                  List<PolicyAssignment> assignmentSelection = new ArrayList<>();
                  for(PolicyAssignment a : policySelection.get(0).getAssignments())
                     if (selectedAssignments.contains(a.getId()))
                        assignmentSelection.add(a);
                  assignmentViewer.setSelection(new StructuredSelection(assignmentSelection));
               }
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load compliance policies");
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
    * Label provider for policy list
    */
   private class PolicyLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         return (columnIndex == COL_SEVERITY) ? StatusDisplayInfo.getStatusImage(((CompliancePolicy)element).getSeverity()) : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         CompliancePolicy p = (CompliancePolicy)element;
         switch(columnIndex)
         {
            case COL_ID:
               return p.getId();
            case COL_TITLE:
               return p.getTitle();
            case COL_SEVERITY:
               return StatusDisplayInfo.getStatusText(p.getSeverity());
            case COL_REVISION:
               return Integer.toString(p.getRevision());
            case COL_ENABLED:
               return p.isEnabled() ? i18n.tr("Yes") : i18n.tr("No");
            case COL_ASSIGNMENTS:
               return Integer.toString(p.getAssignments().size());
            case COL_OBJECTS:
               return Integer.toString(p.getFindingCount());
            case COL_COMPLIANT:
               return Integer.toString(p.getCompliantCount());
            case COL_VIOLATIONS:
               return Integer.toString(p.getViolationCount());
            case COL_NOT_ASSESSABLE:
               return Integer.toString(p.getNotAssessableCount());
            case COL_SUPPRESSED:
               return Integer.toString(p.getSuppressedCount());
            case COL_COVERAGE:
               return formatRatio(p.getCoverage());
            case COL_COMPLIANCE:
               return formatRatio(p.getCompliance());
         }
         return null;
      }

      /**
       * Format ratio as percentage with one decimal place. Value is rounded down, so that 100% is shown only when there are no
       * exceptions at all.
       *
       * @param ratio ratio (0 to 1) or negative value if ratio is not defined
       * @return formatted percentage or empty string if ratio is not defined
       */
      private String formatRatio(double ratio)
      {
         return (ratio >= 0) ? String.format("%.1f%%", Math.floor(ratio * 1000) / 10) : "";
      }
   }

   /**
    * Comparator for policy list
    */
   private static class PolicyComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         CompliancePolicy p1 = (CompliancePolicy)e1;
         CompliancePolicy p2 = (CompliancePolicy)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_TITLE:
               result = p1.getTitle().compareToIgnoreCase(p2.getTitle());
               break;
            case COL_SEVERITY:
               result = p1.getSeverity().getValue() - p2.getSeverity().getValue();
               break;
            case COL_REVISION:
               result = p1.getRevision() - p2.getRevision();
               break;
            case COL_ENABLED:
               result = Boolean.compare(p1.isEnabled(), p2.isEnabled());
               break;
            case COL_ASSIGNMENTS:
               result = p1.getAssignments().size() - p2.getAssignments().size();
               break;
            case COL_OBJECTS:
               result = p1.getFindingCount() - p2.getFindingCount();
               break;
            case COL_COMPLIANT:
               result = p1.getCompliantCount() - p2.getCompliantCount();
               break;
            case COL_VIOLATIONS:
               result = p1.getViolationCount() - p2.getViolationCount();
               break;
            case COL_NOT_ASSESSABLE:
               result = p1.getNotAssessableCount() - p2.getNotAssessableCount();
               break;
            case COL_SUPPRESSED:
               result = p1.getSuppressedCount() - p2.getSuppressedCount();
               break;
            case COL_COVERAGE:
               result = Double.compare(p1.getCoverage(), p2.getCoverage());
               break;
            case COL_COMPLIANCE:
               result = Double.compare(p1.getCompliance(), p2.getCompliance());
               break;
            default:
               result = p1.getId().compareToIgnoreCase(p2.getId());
               break;
         }
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }

   /**
    * Filter for policy list
    */
   private static class PolicyFilter extends ViewerFilter implements AbstractViewerFilter
   {
      private TokenizedFilter filter = new TokenizedFilter(null);

      /**
       * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         CompliancePolicy p = (CompliancePolicy)element;
         return filter.matches(p.getId() + " " + p.getTitle());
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
    * Label provider for assignment list
    */
   private class AssignmentLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         PolicyAssignment a = (PolicyAssignment)element;
         return ((columnIndex == COL_ASSIGNMENT_SEVERITY) && (a.getSeverityOverride() != null)) ? StatusDisplayInfo.getStatusImage(a.getSeverityOverride()) : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         PolicyAssignment a = (PolicyAssignment)element;
         switch(columnIndex)
         {
            case COL_ASSIGNMENT_ID:
               return Integer.toString(a.getId());
            case COL_ASSIGNMENT_SELECTION:
               return a.getSelection();
            case COL_ASSIGNMENT_SEVERITY:
               return (a.getSeverityOverride() != null) ? StatusDisplayInfo.getStatusText(a.getSeverityOverride()) : i18n.tr("As defined by policy");
            case COL_ASSIGNMENT_ENABLED:
               return a.isEnabled() ? i18n.tr("Yes") : i18n.tr("No");
            case COL_ASSIGNMENT_CREATED_BY:
               AbstractUserObject user = session.findUserDBObjectById(a.getCreatedBy(), new ViewerElementUpdater(assignmentViewer, element));
               return (user != null) ? user.getName() : ("[" + a.getCreatedBy() + "]");
         }
         return null;
      }
   }

   /**
    * Comparator for assignment list
    */
   private static class AssignmentComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         PolicyAssignment a1 = (PolicyAssignment)e1;
         PolicyAssignment a2 = (PolicyAssignment)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_ASSIGNMENT_SELECTION:
               result = a1.getSelection().compareToIgnoreCase(a2.getSelection());
               break;
            case COL_ASSIGNMENT_SEVERITY:
               result = ((a1.getSeverityOverride() != null) ? a1.getSeverityOverride().getValue() : -1) - ((a2.getSeverityOverride() != null) ? a2.getSeverityOverride().getValue() : -1);
               break;
            case COL_ASSIGNMENT_ENABLED:
               result = Boolean.compare(a1.isEnabled(), a2.isEnabled());
               break;
            case COL_ASSIGNMENT_CREATED_BY:
               result = a1.getCreatedBy() - a2.getCreatedBy();
               break;
            default:
               result = a1.getId() - a2.getId();
               break;
         }
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }
}
