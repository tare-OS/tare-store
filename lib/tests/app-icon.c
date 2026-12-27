/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>

#include "gnome-software-private.h"

/* The icon gs_app_get_icon_for_size() chooses: the icon theme is asked
 * first, by the name the catalogue gives and by the app's ID, and the
 * catalogue's pictures are what is left when the theme has no icon large
 * enough. The theme of the tests has two drawings of any size,
 * org.example.Drawn and org.example.Other, and org.example.Tiny at 16 px
 * only. */

static gchar *picture_path = NULL;

static void
write_file (const gchar *dir,
	    const gchar *name,
	    const gchar *contents)
{
	g_autofree gchar *path = g_build_filename (dir, name, NULL);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
	g_file_set_contents (path, contents, -1, &error);
	g_assert_no_error (error);
}

static void
make_theme (const gchar *tmp)
{
	g_autofree gchar *theme = g_build_filename (tmp, "icons", "hicolor", NULL);
	g_autofree gchar *scalable = g_build_filename (theme, "scalable", "apps", NULL);
	g_autofree gchar *tiny = g_build_filename (theme, "16x16", "apps", NULL);
	g_autofree gchar *search_path = g_build_filename (tmp, "icons", NULL);
	const gchar *svg = "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'/>";

	write_file (theme, "index.theme",
		    "[Icon Theme]\n"
		    "Name=Hicolor\n"
		    "Comment=The theme of the tests\n"
		    "Directories=scalable/apps,16x16/apps\n"
		    "\n"
		    "[scalable/apps]\n"
		    "Size=64\n"
		    "MinSize=8\n"
		    "MaxSize=512\n"
		    "Type=Scalable\n"
		    "Context=Applications\n"
		    "\n"
		    "[16x16/apps]\n"
		    "Size=16\n"
		    "Type=Fixed\n"
		    "Context=Applications\n");
	write_file (scalable, "org.example.Drawn.svg", svg);
	write_file (scalable, "org.example.Other.svg", svg);
	write_file (tiny, "org.example.Tiny.svg", svg);

	/* a catalogue picture only has to exist to be chosen */
	write_file (tmp, "picture.png", "");
	picture_path = g_build_filename (tmp, "picture.png", NULL);

	g_setenv ("GS_TEST_ICON_THEME_PATH", search_path, TRUE);
}

/* An app with a catalogue picture @width px wide */
static GsApp *
app_with_picture (const gchar *id,
		  guint        width)
{
	GsApp *app = gs_app_new (id);
	g_autoptr(GFile) file = g_file_new_for_path (picture_path);
	g_autoptr(GIcon) picture = g_file_icon_new (file);

	gs_icon_set_width (picture, width);
	gs_icon_set_height (picture, width);
	gs_app_add_icon (app, picture);
	return app;
}

/* Gives @app the icon name of its catalogue entry */
static void
add_stock_name (GsApp       *app,
		const gchar *name)
{
	g_autoptr(GIcon) stock = g_themed_icon_new (name);

	gs_app_add_icon (app, stock);
}

static void
assert_theme_icon (GIcon       *icon,
		   const gchar *name)
{
	g_assert_true (G_IS_THEMED_ICON (icon));
	g_assert_cmpstr (g_themed_icon_get_names (G_THEMED_ICON (icon))[0], ==, name);
}

static void
test_theme_before_picture (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.App.desktop", 64);
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Drawn");
	icon = gs_app_get_icon_for_size (app, 64, 1, NULL);
	assert_theme_icon (icon, "org.example.Drawn");
}

static void
test_picture_when_theme_lacks_name (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.App.desktop", 64);
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Absent");
	icon = gs_app_get_icon_for_size (app, 64, 1, NULL);
	g_assert_true (G_IS_FILE_ICON (icon));
}

/* A Flatpak app's catalogue gives no icon name: its ID is the name */
static void
test_theme_by_app_id (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.Drawn", 64);
	g_autoptr(GIcon) icon = gs_app_get_icon_for_size (app, 64, 1, NULL);

	assert_theme_icon (icon, "org.example.Drawn");
}

static void
test_theme_by_desktop_id (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.Drawn.desktop", 64);
	g_autoptr(GIcon) icon = gs_app_get_icon_for_size (app, 64, 1, NULL);

	assert_theme_icon (icon, "org.example.Drawn");
}

static void
test_catalogue_name_before_app_id (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.Other", 64);
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Drawn");
	icon = gs_app_get_icon_for_size (app, 64, 1, NULL);
	assert_theme_icon (icon, "org.example.Drawn");
}

/* A 16 px theme icon would be drawn blurred at 64 px */
static void
test_picture_when_theme_icon_too_small (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.App.desktop", 64);
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Tiny");
	icon = gs_app_get_icon_for_size (app, 64, 1, NULL);
	g_assert_true (G_IS_FILE_ICON (icon));
}

static void
test_small_theme_icon_at_its_size (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.App.desktop", 64);
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Tiny");
	icon = gs_app_get_icon_for_size (app, 16, 1, NULL);
	assert_theme_icon (icon, "org.example.Tiny");
}

/* The scale counts: 16 px at twice the scale are 32 px */
static void
test_picture_when_theme_icon_too_small_for_scale (void)
{
	g_autoptr(GsApp) app = app_with_picture ("org.example.App.desktop", 64);
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Tiny");
	icon = gs_app_get_icon_for_size (app, 16, 2, NULL);
	g_assert_true (G_IS_FILE_ICON (icon));
}

/* With no picture, a small theme icon is still better than none */
static void
test_small_theme_icon_without_picture (void)
{
	g_autoptr(GsApp) app = gs_app_new ("org.example.App.desktop");
	g_autoptr(GIcon) icon = NULL;

	add_stock_name (app, "org.example.Tiny");
	icon = gs_app_get_icon_for_size (app, 64, 1, NULL);
	assert_theme_icon (icon, "org.example.Tiny");
}

int
main (int argc, char **argv)
{
	g_autofree gchar *tmp = NULL;
	g_autoptr(GError) error = NULL;
	int ret;

	tmp = g_dir_make_tmp ("gs-app-icon-XXXXXX", &error);
	g_assert_no_error (error);
	make_theme (tmp);

	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/app-icon/theme-before-picture", test_theme_before_picture);
	g_test_add_func ("/app-icon/picture-when-theme-lacks-name", test_picture_when_theme_lacks_name);
	g_test_add_func ("/app-icon/theme-by-app-id", test_theme_by_app_id);
	g_test_add_func ("/app-icon/theme-by-desktop-id", test_theme_by_desktop_id);
	g_test_add_func ("/app-icon/catalogue-name-before-app-id", test_catalogue_name_before_app_id);
	g_test_add_func ("/app-icon/picture-when-theme-icon-too-small", test_picture_when_theme_icon_too_small);
	g_test_add_func ("/app-icon/small-theme-icon-at-its-size", test_small_theme_icon_at_its_size);
	g_test_add_func ("/app-icon/picture-when-theme-icon-too-small-for-scale", test_picture_when_theme_icon_too_small_for_scale);
	g_test_add_func ("/app-icon/small-theme-icon-without-picture", test_small_theme_icon_without_picture);

	ret = g_test_run ();

	gs_utils_rmtree (tmp, NULL);
	g_free (picture_path);
	return ret;
}
