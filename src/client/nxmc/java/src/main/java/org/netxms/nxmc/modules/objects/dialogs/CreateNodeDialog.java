/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Victor Kirhenshtein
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
package org.netxms.nxmc.modules.objects.dialogs;

import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Map.Entry;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.ModifyEvent;
import org.eclipse.swt.events.ModifyListener;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Group;
import org.eclipse.swt.widgets.Shell;
import org.eclipse.swt.widgets.Spinner;
import org.eclipse.swt.widgets.TabFolder;
import org.eclipse.swt.widgets.TabItem;
import org.netxms.client.NXCObjectCreationData;
import org.netxms.client.NXCSession;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Node;
import org.netxms.client.objects.Zone;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.base.widgets.PasswordInputField;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.widgets.ObjectSelector;
import org.netxms.nxmc.modules.objects.widgets.ZoneSelector;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for creating new node
 */
public class CreateNodeDialog extends Dialog
{
   private static final String NO_ADDRESS = "0.0.0.0";

   private final I18n i18n = LocalizationHelper.getI18n(CreateNodeDialog.class);

   private NXCSession session;
   private TabFolder tabFolder;
   private LabeledText hostNameField;
   private Button checkNodeWithoutIP;
   private LabeledText objectNameField;
   private LabeledText objectAliasField;
   private ZoneSelector zoneSelector;
   private Spinner agentPortField;
   private Spinner snmpPortField;
   private Spinner sshPortField;
   private Spinner etherNetIpPortField;
   private Spinner modbusTcpPortField;
   private Spinner modbusUnitIdField;
   private Spinner bacnetPortField;
   private PasswordInputField agentSecretField;
   private LabeledText sshLoginField;
   private PasswordInputField sshPasswordField;
   private Map<Button, Integer> creationFlagButtons = new LinkedHashMap<>();
   private Button checkAsZoneProxy;
   private Button checkDisableAgent;
   private ObjectSelector agentProxySelector;
   private ObjectSelector snmpProxySelector;
   private ObjectSelector etherNetIpProxySelector;
   private ObjectSelector modbusProxySelector;
   private ObjectSelector bacnetProxySelector;
   private ObjectSelector icmpProxySelector;
   private ObjectSelector sshProxySelector;
   private ObjectSelector mqttProxySelector;
   private ObjectSelector webServiceProxySelector;
   private Button checkCreateAnother;

   private NXCObjectCreationData creationData;
   private boolean showAgain = false;
   private boolean enableShowAgainFlag = true;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param parentId ID of parent object for new node
    * @param prev previous instance of this dialog to take communication settings from (can be null)
    */
   public CreateNodeDialog(Shell parentShell, long parentId, CreateNodeDialog prev)
   {
      super(parentShell);
      session = Registry.getSession();
      creationData = new NXCObjectCreationData(AbstractObject.OBJECT_NODE, "", parentId);
      creationData.setPrimaryName("");
      if (prev != null)
      {
         copySettings(prev.creationData, creationData);
         showAgain = prev.showAgain;
      }
   }

   /**
    * Copy settings that are not specific for single node (everything except name, alias, and address).
    *
    * @param source source creation data
    * @param destination destination creation data
    */
   private static void copySettings(NXCObjectCreationData source, NXCObjectCreationData destination)
   {
      destination.setCreationFlags(source.getCreationFlags());
      destination.setZoneUIN(source.getZoneUIN());
      destination.setAgentPort(source.getAgentPort());
      destination.setAgentSecret(source.getAgentSecret());
      destination.setSnmpPort(source.getSnmpPort());
      destination.setSshPort(source.getSshPort());
      destination.setSshLogin(source.getSshLogin());
      destination.setSshPassword(source.getSshPassword());
      destination.setEtherNetIpPort(source.getEtherNetIpPort());
      destination.setModbusTcpPort(source.getModbusTcpPort());
      destination.setModbusUnitId(source.getModbusUnitId());
      destination.setBACnetPort(source.getBACnetPort());
      destination.setAgentProxyId(source.getAgentProxyId());
      destination.setSnmpProxyId(source.getSnmpProxyId());
      destination.setEtherNetIpProxyId(source.getEtherNetIpProxyId());
      destination.setModbusProxyId(source.getModbusProxyId());
      destination.setBACnetProxyId(source.getBACnetProxyId());
      destination.setIcmpProxyId(source.getIcmpProxyId());
      destination.setSshProxyId(source.getSshProxyId());
      destination.setMqttProxyId(source.getMqttProxyId());
      destination.setWebServiceProxyId(source.getWebServiceProxyId());
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Create Node Object"));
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

      tabFolder = new TabFolder(dialogArea, SWT.NONE);
      tabFolder.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      createGeneralTab();
      createProtocolsTab();
      createProxiesTab();

      // Agent communication cannot be disabled on zone proxy; these options are on different tabs
      if (checkAsZoneProxy != null)
      {
         checkAsZoneProxy.addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               updateDisableAgentOption();
            }
         });
         updateDisableAgentOption();
      }

      if (enableShowAgainFlag)
      {
         checkCreateAnother = new Button(dialogArea, SWT.CHECK);
         checkCreateAnother.setText(i18n.tr("Show this dialog again to &create another node"));
         checkCreateAnother.setSelection(showAgain);
         checkCreateAnother.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      }

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createContents(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createContents(Composite parent)
   {
      Control contents = super.createContents(parent);
      (checkNodeWithoutIP.getSelection() ? objectNameField : hostNameField).getTextControl().setFocus();
      return contents;
   }

   /**
    * Create "General" tab.
    */
   private void createGeneralTab()
   {
      Composite tab = createTab(i18n.tr("General"), 1);

      hostNameField = new LabeledText(tab, SWT.NONE);
      hostNameField.setLabel(i18n.tr("Primary host name or IP address"));
      hostNameField.getTextControl().setTextLimit(255);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 600;
      hostNameField.setLayoutData(gd);

      checkNodeWithoutIP = new Button(tab, SWT.CHECK);
      checkNodeWithoutIP.setText(i18n.tr("Node without IP address"));
      checkNodeWithoutIP.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      objectNameField = new LabeledText(tab, SWT.NONE);
      objectNameField.setLabel(i18n.tr("Name"));
      objectNameField.getTextControl().setTextLimit(255);
      objectNameField.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      objectNameField.setText(creationData.getName());

      // Address is used as object name if name is not entered
      hostNameField.getTextControl().addModifyListener(new ModifyListener() {
         @Override
         public void modifyText(ModifyEvent e)
         {
            objectNameField.getTextControl().setMessage(hostNameField.getText().trim());
         }
      });

      checkNodeWithoutIP.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            if (checkNodeWithoutIP.getSelection())
               hostNameField.setText("");
            hostNameField.getTextControl().setEnabled(!checkNodeWithoutIP.getSelection());
         }
      });

      if (NO_ADDRESS.equals(creationData.getPrimaryName()))
      {
         checkNodeWithoutIP.setSelection(true);
         hostNameField.getTextControl().setEnabled(false);
      }
      else
      {
         hostNameField.setText(creationData.getPrimaryName());
      }

      objectAliasField = new LabeledText(tab, SWT.NONE);
      objectAliasField.setLabel(i18n.tr("Alias"));
      objectAliasField.getTextControl().setTextLimit(255);
      objectAliasField.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      if (session.isZoningEnabled())
      {
         zoneSelector = new ZoneSelector(tab, SWT.NONE, false);
         zoneSelector.setLabel(i18n.tr("Zone"));
         Zone zone = session.findZone(creationData.getZoneUIN());
         zoneSelector.setZoneUIN((zone != null) ? zone.getUIN() : -1);
         zoneSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      }

      Group optionsGroup = createOptionsGroup(tab, 1);
      addOption(optionsGroup, i18n.tr("Communication through external &gateway"), NXCObjectCreationData.CF_EXTERNAL_GATEWAY);
      addOption(optionsGroup, i18n.tr("Create as &unmanaged object"), NXCObjectCreationData.CF_CREATE_UNMANAGED);
      addOption(optionsGroup, i18n.tr("Enter &maintenance mode immediately"), NXCObjectCreationData.CF_ENTER_MAINTENANCE);
      if (session.isZoningEnabled())
         checkAsZoneProxy = addOption(optionsGroup, i18n.tr("Create as zone proxy for selected zone"), NXCObjectCreationData.CF_AS_ZONE_PROXY);
   }

   /**
    * Create "Protocols" tab.
    */
   private void createProtocolsTab()
   {
      Composite tab = createTab(i18n.tr("Protocols"), 3);

      agentPortField = createSpinner(tab, i18n.tr("NetXMS agent port"), 1, 65535, creationData.getAgentPort());
      snmpPortField = createSpinner(tab, i18n.tr("SNMP agent port"), 1, 65535, creationData.getSnmpPort());
      sshPortField = createSpinner(tab, i18n.tr("SSH port"), 1, 65535, creationData.getSshPort());
      etherNetIpPortField = createSpinner(tab, i18n.tr("EtherNet/IP port"), 1, 65535, creationData.getEtherNetIpPort());
      modbusTcpPortField = createSpinner(tab, i18n.tr("Modbus TCP port"), 1, 65535, creationData.getModbusTcpPort());
      modbusUnitIdField = createSpinner(tab, i18n.tr("Modbus unit ID"), 0, 255, creationData.getModbusUnitId());
      bacnetPortField = createSpinner(tab, i18n.tr("BACnet port"), 1, 65535, creationData.getBACnetPort());

      agentSecretField = new PasswordInputField(tab, SWT.NONE);
      agentSecretField.setLabel(i18n.tr("Agent shared secret"));
      agentSecretField.setText(creationData.getAgentSecret());
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      agentSecretField.setLayoutData(gd);

      sshLoginField = new LabeledText(tab, SWT.NONE);
      sshLoginField.setLabel(i18n.tr("SSH login"));
      sshLoginField.setText(creationData.getSshLogin());
      sshLoginField.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      sshPasswordField = new PasswordInputField(tab, SWT.NONE);
      sshPasswordField.setLabel(i18n.tr("SSH password"));
      sshPasswordField.setText(creationData.getSshPassword());
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      sshPasswordField.setLayoutData(gd);

      // Keep same order as on object's "Polling" property page
      Group optionsGroup = createOptionsGroup(tab, 3);
      checkDisableAgent = addOption(optionsGroup, i18n.tr("Disable usage of NetXMS &agent for all polls"), NXCObjectCreationData.CF_DISABLE_NXCP);
      addOption(optionsGroup, i18n.tr("Disable usage of &SNMP for all polls"), NXCObjectCreationData.CF_DISABLE_SNMP);
      addOption(optionsGroup, i18n.tr("Disable usage of &ICMP ping for all polls"), NXCObjectCreationData.CF_DISABLE_ICMP);
      addOption(optionsGroup, i18n.tr("Disable usage of SSH for all polls"), NXCObjectCreationData.CF_DISABLE_SSH);
      addOption(optionsGroup, i18n.tr("Disable usage of &EtherNet/IP for all polls"), NXCObjectCreationData.CF_DISABLE_ETHERNET_IP);
      addOption(optionsGroup, i18n.tr("Disable usage of &Modbus TCP for all polls"), NXCObjectCreationData.CF_DISABLE_MODBUS_TCP);
      addOption(optionsGroup, i18n.tr("Disable usage of &BACnet for all polls"), NXCObjectCreationData.CF_DISABLE_BACNET);
      addOption(optionsGroup, i18n.tr("&Prevent automatic SNMP configuration changes"), NXCObjectCreationData.CF_SNMP_SETTINGS_LOCKED);
   }

   /**
    * Create "Proxies" tab.
    */
   private void createProxiesTab()
   {
      Composite tab = createTab(i18n.tr("Proxies"), 2);
      agentProxySelector = createProxySelector(tab, i18n.tr("Proxy for NetXMS agents"), creationData.getAgentProxyId(), false);
      snmpProxySelector = createProxySelector(tab, i18n.tr("Proxy for SNMP"), creationData.getSnmpProxyId(), false);
      etherNetIpProxySelector = createProxySelector(tab, i18n.tr("Proxy for EtherNet/IP"), creationData.getEtherNetIpProxyId(), false);
      modbusProxySelector = createProxySelector(tab, i18n.tr("Proxy for Modbus"), creationData.getModbusProxyId(), false);
      bacnetProxySelector = createProxySelector(tab, i18n.tr("Proxy for BACnet"), creationData.getBACnetProxyId(), false);
      icmpProxySelector = createProxySelector(tab, i18n.tr("Proxy for ICMP"), creationData.getIcmpProxyId(), false);
      sshProxySelector = createProxySelector(tab, i18n.tr("Proxy for SSH"), creationData.getSshProxyId(), true);
      mqttProxySelector = createProxySelector(tab, i18n.tr("Proxy for MQTT"), creationData.getMqttProxyId(), true);
      webServiceProxySelector = createProxySelector(tab, i18n.tr("Proxy for web services"), creationData.getWebServiceProxyId(), true);
   }

   /**
    * Create tab.
    *
    * @param name tab name
    * @param numColumns number of columns in tab's layout
    * @return composite for tab's content
    */
   private Composite createTab(String name, int numColumns)
   {
      Composite content = new Composite(tabFolder, SWT.NONE);
      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.horizontalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      layout.numColumns = numColumns;
      layout.makeColumnsEqualWidth = true;
      content.setLayout(layout);

      TabItem tabItem = new TabItem(tabFolder, SWT.NONE);
      tabItem.setText(name);
      tabItem.setControl(content);
      return content;
   }

   /**
    * Create group for option check boxes.
    *
    * @param parent parent composite
    * @param horizontalSpan number of columns to occupy in parent's layout
    * @return group control
    */
   private Group createOptionsGroup(Composite parent, int horizontalSpan)
   {
      Group group = new Group(parent, SWT.NONE);
      group.setText(i18n.tr("Options"));
      GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.horizontalSpan = horizontalSpan;
      group.setLayoutData(gd);
      GridLayout layout = new GridLayout();
      layout.numColumns = 2;
      layout.makeColumnsEqualWidth = true;
      group.setLayout(layout);
      return group;
   }

   /**
    * Add check box for node creation flag.
    *
    * @param parent parent composite
    * @param text check box text
    * @param flag node creation flag
    * @return check box control
    */
   private Button addOption(Composite parent, String text, int flag)
   {
      Button button = new Button(parent, SWT.CHECK);
      button.setText(text);
      button.setSelection((creationData.getCreationFlags() & flag) != 0);
      creationFlagButtons.put(button, flag);
      return button;
   }

   /**
    * Create labeled spinner.
    *
    * @param parent parent composite
    * @param label label
    * @param minValue minimum value
    * @param maxValue maximum value
    * @param value initial value
    * @return spinner control
    */
   private static Spinner createSpinner(Composite parent, String label, int minValue, int maxValue, int value)
   {
      Spinner spinner = WidgetHelper.createLabeledSpinner(parent, SWT.BORDER, label, minValue, maxValue, WidgetHelper.DEFAULT_LAYOUT_DATA);
      spinner.setSelection(value);
      return spinner;
   }

   /**
    * Create proxy node selector.
    *
    * @param parent parent composite
    * @param label label
    * @param objectId ID of selected proxy node
    * @param hasDefault true if default proxy will be used when proxy is not selected
    * @return object selector
    */
   private ObjectSelector createProxySelector(Composite parent, String label, long objectId, boolean hasDefault)
   {
      ObjectSelector selector = new ObjectSelector(parent, SWT.NONE, true);
      selector.setLabel(label);
      if (hasDefault)
         selector.setEmptySelectionName(i18n.tr("<default>"));
      selector.setObjectClass(Node.class);
      selector.setObjectId(objectId);
      selector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      return selector;
   }

   /**
    * Update state of "disable agent" option according to state of "create as zone proxy" option.
    */
   private void updateDisableAgentOption()
   {
      boolean zoneProxy = checkAsZoneProxy.getSelection();
      if (zoneProxy)
         checkDisableAgent.setSelection(false);
      checkDisableAgent.setEnabled(!zoneProxy);
   }

   /**
    * Show warning about invalid value in input field on "General" tab.
    *
    * @param field input field
    * @param message warning message
    */
   private void showInputWarning(LabeledText field, String message)
   {
      tabFolder.setSelection(0);
      MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), message);
      field.getTextControl().setFocus();
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String hostName = checkNodeWithoutIP.getSelection() ? NO_ADDRESS : hostNameField.getText().trim();
      if (hostName.isEmpty())
      {
         showInputWarning(hostNameField, i18n.tr("Please enter primary host name or IP address, or select option \"Node without IP address\""));
         return;
      }
      if (!hostName.matches("^(([A-Za-z0-9_-]+\\.)*[A-Za-z0-9_-]+|[A-Fa-f0-9:]+)$")) //$NON-NLS-1$
      {
         showInputWarning(hostNameField,
               String.format(i18n.tr("String \"%s\" is not a valid host name or IP address. Please enter valid host name or IP address as primary host name"), hostName));
         return;
      }

      String objectName = objectNameField.getText().trim();
      if (objectName.isEmpty())
      {
         if (checkNodeWithoutIP.getSelection())
         {
            showInputWarning(objectNameField, i18n.tr("Object name cannot be empty"));
            return;
         }
         objectName = hostName;
      }

      creationData.setName(objectName);
      creationData.setPrimaryName(hostName);
      creationData.setObjectAlias(objectAliasField.getText().trim());

      int creationFlags = 0;
      for(Entry<Button, Integer> e : creationFlagButtons.entrySet())
      {
         if (e.getKey().getSelection())
            creationFlags |= e.getValue();
      }
      creationData.setCreationFlags(creationFlags);

      if (session.isZoningEnabled())
         creationData.setZoneUIN(zoneSelector.getZoneUIN());

      creationData.setAgentPort(agentPortField.getSelection());
      creationData.setSnmpPort(snmpPortField.getSelection());
      creationData.setSshPort(sshPortField.getSelection());
      creationData.setEtherNetIpPort(etherNetIpPortField.getSelection());
      creationData.setModbusTcpPort(modbusTcpPortField.getSelection());
      creationData.setModbusUnitId((short)modbusUnitIdField.getSelection());
      creationData.setBACnetPort(bacnetPortField.getSelection());

      creationData.setAgentSecret(agentSecretField.getText());
      creationData.setSshLogin(sshLoginField.getText().trim());
      creationData.setSshPassword(sshPasswordField.getText());

      creationData.setAgentProxyId(agentProxySelector.getObjectId());
      creationData.setSnmpProxyId(snmpProxySelector.getObjectId());
      creationData.setEtherNetIpProxyId(etherNetIpProxySelector.getObjectId());
      creationData.setModbusProxyId(modbusProxySelector.getObjectId());
      creationData.setBACnetProxyId(bacnetProxySelector.getObjectId());
      creationData.setIcmpProxyId(icmpProxySelector.getObjectId());
      creationData.setSshProxyId(sshProxySelector.getObjectId());
      creationData.setMqttProxyId(mqttProxySelector.getObjectId());
      creationData.setWebServiceProxyId(webServiceProxySelector.getObjectId());

      showAgain = enableShowAgainFlag && checkCreateAnother.getSelection();
      super.okPressed();
   }

   /**
    * Get data for node creation. Contains user input after dialog was closed with "OK".
    *
    * @return data for node creation
    */
   public NXCObjectCreationData getCreationData()
   {
      return creationData;
   }

   /**
    * Set initial object name. Should be called before opening dialog.
    *
    * @param objectName initial object name
    */
   public void setObjectName(String objectName)
   {
      creationData.setName(objectName);
   }

   /**
    * Set initial primary host name. Should be called before opening dialog.
    *
    * @param hostName initial primary host name or IP address
    */
   public void setHostName(String hostName)
   {
      creationData.setPrimaryName(hostName);
   }

   /**
    * Select option "node without IP address". Should be called before opening dialog.
    */
   public void selectNodeWithoutAddress()
   {
      creationData.setPrimaryName(NO_ADDRESS);
   }

   /**
    * Set default zone UIN before opening dialog
    *
    * @param zoneUIN zone UIN
    */
   public void setZoneUIN(int zoneUIN)
   {
      creationData.setZoneUIN(zoneUIN);
   }

   /**
    * @return the showAgain
    */
   public boolean isShowAgain()
   {
      return showAgain;
   }

   /**
    * @param enableShowAgainFlag the enableShowAgainFlag to set
    */
   public void setEnableShowAgainFlag(boolean enableShowAgainFlag)
   {
      this.enableShowAgainFlag = enableShowAgainFlag;
   }
}
