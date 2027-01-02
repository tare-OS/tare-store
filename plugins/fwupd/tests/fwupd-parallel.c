/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2027 Tare Store contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* Updates one or two devices in one job, against a fwupd daemon which is part of this
 * program. libfwupd connects to it instead of the real one because
 * FWUPD_DBUS_SOCKET is set.
 *
 * The daemon does nothing by itself: each test makes it send what fwupd sends
 * while it installs, see fu_engine_install_blob() in its src/fu-engine.c. */

#include "config.h"

#include <fwupd.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>

#include "gnome-software-private.h"

#include "gs-test.h"

#define DEVICE_ID_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define DEVICE_ID_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"

/* how long something may take to get from the daemon to an app */
#define TIMEOUT_SECONDS 10

static const gchar fwupd_xml[] =
	"<node>"
	"  <interface name='" FWUPD_DBUS_INTERFACE "'>"
	"    <property name='DaemonVersion' type='s' access='read'/>"
	"    <property name='Status' type='u' access='read'/>"
	"    <property name='Percentage' type='u' access='read'/>"
	"    <method name='GetDevices'><arg type='aa{sv}' direction='out'/></method>"
	"    <method name='GetRemotes'><arg type='aa{sv}' direction='out'/></method>"
	"    <method name='ModifyRemote'>"
	"      <arg type='s' direction='in'/>"
	"      <arg type='s' direction='in'/>"
	"      <arg type='s' direction='in'/>"
	"    </method>"
	"    <method name='SetHints'><arg type='a{ss}' direction='in'/></method>"
	"    <method name='SetFeatureFlags'><arg type='t' direction='in'/></method>"
	"    <method name='Install'>"
	"      <arg type='s' direction='in'/>"
	"      <arg type='h' direction='in'/>"
	"      <arg type='a{sv}' direction='in'/>"
	"    </method>"
	"    <method name='Unlock'><arg type='s' direction='in'/></method>"
	"    <signal name='DeviceChanged'><arg type='a{sv}'/></signal>"
	"  </interface>"
	"</node>";

typedef struct {
	GDBusNodeInfo *node_info;
	GDBusServer *server;
	GPtrArray *connections;  /* (element-type GDBusConnection) */
	GHashTable *installs;  /* (element-type utf8 GDBusMethodInvocation); pending calls to install or unlock, by device ID */
	const gchar *remote_uri;  /* (unowned) (nullable); where the metadata of the only remote is */
} Daemon;

static void
daemon_method_call_cb (GDBusConnection       *connection,
                       const gchar           *sender,
                       const gchar           *object_path,
                       const gchar           *interface_name,
                       const gchar           *method_name,
                       GVariant              *parameters,
                       GDBusMethodInvocation *invocation,
                       gpointer               user_data)
{
	Daemon *daemon = user_data;

	if (g_str_equal (method_name, "Install") || g_str_equal (method_name, "Unlock")) {
		g_autofree gchar *device_id = NULL;

		g_variant_get_child (parameters, 0, "s", &device_id);
		g_hash_table_insert (daemon->installs, g_steal_pointer (&device_id), invocation);
	} else if (g_str_equal (method_name, "GetDevices")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(aa{sv})", NULL));
	} else if (g_str_equal (method_name, "GetRemotes")) {
		GVariantBuilder builder;

		g_variant_builder_init (&builder, G_VARIANT_TYPE ("aa{sv}"));
		if (daemon->remote_uri != NULL) {
			g_autofree gchar *uri_sig = g_strconcat (daemon->remote_uri, ".jcat", NULL);

			g_variant_builder_open (&builder, G_VARIANT_TYPE_VARDICT);
			g_variant_builder_add (&builder, "{sv}", "RemoteId", g_variant_new_string ("test"));
			g_variant_builder_add (&builder, "{sv}", "Type", g_variant_new_uint32 (FWUPD_REMOTE_KIND_DOWNLOAD));
			g_variant_builder_add (&builder, "{sv}", "Enabled", g_variant_new_boolean (TRUE));
			/* FWUPD_REMOTE_FLAG_ENABLED, since 1.9.4 */
			g_variant_builder_add (&builder, "{sv}", "Flags", g_variant_new_uint64 (1 << 0));
			g_variant_builder_add (&builder, "{sv}", "Uri", g_variant_new_string (daemon->remote_uri));
			g_variant_builder_add (&builder, "{sv}", "MetadataUri", g_variant_new_string (daemon->remote_uri));
			g_variant_builder_add (&builder, "{sv}", "MetadataUriSig", g_variant_new_string (uri_sig));
			g_variant_builder_close (&builder);
		}
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(aa{sv})", &builder));
	} else {
		g_dbus_method_invocation_return_value (invocation, NULL);
	}
}

static GVariant *
daemon_get_property_cb (GDBusConnection  *connection,
                        const gchar      *sender,
                        const gchar      *object_path,
                        const gchar      *interface_name,
                        const gchar      *property_name,
                        GError          **error,
                        gpointer          user_data)
{
	if (g_str_equal (property_name, "DaemonVersion"))
		return g_variant_new_string ("1.8.11");
	if (g_str_equal (property_name, "Status"))
		return g_variant_new_uint32 (FWUPD_STATUS_IDLE);
	return g_variant_new_uint32 (0);
}

static const GDBusInterfaceVTable daemon_vtable = {
	daemon_method_call_cb,
	daemon_get_property_cb,
	NULL,
};

static gboolean
daemon_new_connection_cb (GDBusServer     *server,
                          GDBusConnection *connection,
                          gpointer         user_data)
{
	Daemon *daemon = user_data;
	g_autoptr(GError) error = NULL;

	g_dbus_connection_register_object (connection, FWUPD_DBUS_PATH,
					   daemon->node_info->interfaces[0],
					   &daemon_vtable, daemon, NULL, &error);
	g_assert_no_error (error);
	g_ptr_array_add (daemon->connections, g_object_ref (connection));

	return TRUE;
}

static void
daemon_start (Daemon *daemon)
{
	g_autofree gchar *address = NULL;
	g_autofree gchar *guid = g_dbus_generate_guid ();
	g_autoptr(GError) error = NULL;

	daemon->connections = g_ptr_array_new_with_free_func (g_object_unref);
	daemon->installs = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	daemon->node_info = g_dbus_node_info_new_for_xml (fwupd_xml, &error);
	g_assert_no_error (error);

	/* abstract, so there is no file to remove */
	address = g_strdup_printf ("unix:abstract=gs-fwupd-parallel-%s", guid);
	daemon->server = g_dbus_server_new_sync (address, G_DBUS_SERVER_FLAGS_NONE,
						 guid, NULL, NULL, &error);
	g_assert_no_error (error);
	g_signal_connect (daemon->server, "new-connection",
			  G_CALLBACK (daemon_new_connection_cb), daemon);
	g_dbus_server_start (daemon->server);

	g_setenv ("FWUPD_DBUS_SOCKET", address, TRUE);
}

static void
daemon_stop (Daemon *daemon)
{
	g_dbus_server_stop (daemon->server);
	g_clear_object (&daemon->server);
	g_clear_pointer (&daemon->connections, g_ptr_array_unref);
	g_clear_pointer (&daemon->installs, g_hash_table_unref);
	g_clear_pointer (&daemon->node_info, g_dbus_node_info_unref);
}

static void
daemon_emit (Daemon      *daemon,
             const gchar *interface_name,
             const gchar *signal_name,
             GVariant    *parameters)
{
	g_autoptr(GVariant) parameters_owned = g_variant_ref_sink (parameters);

	for (guint i = 0; i < daemon->connections->len; i++) {
		g_autoptr(GError) error = NULL;

		g_dbus_connection_emit_signal (g_ptr_array_index (daemon->connections, i),
					       NULL, FWUPD_DBUS_PATH,
					       interface_name, signal_name,
					       parameters_owned, &error);
		g_assert_no_error (error);
	}
}

static void
daemon_set_property (Daemon      *daemon,
                     const gchar *name,
                     guint        value)
{
	GVariantBuilder builder;

	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&builder, "{sv}", name, g_variant_new_uint32 (value));
	daemon_emit (daemon, "org.freedesktop.DBus.Properties", "PropertiesChanged",
		     g_variant_new ("(sa{sv}as)", FWUPD_DBUS_INTERFACE, &builder, NULL));
}

/* fwupd marks the device when it starts to install on it, and takes the mark
 * away once it is done. It sends nothing about the device in between, unless
 * something other than its percentage or status changes. */
static void
daemon_device_changed (Daemon      *daemon,
                       const gchar *device_id,
                       gboolean     updating)
{
	GVariantBuilder builder;

	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&builder, "{sv}", "DeviceId", g_variant_new_string (device_id));
	if (updating)
		g_variant_builder_add (&builder, "{sv}", "Problems",
				       g_variant_new_uint64 (FWUPD_DEVICE_PROBLEM_UPDATE_IN_PROGRESS));
	daemon_emit (daemon, FWUPD_DBUS_INTERFACE, "DeviceChanged",
		     g_variant_new ("(a{sv})", &builder));
}

/* Ends the install or the unlock. @error_code of -1 means that it succeeded */
static void
daemon_finish_install (Daemon      *daemon,
                       const gchar *device_id,
                       gint         error_code)
{
	GDBusMethodInvocation *invocation = g_hash_table_lookup (daemon->installs, device_id);

	g_assert_nonnull (invocation);
	g_hash_table_remove (daemon->installs, device_id);

	if (error_code == -1) {
		g_dbus_method_invocation_return_value (invocation, NULL);
	} else {
		g_dbus_method_invocation_return_dbus_error (invocation,
							    fwupd_error_to_string (error_code),
							    "failed on purpose");
	}

	/* also when other installs are waiting */
	daemon_set_property (daemon, "Status", FWUPD_STATUS_IDLE);
}

typedef struct {
	GsPluginLoader *plugin_loader;
	Daemon daemon;
} Fixture;

typedef struct {
	gboolean finished;
	GPtrArray *failed_apps;  /* (element-type GsApp) (nullable elements) */
	GPtrArray *errors;  /* (owned) (element-type GError); those of @failed_apps */
	GCancellable *cancellable;  /* (unowned) (nullable) */
} UpdateData;

static void
update_data_clear (UpdateData *data)
{
	g_clear_pointer (&data->failed_apps, g_ptr_array_unref);
	g_clear_pointer (&data->errors, g_ptr_array_unref);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (UpdateData, update_data_clear)

static gboolean
timeout_cb (gpointer user_data)
{
	gboolean *timed_out = user_data;
	*timed_out = TRUE;
	return G_SOURCE_REMOVE;
}

#define wait_until(condition) G_STMT_START { \
	gboolean timed_out = FALSE; \
	guint timeout_id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out); \
	while (!(condition) && !timed_out) \
		g_main_context_iteration (NULL, TRUE); \
	if (!timed_out) \
		g_source_remove (timeout_id); \
} G_STMT_END

#define assert_progress(app, progress) G_STMT_START { \
	wait_until (gs_app_get_progress (app) == (progress)); \
	g_assert_cmpuint (gs_app_get_progress (app), ==, (progress)); \
} G_STMT_END

static GsApp *
create_app (Fixture     *fixture,
            const gchar *id,
            const gchar *device_id,
            gboolean     downloaded)
{
	GsPlugin *plugin = gs_plugin_loader_find_plugin (fixture->plugin_loader, "fwupd");
	g_autofree gchar *filename = g_strdup_printf ("%s.cab", id);
	g_autofree gchar *path = g_build_filename (g_get_user_cache_dir (), filename, NULL);
	g_autoptr(GFile) file = g_file_new_for_path (path);
	g_autoptr(GsApp) app = gs_app_new (id);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint (g_mkdir_with_parents (g_get_user_cache_dir (), 0700), ==, 0);
	if (!downloaded) {
		(void) g_unlink (path);
	} else {
		g_file_set_contents (path, "firmware", -1, &error);
		g_assert_no_error (error);
	}

	gs_app_set_kind (app, AS_COMPONENT_KIND_FIRMWARE);
	gs_app_set_bundle_kind (app, AS_BUNDLE_KIND_CABINET);
	gs_app_set_management_plugin (app, plugin);
	gs_app_set_metadata (app, "fwupd::DeviceID", device_id);
	gs_app_set_local_file (app, file);
	gs_app_set_state (app, GS_APP_STATE_UPDATABLE_LIVE);

	return g_steal_pointer (&app);
}

static void
event_cb (GsPluginJob   *job,
          GsPlugin      *plugin,
          GsPluginEvent *event,
          gpointer       user_data)
{
	UpdateData *data = user_data;
	GsApp *app = gs_plugin_event_get_app (event);

	g_ptr_array_add (data->failed_apps, (app != NULL) ? g_object_ref (app) : NULL);
	g_ptr_array_add (data->errors, g_error_copy (gs_plugin_event_get_error (event)));
}

static void
update_cb (GObject      *source_object,
           GAsyncResult *result,
           gpointer      user_data)
{
	UpdateData *data = user_data;
	g_autoptr(GError) error = NULL;

	/* the plugin reports a failed install with an event, and then ends the
	 * job as if it were cancelled */
	if (!gs_plugin_loader_job_process_finish (GS_PLUGIN_LOADER (source_object), result, NULL, &error))
		g_assert_error (error, GS_PLUGIN_ERROR, GS_PLUGIN_ERROR_CANCELLED);
	data->finished = TRUE;
}

static void
start_update (Fixture    *fixture,
              GsApp      *app_a,
              GsApp      *app_b,
              UpdateData *data)
{
	g_autoptr(GsAppList) list = gs_app_list_new ();
	g_autoptr(GsPluginJob) job = NULL;

	data->finished = FALSE;
	data->failed_apps = g_ptr_array_new_with_free_func ((GDestroyNotify) g_object_unref);
	data->errors = g_ptr_array_new_with_free_func ((GDestroyNotify) g_error_free);

	gs_app_list_add (list, app_a);
	if (app_b != NULL)
		gs_app_list_add (list, app_b);
	job = gs_plugin_job_update_apps_new (list, GS_PLUGIN_UPDATE_APPS_FLAGS_NONE);
	g_signal_connect (job, "event", G_CALLBACK (event_cb), data);
	gs_plugin_loader_job_process_async (fixture->plugin_loader, job, data->cancellable, update_cb, data);
}

/* Each app gets the progress of its own device, also when the daemon is idle
 * for a moment between the two. */
static void
test_progress (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app_a = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_autoptr(GsApp) app_b = create_app (fixture, "com.example.b.firmware", DEVICE_ID_B, TRUE);
	g_auto(UpdateData) data = { 0, };

	start_update (fixture, app_a, app_b, &data);
	wait_until (g_hash_table_size (daemon->installs) == 2);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 2);

	/* the first of the two, while the second waits */
	daemon_device_changed (daemon, DEVICE_ID_A, TRUE);
	daemon_set_property (daemon, "Status", FWUPD_STATUS_DEVICE_WRITE);
	daemon_set_property (daemon, "Percentage", 30);
	assert_progress (app_a, 30);
	g_assert_cmpuint (gs_app_get_progress (app_b), ==, GS_APP_PROGRESS_UNKNOWN);

	/* fwupd takes one device after the other, but nothing here relies on it */
	daemon_device_changed (daemon, DEVICE_ID_B, TRUE);
	daemon_set_property (daemon, "Percentage", 10);
	assert_progress (app_b, 10);
	g_assert_cmpuint (gs_app_get_progress (app_a), ==, 30);
	daemon_device_changed (daemon, DEVICE_ID_A, TRUE);
	daemon_set_property (daemon, "Percentage", 60);
	assert_progress (app_a, 60);
	g_assert_cmpuint (gs_app_get_progress (app_b), ==, 10);

	/* a device which this job does not update */
	daemon_device_changed (daemon, "cccccccccccccccccccccccccccccccccccccccc", FALSE);
	daemon_set_property (daemon, "Percentage", 90);
	assert_progress (app_a, 90);

	daemon_device_changed (daemon, DEVICE_ID_A, FALSE);
	daemon_finish_install (daemon, DEVICE_ID_A, -1);
	wait_until (gs_app_get_state (app_a) == GS_APP_STATE_INSTALLED);
	g_assert_cmpint (gs_app_get_state (app_a), ==, GS_APP_STATE_INSTALLED);

	/* the second one starts after the daemon was idle */
	daemon_device_changed (daemon, DEVICE_ID_B, TRUE);
	daemon_set_property (daemon, "Status", FWUPD_STATUS_DEVICE_WRITE);
	daemon_set_property (daemon, "Percentage", 40);
	assert_progress (app_b, 40);
	g_assert_cmpint (gs_app_get_state (app_a), ==, GS_APP_STATE_INSTALLED);

	daemon_device_changed (daemon, DEVICE_ID_B, FALSE);
	daemon_finish_install (daemon, DEVICE_ID_B, -1);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpint (gs_app_get_state (app_b), ==, GS_APP_STATE_INSTALLED);
	g_assert_cmpuint (data.failed_apps->len, ==, 0);
}

/* A single install shows its progress also if the daemon never marks the
 * device. */
static void
test_unmarked_single (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_auto(UpdateData) data = { 0, };

	start_update (fixture, app, NULL, &data);
	wait_until (g_hash_table_size (daemon->installs) == 1);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 1);

	daemon_set_property (daemon, "Percentage", 30);
	assert_progress (app, 30);

	/* the app is in this state since the install started; take it out of it
	 * to see that the status arrives as well */
	gs_app_set_state (app, GS_APP_STATE_DOWNLOADING);
	daemon_set_property (daemon, "Status", FWUPD_STATUS_DEVICE_WRITE);
	wait_until (gs_app_get_state (app) == GS_APP_STATE_INSTALLING);
	g_assert_cmpint (gs_app_get_state (app), ==, GS_APP_STATE_INSTALLING);

	daemon_finish_install (daemon, DEVICE_ID_A, -1);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpint (gs_app_get_state (app), ==, GS_APP_STATE_INSTALLED);
}

/* Without marks, the progress of two installs is that of the one started first,
 * and then that of the one which is left. */
static void
test_unmarked_two (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app_a = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_autoptr(GsApp) app_b = create_app (fixture, "com.example.b.firmware", DEVICE_ID_B, TRUE);
	g_auto(UpdateData) data = { 0, };

	start_update (fixture, app_a, app_b, &data);
	wait_until (g_hash_table_size (daemon->installs) == 2);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 2);

	daemon_set_property (daemon, "Percentage", 20);
	assert_progress (app_a, 20);
	g_assert_cmpuint (gs_app_get_progress (app_b), ==, GS_APP_PROGRESS_UNKNOWN);

	daemon_finish_install (daemon, DEVICE_ID_A, -1);
	wait_until (gs_app_get_state (app_a) == GS_APP_STATE_INSTALLED);
	g_assert_cmpint (gs_app_get_state (app_a), ==, GS_APP_STATE_INSTALLED);
	daemon_set_property (daemon, "Percentage", 40);
	assert_progress (app_b, 40);

	daemon_finish_install (daemon, DEVICE_ID_B, -1);
	wait_until (data.finished);
	g_assert_true (data.finished);
}

/* The error of a device is about its own app, whichever was started last. */
static void
test_error (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app_a = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_autoptr(GsApp) app_b = create_app (fixture, "com.example.b.firmware", DEVICE_ID_B, TRUE);
	g_auto(UpdateData) data = { 0, };

	start_update (fixture, app_a, app_b, &data);
	wait_until (g_hash_table_size (daemon->installs) == 2);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 2);

	daemon_device_changed (daemon, DEVICE_ID_A, TRUE);
	daemon_finish_install (daemon, DEVICE_ID_A, FWUPD_ERROR_WRITE);
	wait_until (data.failed_apps->len == 1);
	g_assert_cmpuint (data.failed_apps->len, ==, 1);
	g_assert_true (g_ptr_array_index (data.failed_apps, 0) == app_a);
	g_assert_cmpint (gs_app_get_state (app_a), ==, GS_APP_STATE_UPDATABLE_LIVE);
	g_assert_cmpint (gs_app_get_state (app_b), ==, GS_APP_STATE_INSTALLING);

	/* this one fails before fwupd starts on the device, for example because
	 * the user didn't authenticate */
	daemon_finish_install (daemon, DEVICE_ID_B, FWUPD_ERROR_AUTH_FAILED);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpuint (data.failed_apps->len, ==, 2);
	g_assert_true (g_ptr_array_index (data.failed_apps, 1) == app_b);
	g_assert_cmpstr (((GError *) g_ptr_array_index (data.errors, 0))->message, ==, "failed on purpose");
}

/* Updates one device, which is locked first if @locked, and lets fwupd fail
 * with @error_code. The user is told once. */
static void
check_failure (Fixture     *fixture,
               gboolean     locked,
               gint         error_code,
               const gchar *message)
{
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_auto(UpdateData) data = { 0, };

	if (locked) {
		g_autoptr(GVariant) value = g_variant_ref_sink (g_variant_new_boolean (TRUE));
		gs_app_set_metadata_variant (app, "fwupd::IsLocked", value);
	}

	start_update (fixture, app, NULL, &data);
	wait_until (g_hash_table_size (daemon->installs) == 1);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 1);

	daemon_finish_install (daemon, DEVICE_ID_A, error_code);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpuint (data.failed_apps->len, ==, 1);
	g_assert_true (g_ptr_array_index (data.failed_apps, 0) == app);
	g_assert_cmpstr (((GError *) g_ptr_array_index (data.errors, 0))->message, ==, message);
	g_assert_cmpint (gs_app_get_state (app), ==, GS_APP_STATE_UPDATABLE_LIVE);
}

/* fwupd needs something from the user before it can update the device, and
 * its message says what. The user is told what it is about, too. */
static void
test_user_action_install (gconstpointer user_data)
{
	check_failure ((Fixture *) user_data, FALSE, FWUPD_ERROR_NEEDS_USER_ACTION,
		       "Firmware update could not be applied: failed on purpose");
}

static void
test_user_action_unlock (gconstpointer user_data)
{
	check_failure ((Fixture *) user_data, TRUE, FWUPD_ERROR_NEEDS_USER_ACTION,
		       "Firmware update could not be applied: failed on purpose");
}

static void
test_unlock_error (gconstpointer user_data)
{
	check_failure ((Fixture *) user_data, TRUE, FWUPD_ERROR_WRITE, "failed on purpose");
}

static void
server_cb (SoupServer        *server,
           SoupServerMessage *msg,
           const char        *path,
           GHashTable        *query,
           gpointer           user_data)
{
	soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
	soup_server_message_set_response (msg, "application/vnd.ms-cab-compressed",
					  SOUP_MEMORY_STATIC, "firmware", strlen ("firmware"));
	soup_server_message_pause (msg);
	g_set_object ((SoupServerMessage **) user_data, msg);
}

/* Serves the firmware at any path. The answer waits in @msg until it is
 * unpaused. */
static SoupServer *
serve (SoupServerMessage **msg,
       gchar             **out_uri)
{
	g_autoptr(SoupServer) server = soup_server_new (NULL, NULL);
	GSList *uris;
	g_autoptr(GError) error = NULL;

	soup_server_add_handler (server, NULL, server_cb, msg, NULL);
	soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error);
	g_assert_no_error (error);
	uris = soup_server_get_uris (server);
	*out_uri = g_uri_to_string (uris->data);
	g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);

	return g_steal_pointer (&server);
}

/* Serves the firmware of @app. */
static SoupServer *
serve_firmware (GsApp              *app,
                SoupServerMessage **msg)
{
	g_autofree gchar *uri = NULL;
	g_autoptr(SoupServer) server = serve (msg, &uri);

	gs_app_set_metadata (app, "fwupd::UpdateID", uri);

	return g_steal_pointer (&server);
}

/* The download of one app is not the progress of the device which fwupd
 * updates in the meantime, and doesn't stop its progress from arriving. */
static void
test_download (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app_a = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_autoptr(GsApp) app_b = create_app (fixture, "com.example.b.firmware", DEVICE_ID_B, FALSE);
	g_autoptr(SoupServer) server = NULL;
	g_autoptr(SoupServerMessage) msg = NULL;
	g_auto(UpdateData) data = { 0, };

	server = serve_firmware (app_b, &msg);

	start_update (fixture, app_a, app_b, &data);

	/* the first one is being installed while the second one downloads */
	wait_until (g_hash_table_size (daemon->installs) == 1 && msg != NULL);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 1);
	g_assert_nonnull (msg);
	daemon_device_changed (daemon, DEVICE_ID_A, TRUE);
	daemon_set_property (daemon, "Status", FWUPD_STATUS_DEVICE_WRITE);
	daemon_set_property (daemon, "Percentage", 20);
	assert_progress (app_a, 20);

	/* the download ends, which libfwupd reports as 100% */
	soup_server_message_unpause (msg);
	wait_until (g_hash_table_size (daemon->installs) == 2);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 2);
	gs_test_flush_main_context ();
	g_assert_cmpuint (gs_app_get_progress (app_a), ==, 20);
	g_assert_cmpuint (gs_app_get_progress (app_b), ==, GS_APP_PROGRESS_UNKNOWN);

	daemon_set_property (daemon, "Percentage", 50);
	assert_progress (app_a, 50);

	daemon_device_changed (daemon, DEVICE_ID_A, FALSE);
	daemon_finish_install (daemon, DEVICE_ID_A, -1);
	daemon_device_changed (daemon, DEVICE_ID_B, TRUE);
	daemon_set_property (daemon, "Percentage", 70);
	assert_progress (app_b, 70);
	daemon_device_changed (daemon, DEVICE_ID_B, FALSE);
	daemon_finish_install (daemon, DEVICE_ID_B, -1);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpuint (data.failed_apps->len, ==, 0);
}

static void
refresh_cb (GObject      *source_object,
            GAsyncResult *result,
            gpointer      user_data)
{
	gboolean *finished = user_data;
	g_autoptr(GError) error = NULL;

	/* what was downloaded is no metadata, which doesn't matter here */
	if (!gs_plugin_loader_job_process_finish (GS_PLUGIN_LOADER (source_object), result, NULL, &error))
		g_debug ("The check failed: %s", error->message);
	*finished = TRUE;
}

static void
progress_changed_cb (GsApp      *app,
                     GParamSpec *pspec,
                     gpointer    user_data)
{
	guint *n_changes = user_data;
	(*n_changes)++;
}

/* A check for new firmware during an install downloads too, and that is not
 * the progress of the device either. */
static void
test_refresh (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	g_autoptr(GsApp) app = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, TRUE);
	g_autoptr(GsPluginJob) job = NULL;
	g_autoptr(SoupServer) server = NULL;
	g_autoptr(SoupServerMessage) msg = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *metadata_uri = NULL;
	gboolean refreshed = FALSE;
	guint n_changes = 0;
	gulong progress_id;
	g_auto(UpdateData) data = { 0, };

	start_update (fixture, app, NULL, &data);
	wait_until (g_hash_table_size (daemon->installs) == 1);
	g_assert_cmpuint (g_hash_table_size (daemon->installs), ==, 1);
	daemon_device_changed (daemon, DEVICE_ID_A, TRUE);
	daemon_set_property (daemon, "Percentage", 20);
	assert_progress (app, 20);
	gs_test_flush_main_context ();

	server = serve (&msg, &uri);
	metadata_uri = g_strconcat (uri, "firmware.xml.gz", NULL);
	daemon->remote_uri = metadata_uri;
	progress_id = g_signal_connect (app, "notify::progress", G_CALLBACK (progress_changed_cb), &n_changes);
	job = gs_plugin_job_refresh_metadata_new (0, GS_PLUGIN_REFRESH_METADATA_FLAGS_NONE);
	gs_plugin_loader_job_process_async (fixture->plugin_loader, job, NULL, refresh_cb, &refreshed);
	wait_until (msg != NULL);
	g_assert_nonnull (msg);
	soup_server_message_unpause (msg);
	wait_until (refreshed);
	g_assert_true (refreshed);
	gs_test_flush_main_context ();
	g_assert_cmpuint (gs_app_get_progress (app), ==, 20);
	g_assert_cmpuint (n_changes, ==, 0);
	g_signal_handler_disconnect (app, progress_id);
	daemon->remote_uri = NULL;

	daemon_set_property (daemon, "Percentage", 50);
	assert_progress (app, 50);
	daemon_finish_install (daemon, DEVICE_ID_A, -1);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpuint (data.failed_apps->len, ==, 0);
}

/* The data of a firmware source is downloaded as soon as the source is enabled,
 * and not at the next check, which can be a day later. */
static void
test_enable_repository (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	Daemon *daemon = &fixture->daemon;
	GsPlugin *plugin = gs_plugin_loader_find_plugin (fixture->plugin_loader, "fwupd");
	g_autoptr(GsApp) repository = gs_app_new ("com.example.repository");
	g_autoptr(GsPluginJob) job = NULL;
	g_autoptr(SoupServer) server = NULL;
	g_autoptr(SoupServerMessage) msg = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *metadata_uri = NULL;
	gboolean enabled = FALSE;

	gs_app_set_kind (repository, AS_COMPONENT_KIND_REPOSITORY);
	gs_app_set_bundle_kind (repository, AS_BUNDLE_KIND_CABINET);
	gs_app_set_management_plugin (repository, plugin);
	gs_app_set_metadata (repository, "fwupd::remote-id", "test");
	gs_app_set_state (repository, GS_APP_STATE_AVAILABLE);

	server = serve (&msg, &uri);
	metadata_uri = g_strconcat (uri, "firmware.xml.gz", NULL);
	daemon->remote_uri = metadata_uri;

	job = gs_plugin_job_manage_repository_new (repository, GS_PLUGIN_MANAGE_REPOSITORY_FLAGS_ENABLE);
	gs_plugin_loader_job_process_async (fixture->plugin_loader, job, NULL, refresh_cb, &enabled);
	wait_until (msg != NULL || enabled);
	g_assert_nonnull (msg);

	soup_server_message_unpause (msg);
	wait_until (enabled);
	g_assert_true (enabled);
	g_assert_cmpint (gs_app_get_state (repository), ==, GS_APP_STATE_INSTALLED);
	daemon->remote_uri = NULL;
}

/* The firmware cannot be downloaded: the user is told, and that it was the
 * download. */
static void
test_download_error (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	g_autoptr(GsApp) app = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, FALSE);
	g_auto(UpdateData) data = { 0, };

	/* nothing listens there */
	gs_app_set_metadata (app, "fwupd::UpdateID", "http://127.0.0.1:1/a.cab");

	start_update (fixture, app, NULL, &data);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpuint (data.failed_apps->len, ==, 1);
	g_assert_true (g_ptr_array_index (data.failed_apps, 0) == app);
	g_assert_error ((GError *) g_ptr_array_index (data.errors, 0),
			GS_PLUGIN_ERROR, GS_PLUGIN_ERROR_DOWNLOAD_FAILED);
	g_assert_cmpint (gs_app_get_state (app), ==, GS_APP_STATE_UPDATABLE_LIVE);
}

/* The user cancelled the download, and is not told that it failed. */
static void
test_download_cancel (gconstpointer user_data)
{
	Fixture *fixture = (Fixture *) user_data;
	g_autoptr(GsApp) app = create_app (fixture, "com.example.a.firmware", DEVICE_ID_A, FALSE);
	g_autoptr(GCancellable) cancellable = g_cancellable_new ();
	g_autoptr(SoupServer) server = NULL;
	g_autoptr(SoupServerMessage) msg = NULL;
	g_auto(UpdateData) data = { 0, };

	server = serve_firmware (app, &msg);

	data.cancellable = cancellable;
	start_update (fixture, app, NULL, &data);
	wait_until (msg != NULL);
	g_assert_nonnull (msg);

	g_cancellable_cancel (cancellable);
	soup_server_message_unpause (msg);
	wait_until (data.finished);
	g_assert_true (data.finished);
	g_assert_cmpuint (data.failed_apps->len, ==, 0);
	g_assert_cmpint (gs_app_get_state (app), ==, GS_APP_STATE_UPDATABLE_LIVE);
}

int
main (int argc, char **argv)
{
	Fixture fixture = { 0, };
	gint retval;
	gboolean ret;
	g_autoptr(GError) error = NULL;
	const gchar * const allowlist[] = {
		"fwupd",
		NULL
	};

	g_content_type_set_mime_dirs (NULL);

	gs_test_init (&argc, &argv);

	daemon_start (&fixture.daemon);

	/* we can only load this once per process */
	fixture.plugin_loader = gs_plugin_loader_new (NULL, NULL);
	gs_plugin_loader_add_location (fixture.plugin_loader, LOCALPLUGINDIR);
	ret = gs_plugin_loader_setup (fixture.plugin_loader,
				      allowlist,
				      NULL,
				      NULL,
				      &error);
	g_assert_no_error (error);
	g_assert_true (ret);
	g_assert_true (gs_plugin_loader_get_enabled (fixture.plugin_loader, "fwupd"));

	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/progress",
			      &fixture, test_progress);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/unmarked-single",
			      &fixture, test_unmarked_single);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/unmarked-two",
			      &fixture, test_unmarked_two);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/error",
			      &fixture, test_error);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/user-action-install",
			      &fixture, test_user_action_install);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/user-action-unlock",
			      &fixture, test_user_action_unlock);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/download",
			      &fixture, test_download);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/unlock-error",
			      &fixture, test_unlock_error);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/download-error",
			      &fixture, test_download_error);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/download-cancel",
			      &fixture, test_download_cancel);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/refresh",
			      &fixture, test_refresh);
	g_test_add_data_func ("/gnome-software/plugins/fwupd/parallel/enable-repository",
			      &fixture, test_enable_repository);

	retval = g_test_run ();

	g_clear_object (&fixture.plugin_loader);
	daemon_stop (&fixture.daemon);

	return retval;
}
