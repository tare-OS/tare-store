/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <packagekit-glib2/packagekit.h>

#include "gnome-software-private.h"

#include "gs-test.h"
#include "packagekit-common.h"

/* An app with no origin yet takes the one in its package's ID. An installed
 * package has something before it, which is no part of the origin:
 * "installed:" or, from PackageKit's apt backend, how the package came to be
 * installed. With it left in, the origin of a package of Debian's matched
 * none of the official repositories. */
static void
gs_plugins_packagekit_origin_func (void)
{
	const struct {
		const gchar *package_id;
		const gchar *origin;
	} vectors[] = {
		{ "hello;2.12-1;amd64;debian-testing-main", "debian-testing-main" },
		{ "hello;2.12-1;amd64;installed:debian-testing-main", "debian-testing-main" },
		{ "hello;2.12-1;amd64;manual:debian-testing-main", "debian-testing-main" },
		{ "hello;2.12-1;amd64;auto:debian-testing-main", "debian-testing-main" },
		{ "hello;2.12-1;amd64;manual:local", "local" },
	};

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_autoptr(GsApp) app = gs_app_new (NULL);
		g_autoptr(PkPackage) package = pk_package_new ();
		g_autoptr(GError) error = NULL;
		gboolean ret;

		g_test_message ("%s", vectors[i].package_id);

		ret = pk_package_set_id (package, vectors[i].package_id, &error);
		g_assert_no_error (error);
		g_assert_true (ret);

		gs_plugin_packagekit_set_metadata_from_package (NULL, app, package);
		g_assert_cmpstr (gs_app_get_origin (app), ==, vectors[i].origin);
	}
}

int
main (int argc, char **argv)
{
	gs_test_init (&argc, &argv);

	g_test_add_func ("/gnome-software/plugins/packagekit/origin",
			 gs_plugins_packagekit_origin_func);

	return g_test_run ();
}
