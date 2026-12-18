/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2025 Raden Solutions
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
package org.netxms.client;

/**
 * Generic client library notifications
 */
public class SessionNotification
{
	// Common notification codes
	public static final int CONNECTION_BROKEN = 1;
   public static final int NEW_EVENTLOG_RECORD = 2;
	public static final int USER_DB_CHANGED = 3;
   public static final int OBJECT_CHANGED = 4;
   public static final int DEPLOYMENT_STATUS = 6;
   public static final int NEW_SYSLOG_RECORD = 7;
   public static final int NEW_SNMP_TRAP = 8;
   public static final int PACKAGE_DEPLOYMENT_JOB_CHANGED = 10;
   public static final int IMAGE_LIBRARY_CHANGED = 11;
   public static final int THRESHOLD_STATE_CHANGED = 12;
   public static final int SYSTEM_ACCESS_CHANGED = 13;
   public static final int AI_QUESTION = 14;
   public static final int AI_MESSAGE_CHANGED = 15;
   public static final int AI_TOOL_CALL = 16;
   public static final int OBJECT_DELETED = 99;

	public static final int NOTIFY_BASE = 1000;	// Base value for notifications used as subcode for NXC_EVENT_NOTIFICATION in C library
	public static final int SERVER_SHUTDOWN = 1001;
   public static final int RELOAD_EVENT_DB = 1002;
   public static final int ALARM_DELETED = 1003;
   public static final int NEW_ALARM = 1004;
   public static final int ALARM_CHANGED = 1005;
   public static final int ACTION_CREATED = 1006;
   public static final int ACTION_MODIFIED = 1007;
   public static final int ACTION_DELETED = 1008;
   public static final int OBJECT_TOOLS_CHANGED = 1009;
	public static final int DBCON_STATUS_CHANGED = 1010;
   public static final int ALARM_TERMINATED = 1011;
   public static final int PREDEFINED_GRAPHS_CHANGED = 1012;
   public static final int EVENT_TEMPLATE_MODIFIED = 1013;
   public static final int EVENT_TEMPLATE_DELETED = 1014;
   public static final int OBJECT_TOOL_DELETED = 1015;
   public static final int TRAP_CONFIGURATION_CREATED = 1016;
   public static final int TRAP_CONFIGURATION_MODIFIED = 1017;
   public static final int TRAP_CONFIGURATION_DELETED = 1018;
	public static final int MAPPING_TABLE_UPDATED = 1019;
	public static final int MAPPING_TABLE_DELETED = 1020;
   public static final int DCI_SUMMARY_TABLE_UPDATED = 1021;
   public static final int DCI_SUMMARY_TABLE_DELETED = 1022;
   public static final int DCI_CERTIFICATE_CHANGED = 1023;
   public static final int ALARM_STATUS_FLOW_CHANGED = 1024;
   public static final int FILE_LIST_CHANGED = 1025;
   public static final int FILE_MONITORING_FAILED = 1026;
   public static final int SESSION_KILLED = 1027;
   public static final int PREDEFINED_GRAPHS_DELETED = 1028;
   public static final int SCHEDULE_UPDATE = 1029;
   public static final int ALARM_CATEGORY_UPDATED = 1030;
   public static final int ALARM_CATEGORY_DELETED = 1031;
   public static final int MULTIPLE_ALARMS_TERMINATED = 1032;
   public static final int MULTIPLE_ALARMS_RESOLVED = 1033;
   public static final int FORCE_DCI_POLL = 1034;
   public static final int DCI_UPDATE = 1035;
   public static final int DCI_DELETE = 1036;
   public static final int DCI_STATE_CHANGE = 1037;
   public static final int OBJECTS_OUT_OF_SYNC = 1038;
   public static final int POLICY_MODIFIED = 1039;
   public static final int POLICY_DELETED = 1040;
   public static final int USER_AGENT_MESSAGE_CHANGED = 1041;
   public static final int NOTIFICATION_CHANNEL_CHANGED = 1042;
   public static final int PHYSICAL_LINK_UPDATE = 1043;
   public static final int COMMUNITIES_CONFIG_CHANGED = 1044;
   public static final int USM_CONFIG_CHANGED = 1045;
   public static final int PORTS_CONFIG_CHANGED = 1046;
   public static final int SECRET_CONFIG_CHANGED = 1047;
   public static final int OBJECT_CATEGORY_UPDATED = 1048;
   public static final int OBJECT_CATEGORY_DELETED = 1049;
   public static final int GEO_AREA_UPDATED = 1050;
   public static final int GEO_AREA_DELETED = 1051;
   public static final int OBJECTS_IN_SYNC = 1052;
   public static final int SSH_KEY_DATA_CHANGED = 1053;
   public static final int OBJECT_QUERY_UPDATED = 1054;
   public static final int OBJECT_QUERY_DELETED = 1055;
   public static final int TWO_FACTOR_AUTH_METHOD_CHANGED = 1056;
   public static final int BIZSVC_CHECK_MODIFIED = 1057;
   public static final int BIZSVC_CHECK_DELETED = 1058;
	public static final int MAINTENANCE_JOURNAL_UPDATED = 1059;
   public static final int SSH_CREDENTIALS_CHANGED = 1060;
   public static final int AGENT_TUNNEL_OPEN = 1061;
   public static final int AGENT_TUNNEL_CLOSED = 1062;
   public static final int AM_ATTRIBUTE_UPDATED = 1063;
   public static final int AM_ATTRIBUTE_DELETED = 1064;
   public static final int MIB_UPDATED = 1065;
   public static final int EVENT_FORWARDER_CHANGED = 1066;
   public static final int CHAT_BOT_CHANGED = 1067;
   public static final int EPP_RULES_CHANGED = 1068;   // subcode: chain ID whose rules changed
   public static final int EPP_CHAIN_UPDATED = 1069;   // subcode: ID of created or modified chain
   public static final int EPP_CHAIN_DELETED = 1070;   // subcode: ID of deleted chain
   public static final int OBJECT_RIGHTS_CHANGED = 1071;   // subcode: server rights generation
   public static final int COMPLIANCE_POLICY_CHANGED = 1072;
   public static final int ASSESSMENT_FINDINGS_CHANGED = 1073;   // subcode: object ID
   public static final int AI_CHAT_CHANGED = 1074;   // subcode: chat ID
   public static final int AI_CHAT_DELETED = 1075;   // subcode: chat ID
   public static final int ADVISORY_DATA_CHANGED = 1076;
   public static final int DCI_RETENTION_POLICY_CHANGED = 1077;   // subcode: ID of created or modified policy
   public static final int DCI_RETENTION_POLICY_DELETED = 1078;   // subcode: ID of deleted policy

	public static final int CUSTOM_MESSAGE = 2000;
   public static final int OBJECT_SYNC_COMPLETED = 2001;
   public static final int USER_DISCONNECT = 2002;
   public static final int RECONNECT_STARTED = 2003;
   public static final int RECONNECT_COMPLETED = 2004;
   public static final int RECONNECT_ATTEMPT_FAILED = 2005;
   public static final int INACTIVITY_TIMEOUT = 2006;
   public static final int OBJECT_SYNC_FAILED = 2007;

   // Reporting server notifications
   public static final int RS_RESULTS_MODIFIED = 3001;
   public static final int RS_DEFINITIONS_MODIFIED = 3002;

	// Subcodes for user database changes
	public static final int USER_DB_OBJECT_CREATED = 0;
	public static final int USER_DB_OBJECT_DELETED = 1;
	public static final int USER_DB_OBJECT_MODIFIED = 2;
   public static final int USER_DB_RELOADED = 3;

   // Subcodes for image library changes
   public static final int IMAGE_UPDATED = 201;
   public static final int IMAGE_DELETED = 202;

   protected static final int UPDATE_LISTENER_LIST = 32766;
   protected static final int STOP_PROCESSING_THREAD = 32767;

	protected int code;
	protected long subCode;
	protected Object object;

	/**
	 * @param code The notification code
	 * @param object The notification object
	 */
	public SessionNotification(int code, Object object)
	{
		this.code = code;
		this.subCode = 0;
		this.object = object;
	}

	/**
	 * @param code The notification code
	 * @param subCode The notification subcode
	 */
	public SessionNotification(int code, long subCode)
	{
		this.code = code;
		this.subCode = subCode;
		this.object = null;
	}

	/**
	 * @param code The notification code
	 * @param subCode The notification subcode
	 * @param object The notification object
	 */
	public SessionNotification(int code, long subCode, Object object)
	{
		this.code = code;
		this.subCode = subCode;
		this.object = object;
	}

	/**
	 * @param code The notification code
	 */
	public SessionNotification(int code)
	{
		this.code = code;
		this.subCode = 0;
		this.object = null;
	}

	/**
	 * @return Notification's code
	 */
	public final int getCode()
	{
		return code;
	}

	/**
	 * @return Notification's subcode
	 */
	public final long getSubCode()
	{
		return subCode;
	}

	/**
	 * @return Object associated with notification
	 */
	public final Object getObject()
	{
		return object;
	}
}
