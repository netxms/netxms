MODULE = webapi

pkgdata_DATA = openapi.yaml

pkglib_LTLIBRARIES = webapi.la
webapi_la_SOURCES = 2fa.cpp actions.cpp agent_policies.cpp agent_tunnels.cpp ai.cpp ai_memory.cpp ai_messages.cpp ai_operators.cpp alarm_categories.cpp alarms.cpp asset_management.cpp background_tasks.cpp business_services.cpp chassis.cpp chat_bots.cpp cloud_connectors.cpp conn_history.cpp data_export.cpp datacoll.cpp dcst.cpp device_backup.cpp epp.cpp event_forwarders.cpp events.cpp find.cpp geoareas.cpp grafana.cpp images.cpp incidents.cpp info.cpp inventory.cpp kpi.cpp log_parsers.cpp logs.cpp main.cpp mapping_tables.cpp mobile_devices.cpp notifications.cpp object_categories.cpp object_changes.cpp object_collections.cpp object_dashboard.cpp object_dc_container_config.cpp object_dci.cpp object_helpers.cpp object_networkmap.cpp object_node_config.cpp object_poll.cpp object_properties.cpp objects.cpp objtools.cpp persistent_storage.cpp racks.cpp retention_policies.cpp rooms.cpp schedules.cpp script_execution.cpp scripts.cpp server_config.cpp server_console.cpp server_files.cpp snmp_mib.cpp snmp_traps.cpp snmp_walk.cpp ssh_terminal.cpp sshkeys.cpp tcpproxy.cpp topology.cpp traffic.cpp users.cpp websvc.cpp ws_output.cpp
webapi_la_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/src/server/include -I@top_srcdir@/build @MICROHTTPD_CPPFLAGS@
webapi_la_LDFLAGS = -module -avoid-version @MICROHTTPD_LDFLAGS@
webapi_la_LIBADD = ../../libnetxms/libnetxms.la ../../bacnet/libnxbacnet/libnxbacnet.la ../libnxsrv/libnxsrv.la ../core/libnxcore.la @MICROHTTPD_LIBS@

EXTRA_DIST = \
	object_helpers.h \
	openapi.yaml \
	webapi.h

install-exec-hook:
	if test "x`uname -s`" = "xAIX" ; then OBJECT_MODE=@OBJECT_MODE@ $(AR) x $(DESTDIR)$(pkglibdir)/$(MODULE).a $(DESTDIR)$(pkglibdir)/$(MODULE)@SHLIB_SUFFIX@ ; rm -f $(DESTDIR)$(pkglibdir)/$(MODULE).a ; fi
	mv -f $(DESTDIR)$(pkglibdir)/$(MODULE)@SHLIB_SUFFIX@ $(DESTDIR)$(pkglibdir)/$(MODULE).nxm
	rm -f $(DESTDIR)$(pkglibdir)/$(MODULE).la
