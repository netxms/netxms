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
package org.netxms.nxmc.modules.datacollection;

import java.util.HashSet;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.swt.widgets.Display;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.DataType;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.client.datacollection.DataCollectionItem;
import org.netxms.client.datacollection.DataCollectionObject;
import org.netxms.client.datacollection.DataCollectionTable;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.datacollection.views.DataCollectionView;
import org.xnap.commons.i18n.I18n;

/**
 * Helper class for handling modifications in data collection objects
 */
public class DataCollectionObjectEditor
{
   private final I18n i18n = LocalizationHelper.getI18n(DataCollectionObjectEditor.class);

	private DataCollectionObject object;
   private View view;
   private DataOrigin origin;
   private String metricName;
	private long sourceNode;
   private int retentionType;
   private String retentionTime;
   private int retentionPolicyId;
   private int sampleSaveInterval;
   private boolean storeChangesOnly;
	private Runnable timer;
	private Set<DataCollectionObjectListener> listeners = new HashSet<DataCollectionObjectListener>(); 
   private TableColumnEnumerator tableColumnEnumerator;

	/**
    * @param object data collection object to edit
    * @param view parent view for this editor
    */
   public DataCollectionObjectEditor(DataCollectionObject object, View view)
	{
		this.object = object;
      this.view = view;
      this.origin = object.getOrigin();
      this.metricName = object.getName();
      this.sourceNode = object.getSourceNode();
      this.retentionType = object.getRetentionType();
      this.retentionTime = object.getRetentionTime();
      this.retentionPolicyId = object.getRetentionPolicyId();
      this.sampleSaveInterval = (object instanceof DataCollectionItem) ? ((DataCollectionItem)object).getSampleSaveInterval() : 1;
      this.storeChangesOnly = (object instanceof DataCollectionItem) && ((DataCollectionItem)object).isStoreChangesOnly();
		timer = new Runnable() {
			@Override
			public void run()
			{
				doObjectModification();
			}
		};
	}
	
	/**
	 * Do object modification on server
	 */
	private void doObjectModification()
	{
      new Job(i18n.tr("Modify data collection object"), view) {
			@Override
         protected void run(IProgressMonitor monitor) throws Exception
			{
				final boolean isNewObj = object.isNewItem();
				synchronized(DataCollectionObjectEditor.this)
				{
				   long itemId = object.getOwner().modifyObject(object);
				   if(object.isNewItem())
				      object.setId(itemId);
				}
				runInUIThread(new Runnable() {
					@Override
					public void run()
					{
						Object data = object.getOwner().getUserData();
						if ((data != null) && (data instanceof DataCollectionView))
						{
	                  if (isNewObj)
	                  {
	                     ((DataCollectionView)data).setInput(object.getOwner().getItems());
	                  }
							((DataCollectionView)data).update(object);
						}
					}
				});
			}

			@Override
			protected String getErrorMessage()
			{
			   Object data = object.getOwner().getUserData();
            if ((data != null) && (data instanceof DataCollectionView))
            {
               ((DataCollectionView)data).refresh();
            }
            return i18n.tr("Cannot modify data collection object");
			}
		}.start();
	}

	/**
	 * Schedule object modification
	 */
	public void modify()
	{
		Display.getCurrent().timerExec(-1, timer);
		Display.getCurrent().timerExec(200, timer);
	}

	/**
	 * @param listener
	 */
	public void addListener(DataCollectionObjectListener listener)
	{
		listeners.add(listener);
	}

	/**
	 * @param listener
	 */
	public void removeListener(DataCollectionObjectListener listener)
	{
		listeners.remove(listener);
	}

	/**
	 * @param origin
	 * @param name
	 * @param description
	 * @param dataType
	 */
   public void fireOnSelectItemListeners(DataOrigin origin, String name, String description, DataType dataType)
	{
		for(DataCollectionObjectListener l : listeners)
			l.onSelectItem(origin, name, description, dataType);
	}

	/**
	 * @param origin
	 * @param name
	 * @param description
	 */
   public void fireOnSelectTableListeners(DataOrigin origin, String name, String description)
	{
		for(DataCollectionObjectListener l : listeners)
			l.onSelectTable(origin, name, description);
	}

	/**
	 * @return the object
	 */
	public DataCollectionObject getObject()
	{
		return object;
	}

	/**
	 * @return the object
	 */
	public DataCollectionItem getObjectAsItem()
	{
		return (DataCollectionItem)object;
	}

	/**
	 * @return the object
	 */
	public DataCollectionTable getObjectAsTable()
	{
		return (DataCollectionTable)object;
	}

   /**
    * Get table column enumerator currently associated with this editor.
    *
    * @return table column enumerator currently associated with this editor or null
    */
   public TableColumnEnumerator getTableColumnEnumerator()
   {
      return tableColumnEnumerator;
   }

   /**
    * Set new table column enumerator for this editor.
    *
    * @param enumerator new table column enumerator
    */
   public void setTableColumnEnumerator(TableColumnEnumerator enumerator)
   {
      this.tableColumnEnumerator = enumerator;
   }

   /**
    * @return the origin
    */
   public DataOrigin getOrigin()
   {
      return origin;
   }

   /**
    * @param origin the origin to set
    */
   public void setOrigin(DataOrigin origin)
   {
      this.origin = origin;
   }

   /**
    * @return the metricName
    */
   public String getMetricName()
   {
      return metricName;
   }

   /**
    * @param metricName the metricName to set
    */
   public void setMetricName(String metricName)
   {
      this.metricName = metricName;
   }

   /**
    * Sets temporary source node ID
    */
   public void setSourceNode(long nodeId)
   {
      sourceNode = nodeId;
   }
   
   /**
    * @return temporary source node ID
    */
   public long getSourceNode()
   {
      return sourceNode;
   }

   /**
    * Get retention type as currently selected in editor.
    *
    * @return retention type as currently selected in editor
    */
   public int getRetentionType()
   {
      return retentionType;
   }

   /**
    * Set retention type currently selected in editor.
    *
    * @param retentionType retention type currently selected in editor
    */
   public void setRetentionType(int retentionType)
   {
      this.retentionType = retentionType;
   }

   /**
    * Get custom retention time as currently entered in editor.
    *
    * @return custom retention time as currently entered in editor
    */
   public String getRetentionTime()
   {
      return retentionTime;
   }

   /**
    * Set custom retention time currently entered in editor.
    *
    * @param retentionTime custom retention time currently entered in editor
    */
   public void setRetentionTime(String retentionTime)
   {
      this.retentionTime = retentionTime;
   }

   /**
    * Get retention policy ID as currently selected in editor.
    *
    * @return retention policy ID as currently selected in editor
    */
   public int getRetentionPolicyId()
   {
      return retentionPolicyId;
   }

   /**
    * Set retention policy ID currently selected in editor.
    *
    * @param retentionPolicyId retention policy ID currently selected in editor
    */
   public void setRetentionPolicyId(int retentionPolicyId)
   {
      this.retentionPolicyId = retentionPolicyId;
   }

   /**
    * Get sample save interval as currently selected in editor.
    *
    * @return sample save interval as currently selected in editor
    */
   public int getSampleSaveInterval()
   {
      return sampleSaveInterval;
   }

   /**
    * Set sample save interval currently selected in editor.
    *
    * @param sampleSaveInterval sample save interval currently selected in editor
    */
   public void setSampleSaveInterval(int sampleSaveInterval)
   {
      this.sampleSaveInterval = sampleSaveInterval;
   }

   /**
    * Check if "save only changed values" option is currently selected in editor.
    *
    * @return true if "save only changed values" option is currently selected in editor
    */
   public boolean isStoreChangesOnly()
   {
      return storeChangesOnly;
   }

   /**
    * Set state of "save only changed values" option currently selected in editor.
    *
    * @param storeChangesOnly true if "save only changed values" option is currently selected in editor
    */
   public void setStoreChangesOnly(boolean storeChangesOnly)
   {
      this.storeChangesOnly = storeChangesOnly;
   }

   /**
    * Create DCI modification warning message. Returns message ready to display or null if message is not needed.
    * 
    * @param dco data collection object
    * @return warning message or null
    */
   public static String createModificationWarningMessage(DataCollectionObject dco)
   {
      I18n i18n = LocalizationHelper.getI18n(DataCollectionObjectEditor.class);
      String message = null;
      AbstractObject owner = Registry.getSession().findObjectById(dco.getNodeId());
      if ((owner != null) && ((owner.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_MODIFY) == 0))
      {
         message = i18n.tr("You do not have permission to modify this DCI\nAll changes will be discarded");
      }
      else if (dco.getTemplateId() == dco.getNodeId())
      {
         message = dco.isTemplateOverride() ?
               i18n.tr("This DCI was added by instance discovery\nLocal changes are protected by the override flag") :
               i18n.tr("This DCI was added by instance discovery\nAll local changes can be overwritten at any moment");
      }
      else if (dco.getTemplateId() != 0)
      {
         String warning = dco.isTemplateOverride() ? i18n.tr("Local changes are protected by the override flag") : i18n.tr("All local changes can be overwritten at any moment");
         AbstractObject object = Registry.getSession().findObjectById(dco.getTemplateId());
         if (object != null)
         {
            message = String.format(
                  (object.getObjectClass() == AbstractObject.OBJECT_CLUSTER) ?
                        i18n.tr("This DCI was added by cluster \"%s\"\n%s") :
                           i18n.tr("This DCI was added by template \"%s\"\n%s"),
                  object.getObjectName(), warning);
         }
         else
         {
            message = String.format(i18n.tr("This DCI was added by unknown object with ID %d\n%s"), dco.getTemplateId(), warning);
         }
      }
      return message;
   }
}
