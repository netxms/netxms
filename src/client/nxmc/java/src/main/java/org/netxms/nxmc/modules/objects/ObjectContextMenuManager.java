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
package org.netxms.nxmc.modules.objects;

import java.io.File;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.ServiceLoader;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IContributionItem;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.jface.viewers.ColumnViewer;
import org.eclipse.jface.viewers.ISelectionProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.TreeViewer;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Menu;
import org.eclipse.swt.widgets.Shell;
import org.eclipse.swt.widgets.Table;
import org.eclipse.swt.widgets.TableItem;
import org.eclipse.swt.widgets.Tree;
import org.eclipse.swt.widgets.TreeItem;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.RCC;
import org.netxms.client.objects.AbstractNode;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Asset;
import org.netxms.client.objects.Chassis;
import org.netxms.client.objects.Circuit;
import org.netxms.client.objects.Cluster;
import org.netxms.client.objects.Container;
import org.netxms.client.objects.DashboardBase;
import org.netxms.client.objects.DashboardGroup;
import org.netxms.client.objects.DashboardRoot;
import org.netxms.client.objects.DataCollectionContainer;
import org.netxms.client.objects.DataCollectionTarget;
import org.netxms.client.objects.Facility;
import org.netxms.client.objects.Interface;
import org.netxms.client.objects.LoadingObject;
import org.netxms.client.objects.Node;
import org.netxms.client.objects.Rack;
import org.netxms.client.objects.ServiceRoot;
import org.netxms.client.objects.Subnet;
import org.netxms.client.objects.Template;
import org.netxms.client.objects.WirelessDomain;
import java.net.InetAddress;
import java.net.UnknownHostException;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.base.views.ViewPlacement;
import org.netxms.nxmc.base.widgets.MessageArea;
import org.netxms.nxmc.base.widgets.helpers.MenuContributionItem;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.agentmanagement.SendUserAgentNotificationAction;
import org.netxms.nxmc.modules.agentmanagement.dialogs.PackageSelectionDialog;
import org.netxms.nxmc.modules.agentmanagement.views.AgentConfigurationEditor;
import org.netxms.nxmc.modules.agentmanagement.views.AgentEffectiveConfigurationView;
import org.netxms.nxmc.modules.agentmanagement.views.AgentExplorer;
import org.netxms.nxmc.modules.assetmanagement.CreateAssetFromObjectAction;
import org.netxms.nxmc.modules.assetmanagement.LinkAssetToObjectAction;
import org.netxms.nxmc.modules.assetmanagement.LinkObjectToAssetAction;
import org.netxms.nxmc.modules.assetmanagement.UnlinkAssetFromObjectAction;
import org.netxms.nxmc.modules.assetmanagement.UnlinkObjectFromAssetAction;
import org.netxms.nxmc.modules.dashboards.AssignDashboardAction;
import org.netxms.nxmc.modules.dashboards.CloneAsDashboardAction;
import org.netxms.nxmc.modules.dashboards.CloneAsDashboardTemplateAction;
import org.netxms.nxmc.modules.dashboards.ExportDashboardAction;
import org.netxms.nxmc.modules.dashboards.ImportDashboardAction;
import org.netxms.nxmc.modules.filemanager.FileDownloadHelper;
import org.netxms.nxmc.modules.filemanager.UploadFileToAgent;
import org.netxms.nxmc.modules.filemanager.views.AgentLogViewer;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.actions.ComputeMissingKpiDaysAction;
import org.netxms.nxmc.modules.kpi.actions.RecomputeKpiDaysAction;
import org.netxms.nxmc.modules.kpi.actions.ResyncKpiDcisAction;
import org.netxms.nxmc.modules.networkmaps.views.IPTopologyMapView;
import org.netxms.nxmc.modules.networkmaps.views.InternalTopologyMapView;
import org.netxms.nxmc.modules.networkmaps.views.L2TopologyMapView;
import org.netxms.nxmc.modules.nxsl.views.ScriptExecutorView;
import org.netxms.nxmc.modules.objects.actions.ChangeInterfaceExpectedStateAction;
import org.netxms.nxmc.modules.objects.actions.ChangeMacAddressAction;
import org.netxms.nxmc.modules.objects.actions.ChangeZoneAction;
import org.netxms.nxmc.modules.objects.actions.ClearInterfacePeerInformation;
import org.netxms.nxmc.modules.objects.actions.CloneNetworkMap;
import org.netxms.nxmc.modules.objects.actions.CreateInterfaceDciAction;
import org.netxms.nxmc.modules.objects.actions.EnableObjectPublicAccess;
import org.netxms.nxmc.modules.objects.actions.ForcedPolicyDeploymentAction;
import org.netxms.nxmc.modules.objects.actions.IssueMobileDeviceTokenAction;
import org.netxms.nxmc.modules.objects.actions.ObjectAction;
import org.netxms.nxmc.modules.objects.actions.RevokeMobileDeviceTokenAction;
import org.netxms.nxmc.modules.objects.actions.SetInterfacePeerInformation;
import org.netxms.nxmc.modules.objects.dialogs.DecommissionNodeDialog;
import org.netxms.nxmc.modules.objects.dialogs.EffectiveRightsDialog;
import org.netxms.nxmc.modules.objects.dialogs.ObjectSelectionDialog;
import org.netxms.nxmc.modules.objects.dialogs.SshConnectDialog;
import org.netxms.nxmc.modules.objects.dialogs.RelatedObjectSelectionDialog;
import org.netxms.nxmc.modules.objects.dialogs.RelatedObjectSelectionDialog.RelationType;
import org.netxms.nxmc.modules.objects.dialogs.RelatedTemplateObjectSelectionDialog;
import org.netxms.nxmc.modules.objects.dialogs.StatusExplanationDialog;
import org.netxms.nxmc.modules.objects.dialogs.TemplateDeleteDialog;
import org.netxms.nxmc.modules.objects.views.L2PathView;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.modules.objects.views.RemoteControlView;
import org.netxms.nxmc.modules.objects.views.RouteView;
import org.netxms.nxmc.modules.objects.views.ScreenshotView;
import org.netxms.nxmc.modules.objects.views.SshTerminalView;
import org.netxms.nxmc.modules.datacollection.views.WebServiceQueryView;
import org.netxms.nxmc.modules.snmp.views.MibExplorer;
import org.netxms.nxmc.modules.tools.views.NetworkScanView;
import org.netxms.nxmc.modules.traffic.views.TrafficConversationMapView;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.services.ObjectActionDescriptor;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Helper class for building object context menu
 */
public class ObjectContextMenuManager extends MenuManager
{
   private final I18n i18n = LocalizationHelper.getI18n(ObjectContextMenuManager.class);

   private View view;
   private ISelectionProvider selectionProvider;
   private ColumnViewer objectViewer;
   private Action actionManage;
   private Action actionUnmanage;
   private Action actionRename;
   private Action actionDelete;
   private Action actionDecommission;
   private Action actionDeployPackage;
   private Action actionProperties;
   private Action actionShowEffectiveRights;
   private Action actionExplainStatus;
   private Action actionTakeScreenshot;
   private Action actionOpenRemoteControlView;
   private Action actionOpenSshTerminal;
   private Action actionEditAgentConfig;
   private Action actionShowEffectiveAgentConfig;
   private Action actionShowAgentLog;
   private Action actionDownloadAgentLog;
   private Action actionExecuteScript;
   private Action actionOpenMibExprorer;
   private Action actionOpenAgentExplorer;
   private Action actionOpenWebServiceQuery;
   private Action actionBind;
   private Action actionUnbind;
   private Action actionBindTo;
   private Action actionUnbindFrom;
   private Action actionAddToCircuit;
   private Action actionRemoveFromCircuit;
   private Action actionApplyTemplate;
   private Action actionRemoveTemplate;
   private Action actionApplyNodeTemplate;
   private Action actionRemoveObjectsTemplate;
   private Action actionAddClusterNode;
   private Action actionRemoveClusterNode;
   private Action actionScanSubnet;
   private Action actionAddWirelessController;
   private Action actionRemoveWirelessController;
   private Action actionRouteFrom;
   private Action actionRouteTo;
   private Action actionRouteFromMgmtNode;
   private Action actionL2RouteFrom;
   private Action actionL2RouteTo;
   private Action actionL2RouteFromMgmtNode;
   private Action actionLayer2Topology;
   private Action actionIPTopology;
   private Action actionInternalTopology;
   private Action actionTrafficConversations;
   private ObjectAction<?> actionCreateInterfaceDCI;
   private ObjectAction<?> actionForcePolicyInstall;
   private ObjectAction<?> actionLinkAssetToObject;
   private ObjectAction<?> actionUnlinkAssetFromObject;
   private ObjectAction<?> actionCreateAssetFromObject;
   private ObjectAction<?> actionLinkObjectToAsset;
   private ObjectAction<?> actionUnlinkObjectFromAsset;
   private ObjectAction<?> actionCloneAsDashboard;
   private ObjectAction<?> actionCloneAsDashboardTemplate;
   private ObjectAction<?> actionChangeZone;
   private ObjectAction<?> actionSendUserAgentNotification;
   private ObjectAction<?> actionExportDashboard;
   private ObjectAction<?> actionImportDashboard;
   private ObjectAction<?> actionAssignDashboard;
   private ObjectAction<?> actionCloneNetworkMap;
   private ObjectAction<?> actionPublicAccess;
   private ObjectAction<?> actionIssueMobileDeviceToken;
   private ObjectAction<?> actionRevokeMobileDeviceToken;
   private ObjectAction<?> actionChangeInterfaceExpectedState;
   private ObjectAction<?> actionChangeMacAddress;
   private ObjectAction<?> actionUploadFileToAgent;
   private ObjectAction<?> actionSetInterfacePeer;
   private ObjectAction<?> actionClearInterfacePeer;
   private ObjectAction<?> actionRecomputeKpiDays;
   private ObjectAction<?> actionComputeMissingKpiDays;
   private ObjectAction<?> actionResyncKpiDcis;
   private Action actionExpandAllChildren;
   private List<ObjectAction<?>> actionContributions = new ArrayList<>();

   /**
    * Create new object context menu manager.
    *
    * @param view owning view
    * @param selectionProvider selection provider
    */
   public ObjectContextMenuManager(View view, ISelectionProvider selectionProvider, ColumnViewer objectViewer)
   {
      this.view = view;
      this.selectionProvider = selectionProvider;
      this.objectViewer = objectViewer;
      setRemoveAllWhenShown(true);
      addMenuListener((m) -> fillContextMenu());
      createActions();
   }

   /**
    * Create object actions
    */
   private void createActions()
   {
      actionManage = new Action(i18n.tr("&Manage")) {
         @Override
         public void run()
         {
            changeObjectManagementState(true);
         }
      };

      actionUnmanage = new Action(i18n.tr("&Unmanage")) {
         @Override
         public void run()
         {
            changeObjectManagementState(false);
         }
      };

      actionDeployPackage = new Action(i18n.tr("D&eploy package...")) {
         @Override
         public void run()
         {
            deployPackage();
         }
      };

      if (objectViewer != null)
      {
         actionRename = new Action(i18n.tr("Rename")) {
            @Override
            public void run()
            {
               Object element = null;
               Control control = objectViewer.getControl();
               if (control instanceof Tree)
               {
                  TreeItem[] selection = ((Tree)control).getSelection();
                  if (selection.length != 1)
                     return;
                  element = selection[0].getData();
               }
               else if (control instanceof Table)
               {
                  TableItem[] selection = ((Table)control).getSelection();
                  if (selection.length != 1)
                     return;
                  element = selection[0].getData();
               }
               if (element != null)
               {
                  objectViewer.editElement(element, 0);
               }
            }
         };
         view.addKeyBinding("F2", actionRename);
      }

      if (objectViewer instanceof TreeViewer)
      {
         actionExpandAllChildren = new Action(i18n.tr("E&xpand all children")) {
            @Override
            public void run()
            {
               TreeViewer treeViewer = (TreeViewer)objectViewer;
               IStructuredSelection selection = (IStructuredSelection)selectionProvider.getSelection();
               for(Object element : selection.toList())
                  expandNonNodeSubtree(treeViewer, element);
            }
         };
      }

      actionDelete = new Action(i18n.tr("&Delete"), SharedIcons.DELETE_OBJECT) {
         @Override
         public void run()
         {
            deleteObject();
         }
      };

      actionDecommission = new Action(i18n.tr("Decom&mission...")) {
         @Override
         public void run()
         {
            decommissionNode();
         }
      };

      actionProperties = new Action(i18n.tr("&Properties..."), SharedIcons.PROPERTIES) {
         @Override
         public void run()
         {
            ObjectPropertiesManager.openObjectPropertiesDialog(getObjectFromSelection(), getShell(), view);
         }
      };

      actionShowEffectiveRights = new Action(i18n.tr("Show effective rights...")) {
         @Override
         public void run()
         {
            showEffectiveRights();
         }
      };

      actionExplainStatus = new Action(i18n.tr("Explain status...")) {
         @Override
         public void run()
         {
            showStatusExplanation();
         }
      };

      actionTakeScreenshot = new Action(i18n.tr("&Take screenshot"), ResourceManager.getImageDescriptor("icons/screenshot.png")) {
         @Override
         public void run()
         {
            openScreenshotView();
         }
      };

      actionOpenRemoteControlView = new Action(i18n.tr("&Remote control"), ResourceManager.getImageDescriptor("icons/object-views/remote-desktop.png")) {
         @Override
         public void run()
         {
            openRemoteControlView();
         }
      };

      actionOpenSshTerminal = new Action(i18n.tr("SSH &terminal..."), ResourceManager.getImageDescriptor("icons/object-tools/terminal.png")) {
         @Override
         public void run()
         {
            openSshTerminal();
         }
      };

      actionEditAgentConfig = new Action(i18n.tr("Edit agent configuration"), ResourceManager.getImageDescriptor("icons/object-views/agent-config.png")) {
         @Override
         public void run()
         {
            openAgentConfigEditor();
         }
      };

      actionShowEffectiveAgentConfig = new Action(i18n.tr("Show effective agent configuration"), ResourceManager.getImageDescriptor("icons/object-views/agent-config.png")) {
         @Override
         public void run()
         {
            openEffectiveAgentConfigView();
         }
      };

      actionShowAgentLog = new Action(i18n.tr("Show agent log"), ResourceManager.getImageDescriptor("icons/object-views/file-view.png")) {
         @Override
         public void run()
         {
            openAgentLogViewer();
         }
      };

      actionDownloadAgentLog = new Action(i18n.tr("Download agent log...")) {
         @Override
         public void run()
         {
            downloadAgentLog();
         }
      };

      actionExecuteScript = new Action(i18n.tr("E&xecute script"), ResourceManager.getImageDescriptor("icons/object-views/script-executor.png")) {
         @Override
         public void run()
         {
            executeScript();
         }
      };

      actionOpenMibExprorer = new Action(i18n.tr("&MIB Explorer"), ResourceManager.getImageDescriptor("icons/object-views/mibexplorer.gif")) {
         @Override
         public void run()
         {
            openMibExplorer();
         }
      };

      actionOpenAgentExplorer = new Action(i18n.tr("A&gent Explorer"), ResourceManager.getImageDescriptor("icons/object-views/agent-explorer.png")) {
         @Override
         public void run()
         {
            openAgentExplorer();
         }
      };

      actionOpenWebServiceQuery = new Action(i18n.tr("&Web Service Query"), SharedIcons.URL) {
         @Override
         public void run()
         {
            openWebServiceQuery();
         }
      };

      actionBind = new Action(i18n.tr("&Bind...")) {
         @Override
         public void run()
         {
            bindObjects();
         }
      };

      actionUnbind = new Action(i18n.tr("U&nbind...")) {
         @Override
         public void run()
         {
            unbindObjects();
         }
      };

      actionBindTo = new Action(i18n.tr("&Bind to container...")) {
         @Override
         public void run()
         {
            bindToContainer();
         }
      };

      actionUnbindFrom = new Action(i18n.tr("U&nbind from container...")) {
         @Override
         public void run()
         {
            unbindFromParents();
         }
      };

      actionAddToCircuit = new Action(i18n.tr("&Add to circuit...")) {
         @Override
         public void run()
         {
            addToCircuit();
         }
      };

      actionRemoveFromCircuit = new Action(i18n.tr("&Remove from circuit...")) {
         @Override
         public void run()
         {
            unbindFromParents();
         }
      };

      actionApplyTemplate = new Action(i18n.tr("&Apply to...")) {
         @Override
         public void run()
         {
            bindObjects();
         }
      };

      actionRemoveTemplate = new Action(i18n.tr("&Remove from...")) {
         @Override
         public void run()
         {
            removeTemplate();
         }
      };

      actionApplyNodeTemplate = new Action(i18n.tr("&Apply template...")) {
         @Override
         public void run()
         {
            selectAndApplyTemplate();
         }
      };

      actionRemoveObjectsTemplate = new Action(i18n.tr("&Remove template...")) {
         @Override
         public void run()
         {
            selectTemplateToRemove();
         }
      };

      actionAddClusterNode = new Action(i18n.tr("&Add node...")) {
         @Override
         public void run()
         {
            addNodeToCluster();
         }
      };

      actionRemoveClusterNode = new Action(i18n.tr("&Remove node...")) {
         @Override
         public void run()
         {
            removeNodeFromCluster();
         }
      };

      actionScanSubnet = new Action(i18n.tr("&Scan subnet...")) {
         @Override
         public void run()
         {
            scanSubnet();
         }
      };

      actionAddWirelessController = new Action(i18n.tr("&Add controller node...")) {
         @Override
         public void run()
         {
            addNodeToWirelessDomain();
         }
      };

      actionRemoveWirelessController = new Action(i18n.tr("&Remove controller node...")) {
         @Override
         public void run()
         {
            removeNodeFromWirelessDomain();
         }
      };

      actionRouteFrom = new Action(i18n.tr("Route from...")) {
         @Override
         public void run()
         {
            showRoute(true);
         }
      };

      actionRouteTo = new Action(i18n.tr("Route to...")) {
         @Override
         public void run()
         {
            showRoute(false);
         }
      };

      actionRouteFromMgmtNode = new Action(i18n.tr("Route from NetXMS server")) {
         @Override
         public void run()
         {
            showRouteFromManagementNode();
         }
      };

      actionL2RouteFrom = new Action(i18n.tr("L2 path from...")) {
         @Override
         public void run()
         {
            showL2Route(true);
         }
      };

      actionL2RouteTo = new Action(i18n.tr("L2 path to...")) {
         @Override
         public void run()
         {
            showL2Route(false);
         }
      };

      actionL2RouteFromMgmtNode = new Action(i18n.tr("L2 path from NetXMS server")) {
         @Override
         public void run()
         {
            showL2RouteFromManagementNode();
         }
      };

      actionLayer2Topology = new Action(i18n.tr("&Layer 2 topology")) {
         @Override
         public void run()
         {
            view.openView(new L2TopologyMapView(getObjectIdFromSelection()));
         }
      };

      actionIPTopology = new Action(i18n.tr("&IP topology")) {
         @Override
         public void run()
         {
            view.openView(new IPTopologyMapView(getObjectIdFromSelection()));
         }
      };

      actionInternalTopology = new Action(i18n.tr("Internal &communication topology")) {
         @Override
         public void run()
         {
            view.openView(new InternalTopologyMapView(getObjectIdFromSelection()));
         }
      };

      actionTrafficConversations = new Action(i18n.tr("&Traffic conversations")) {
         @Override
         public void run()
         {
            view.openView(new TrafficConversationMapView(getObjectIdFromSelection(), 0, null));
         }
      };

      ViewPlacement viewPlacement = new ViewPlacement(view);
      actionCreateInterfaceDCI = new CreateInterfaceDciAction(viewPlacement, selectionProvider);
      actionForcePolicyInstall = new ForcedPolicyDeploymentAction(viewPlacement, selectionProvider);
      actionLinkAssetToObject = new LinkAssetToObjectAction(viewPlacement, selectionProvider);
      actionUnlinkAssetFromObject = new UnlinkAssetFromObjectAction(viewPlacement, selectionProvider);
      actionCreateAssetFromObject = new CreateAssetFromObjectAction(viewPlacement, selectionProvider);
      actionLinkObjectToAsset = new LinkObjectToAssetAction(viewPlacement, selectionProvider);
      actionUnlinkObjectFromAsset = new UnlinkObjectFromAssetAction(viewPlacement, selectionProvider);
      actionCloneAsDashboard = new CloneAsDashboardAction(viewPlacement, selectionProvider);
      actionCloneAsDashboardTemplate = new CloneAsDashboardTemplateAction(viewPlacement, selectionProvider);
      actionChangeZone = new ChangeZoneAction(viewPlacement, selectionProvider);
      actionSendUserAgentNotification = new SendUserAgentNotificationAction(viewPlacement, selectionProvider);
      actionExportDashboard = new ExportDashboardAction(viewPlacement, selectionProvider);
      actionImportDashboard = new ImportDashboardAction(viewPlacement, selectionProvider);
      actionAssignDashboard = new AssignDashboardAction(viewPlacement, selectionProvider);
      actionCloneNetworkMap = new CloneNetworkMap(viewPlacement, selectionProvider);
      actionPublicAccess = new EnableObjectPublicAccess(viewPlacement, selectionProvider);
      actionIssueMobileDeviceToken = new IssueMobileDeviceTokenAction(viewPlacement, selectionProvider);
      actionRevokeMobileDeviceToken = new RevokeMobileDeviceTokenAction(viewPlacement, selectionProvider);
      actionChangeInterfaceExpectedState = new ChangeInterfaceExpectedStateAction(viewPlacement, selectionProvider);
      actionChangeMacAddress = new ChangeMacAddressAction(viewPlacement, selectionProvider);
      actionSetInterfacePeer = new SetInterfacePeerInformation(viewPlacement, selectionProvider);
      actionClearInterfacePeer = new ClearInterfacePeerInformation(viewPlacement, selectionProvider);
      actionUploadFileToAgent = new UploadFileToAgent(viewPlacement, selectionProvider);
      actionRecomputeKpiDays = new RecomputeKpiDaysAction(viewPlacement, selectionProvider);
      actionComputeMissingKpiDays = new ComputeMissingKpiDaysAction(viewPlacement, selectionProvider);
      actionResyncKpiDcis = new ResyncKpiDcisAction(viewPlacement, selectionProvider);

      NXCSession session = Registry.getSession();
      ServiceLoader<ObjectActionDescriptor> actionLoader = ServiceLoader.load(ObjectActionDescriptor.class, getClass().getClassLoader());
      for(ObjectActionDescriptor a : actionLoader)
      {
         String componentId = a.getRequiredComponentId();
         if ((componentId == null) || session.isServerComponentRegistered(componentId))
            actionContributions.add(a.createAction(viewPlacement, selectionProvider));
      }
   }

   /**
    * Fill object context menu. Top level menu has fixed structure: Open, Create, object specific actions, Poll and Tools, state
    * management (including Organize and Templates submenus), editing, and Properties. New items should be placed into one of
    * the existing submenus rather than at top level, to keep menu short enough to fit on screen.
    */
   protected void fillContextMenu()
   {
      IStructuredSelection selection = (IStructuredSelection)selectionProvider.getSelection();
      if (selection.isEmpty())
         return;

      for(Object o : selection.toList())
      {
         if (o instanceof LoadingObject)
            return; // Placeholder shown while objects are being synchronized is not an object to act upon
      }

      boolean singleObject = (selection.size() == 1);
      AbstractObject object = singleObject ? getObjectFromSelection() : null;
      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;

      MenuManager openMenu = new MenuManager(i18n.tr("Open"));
      fillOpenMenu(openMenu, selection, object, contextId);
      addSubmenu(openMenu);

      if (singleObject)
      {
         MenuManager createMenu = new ObjectCreateMenuManager(getShell(), view, object);
         if (!createMenu.isEmpty())
         {
            if ((object instanceof DashboardGroup) || (object instanceof DashboardRoot))
            {
               createMenu.add(new Separator());
               createMenu.add(actionImportDashboard);
            }
            add(createMenu);
         }
      }
      add(new Separator());

      fillObjectSpecificActions(selection, object);
      add(new Separator());

      final Menu pollsMenu = ObjectMenuFactory.createPollMenu(selection, contextId, getMenu(), null, new ViewPlacement(view));
      if (pollsMenu != null)
      {
         add(new MenuContributionItem(i18n.tr("P&oll"), pollsMenu));
      }

      MenuManager toolsMenu = new MenuManager(i18n.tr("&Tools"));
      fillToolsMenu(toolsMenu, selection, object, contextId);
      addSubmenu(toolsMenu);
      add(new Separator());

      if (isManagedMenuAllowed(selection))
      {
         add(actionManage);
         add(actionUnmanage);
      }
      if (isMaintenanceMenuAllowed(selection))
      {
         MenuManager maintenanceMenu = new MaintenanceMenuManager(view, selectionProvider);
         if (!maintenanceMenu.isEmpty())
         {
            add(maintenanceMenu);
         }
      }

      MenuManager organizeMenu = new MenuManager(i18n.tr("Organize"));
      fillOrganizeMenu(organizeMenu, selection, object);
      addSubmenu(organizeMenu);

      MenuManager templatesMenu = new MenuManager(i18n.tr("Templates"));
      fillTemplatesMenu(templatesMenu, selection, object);
      addSubmenu(templatesMenu);
      add(new Separator());

      if (singleObject && (objectViewer != null))
      {
         add(actionRename);
      }
      if (!containsRootObject(selection))
      {
         add(actionDelete);
      }
      if (object instanceof Node)
      {
         add(actionDecommission);
      }

      if (singleObject)
      {
         add(new Separator());
         add(actionProperties);
      }
   }

   /**
    * Add given submenu to this menu if it contains at least one item other than separator.
    *
    * @param submenu submenu to add
    */
   private void addSubmenu(MenuManager submenu)
   {
      for(IContributionItem item : submenu.getItems())
      {
         if (!item.isSeparator())
         {
            add(submenu);
            return;
         }
      }
   }

   /**
    * Fill "Open" submenu - views and informational dialogs for selected object.
    *
    * @param menu submenu to fill
    * @param selection current selection
    * @param object selected object (null if selection contains multiple objects)
    * @param contextId context object ID
    */
   private void fillOpenMenu(MenuManager menu, IStructuredSelection selection, AbstractObject object, long contextId)
   {
      if (object != null)
      {
         MenuManager logMenu = new ObjectLogMenuManager(object, contextId, new ViewPlacement(view));
         if (!logMenu.isEmpty())
         {
            menu.add(logMenu);
         }
      }

      if (object instanceof Node)
      {
         Node node = (Node)object;
         if (node.getPrimaryIP().isValidUnicastAddress() || node.isManagementServer())
         {
            MenuManager tracePathMenu = new MenuManager(i18n.tr("Trace path"));
            if (!node.isManagementServer())
               tracePathMenu.add(actionRouteFromMgmtNode);
            tracePathMenu.add(actionRouteFrom);
            tracePathMenu.add(actionRouteTo);
            if (!node.isManagementServer())
               tracePathMenu.add(actionL2RouteFromMgmtNode);
            tracePathMenu.add(actionL2RouteFrom);
            tracePathMenu.add(actionL2RouteTo);
            menu.add(tracePathMenu);
            MenuManager topologyMapMenu = new MenuManager(i18n.tr("Topology maps"));
            topologyMapMenu.add(actionLayer2Topology);
            topologyMapMenu.add(actionIPTopology);
            topologyMapMenu.add(actionInternalTopology);
            if (node.hasObservationPoints())
               topologyMapMenu.add(actionTrafficConversations);
            menu.add(topologyMapMenu);
         }
         else if (node.hasObservationPoints())
         {
            MenuManager topologyMapMenu = new MenuManager(i18n.tr("Topology maps"));
            topologyMapMenu.add(actionTrafficConversations);
            menu.add(topologyMapMenu);
         }

         menu.add(new Separator());
         if (node.hasSnmpAgent())
         {
            menu.add(actionOpenMibExprorer);
         }
         if (node.hasAgent())
         {
            menu.add(actionOpenAgentExplorer);
            menu.add(actionOpenWebServiceQuery);
         }
      }

      menu.add(new Separator());
      final Menu summaryTableMenu = ObjectMenuFactory.createSummaryTableMenu(selection, contextId, getMenu(), null, new ViewPlacement(view));
      if (summaryTableMenu != null)
      {
         menu.add(new MenuContributionItem(i18n.tr("S&ummary tables"), summaryTableMenu));
      }

      final Menu graphTemplatesMenu = ObjectMenuFactory.createGraphTemplatesMenu(selection, contextId, getMenu(), null, new ViewPlacement(view));
      if (graphTemplatesMenu != null)
      {
         menu.add(new MenuContributionItem(i18n.tr("&Graphs"), graphTemplatesMenu));
      }

      final Menu dashboardsMenu = ObjectMenuFactory.createDashboardsMenu(selection, contextId, getMenu(), null, new ViewPlacement(view));
      if (dashboardsMenu != null)
      {
         menu.add(new MenuContributionItem(i18n.tr("&Dashboards"), dashboardsMenu));
      }

      final Menu mapsMenu = ObjectMenuFactory.createMapsMenu(selection, contextId, getMenu(), null, new ViewPlacement(view));
      if (mapsMenu != null)
      {
         menu.add(new MenuContributionItem(i18n.tr("Network &maps"), mapsMenu));
      }

      if (object != null)
      {
         menu.add(new Separator());
         menu.add(actionExplainStatus);
         menu.add(actionShowEffectiveRights);
      }
   }

   /**
    * Add actions specific to selected object class (dashboards, network maps, interfaces, subnets, etc.) and actions contributed
    * by other modules.
    *
    * @param selection current selection
    * @param object selected object (null if selection contains multiple objects)
    */
   private void fillObjectSpecificActions(IStructuredSelection selection, AbstractObject object)
   {
      if ((actionExpandAllChildren != null) && selectionHasChildren(selection))
      {
         add(actionExpandAllChildren);
      }

      if ((object instanceof Subnet) && ((Registry.getSession().getUserSystemRights() & UserAccessRights.SYSTEM_ACCESS_SCAN_NETWORK) != 0))
      {
         add(actionScanSubnet);
      }

      if (object instanceof DashboardBase)
      {
         add(actionCloneAsDashboard);
         add(actionCloneAsDashboardTemplate);
         add(actionExportDashboard);
      }
      if (actionCloneNetworkMap.isValidForSelection(selection))
      {
         add(actionCloneNetworkMap);
      }
      if (actionPublicAccess.isValidForSelection(selection))
      {
         add(actionPublicAccess);
      }
      if (actionIssueMobileDeviceToken.isValidForSelection(selection))
      {
         add(actionIssueMobileDeviceToken);
      }
      if (actionRevokeMobileDeviceToken.isValidForSelection(selection))
      {
         add(actionRevokeMobileDeviceToken);
      }

      if (actionChangeInterfaceExpectedState.isValidForSelection(selection))
      {
         add(actionChangeInterfaceExpectedState);
      }
      if (actionSetInterfacePeer.isValidForSelection(selection))
      {
         add(actionSetInterfacePeer);
      }
      if (actionClearInterfacePeer.isValidForSelection(selection))
      {
         add(actionClearInterfacePeer);
      }
      if (actionChangeMacAddress.isValidForSelection(selection))
      {
         add(actionChangeMacAddress);
      }
      if (actionCreateInterfaceDCI.isValidForSelection(selection))
      {
         add(actionCreateInterfaceDCI);
      }

      if (object instanceof Facility)
      {
         boolean canManageKpi = KpiDisplay.canManageKpi(object);
         MenuManager kpiMenu = new MenuManager(i18n.tr("Energy &KPI"));
         for(ObjectAction<?> a : new ObjectAction<?>[] { actionRecomputeKpiDays, actionComputeMissingKpiDays, actionResyncKpiDcis })
         {
            a.setEnabled(canManageKpi);
            kpiMenu.add(a);
         }
         add(new Separator());
         add(kpiMenu);
      }

      add(new Separator());
      for(ObjectAction<?> a : actionContributions)
      {
         if (a.isValidForSelection(selection))
            add(a);
      }
   }

   /**
    * Fill "Tools" submenu - built-in operations executed on selected objects followed by applicable object tools.
    *
    * @param menu submenu to fill
    * @param selection current selection
    * @param object selected object (null if selection contains multiple objects)
    * @param contextId context object ID
    */
   private void fillToolsMenu(MenuManager menu, IStructuredSelection selection, AbstractObject object, long contextId)
   {
      if ((object != null) && ((object.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_EXECUTE_SCRIPT) != 0))
      {
         menu.add(actionExecuteScript);
      }

      if ((object instanceof Node) && ((Node)object).hasAgent())
      {
         menu.add(actionEditAgentConfig);
         menu.add(actionShowEffectiveAgentConfig);
         if ((object.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_DOWNLOAD) != 0)
         {
            menu.add(actionShowAgentLog);
            menu.add(actionDownloadAgentLog);
         }
      }
      if (containsNodesWithAgent(selection))
      {
         menu.add(actionDeployPackage);
      }
      if (actionUploadFileToAgent.isValidForSelection(selection))
      {
         menu.add(actionUploadFileToAgent);
      }
      if (isSendUANotificationMenuAllowed(selection))
      {
         menu.add(actionSendUserAgentNotification);
      }

      if (object instanceof Node)
      {
         Node node = (Node)object;
         if (node.hasVNC() && isTcpProxyAllowed(node))
         {
            menu.add(actionOpenRemoteControlView);
         }
         if (isSshTerminalAllowed(node))
         {
            menu.add(actionOpenSshTerminal);
         }
         if (node.hasAgent() && (node.getPlatformName().startsWith("windows-") || node.getPlatformName().startsWith("linux-")))
         {
            menu.add(actionTakeScreenshot);
         }
      }

      IContributionItem objectTools = ObjectMenuFactory.createToolsContributionItem(selection, contextId, new ViewPlacement(view));
      if (objectTools.isVisible())
      {
         menu.add(new Separator());
         menu.add(objectTools);
      }
   }

   /**
    * Fill "Organize" submenu - placement of selected objects in object hierarchy, asset links, and zone.
    *
    * @param menu submenu to fill
    * @param selection current selection
    * @param object selected object (null if selection contains multiple objects)
    */
   private void fillOrganizeMenu(MenuManager menu, IStructuredSelection selection, AbstractObject object)
   {
      if (object != null)
      {
         if ((object instanceof Circuit) || (object instanceof DataCollectionContainer) || (object instanceof Container) || (object instanceof ServiceRoot))
         {
            menu.add(actionBind);
            menu.add(actionUnbind);
         }
         if (object instanceof Cluster)
         {
            menu.add(actionAddClusterNode);
            menu.add(actionRemoveClusterNode);
         }
         if (object instanceof WirelessDomain)
         {
            menu.add(actionAddWirelessController);
            menu.add(actionRemoveWirelessController);
         }
      }
      menu.add(new Separator());

      if (isBindToMenuAllowed(selection))
      {
         menu.add(actionBindTo);
         if (object != null)
            menu.add(actionUnbindFrom);
         addObjectMoveActions(menu, selection);
      }
      else if (isAddToCircuitMenuAllowed(selection))
      {
         menu.add(actionAddToCircuit);
         if (object != null)
            menu.add(actionRemoveFromCircuit);
         addObjectMoveActions(menu, selection);
      }
      else if (isDashboardOnlySelection(selection))
      {
         menu.add(actionAssignDashboard);
         addObjectMoveActions(menu, selection);
      }
      else if (!containsRootObject(selection))
      {
         addObjectMoveActions(menu, selection);
      }
      menu.add(new Separator());

      if (object instanceof Asset)
      {
         menu.add(actionLinkAssetToObject);
         menu.add(actionUnlinkAssetFromObject);
      }
      else if (object != null)
      {
         if (actionLinkObjectToAsset.isValidForSelection(selection))
         {
            menu.add(actionCreateAssetFromObject);
            menu.add(actionLinkObjectToAsset);
            if (object.getAssetId() != 0)
               menu.add(actionUnlinkObjectFromAsset);
         }
      }
      else if (actionUnlinkAssetFromObject.isValidForSelection(selection))
      {
         menu.add(actionUnlinkAssetFromObject);
      }
      else if (actionUnlinkObjectFromAsset.isValidForSelection(selection))
      {
         menu.add(actionUnlinkObjectFromAsset);
      }

      if ((object != null) && isChangeZoneMenuAllowed(selection))
      {
         menu.add(new Separator());
         menu.add(actionChangeZone);
      }
   }

   /**
    * Fill "Templates" submenu - template application for selected objects, or target management for selected template.
    *
    * @param menu submenu to fill
    * @param selection current selection
    * @param object selected object (null if selection contains multiple objects)
    */
   private void fillTemplatesMenu(MenuManager menu, IStructuredSelection selection, AbstractObject object)
   {
      if (object instanceof Template)
      {
         menu.add(actionApplyTemplate);
         menu.add(actionRemoveTemplate);
         menu.add(actionForcePolicyInstall);
      }
      else if ((object == null) && actionForcePolicyInstall.isValidForSelection(selection))
      {
         menu.add(actionForcePolicyInstall);
      }

      if (isTemplateManagementAllowed(selection))
      {
         menu.add(new Separator());
         menu.add(actionApplyNodeTemplate);
         menu.add(actionRemoveObjectsTemplate);
      }
   }

   /**
    * Check if selection contains nodes with agent, either directly or as children of selected objects.
    *
    * @param selection current selection
    * @return true if selection contains at least one node with agent
    */
   private static boolean containsNodesWithAgent(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (o instanceof Node)
         {
            if (((Node)o).hasAgent())
               return true;
         }
         else
         {
            for(AbstractObject n : ((AbstractObject)o).getAllChildren(AbstractObject.OBJECT_NODE))
            {
               if (((Node)n).hasAgent())
                  return true;
            }
         }
      }
      return false;
   }

   /**
    * Check if maintenance menu is allowed.
    *
    * @param selection current object selection
    * @return true if maintenance menu is allowed
    */
   private static boolean isMaintenanceMenuAllowed(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof AbstractObject))
            return false;
         int objectClass = ((AbstractObject)o).getObjectClass();
         if ((objectClass == AbstractObject.OBJECT_BUSINESSSERVICE) || (objectClass == AbstractObject.OBJECT_BUSINESSSERVICEPROTOTYPE) || (objectClass == AbstractObject.OBJECT_BUSINESSSERVICEROOT) ||
             (objectClass == AbstractObject.OBJECT_DASHBOARD) || (objectClass == AbstractObject.OBJECT_DASHBOARDGROUP) || (objectClass == AbstractObject.OBJECT_DASHBOARDROOT) ||
             (objectClass == AbstractObject.OBJECT_DASHBOARDTEMPLATE) ||
             (objectClass == AbstractObject.OBJECT_NETWORKMAP) || (objectClass == AbstractObject.OBJECT_NETWORKMAPGROUP) || (objectClass == AbstractObject.OBJECT_NETWORKMAPROOT) ||
             (objectClass == AbstractObject.OBJECT_TEMPLATE) || (objectClass == AbstractObject.OBJECT_TEMPLATEGROUP) || (objectClass == AbstractObject.OBJECT_TEMPLATEROOT) ||
             (objectClass == AbstractObject.OBJECT_ASSET) || (objectClass == AbstractObject.OBJECT_ASSETGROUP) || (objectClass == AbstractObject.OBJECT_ASSETROOT) ||
             (objectClass == AbstractObject.OBJECT_NETWORKSERVICE))
            return false;
      }
      return true;
   }

   /**
    * Check if manage/unmanage menu items are allowed.
    *
    * @param selection current object selection
    * @return true if manage/unmanage menu items are allowed
    */
   private static boolean isManagedMenuAllowed(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof AbstractObject))
            return false;
         int objectClass = ((AbstractObject)o).getObjectClass();
         if ((objectClass == AbstractObject.OBJECT_ASSET) || (objectClass == AbstractObject.OBJECT_ASSETGROUP) || (objectClass == AbstractObject.OBJECT_ASSETROOT))
            return false;
      }
      return true;
   }

   /**
    * Check if delete menu item is allowed.
    *
    * @param selection current object selection
    * @return true if maintenance menu is allowed
    */
   private static boolean containsRootObject(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof AbstractObject))
            return false;
         int objectClass = ((AbstractObject)o).getObjectClass();
         if ((objectClass == AbstractObject.OBJECT_BUSINESSSERVICEROOT) || (objectClass == AbstractObject.OBJECT_DASHBOARDROOT) || (objectClass == AbstractObject.OBJECT_NETWORKMAPROOT) ||
               (objectClass == AbstractObject.OBJECT_TEMPLATEROOT) || (objectClass == AbstractObject.OBJECT_ASSETROOT))
            return true;
      }
      return false;
   }

   /**
    * Check if "bind to" / "unbind from" menu is allowed.
    *
    * @param selection current object selection
    * @return true if "bind to" / "unbind from" menu is allowed
    */
   private static boolean isBindToMenuAllowed(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof AbstractObject))
            return false;
         int objectClass = ((AbstractObject)o).getObjectClass();
         if ((objectClass != AbstractObject.OBJECT_CHASSIS) && (objectClass != AbstractObject.OBJECT_CLUSTER) && (objectClass != AbstractObject.OBJECT_MOBILEDEVICE) &&
             (objectClass != AbstractObject.OBJECT_NODE) && (objectClass != AbstractObject.OBJECT_RACK) && (objectClass != AbstractObject.OBJECT_SENSOR) &&
             (objectClass != AbstractObject.OBJECT_SUBNET) && (objectClass != AbstractObject.OBJECT_ACCESSPOINT))
            return false;
      }
      return true;
   }

   /**
    * Check if "add to circuit" / "remove from circuit" menu is allowed.
    *
    * @param selection current object selection
    * @return true if "add to circuit" / "remove from circuit" menu is allowed
    */
   private static boolean isAddToCircuitMenuAllowed(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof Interface))
            return false;
      }
      return true;
   }

   /**
    * Check if current selection contains only dashboards.
    *
    * @param selection current object selection
    * @return true if only dashboards are selected
    */
   private static boolean isDashboardOnlySelection(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof DashboardBase))
            return false;
      }
      return true;
   }

   /**
    * Check if selection contains at least one non-node object with children, so the "expand all children"
    * action would produce any visible effect. Nodes are excluded because their interface children may be
    * unsynchronized, which would make expanded nodes look empty.
    *
    * @param selection current object selection
    * @return true if the expand action is applicable to the selection
    */
   private static boolean selectionHasChildren(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if ((o instanceof AbstractObject) && !(o instanceof AbstractNode) && (((AbstractObject)o).getChildCount() > 0))
            return true;
      }
      return false;
   }

   /**
    * Recursively expand tree nodes under the given element, stopping at nodes. Node descendants are skipped
    * because their interface children may be unsynchronized and would show up as empty after expansion.
    *
    * @param treeViewer tree viewer to operate on
    * @param element starting element
    */
   private static void expandNonNodeSubtree(TreeViewer treeViewer, Object element)
   {
      if (element instanceof AbstractNode)
         return;
      treeViewer.setExpandedState(element, true);
      if (element instanceof AbstractObject)
      {
         for(AbstractObject child : ((AbstractObject)element).getChildrenAsArray())
            expandNonNodeSubtree(treeViewer, child);
      }
   }

   /**
    * Check if template remove/apply available
    *
    * @param selection current object selection
    * @return true template management is allowed
    */
   private static boolean isTemplateManagementAllowed(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof DataCollectionTarget))
            return false;
      }
      return true;
   }

   /**
    * Check if change zone menu items are allowed.
    *
    * @param selection current object selection
    * @return true if change zone menu items are allowed
    */
   private static boolean isChangeZoneMenuAllowed(IStructuredSelection selection)
   {
      for(Object o : selection.toList())
      {
         if (!(o instanceof AbstractObject))
            return false;
         int objectClass = ((AbstractObject)o).getObjectClass();
         if ((objectClass == AbstractObject.OBJECT_NODE) || (objectClass == AbstractObject.OBJECT_CLUSTER))
            return true;
      }
      return false;
   }

   /**
    * Check if send user agent notification menu items are allowed.
    *
    * @param selection current object selection
    * @return true if send user agent notification menu items are allowed
    */
   private static boolean isSendUANotificationMenuAllowed(IStructuredSelection selection)
   {
      if (!selection.isEmpty())
      {
         for (Object obj : ((IStructuredSelection)selection).toList())
         {
            if (!(((obj instanceof AbstractNode) && ((AbstractNode)obj).hasAgent()) ||
                (obj instanceof DataCollectionContainer) || (obj instanceof Container) || (obj instanceof ServiceRoot) || (obj instanceof Rack) ||
                (obj instanceof Cluster)))
            {
               return false;
            }
         }
      }
      else
      {
         return false;
      }
      return true;
   }

   /**
    * Get parent shell for dialog windows.
    *
    * @return parent shell for dialog windows
    */
   protected Shell getShell()
   {
      return view.getWindow().getShell();
   }

   /**
    * Get object from current selection
    *
    * @return object or null
    */
   protected AbstractObject getObjectFromSelection()
   {
      IStructuredSelection selection = (IStructuredSelection)selectionProvider.getSelection();
      if (selection.size() != 1)
         return null;
      return (AbstractObject)selection.getFirstElement();
   }

   /**
    * Get object ID from selection
    *
    * @return object ID or 0
    */
   protected long getObjectIdFromSelection()
   {
      IStructuredSelection selection = (IStructuredSelection)selectionProvider.getSelection();
      if (selection.size() != 1)
         return 0;
      return ((AbstractObject)selection.getFirstElement()).getObjectId();
   }

   /**
    * Change management status for selected objects
    *
    * @param managed true to manage objects
    */
   private void changeObjectManagementState(final boolean managed)
   {
      final Object[] objects = ((IStructuredSelection)selectionProvider.getSelection()).toArray();
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Change object management status"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(Object o : objects)
            {
               if (o instanceof AbstractObject)
                  session.setObjectManaged(((AbstractObject)o).getObjectId(), managed);
               else if (o instanceof ObjectWrapper)
                  session.setObjectManaged(((ObjectWrapper)o).getObjectId(), managed);
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot change object management status");
         }
      }.start();
   }

   /**
    * Deploy package on node
    */
   private void deployPackage()
   {
      final PackageSelectionDialog dialog = new PackageSelectionDialog(view.getWindow().getShell());
      if (dialog.open() != Window.OK)
         return;

      final Set<Long> objects = new HashSet<Long>();
      for(Object o : ((IStructuredSelection)selectionProvider.getSelection()).toList())
      {
         if (o instanceof AbstractObject)
         {
            objects.add(((AbstractObject)o).getObjectId());
         }
      }

      final NXCSession session = Registry.getSession();
      Job job = new Job(i18n.tr("Starting agent package deployment"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.deployPackage(dialog.getSelectedPackageId(), objects);
            runInUIThread(() -> view.addMessage(MessageArea.SUCCESS, i18n.tr("Package deployment started")));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot start package deployment");
         }
      };
      job.start();
   }

   /**
    * Delete selected objects
    */
   private void deleteObject()
   {
      final Object[] objects = ((IStructuredSelection)selectionProvider.getSelection()).toArray();

      // Check if deleting templates or clusters with member nodes
      boolean hasTemplates = false;
      boolean hasClustersWithMembers = false;
      for(Object obj : objects)
      {
         if (obj instanceof Template)
         {
            hasTemplates = true;
         }
         else if (obj instanceof Cluster)
         {
            Cluster cluster = (Cluster)obj;
            for(AbstractObject child : cluster.getChildrenAsArray())
            {
               if (child instanceof DataCollectionTarget)
               {
                  hasClustersWithMembers = true;
                  break;
               }
            }
         }
         if (hasTemplates && hasClustersWithMembers)
            break;
      }

      final boolean removeDci;
      if (hasTemplates)
      {
         String templateName = (objects.length == 1) ? ((AbstractObject)objects[0]).getObjectName() : i18n.tr("multiple templates");
         TemplateDeleteDialog dlg = new TemplateDeleteDialog(view.getWindow().getShell(), templateName);
         if (dlg.open() != Window.OK)
            return;
         removeDci = dlg.isRemoveDci();
      }
      else if (hasClustersWithMembers)
      {
         String clusterName = (objects.length == 1) ? ((AbstractObject)objects[0]).getObjectName() : i18n.tr("multiple clusters");
         TemplateDeleteDialog dlg = new TemplateDeleteDialog(view.getWindow().getShell(), clusterName, true);
         if (dlg.open() != Window.OK)
            return;
         removeDci = dlg.isRemoveDci();
      }
      else
      {
         String question = (objects.length == 1) ?
            String.format(i18n.tr("Are you sure you want to delete \"%s\"?"), ((AbstractObject)objects[0]).getObjectName()) :
            String.format(i18n.tr("Are you sure you want to delete %d objects?"), objects.length);
         if (!MessageDialogHelper.openConfirm(view.getWindow().getShell(), i18n.tr("Confirm Delete"), question))
            return;
         removeDci = true;
      }

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Delete objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(int i = 0; i < objects.length; i++)
            {
               AbstractObject obj = (AbstractObject)objects[i];
               if ((obj instanceof Template) || (obj instanceof Cluster))
                  session.deleteObject(obj.getObjectId(), removeDci);
               else
                  session.deleteObject(obj.getObjectId());
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot delete object");
         }
      }.start();
   }

   /**
    * Show effective rights dialog
    */
   private void showEffectiveRights()
   {
      AbstractObject object = getObjectFromSelection();
      if (object == null)
         return;

      new EffectiveRightsDialog(getShell(), object).open();
   }

   /**
    * Show status explanation dialog for selected object
    */
   private void showStatusExplanation()
   {
      AbstractObject object = getObjectFromSelection();
      if (object == null)
         return;

      new StatusExplanationDialog(getShell(), object).open();
   }

   /**
    * Decommission selected node
    */
   private void decommissionNode()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      final Node node = (Node)object;
      final NXCSession session = Registry.getSession();

      // Get default expiration time from server config
      int defaultDays = 30;
      try
      {
         String value = session.getPublicServerVariable("Objects.Nodes.DefaultDecommissionExpirationTime");
         if (value != null && !value.isEmpty())
         {
            defaultDays = Integer.parseInt(value);
         }
      }
      catch(Exception e)
      {
         // Use default value
      }

      DecommissionNodeDialog dlg = new DecommissionNodeDialog(getShell(), defaultDays);
      if (dlg.open() != Window.OK)
         return;

      final java.util.Date expirationTime = dlg.getExpirationTime();
      final boolean clearIpAddresses = dlg.isClearIpAddresses();

      new Job(i18n.tr("Decommission node"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.decommissionNode(node.getObjectId(), expirationTime, clearIpAddresses);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot decommission node");
         }
      }.start();
   }

   /**
    * Open screenshot view
    */
   private void openScreenshotView()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new ScreenshotView((Node)object, null, null, contextId));
   }

   /**
    * Open VNC viewer
    */
   private void openRemoteControlView()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new RemoteControlView((Node)object, contextId));
   }

   /**
    * Check if user can set up TCP proxy session to given node (needed for remote control and SSH terminal): user should have
    * system right to initiate TCP proxy sessions and control access to the node, same as required by the server.
    *
    * @param node node to check
    * @return true if TCP proxy session to the node can be set up
    */
   private static boolean isTcpProxyAllowed(Node node)
   {
      return ((Registry.getSession().getUserSystemRights() & UserAccessRights.SYSTEM_ACCESS_SETUP_TCP_PROXY) != 0) &&
            ((node.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_CONTROL) != 0);
   }

   /**
    * Check if SSH terminal can be opened for given node: node should have valid primary IP address and user should
    * have rights to set up TCP proxy session to the node.
    *
    * @param node node to check
    * @return true if SSH terminal can be opened
    */
   private static boolean isSshTerminalAllowed(Node node)
   {
      return node.getPrimaryIP().isValidUnicastAddress() && isTcpProxyAllowed(node);
   }

   /**
    * Open SSH terminal for selected node
    */
   private void openSshTerminal()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      SshConnectDialog dlg = new SshConnectDialog(view.getWindow().getShell(), (Node)object);
      if (dlg.open() != Window.OK)
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new SshTerminalView((Node)object, contextId, dlg.getSettings()));
   }

   /**
    * Open agent configuration editor
    */
   private void openAgentConfigEditor()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new AgentConfigurationEditor((Node)object, contextId));
   }

   /**
    * Open view showing effective agent configuration
    */
   private void openEffectiveAgentConfigView()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new AgentEffectiveConfigurationView((Node)object, contextId));
   }

   /**
    * Open viewer for the tail of agent log
    */
   private void openAgentLogViewer()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new AgentLogViewer((Node)object, contextId));
   }

   /**
    * Download full agent log and hand it to the user for saving
    */
   private void downloadAgentLog()
   {
      final AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Node))
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Downloading agent log"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final File file = session.downloadAgentLogFile(object.getObjectId(), 0);
            runInUIThread(() -> {
               try
               {
                  FileDownloadHelper.saveLocalFile(view.getWindow().getShell(), file, object.getObjectName().replaceAll("[\\\\/:*?\"<>|]", "_") + "-nxagentd.log");
               }
               catch(Exception e)
               {
                  MessageDialogHelper.openError(view.getWindow().getShell(), i18n.tr("Error"), i18n.tr("Cannot save agent log: {0}", e.getLocalizedMessage()));
               }
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot download agent log from node {0}", object.getObjectName());
         }
      }.start();
   }

   /**
    * Execute script on object
    */
   private void executeScript()
   {
      AbstractObject object = getObjectFromSelection();
      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new ScriptExecutorView(object.getObjectId(), contextId));
   }

   /**
    * Open MIB explorer
    */
   private void openMibExplorer()
   {
      AbstractObject object = getObjectFromSelection();
      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new MibExplorer(object.getObjectId(), contextId, false));
   }

   /**
    * Open web service query tool
    */
   private void openWebServiceQuery()
   {
      AbstractObject object = getObjectFromSelection();
      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new WebServiceQueryView(object.getObjectId(), contextId));
   }

   /**
    * Open Agent explorer
    */
   private void openAgentExplorer()
   {
      AbstractObject object = getObjectFromSelection();
      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
      view.openView(new AgentExplorer(object.getObjectId(), contextId, false));
   }

   /**
    * Apply selected in dialog object to selected in tree data collection targets
    */
   private void selectAndApplyTemplate()
   {
      final List<Long> targetsId = new ArrayList<>();
      for(Object o : ((IStructuredSelection)selectionProvider.getSelection()).toList())
      {
         if (o instanceof DataCollectionTarget)
            targetsId.add(((AbstractObject)o).getObjectId());
      }

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createTemplateSelectionFilter());
      dlg.enableMultiSelection(false);
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Applying template"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            long templateId = dlg.getSelectedObjects().get(0).getObjectId();
            for (Long target : targetsId)
            {
               try
               {
                  session.applyTemplate(templateId, target);
               }
               catch(NXCException e)
               {
                  if (e.getErrorCode() == RCC.TEMPLATE_EXCLUSION_CONFLICT)
                  {
                     final String conflictingName = e.getAdditionalInfo();
                     runInUIThread(() -> {
                        if (MessageDialogHelper.openQuestion(view.getWindow().getShell(), i18n.tr("Template Exclusion Conflict"),
                              i18n.tr("Template \"{0}\" from the same exclusion group is already applied. Do you want to replace it?", conflictingName)))
                        {
                           forceApplyTemplate(templateId, target);
                        }
                     });
                  }
                  else
                  {
                     throw e;
                  }
               }
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot apply template");
         }
      }.start();
   }

   /**
    * Remove selected in dialog templates from selected in tree data collection targets
    */
   private void selectTemplateToRemove()
   {
      final Set<Long> targetsId = new HashSet<Long>();
      for(Object o : ((IStructuredSelection)selectionProvider.getSelection()).toList())
      {
         if (o instanceof DataCollectionTarget)
            targetsId.add(((AbstractObject)o).getObjectId());
      }

      final RelatedTemplateObjectSelectionDialog dlg = new RelatedTemplateObjectSelectionDialog(view.getWindow().getShell(), targetsId, RelationType.DIRECT_SUPERORDINATES, ObjectSelectionDialog.createTemplateSelectionFilter());
      dlg.setShowObjectPath(true);
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Removing template"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for (AbstractObject object : objects)
               for(Long target : targetsId)
                  session.removeTemplate(object.getObjectId(), target, dlg.isRemoveDci());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot remove template");
         }
      }.start();
   }

   /**
    * Bind objects to selected object
    */
   private void bindObjects()
   {
      final long parentId = getObjectIdFromSelection();
      if (parentId == 0)
         return;

      final boolean isTemplate = getObjectFromSelection() instanceof Template;
      Set<Integer> filter;
      if (getObjectFromSelection() instanceof Circuit)
         filter = ObjectSelectionDialog.createInterfaceSelectionFilter();
      else
         filter = ObjectSelectionDialog.createDataCollectionTargetSelectionFilter();
      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), filter);
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Binding objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for (AbstractObject o : objects)
            {
               final long targetId = o.getObjectId();
               if (isTemplate)
               {
                  try
                  {
                     session.applyTemplate(parentId, targetId);
                  }
                  catch(NXCException e)
                  {
                     if (e.getErrorCode() == RCC.TEMPLATE_EXCLUSION_CONFLICT)
                     {
                        final String conflictingName = e.getAdditionalInfo();
                        runInUIThread(() -> {
                           if (MessageDialogHelper.openQuestion(view.getWindow().getShell(),
                                 i18n.tr("Template Exclusion Conflict"),
                                 i18n.tr("Template \"{0}\" from the same exclusion group is already applied. Do you want to replace it?", conflictingName)))
                           {
                              System.out.println("User chose to replace conflicting template");
                              forceApplyTemplate(parentId, targetId);
                           }
                           else
                           {
                              System.out.println("User chose to keep existing template");
                           }
                        });
                     }
                     else
                     {
                        throw e;
                     }
                  }
               }
               else
               {
                  session.bindObject(parentId, targetId);
               }
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot bind objects");
         }
      }.start();
   }

   /**
    * Force apply template to data collection target without asking user about exclusion conflict. This method should be called only
    * after user confirmation.
    *
    * @param templateId ID of template to apply
    * @param targetId ID of data collection target to which template should be applied
    */
   private void forceApplyTemplate(long templateId, long targetId)
   {
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Applying template"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.applyTemplate(templateId, targetId, true);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot apply template");
         }
      }.start();
   }

   /**
    * Remove template from data collection target
    */
   private void removeTemplate()
   {
      final long parentId = getObjectIdFromSelection();
      if (parentId == 0)
         return;

      final RelatedTemplateObjectSelectionDialog dlg = new RelatedTemplateObjectSelectionDialog(view.getWindow().getShell(), parentId, RelatedObjectSelectionDialog.RelationType.DIRECT_SUBORDINATES, null);
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Remove template"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(AbstractObject o : objects)
               session.removeTemplate(parentId, o.getObjectId(), dlg.isRemoveDci());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot remove template");
         }
      }.start();
   }

   /**
    * Unbind objects from selected object
    */
   private void unbindObjects()
   {
      final long parentId = getObjectIdFromSelection();
      if (parentId == 0)
         return;

      final RelatedObjectSelectionDialog dlg = new RelatedObjectSelectionDialog(view.getWindow().getShell(), parentId, RelatedObjectSelectionDialog.RelationType.DIRECT_SUBORDINATES, null);
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Unbinding objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(AbstractObject o : objects)
               session.unbindObject(parentId, o.getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot unbind objects");
         }
      }.start();
   }

   /**
    * Bind selected objects to container
    */
   private void bindToContainer()
   {
      final List<Long> childIdList = new ArrayList<>();
      for(Object o : ((IStructuredSelection)selectionProvider.getSelection()).toList())
      {
         if ((o instanceof DataCollectionTarget) || (o instanceof Rack) || (o instanceof Chassis) || (o instanceof Subnet))
            childIdList.add(((AbstractObject)o).getObjectId());
      }

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createContainerSelectionFilter());
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Binding objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> parents = dlg.getSelectedObjects();
            for(AbstractObject o : parents)
            {
               for(Long childId : childIdList)
                  session.bindObject(o.getObjectId(), childId);
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot bind objects");
         }
      }.start();
   }

   /**
    * Bind selected interfaces to circuit
    */
   private void addToCircuit()
   {
      final List<Long> childIdList = new ArrayList<>();
      for(Object o : ((IStructuredSelection)selectionProvider.getSelection()).toList())
      {
         if (o instanceof Interface)
            childIdList.add(((AbstractObject)o).getObjectId());
      }

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createCircuitSelectionFilter());
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Binding objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> parents = dlg.getSelectedObjects();
            for(AbstractObject o : parents)
            {
               for(Long childId : childIdList)
                  session.bindObject(o.getObjectId(), childId);
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot bind objects");
         }
      }.start();
   }

   /**
    * Unbind selected objects from one or more containers
    */
   private void unbindFromParents()
   {
      final AbstractObject childObject = getObjectFromSelection();
      if (childObject == null)
         return;

      final RelatedObjectSelectionDialog dlg = new RelatedObjectSelectionDialog(view.getWindow().getShell(), childObject.getObjectId(),
            RelatedObjectSelectionDialog.RelationType.DIRECT_SUPERORDINATES,
            (childObject.getObjectClass() == AbstractObject.OBJECT_INTERFACE) ? ObjectSelectionDialog.createCircuitSelectionFilter() : ObjectSelectionDialog.createContainerSelectionFilter());
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Unbinding objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(AbstractObject o : objects)
               session.unbindObject(o.getObjectId(), childObject.getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot unbind objects");
         }
      }.start();
   }

   /**
    * Open Network Scan tool view for the selected subnet, pre-populated with
    * its address range (excluding the network and broadcast addresses for
    * normal subnets) and zone.
    */
   private void scanSubnet()
   {
      AbstractObject object = getObjectFromSelection();
      if (!(object instanceof Subnet))
         return;
      Subnet subnet = (Subnet)object;
      InetAddress base = subnet.getSubnetAddress();
      byte[] raw = base.getAddress();
      if (raw.length != 4)
      {
         MessageDialogHelper.openWarning(view.getWindow().getShell(), i18n.tr("Scan subnet"),
               i18n.tr("Only IPv4 subnets can be scanned interactively"));
         return;
      }
      int network = ((raw[0] & 0xFF) << 24) | ((raw[1] & 0xFF) << 16) | ((raw[2] & 0xFF) << 8) | (raw[3] & 0xFF);
      int hostBits = 32 - subnet.getSubnetMask();
      int broadcast = (hostBits == 32) ? 0xFFFFFFFF : network | ((1 << hostBits) - 1);
      int start = (hostBits > 1) ? network + 1 : network;
      int end = (hostBits > 1) ? broadcast - 1 : broadcast;
      try
      {
         InetAddress startAddr = InetAddress.getByAddress(new byte[] {
               (byte)((start >> 24) & 0xFF), (byte)((start >> 16) & 0xFF),
               (byte)((start >> 8) & 0xFF), (byte)(start & 0xFF) });
         InetAddress endAddr = InetAddress.getByAddress(new byte[] {
               (byte)((end >> 24) & 0xFF), (byte)((end >> 16) & 0xFF),
               (byte)((end >> 8) & 0xFF), (byte)(end & 0xFF) });
         new ViewPlacement(view).openView(new NetworkScanView(startAddr, endAddr, subnet.getZoneId()));
      }
      catch(UnknownHostException e)
      {
         MessageDialogHelper.openWarning(view.getWindow().getShell(), i18n.tr("Scan subnet"),
               i18n.tr("Cannot derive scan range from subnet"));
      }
   }

   /**
    * Add node(s) to cluster
    */
   private void addNodeToCluster()
   {
      final long clusterId = getObjectIdFromSelection();
      if (clusterId == 0)
         return;

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createNodeSelectionFilter(false));
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Adding node to cluster"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(AbstractObject o : objects)
               session.addClusterNode(clusterId, o.getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot add node to cluster");
         }
      }.start();
   }

   /**
    * Remove node(s) from cluster
    */
   private void removeNodeFromCluster()
   {
      final long clusterId = getObjectIdFromSelection();
      if (clusterId == 0)
         return;

      final RelatedObjectSelectionDialog dlg = new RelatedObjectSelectionDialog(view.getWindow().getShell(), clusterId, RelatedObjectSelectionDialog.RelationType.DIRECT_SUBORDINATES,
            RelatedObjectSelectionDialog.createClassFilter(AbstractObject.OBJECT_NODE));
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Removing node from cluster"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(int i = 0; i < objects.size(); i++)
               session.removeClusterNode(clusterId, objects.get(i).getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot remove node from cluster");
         }
      }.start();
   }

   /**
    * Add node(s) to wireless domain
    */
   private void addNodeToWirelessDomain()
   {
      final long wirelessDomainId = getObjectIdFromSelection();
      if (wirelessDomainId == 0)
         return;

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createNodeSelectionFilter(false));
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Adding node to wireless domain"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(AbstractObject o : objects)
               session.addWirelessDomainController(wirelessDomainId, o.getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot add node to wireless domain");
         }
      }.start();
   }

   /**
    * Remove node(s) from wireless domain
    */
   private void removeNodeFromWirelessDomain()
   {
      final long wirelessDomainId = getObjectIdFromSelection();
      if (wirelessDomainId == 0)
         return;

      final RelatedObjectSelectionDialog dlg = new RelatedObjectSelectionDialog(view.getWindow().getShell(), wirelessDomainId, RelatedObjectSelectionDialog.RelationType.DIRECT_SUBORDINATES,
            RelatedObjectSelectionDialog.createClassFilter(AbstractObject.OBJECT_NODE));
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Removing node from wireless domain"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<AbstractObject> objects = dlg.getSelectedObjects();
            for(int i = 0; i < objects.size(); i++)
               session.removeWirelessDomainController(wirelessDomainId, objects.get(i).getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot remove node from wireless domain");
         }
      }.start();
   }

   /**
    * Show route between current node and another node selected by user
    *
    * @param swap true to swap source and destination (current node is source by default)
    */
   private void showRoute(boolean swap)
   {
      AbstractObject source = getObjectFromSelection();
      if (!(source instanceof Node))
         return;

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createNodeSelectionFilter(false));
      dlg.enableMultiSelection(false);
      if (dlg.open() != Window.OK)
         return;

      AbstractObject destination = dlg.getSelectedObjects().get(0);
      if (!(destination instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : source.getObjectId();
      view.openView(
            swap ?
               new RouteView((Node)destination, (Node)source, contextId) :
               new RouteView((Node)source, (Node)destination, contextId));
   }

   /**
    * Show route from management server to selected node
    */
   private void showRouteFromManagementNode()
   {
      AbstractObject destination = getObjectFromSelection();
      if (!(destination instanceof Node))
         return;

      NXCSession session = Registry.getSession();
      Node source = (Node)session.findObject((o) -> (o instanceof Node) && ((Node)o).isManagementServer());
      if (source == null)
      {
         view.addMessage(MessageArea.ERROR, i18n.tr("NetXMS server node is not accessible"));
         return;
      }

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : destination.getObjectId();
      view.openView(new RouteView(source, (Node)destination, contextId));
   }

   /**
    * Show L2 path between selected node and another node
    *
    * @param swap if true, swap source and destination
    */
   private void showL2Route(boolean swap)
   {
      AbstractObject source = getObjectFromSelection();
      if (!(source instanceof Node))
         return;

      final ObjectSelectionDialog dlg = new ObjectSelectionDialog(view.getWindow().getShell(), ObjectSelectionDialog.createNodeSelectionFilter(false));
      dlg.enableMultiSelection(false);
      if (dlg.open() != Window.OK)
         return;

      AbstractObject destination = dlg.getSelectedObjects().get(0);
      if (!(destination instanceof Node))
         return;

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : source.getObjectId();
      view.openView(
            swap ?
               new L2PathView((Node)destination, (Node)source, contextId) :
               new L2PathView((Node)source, (Node)destination, contextId));
   }

   /**
    * Show L2 path from management server to selected node
    */
   private void showL2RouteFromManagementNode()
   {
      AbstractObject destination = getObjectFromSelection();
      if (!(destination instanceof Node))
         return;

      NXCSession session = Registry.getSession();
      Node source = (Node)session.findObject((o) -> (o instanceof Node) && ((Node)o).isManagementServer());
      if (source == null)
      {
         view.addMessage(MessageArea.ERROR, i18n.tr("NetXMS server node is not accessible"));
         return;
      }

      long contextId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : destination.getObjectId();
      view.openView(new L2PathView(source, (Node)destination, contextId));
   }

   /**
    * Add menu items for moving objects. Default implementation does nothing.
    *
    * @param manager menu manager to add items to
    * @param selection current selection
    */
   protected void addObjectMoveActions(IMenuManager manager, IStructuredSelection selection)
   {
   }
}
