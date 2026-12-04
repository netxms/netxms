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
package org.netxms.nxmc.modules.datacollection.views.helpers;

import org.eclipse.jface.viewers.ITableColorProvider;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Image;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.AnomalyType;
import org.netxms.client.constants.DataCollectionError;
import org.netxms.client.constants.DataCollectionObjectStatus;
import org.netxms.client.constants.DataType;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.constants.Severity;
import org.netxms.client.datacollection.DataCollectionObject;
import org.netxms.client.datacollection.DataFormatter;
import org.netxms.client.datacollection.DciValue;
import org.netxms.client.datacollection.Threshold;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.widgets.SortableViewer;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.datacollection.DciValueFormatter;
import org.netxms.nxmc.modules.datacollection.propertypages.Thresholds;
import org.netxms.nxmc.modules.datacollection.views.BaseDataCollectionView;
import org.netxms.nxmc.modules.datacollection.widgets.helpers.DataCollectionDisplayInfo;
import org.netxms.nxmc.modules.datacollection.widgets.helpers.ThresholdLabelProvider;
import org.netxms.nxmc.modules.objects.widgets.helpers.BaseObjectLabelProvider;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.xnap.commons.i18n.I18n;

/**
 * Label provider for last values view
 */
public class LastValuesLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
{
   private final I18n i18n = LocalizationHelper.getI18n(LastValuesLabelProvider.class);

	private Image[] stateImages = new Image[3];
   private Image groupImage;
	private boolean useMultipliers = true;
	private boolean showErrors = true;
	private ThresholdLabelProvider thresholdLabelProvider;
   private BaseObjectLabelProvider objectLabelProvider;
   private NXCSession session;
   private SortableViewer viewer;

	/**
	 * Default constructor 
	 */
	public LastValuesLabelProvider(SortableViewer viewer)
	{
		super();

      this.viewer = viewer;

      stateImages[0] = ResourceManager.getImageDescriptor("icons/dci/active.gif").createImage();
      stateImages[1] = ResourceManager.getImageDescriptor("icons/dci/disabled.gif").createImage();
      stateImages[2] = ResourceManager.getImageDescriptor("icons/dci/unsupported.gif").createImage();
      groupImage = ResourceManager.getImageDescriptor("icons/folder.png").createImage();

		thresholdLabelProvider = new ThresholdLabelProvider();
      objectLabelProvider = new BaseObjectLabelProvider();
      session = Registry.getSession();
	}

   /**
    * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
    */
	@Override
	public Image getColumnImage(Object element, int columnIndex)
	{
      // Group is shown in first column, which also holds tree expander
      if (element instanceof DciGroup)
         return (columnIndex == 0) ? groupImage : null;

		switch(viewer.getColumnId(columnIndex))
		{
         case BaseDataCollectionView.LV_COLUMN_OWNER:
            AbstractObject object = session.findObjectById(((DciValue)element).getNodeId());
            return (object != null) ? objectLabelProvider.getImage(object) : null;
         case BaseDataCollectionView.LV_COLUMN_DESCRIPTION:
            return stateImages[((DciValue)element).getStatus().getValue()];
			case BaseDataCollectionView.LV_COLUMN_THRESHOLD:
            if (((DciValue)element).getThresholdDisableEndTime() != 0)
               return StatusDisplayInfo.getStatusImage(ObjectStatus.UNMANAGED);
				Threshold threshold = ((DciValue)element).getActiveThreshold();
				return (threshold != null) ? thresholdLabelProvider.getColumnImage(threshold, Thresholds.COLUMN_EVENT) : StatusDisplayInfo.getStatusImage(Severity.NORMAL);
		}
		return null;
	}

   /**
    * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
    */
	@Override
	public String getColumnText(Object element, int columnIndex)
	{
      if (element instanceof DciGroup)
         return getGroupColumnText((DciGroup)element, columnIndex);

	   DciValue dciValue = ((DciValue)element);
		switch(viewer.getColumnId(columnIndex))
		{
         case BaseDataCollectionView.LV_COLUMN_ANOMALY:
            return formatAnomalyState(dciValue);
         case BaseDataCollectionView.LV_COLUMN_COMMENTS:
            return dciValue.getComments().replace("\r", "").replace('\n', ' ');
         case BaseDataCollectionView.LV_COLUMN_DESCRIPTION:
            return dciValue.getDescription();
         case BaseDataCollectionView.LV_COLUMN_EVENT:
            return getEventName(dciValue);
         case BaseDataCollectionView.LV_COLUMN_ID:
            return Long.toString(dciValue.getId());
         case BaseDataCollectionView.LV_COLUMN_MESSAGE:
            return getEventMessage(dciValue);
         case BaseDataCollectionView.LV_COLUMN_OWNER:
            return session.getObjectNameWithAlias(dciValue.getNodeId());
         case BaseDataCollectionView.LV_COLUMN_TAG:
            return dciValue.getUserTag();
         case BaseDataCollectionView.LV_COLUMN_THRESHOLD:
            return formatThreshold(dciValue);
         case BaseDataCollectionView.LV_COLUMN_TIMESTAMP:
            if (dciValue.getTimestamp().getTime() <= 1000)
               return null;
            return DateFormatFactory.getDateTimeFormat().format(dciValue.getTimestamp());
			case BaseDataCollectionView.LV_COLUMN_VALUE:
				if (showErrors && dciValue.getErrorCount() > 0)
               return DataCollectionDisplayInfo.getErrorText(dciValue.getLastCollectionError());
				if (dciValue.getDcObjectType() == DataCollectionObject.DCO_TYPE_TABLE)
               return i18n.tr("<< TABLE >>");
            return DciValueFormatter.format(dciValue, useMultipliers, DateFormatFactory.getTimeFormatter());
		}
		return null;
	}

   /**
    * Get column text for group. Group name is shown in first column, which also holds tree expander.
    *
    * @param group group
    * @param columnIndex column index
    * @return column text
    */
   private String getGroupColumnText(DciGroup group, int columnIndex)
   {
      if (columnIndex == 0)
         return group.getName();
      if ((viewer.getColumnId(columnIndex) == BaseDataCollectionView.LV_COLUMN_ID) && (group.getObjectId() != 0))
         return Long.toString(group.getObjectId());
      return null;
   }

   /**
    * Format state of anomaly detection
    *
    * @param value DCI value to format anomaly detection state for
    * @return formatted anomaly detection state (empty string if anomaly detection is not enabled)
    */
   private String formatAnomalyState(DciValue value)
   {
      // Value can be out of hard bounds while model is learning
      if (value.isAnomalyModelLearning() && (value.getAnomalyType() == AnomalyType.NONE))
      {
         if ((value.getAnomalyTrainingIssues() & DciValue.ANOMALY_TRAINING_NO_STORAGE) != 0)
            return i18n.tr("Cannot learn (collected values are not stored)");
         if ((value.getAnomalyTrainingIssues() & DciValue.ANOMALY_TRAINING_CHANGES_ONLY) != 0)
            return i18n.tr("Cannot learn (only changed values are stored)");
         if ((value.getAnomalyTrainingIssues() & DciValue.ANOMALY_TRAINING_READ_ERROR) != 0)
            return i18n.tr("Cannot learn (collected values cannot be read)");
         if ((value.getAnomalyTrainingIssues() & DciValue.ANOMALY_TRAINING_INSUFFICIENT_HISTORY) != 0)
            return i18n.tr("Cannot learn (retained history is too short)");
         return i18n.tr("Learning");
      }

      String type;
      switch(value.getAnomalyType())
      {
         case DRIFT:
            type = i18n.tr("Level shift");
            break;
         case RANGE:
            type = i18n.tr("Out of expected range");
            break;
         case STEP:
            type = i18n.tr("Sudden change");
            break;
         default:
            type = null;
            break;
      }

      if ((value.getAnomalyExpectedLow() == null) || (value.getAnomalyExpectedHigh() == null))
         return (type != null) ? type : "";

      DataFormatter formatter = value.createDataFormatter().setDataType(DataType.FLOAT).setDefaultForMultipliers(useMultipliers);
      String low = formatter.format(Double.toString(value.getAnomalyExpectedLow()), DateFormatFactory.getTimeFormatter());
      String high = formatter.format(Double.toString(value.getAnomalyExpectedHigh()), DateFormatFactory.getTimeFormatter());
      String range = value.isAnomalyRateMode() ? i18n.tr("expected rate of change {0} .. {1} per second", low, high) : i18n.tr("expected {0} .. {1}", low, high);
      return (type != null) ? type + " (" + range + ")" : range;
   }

	/**
    * Format threshold
    * 
    * @param value DCI value to format threshold for
    * @return formatted threshold
    */
   private String formatThreshold(DciValue value)
	{
      if (value.getThresholdDisableEndTime() != 0)
      {
         if (value.getThresholdDisableEndTime() == -1)
            return i18n.tr("Disabled permanently");
         return i18n.tr("Disabled until {0}", DateFormatFactory.getDateTimeFormat().format(value.getThresholdDisableEndTime() * 1000));
      }
      Threshold threshold = value.getActiveThreshold();
      if (threshold == null)
         return i18n.tr("OK");
      if (value.getDcObjectType() == DataCollectionObject.DCO_TYPE_TABLE)
         return threshold.getValue(); // For table DCIs server sends pre-formatted condition in "value" field
      return thresholdLabelProvider.getColumnText(threshold, Thresholds.COLUMN_OPERATION);
	}

   /**
    * Get threshold activation event name.
    *
    * @param value DCI value
    * @return threshold activation event name or empty string
    */
   public String getEventName(DciValue value)
   {
      Threshold threshold = value.getActiveThreshold();
      if (threshold == null)
         return "";
      return session.getEventName(threshold.getFireEvent());
   }

   /**
    * Get threshold activation event message.
    *
    * @param value DCI value
    * @return threshold activation event message or empty string
    */
   public String getEventMessage(DciValue value)
   {
      Threshold threshold = value.getActiveThreshold();
      return (threshold != null) ? threshold.getLastEventMessage() : "";
   }

   /**
    * @see org.eclipse.jface.viewers.IBaseLabelProvider#dispose()
    */
	@Override
	public void dispose()
	{
		for(int i = 0; i < stateImages.length; i++)
			stateImages[i].dispose();
      groupImage.dispose();
		thresholdLabelProvider.dispose();
      objectLabelProvider.dispose();
		super.dispose();
	}

	/**
	 * @return the useMultipliers
	 */
	public boolean areMultipliersUsed()
	{
		return useMultipliers;
	}

	/**
	 * @param useMultipliers the useMultipliers to set
	 */
	public void setUseMultipliers(boolean useMultipliers)
	{
		this.useMultipliers = useMultipliers;
	}

   /**
    * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
    */
	@Override
	public Color getForeground(Object element, int columnIndex)
	{
      if (element instanceof DciGroup)
         return null;
      if (((DciValue)element).getStatus() == DataCollectionObjectStatus.DISABLED)
			return StatusDisplayInfo.getStatusTextColor(ObjectStatus.UNMANAGED);
      if (showErrors && (((DciValue)element).getErrorCount() > 0))
         return StatusDisplayInfo.getStatusTextColor((((DciValue)element).getLastCollectionError() == DataCollectionError.INVALID_DATA) ? ObjectStatus.MAJOR : ObjectStatus.CRITICAL);
      if (((DciValue)element).isAnomalyDetected())
         return StatusDisplayInfo.getStatusTextColor(ObjectStatus.MAJOR);
		return null;
	}

   /**
    * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
    */
	@Override
	public Color getBackground(Object element, int columnIndex)
	{
		return null;
	}

	/**
	 * @return the showErrors
	 */
	public boolean isShowErrors()
	{
		return showErrors;
	}

	/**
	 * @param showErrors the showErrors to set
	 */
	public void setShowErrors(boolean showErrors)
	{
		this.showErrors = showErrors;
	}
}
