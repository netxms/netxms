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
import java.util.IdentityHashMap;
import java.util.List;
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
import org.eclipse.jface.viewers.StructuredSelection;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.NXCSession;
import org.netxms.client.SessionListener;
import org.netxms.client.SessionNotification;
import org.netxms.client.assess.AdvisoryRule;
import org.netxms.client.assess.AdvisoryRuleState;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.AbstractViewerFilter;
import org.netxms.nxmc.base.views.ConfigurationView;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.AdvisoryRuleModel;
import org.netxms.nxmc.modules.assess.AssessmentLabels;
import org.netxms.nxmc.modules.assess.dialogs.AdvisoryRuleEditDialog;
import org.netxms.nxmc.modules.assess.dialogs.VulnerabilityDetailsDialog;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Advisory rule manager: rules that tell if a vulnerability applies to an object whose firmware matches an affects
 * entry of the vulnerability record. Rules come from the advisory bundle and from local rules, which are managed
 * here.
 */
public class AdvisoryRuleManager extends ConfigurationView implements SessionListener
{
   private final I18n i18n = LocalizationHelper.getI18n(AdvisoryRuleManager.class);

   public static final int COL_ID = 0;
   public static final int COL_ORIGIN = 1;
   public static final int COL_VULNERABILITY = 2;
   public static final int COL_AFFECTS_ENTRY = 3;
   public static final int COL_STATE = 4;
   public static final int COL_REVISION = 5;
   public static final int COL_DESCRIPTION = 6;
   public static final int COL_PROBLEM = 7;

   private NXCSession session;
   private boolean canManage;
   private Map<AdvisoryRule, String> descriptions = new IdentityHashMap<>();
   private SortableTableViewer viewer;
   private RuleFilter filter = new RuleFilter();
   private JsonViewer definition;
   private Action actionNew;
   private Action actionEdit;
   private Action actionEnable;
   private Action actionDisable;
   private Action actionDelete;
   private Action actionShowVulnerability;

   /**
    * Create advisory rule manager view
    */
   public AdvisoryRuleManager()
   {
      super(LocalizationHelper.getI18n(AdvisoryRuleManager.class).tr("Advisory Rules"), ResourceManager.getImageDescriptor("icons/config-views/reports.png"),
            "config.advisory-rules", true);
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

      final String[] names = { i18n.tr("Rule ID"), i18n.tr("Origin"), i18n.tr("Vulnerability"), i18n.tr("Affects entry"), i18n.tr("State"), i18n.tr("Revision"),
            i18n.tr("Description"), i18n.tr("Problem") };
      final int[] widths = { 300, 240, 160, 110, 230, 80, 400, 300 };
      viewer = new SortableTableViewer(sashForm, names, widths, COL_ID, SWT.UP, SWT.MULTI | SWT.FULL_SELECTION, "AdvisoryRuleManager");
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new RuleLabelProvider());
      viewer.setComparator(new RuleComparator());
      viewer.addFilter(filter);
      setFilterClient(viewer, filter);
      viewer.addSelectionChangedListener((event) -> onSelectionChange());
      viewer.addDoubleClickListener((event) -> editRule());

      definition = new JsonViewer(sashForm, SWT.NONE);

      sashForm.setWeights(new int[] { 65, 35 });

      createActions();

      MenuManager menuManager = new MenuManager();
      menuManager.setRemoveAllWhenShown(true);
      menuManager.addMenuListener((m) -> fillLocalMenu(m));
      viewer.getControl().setMenu(menuManager.createContextMenu(viewer.getControl()));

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
      viewer.getControl().setFocus();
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
            if (!viewer.getControl().isDisposed())
               refresh();
         });
      }
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionNew = new Action(i18n.tr("&New rule..."), SharedIcons.ADD_OBJECT) {
         @Override
         public void run()
         {
            AdvisoryRuleModel model = new AdvisoryRuleModel();
            model.id = "local:";
            AdvisoryRuleEditDialog.editRule(AdvisoryRuleManager.this, model.toJson(), true);
         }
      };
      addKeyBinding("M1+N", actionNew);

      actionEdit = new Action(i18n.tr("&Edit rule..."), SharedIcons.EDIT) {
         @Override
         public void run()
         {
            editRule();
         }
      };
      addKeyBinding("M3+ENTER", actionEdit);

      actionEnable = new Action(i18n.tr("En&able")) {
         @Override
         public void run()
         {
            setRuleState(true);
         }
      };

      actionDisable = new Action(i18n.tr("D&isable")) {
         @Override
         public void run()
         {
            setRuleState(false);
         }
      };

      actionDelete = new Action(i18n.tr("&Delete local rule"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deleteRules();
         }
      };
      addKeyBinding("M1+D", actionDelete);

      actionShowVulnerability = new Action(i18n.tr("&Vulnerability details...")) {
         @Override
         public void run()
         {
            IStructuredSelection selection = viewer.getStructuredSelection();
            if (selection.size() == 1)
               VulnerabilityDetailsDialog.open(AdvisoryRuleManager.this, ((AdvisoryRule)selection.getFirstElement()).getVulnerabilityId());
         }
      };
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionNew);
      manager.add(actionEdit);
      manager.add(actionEnable);
      manager.add(actionDisable);
      manager.add(actionDelete);
      manager.add(new Separator());
      manager.add(actionShowVulnerability);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionNew);
   }

   /**
    * Check if rule is the one in effect for its ID. Rule of the bundle that is replaced by a local rule is not:
    * operations by rule ID apply to the local rule.
    *
    * @param rule advisory rule
    * @return true if rule is in effect for its ID
    */
   private static boolean isEffective(AdvisoryRule rule)
   {
      return rule.getState() != AdvisoryRuleState.REPLACED;
   }

   /**
    * Update state of actions according to current selection and access rights
    */
   private void updateActionState()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      boolean hasEnabled = false, hasDisabled = false, hasLocal = false;
      for(Object o : selection.toList())
      {
         AdvisoryRule r = (AdvisoryRule)o;
         if (r.isLocal())
            hasLocal = true;
         if (!isEffective(r))
            continue;
         if (r.isEnabled())
            hasEnabled = true;
         else
            hasDisabled = true;
      }
      actionNew.setEnabled(canManage);
      actionEdit.setEnabled(canManage && (selection.size() == 1) && isEffective((AdvisoryRule)selection.getFirstElement()));
      actionEnable.setEnabled(canManage && hasDisabled);
      actionDisable.setEnabled(canManage && hasEnabled);
      actionDelete.setEnabled(canManage && hasLocal);
      actionShowVulnerability.setEnabled(selection.size() == 1);
   }

   /**
    * Handle change of selection: show definition of selected rule
    */
   private void onSelectionChange()
   {
      updateActionState();
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.size() == 1)
         definition.setContent(((AdvisoryRule)selection.getFirstElement()).getDefinition(), true);
      else
         definition.setContent("", false);
   }

   /**
    * Edit selected rule. Saving a rule of the bundle creates local rule that is used in place of it.
    */
   private void editRule()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (!canManage || (selection.size() != 1))
         return;
      AdvisoryRule rule = (AdvisoryRule)selection.getFirstElement();
      if (isEffective(rule))
         AdvisoryRuleEditDialog.editRule(this, rule.getDefinition(), false);
   }

   /**
    * Enable or disable selected rules. For a rule of the bundle the server creates local copy with requested state.
    *
    * @param enabled new state
    */
   private void setRuleState(final boolean enabled)
   {
      final List<String> rules = new ArrayList<>();
      for(Object o : viewer.getStructuredSelection().toList())
      {
         AdvisoryRule r = (AdvisoryRule)o;
         if (isEffective(r) && (r.isEnabled() != enabled))
            rules.add(r.getId());
      }
      if (rules.isEmpty())
         return;

      new Job(enabled ? i18n.tr("Enabling advisory rules") : i18n.tr("Disabling advisory rules"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(String id : rules)
               session.setAdvisoryRuleEnabled(id, enabled);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot change state of advisory rule");
         }
      }.start();
   }

   /**
    * Delete selected local rules
    */
   private void deleteRules()
   {
      final List<String> rules = new ArrayList<>();
      for(Object o : viewer.getStructuredSelection().toList())
         if (((AdvisoryRule)o).isLocal())
            rules.add(((AdvisoryRule)o).getId());
      if (rules.isEmpty())
         return;

      if (!MessageDialogHelper.openQuestion(getWindow().getShell(), i18n.tr("Delete Local Rules"),
            String.format(i18n.tr("Do you want to delete local advisory rules %s?\n\nRules of the advisory bundle that they replace will be in effect again."), String.join(", ", rules))))
         return;

      new Job(i18n.tr("Deleting advisory rules"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(String id : rules)
               session.deleteAdvisoryRule(id);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete advisory rule");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      new Job(i18n.tr("Loading advisory rules"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<AdvisoryRule> rules = session.getAdvisoryRules();
            final Map<AdvisoryRule, String> ruleDescriptions = new IdentityHashMap<>();
            for(AdvisoryRule r : rules)
               ruleDescriptions.put(r, AdvisoryRuleModel.isValid(r.getDefinition()) ? AdvisoryRuleModel.parse(r.getDefinition()).description : "");
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed())
                  return;

               // Rule of the bundle and local rule that replaces it have the same ID
               List<String> selectedRules = new ArrayList<>();
               for(Object o : viewer.getStructuredSelection().toList())
                  selectedRules.add(getKey((AdvisoryRule)o));

               descriptions = ruleDescriptions;
               viewer.setInput(rules.toArray());

               List<AdvisoryRule> selection = new ArrayList<>();
               for(AdvisoryRule r : rules)
                  if (selectedRules.contains(getKey(r)))
                     selection.add(r);
               viewer.setSelection(new StructuredSelection(selection));
               onSelectionChange();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load advisory rules");
         }
      }.start();
   }

   /**
    * Get key that identifies rule within the list
    */
   private static String getKey(AdvisoryRule rule)
   {
      return (rule.isLocal() ? "L:" : "B:") + rule.getId();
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
    * Get description of a rule
    */
   private String getDescription(AdvisoryRule rule)
   {
      String text = descriptions.get(rule);
      return (text != null) ? text : "";
   }

   /**
    * Label provider for rule list
    */
   private class RuleLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         if (columnIndex != COL_STATE)
            return null;
         AdvisoryRule r = (AdvisoryRule)element;
         switch(r.getState())
         {
            case ACTIVE:
               return StatusDisplayInfo.getStatusImage(r.isSupported() ? ObjectStatus.NORMAL : ObjectStatus.WARNING);
            case NO_TARGET:
               return StatusDisplayInfo.getStatusImage(ObjectStatus.UNKNOWN);
            default:
               return StatusDisplayInfo.getStatusImage(ObjectStatus.DISABLED);
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         AdvisoryRule r = (AdvisoryRule)element;
         switch(columnIndex)
         {
            case COL_ID:
               return r.getId();
            case COL_ORIGIN:
               return AssessmentLabels.getRuleOriginName(r);
            case COL_VULNERABILITY:
               return r.getVulnerabilityId();
            case COL_AFFECTS_ENTRY:
               return r.getAffectsEntryId();
            case COL_STATE:
               return AssessmentLabels.getRuleStateName(r);
            case COL_REVISION:
               return Integer.toString(r.getRevision());
            case COL_DESCRIPTION:
               return getDescription(r);
            case COL_PROBLEM:
               return r.getConditionError();
         }
         return null;
      }
   }

   /**
    * Comparator for rule list
    */
   private class RuleComparator extends ViewerComparator
   {
      /**
       * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         AdvisoryRule r1 = (AdvisoryRule)e1;
         AdvisoryRule r2 = (AdvisoryRule)e2;
         int result;
         switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
         {
            case COL_ORIGIN:
               result = r1.getOrigin().getValue() - r2.getOrigin().getValue();
               break;
            case COL_VULNERABILITY:
               result = r1.getVulnerabilityId().compareToIgnoreCase(r2.getVulnerabilityId());
               if (result == 0)
                  result = r1.getAffectsEntryId().compareToIgnoreCase(r2.getAffectsEntryId());
               break;
            case COL_AFFECTS_ENTRY:
               result = r1.getAffectsEntryId().compareToIgnoreCase(r2.getAffectsEntryId());
               break;
            case COL_STATE:
               result = r1.getState().getValue() - r2.getState().getValue();
               break;
            case COL_REVISION:
               result = r1.getRevision() - r2.getRevision();
               break;
            case COL_DESCRIPTION:
               result = getDescription(r1).compareToIgnoreCase(getDescription(r2));
               break;
            case COL_PROBLEM:
               result = r1.getConditionError().compareToIgnoreCase(r2.getConditionError());
               break;
            default:
               result = 0;
               break;
         }
         if (result == 0)
            result = r1.getId().compareToIgnoreCase(r2.getId());
         if (result == 0)
            result = r1.getOrigin().getValue() - r2.getOrigin().getValue();
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }

   /**
    * Filter for rule list
    */
   private class RuleFilter extends ViewerFilter implements AbstractViewerFilter
   {
      private TokenizedFilter filter = new TokenizedFilter(null);

      /**
       * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
       */
      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         AdvisoryRule r = (AdvisoryRule)element;
         return filter.matches(r.getId() + " " + r.getVulnerabilityId() + " " + AssessmentLabels.getRuleOriginName(r) + " " + AssessmentLabels.getRuleStateName(r) + " " + getDescription(r));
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
