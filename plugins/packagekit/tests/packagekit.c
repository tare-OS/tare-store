/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <packagekit-glib2/packagekit.h>

#include "gnome-software-private.h"

#include "gs-packagekit-apt-hosts.h"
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

/* Writes a Release file as apt keeps it in its lists directory */
static void
write_release (const gchar *lists_dir,
               const gchar *name,
               const gchar *contents)
{
	g_autofree gchar *filename = g_build_filename (lists_dir, name, NULL);
	g_autoptr(GError) error = NULL;

	g_file_set_contents (filename, contents, -1, &error);
	g_assert_no_error (error);
}

/* The lists of a system with Debian's archive, the distribution's own and
 * sources of others, with the origins and suites these sources really give */
static gchar *
make_lists_dir (void)
{
	g_autoptr(GError) error = NULL;
	gchar *lists_dir = g_dir_make_tmp ("gs-apt-lists-XXXXXX", &error);

	g_assert_no_error (error);

	/* signed in the file, and its suite is not its codename */
	write_release (lists_dir, "deb.debian.org_debian_dists_forky_InRelease",
		       "-----BEGIN PGP SIGNED MESSAGE-----\nHash: SHA512\n\n"
		       "Origin: Debian\nLabel: Debian\nSuite: testing\nCodename: forky\n"
		       "Components: main contrib non-free-firmware non-free\n"
		       "MD5Sum:\n 0123456789abcdef 1234 main/binary-amd64/Packages\n");
	write_release (lists_dir, "deb.debian.org_debian_dists_forky-updates_InRelease",
		       "Origin: Debian\nLabel: Debian\nSuite: testing-updates\nCodename: forky-updates\n");
	write_release (lists_dir, "security.debian.org_debian-security_dists_forky-security_InRelease",
		       "Origin: Debian\nLabel: Debian-Security\nSuite: testing-security\nCodename: forky-security\n");
	write_release (lists_dir, "apt.tareos.dev_dists_forky_InRelease",
		       "Codename: forky\nLabel: Tare\nOrigin: Tare\nSuite: forky\n");
	/* an origin with a space, and one with punctuation */
	write_release (lists_dir, "packages.microsoft.com_repos_code_dists_stable_InRelease",
		       "Origin: code stable\nLabel: code stable\nSuite: stable\nCodename: stable\n");
	write_release (lists_dir, "packages.mozilla.org_apt_dists_mozilla_InRelease",
		       "Origin: namespaces/moz-fx-productdelivery-pr-38b5/repositories/mozilla\n"
		       "Label: namespaces/moz-fx-productdelivery-pr-38b5/repositories/mozilla\n"
		       "Suite: mozilla\nCodename: mozilla\n");
	/* signed in a file beside it */
	write_release (lists_dir, "download.docker.com_linux_debian_dists_trixie_Release",
		       "Origin: Docker\nLabel: Docker CE\nSuite: trixie\n");
	write_release (lists_dir, "download.docker.com_linux_debian_dists_trixie_Release.gpg", "signature");
	/* no suite, as a source with all its files in one directory */
	write_release (lists_dir, "developer.download.nvidia.com_compute_cuda_repos_debian13_x86%5f64_InRelease",
		       "Origin: NVIDIA\nLabel: NVIDIA CUDA\n");
	/* a source read from a directory has no host */
	write_release (lists_dir, "_srv_packages_dists_local_InRelease",
		       "Origin: Local\nSuite: local\n");
	/* no origin */
	write_release (lists_dir, "nameless.example.org_dists_stable_InRelease",
		       "Suite: stable\n");
	/* not a Release file */
	write_release (lists_dir, "deb.debian.org_debian_dists_forky_main_binary-amd64_Packages",
		       "Origin: Wrong\nSuite: testing\n");

	return lists_dir;
}

/* The host of an apt source is found by the origin PackageKit gives its
 * packages, and by the one Debian's catalogue gives its apps, which has the
 * codename where PackageKit has the suite. No package named its apt source
 * before, and every one of them read "Unknown source". */
static void
gs_plugins_packagekit_apt_hosts_func (void)
{
	const struct {
		const gchar *origin;
		const gchar *host;
	} vectors[] = {
		/* as PackageKit names them */
		{ "debian-testing-main", "deb.debian.org" },
		{ "debian-testing-non-free-firmware", "deb.debian.org" },
		{ "debian-testing-updates-main", "deb.debian.org" },
		{ "debian-testing-security-main", "security.debian.org" },
		{ "tare-forky-main", "apt.tareos.dev" },
		{ "code_stable-stable-main", "packages.microsoft.com" },
		{ "namespaces_moz_fx_productdelivery_pr_38b5_repositories_mozilla-mozilla-main", "packages.mozilla.org" },
		{ "docker-trixie-stable", "download.docker.com" },
		/* as Debian's catalogue does */
		{ "debian-forky-main", "deb.debian.org" },
		{ "debian-forky-non-free-firmware", "deb.debian.org" },
		{ "debian-forky-security-main", "security.debian.org" },
		/* as a catalogue made for one source does */
		{ "packages.microsoft.com", "packages.microsoft.com" },
		/* no source */
		{ "local", NULL },
		{ "debian", NULL },
		{ "debian-trixie-main", NULL },
		{ "nvidia", NULL },
		{ "wrong-testing-main", NULL },
		{ "local-local-main", NULL },
		{ "", NULL },
		{ NULL, NULL },
	};
	g_autofree gchar *lists_dir = make_lists_dir ();
	g_autofree gchar *missing_dir = g_build_filename (lists_dir, "missing", NULL);
	g_autoptr(GHashTable) hosts = NULL;
	g_autoptr(GHashTable) no_hosts = NULL;

	hosts = gs_packagekit_apt_hosts_load (lists_dir, NULL);
	g_assert_nonnull (hosts);

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_test_message ("%s", vectors[i].origin);
		g_assert_cmpstr (gs_packagekit_apt_hosts_lookup (hosts, vectors[i].origin), ==, vectors[i].host);
	}

	/* nothing is known before the lists are read, or without them */
	g_assert_null (gs_packagekit_apt_hosts_lookup (NULL, "debian-testing-main"));
	no_hosts = gs_packagekit_apt_hosts_load (missing_dir, NULL);
	g_assert_nonnull (no_hosts);
	g_assert_cmpuint (g_hash_table_size (no_hosts), ==, 0);

	gs_utils_rmtree (lists_dir, NULL);
}

/* An app takes the host of the source its package comes from, which the
 * package ID names, over the one its own origin names: the origin of an app
 * is that of its catalogue, which another source may have the package of. */
static void
gs_plugins_packagekit_apt_hosts_app_func (void)
{
	g_autofree gchar *lists_dir = make_lists_dir ();
	g_autoptr(GHashTable) hosts = gs_packagekit_apt_hosts_load (lists_dir, NULL);
	g_autoptr(GsApp) app_catalogue = gs_app_new ("org.example.Catalogue");
	g_autoptr(GsApp) app_installed = gs_app_new ("org.example.Installed");
	g_autoptr(GsApp) app_security = gs_app_new ("org.example.Security");
	g_autoptr(GsApp) app_unknown = gs_app_new ("org.example.Unknown");
	g_autoptr(GsApp) app_kept = gs_app_new ("org.example.Kept");

	/* not resolved yet: by the origin of its catalogue */
	gs_app_set_origin (app_catalogue, "debian-forky-main");
	g_assert_true (gs_packagekit_apt_hosts_refine_app (hosts, app_catalogue));
	g_assert_cmpstr (gs_app_get_origin_hostname (app_catalogue), ==, "deb.debian.org");

	/* installed, with a catalogue which names no source */
	gs_app_set_origin (app_installed, "some-catalogue");
	gs_app_add_source_id (app_installed, "code;1.0;amd64;manual:code_stable-stable-main");
	g_assert_true (gs_packagekit_apt_hosts_refine_app (hosts, app_installed));
	g_assert_cmpstr (gs_app_get_origin_hostname (app_installed), ==, "packages.microsoft.com");

	/* the package comes from another source than the catalogue */
	gs_app_set_origin (app_security, "debian-forky-main");
	gs_app_add_source_id (app_security, "hello;2.12-1;amd64;debian-testing-security-main");
	g_assert_true (gs_packagekit_apt_hosts_refine_app (hosts, app_security));
	g_assert_cmpstr (gs_app_get_origin_hostname (app_security), ==, "security.debian.org");

	/* a package of no source, with a catalogue of none: no hostname */
	gs_app_set_origin (app_unknown, "some-catalogue");
	gs_app_add_source_id (app_unknown, "hello;2.12-1;amd64;manual:local");
	g_assert_false (gs_packagekit_apt_hosts_refine_app (hosts, app_unknown));
	g_assert_null (gs_app_get_origin_hostname (app_unknown));

	/* a hostname is kept */
	gs_app_set_origin (app_kept, "debian-forky-main");
	gs_app_set_origin_hostname (app_kept, "example.org");
	g_assert_true (gs_packagekit_apt_hosts_refine_app (hosts, app_kept));
	g_assert_cmpstr (gs_app_get_origin_hostname (app_kept), ==, "example.org");

	gs_utils_rmtree (lists_dir, NULL);
}

/* Copies the signed Release files of the tests' directory @name into a new
 * lists directory, which the test may add files to */
static gchar *
make_signed_lists_dir (const gchar *name)
{
	g_autofree gchar *source_dir = g_test_build_filename (G_TEST_DIST, name, NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	gchar *lists_dir = g_dir_make_tmp ("gs-apt-lists-XXXXXX", &error);
	const gchar *entry;

	g_assert_no_error (error);
	dir = g_dir_open (source_dir, 0, &error);
	g_assert_no_error (error);
	while ((entry = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *filename = g_build_filename (source_dir, entry, NULL);
		g_autofree gchar *contents = NULL;
		gsize length = 0;

		g_file_get_contents (filename, &contents, &length, &error);
		g_assert_no_error (error);
		g_free (filename);
		filename = g_build_filename (lists_dir, entry, NULL);
		g_file_set_contents (filename, contents, length, &error);
		g_assert_no_error (error);
	}

	return lists_dir;
}

static gboolean
skip_without_sqv (void)
{
	if (g_file_test (GS_PACKAGEKIT_APT_SQV, G_FILE_TEST_IS_EXECUTABLE))
		return FALSE;
	g_test_skip ("sqv is not installed");
	return TRUE;
}

/* A source names its own origin in its Release file, so "Debian" there says
 * nothing about whose the source is. A source is an official one when a key
 * of the official repositories signed its Release file, and only for what
 * the signed text says. */
static void
gs_plugins_packagekit_apt_verified_func (void)
{
	const struct {
		const gchar *origin;
		gboolean verified;
	} vectors[] = {
		/* an InRelease file, by its suite, its codename and its directory */
		{ "debian-testing-main", TRUE },
		{ "debian-forky-main", TRUE },
		{ "debian-testing", TRUE },
		/* a Release file with its signature beside it */
		{ "tare-forky-main", TRUE },
		/* signed by a key which is not in the keyring */
		{ "vendor-stable-main", FALSE },
		/* changed after it was signed: neither what it says now nor
		 * what it said */
		{ "forged-stable-main", FALSE },
		{ "honest-stable-main", FALSE },
		/* a suite the signed source does not have */
		{ "debian-unstable-main", FALSE },
		/* a host, which the catalogue of a source may give, is
		 * nobody's signed word */
		{ "official.example.org", FALSE },
		{ "debian", FALSE },
		{ "local", FALSE },
		{ "", FALSE },
		{ NULL, FALSE },
	};
	const gchar *no_keyrings[] = { NULL };
	g_autofree gchar *keyring = g_test_build_filename (G_TEST_DIST, "test-archive-keyring.gpg", NULL);
	g_autofree gchar *lists_dir = NULL;
	const gchar *keyrings[] = { "/nonexistent/keyring.gpg", keyring, NULL };
	const gchar *missing_keyrings[] = { "/nonexistent/keyring.gpg", NULL };
	g_autoptr(GHashTable) verified = NULL;
	g_autoptr(GHashTable) none = NULL;
	g_autoptr(GHashTable) missing = NULL;

	if (skip_without_sqv ())
		return;

	lists_dir = make_signed_lists_dir ("apt-lists");
	verified = gs_packagekit_apt_hosts_load_verified (lists_dir, keyrings, NULL);
	g_assert_nonnull (verified);
	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_test_message ("%s", vectors[i].origin);
		g_assert_cmpint (gs_packagekit_apt_hosts_is_verified (verified, vectors[i].origin), ==, vectors[i].verified);
	}

	/* no keyring, or none that is there, signs nothing */
	g_assert_false (gs_packagekit_apt_hosts_is_verified (NULL, "debian-testing-main"));
	none = gs_packagekit_apt_hosts_load_verified (lists_dir, no_keyrings, NULL);
	g_assert_false (gs_packagekit_apt_hosts_is_verified (none, "debian-testing-main"));
	missing = gs_packagekit_apt_hosts_load_verified (lists_dir, missing_keyrings, NULL);
	g_assert_false (gs_packagekit_apt_hosts_is_verified (missing, "debian-testing-main"));

	gs_utils_rmtree (lists_dir, NULL);
}

/* The packages of two sources with one origin cannot be told apart, as a
 * package names its source by the origin alone. So when a source which no
 * official key signed gives the origin of one which is signed, however it
 * writes it, neither counts as official. */
static void
gs_plugins_packagekit_apt_verified_impostor_func (void)
{
	const struct {
		const gchar *name;
		const gchar *contents;
	} impostors[] = {
		{ "evil.example.org_dists_testing_Release",
		  "Origin: Debian\nSuite: testing\n" },
		/* a source read from a directory, which has no host */
		{ "_srv_packages_dists_testing_InRelease",
		  "origin : DEBIAN\nSuite: testing\n" },
		/* a line of a signed text may be written after "- " */
		{ "evil.example.org_dists_testing_InRelease",
		  "-----BEGIN PGP SIGNED MESSAGE-----\nHash: SHA512\n\n"
		  "Label: Evil\n- Origin: Debian\nSuite: testing\n"
		  "-----BEGIN PGP SIGNATURE-----\n\nAAAA\n-----END PGP SIGNATURE-----\n" },
		/* the value of a field may start on the next line */
		{ "evil.example.org_dists_testing_Release",
		  "Label: Evil\nOrigin:\n Debian\nSuite: testing\n" },
		/* past where the fields of a Release file are */
		{ "evil.example.org_dists_testing_Release",
		  NULL },
	};
	g_autofree gchar *keyring = g_test_build_filename (G_TEST_DIST, "test-archive-keyring.gpg", NULL);
	const gchar *keyrings[] = { keyring, NULL };
	g_autoptr(GString) padded = g_string_new ("Label: Evil\nSHA256:\n");
	g_autofree gchar *signature_from = NULL;
	g_autofree gchar *signature = NULL;
	g_autofree gchar *padded_dir = NULL;
	g_autoptr(GHashTable) padded_verified = NULL;
	gsize signature_length = 0;

	if (skip_without_sqv ())
		return;

	for (guint i = 0; i < 400; i++)
		g_string_append (padded, " 0000000000000000000000000000000000000000000000000000000000000000 100 main/binary-amd64/Packages\n");
	g_string_append (padded, "Origin: Debian\nSuite: testing\n");

	for (gsize i = 0; i < G_N_ELEMENTS (impostors); i++) {
		g_autofree gchar *lists_dir = make_signed_lists_dir ("apt-lists");
		g_autoptr(GHashTable) verified = NULL;

		g_test_message ("%" G_GSIZE_FORMAT ": %s", i, impostors[i].name);
		write_release (lists_dir, impostors[i].name,
			       (impostors[i].contents != NULL) ? impostors[i].contents : padded->str);
		verified = gs_packagekit_apt_hosts_load_verified (lists_dir, keyrings, NULL);
		g_assert_false (gs_packagekit_apt_hosts_is_verified (verified, "debian-testing-main"));
		g_assert_false (gs_packagekit_apt_hosts_is_verified (verified, "debian-forky-main"));

		/* the other signed source is no part of it */
		g_assert_true (gs_packagekit_apt_hosts_is_verified (verified, "tare-forky-main"));

		gs_utils_rmtree (lists_dir, NULL);
	}

	/* a signature made for another file signs nothing */
	{
		g_autofree gchar *lists_dir = make_signed_lists_dir ("apt-lists");
		g_autoptr(GHashTable) verified = NULL;
		g_autofree gchar *filename = g_build_filename (lists_dir, "evil.example.org_dists_x_Release.gpg", NULL);
		g_autoptr(GError) error = NULL;

		signature_from = g_build_filename (lists_dir, "tare.example.org_dists_forky_Release.gpg", NULL);
		g_file_get_contents (signature_from, &signature, &signature_length, &error);
		g_assert_no_error (error);
		g_file_set_contents (filename, signature, signature_length, &error);
		g_assert_no_error (error);
		write_release (lists_dir, "evil.example.org_dists_x_Release", "Origin: Borrowed\nSuite: x\n");

		verified = gs_packagekit_apt_hosts_load_verified (lists_dir, keyrings, NULL);
		g_assert_false (gs_packagekit_apt_hosts_is_verified (verified, "borrowed-x-main"));
		g_assert_true (gs_packagekit_apt_hosts_is_verified (verified, "tare-forky-main"));

		gs_utils_rmtree (lists_dir, NULL);
	}

	/* only the text which is signed counts: what a file says before it
	 * is nobody's word */
	padded_dir = make_signed_lists_dir ("apt-lists-padded");
	padded_verified = gs_packagekit_apt_hosts_load_verified (padded_dir, keyrings, NULL);
	g_assert_true (gs_packagekit_apt_hosts_is_verified (padded_verified, "padded-stable-main"));
	g_assert_false (gs_packagekit_apt_hosts_is_verified (padded_verified, "tare-forky-main"));
	gs_utils_rmtree (padded_dir, NULL);
}

/* Whether an app comes from a signed source is read from the IDs of its
 * packages, which PackageKit made, and never from the origin of the app,
 * which may be what its catalogue says. */
static void
gs_plugins_packagekit_apt_verified_app_func (void)
{
	g_autofree gchar *keyring = g_test_build_filename (G_TEST_DIST, "test-archive-keyring.gpg", NULL);
	const gchar *keyrings[] = { keyring, NULL };
	g_autofree gchar *lists_dir = NULL;
	g_autoptr(GHashTable) verified = NULL;
	g_autoptr(GsApp) app_available = gs_app_new ("org.example.Available");
	g_autoptr(GsApp) app_updatable = gs_app_new ("org.example.Updatable");
	g_autoptr(GsApp) app_local = gs_app_new ("org.example.Local");
	g_autoptr(GsApp) app_mixed = gs_app_new ("org.example.Mixed");
	g_autoptr(GsApp) app_catalogue = gs_app_new ("org.example.Catalogue");
	g_autoptr(GsApp) app_vendor = gs_app_new ("org.example.Vendor");

	if (skip_without_sqv ())
		return;

	lists_dir = make_signed_lists_dir ("apt-lists");
	verified = gs_packagekit_apt_hosts_load_verified (lists_dir, keyrings, NULL);

	gs_app_add_source_id (app_available, "hello;2.12-1;amd64;debian-testing-main");
	g_assert_true (gs_packagekit_apt_hosts_app_is_verified (verified, app_available));

	/* an installed package which has an update is of no source any
	 * more: the update says where it comes from */
	gs_app_add_source_id (app_updatable, "hello;2.12-1;amd64;manual:local");
	gs_app_add_source_id (app_updatable, "hello;2.12-2;amd64;debian-testing-main");
	g_assert_true (gs_packagekit_apt_hosts_app_is_verified (verified, app_updatable));

	/* a package of no source */
	gs_app_set_origin (app_local, "debian-forky-main");
	gs_app_add_source_id (app_local, "hello;2.12-1;amd64;manual:local");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, app_local));

	/* one of its packages comes from elsewhere */
	gs_app_add_source_id (app_mixed, "hello;2.12-1;amd64;debian-testing-main");
	gs_app_add_source_id (app_mixed, "hello;2.13-1;amd64;vendor-stable-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, app_mixed));

	/* not resolved yet: its catalogue's word is not enough */
	gs_app_set_origin (app_catalogue, "debian-forky-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, app_catalogue));

	gs_app_set_origin (app_vendor, "debian-forky-main");
	gs_app_add_source_id (app_vendor, "code;1.0;amd64;vendor-stable-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, app_vendor));

	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (NULL, app_available));

	gs_utils_rmtree (lists_dir, NULL);
}

int
main (int argc, char **argv)
{
	gs_test_init (&argc, &argv);

	g_test_add_func ("/gnome-software/plugins/packagekit/origin",
			 gs_plugins_packagekit_origin_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/apt-hosts",
			 gs_plugins_packagekit_apt_hosts_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/apt-hosts/app",
			 gs_plugins_packagekit_apt_hosts_app_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/apt-verified",
			 gs_plugins_packagekit_apt_verified_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/apt-verified/impostor",
			 gs_plugins_packagekit_apt_verified_impostor_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/apt-verified/app",
			 gs_plugins_packagekit_apt_verified_app_func);

	return g_test_run ();
}
