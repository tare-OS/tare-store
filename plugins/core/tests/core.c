/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2017 Joaquim Rocha <jrocha@endlessm.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>

#include "gnome-software-private.h"

#include "gs-appstream.h"
#include "gs-test.h"

const gchar * const allowlist[] = {
	"appstream",
	"generic-updates",
	"icons",
	"os-release",
	"provenance",
	NULL
};

static void
async_result_cb (GObject      *source_object,
                 GAsyncResult *result,
                 gpointer      user_data)
{
	GAsyncResult **result_out = user_data;

	*result_out = g_object_ref (result);
}

/* Creates the app with @unique_id, waiting for the loader */
static GsApp *
app_create (GsPluginLoader  *plugin_loader,
            const gchar     *unique_id,
            GError         **error)
{
	g_autoptr(GAsyncResult) result = NULL;

	gs_plugin_loader_app_create_async (plugin_loader, unique_id, NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	return gs_plugin_loader_app_create_finish (plugin_loader, result, error);
}

static void
gs_plugins_core_search_repo_name_func (GsPluginLoader *plugin_loader)
{
	GsApp *app;
	g_autoptr(GError) error = NULL;
	g_autoptr(GsApp) app_tmp = NULL;
	GsAppList *list;
	g_autoptr(GsPluginJob) plugin_job = NULL;
	g_autoptr(GsAppQuery) query = NULL;
	const gchar *keywords[2] = { NULL, };

	/* drop all caches */
	gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	/* force this app to be installed */
	app_tmp = app_create (plugin_loader, "*/*/yellow/arachne.desktop/*", &error);
	g_assert_no_error (error);
	g_assert_nonnull (app_tmp);
	gs_app_set_state (app_tmp, GS_APP_STATE_INSTALLED);

	/* get search result based on addon keyword */
	keywords[0] = "yellow";
	query = gs_app_query_new ("keywords", keywords,
				  "refine-require-flags", GS_PLUGIN_REFINE_REQUIRE_FLAGS_ICON,
				  "dedupe-flags", GS_APP_QUERY_DEDUPE_FLAGS_DEFAULT,
				  "sort-func", gs_utils_app_sort_match_value,
				  NULL);
	plugin_job = gs_plugin_job_list_apps_new (query, GS_PLUGIN_LIST_APPS_FLAGS_NONE);

	gs_plugin_loader_job_process (plugin_loader, plugin_job, NULL, &error);
	list = gs_plugin_job_list_apps_get_result_list (GS_PLUGIN_JOB_LIST_APPS (plugin_job));
	gs_test_flush_main_context ();
	g_assert_no_error (error);
	g_assert_nonnull (list);

	/* make sure there is at least one entry, the parent app */
	g_assert_cmpint (gs_app_list_length (list), >=, 1);
	app = gs_app_list_index (list, 0);
	g_assert_cmpstr (gs_app_get_id (app), ==, "arachne.desktop");
	g_assert_cmpint (gs_app_get_kind (app), ==, AS_COMPONENT_KIND_DESKTOP_APP);
}

/* Returns the ID the catalogue has for the package @pkgname, if any */
static gchar *
dup_id_for_package (GsPluginLoader *plugin_loader,
		    const gchar    *pkgname)
{
	gboolean ret;
	g_autoptr(GError) error = NULL;
	g_autoptr(GsApp) app = gs_app_new (NULL);
	g_autoptr(GsPluginJob) plugin_job = NULL;

	gs_app_set_bundle_kind (app, AS_BUNDLE_KIND_PACKAGE);
	gs_app_add_source (app, pkgname);
	plugin_job = gs_plugin_job_refine_new_for_app (app,
						       GS_PLUGIN_REFINE_FLAGS_NONE,
						       GS_PLUGIN_REFINE_REQUIRE_FLAGS_ICON);
	ret = gs_plugin_loader_job_process (plugin_loader, plugin_job, NULL, &error);
	gs_test_flush_main_context ();
	g_assert_no_error (error);
	g_assert_true (ret);

	return g_strdup (gs_app_get_id (app));
}

/* The store leaves the web apps of a catalogue out, by either name of their
 * type: the package of one is a package like any other. */
static void
gs_plugins_core_web_apps_func (GsPluginLoader *plugin_loader)
{
	g_autofree gchar *desktop_id = NULL;
	g_autofree gchar *web_id = NULL;
	g_autofree gchar *old_web_id = NULL;

	/* drop all caches */
	gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	desktop_id = dup_id_for_package (plugin_loader, "cockpit-client");
	g_assert_cmpstr (desktop_id, ==, "cockpit-client.desktop");

	web_id = dup_id_for_package (plugin_loader, "cockpit");
	g_assert_null (web_id);
	old_web_id = dup_id_for_package (plugin_loader, "oldcockpit");
	g_assert_null (old_web_id);
}

static void
gs_plugins_core_os_release_func (GsPluginLoader *plugin_loader)
{
	gboolean ret;
	g_autoptr(GsApp) app = NULL;
	g_autoptr(GsApp) app3 = NULL;
	g_autoptr(GsPluginJob) plugin_job = NULL;
	g_autoptr(GError) error = NULL;

	/* drop all caches */
	gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	/* refine system application */
	app = app_create (plugin_loader, "*/*/*/system/*", &error);
	g_assert_no_error (error);
	g_assert_nonnull (app);
	plugin_job = gs_plugin_job_refine_new_for_app (app,
						       GS_PLUGIN_REFINE_FLAGS_NONE,
						       GS_PLUGIN_REFINE_REQUIRE_FLAGS_URL |
						       GS_PLUGIN_REFINE_REQUIRE_FLAGS_VERSION);
	ret = gs_plugin_loader_job_process (plugin_loader, plugin_job, NULL, &error);
	gs_test_flush_main_context ();
	g_assert_no_error (error);
	g_assert_true (ret);

	/* make sure there is valid content */
	g_assert_cmpstr (gs_app_get_id (app), ==, "debian.www.debian-13");
	g_assert_cmpint (gs_app_get_kind (app), ==, AS_COMPONENT_KIND_OPERATING_SYSTEM);
	g_assert_cmpint (gs_app_get_state (app), ==, GS_APP_STATE_INSTALLED);
	g_assert_cmpstr (gs_app_get_name (app), ==, "Debian GNU/Linux");
	g_assert_cmpstr (gs_app_get_version (app), ==, "13");
	g_assert_cmpstr (gs_app_get_url (app, AS_URL_KIND_HOMEPAGE), ==,
			 "https://www.debian.org/");
	g_assert_cmpstr (gs_app_get_metadata_item (app, "GnomeSoftware::CpeName"), ==,
			 "cpe:/o:debian:debian_linux:13");

	/* this comes from appstream */
	g_assert_cmpstr (gs_app_get_summary (app), ==, "The universal operating system");

	/* check we can get this by the old name too */
	app3 = app_create (plugin_loader, "*/*/*/system/*", &error);
	g_assert_no_error (error);
	g_assert_nonnull (app3);
	g_assert_true (app3 == app);
}

static void
gs_plugins_core_generic_updates_func (GsPluginLoader *plugin_loader)
{
	gboolean ret;
	GsApp *os_update;
	GsAppList *related;
	g_autoptr(GsPluginJob) plugin_job = NULL;
	g_autoptr(GsPluginJob) plugin_job2 = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GsApp) app1 = NULL;
	g_autoptr(GsApp) app2 = NULL;
	g_autoptr(GsApp) app_wildcard = NULL;
	g_autoptr(GsAppList) list = NULL;
	g_autoptr(GsAppList) list_wildcard = NULL;
	GsAppList *result_list;
	GsAppList *result_list_wildcard;

	/* drop all caches */
	gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	/* create a list with generic apps */
	list = gs_app_list_new ();
	app1 = gs_app_new ("package1");
	app2 = gs_app_new ("package2");
	gs_app_set_kind (app1, AS_COMPONENT_KIND_GENERIC);
	gs_app_set_kind (app2, AS_COMPONENT_KIND_GENERIC);
	gs_app_set_bundle_kind (app1, AS_BUNDLE_KIND_PACKAGE);
	gs_app_set_bundle_kind (app2, AS_BUNDLE_KIND_PACKAGE);
	gs_app_set_scope (app1, AS_COMPONENT_SCOPE_SYSTEM);
	gs_app_set_scope (app2, AS_COMPONENT_SCOPE_SYSTEM);
	gs_app_set_state (app1, GS_APP_STATE_UPDATABLE);
	gs_app_set_state (app2, GS_APP_STATE_UPDATABLE);
	gs_app_add_source (app1, "package1");
	gs_app_add_source (app2, "package2");
	gs_app_list_add (list, app1);
	gs_app_list_add (list, app2);

	/* refine to make the generic-updates plugin merge them into a single OsUpdate item */
	plugin_job = gs_plugin_job_refine_new (list, GS_PLUGIN_REFINE_FLAGS_NONE, GS_PLUGIN_REFINE_REQUIRE_FLAGS_UPDATE_DETAILS);
	ret = gs_plugin_loader_job_process (plugin_loader, plugin_job, NULL, &error);
	gs_test_flush_main_context ();
	g_assert_no_error (error);
	g_assert_true (ret);

	/* make sure there is one entry, the os update */
	result_list = gs_plugin_job_refine_get_result_list (GS_PLUGIN_JOB_REFINE (plugin_job));
	g_assert_cmpint (gs_app_list_length (result_list), ==, 1);
	os_update = gs_app_list_index (result_list, 0);

	/* make sure the os update is valid */
	g_assert_cmpstr (gs_app_get_id (os_update), ==, "org.gnome.Software.OsUpdate");
	g_assert_cmpint (gs_app_get_kind (os_update), ==, AS_COMPONENT_KIND_GENERIC);
	g_assert_cmpint (gs_app_get_special_kind (os_update), ==, GS_APP_SPECIAL_KIND_OS_UPDATE);
	g_assert_true (gs_app_has_quirk (os_update, GS_APP_QUIRK_IS_PROXY));

	/* must have two related apps, the ones we added earlier */
	related = gs_app_get_related (os_update);
	g_assert_cmpint (gs_app_list_length (related), ==, 2);

	/* another test to make sure that we don't get an OsUpdate item created for wildcard apps */
	list_wildcard = gs_app_list_new ();
	app_wildcard = gs_app_new ("nosuchapp.desktop");
	gs_app_add_quirk (app_wildcard, GS_APP_QUIRK_IS_WILDCARD);
	gs_app_set_kind (app_wildcard, AS_COMPONENT_KIND_GENERIC);
	gs_app_list_add (list_wildcard, app_wildcard);
	plugin_job2 = gs_plugin_job_refine_new (list_wildcard, GS_PLUGIN_REFINE_FLAGS_NONE, GS_PLUGIN_REFINE_REQUIRE_FLAGS_UPDATE_DETAILS);
	ret = gs_plugin_loader_job_process (plugin_loader, plugin_job2, NULL, &error);
	gs_test_flush_main_context ();
	g_assert_no_error (error);
	g_assert_true (ret);
	result_list_wildcard = gs_plugin_job_refine_get_result_list (GS_PLUGIN_JOB_REFINE (plugin_job2));

	/* no OsUpdate item created */
	for (guint i = 0; i < gs_app_list_length (result_list_wildcard); i++) {
		GsApp *app_tmp = gs_app_list_index (result_list_wildcard, i);
		g_assert_cmpint (gs_app_get_kind (app_tmp), !=, AS_COMPONENT_KIND_GENERIC);
		g_assert_cmpint (gs_app_get_special_kind (app_tmp), !=, GS_APP_SPECIAL_KIND_OS_UPDATE);
		g_assert_false (gs_app_has_quirk (app_tmp, GS_APP_QUIRK_IS_PROXY));
	}
}

/* An app whose own origin is none of the official repositories is official
 * all the same when its package comes from one, which the data of the
 * package's ID names. An installed package has something before the origin
 * there, which is no part of it: "installed:" or, from PackageKit's apt
 * backend, how the package came to be installed. */
static void
gs_plugins_core_provenance_func (GsPluginLoader *plugin_loader)
{
	const struct {
		const gchar *source_id;
		gboolean official;
	} vectors[] = {
		{ "hello;2.12-1;amd64;debian-testing-main", TRUE },
		{ "hello;2.12-1;amd64;installed:debian-testing-main", TRUE },
		{ "hello;2.12-1;amd64;manual:debian-testing-main", TRUE },
		{ "hello;2.12-1;amd64;auto:debian-testing-main", TRUE },
		{ "hello;2.12-1;amd64;manual:code_stable-stable-main", FALSE },
		{ "hello;2.12-1;amd64;manual:local", FALSE },
	};

	/* drop all caches */
	gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_autofree gchar *id = g_strdup_printf ("hello%" G_GSIZE_FORMAT, i);
		g_autoptr(GsApp) app = gs_app_new (id);
		g_autoptr(GsPluginJob) plugin_job = NULL;
		g_autoptr(GError) error = NULL;
		gboolean ret;

		g_test_message ("%s", vectors[i].source_id);

		gs_app_add_source_id (app, vectors[i].source_id);
		plugin_job = gs_plugin_job_refine_new_for_app (app,
							       GS_PLUGIN_REFINE_FLAGS_NONE,
							       GS_PLUGIN_REFINE_REQUIRE_FLAGS_PROVENANCE);
		ret = gs_plugin_loader_job_process (plugin_loader, plugin_job, NULL, &error);
		gs_test_flush_main_context ();
		g_assert_no_error (error);
		g_assert_true (ret);

		g_assert_cmpint (gs_app_has_quirk (app, GS_APP_QUIRK_PROVENANCE), ==, vectors[i].official);
	}
}

static gboolean
refine_provenance (GsPluginLoader *plugin_loader,
                   GsApp          *app)
{
	g_autoptr(GsPluginJob) plugin_job = NULL;
	g_autoptr(GError) error = NULL;
	gboolean ret;

	plugin_job = gs_plugin_job_refine_new_for_app (app,
						       GS_PLUGIN_REFINE_FLAGS_NONE,
						       GS_PLUGIN_REFINE_REQUIRE_FLAGS_PROVENANCE);
	ret = gs_plugin_loader_job_process (plugin_loader, plugin_job, NULL, &error);
	gs_test_flush_main_context ();
	g_assert_no_error (error);
	g_assert_true (ret);

	return gs_app_has_quirk (app, GS_APP_QUIRK_PROVENANCE);
}

/* The origin of a package is what its source says of itself. Where the keys
 * which sign the official repositories are set, a package with the origin
 * of one is official only when the plugin of its source found such a key
 * on the source, and no longer when it stops finding one. */
static void
gs_plugins_core_provenance_signed_func (GsPluginLoader *plugin_loader)
{
	const gchar * const keyrings[] = { "/usr/share/keyrings/example-archive-keyring.gpg", NULL };
	g_autoptr(GSettings) settings = g_settings_new ("org.gnome.software");
	g_autoptr(GsApp) app_unsigned = gs_app_new ("unsigned");
	g_autoptr(GsApp) app_signed = gs_app_new ("signed");
	g_autoptr(GsApp) app_catalogue = gs_app_new ("catalogue");
	g_autoptr(GsApp) app_other = gs_app_new ("other");

	/* the plugin reads the keyrings when it is made */
	g_settings_set_strv (settings, "official-repos-keyrings", keyrings);
	gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	/* a source which says "Debian" and has no such key */
	gs_app_set_bundle_kind (app_unsigned, AS_BUNDLE_KIND_PACKAGE);
	gs_app_add_source_id (app_unsigned, "hello;2.12-1;amd64;debian-testing-main");
	g_assert_false (refine_provenance (plugin_loader, app_unsigned));

	/* the word of a catalogue */
	gs_app_set_bundle_kind (app_catalogue, AS_BUNDLE_KIND_PACKAGE);
	gs_app_set_origin (app_catalogue, "debian-forky-main");
	g_assert_false (refine_provenance (plugin_loader, app_catalogue));

	gs_app_set_bundle_kind (app_signed, AS_BUNDLE_KIND_PACKAGE);
	gs_app_add_source_id (app_signed, "hello;2.12-1;amd64;debian-testing-main");
	gs_app_add_quirk (app_signed, GS_APP_QUIRK_SOURCE_VERIFIED);
	g_assert_true (refine_provenance (plugin_loader, app_signed));

	/* the package comes from another source now */
	gs_app_remove_quirk (app_signed, GS_APP_QUIRK_SOURCE_VERIFIED);
	g_assert_false (refine_provenance (plugin_loader, app_signed));

	/* a signed source which is none of the official repositories */
	gs_app_set_bundle_kind (app_other, AS_BUNDLE_KIND_PACKAGE);
	gs_app_add_source_id (app_other, "code;1.0;amd64;code_stable-stable-main");
	gs_app_add_quirk (app_other, GS_APP_QUIRK_SOURCE_VERIFIED);
	g_assert_false (refine_provenance (plugin_loader, app_other));

	g_settings_reset (settings, "official-repos-keyrings");
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

	/* without keyrings the origin decides, as before */
	g_assert_true (refine_provenance (plugin_loader, app_unsigned));
}

/* The name of a Flatpak remote is up to who adds it, or to the name of the
 * file it is added from, so neither the remote nor its apps are official for
 * having the name of an official repository, whether or not the keys which
 * sign those are set. */
static void
gs_plugins_core_provenance_flatpak_func (GsPluginLoader *plugin_loader)
{
	const gchar * const no_keyrings[] = { NULL };
	const gchar * const keyrings[] = { "/usr/share/keyrings/example-archive-keyring.gpg", NULL };
	const gchar * const * const vectors[] = { no_keyrings, keyrings };
	g_autoptr(GSettings) settings = g_settings_new ("org.gnome.software");

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_autoptr(GsApp) app = gs_app_new ("org.example.App");
		g_autoptr(GsApp) remote = gs_app_new ("debian-apps");
		g_autoptr(GsApp) repository = gs_app_new ("debian-apps");

		/* the plugin reads the keyrings when it is made */
		g_settings_set_strv (settings, "official-repos-keyrings", vectors[i]);
		gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
		gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

		gs_app_set_bundle_kind (app, AS_BUNDLE_KIND_FLATPAK);
		gs_app_set_scope (app, AS_COMPONENT_SCOPE_SYSTEM);
		gs_app_set_origin (app, "debian-apps");
		g_assert_false (refine_provenance (plugin_loader, app));

		gs_app_set_kind (remote, AS_COMPONENT_KIND_REPOSITORY);
		gs_app_set_bundle_kind (remote, AS_BUNDLE_KIND_FLATPAK);
		gs_app_set_scope (remote, AS_COMPONENT_SCOPE_SYSTEM);
		g_assert_false (refine_provenance (plugin_loader, remote));

		/* a repository of packages goes by its name, as before */
		gs_app_set_kind (repository, AS_COMPONENT_KIND_REPOSITORY);
		gs_app_set_bundle_kind (repository, AS_BUNDLE_KIND_PACKAGE);
		gs_app_set_scope (repository, AS_COMPONENT_SCOPE_SYSTEM);
		g_assert_true (refine_provenance (plugin_loader, repository));
	}

	g_settings_reset (settings, "official-repos-keyrings");
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);
}

/* A package file is from whoever made it. With the name of an installed
 * package the app has the ID of that package too, and with the ID of an app
 * in the catalogue it has the catalogue's origin, and neither says where the
 * file is from. */
static void
gs_plugins_core_provenance_file_func (GsPluginLoader *plugin_loader)
{
	const gchar * const no_keyrings[] = { NULL };
	const gchar * const keyrings[] = { "/usr/share/keyrings/example-archive-keyring.gpg", NULL };
	const gchar * const * const vectors[] = { no_keyrings, keyrings };
	g_autoptr(GSettings) settings = g_settings_new ("org.gnome.software");

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_autoptr(GsApp) app = gs_app_new ("org.example.Calculator.desktop");
		g_autoptr(GFile) file = g_file_new_for_path ("/home/user/Downloads/calculator.deb");

		/* the plugin reads the keyrings when it is made */
		g_settings_set_strv (settings, "official-repos-keyrings", vectors[i]);
		gs_utils_rmtree (g_getenv ("GS_TEST_CACHEDIR"), NULL);
		gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);

		gs_app_set_bundle_kind (app, AS_BUNDLE_KIND_PACKAGE);
		gs_app_set_origin (app, "debian-forky-main");
		gs_app_add_source_id (app, "calculator;99.0-1;amd64;local");
		gs_app_add_source_id (app, "calculator;50.0-1;amd64;manual:debian-testing-main");
		gs_app_add_quirk (app, GS_APP_QUIRK_SOURCE_VERIFIED);
		gs_app_set_local_file (app, file);
		g_assert_false (refine_provenance (plugin_loader, app));

		/* the same app without the file is the installed one */
		gs_app_set_local_file (app, NULL);
		g_assert_true (refine_provenance (plugin_loader, app));

		/* and stops being official when it is of a file */
		gs_app_set_local_file (app, file);
		g_assert_false (refine_provenance (plugin_loader, app));
	}

	g_settings_reset (settings, "official-repos-keyrings");
	gs_test_reinitialise_plugin_loader (plugin_loader, allowlist, NULL);
}

int
main (int argc, char **argv)
{
	g_autofree gchar *tmp_root = NULL;
	gboolean ret;
	int retval;
	g_autofree gchar *os_release_filename = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GsPluginLoader) plugin_loader = NULL;
	const gchar *xml;

	/* While we use %G_TEST_OPTION_ISOLATE_DIRS to create temporary directories
	 * for each of the tests, we want to use the system MIME registry, assuming
	 * that it exists and correctly has shared-mime-info installed. */
	g_content_type_set_mime_dirs (NULL);

	/* Similarly, add the system-wide icon theme path before it’s
	 * overwritten by %G_TEST_OPTION_ISOLATE_DIRS. */
	gs_test_expose_icon_theme_paths ();

	gs_test_init (&argc, &argv);

	/* Use a common cache directory for all tests, since the appstream
	 * plugin uses it and cannot be reinitialised for each test. */
	tmp_root = g_dir_make_tmp ("gnome-software-core-test-XXXXXX", NULL);
	g_assert_nonnull (tmp_root);
	g_setenv ("GS_TEST_CACHEDIR", tmp_root, TRUE);

	os_release_filename = g_test_build_filename (G_TEST_DIST, "os-release", NULL);
	g_assert_nonnull (os_release_filename);
	g_setenv ("GS_TEST_OS_RELEASE_FILENAME", os_release_filename, TRUE);

	/* the official repositories, as the provenance plugin reads them
	 * when it is made */
	g_setenv ("GS_TEST_PROVENANCE_SOURCES", "debian-*", TRUE);

	/* fake some data */
	xml = "<?xml version=\"1.0\"?>\n"
		"<components origin=\"yellow\" version=\"0.9\">\n"
		"  <component type=\"desktop\">\n"
		"    <id>arachne.desktop</id>\n"
		"    <name>test</name>\n"
		"    <summary>Test</summary>\n"
		"    <icon type=\"stock\">system-file-manager</icon>\n"
		"    <pkgname>arachne</pkgname>\n"
		"  </component>\n"
		"  <component type=\"os-upgrade\">\n"
		"    <id>debian.www.debian-13</id>\n"
		"    <name>Debian GNU/Linux</name>\n"
		"    <summary>The universal operating system</summary>\n"
		"    <pkgname>base-files</pkgname>\n"
		"  </component>\n"
		/* a component without an ID: the index of the components
		 * by ID took its NULL as a key and crashed on the first
		 * refine, and the search for "yellow", which matches it,
		 * never ended */
		"  <component type=\"desktop\">\n"
		"    <id/>\n"
		"    <name>nameless</name>\n"
		"    <summary>A component whose ID is empty</summary>\n"
		"    <pkgname>nameless</pkgname>\n"
		"  </component>\n"
		"  <component type=\"web-application\">\n"
		"    <id>org.test.cockpit</id>\n"
		"    <name>Cockpit</name>\n"
		"    <summary>A web app</summary>\n"
		"    <icon type=\"stock\">system-file-manager</icon>\n"
		"    <pkgname>cockpit</pkgname>\n"
		"  </component>\n"
		"  <component type=\"webapp\">\n"
		"    <id>org.test.oldcockpit</id>\n"
		"    <name>Cockpit</name>\n"
		"    <summary>A web app of an older catalogue</summary>\n"
		"    <icon type=\"stock\">system-file-manager</icon>\n"
		"    <pkgname>oldcockpit</pkgname>\n"
		"  </component>\n"
		"  <component type=\"desktop-application\">\n"
		"    <id>cockpit-client.desktop</id>\n"
		"    <name>Cockpit Client</name>\n"
		"    <summary>A desktop app</summary>\n"
		"    <icon type=\"stock\">system-file-manager</icon>\n"
		"    <pkgname>cockpit-client</pkgname>\n"
		"  </component>\n"
		"  <info>\n"
		"    <scope>user</scope>\n"
		"  </info>\n"
		"</components>\n";
	g_setenv ("GS_TEST_APPSTREAM_XML", xml, TRUE);

	/* we can only load this once per process */
	plugin_loader = gs_plugin_loader_new (NULL, NULL);
	gs_plugin_loader_add_location (plugin_loader, LOCALPLUGINDIR);
	ret = gs_plugin_loader_setup (plugin_loader,
				      allowlist,
				      NULL,
				      NULL,
				      &error);
	g_assert_no_error (error);
	g_assert_true (ret);

	/* plugin tests go here */
	g_test_add_data_func ("/gnome-software/plugins/core/search-repo-name",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_search_repo_name_func);
	g_test_add_data_func ("/gnome-software/plugins/core/web-apps",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_web_apps_func);
	g_test_add_data_func ("/gnome-software/plugins/core/os-release",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_os_release_func);
	g_test_add_data_func ("/gnome-software/plugins/core/generic-updates",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_generic_updates_func);
	g_test_add_data_func ("/gnome-software/plugins/core/provenance",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_provenance_func);
	g_test_add_data_func ("/gnome-software/plugins/core/provenance/signed",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_provenance_signed_func);
	g_test_add_data_func ("/gnome-software/plugins/core/provenance/flatpak",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_provenance_flatpak_func);
	g_test_add_data_func ("/gnome-software/plugins/core/provenance/file",
			      plugin_loader,
			      (GTestDataFunc) gs_plugins_core_provenance_file_func);
	retval = g_test_run ();

	/* Clean up. */
	gs_utils_rmtree (tmp_root, NULL);

	return retval;
}
