/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>
#include <packagekit-glib2/packagekit.h>

#include "gnome-software-private.h"

#include "gs-plugin-packagekit.h"
#include "gs-test.h"

/* The install job of the plugin, with a packagekitd of the test's own on a
 * private bus, which does and reports only what the test tells it to */

static const gchar *packagekit_xml =
	"<node>"
	"  <interface name='org.freedesktop.PackageKit'>"
	"    <method name='CreateTransaction'><arg type='o' direction='out'/></method>"
	"  </interface>"
	"  <interface name='org.freedesktop.PackageKit.Transaction'>"
	"    <method name='SetHints'><arg type='as' direction='in'/></method>"
	"    <method name='InstallPackages'>"
	"      <arg type='t' direction='in'/><arg type='as' direction='in'/>"
	"    </method>"
	"    <method name='InstallFiles'>"
	"      <arg type='t' direction='in'/><arg type='as' direction='in'/>"
	"    </method>"
	"    <signal name='Finished'><arg type='u'/><arg type='u'/></signal>"
	"  </interface>"
	"</node>";

typedef struct {
	GTestDBus *bus;
	GDBusConnection *connection;  /* the client's, which libpackagekit uses too */
	GDBusConnection *daemon;
	GDBusNodeInfo *info;
	guint n_transactions;
	gchar *packages_path;  /* of the transaction asked to install packages */
	gchar *files_path;  /* ... and of the one asked to install files */
	GsPlugin *plugin;
} JobFixture;

static void
transaction_method_call (GDBusConnection       *connection,
                         const gchar           *sender,
                         const gchar           *object_path,
                         const gchar           *interface_name,
                         const gchar           *method_name,
                         GVariant              *parameters,
                         GDBusMethodInvocation *invocation,
                         gpointer               user_data)
{
	JobFixture *fixture = user_data;

	if (g_str_equal (method_name, "InstallPackages")) {
		g_assert_null (fixture->packages_path);
		fixture->packages_path = g_strdup (object_path);
	} else if (g_str_equal (method_name, "InstallFiles")) {
		g_assert_null (fixture->files_path);
		fixture->files_path = g_strdup (object_path);
	}
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static const GDBusInterfaceVTable transaction_vtable = { .method_call = transaction_method_call };

static void
daemon_method_call (GDBusConnection       *connection,
                    const gchar           *sender,
                    const gchar           *object_path,
                    const gchar           *interface_name,
                    const gchar           *method_name,
                    GVariant              *parameters,
                    GDBusMethodInvocation *invocation,
                    gpointer               user_data)
{
	JobFixture *fixture = user_data;
	g_autofree gchar *path = g_strdup_printf ("/%u_test", ++fixture->n_transactions);
	g_autoptr(GError) error = NULL;

	g_dbus_connection_register_object (connection, path,
					   g_dbus_node_info_lookup_interface (fixture->info, "org.freedesktop.PackageKit.Transaction"),
					   &transaction_vtable, fixture, NULL, &error);
	g_assert_no_error (error);
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(o)", path));
}

static const GDBusInterfaceVTable daemon_vtable = { .method_call = daemon_method_call };

static void
job_fixture_set_up (JobFixture    *fixture,
                    gconstpointer  user_data)
{
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;

	fixture->bus = g_test_dbus_new (G_TEST_DBUS_NONE);
	g_test_dbus_up (fixture->bus);
	g_setenv ("DBUS_SYSTEM_BUS_ADDRESS", g_test_dbus_get_bus_address (fixture->bus), TRUE);

	fixture->connection = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
	g_assert_no_error (error);
	g_dbus_connection_set_exit_on_close (fixture->connection, FALSE);

	fixture->daemon = g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (fixture->bus),
								  G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
								  G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
								  NULL, NULL, &error);
	g_assert_no_error (error);
	fixture->info = g_dbus_node_info_new_for_xml (packagekit_xml, &error);
	g_assert_no_error (error);
	g_dbus_connection_register_object (fixture->daemon, "/org/freedesktop/PackageKit",
					   g_dbus_node_info_lookup_interface (fixture->info, "org.freedesktop.PackageKit"),
					   &daemon_vtable, fixture, NULL, &error);
	g_assert_no_error (error);
	reply = g_dbus_connection_call_sync (fixture->daemon, "org.freedesktop.DBus", "/org/freedesktop/DBus",
					     "org.freedesktop.DBus", "RequestName",
					     g_variant_new ("(su)", "org.freedesktop.PackageKit", 0),
					     G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
	g_assert_no_error (error);

	/* not set up, which is not needed to install */
	fixture->plugin = g_object_new (GS_TYPE_PLUGIN_PACKAGEKIT,
					"name", "packagekit",
					"session-bus-connection", fixture->connection,
					"system-bus-connection", fixture->connection,
					NULL);
}

static void
job_fixture_tear_down (JobFixture    *fixture,
                       gconstpointer  user_data)
{
	g_clear_object (&fixture->plugin);
	gs_test_flush_main_context ();
	g_clear_object (&fixture->daemon);
	g_clear_object (&fixture->connection);
	g_clear_pointer (&fixture->info, g_dbus_node_info_unref);
	g_clear_pointer (&fixture->packages_path, g_free);
	g_clear_pointer (&fixture->files_path, g_free);
	g_test_dbus_down (fixture->bus);
	g_clear_object (&fixture->bus);
}

/* The daemon tells of a @property of the transaction at @path */
static void
job_fixture_report (JobFixture  *fixture,
                    const gchar *path,
                    const gchar *property,
                    GVariant    *value)
{
	GVariantDict changed;
	g_autoptr(GError) error = NULL;

	g_variant_dict_init (&changed, NULL);
	g_variant_dict_insert_value (&changed, property, value);
	g_dbus_connection_emit_signal (fixture->daemon, NULL, path,
				       "org.freedesktop.DBus.Properties", "PropertiesChanged",
				       g_variant_new ("(s@a{sv}as)",
						      "org.freedesktop.PackageKit.Transaction",
						      g_variant_dict_end (&changed), NULL),
				       &error);
	g_assert_no_error (error);
}

static void
job_fixture_finish (JobFixture  *fixture,
                    const gchar *path)
{
	g_autoptr(GError) error = NULL;

	g_dbus_connection_emit_signal (fixture->daemon, NULL, path,
				       "org.freedesktop.PackageKit.Transaction", "Finished",
				       g_variant_new ("(uu)", PK_EXIT_ENUM_SUCCESS, 1), &error);
	g_assert_no_error (error);
}

/* until @condition; the time limit of the test ends a wait in vain */
#define wait_until(condition) G_STMT_START { \
	while (!(condition)) \
		g_main_context_iteration (NULL, TRUE); \
} G_STMT_END

static void
async_result_cb (GObject      *source_object,
                 GAsyncResult *result,
                 gpointer      user_data)
{
	GAsyncResult **result_out = user_data;

	*result_out = g_object_ref (result);
}

/* A job can install a package of a repository and a package file, each kind
 * in a transaction of its own, which it starts at once. Both reported to the
 * apps of both: the app of the file showed the progress of the other's
 * download, and never less than that, as the store lets no percentage
 * fall. */
static void
gs_plugins_packagekit_install_job_two_transactions_func (JobFixture    *fixture,
                                                         gconstpointer  user_data)
{
	GsPluginClass *plugin_class = GS_PLUGIN_GET_CLASS (fixture->plugin);
	g_autoptr(GsAppList) list = gs_app_list_new ();
	g_autoptr(GsApp) app_remote = gs_app_new ("org.example.Remote");
	g_autoptr(GsApp) app_local = gs_app_new ("org.example.Local");
	g_autofree gchar *dirname = NULL;
	g_autofree gchar *filename = NULL;
	g_autoptr(GFile) file = NULL;
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) error = NULL;
	gboolean ret;

	/* the client wants the file to exist, the daemon never reads it */
	dirname = g_dir_make_tmp ("gs-install-job-XXXXXX", &error);
	g_assert_no_error (error);
	filename = g_build_filename (dirname, "local.deb", NULL);
	file = g_file_new_for_path (filename);
	g_file_set_contents (filename, "", 0, &error);
	g_assert_no_error (error);

	gs_app_set_management_plugin (app_remote, fixture->plugin);
	gs_app_add_source_id (app_remote, "remote;1.0-1;amd64;debian-testing-main");
	gs_app_set_state (app_remote, GS_APP_STATE_AVAILABLE);
	gs_app_list_add (list, app_remote);

	gs_app_set_management_plugin (app_local, fixture->plugin);
	gs_app_add_source_id (app_local, "local;1.0-1;amd64;local");
	gs_app_set_local_file (app_local, file);
	gs_app_set_state (app_local, GS_APP_STATE_AVAILABLE_LOCAL);
	gs_app_list_add (list, app_local);

	/* an earlier operation took Cancel away: this is another one */
	gs_app_set_allow_cancel (app_remote, FALSE);

	plugin_class->install_apps_async (fixture->plugin, list, GS_PLUGIN_INSTALL_APPS_FLAGS_NONE,
					  NULL, NULL, NULL, NULL, NULL, NULL, NULL,
					  async_result_cb, &result);
	wait_until (fixture->packages_path != NULL && fixture->files_path != NULL);
	g_assert_cmpint (gs_app_get_state (app_remote), ==, GS_APP_STATE_INSTALLING);
	g_assert_cmpint (gs_app_get_state (app_local), ==, GS_APP_STATE_INSTALLING);
	g_assert_true (gs_app_get_allow_cancel (app_remote));
	g_assert_true (gs_app_get_allow_cancel (app_local));

	job_fixture_report (fixture, fixture->packages_path, "Role", g_variant_new_uint32 (PK_ROLE_ENUM_INSTALL_PACKAGES));
	job_fixture_report (fixture, fixture->files_path, "Role", g_variant_new_uint32 (PK_ROLE_ENUM_INSTALL_FILES));

	/* the packages download while the file waits for its turn */
	job_fixture_report (fixture, fixture->packages_path, "Status", g_variant_new_uint32 (PK_STATUS_ENUM_DOWNLOAD));
	job_fixture_report (fixture, fixture->packages_path, "Percentage", g_variant_new_uint32 (80));
	wait_until (gs_app_get_progress (app_remote) != GS_APP_PROGRESS_UNKNOWN);
	g_assert_cmpuint (gs_app_get_progress (app_remote), ==, 40);
	g_assert_cmpuint (gs_app_get_progress (app_local), ==, GS_APP_PROGRESS_UNKNOWN);

	job_fixture_report (fixture, fixture->files_path, "Status", g_variant_new_uint32 (PK_STATUS_ENUM_INSTALL));
	job_fixture_report (fixture, fixture->files_path, "Percentage", g_variant_new_uint32 (11));
	wait_until (gs_app_get_progress (app_local) != GS_APP_PROGRESS_UNKNOWN);
	g_assert_cmpuint (gs_app_get_progress (app_local), ==, 11);
	g_assert_cmpuint (gs_app_get_progress (app_remote), ==, 40);

	/* one which cannot be cancelled any more says nothing of the other */
	job_fixture_report (fixture, fixture->packages_path, "AllowCancel", g_variant_new_boolean (TRUE));
	job_fixture_report (fixture, fixture->packages_path, "AllowCancel", g_variant_new_boolean (FALSE));
	wait_until (!gs_app_get_allow_cancel (app_remote));
	g_assert_true (gs_app_get_allow_cancel (app_local));

	/* the job ends with the last of them */
	job_fixture_finish (fixture, fixture->packages_path);
	wait_until (gs_app_get_state (app_remote) != GS_APP_STATE_INSTALLING);
	g_assert_cmpint (gs_app_get_state (app_remote), ==, GS_APP_STATE_INSTALLED);
	g_assert_cmpint (gs_app_get_state (app_local), ==, GS_APP_STATE_INSTALLING);
	g_assert_null (result);

	job_fixture_finish (fixture, fixture->files_path);
	wait_until (result != NULL);
	ret = plugin_class->install_apps_finish (fixture->plugin, result, &error);
	g_assert_no_error (error);
	g_assert_true (ret);
	g_assert_cmpint (gs_app_get_state (app_local), ==, GS_APP_STATE_INSTALLED);

	g_unlink (filename);
	g_rmdir (dirname);
}

int
main (int argc, char **argv)
{
	/* GVfs would connect to the session's bus for the GFile */
	g_setenv ("GIO_USE_VFS", "local", TRUE);

	gs_test_init (&argc, &argv);

	g_test_add ("/gnome-software/plugins/packagekit/install-job/two-transactions", JobFixture, NULL,
		    job_fixture_set_up, gs_plugins_packagekit_install_job_two_transactions_func, job_fixture_tear_down);

	return g_test_run ();
}
