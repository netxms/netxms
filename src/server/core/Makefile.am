 # vim:ts=3:sw=3

radiusdir=$(pkgdatadir)
radius_DATA = radius.dict

lib_LTLIBRARIES = libnxcore.la
libnxcore_la_SOURCES = 2fa.cpp abind_target.cpp accesspoint.cpp acl.cpp actions.cpp ad.cpp addrlist.cpp \
			admin.cpp agent.cpp agent_policy.cpp ai_chats.cpp ai_check_logic.cpp ai_core.cpp ai_memory.cpp ai_messages.cpp ai_operator.cpp ai_provider.cpp \
			ai_provider_anthropic.cpp ai_provider_mistral.cpp ai_provider_ollama.cpp ai_provider_openai.cpp ai_remote.cpp ai_tasks.cpp \
			anomaly_engine.cpp anomaly_profile.cpp alarm.cpp alarm_category.cpp asset.cpp \
			asset_management.cpp audit.cpp authtokens.cpp beacon.cpp bizservice.cpp \
			bizsvcbase.cpp bizsvccheck.cpp bizsvcproto.cpp cas_validator.cpp \
			ccy.cpp cdp.cpp cert.cpp chassis.cpp chatbot.cpp circuit.cpp client.cpp cloud_connector.cpp cloud_domain.cpp cluster.cpp collector.cpp cooling_zone.cpp \
			columnfilter.cpp condition.cpp config.cpp conn_history.cpp console.cpp container.cpp correlate.cpp dc_container.cpp \
			dashboard.cpp dataexport.cpp datacoll.cpp dbwrite.cpp dc_nxsl.cpp dcagg.cpp dci_data_query.cpp dci_recalc.cpp dcitem.cpp \
			dcithreshold.cpp dcivalue.cpp dcobject.cpp dcowner.cpp dcst.cpp \
			dctable.cpp dctarget.cpp dctcolumn.cpp dctthreshold.cpp debug.cpp devbackup.cpp devicecontext.cpp dhcp.cpp \
			devdb.cpp dfile_info.cpp discovery.cpp discovery_nxsl.cpp \
			download_task.cpp downtime.cpp ef.cpp ef_snmptrap.cpp eip.cpp entirenet.cpp epp.cpp \
			event_forwarder.cpp events.cpp \
			evproc.cpp export.cpp facility.cpp fdb.cpp filemonitoring.cpp ft.cpp geo_areas.cpp graph.cpp \
			ha.cpp hachannel.cpp hajournal.cpp halease.cpp hasync.cpp hash_index.cpp hdlink.cpp hk.cpp hwcomponent.cpp icmpscan.cpp \
			icmpstat.cpp id.cpp import.cpp import_legacy.cpp incident.cpp inaddr_index.cpp \
			index.cpp interface.cpp isc.cpp kpi_api.cpp kpi_binding.cpp kpi_catalog.cpp kpi_compose.cpp kpi_console.cpp kpi_declarations.cpp kpi_defsets.cpp kpi_derive.cpp kpi_digest.cpp kpi_engine.cpp kpi_gapmap.cpp kpi_json.cpp kpi_ledger.cpp kpi_methods.cpp kpi_parameters.cpp kpi_profile.cpp kpi_qualify.cpp kpi_records.cpp kpi_session.cpp kpi_snapshot.cpp layer2.cpp ldap.cpp lln.cpp \
			lldp.cpp localization.cpp logfilter.cpp loghandle.cpp logs.cpp macdb.cpp main.cpp \
			maint.cpp market.cpp mdconn.cpp mdsession.cpp mj.cpp mobile.cpp \
			modules.cpp mt.cpp ndd.cpp ndp.cpp netconf.cpp netinfo.cpp netmap.cpp netmap_content.cpp \
			netmap_element.cpp netmap_link.cpp netmap_objlist.cpp netobj.cpp \
			netsrv.cpp network_cred.cpp node.cpp notification_channel.cpp \
			np.cpp nxsl_classes.cpp nxsl_http.cpp nxslext.cpp object_categories.cpp observation_point.cpp \
			object_queries.cpp object_timeline.cpp objects.cpp objtools.cpp ospf.cpp otellog.cpp package.cpp \
			pds.cpp physical_link.cpp physical_placement.cpp poll.cpp pollable.cpp power_domain.cpp ps.cpp rack.cpp \
			radius.cpp reporting.cpp resource.cpp retention_policy.cpp room.cpp rootobj.cpp rt_dci_read.cpp sc_migration.cpp schedule.cpp script.cpp \
			search_query.cpp sensor.cpp server_stats.cpp session.cpp session_agent.cpp session_ai.cpp \
			session_alarms.cpp session_auth.cpp session_backup.cpp session_config.cpp session_dc.cpp \
			session_dc_data.cpp session_definitions.cpp session_events.cpp session_files.cpp \
			session_objects.cpp session_scripts.cpp session_tools.cpp session_topology.cpp skills.cpp \
			snmp.cpp snmpd.cpp snmptrap.cpp snmptrapd.cpp ssh.cpp sshkeys.cpp stp.cpp \
			subnet.cpp summary_email.cpp svg.cpp swpkg.cpp syncer.cpp syslog_tls.cpp syslogd.cpp template.cpp \
			tools.cpp topology_builder.cpp tracert.cpp traffic_connector.cpp traffic_hosts.cpp traffic_observer.cpp tunnel.cpp \
			ua_notification_item.cpp uniroot.cpp userdb.cpp userdb_objects.cpp \
			vnc.cpp vobject.cpp vpnconn.cpp vrrp.cpp watchdog.cpp \
			webapi.cpp webapi_auth.cpp webapi_context.cpp webapi_router.cpp webapi_tls.cpp \
			websvc.cpp winevent.cpp winperf.cpp wireless_domain.cpp zone.cpp
libnxcore_la_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/build -I@top_srcdir@/src/server/include -DNXCORE_EXPORTS \
	@MQTT_CPPFLAGS@ @LIBMODBUS_CPPFLAGS@ @MICROHTTPD_CPPFLAGS@
libnxcore_la_CXXFLAGS = -I@top_srcdir@/@CUSTOM_INCLUDE@
libnxcore_la_LDFLAGS = -version-info $(NETXMS_LIBRARY_VERSION) @MQTT_LDFLAGS@ @LIBMODBUS_LDFLAGS@ @MICROHTTPD_LDFLAGS@
libnxcore_la_LIBADD = \
	../libnxsrv/libnxsrv.la \
	../../snmp/libnxsnmp/libnxsnmp.la \
	../../bacnet/libnxbacnet/libnxbacnet.la \
	../../ethernetip/libethernetip/libethernetip.la \
	../../libnxnetconf/libnxnetconf.la \
	../../libnxlp/libnxlp.la \
	../../db/libnxdb/libnxdb.la \
	../../libnxsl/libnxsl.la \
	../../agent/libnxagent/libnxagent.la \
	../../libnetxms/libnetxms.la \
	 @MICROHTTPD_LIBS@ \
	@SERVER_LIBS@
if USE_INTERNAL_JANSSON
libnxcore_la_LIBADD += @top_srcdir@/src/jansson/libnxjansson.la
else
libnxcore_la_LIBADD += -ljansson
endif
if USE_INTERNAL_ARGON2
libnxcore_la_LIBADD += @top_srcdir@/src/libargon2/libnxargon2.la
endif
if WITH_PRIVATE_EXTENSIONS
libnxcore_la_CXXFLAGS += -I@top_srcdir@/private/netxms/include -I@top_srcdir@/private/netxms/src/server/init -I@top_srcdir@/private/common/src/licensing
endif

noinst_HEADERS = session.h

EXTRA_DIST = \
	nxcore.h radius.h \
	radius.dict
