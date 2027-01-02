# Copyright (C) 2004 NetXMS Team <bugs@netxms.org>
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

bin_PROGRAMS = test-server
test_server_SOURCES = alarm_dbwriter.cpp ap_duplicates.cpp authtokens.cpp bizsvc_check.cpp correlation.cpp custom_attributes.cpp dci_aggregation.cpp dci_source.cpp dci_status.cpp dcithreshold.cpp delegate.cpp epp_filter.cpp event_forwarder.cpp firmware.cpp kpi_binding.cpp kpi_declarations.cpp kpi_engine.cpp kpi_gapmap.cpp kpi_ledger.cpp kpi_records.cpp kpi_snapshot.cpp kpi_surface.cpp lldp.cpp log_filter.cpp mobile_device_token.cpp nxsl_access.cpp nxsl_audit.cpp nxsl_create_dci.cpp nxsl_http.cpp nxsl_parents.cpp node_ip_change.cpp object_hierarchy.cpp package_log.cpp recommission.cpp retention_policies.cpp sample_attributes.cpp snmp_traps.cpp sshkeys.cpp subnet_binding.cpp test-server.cpp user_groups.cpp webapi_caching.cpp webapi_openapi.cpp websocket_shutdown.cpp well_known_ports.cpp
test_server_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/src/server/include -I../include -I@top_srcdir@/build @MICROHTTPD_CPPFLAGS@
test_server_LDFLAGS = @EXEC_LDFLAGS@ @MICROHTTPD_LDFLAGS@
test_server_LDADD = \
	@top_srcdir@/src/server/core/libnxcore.la \
	@top_srcdir@/src/server/libnxsrv/libnxsrv.la \
	@top_srcdir@/src/snmp/libnxsnmp/libnxsnmp.la \
	@top_srcdir@/src/bacnet/libnxbacnet/libnxbacnet.la \
	@top_srcdir@/src/ethernetip/libethernetip/libethernetip.la \
	@top_srcdir@/src/libnxsl/libnxsl.la \
	@top_srcdir@/src/libnxlp/libnxlp.la \
	@top_srcdir@/src/db/libnxdb/libnxdb.la \
	@top_srcdir@/src/agent/libnxagent/libnxagent.la \
	@top_srcdir@/src/libnetxms/libnetxms.la \
	@MICROHTTPD_LIBS@ @SERVER_LIBS@ @EXEC_LIBS@

if USE_INTERNAL_JANSSON
test_server_LDADD += @top_srcdir@/src/jansson/libnxjansson.la
else
test_server_LDADD += -ljansson
endif

test_server_SOURCES += file_delivery_policy.cpp object_save.cpp threshold_reload.cpp threshold_suspension.cpp

EXTRA_DIST = Makefile.w32 kpi_test_session.h
