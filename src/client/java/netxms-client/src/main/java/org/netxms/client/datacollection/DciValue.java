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
package org.netxms.client.datacollection;

import java.util.Date;
import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.AnomalyType;
import org.netxms.client.constants.DataCollectionError;
import org.netxms.client.constants.DataCollectionObjectStatus;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.DataType;
import org.netxms.client.constants.Severity;

/**
 * DCI value
 */
public abstract class DciValue
{
   final public static int MULTIPLIERS_DEFAULT = 0;
   final public static int MULTIPLIERS_YES = 1;
   final public static int MULTIPLIERS_NO = 2;

   // Problems with training of anomaly detection model
   final public static int ANOMALY_TRAINING_NO_STORAGE      = 0x0001;  // collected values are not stored, model cannot be trained
   final public static int ANOMALY_TRAINING_READ_ERROR      = 0x0002;  // collected values cannot be read, model was not trained
   final public static int ANOMALY_TRAINING_SPARSE_SAMPLES  = 0x0004;  // not every collected value is stored, detection is less accurate
   final public static int ANOMALY_TRAINING_SHORT_RETENTION = 0x0008;  // retention time is shorter than training range, detection is less accurate
   final public static int ANOMALY_TRAINING_CHANGES_ONLY    = 0x0010;  // only changed values are stored, model cannot be trained
   final public static int ANOMALY_TRAINING_INSUFFICIENT_HISTORY = 0x0020;  // available history has less days with data than required, model stays in learning state

	protected long id;					// DCI id
	protected long nodeId;				// related node object id
   protected long templateDciId; // related template DCI ID
   protected long templateId; // related template ID (owner ID for instance discovery DCIs)
   protected long relatedObject; // related object ID
	protected String name;				// name
	protected String description;	// description
	protected String value;			// value
   protected String userTag;
   protected String comments;
   protected DataOrigin source;  // data source (agent, SNMP, etc.)
	protected DataType dataType;
   protected DataCollectionObjectStatus status;
   protected int errorCount;
   protected DataCollectionError lastCollectionError = DataCollectionError.SUCCESS;
   protected int dcObjectType; // Data collection object type (item, table, etc.)
   protected Date timestamp;
   protected Threshold activeThreshold;
   protected int flags;
   protected MeasurementUnit measurementUnit;
   protected int multiplier;
   protected boolean noValueObject;
   protected boolean anomalyDetected;
   protected AnomalyType anomalyType = AnomalyType.NONE;
   protected boolean anomalyModelLearning;
   protected boolean anomalyRateMode;
   protected int anomalyTrainingIssues;
   protected Double anomalyScore;
   protected Double anomalyExpectedLow;
   protected Double anomalyExpectedHigh;
   protected long thresholdDisableEndTime;
   protected int mappingTableId;

   /**
    * Factory method to create correct DciValue subclass from NXCP message.
    * 
    * @param msg NXCP message
    * @param base Base variable ID for value object
    * @return DciValue object
    */
	public static DciValue createFromMessage(NXCPMessage msg, long base)
	{
		int type = msg.getFieldAsInt32(base + 10);
		switch(type)
		{
			case DataCollectionObject.DCO_TYPE_ITEM:
				return new SimpleDciValue(msg, base);
			case DataCollectionObject.DCO_TYPE_TABLE:
				return new TableDciValue(msg, base);
			default:
				return null;
		}
	}

	/**
	 * Simple constructor for DciValue
	 */
	protected DciValue()
   {
   }

	/**
	 * Constructor for creating DciValue from NXCP message
	 * 
	 * @param msg NXCP message
	 * @param base Base field ID for value object
	 */
	protected DciValue(NXCPMessage msg, long base)
	{
		long fieldId = base;

      nodeId = msg.getFieldAsInt64(fieldId++);
		id = msg.getFieldAsInt64(fieldId++);
		name = msg.getFieldAsString(fieldId++);
      flags = msg.getFieldAsInt32(fieldId++);
		description = msg.getFieldAsString(fieldId++);
      source = DataOrigin.getByValue(msg.getFieldAsInt32(fieldId++));
		dataType = DataType.getByValue(msg.getFieldAsInt32(fieldId++));
		value = msg.getFieldAsString(fieldId++);
      timestamp = msg.getFieldAsTimestamp(fieldId++);
      status = DataCollectionObjectStatus.getByValue(msg.getFieldAsInt32(fieldId++));
		dcObjectType = msg.getFieldAsInt32(fieldId++);
		errorCount = msg.getFieldAsInt32(fieldId++);
		templateDciId = msg.getFieldAsInt64(fieldId++);
      measurementUnit = new MeasurementUnit(msg, fieldId++);
      multiplier = msg.getFieldAsInt32(fieldId++);
      noValueObject = msg.getFieldAsBoolean(fieldId++);
      comments = msg.getFieldAsString(fieldId++);
      anomalyDetected = msg.getFieldAsBoolean(fieldId++);
      userTag = msg.getFieldAsString(fieldId++);
      thresholdDisableEndTime = msg.getFieldAsInt64(fieldId++);
      mappingTableId = msg.getFieldAsInt32(fieldId++);
      lastCollectionError = DataCollectionError.getByValue(msg.getFieldAsInt32(fieldId++));
		if (msg.getFieldAsBoolean(fieldId++))
			activeThreshold = new Threshold(msg, fieldId);
		else
			activeThreshold = null;

      // Anomaly detection state is at fixed offsets and present only if anomaly detection is enabled for DCI
      anomalyType = AnomalyType.getByValue(msg.getFieldAsInt32(base + 39));
      if (msg.isFieldPresent(base + 40))
      {
         anomalyScore = msg.getFieldAsDouble(base + 40);
         anomalyExpectedLow = msg.getFieldAsDouble(base + 41);
         anomalyExpectedHigh = msg.getFieldAsDouble(base + 42);
      }
      anomalyModelLearning = msg.getFieldAsBoolean(base + 43);
      anomalyRateMode = msg.getFieldAsBoolean(base + 44);

      templateId = msg.getFieldAsInt64(base + 45);
      relatedObject = msg.getFieldAsInt64(base + 46);
      anomalyTrainingIssues = msg.getFieldAsInt32(base + 47);
	}

   /**
    * Get data formatter for this DCI value.
    * 
    * @return data formatter
    */
   public DataFormatter createDataFormatter()
   {
      return new DataFormatter(this);
   }

   /**
    * @param timeFormatter
    * @param useMultipliers
    * @return
    */
   public String getFormattedValue(boolean useMultipliers, TimeFormatter timeFormatter)
   {
      return createDataFormatter().setDefaultForMultipliers(useMultipliers).format(value, timeFormatter);
   }

   /**
    * @param formatString
    * @param timeFormatter
    * @return
    */
   public Object getFormattedValue(String formatString, TimeFormatter timeFormatter)
   {
      return createDataFormatter().setFormatString(formatString).format(value, timeFormatter);
   }

	/**
	 * @return the id
	 */
	public long getId()
	{
		return id;
	}

	/**
	 * @return the name
	 */
	public String getName()
	{
		return name.isEmpty() ? "[" + getId() + "]" : name;
	}

	/**
    * Get DCi description.
    *
    * @return DCI description
    */
	public String getDescription()
	{
		return description;
	}

	/**
    * Get current (last collected) DCI value.
    *
    * @return current DCI value
    */
	public String getValue()
	{
		return value;
	}

	/**
    * @return the userTag
    */
   public String getUserTag()
   {
      return userTag;
   }

   /**
    * Get DCI comments.
    *
    * @return DCI comments
    */
   public String getComments()
   {
      return comments;
   }

   /**
    * @return the source
    */
   public DataOrigin getSource()
	{
		return source;
	}

	/**
	 * @return the dataType
	 */
	public DataType getDataType()
	{
		return dataType;
	}

	/**
	 * @return the status
	 */
   public DataCollectionObjectStatus getStatus()
	{
		return status;
	}

	/**
	 * @return the timestamp
	 */
	public Date getTimestamp()
	{
		return timestamp;
	}

	/**
	 * @return the nodeId
	 */
	public long getNodeId()
	{
		return nodeId;
	}

	/**
	 * @return the activeThreshold
	 */
	public Threshold getActiveThreshold()
	{
		return activeThreshold;
	}

	/**
	 * @return the dcObjectType
	 */
	public int getDcObjectType()
	{
		return dcObjectType;
	}

	/**
	 * @return the errorCount
	 */
	public int getErrorCount()
	{
		return errorCount;
	}

   /**
    * Get reason of the last data collection error. Meaningful only if error count is not 0.
    *
    * @return reason of the last data collection error
    */
   public DataCollectionError getLastCollectionError()
   {
      return lastCollectionError;
   }

	/**
	 * @return the templateDciId
	 */
	public final long getTemplateDciId()
	{
		return templateDciId;
	}

   /**
    * Get ID of the template this DCI was created from. For DCIs created by instance discovery this is the ID of DCI owner.
    *
    * @return template ID or 0 if DCI was not created from template or by instance discovery
    */
   public final long getTemplateId()
   {
      return templateId;
   }

   /**
    * Get ID of related object.
    *
    * @return ID of related object or 0
    */
   public final long getRelatedObject()
   {
      return relatedObject;
   }

   /**
    * Check if DCI is in error state (disabled, unsupported, or has polling errors).
    *
    * @return true if DCI is in error state
    */
   public boolean isDataCollectionError()
   {
      return (status != DataCollectionObjectStatus.ACTIVE) || (errorCount > 0);
   }

   /**
    * Get severity of active threshold
    * 
    * @return severity of active threshold or NORMAL if there are no active thresholds
    */
   public Severity getThresholdSeverity()
   {
      return (activeThreshold != null) ? activeThreshold.getCurrentSeverity() : Severity.NORMAL;
   }

   /**
    * @return the flags
    */
   public int getFlags()
   {
      return flags;
   }
   
   /**
    * Get multipliers selection.
    * 
    * @return multiplier usage mode (DEFAULT, YES, or NO)
    */
   public int getMultipliersSelection()
   {
      return (int)((flags & DataCollectionItem.DCF_MULTIPLIERS_MASK) >> 16);
   }
   
   /**
    * @return the mostCriticalSeverity
    */
   public Severity getMostCriticalSeverity()
   {
      return getThresholdSeverity();
   }
   
   /**
    * @return the unitName
    */
   public MeasurementUnit getMeasurementUnit()
   {
      return measurementUnit;
   }

   /**
    * @return the multiplier
    */
   public int getMultiplier()
   {
      return multiplier;
   }

   /**
    * @return the noValueObject
    */
   public boolean isNoValueObject()
   {
      return noValueObject;
   }

   /**
    * @return the anomalyDetected
    */
   public boolean isAnomalyDetected()
   {
      return anomalyDetected;
   }

   /**
    * Get type of anomaly detected in most recent value.
    *
    * @return type of anomaly detected in most recent value (NONE if there is no anomaly or anomaly detection is not enabled)
    */
   public AnomalyType getAnomalyType()
   {
      return anomalyType;
   }

   /**
    * Check if anomaly detection model for this DCI is still learning (does not have enough data to score values).
    *
    * @return true if anomaly detection model is still learning
    */
   public boolean isAnomalyModelLearning()
   {
      return anomalyModelLearning;
   }

   /**
    * Get problems with training of anomaly detection model for this DCI.
    *
    * @return bit mask of ANOMALY_TRAINING_* constants (0 if there are no problems or anomaly detection is not enabled)
    */
   public int getAnomalyTrainingIssues()
   {
      return anomalyTrainingIssues;
   }

   /**
    * Check if anomaly detection model for this DCI cannot be trained (collected values are not stored, only changed values are
    * stored, or stored values cannot be read).
    *
    * @return true if anomaly detection model cannot be trained
    */
   public boolean isAnomalyTrainingImpossible()
   {
      return (anomalyTrainingIssues & (ANOMALY_TRAINING_NO_STORAGE | ANOMALY_TRAINING_READ_ERROR | ANOMALY_TRAINING_CHANGES_ONLY)) != 0;
   }

   /**
    * Check if anomaly detection for this DCI works on rate of change instead of collected value. In that case expected range
    * is range for rate of change per second.
    *
    * @return true if anomaly detection works on rate of change
    */
   public boolean isAnomalyRateMode()
   {
      return anomalyRateMode;
   }

   /**
    * Get anomaly score of most recent value.
    *
    * @return anomaly score of most recent value or null if value was not scored
    */
   public Double getAnomalyScore()
   {
      return anomalyScore;
   }

   /**
    * Get lower bound of range expected by anomaly detection model for most recent value.
    *
    * @return lower bound of expected range or null if value was not scored
    */
   public Double getAnomalyExpectedLow()
   {
      return anomalyExpectedLow;
   }

   /**
    * Get upper bound of range expected by anomaly detection model for most recent value.
    *
    * @return upper bound of expected range or null if value was not scored
    */
   public Double getAnomalyExpectedHigh()
   {
      return anomalyExpectedHigh;
   }

   /**
    * Get time until which threshold processing is disabled for this DCI. Value of 0 means that threshold processing is enabled.
    * Value of -1 means that threshold processing is disabled permanently.
    *
    * @return the thresholdDisableEndTime time in seconds since epoch until which threshold processing is disabled
    */
   public long getThresholdDisableEndTime()
   {
      return thresholdDisableEndTime;
   }

   /**
    * Get ID of the mapping table used to translate the raw value into a display value.
    *
    * @return mapping table ID, or 0 if no mapping is configured
    */
   public int getMappingTableId()
   {
      return mappingTableId;
   }

   /**
    * @see java.lang.Object#toString()
    */
   @Override
   public String toString()
   {
      return "DciValue [id=" + id + ", nodeId=" + nodeId + ", templateDciId=" + templateDciId + ", name=" + name + ", description=" + description + ", value=" + value + ", userTag=" + userTag +
            ", comments=" + comments + ", source=" + source + ", dataType=" + dataType + ", status=" + status + ", errorCount=" + errorCount + ", dcObjectType=" + dcObjectType + ", timestamp=" +
            timestamp + ", activeThreshold=" + activeThreshold + ", flags=" + flags + ", measurementUnit=" + measurementUnit + ", multiplier=" + multiplier + ", noValueObject=" + noValueObject +
            ", anomalyDetected=" + anomalyDetected + ", thresholdDisableEndTime=" + thresholdDisableEndTime + ", mappingTableId=" + mappingTableId + "]";
   }
}
