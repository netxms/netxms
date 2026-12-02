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
package org.netxms.nxmc.modules.assess.dialogs;

import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.NXCSession;
import org.netxms.client.assess.FindingResult;
import org.netxms.client.assess.PolicyDryRunResult;
import org.netxms.client.assess.PolicyDryRunResult.Example;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.AssessmentLabels;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog that shows result of compliance policy dry run
 */
public class PolicyDryRunDialog extends Dialog
{
   private static final int COL_OBJECT = 0;
   private static final int COL_RESULT = 1;
   private static final int COL_DETAILS = 2;

   private final I18n i18n = LocalizationHelper.getI18n(PolicyDryRunDialog.class);

   private NXCSession session = Registry.getSession();
   private PolicyDryRunResult result;
   private JsonViewer evidence;

   /**
    * Run policy on server without storing anything and show result.
    *
    * @param shell parent shell
    * @param definition policy definition (JSON document)
    * @param selection selection of objects (JSON document) or null to evaluate all nodes the policy is applicable to
    */
   public static void run(final Shell shell, final String definition, final String selection)
   {
      final I18n i18n = LocalizationHelper.getI18n(PolicyDryRunDialog.class);
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Evaluating compliance policy"), null) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               final PolicyDryRunResult result = session.evaluateCompliancePolicy(definition, selection);
               runInUIThread(() -> {
                  if (!shell.isDisposed())
                     new PolicyDryRunDialog(shell, result).open();
               });
            }
            catch(Exception e)
            {
               runInUIThread(() -> {
                  if (!shell.isDisposed())
                     MessageDialogHelper.openError(shell, i18n.tr("Dry Run"), String.format(i18n.tr("Cannot evaluate compliance policy: %s"), e.getLocalizedMessage()));
               });
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot evaluate compliance policy");
         }
      }.start();
   }

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param result dry run result
    */
   public PolicyDryRunDialog(Shell parentShell, PolicyDryRunResult result)
   {
      super(parentShell);
      this.result = result;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Dry Run Result"));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#isResizable()
    */
   @Override
   protected boolean isResizable()
   {
      return true;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, IDialogConstants.OK_ID, i18n.tr("Close"), true);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      StringBuilder sb = new StringBuilder();
      sb.append(String.format(i18n.tr("Nodes in scope: %d of %d"), result.getInScopeCount(), result.getExaminedCount()));
      sb.append('\n');
      sb.append(String.format(i18n.tr("Compliant: %d    Violations: %d    Not assessable: %d"), result.getPassedCount(), result.getFailedCount(), result.getNotAssessableCount()));
      if (result.getNotEvaluatedCount() > 0)
      {
         sb.append('\n');
         sb.append(String.format(i18n.tr("Dry run is incomplete: time limit was reached, %d nodes were not checked"), result.getNotEvaluatedCount()));
      }
      if (result.getExamples().size() < result.getInScopeCount())
      {
         sb.append('\n');
         sb.append(String.format(i18n.tr("Showing %d of %d nodes in scope"), result.getExamples().size(), result.getInScopeCount()));
      }
      Label summary = new Label(dialogArea, SWT.NONE);
      summary.setText(sb.toString());
      summary.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      SashForm sashForm = new SashForm(dialogArea, SWT.VERTICAL);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 800;
      gd.heightHint = 500;
      sashForm.setLayoutData(gd);

      final String[] names = { i18n.tr("Node"), i18n.tr("Result"), i18n.tr("Details") };
      final int[] widths = { 300, 150, 300 };
      final SortableTableViewer viewer = new SortableTableViewer(sashForm, names, widths, COL_RESULT, SWT.UP, SWT.BORDER | SWT.FULL_SELECTION);
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new ExampleLabelProvider());
      viewer.setComparator(new ViewerComparator() {
         @Override
         public int compare(Viewer v, Object e1, Object e2)
         {
            Example x1 = (Example)e1;
            Example x2 = (Example)e2;
            int r;
            switch((Integer)viewer.getTable().getSortColumn().getData("ID"))
            {
               case COL_RESULT:
                  r = resultOrder(x1.getResult()) - resultOrder(x2.getResult());
                  if (r == 0)
                     r = session.getObjectName(x1.getObjectId()).compareToIgnoreCase(session.getObjectName(x2.getObjectId()));
                  break;
               case COL_DETAILS:
                  r = AssessmentLabels.getReasonText(x1.getReason()).compareToIgnoreCase(AssessmentLabels.getReasonText(x2.getReason()));
                  break;
               default:
                  r = session.getObjectName(x1.getObjectId()).compareToIgnoreCase(session.getObjectName(x2.getObjectId()));
                  break;
            }
            return (viewer.getTable().getSortDirection() == SWT.UP) ? r : -r;
         }
      });
      viewer.setInput(result.getExamples().toArray());
      viewer.addSelectionChangedListener((event) -> {
         IStructuredSelection selection = viewer.getStructuredSelection();
         evidence.setContent((selection.size() == 1) ? ((Example)selection.getFirstElement()).getEvidence() : "", selection.size() == 1);
      });

      evidence = new JsonViewer(sashForm, SWT.BORDER);
      sashForm.setWeights(new int[] { 60, 40 });

      return dialogArea;
   }

   /**
    * Order of results: what needs attention comes first
    */
   private static int resultOrder(FindingResult result)
   {
      switch(result)
      {
         case FAIL:
            return 0;
         case UNKNOWN:
            return 1;
         default:
            return 2;
      }
   }

   /**
    * Label provider for evaluated objects
    */
   private class ExampleLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         if (columnIndex != COL_RESULT)
            return null;
         switch(((Example)element).getResult())
         {
            case PASS:
               return StatusDisplayInfo.getStatusImage(ObjectStatus.NORMAL);
            case FAIL:
               return StatusDisplayInfo.getStatusImage(ObjectStatus.MAJOR);
            default:
               return StatusDisplayInfo.getStatusImage(ObjectStatus.UNKNOWN);
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         Example e = (Example)element;
         switch(columnIndex)
         {
            case COL_OBJECT:
               return session.getObjectName(e.getObjectId());
            case COL_RESULT:
               switch(e.getResult())
               {
                  case PASS:
                     return i18n.tr("Compliant");
                  case FAIL:
                     return i18n.tr("Violation");
                  default:
                     return i18n.tr("Not assessable");
               }
            case COL_DETAILS:
               return AssessmentLabels.getReasonText(e.getReason());
         }
         return null;
      }
   }
}
