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
package org.netxms.nxmc.modules.kpi.dialogs;

import java.time.LocalDate;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.ScrolledComposite;
import org.eclipse.swt.events.ControlAdapter;
import org.eclipse.swt.events.ControlEvent;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.DateTime;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiModelParameterSet;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for creating new set of model parameters or superseding existing one. Provider and object of superseded set cannot
 * be changed.
 */
public class KpiModelParameterSetDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiModelParameterSetDialog.class);

   private Facility facility;
   private KpiModelParameterSet current;
   private KpiModelParameterSet parameterSet;
   private LabeledCombo providerSelector;
   private LabeledCombo objectSelector;
   private DateTime effectiveFromSelector;
   private ScrolledComposite scroller;
   private Composite valueArea;
   private LabeledText justification;
   private List<KpiCatalog.Provider> providers = new ArrayList<>(); // provider of each provider selector entry
   private List<Long> objects = new ArrayList<>(); // object ID of each object selector entry (null for facility)
   private Map<KpiCatalog.ModelParameter, LabeledText> editors = new LinkedHashMap<>();

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param catalog KPI catalog
    * @param facility facility
    * @param current set to supersede or null to create new set
    */
   public KpiModelParameterSetDialog(Shell parentShell, KpiCatalog catalog, Facility facility, KpiModelParameterSet current)
   {
      super(parentShell);
      this.facility = facility;
      this.current = current;
      for(KpiCatalog.Provider p : catalog.getProviders())
      {
         if (!p.getModelParameters().isEmpty())
            providers.add(p);
      }
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText((current != null) ? i18n.tr("Supersede Model Parameters") : i18n.tr("Add Model Parameters"));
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
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      layout.numColumns = 2;
      layout.makeColumnsEqualWidth = true;
      dialogArea.setLayout(layout);

      SelectionAdapter selectionListener = new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            createEditors();
         }
      };

      String providerId = (current != null) ? current.getProviderId() : facility.getProviderId();
      int selection = 0;
      providerSelector = new LabeledCombo(dialogArea, SWT.NONE);
      providerSelector.setLabel(i18n.tr("Computation provider"));
      for(int i = 0; i < providers.size(); i++)
      {
         KpiCatalog.Provider p = providers.get(i);
         providerSelector.add(p.getDisplayName() + " (" + p.getId() + ")");
         if (p.getId().equals(providerId))
            selection = i;
      }
      providerSelector.select(selection);
      providerSelector.setEnabled(current == null);
      providerSelector.addSelectionListener(selectionListener);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 260;
      providerSelector.setLayoutData(gd);

      objectSelector = new LabeledCombo(dialogArea, SWT.NONE);
      objectSelector.setLabel(i18n.tr("Object"));
      if (current != null)
      {
         objects.add(current.getObjectId());
         objectSelector.add(KpiDisplay.formatModelParameterObject(current.getObjectId(), current.getObjectName()));
      }
      else
      {
         objects.add(null);
         objectSelector.add(KpiDisplay.formatModelParameterObject(null, null));
         List<AbstractObject> domains = new ArrayList<>(facility.getAllChildren(AbstractObject.OBJECT_POWERDOMAIN));
         domains.sort((o1, o2) -> o1.getObjectName().compareToIgnoreCase(o2.getObjectName()));
         for(AbstractObject o : domains)
         {
            objects.add(o.getObjectId());
            objectSelector.add(o.getObjectName());
         }
      }
      objectSelector.select(0);
      objectSelector.setEnabled(current == null);
      objectSelector.addSelectionListener(selectionListener);
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 260;
      objectSelector.setLayoutData(gd);

      effectiveFromSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("Effective from"), (current != null) ? current.getEffectiveFrom() : LocalDate.now(),
            new GridData(SWT.LEFT, SWT.CENTER, false, false, 2, 1));

      scroller = new ScrolledComposite(dialogArea, SWT.BORDER | SWT.V_SCROLL);
      scroller.setExpandHorizontal(true);
      scroller.setExpandVertical(true);
      WidgetHelper.setScrollBarIncrement(scroller, SWT.VERTICAL, 20);
      scroller.addControlListener(new ControlAdapter() {
         @Override
         public void controlResized(ControlEvent e)
         {
            updateScroller();
         }
      });
      gd = new GridData(SWT.FILL, SWT.FILL, true, true, 2, 1);
      gd.heightHint = 260;
      scroller.setLayoutData(gd);

      valueArea = new Composite(scroller, SWT.NONE);
      layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      valueArea.setLayout(layout);
      scroller.setContent(valueArea);

      justification = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL);
      justification.setLabel(i18n.tr("Justification"));
      justification.setTextLimit(1023);
      justification.setText(((current != null) && (current.getJustification() != null)) ? current.getJustification() : "");
      gd = new GridData(SWT.FILL, SWT.FILL, true, false, 2, 1);
      gd.heightHint = 100;
      gd.widthHint = 450;
      justification.setLayoutData(gd);

      createEditors();
      return dialogArea;
   }

   /**
    * Get ID of selected object.
    *
    * @return power domain ID or null for the facility as a whole
    */
   private Long getSelectedObject()
   {
      return objects.get(Math.max(objectSelector.getSelectionIndex(), 0));
   }

   /**
    * Create editor for each parameter that can be set for selected provider and object. Values already entered are kept.
    */
   private void createEditors()
   {
      Map<String, String> texts = new TreeMap<>();
      if (editors.isEmpty() && (current != null))
         current.getValues().forEach((name, value) -> texts.put(name, value.toString()));
      editors.forEach((parameter, editor) -> texts.put(parameter.getName(), editor.getText()));

      for(Control c : valueArea.getChildren())
         c.dispose();
      editors.clear();

      boolean facilitySelected = (getSelectedObject() == null);
      for(KpiCatalog.ModelParameter p : providers.get(Math.max(providerSelector.getSelectionIndex(), 0)).getModelParameters())
      {
         if (!facilitySelected && !p.isPowerDomainScope())
            continue;

         LabeledText editor = new LabeledText(valueArea, SWT.NONE);
         StringBuilder label = new StringBuilder(p.getName());
         if (p.getUnit() != null)
            label.append(" (").append(p.getUnit()).append(')');
         if ((p.getDescription() != null) && !p.getDescription().isEmpty())
            label.append(" - ").append(p.getDescription());
         if (facilitySelected && p.isPowerDomainScope())
            label.append(' ').append(i18n.tr("[all or none of power domain parameters]"));
         editor.setLabel(label.toString());
         editor.setText(texts.getOrDefault(p.getName(), ""));
         editor.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
         editors.put(p, editor);
      }
      valueArea.layout(true, true);
      updateScroller();
   }

   /**
    * Update size of scrolled area
    */
   private void updateScroller()
   {
      scroller.setMinSize(valueArea.computeSize(scroller.getClientArea().width, SWT.DEFAULT));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      Map<String, Double> values = new TreeMap<>();
      String missingDomainParameter = null;
      String missingFacilityParameter = null;
      boolean domainParameters = (getSelectedObject() != null);
      for(Map.Entry<KpiCatalog.ModelParameter, LabeledText> e : editors.entrySet())
      {
         KpiCatalog.ModelParameter p = e.getKey();
         String text = e.getValue().getText().trim();
         if (text.isEmpty())
         {
            if (p.isPowerDomainScope())
               missingDomainParameter = p.getName();
            else
               missingFacilityParameter = p.getName();
            continue;
         }

         double value;
         try
         {
            value = Double.parseDouble(text);
         }
         catch(NumberFormatException ex)
         {
            value = Double.NaN;
         }
         if (!Double.isFinite(value))
         {
            MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Value of parameter {0} must be a number.", p.getName()));
            return;
         }
         values.put(p.getName(), value);
         if (p.isPowerDomainScope())
            domainParameters = true;
      }

      // Set that ends the previous one has no values and can be superseded by set without values (for example, with another day)
      if (!values.isEmpty() || (current == null) || !current.getValues().isEmpty())
      {
         String missing = (missingFacilityParameter != null) ? missingFacilityParameter : (domainParameters ? missingDomainParameter : null);
         if ((missing == null) && values.isEmpty())
            missing = missingDomainParameter;
         if (missing != null)
         {
            MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Value of parameter {0} is missing. All parameters must be given together.", missing));
            return;
         }
      }

      String text = justification.getText().trim();
      if (text.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Justification is mandatory."));
         return;
      }

      parameterSet = new KpiModelParameterSet(providers.get(providerSelector.getSelectionIndex()).getId(), getSelectedObject(), KpiDisplay.getDate(effectiveFromSelector), values, text);
      super.okPressed();
   }

   /**
    * Get set of model parameters created from dialog input.
    *
    * @return set of model parameters
    */
   public KpiModelParameterSet getParameterSet()
   {
      return parameterSet;
   }
}
