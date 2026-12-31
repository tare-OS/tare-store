/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2026 Jake White
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>

#include "gnome-software-private.h"

#include "gs-appstream.h"
#include "gs-test.h"

static gchar *
create_desktop_dir (const gchar *name)
{
	g_autofree gchar *dir = g_build_filename (g_get_user_data_dir (), name, NULL);
	g_autofree gchar *basename = g_strdup_printf ("org.example.%s.desktop", name);
	g_autofree gchar *filename = g_build_filename (dir, basename, NULL);
	g_autofree gchar *contents = g_strdup_printf ("[Desktop Entry]\n"
						      "Type=Application\n"
						      "Name=%s\n"
						      "Exec=%s\n",
						      name, name);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
	g_file_set_contents (filename, contents, -1, &error);
	g_assert_no_error (error);

	return g_steal_pointer (&dir);
}

static void
merge_desktop_dir (const gchar *dir)
{
	g_autoptr(XbBuilder) builder = xb_builder_new ();
	g_autoptr(GPtrArray) desktop_paths = g_ptr_array_new ();

	g_ptr_array_add (desktop_paths, (gpointer) dir);
	gs_appstream_add_data_merge_fixup (builder, NULL, desktop_paths, NULL);
}

/* Returns the merge-desktop cache files, sorted by name */
static GPtrArray *
list_desktop_caches (const gchar *cache_dir)
{
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *name;

	dir = g_dir_open (cache_dir, 0, &error);
	g_assert_no_error (error);
	while ((name = g_dir_read_name (dir)) != NULL) {
		if (g_str_has_prefix (name, "merge-desktop"))
			g_ptr_array_add (names, g_strdup (name));
	}
	g_ptr_array_sort_values (names, (GCompareFunc) g_strcmp0);

	return g_steal_pointer (&names);
}

static void
gs_appstream_merge_cache_func (void)
{
	g_autofree gchar *cache_root = g_build_filename (g_get_user_cache_dir (), "gs-test", NULL);
	g_autofree gchar *cache_dir = g_build_filename (cache_root, "appstream", NULL);
	g_autofree gchar *legacy_fn = g_build_filename (cache_dir, "merge-desktop.xmlb", NULL);
	g_autofree gchar *dir_a = create_desktop_dir ("AppA");
	g_autofree gchar *dir_b = create_desktop_dir ("AppB");
	g_autofree gchar *cache_a = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	GStatBuf st_before, st_after;

	g_setenv ("GS_TEST_CACHEDIR", cache_root, TRUE);

	/* the file older versions shared between all the callers */
	g_assert_cmpint (g_mkdir_with_parents (cache_dir, 0755), ==, 0);
	g_file_set_contents (legacy_fn, "", -1, &error);
	g_assert_no_error (error);

	merge_desktop_dir (dir_a);
	names = list_desktop_caches (cache_dir);
	g_assert_cmpuint (names->len, ==, 1);
	cache_a = g_build_filename (cache_dir, g_ptr_array_index (names, 0), NULL);
	g_clear_pointer (&names, g_ptr_array_unref);
	g_assert_false (g_file_test (legacy_fn, G_FILE_TEST_EXISTS));

	/* different sources get their own cache file */
	merge_desktop_dir (dir_b);
	names = list_desktop_caches (cache_dir);
	g_assert_cmpuint (names->len, ==, 2);
	g_clear_pointer (&names, g_ptr_array_unref);

	/* and the first one is still valid, so it is not compiled again */
	g_assert_cmpint (g_stat (cache_a, &st_before), ==, 0);
	merge_desktop_dir (dir_a);
	g_assert_cmpint (g_stat (cache_a, &st_after), ==, 0);
	g_assert_cmpuint (st_before.st_ino, ==, st_after.st_ino);
	g_assert_cmpint (st_before.st_mtime, ==, st_after.st_mtime);

	names = list_desktop_caches (cache_dir);
	g_assert_cmpuint (names->len, ==, 2);

	gs_utils_rmtree (cache_root, NULL);
}

/* The catalogue entries of the packages, as Tare's sources of them have it */
static const gchar *packages_xml =
	"<?xml version=\"1.0\"?>\n"
	"<components version=\"1.0\" origin=\"packages\">\n"
	"  <component type=\"desktop-application\">\n"
	"    <id>com.anthropic.Claude.desktop</id>\n"
	"    <pkgname>claude-desktop</pkgname>\n"
	"  </component>\n"
	"  <component type=\"desktop-application\">\n"
	"    <id>com.microsoft.VSCode.desktop</id>\n"
	"    <pkgname>code</pkgname>\n"
	"    <provides>\n"
	"      <binary>code</binary>\n"
	"    </provides>\n"
	"  </component>\n"
	"  <component type=\"desktop-application\">\n"
	"    <id>org.example.Other.desktop</id>\n"
	"    <pkgname>other</pkgname>\n"
	"  </component>\n"
	"</components>\n";

/* Whether the app with the ID @id has the one with @alternate_id as an
 * alternate in @silo */
static gboolean
has_alternate (XbSilo      *silo,
	       const gchar *id,
	       const gchar *alternate_id)
{
	g_autoptr(GsApp) app = gs_app_new (id);
	g_autoptr(GsAppList) list = gs_app_list_new ();
	g_autoptr(GError) error = NULL;

	gs_appstream_add_alternates (silo, app, list, NULL, &error);
	g_assert_no_error (error);

	for (guint i = 0; i < gs_app_list_length (list); i++) {
		if (g_strcmp0 (gs_app_get_id (gs_app_list_index (list, i)), alternate_id) == 0)
			return TRUE;
	}

	return FALSE;
}

/* The file the store installs, which says which package and which Flatpak are
 * one app though their IDs differ */
static void
gs_appstream_merge_same_apps_func (void)
{
	g_autofree gchar *cache_root = g_build_filename (g_get_user_cache_dir (), "gs-test", NULL);
	g_autofree gchar *same_apps_fn = g_build_filename (TESTDATADIR, "catalog", "tare-store-same-apps.xml", NULL);
	g_autoptr(XbBuilder) builder = xb_builder_new ();
	g_autoptr(XbBuilderSource) source = xb_builder_source_new ();
	g_autoptr(GPtrArray) appstream_paths = g_ptr_array_new ();
	g_autoptr(GPtrArray) components = NULL;
	g_autoptr(GFile) same_apps_file = g_file_new_for_path (same_apps_fn);
	g_autoptr(XbBuilder) same_apps_builder = xb_builder_new ();
	g_autoptr(XbBuilderSource) same_apps_source = xb_builder_source_new ();
	g_autoptr(XbSilo) same_apps_silo = NULL;
	g_autoptr(XbSilo) silo = NULL;
	g_autoptr(GError) error = NULL;
	const struct {
		const gchar *package_id;
		const gchar *flatpak_id;
	} same_apps[] = {
		{ "com.anthropic.Claude.desktop", "com.anthropic.ClaudeDesktop" },
		/* its entry has a <provides> of its own */
		{ "com.microsoft.VSCode.desktop", "com.visualstudio.code" },
	};

	g_setenv ("GS_TEST_CACHEDIR", cache_root, TRUE);

	/* The links are looked up in the file as well as in the merged
	 * catalogue: that one also has what an installed store's copy says */
	xb_builder_source_load_file (same_apps_source, same_apps_file, XB_BUILDER_SOURCE_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	xb_builder_import_source (same_apps_builder, same_apps_source);
	same_apps_silo = xb_builder_compile (same_apps_builder, XB_BUILDER_COMPILE_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);

	xb_builder_source_load_xml (source, packages_xml, XB_BUILDER_SOURCE_FLAG_NONE, &error);
	g_assert_no_error (error);
	xb_builder_import_source (builder, source);
	g_ptr_array_add (appstream_paths, same_apps_fn);
	gs_appstream_add_data_merge_fixup (builder, appstream_paths, NULL, NULL);
	silo = xb_builder_compile (builder, XB_BUILDER_COMPILE_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);

	/* each source leads to the other */
	for (gsize i = 0; i < G_N_ELEMENTS (same_apps); i++) {
		g_test_message ("%s and %s", same_apps[i].package_id, same_apps[i].flatpak_id);
		g_assert_true (has_alternate (same_apps_silo, same_apps[i].package_id, same_apps[i].flatpak_id));
		g_assert_true (has_alternate (silo, same_apps[i].package_id, same_apps[i].flatpak_id));
		g_assert_true (has_alternate (silo, same_apps[i].flatpak_id, same_apps[i].package_id));
	}
	g_assert_false (has_alternate (silo, "org.example.Other.desktop", "com.visualstudio.code"));

	/* the file adds no app: Firefox, which is in it, is not in the catalogue */
	components = xb_silo_query (silo, "components/component", 0, &error);
	g_assert_no_error (error);
	g_assert_cmpuint (components->len, ==, 3);

	gs_utils_rmtree (cache_root, NULL);
}

int
main (int argc, char **argv)
{
	gs_test_init (&argc, &argv);

	g_test_add_func ("/gnome-software/lib/appstream/merge-cache", gs_appstream_merge_cache_func);
	g_test_add_func ("/gnome-software/lib/appstream/merge-same-apps", gs_appstream_merge_same_apps_func);

	return g_test_run ();
}
