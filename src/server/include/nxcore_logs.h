/* 
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: nxcore_logs.h
**
**/

#ifndef _nxcore_logs_h_
#define _nxcore_logs_h_

#include <functional>

#define MAX_COLUMN_NAME_LEN    64

/**
 * Column types
 */
#define LC_TEXT               0
#define LC_SEVERITY           1
#define LC_OBJECT_ID          2
#define LC_USER_ID            3
#define LC_EVENT_CODE         4
#define LC_TIMESTAMP          5
#define LC_INTEGER            6
#define LC_ALARM_STATE        7
#define LC_ALARM_HD_STATE     8
#define LC_ZONE_UIN           9
#define LC_EVENT_ORIGIN       10
#define LC_TEXT_DETAILS       11
#define LC_JSON_DETAILS       12
#define LC_COMPLETION_STATUS  13
#define LC_ACTION_CODE        14
#define LC_ATM_TXN_CODE       15
#define LC_ASSET_OPERATION    16
#define LC_DEPLOYMENT_STATUS  17
#define LC_AI_TASK_STATUS     18
#define LC_MAC_ADDRESS        19
#define LC_CONNECTION_EVENT   20
#define LC_TIMESTAMP_MS       21
#define LC_AI_OP_EXEC_STATUS  22
#define LC_OBSERVATION_STATE  23
#define LC_ATM_TXN_OUTCOME    24
#define LC_ATM_TXN_ENTRY_MODE 25

/**
 * Column filter types
 */
#define FILTER_EQUALS         0
#define FILTER_RANGE          1
#define FILTER_SET            2
#define FILTER_LIKE           3
#define FILTER_LESS           4
#define FILTER_GREATER        5
#define FILTER_CHILDOF        6
#define FILTER_RELATIVE       7  /* "within last N units" relative to current server time */
#define FILTER_CURRENT_PERIOD 8  /* calendar period (today, this week, etc.) in client time zone */

/**
 * Time units for FILTER_RELATIVE (must match org.netxms.client.constants.TimeUnit)
 */
#define TIME_UNIT_MINUTE   0
#define TIME_UNIT_HOUR     1
#define TIME_UNIT_DAY      2
#define TIME_UNIT_WEEK     3

/**
 * Calendar periods for FILTER_CURRENT_PERIOD (must match org.netxms.client.constants.CalendarPeriod)
 */
#define CALENDAR_PERIOD_TODAY      0
#define CALENDAR_PERIOD_YESTERDAY  1
#define CALENDAR_PERIOD_THIS_WEEK  2
#define CALENDAR_PERIOD_THIS_MONTH 3

/**
 * Filter set operations
 */
#define SET_OPERATION_AND  0
#define SET_OPERATION_OR   1

/**
 * Log column flags
 */
#define LCF_TSDB_TIMESTAMPTZ     0x0001   /* Column is of timestamptz data type in TimescaleDB */
#define LCF_CHAR_COLUMN          0x0002   /* Column is of char type */
#define LCF_RECORD_ID            0x0004   /* Column is a sequential record ID */
#define LCF_INCLUDE_IN_DETAILS   0x0008   /* Column should be sent as part of log record details */
#define LCF_SYNC_OBJECTS         0x0010   /* Client should synchronize referenced objects */
#define LCF_ANY_OBJECT_CLASS     0x0020   /* Object ID column may reference any object class (not just event sources) */

/**
 * Log column definition structure
 */
struct LOG_COLUMN
{
	const wchar_t *name;
	const wchar_t *description;
	int type;
	uint32_t flags;
};

/**
 * Log definition structure
 */
struct NXCORE_LOG
{
	const wchar_t *name;
	const wchar_t *table;
	const wchar_t *idColumn;
	const wchar_t *relatedObjectIdColumn;
	uint64_t requiredAccess;
	const char *aiDescription;    // AI context description (UTF-8)
	LOG_COLUMN columns[32];
};

/**
 * Ordering column information
 */
struct OrderingColumn
{
   wchar_t name[MAX_COLUMN_NAME_LEN];
	bool descending;
};

class LogHandle;

/**
 * Column filter
 */
class NXCORE_EXPORTABLE ColumnFilter
{
private:
   int m_varCount;   // Number of variables read from NXCP message during construction
   int m_type;
   wchar_t *m_column;
   int m_columnType;
   uint32_t m_columnFlags;
   bool m_negated;
   bool m_valid;
	union t_ColumnFilterValue
	{
		int64_t numericValue;   // numeric value for <, >, and = operations
		wchar_t text[2];        // value for = operation on char columns (LCF_CHAR_COLUMN), empty if client value is not a single character
		struct
		{
		   int64_t start;
		   int64_t end;
		} range;
		TCHAR *like;
		struct
		{
			int operation;
			int count;
			ColumnFilter **filters;
		} set;
		struct
		{
			int32_t value;   // number of units
			int unit;        // TIME_UNIT_*
		} relative;
		struct
		{
			int period;         // CALENDAR_PERIOD_*
			int32_t tzOffset;   // client UTC offset in seconds (east of UTC), resolved at query send time
		} currentPeriod;
	} m_value;

	void setColumn(const wchar_t *column, LogHandle *log);
	bool readNumericValue(json_t *json, const char *tag, int64_t *value);
	bool setCharValue(int64_t value);
	bool setCharValue(const char *value);

public:
	ColumnFilter(const NXCPMessage& msg, const wchar_t *column, uint32_t baseId, LogHandle *log);
	ColumnFilter(json_t *json, const wchar_t *column, LogHandle *log);
	~ColumnFilter();

	int getVariableCount() const { return m_varCount; }
	bool isValid() const { return m_valid; }

	StringBuffer generateSql();
};

/**
 * Log filter
 */
class NXCORE_EXPORTABLE LogFilter
{
private:
   int m_numColumnFilters;
   ColumnFilter **m_columnFilters;
   int m_numOrderingColumns;
   OrderingColumn *m_orderingColumns;
   bool m_valid;

public:
   LogFilter(const NXCPMessage& msg, LogHandle *log);
   LogFilter(json_t *json, LogHandle *log);
   ~LogFilter();

   bool isValid() const
   {
      return m_valid;
   }

   StringBuffer buildOrderClause();

   int getNumColumnFilter() const
   {
      return m_numColumnFilters;
   }

   ColumnFilter *getColumnFilter(int offset)
   {
      return m_columnFilters[offset];
   }

   int getNumOrderingColumns() const
   {
      return m_numOrderingColumns;
   }
};

/**
 * Log handle - object used to access log
 */
class NXCORE_EXPORTABLE LogHandle
{
private:
   const NXCORE_LOG *m_log;
   LogFilter *m_filter;
   Mutex m_mutex;
   StringBuffer m_queryColumns;
   uint32_t m_rowCountLimit;
   int64_t m_maxRecordId;
   DB_RESULT m_resultSet;

   void buildQueryColumnList();
   bool isObjectAccessRestricted(uint32_t userId) const;
   StringBuffer buildObjectAccessConstraint(uint32_t userId);
   void deleteQueryResults();
   bool queryInternal(int64_t *rowCount, uint32_t userId);
   Table *createTable();
   json_t *createRecordFromDBResult(DB_RESULT hResult, int row, bool includeDetailColumns);

public:
   LogHandle(const NXCORE_LOG *log);
   ~LogHandle();

   void lock() { m_mutex.lock(); }
   void release() { m_mutex.unlock(); }

   bool query(LogFilter *filter, int64_t *rowCount, uint32_t userId);
   StringBuffer buildQuerySql(LogFilter *filter, int64_t maxRecordId, uint32_t userId);
   Table *getData(int64_t startRow, int64_t numRows, bool refresh, uint32_t userId);
   void getRecordDetails(int64_t recordId, uint32_t userId, NXCPMessage *msg);
   void getColumnInfo(NXCPMessage *msg);
   const LOG_COLUMN *getColumnDefinition(const TCHAR *name) const;

   json_t *getColumnInfoAsJson() const;
   StringBuffer buildPagedQuerySql(LogFilter *filter, int64_t offset, int64_t limit, uint32_t userId);
   json_t *queryAsJson(LogFilter *filter, int64_t offset, int64_t limit, uint32_t userId);
   uint32_t getRecordAsJson(int64_t recordId, uint32_t userId, json_t **record);
};

// API functions
int32_t OpenLog(const wchar_t *name, ClientSession *session, uint32_t *rcc);
uint32_t CloseLog(ClientSession *session, int32_t logHandle);
void CloseAllLogsForSession(session_id_t sessionId);
shared_ptr<LogHandle> AcquireLogHandleObject(ClientSession *session, int32_t logHandle);
const NXCORE_LOG NXCORE_EXPORTABLE *FindLogDefinition(const wchar_t *name);
void NXCORE_EXPORTABLE EnumerateLogDefinitions(std::function<void(const NXCORE_LOG*)> callback);
const char NXCORE_EXPORTABLE *LogColumnTypeName(int type);

#endif
