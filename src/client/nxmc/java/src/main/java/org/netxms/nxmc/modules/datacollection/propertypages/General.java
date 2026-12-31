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
package org.netxms.nxmc.modules.datacollection.propertypages;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.events.SelectionListener;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Group;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Spinner;
import org.eclipse.swt.widgets.Text;
import org.netxms.base.Duration;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.DataType;
import org.netxms.client.datacollection.DataCollectionItem;
import org.netxms.client.datacollection.DataCollectionObject;
import org.netxms.client.datacollection.DataCollectionTable;
import org.netxms.client.datacollection.RetentionPolicy;
import org.netxms.client.mt.MappingTableDescriptor;
import org.netxms.client.objects.Node;
import org.netxms.client.objects.Sensor;
import org.netxms.client.snmp.SnmpObjectId;
import org.netxms.client.snmp.SnmpObjectIdFormatException;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.propertypages.PropertyDialog;
import org.netxms.nxmc.base.widgets.AbstractSelector;
import org.netxms.nxmc.base.widgets.Hyperlink;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.base.widgets.events.HyperlinkAdapter;
import org.netxms.nxmc.base.widgets.events.HyperlinkEvent;
import org.netxms.nxmc.base.widgets.helpers.SelectorConfigurator;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.datacollection.DataCollectionObjectEditor;
import org.netxms.nxmc.modules.datacollection.dialogs.IParameterSelectionDialog;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectAgentParamDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectBACnetObjectDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectInternalParamDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectOtlpMetricDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectParameterScriptDialog;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectSmclpDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectSnmpParamDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectTrafficMetricDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.SelectWebServiceDlg;
import org.netxms.nxmc.modules.datacollection.dialogs.WinPerfCounterSelectionDialog;
import org.netxms.nxmc.modules.datacollection.widgets.helpers.DataCollectionDisplayInfo;
import org.netxms.nxmc.modules.objects.widgets.ObjectSelector;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * "General" property page for DCO
 */
public class General extends AbstractDCIPropertyPage
{
   private final I18n i18n = LocalizationHelper.getI18n(General.class);

   public static final String[] DATA_UNITS = 
   {
      "%",
      "°C",
      "°F",
      "A",
      "B (IEC)",
      "b (IEC)",
      "B (Metric)",
      "b (Metric)",
      "B/s",
      "b/s",
      "dBm",
      "Epoch time", //special
      "Hz",
      "J",
      "lm",
      "lx",
      "N",
      "Pa",
      "rpm",
      "s",
      "T",
      "TimeSpan", //special
      "W",
      "V",
      "Ω"
   };
   private static final int SUB_ELEMENT_INDENT = 20;

   private NXCSession session = Registry.getSession();
	private DataCollectionObject dco;
   private Combo origin;
   private MetricSelector metricSelector;
	private LabeledText description;
	private ObjectSelector sourceNode;
   private Combo dataType;
   private Combo useMultipliers;
   private Combo dataUnit;
   private Combo mappingTableSelector;
   private List<MappingTableDescriptor> mappingTableList;
	private Button scheduleDefault;
   private Button scheduleFixed;
   private Button scheduleAdvanced;
   private Composite pollingIntervalComposite;
   private Hyperlink scheduleLink;
   private Button storagePolicy;
   private Combo retentionPolicySelector;
   private List<RetentionPolicy> retentionPolicies;
   private Button storageFixed;
   private Button storageNoStorage;
   private Composite retentionTimeComposite;
	private Text pollingInterval;
	private Text retentionTime;
	private Button checkSaveOnlyChangedValues;
	private Spinner sampleSaveInterval;
   private Button checkTemplateOverride;

   /**
    * Create page.
    *
    * @param editor data collection object editor
    */
   public General(DataCollectionObjectEditor editor)
   {
      super(LocalizationHelper.getI18n(General.class).tr("General"), editor);
   }

   /**
    * @see org.eclipse.jface.preference.PreferencePage#createContents(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createContents(Composite parent)
   {
      Composite dialogArea = (Composite)super.createContents(parent);
      dco = editor.getObject();

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginWidth = 0;
      layout.marginRight = WidgetHelper.OUTER_SPACING;
      layout.marginHeight = 0;
      dialogArea.setLayout(layout);

      Group groupMetricConfig = new Group(dialogArea, SWT.NONE);
      groupMetricConfig.setText(i18n.tr("Metric to collect"));
      layout = new GridLayout();
      layout.marginHeight = WidgetHelper.OUTER_SPACING;
      layout.marginWidth = WidgetHelper.OUTER_SPACING;
      layout.numColumns = 2;
      groupMetricConfig.setLayout(layout);
      GridData gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      gd.verticalAlignment = SWT.FILL;
      groupMetricConfig.setLayoutData(gd);

      origin = WidgetHelper.createLabeledCombo(groupMetricConfig, SWT.READ_ONLY, i18n.tr("Origin"), new GridData());
      origin.add(i18n.tr("Internal"));
      origin.add(i18n.tr("NetXMS Agent"));
      origin.add(i18n.tr("SNMP"));
      origin.add(i18n.tr("Web Service"));
      origin.add(i18n.tr("Push"));
      origin.add(i18n.tr("Windows Performance Counters"));
      origin.add(i18n.tr("SM-CLP"));
      origin.add(i18n.tr("Script"));
      origin.add(i18n.tr("SSH"));
      origin.add(i18n.tr("MQTT"));
      origin.add(i18n.tr("Network Device Driver"));
      origin.add(i18n.tr("Modbus"));
      origin.add(i18n.tr("EtherNet/IP"));
      origin.add(i18n.tr("Cloud Connector"));
      origin.add(i18n.tr("OTLP"));
      origin.add(i18n.tr("Traffic Observer"));
      origin.add(i18n.tr("NETCONF"));
      origin.add(i18n.tr("Computed"));
      origin.add(i18n.tr("BACnet"));
      origin.select(dco.getOrigin().getValue());
      origin.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            onOriginChange();
         }
      });

      sourceNode = new ObjectSelector(groupMetricConfig, SWT.NONE, true);
      sourceNode.setLabel(i18n.tr("Source node override"));
      sourceNode.setObjectClass(Set.of(Node.class, Sensor.class));
      sourceNode.setObjectId(dco.getSourceNode());
      sourceNode.setEnabled(dco.getOrigin() != DataOrigin.PUSH && dco.getOrigin() != DataOrigin.OTLP && dco.getOrigin() != DataOrigin.COMPUTED);
      sourceNode.addModifyListener((e) -> editor.setSourceNode(sourceNode.getObjectId()));
      gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      gd.verticalAlignment = SWT.FILL;
      sourceNode.setLayoutData(gd);

      metricSelector = new MetricSelector(groupMetricConfig);
      metricSelector.setMetricName(dco.getName());
      metricSelector.setLabel("Metric");
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalSpan = 2;
      metricSelector.setLayoutData(gd);

      description = new LabeledText(groupMetricConfig, SWT.NONE);
      description.setLabel(i18n.tr("Display name"));
      description.getTextControl().setTextLimit(255);
      description.setText(dco.getDescription());
      gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      gd.horizontalSpan = 2;
      description.setLayoutData(gd);

      if (dco instanceof DataCollectionItem)
      {
         DataCollectionItem dci = (DataCollectionItem)dco;

         Group groupProcessingAndVisualization = new Group(dialogArea, SWT.NONE);
         groupProcessingAndVisualization.setText(i18n.tr("Data type and display"));
         layout = new GridLayout();
         layout.marginHeight = WidgetHelper.OUTER_SPACING;
         layout.marginWidth = WidgetHelper.OUTER_SPACING;
         layout.numColumns = 3;
         groupProcessingAndVisualization.setLayout(layout);
         gd = new GridData();
         gd.grabExcessHorizontalSpace = true;
         gd.horizontalAlignment = SWT.FILL;
         gd.verticalAlignment = SWT.FILL;
         groupProcessingAndVisualization.setLayoutData(gd);

         gd = new GridData();
         gd.grabExcessHorizontalSpace = true;
         gd.horizontalAlignment = SWT.FILL;
         dataType = WidgetHelper.createLabeledCombo(groupProcessingAndVisualization, SWT.READ_ONLY, i18n.tr("Data Type"), gd);
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.INT32));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.UINT32));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.COUNTER32));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.INT64));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.UINT64));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.COUNTER64));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.FLOAT));
         dataType.add(DataCollectionDisplayInfo.getDataTypeName(DataType.STRING));
         dataType.select(getDataTypePosition(dci.getDataType()));

         gd = new GridData();
         gd.grabExcessHorizontalSpace = true;
         gd.horizontalAlignment = SWT.FILL;
         dataUnit = WidgetHelper.createLabeledCombo(groupProcessingAndVisualization, SWT.NONE, "Units", gd);
         int selection = -1;
         int index = 0;
         for(; index < DATA_UNITS.length; index++)
         {
            dataUnit.add(DATA_UNITS[index]);
            if (dci.getUnitName() != null && dci.getUnitName().equals(DATA_UNITS[index]))
            {
               selection = index;
            }
         }
         if (selection == -1 && dci.getUnitName() != null)
         {
            dataUnit.add(dci.getUnitName());
            selection = index;
         }
         dataUnit.select(selection);

         useMultipliers = WidgetHelper.createLabeledCombo(groupProcessingAndVisualization, SWT.READ_ONLY, i18n.tr("Use multipliers"), new GridData());
         useMultipliers.add("Default");
         useMultipliers.add("Yes");
         useMultipliers.add("No");
         useMultipliers.select(dci.getMultipliersSelection());

         gd = new GridData();
         gd.grabExcessHorizontalSpace = true;
         gd.horizontalAlignment = SWT.FILL;
         gd.horizontalSpan = 3;
         mappingTableSelector = WidgetHelper.createLabeledCombo(groupProcessingAndVisualization, SWT.READ_ONLY, i18n.tr("Display value mapping table"), gd);
         mappingTableSelector.add(i18n.tr("(none)"));
         mappingTableSelector.select(0);
         mappingTableSelector.setEnabled(false);
         loadMappingTables(dci.getMappingTableId());
      }

      Group groupPolling = new Group(dialogArea, SWT.NONE);
      groupPolling.setText(i18n.tr("Collection schedule"));
      layout = new GridLayout();
      layout.marginTop = WidgetHelper.OUTER_SPACING;
      layout.marginBottom = WidgetHelper.OUTER_SPACING * 2;
      layout.marginWidth = WidgetHelper.OUTER_SPACING;
      layout.numColumns = 2;
      groupPolling.setLayout(layout);
      gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      gd.verticalAlignment = SWT.FILL;
      groupPolling.setLayoutData(gd);

      SelectionListener pollingButtons = new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            pollingInterval.setEnabled(scheduleFixed.getSelection());
            if (scheduleFixed.getSelection())
            {
               pollingInterval.setFocus();
            }
            pollingIntervalComposite.setVisible(scheduleFixed.getSelection());
            scheduleLink.setVisible(scheduleAdvanced.getSelection());
         }
      };

      scheduleDefault = new Button(groupPolling, SWT.RADIO);
      scheduleDefault.setText(i18n.tr("Server default interval ({0})", Duration.format(session.getDefaultDciPollingInterval())));
      scheduleDefault.setSelection(dco.getPollingScheduleType() == DataCollectionObject.POLLING_SCHEDULE_DEFAULT);
      scheduleDefault.addSelectionListener(pollingButtons);
      gd = new GridData(SWT.LEFT, SWT.CENTER, false, false);
      gd.horizontalSpan = 2;
      scheduleDefault.setLayoutData(gd);

      scheduleFixed = new Button(groupPolling, SWT.RADIO);
      scheduleFixed.setText(i18n.tr("Custom interval"));
      scheduleFixed.setSelection(dco.getPollingScheduleType() == DataCollectionObject.POLLING_SCHEDULE_CUSTOM);
      scheduleFixed.addSelectionListener(pollingButtons);
      scheduleFixed.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

      pollingIntervalComposite = new Composite(groupPolling, SWT.NONE);
      layout = new GridLayout();
      layout.marginHeight = 0;
      layout.marginWidth = 0;
      layout.horizontalSpacing = WidgetHelper.INNER_SPACING;
      pollingIntervalComposite.setLayout(layout);
      pollingInterval = new Text(pollingIntervalComposite, SWT.BORDER);
      pollingInterval.setText(dco.getPollingInterval() != null ? dco.getPollingInterval() : "");
      pollingInterval.setToolTipText(i18n.tr("Interval in seconds or with unit suffix: s, m, h, d, w (for example 90, 5m, 2h 30m)"));
      pollingInterval.setEnabled((dco.getPollingScheduleType() == DataCollectionObject.POLLING_SCHEDULE_CUSTOM) && (dco.getOrigin() != DataOrigin.PUSH) && (dco.getOrigin() != DataOrigin.OTLP) && (dco.getOrigin() != DataOrigin.COMPUTED));
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      pollingInterval.setLayoutData(gd);

      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalIndent = SUB_ELEMENT_INDENT;
      pollingIntervalComposite.setLayoutData(gd);

      scheduleAdvanced = new Button(groupPolling, SWT.RADIO);
      scheduleAdvanced.setText(i18n.tr("Advanced schedule"));
      scheduleAdvanced.setSelection(dco.getPollingScheduleType() == DataCollectionObject.POLLING_SCHEDULE_ADVANCED);
      scheduleAdvanced.addSelectionListener(pollingButtons);
      scheduleAdvanced.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

      scheduleLink = new Hyperlink(groupPolling, SWT.NONE);
      scheduleLink.setText("Configure");
      scheduleLink.setUnderlined(true);
      scheduleLink.addHyperlinkListener(new HyperlinkAdapter() {
         @Override
         public void linkActivated(HyperlinkEvent e)
         {
            ((PropertyDialog)getContainer()).showPage("customSchedule");
         }
      });
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalIndent = SUB_ELEMENT_INDENT;
      scheduleLink.setLayoutData(gd);

      pollingIntervalComposite.setVisible(scheduleFixed.getSelection());
      scheduleLink.setVisible(scheduleAdvanced.getSelection());

      Group groupRetention = new Group(dialogArea, SWT.NONE);
      groupRetention.setText(i18n.tr("History retention period"));
      layout = new GridLayout();
      layout.marginTop = WidgetHelper.OUTER_SPACING;
      layout.marginBottom = WidgetHelper.OUTER_SPACING * 2;
      layout.marginWidth = WidgetHelper.OUTER_SPACING;
      layout.numColumns = 2;
      groupRetention.setLayout(layout);
      gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      gd.verticalAlignment = SWT.FILL;
      groupRetention.setLayoutData(gd);

      SelectionListener storageButtons = new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            retentionPolicySelector.setEnabled(storagePolicy.getSelection());
            retentionTime.setEnabled(storageFixed.getSelection());
            if (storageFixed.getSelection())
               retentionTime.setFocus();

            retentionTimeComposite.setVisible(storageFixed.getSelection());
            editor.setRetentionType(getRetentionType());
         }
      };

      storagePolicy = new Button(groupRetention, SWT.RADIO);
      storagePolicy.setText(i18n.tr("Policy"));
      storagePolicy.setSelection(dco.getRetentionType() == DataCollectionObject.RETENTION_POLICY);
      storagePolicy.addSelectionListener(storageButtons);

      retentionPolicySelector = new Combo(groupRetention, SWT.READ_ONLY | SWT.DROP_DOWN);
      retentionPolicies = session.getCachedRetentionPolicies();
      if (session.findRetentionPolicyById(dco.getRetentionPolicyId()) == null)
      {
         RetentionPolicy unknown = new RetentionPolicy("[" + dco.getRetentionPolicyId() + "]", 0, 0, 0);
         unknown.setId(dco.getRetentionPolicyId());
         retentionPolicies.add(unknown);
      }
      for(RetentionPolicy p : retentionPolicies)
      {
         retentionPolicySelector.add((p.getRetentionTime() > 0) ? String.format(i18n.tr("%s (%d days)"), p.getName(), p.getRetentionTime()) : p.getName());
         if (p.getId() == dco.getRetentionPolicyId())
            retentionPolicySelector.select(retentionPolicySelector.getItemCount() - 1);
      }
      retentionPolicySelector.setEnabled(dco.getRetentionType() == DataCollectionObject.RETENTION_POLICY);
      retentionPolicySelector.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            editor.setRetentionPolicyId(getSelectedRetentionPolicyId());
         }
      });
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalIndent = SUB_ELEMENT_INDENT;
      retentionPolicySelector.setLayoutData(gd);

      storageFixed = new Button(groupRetention, SWT.RADIO);
      storageFixed.setText("Custom");
      storageFixed.setSelection(dco.getRetentionType() == DataCollectionObject.RETENTION_CUSTOM);
      storageFixed.addSelectionListener(storageButtons);

      retentionTimeComposite = new Composite(groupRetention, SWT.NONE);
      layout = new GridLayout();
      layout.marginHeight = 0;
      layout.marginWidth = 0;
      layout.horizontalSpacing = WidgetHelper.INNER_SPACING;
      layout.numColumns = 2;
      retentionTimeComposite.setLayout(layout);
      retentionTime = new Text(retentionTimeComposite, SWT.BORDER);
      retentionTime.setText(dco.getRetentionTime() != null ? dco.getRetentionTime() : "");
      retentionTime.setEnabled(dco.getRetentionType() == DataCollectionObject.RETENTION_CUSTOM);
      retentionTime.addModifyListener((e) -> editor.setRetentionTime(retentionTime.getText()));
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      retentionTime.setLayoutData(gd);
      Label label = new Label(retentionTimeComposite, SWT.NONE);
      label.setText("days");
      gd = new GridData(SWT.LEFT, SWT.CENTER, false, false);
      gd.horizontalIndent = WidgetHelper.OUTER_SPACING;
      label.setLayoutData(gd);

      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalIndent = SUB_ELEMENT_INDENT;
      retentionTimeComposite.setLayoutData(gd);

      storageNoStorage = new Button(groupRetention, SWT.RADIO);
      storageNoStorage.setText(i18n.tr("Do not save to the database"));
      storageNoStorage.setSelection(dco.getRetentionType() == DataCollectionObject.RETENTION_NONE);
      storageNoStorage.addSelectionListener(storageButtons);

      retentionTimeComposite.setVisible(storageFixed.getSelection());

      if (dco instanceof DataCollectionItem)
      {
         DataCollectionItem dci = (DataCollectionItem)dco;

         Composite sampleSaveComposite = new Composite(groupRetention, SWT.NONE);
         layout = new GridLayout();
         layout.marginHeight = 0;
         layout.marginWidth = WidgetHelper.OUTER_SPACING;
         layout.horizontalSpacing = WidgetHelper.OUTER_SPACING;
         layout.numColumns = 3;
         sampleSaveComposite.setLayout(layout);

         Label sampleSaveLabel = new Label(sampleSaveComposite, SWT.NONE);
         sampleSaveLabel.setText(i18n.tr("Save every"));

         sampleSaveInterval = new Spinner(sampleSaveComposite, SWT.BORDER);
         sampleSaveInterval.setMinimum(1);
         sampleSaveInterval.setMaximum(10000);
         sampleSaveInterval.setSelection(dci.getSampleSaveInterval());
         sampleSaveInterval.addModifyListener((e) -> editor.setSampleSaveInterval(sampleSaveInterval.getSelection()));

         Label sampleSaveLabel2 = new Label(sampleSaveComposite, SWT.NONE);
         sampleSaveLabel2.setText("sample");

         gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
         gd.horizontalSpan = 2;
         gd.verticalIndent = SUB_ELEMENT_INDENT;
         sampleSaveComposite.setLayoutData(gd);

         checkSaveOnlyChangedValues = new Button(groupRetention, SWT.CHECK);
         checkSaveOnlyChangedValues.setText(i18n.tr("Save only &changed values"));
         checkSaveOnlyChangedValues.setSelection(dci.isStoreChangesOnly());
         checkSaveOnlyChangedValues.addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               editor.setStoreChangesOnly(checkSaveOnlyChangedValues.getSelection());
            }
         });
         gd = new GridData();
         gd.horizontalSpan = 2;
         checkSaveOnlyChangedValues.setLayoutData(gd);
      }

      if (dco.getTemplateId() != 0)
      {
         checkTemplateOverride = new Button(dialogArea, SWT.CHECK);
         checkTemplateOverride.setText((dco.getTemplateId() == dco.getNodeId()) ?
               i18n.tr("Override instance discovery settings (protect local changes from being overwritten)") :
               i18n.tr("Override template settings (protect local changes from being overwritten)"));
         checkTemplateOverride.setSelection(dco.isTemplateOverride());
         gd = new GridData();
         gd.horizontalAlignment = SWT.FILL;
         gd.grabExcessHorizontalSpace = true;
         checkTemplateOverride.setLayoutData(gd);
      }

      onOriginChange();
      return dialogArea;
   }

	/**
	 * Handler for changing item origin
	 */
	private void onOriginChange()
	{
      DataOrigin dataOrigin = DataOrigin.getByValue(origin.getSelectionIndex());
      boolean pollable = (dataOrigin != DataOrigin.PUSH) && (dataOrigin != DataOrigin.OTLP) && (dataOrigin != DataOrigin.COMPUTED);
		sourceNode.setEnabled(pollable);

      boolean enableSchedule = pollable;
		scheduleDefault.setEnabled(enableSchedule);
      scheduleFixed.setEnabled(enableSchedule);
      scheduleAdvanced.setEnabled(enableSchedule);
      pollingInterval.setEnabled(enableSchedule);
      scheduleLink.setEnabled(enableSchedule);

      metricSelector.setSelectioEnabled(
		      (dataOrigin == DataOrigin.AGENT) || 
		      (dataOrigin == DataOrigin.SNMP) || 
		      (dataOrigin == DataOrigin.INTERNAL) || 
		      (dataOrigin == DataOrigin.WINPERF) || 
		      (dataOrigin == DataOrigin.WEB_SERVICE) || 
            (dataOrigin == DataOrigin.DEVICE_DRIVER) || 
		      (dataOrigin == DataOrigin.SCRIPT) ||
            (dataOrigin == DataOrigin.OTLP) ||
            (dataOrigin == DataOrigin.TRAFFIC_OBSERVER) ||
            (dataOrigin == DataOrigin.BACNET) ||
		      (dataOrigin == DataOrigin.SMCLP));

      editor.setOrigin(dataOrigin);
	}

   /**
    * Apply changes
    * 
    * @param isApply true if update operation caused by "Apply" button
    */
   @Override
   protected boolean applyChanges(final boolean isApply)
   {
      dco.setOrigin(DataOrigin.getByValue(origin.getSelectionIndex()));
      dco.setName(metricSelector.getMetricName().trim());
		dco.setDescription(description.getText().trim());
      dco.setSourceNode(sourceNode.getObjectId());
      dco.setPollingScheduleType(getScheduleType());
      dco.setPollingInterval(scheduleFixed.getSelection() ? pollingInterval.getText() : null);
      dco.setRetentionType(getRetentionType());
      dco.setRetentionTime(storageFixed.getSelection() ? retentionTime.getText() : null);
      dco.setRetentionPolicyId(storagePolicy.getSelection() ? getSelectedRetentionPolicyId() : RetentionPolicy.DEFAULT_POLICY_ID);
      if (checkTemplateOverride != null)
         dco.setTemplateOverride(checkTemplateOverride.getSelection());

      if (dco instanceof DataCollectionItem)
      {
         DataCollectionItem dci = (DataCollectionItem)dco;
         dci.setDataType(getDataTypeByPosition(dataType.getSelectionIndex()));
         dci.setUnitName(dataUnit.getText());
         dci.setMultiplierSelection(useMultipliers.getSelectionIndex());
         dci.setStoreChangesOnly(checkSaveOnlyChangedValues.getSelection());
         dci.setSampleSaveInterval(sampleSaveInterval.getSelection());
         if (mappingTableList != null)
         {
            int index = mappingTableSelector.getSelectionIndex();
            dci.setMappingTableId((index > 0) ? mappingTableList.get(index - 1).getId() : 0);
         }
      }

		editor.modify();
		return true;
	}

	/**
	 * Get selected schedule type
	 * 
	 * @return int representation of schedule type
	 */
	private int getScheduleType()
	{
	   int type = 0;
	   if (scheduleFixed.getSelection())
	   {
	      type = 1;
	   }
	   else if (scheduleAdvanced.getSelection())
	   {
         type = 2;	      
	   }
	   return type;
	}

   /**
    * Get selected retention type
    * 
    * @return int representation of retention type
    */
   private int getRetentionType()
   {
      int type = 0;
      if (storageFixed.getSelection())
      {
         type = 1;
      }
      else if (storageNoStorage.getSelection())
      {
         type = 2;         
      }
      return type;
   }

   /**
    * Get ID of retention policy selected in policy selector.
    *
    * @return ID of selected retention policy
    */
   private int getSelectedRetentionPolicyId()
   {
      int index = retentionPolicySelector.getSelectionIndex();
      return (index >= 0) ? retentionPolicies.get(index).getId() : RetentionPolicy.DEFAULT_POLICY_ID;
   }

   /**
    * @see org.eclipse.jface.preference.PreferencePage#performDefaults()
    */
	@Override
	protected void performDefaults()
	{
		super.performDefaults();
		
		scheduleDefault.setSelection(true);
		scheduleFixed.setSelection(false);
		scheduleAdvanced.setSelection(false);
		pollingInterval.setText(Integer.toString(session.getDefaultDciPollingInterval()));
      storagePolicy.setSelection(true);
      storageFixed.setSelection(false);
      storageNoStorage.setSelection(false);
      editor.setRetentionType(DataCollectionObject.RETENTION_POLICY);
      for(int i = 0; i < retentionPolicies.size(); i++)
      {
         if (retentionPolicies.get(i).isDefault())
         {
            retentionPolicySelector.select(i);
            break;
         }
      }
      retentionPolicySelector.setEnabled(true);
      editor.setRetentionPolicyId(RetentionPolicy.DEFAULT_POLICY_ID);
      retentionTime.setText("");
      retentionTime.setEnabled(false);
      retentionTimeComposite.setVisible(false);
      if (dco instanceof DataCollectionItem)
      {
         dataUnit.setText("");
         useMultipliers.select(0);
         if (mappingTableSelector != null)
            mappingTableSelector.select(0);
      }
	}

   /**
    * Asynchronously load the list of mapping tables from the server and populate the selector. Pre-selects the table that
    * matches {@code currentId}; falls back to the no-mapping entry when the current selection no longer exists.
    */
   private void loadMappingTables(final long currentId)
   {
      new Job(i18n.tr("Loading mapping tables"), null) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<MappingTableDescriptor> tables = session.listMappingTables();
            Collections.sort(tables, new Comparator<MappingTableDescriptor>() {
               @Override
               public int compare(MappingTableDescriptor a, MappingTableDescriptor b)
               {
                  return a.getName().compareToIgnoreCase(b.getName());
               }
            });
            runInUIThread(() -> {
               if (mappingTableSelector.isDisposed())
                  return;
               mappingTableList = new ArrayList<MappingTableDescriptor>(tables);
               int selection = 0;
               for(int i = 0; i < tables.size(); i++)
               {
                  MappingTableDescriptor t = tables.get(i);
                  mappingTableSelector.add(t.getName());
                  if (t.getId() == currentId)
                     selection = i + 1;
               }
               mappingTableSelector.select(selection);
               mappingTableSelector.setEnabled(true);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load mapping tables");
         }
      }.start();
   }

	/**
	 * Get selector position for given data type
	 * 
	 * @param type data type
	 * @return corresponding selector's position
	 */
	private static int getDataTypePosition(DataType type)
	{
	   switch(type)
	   {
	      case COUNTER32:
	         return 2;
	      case COUNTER64:
	         return 5;
	      case FLOAT:
	         return 6;
	      case INT32:
	         return 0;
	      case INT64:
	         return 3;
	      case STRING:
	         return 7;
	      case UINT32:
	         return 1;
	      case UINT64:
	         return 4;
         default:
            return 0;  // fallback to int32
	   }
	}

   /**
    * Data type positions in selector
    */
   private static final DataType[] TYPES = { 
      DataType.INT32, DataType.UINT32, DataType.COUNTER32, DataType.INT64,
      DataType.UINT64, DataType.COUNTER64, DataType.FLOAT, DataType.STRING
   };

	/**
	 * Get data type by selector position
	 *  
	 * @param position selector position
	 * @return corresponding data type
	 */
	private static DataType getDataTypeByPosition(int position)
	{
      return TYPES[position];
	}

   /**
    * DCI metric selector class
    */
   private class MetricSelector extends AbstractSelector
   {
      /**
       * Constructor
       * 
       * @param parent parent composite
       * @param style SWT style
       * @param options selector style
       */
      public MetricSelector(Composite parent)
      {
         super(parent, SWT.NONE, new SelectorConfigurator().setEditableText(true));
         getTextControl().addModifyListener((e) -> editor.setMetricName(getText()));
      }

      /**
       * @see org.netxms.ui.eclipse.widgets.AbstractSelector#selectionButtonHandler()
       */
      @Override
      protected void selectionButtonHandler()
      {
         Dialog dlg = null;
         DataOrigin dataOrigin = DataOrigin.getByValue(origin.getSelectionIndex());
         boolean isTable = dco instanceof DataCollectionTable;
         switch(dataOrigin)
         {
            case INTERNAL:
               if (sourceNode.getObjectId() != 0)
                  dlg = new SelectInternalParamDlg(getShell(), sourceNode.getObjectId(), isTable);
               else
                  dlg = new SelectInternalParamDlg(getShell(), dco.getNodeId(), isTable);
               break;
            case AGENT:
            case DEVICE_DRIVER:
               if (sourceNode.getObjectId() != 0)
                  dlg = new SelectAgentParamDlg(getShell(), sourceNode.getObjectId(), dataOrigin, isTable);
               else
                  dlg = new SelectAgentParamDlg(getShell(), dco.getNodeId(), dataOrigin, isTable);
               break;
            case SNMP:
               SnmpObjectId oid;
               try
               {
                  oid = SnmpObjectId.parseSnmpObjectId(metricSelector.getText());
               }
               catch(SnmpObjectIdFormatException e)
               {
                  oid = null;
               }
               if (sourceNode.getObjectId() != 0)
                  dlg = new SelectSnmpParamDlg(getShell(), oid, sourceNode.getObjectId(), dco.getSnmpAgentName());
               else
                  dlg = new SelectSnmpParamDlg(getShell(), oid, dco.getNodeId(), dco.getSnmpAgentName());
               break;
            case WINPERF:
               if (!isTable)
                  if (sourceNode.getObjectId() != 0)
                     dlg = new WinPerfCounterSelectionDialog(getShell(), sourceNode.getObjectId());
                  else
                     dlg = new WinPerfCounterSelectionDialog(getShell(), dco.getNodeId());
               break;
            case SCRIPT:
               dlg = new SelectParameterScriptDialog(getShell());
               break;
            case WEB_SERVICE:
               if (!isTable)
                  dlg = new SelectWebServiceDlg(getShell(), false);
               break;
            case SMCLP:
               if (!isTable)
                  if (sourceNode.getObjectId() != 0)
                     dlg = new SelectSmclpDlg(getShell(), sourceNode.getObjectId());
                  else
                     dlg = new SelectSmclpDlg(getShell(), dco.getNodeId());
               break;
            case OTLP:
               if (!isTable)
                  dlg = new SelectOtlpMetricDlg(getShell(), (sourceNode.getObjectId() != 0) ? sourceNode.getObjectId() : dco.getNodeId());
               break;
            case BACNET:
               if (!isTable)
                  dlg = new SelectBACnetObjectDlg(getShell(), (sourceNode.getObjectId() != 0) ? sourceNode.getObjectId() : dco.getNodeId());
               break;
            case TRAFFIC_OBSERVER:
               dlg = new SelectTrafficMetricDlg(getShell(), (sourceNode.getObjectId() != 0) ? sourceNode.getObjectId() : dco.getNodeId(), isTable);
               break;
            default:
               dlg = null;
               break;
         }

         if ((dlg != null) && (dlg.open() == Window.OK))
         {
            IParameterSelectionDialog pd = (IParameterSelectionDialog)dlg;
            description.setText(pd.getParameterDescription());
            setText(pd.getParameterName());
            if (dco instanceof DataCollectionItem)
            {
               dataType.select(getDataTypePosition(pd.getParameterDataType()));
            }
            editor.setMetricName(pd.getParameterName());
            editor.fireOnSelectItemListeners(DataOrigin.getByValue(origin.getSelectionIndex()), pd.getParameterName(), pd.getParameterDescription(), pd.getParameterDataType());
         }
      }

      /**
       * Set selected DCI name 
       * 
       * @param name DCI name
       */
      public void setMetricName(String name)
      {
         setText(name);
      }
   
      /**
       * Get selected DCI name
       * 
       * @return dCI name
       */
      public String getMetricName()
      {
         return getText();      
      }   
   }
}
