/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>
#include <packagekit-glib2/packagekit.h>
#include <sys/socket.h>

#include "gnome-software-private.h"

#include "gs-packagekit-apt-hosts.h"
#include "gs-packagekit-helper.h"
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
	g_autoptr(GsApp) app_local = gs_app_new ("org.example.Local");
	g_autoptr(GsApp) app_mixed = gs_app_new ("org.example.Mixed");
	g_autoptr(GsApp) app_catalogue = gs_app_new ("org.example.Catalogue");
	g_autoptr(GsApp) app_vendor = gs_app_new ("org.example.Vendor");

	if (skip_without_sqv ())
		return;

	lists_dir = make_signed_lists_dir ("apt-lists");
	verified = gs_packagekit_apt_hosts_load_verified (lists_dir, keyrings, NULL);

	gs_app_add_source_id (app_available, "hello;2.12-1;amd64;debian-testing-main");
	g_assert_true (gs_packagekit_apt_hosts_app_is_verified (verified, NULL, app_available));

	/* a package of no source */
	gs_app_set_origin (app_local, "debian-forky-main");
	gs_app_add_source_id (app_local, "hello;2.12-1;amd64;manual:local");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, NULL, app_local));

	/* one of its packages comes from elsewhere */
	gs_app_add_source_id (app_mixed, "hello;2.12-1;amd64;debian-testing-main");
	gs_app_add_source_id (app_mixed, "hello;2.13-1;amd64;vendor-stable-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, NULL, app_mixed));

	/* not resolved yet: its catalogue's word is not enough */
	gs_app_set_origin (app_catalogue, "debian-forky-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, NULL, app_catalogue));

	gs_app_set_origin (app_vendor, "debian-forky-main");
	gs_app_add_source_id (app_vendor, "code;1.0;amd64;vendor-stable-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, NULL, app_vendor));

	g_assert_false (gs_packagekit_apt_hosts_app_is_verified (NULL, NULL, app_available));

	gs_utils_rmtree (lists_dir, NULL);
}

/* Writes the files apt reads into the new directory @dir: a package database
 * with @status, and a source with @packages. Returns the configuration which
 * names them. */
static gchar *
write_apt_dir (const gchar *dir,
               const gchar *status,
               const gchar *packages)
{
	g_autofree gchar *config = NULL;
	g_autofree gchar *config_filename = g_build_filename (dir, "apt.conf", NULL);
	const struct {
		const gchar *name;
		const gchar *contents;
	} files[] = {
		{ "status", status },
		{ "sources.list", "deb http://deb.example.org/debian testing main\n" },
		{ "deb.example.org_debian_dists_testing_main_binary-amd64_Packages", packages },
	};
	g_autoptr(GError) error = NULL;

	for (gsize i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autofree gchar *filename = g_build_filename (dir, files[i].name, NULL);

		g_file_set_contents (filename, files[i].contents, -1, &error);
		g_assert_no_error (error);
	}

	config = g_strdup_printf ("Dir::State \"%s\";\n"
				  "Dir::State::status \"%s/status\";\n"
				  "Dir::State::lists \"%s\";\n"
				  "Dir::Cache \"%s\";\n"
				  "Dir::Etc::sourcelist \"%s/sources.list\";\n"
				  "Dir::Etc::sourceparts \"-\";\n"
				  "Dir::Etc::parts \"-\";\n"
				  "APT::Architecture \"amd64\";\n"
				  "APT::Architectures \"amd64\";\n",
				  dir, dir, dir, dir, dir);
	g_file_set_contents (config_filename, config, -1, &error);
	g_assert_no_error (error);

	return g_steal_pointer (&config_filename);
}

/* An installed package is of no source any more when it has an update, and
 * also when it never came from the source of that update, which has a package
 * of the same name. The two have the same package IDs, and their maintainers
 * tell them apart. */
static void
gs_plugins_packagekit_apt_verified_maintainer_func (void)
{
	const gchar *status =
		"Package: hello\n"
		"Status: install ok installed\n"
		"Version: 2.12-1\n"
		"Architecture: amd64\n"
		"Maintainer: Debian Team <team@example.org>\n"
		"Description: installed from Debian\n"
		"\n"
		"Package: impostor\n"
		"Status: install ok installed\n"
		"Version: 1.0\n"
		"Architecture: all\n"
		"Maintainer: Somebody Else <else@example.com>\n"
		"Description: installed from elsewhere\n"
		"\n"
		"Package: rebuilt\n"
		"Status: install ok installed\n"
		"Version: 1.0-1\n"
		"Architecture: amd64\n"
		"Maintainer: Somebody Else <else@example.com>\n"
		"Description: installed from elsewhere\n"
		"\n";
	const gchar *packages =
		"Package: hello\n"
		"Version: 2.12-2\n"
		"Architecture: amd64\n"
		"Maintainer: Debian Team <team@example.org>\n"
		"Filename: pool/hello.deb\n"
		"Size: 1\n"
		"Description: the update\n"
		"\n"
		"Package: impostor\n"
		"Version: 2.0-1\n"
		"Architecture: amd64\n"
		"Maintainer: Debian Team <team@example.org>\n"
		"Filename: pool/impostor.deb\n"
		"Size: 1\n"
		"Description: another with the name\n"
		"\n"
		"Package: rebuilt\n"
		"Version: 1.0-1\n"
		"Architecture: amd64\n"
		"Maintainer: Debian Team <team@example.org>\n"
		"Filename: pool/rebuilt.deb\n"
		"Size: 1\n"
		"Depends: hello\n"
		"Description: another with the name and version\n"
		"\n";
	const struct {
		const gchar *installed_id;
		const gchar *source_id;
		gboolean verified;
		gboolean unsourced;
	} vectors[] = {
		{ "hello;2.12-1;amd64;manual:local", "hello;2.12-2;amd64;debian-testing-main", TRUE, FALSE },
		{ "impostor;1.0;all;manual:local", "impostor;2.0-1;amd64;debian-testing-main", FALSE, TRUE },
		{ "rebuilt;1.0-1;amd64;manual:local", "rebuilt;1.0-1;amd64;debian-testing-main", FALSE, TRUE },
		/* the update of another package says nothing of this one */
		{ "impostor;1.0;all;manual:local", "hello;2.12-2;amd64;debian-testing-main", FALSE, TRUE },
		/* nor does one from a source which is not signed, though that
		 * is where the package is from */
		{ "hello;2.12-1;amd64;manual:local", "hello;2.12-2;amd64;vendor-stable-main", FALSE, FALSE },
	};
	g_autofree gchar *keyring = g_test_build_filename (G_TEST_DIST, "test-archive-keyring.gpg", NULL);
	const gchar *keyrings[] = { keyring, NULL };
	g_autofree gchar *lists_dir = NULL;
	g_autofree gchar *apt_dir = NULL;
	g_autofree gchar *apt_config = NULL;
	g_autoptr(GHashTable) verified = NULL;
	g_autoptr(GHashTable) maintainers = NULL;
	g_autoptr(GHashTable) maintainers_unknown = NULL;
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
	g_autoptr(GPtrArray) names_unknown = g_ptr_array_new_with_free_func (g_free);
	g_autoptr(GsApp) app_source = gs_app_new ("org.example.Source");
	g_autoptr(GsApp) app_local = gs_app_new ("org.example.Local");
	g_autoptr(GError) error = NULL;

	if (skip_without_sqv ())
		return;
	if (!g_file_test (GS_PACKAGEKIT_APT_CACHE, G_FILE_TEST_IS_EXECUTABLE)) {
		g_test_skip ("apt-cache is not installed");
		return;
	}

	/* nobody has to be asked about a package of a source, or about one
	 * which no source has in any version */
	gs_app_add_source_id (app_source, "hello;2.12-1;amd64;manual:debian-testing-main");
	gs_app_add_source_id (app_source, "hello;2.12-2;amd64;debian-testing-main");
	gs_packagekit_apt_hosts_app_add_packages (app_source, names);
	gs_app_add_source_id (app_local, "hello;2.12-1;amd64;manual:local");
	gs_packagekit_apt_hosts_app_add_packages (app_local, names);
	g_assert_cmpuint (names->len, ==, 0);

	lists_dir = make_signed_lists_dir ("apt-lists");
	verified = gs_packagekit_apt_hosts_load_verified (lists_dir, keyrings, NULL);

	apt_dir = g_dir_make_tmp ("gs-apt-XXXXXX", &error);
	g_assert_no_error (error);
	apt_config = write_apt_dir (apt_dir, status, packages);

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_autoptr(GsApp) app = gs_app_new (NULL);

		gs_app_add_source_id (app, vectors[i].installed_id);
		gs_app_add_source_id (app, vectors[i].source_id);
		gs_packagekit_apt_hosts_app_add_packages (app, names);
	}

	g_ptr_array_add (names_unknown, g_strdup ("unknown:amd64"));

	g_setenv ("APT_CONFIG", apt_config, TRUE);
	maintainers = gs_packagekit_apt_hosts_load_maintainers (names, NULL);
	maintainers_unknown = gs_packagekit_apt_hosts_load_maintainers (names_unknown, NULL);
	g_unsetenv ("APT_CONFIG");

	/* apt says nothing of a package it does not know */
	g_assert_cmpuint (g_hash_table_size (maintainers_unknown), ==, 0);

	for (gsize i = 0; i < G_N_ELEMENTS (vectors); i++) {
		g_autoptr(GsApp) app = gs_app_new (NULL);

		g_test_message ("%s and %s", vectors[i].installed_id, vectors[i].source_id);

		gs_app_add_source_id (app, vectors[i].installed_id);
		gs_app_add_source_id (app, vectors[i].source_id);
		g_assert_cmpint (gs_packagekit_apt_hosts_app_is_verified (verified, maintainers, app), ==, vectors[i].verified);
		g_assert_cmpint (gs_packagekit_apt_hosts_app_is_unsourced (maintainers, app), ==, vectors[i].unsourced);

		/* nothing is known of the maintainers */
		g_assert_false (gs_packagekit_apt_hosts_app_is_verified (verified, NULL, app));
	}

	gs_utils_rmtree (apt_dir, NULL);
	gs_utils_rmtree (lists_dir, NULL);
}

/* An installed package which is in no source has the origin of its catalogue,
 * which says "Debian" of any package with the name of one of Debian's. Only
 * the package IDs say that nobody knows where it is from. */
static void
gs_plugins_packagekit_unsourced_func (void)
{
	g_autoptr(GsApp) app_local = gs_app_new ("org.example.Local");
	g_autoptr(GsApp) app_sourced = gs_app_new ("org.example.Sourced");
	g_autoptr(GsApp) app_available = gs_app_new ("org.example.Available");
	g_autoptr(GsApp) app_unresolved = gs_app_new ("org.example.Unresolved");
	g_autoptr(GsApp) app_file = gs_app_new ("org.example.File");
	g_autoptr(GFile) file = g_file_new_for_path ("/home/user/Downloads/hello.deb");

	gs_app_set_origin (app_local, "debian-forky-main");
	gs_app_add_source_id (app_local, "hello;9.0;amd64;manual:local");
	g_assert_true (gs_packagekit_apt_hosts_app_is_unsourced (NULL, app_local));

	gs_app_add_source_id (app_sourced, "hello;2.12-1;amd64;auto:debian-testing-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_unsourced (NULL, app_sourced));

	gs_app_add_source_id (app_available, "hello;2.12-1;amd64;debian-testing-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_unsourced (NULL, app_available));

	gs_app_set_origin (app_unresolved, "debian-forky-main");
	g_assert_false (gs_packagekit_apt_hosts_app_is_unsourced (NULL, app_unresolved));

	/* a file is from the file, whatever is installed with its name */
	gs_app_set_local_file (app_file, file);
	gs_app_add_source_id (app_file, "hello;9.1;amd64;local");
	gs_app_add_source_id (app_file, "hello;9.0;amd64;manual:local");
	g_assert_false (gs_packagekit_apt_hosts_app_is_unsourced (NULL, app_file));
}

static void
add_require_restart (PkResults     *results,
		     PkRestartEnum  restart)
{
	g_autoptr(PkRequireRestart) item = pk_require_restart_new ();

	g_object_set (item,
		      "restart", restart,
		      "package-id", "hello;2.12-1;amd64;debian-testing-main",
		      NULL);
	g_assert_true (pk_results_add_require_restart (results, item));
}

/* The apt backend says that the computer has to be restarted when a package
 * wrote /run/reboot-required as it was installed, and the plugin dropped it:
 * a driver was installed and the store said that it was ready. Only a restart
 * of the computer counts, and PackageKit's own "worst" would hide one behind
 * a restart of the session for security. */
static void
gs_plugins_packagekit_need_reboot_func (void)
{
	g_autoptr(PkResults) results_none = pk_results_new ();
	g_autoptr(PkResults) results_session = pk_results_new ();
	g_autoptr(PkResults) results_system = pk_results_new ();
	g_autoptr(PkResults) results_mixed = pk_results_new ();

	g_assert_false (gs_plugin_packagekit_results_need_reboot (results_none));

	add_require_restart (results_session, PK_RESTART_ENUM_NONE);
	add_require_restart (results_session, PK_RESTART_ENUM_APPLICATION);
	add_require_restart (results_session, PK_RESTART_ENUM_SESSION);
	add_require_restart (results_session, PK_RESTART_ENUM_SECURITY_SESSION);
	g_assert_false (gs_plugin_packagekit_results_need_reboot (results_session));

	add_require_restart (results_system, PK_RESTART_ENUM_SECURITY_SYSTEM);
	g_assert_true (gs_plugin_packagekit_results_need_reboot (results_system));

	add_require_restart (results_mixed, PK_RESTART_ENUM_SYSTEM);
	add_require_restart (results_mixed, PK_RESTART_ENUM_SECURITY_SESSION);
	g_assert_cmpint (pk_results_get_require_restart_worst (results_mixed), ==, PK_RESTART_ENUM_SECURITY_SESSION);
	g_assert_true (gs_plugin_packagekit_results_need_reboot (results_mixed));
}

/* A plugin which does nothing, as the helper needs one */
typedef struct {
	GsPlugin parent;
} GsTestPlugin;

typedef struct {
	GsPluginClass parent_class;
} GsTestPluginClass;

static GType gs_test_plugin_get_type (void);
G_DEFINE_TYPE (GsTestPlugin, gs_test_plugin, GS_TYPE_PLUGIN)

static void
gs_test_plugin_class_init (GsTestPluginClass *klass)
{
}

static void
gs_test_plugin_init (GsTestPlugin *self)
{
}

/* A helper as the plugin makes one for a transaction, and the progress
 * PackageKit's client hands to gs_packagekit_helper_cb() */
typedef struct {
	gint peer_fd;
	GsPackagekitHelper *helper;
	PkProgress *progress;
} HelperFixture;

static void
helper_fixture_set_up (HelperFixture *fixture,
                       gconstpointer  user_data)
{
	gint fds[2];
	g_autoptr(GSocket) socket = NULL;
	g_autoptr(GSocketConnection) stream = NULL;
	g_autoptr(GDBusConnection) connection = NULL;
	g_autoptr(GsPlugin) plugin = NULL;
	g_autoptr(GError) error = NULL;

	/* a plugin needs its bus connections, and this one speaks on none:
	 * a connection with nobody at the other end. GTestDBus cannot take
	 * its bus down once GVfs holds the session's, to which the first
	 * GFile of the tests above connects it. */
	g_assert_cmpint (socketpair (AF_UNIX, SOCK_STREAM, 0, fds), ==, 0);
	fixture->peer_fd = fds[1];
	socket = g_socket_new_from_fd (fds[0], &error);
	g_assert_no_error (error);
	stream = g_socket_connection_factory_create_connection (socket);
	connection = g_dbus_connection_new_sync (G_IO_STREAM (stream), NULL,
						 G_DBUS_CONNECTION_FLAGS_NONE,
						 NULL, NULL, &error);
	g_assert_no_error (error);
	plugin = g_object_new (gs_test_plugin_get_type (),
			       "name", "test",
			       "session-bus-connection", connection,
			       "system-bus-connection", connection,
			       NULL);
	fixture->helper = gs_packagekit_helper_new (plugin);
	fixture->progress = pk_progress_new ();
}

static void
helper_fixture_tear_down (HelperFixture *fixture,
                          gconstpointer  user_data)
{
	g_clear_object (&fixture->progress);
	g_clear_object (&fixture->helper);
	g_close (fixture->peer_fd, NULL);
}

/* What the client does when the transaction names another package */
static void
helper_fixture_report_package (HelperFixture *fixture,
                               const gchar   *package_id)
{
	if (pk_progress_set_package_id (fixture->progress, package_id))
		gs_packagekit_helper_cb (fixture->progress, PK_PROGRESS_TYPE_PACKAGE_ID, fixture->helper);
}

/* ... and when its percentage changes */
static void
helper_fixture_report_percentage (HelperFixture *fixture,
                                  gint           percentage)
{
	if (pk_progress_set_percentage (fixture->progress, percentage))
		gs_packagekit_helper_cb (fixture->progress, PK_PROGRESS_TYPE_PERCENTAGE, fixture->helper);
}

/* ... and when it can, or can no longer, be cancelled */
static void
helper_fixture_report_allow_cancel (HelperFixture *fixture,
                                    gboolean       allow_cancel)
{
	if (pk_progress_set_allow_cancel (fixture->progress, allow_cancel))
		gs_packagekit_helper_cb (fixture->progress, PK_PROGRESS_TYPE_ALLOW_CANCEL, fixture->helper);
}

/* The app has the package ID a query gave: "hello;2.12.3-1;amd64;" and the
 * origin. PackageKit's apt backend reports the package, while it installs
 * it, with "+manual:" before the origin, or "+auto:" for one installed as a
 * dependency (PackageKit 1.4.1, a simulated install of hello). The app was
 * not found by that ID, so it showed no percentage for the whole install and
 * its Cancel stayed sensitive when the install could not be cancelled any
 * more. */
static void
gs_plugins_packagekit_helper_new_install_func (HelperFixture *fixture,
                                               gconstpointer  user_data)
{
	g_autoptr(GsApp) app = gs_app_new ("org.example.Hello");
	g_autoptr(GsApp) app_installed = gs_app_new ("org.example.Nano");

	gs_app_add_source_id (app, "hello;2.12.3-1;amd64;debian-testing-main");
	gs_app_set_state (app, GS_APP_STATE_AVAILABLE);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	gs_packagekit_helper_add_app (fixture->helper, app);
	gs_app_add_source_id (app_installed, "nano;8.4-1;amd64;manual:debian-testing-main");
	gs_packagekit_helper_add_app (fixture->helper, app_installed);

	g_assert_true (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-1;amd64;debian-testing-main") == app);
	g_assert_true (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-1;amd64;+manual:debian-testing-main") == app);
	g_assert_true (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-1;amd64;+auto:debian-testing-main") == app);

	/* an update and a removal report the ID the query gave */
	g_assert_true (gs_packagekit_helper_get_app_by_id (fixture->helper, "nano;8.4-1;amd64;manual:debian-testing-main") == app_installed);

	/* another package, version or origin is not the app's, and nor is an
	 * installed package */
	g_assert_null (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello-traditional;2.12.3-1;amd64;+manual:debian-testing-main"));
	g_assert_null (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-2;amd64;+manual:debian-testing-main"));
	g_assert_null (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-1;amd64;+manual:debian-unstable-main"));
	g_assert_null (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-1;amd64;manual:debian-testing-main"));
	g_assert_null (gs_packagekit_helper_get_app_by_id (fixture->helper, "hello;2.12.3-1;amd64;+debian-testing-main"));

	/* the install, as the client reports it */
	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_INSTALL_PACKAGES);
	helper_fixture_report_allow_cancel (fixture, TRUE);
	helper_fixture_report_package (fixture, "hello;2.12.3-1;amd64;+manual:debian-testing-main");
	helper_fixture_report_percentage (fixture, 50);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 50);
	g_assert_true (gs_app_get_allow_cancel (app));

	helper_fixture_report_allow_cancel (fixture, FALSE);
	g_assert_false (gs_app_get_allow_cancel (app));
}

/* The percentage the store shows for an OS update, which is the average
 * over its packages (proxy_group_get_progress_unlocked() in
 * lib/gs-store-runner.c): one which reported no progress yet counts as not
 * begun */
static guint
average_progress (GPtrArray *apps)
{
	guint sum = 0;

	for (guint i = 0; i < apps->len; i++) {
		guint progress = gs_app_get_progress (g_ptr_array_index (apps, i));

		if (progress != GS_APP_PROGRESS_UNKNOWN)
			sum += progress;
	}
	return sum / apps->len;
}

/* One transaction downloads all the packages of an OS update, and its
 * percentage is that of the whole download. It was given only to the
 * package the transaction had named last, so the average the store shows
 * for 100 packages of one size read 3% at a quarter, 12% at half, 28% at
 * three quarters and 50% at the end. */
static void
gs_plugins_packagekit_helper_update_percentage_func (HelperFixture *fixture,
                                                     gconstpointer  user_data)
{
	g_autoptr(GPtrArray) apps = g_ptr_array_new_with_free_func (g_object_unref);
	const guint n_apps = 100;

	for (guint i = 0; i < n_apps; i++) {
		g_autoptr(GsApp) app = gs_app_new (NULL);
		g_autofree gchar *package_id = g_strdup_printf ("package-%u;1.0-2;amd64;debian-testing-main", i);

		gs_app_add_source_id (app, package_id);
		gs_app_set_state (app, GS_APP_STATE_UPDATABLE);
		gs_app_set_state (app, GS_APP_STATE_DOWNLOADING);
		gs_packagekit_helper_add_app (fixture->helper, app);
		g_ptr_array_add (apps, g_steal_pointer (&app));
	}

	/* as gs_plugin_packagekit_download_async() asks for it: the download
	 * is the whole operation */
	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_UPDATE_PACKAGES);
	pk_progress_set_transaction_flags (fixture->progress, pk_bitfield_value (PK_TRANSACTION_FLAG_ENUM_ONLY_DOWNLOAD));
	helper_fixture_report_allow_cancel (fixture, TRUE);

	/* the transaction loads apt's cache first, and its percentage is
	 * that of the loading (PackageKit 1.4.1): no progress of the apps,
	 * and the store would stay at its 100% */
	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_LOADING_CACHE);
	helper_fixture_report_percentage (fixture, 50);
	helper_fixture_report_percentage (fixture, 100);
	helper_fixture_report_percentage (fixture, -1);

	/* the daemon sends a percentage up to 100 ms after a package it
	 * named later, but before the next status */
	helper_fixture_report_package (fixture, "package-0;1.0-2;amd64;debian-testing-main");
	helper_fixture_report_percentage (fixture, 100);
	for (guint i = 0; i < n_apps; i++)
		g_assert_cmpuint (gs_app_get_progress (g_ptr_array_index (apps, i)), ==, GS_APP_PROGRESS_UNKNOWN);

	/* the packages, one after the other */
	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_DOWNLOAD);
	helper_fixture_report_percentage (fixture, -1);
	for (guint i = 0; i < n_apps; i++) {
		g_autofree gchar *package_id = g_strdup_printf ("package-%u;1.0-2;amd64;debian-testing-main", i);

		helper_fixture_report_package (fixture, package_id);
		helper_fixture_report_percentage (fixture, (gint) (i + 1) * 100 / n_apps);
		g_assert_cmpuint (average_progress (apps), ==, (i + 1) * 100 / n_apps);
	}
	for (guint i = 0; i < n_apps; i++) {
		g_assert_cmpuint (gs_app_get_progress (g_ptr_array_index (apps, i)), ==, 100);
		g_assert_true (gs_app_get_allow_cancel (g_ptr_array_index (apps, i)));
	}
}

/* An app is installed with the packages it needs, in one transaction, which
 * names each of them as it downloads and as it installs it. The app had the
 * transaction's percentage only while its own package was the one named
 * last. */
static void
gs_plugins_packagekit_helper_dependencies_percentage_func (HelperFixture *fixture,
                                                           gconstpointer  user_data)
{
	g_autoptr(GsApp) app = gs_app_new ("org.gnome.Chess");

	gs_app_add_source_id (app, "gnome-chess;1:50.1-1;amd64;debian-testing-main");
	gs_app_set_state (app, GS_APP_STATE_AVAILABLE);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	gs_packagekit_helper_add_app (fixture->helper, app);

	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_INSTALL_PACKAGES);
	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_DOWNLOAD);
	helper_fixture_report_package (fixture, "docbook-xml;4.5-14;all;+auto:debian-testing-main");
	helper_fixture_report_percentage (fixture, 10);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 5);

	helper_fixture_report_package (fixture, "gnome-chess;1:50.1-1;amd64;+manual:debian-testing-main");
	helper_fixture_report_percentage (fixture, 40);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 20);

	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_INSTALL);
	helper_fixture_report_package (fixture, "yelp;49.2-1;amd64;+auto:debian-testing-main");
	helper_fixture_report_percentage (fixture, 90);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 95);
}

/* An install reports its download from 0 to 100 and then dpkg from 0 again,
 * and the store lets no percentage fall: the bar stayed at the end of the
 * download for as long as dpkg ran. The statuses and percentages are those
 * PackageKit 1.4.1 reported for a real install of a package and one it
 * needs: 4.7 of its 12 seconds were dpkg's. The download is the first half
 * of the bar and dpkg the second. */
static void
gs_plugins_packagekit_helper_install_phases_func (HelperFixture *fixture,
                                                  gconstpointer  user_data)
{
	g_autoptr(GsApp) app = gs_app_new ("com.example.Desktop");
	const gint download[] = { 0, 1, 2, 4, 17, 37, 58, 77, 96 };
	const gint install[] = { 11, 44, 55, 88 };
	const guint install_progress[] = { 55, 72, 77, 94 };
	guint last_progress = 0;

	gs_app_add_source_id (app, "example-desktop;20.1;amd64;example-stable-main");
	gs_app_set_state (app, GS_APP_STATE_AVAILABLE);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	gs_packagekit_helper_add_app (fixture->helper, app);

	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_INSTALL_PACKAGES);
	pk_progress_set_transaction_flags (fixture->progress, pk_bitfield_value (PK_TRANSACTION_FLAG_ENUM_ONLY_TRUSTED));
	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_LOADING_CACHE);
	helper_fixture_report_percentage (fixture, 0);
	helper_fixture_report_percentage (fixture, 50);
	helper_fixture_report_percentage (fixture, 100);
	g_assert_cmpuint (gs_app_get_progress (app), ==, GS_APP_PROGRESS_UNKNOWN);

	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_DOWNLOAD);
	helper_fixture_report_package (fixture, "example-desktop;20.1;amd64;+manual:example-stable-main");
	for (gsize i = 0; i < G_N_ELEMENTS (download); i++) {
		helper_fixture_report_percentage (fixture, download[i]);
		g_assert_cmpuint (gs_app_get_progress (app), ==, (guint) download[i] / 2);
		g_assert_cmpuint (gs_app_get_progress (app), >=, last_progress);
		last_progress = gs_app_get_progress (app);
	}

	/* the download is over: no percentage, which changes nothing */
	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_RUNNING);
	helper_fixture_report_percentage (fixture, 101);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 48);

	for (gsize i = 0; i < G_N_ELEMENTS (install); i++) {
		if (i == 1)
			pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_INSTALL);
		helper_fixture_report_percentage (fixture, install[i]);
		g_assert_cmpuint (gs_app_get_progress (app), ==, install_progress[i]);
		g_assert_cmpuint (gs_app_get_progress (app), >, last_progress);
		last_progress = gs_app_get_progress (app);
	}
}

/* A transaction which has nothing to download, as that of a package already
 * in apt's cache or of a removal, has one run, which is the whole bar. Each
 * transaction has its own progress, so that one downloaded says nothing of
 * the next which the helper serves. */
static void
gs_plugins_packagekit_helper_one_phase_func (HelperFixture *fixture,
                                             gconstpointer  user_data)
{
	g_autoptr(GsApp) app = gs_app_new ("org.example.Hello");
	g_autoptr(PkProgress) progress_other = pk_progress_new ();

	gs_app_add_source_id (app, "hello;2.12.3-1;amd64;debian-testing-main");
	gs_app_set_state (app, GS_APP_STATE_AVAILABLE);
	gs_app_set_state (app, GS_APP_STATE_INSTALLING);
	gs_packagekit_helper_add_app (fixture->helper, app);

	pk_progress_set_role (progress_other, PK_ROLE_ENUM_INSTALL_PACKAGES);
	pk_progress_set_status (progress_other, PK_STATUS_ENUM_DOWNLOAD);
	pk_progress_set_percentage (progress_other, 20);
	gs_packagekit_helper_cb (progress_other, PK_PROGRESS_TYPE_PERCENTAGE, fixture->helper);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 10);

	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_INSTALL_FILES);
	pk_progress_set_status (fixture->progress, PK_STATUS_ENUM_INSTALL);
	helper_fixture_report_percentage (fixture, 44);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 44);
	helper_fixture_report_percentage (fixture, 88);
	g_assert_cmpuint (gs_app_get_progress (app), ==, 88);
}

/* Only a transaction which installs, updates or removes the packages is an
 * operation on all the apps: a query, as a refine runs, names packages and
 * has a percentage too, and leaves the apps it did not name as they were.
 * And a helper with an app for the progress gives it to no other. */
static void
gs_plugins_packagekit_helper_query_percentage_func (HelperFixture *fixture,
                                                    gconstpointer  user_data)
{
	g_autoptr(GsApp) app_named = gs_app_new ("org.example.Named");
	g_autoptr(GsApp) app_other = gs_app_new ("org.example.Other");
	g_autoptr(GsApp) app_progress = gs_app_new ("org.example.Progress");

	gs_app_add_source_id (app_named, "hello;2.12.3-1;amd64;manual:debian-testing-main");
	gs_packagekit_helper_add_app (fixture->helper, app_named);
	gs_app_add_source_id (app_other, "nano;8.4-1;amd64;manual:debian-testing-main");
	gs_packagekit_helper_add_app (fixture->helper, app_other);

	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_SEARCH_FILE);
	helper_fixture_report_package (fixture, "hello;2.12.3-1;amd64;manual:debian-testing-main");
	helper_fixture_report_percentage (fixture, 100);
	g_assert_cmpuint (gs_app_get_progress (app_other), ==, GS_APP_PROGRESS_UNKNOWN);

	gs_packagekit_helper_set_progress_app (fixture->helper, app_progress);
	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_UPDATE_PACKAGES);
	helper_fixture_report_percentage (fixture, 30);
	g_assert_cmpuint (gs_app_get_progress (app_progress), ==, 30);
	g_assert_cmpuint (gs_app_get_progress (app_other), ==, GS_APP_PROGRESS_UNKNOWN);
}

/* Cancel is the transaction's as well. PackageKit's apt backend says that a
 * transaction can no longer be cancelled once it has downloaded the packages,
 * and then names them as dpkg works on them: an app whose dependency was the
 * package named last kept a Cancel which did nothing, until its own package
 * was named. */
static void
gs_plugins_packagekit_helper_dependencies_cancel_func (HelperFixture *fixture,
                                                       gconstpointer  user_data)
{
	const PkRoleEnum roles[] = {
		PK_ROLE_ENUM_INSTALL_PACKAGES,
		PK_ROLE_ENUM_INSTALL_FILES,
		PK_ROLE_ENUM_UPDATE_PACKAGES,
		PK_ROLE_ENUM_REMOVE_PACKAGES,
	};

	for (gsize i = 0; i < G_N_ELEMENTS (roles); i++) {
		g_autoptr(GsPackagekitHelper) helper = NULL;
		g_autoptr(PkProgress) progress = pk_progress_new ();
		g_autoptr(GsApp) app = gs_app_new ("org.gnome.Chess");
		g_autoptr(GsApp) app_other = gs_app_new ("org.example.Other");

		g_test_message ("%s", pk_role_enum_to_string (roles[i]));

		helper = gs_packagekit_helper_new (gs_packagekit_helper_get_plugin (fixture->helper));
		gs_app_add_source_id (app, "gnome-chess;1:50.1-1;amd64;debian-testing-main");
		gs_packagekit_helper_add_app (helper, app);
		gs_app_add_source_id (app_other, "other;1.0-1;amd64;debian-testing-main");
		gs_packagekit_helper_add_app (helper, app_other);
		g_set_object (&fixture->helper, helper);
		g_set_object (&fixture->progress, progress);

		/* the client's progress starts with no Cancel, which is not
		 * the transaction's word: the first thing it reports is not
		 * to take Cancel away */
		pk_progress_set_role (fixture->progress, roles[i]);
		gs_packagekit_helper_cb (fixture->progress, PK_PROGRESS_TYPE_ROLE, fixture->helper);
		g_assert_true (gs_app_get_allow_cancel (app));
		g_assert_true (gs_app_get_allow_cancel (app_other));

		helper_fixture_report_allow_cancel (fixture, TRUE);
		helper_fixture_report_package (fixture, "yelp;49.2-1;amd64;+auto:debian-testing-main");
		g_assert_true (gs_app_get_allow_cancel (app));
		g_assert_true (gs_app_get_allow_cancel (app_other));

		helper_fixture_report_allow_cancel (fixture, FALSE);
		g_assert_false (gs_app_get_allow_cancel (app));
		g_assert_false (gs_app_get_allow_cancel (app_other));

		/* the backend allows it again at the end, when there is
		 * nothing left to cancel */
		helper_fixture_report_allow_cancel (fixture, TRUE);
		g_assert_false (gs_app_get_allow_cancel (app));
		g_assert_false (gs_app_get_allow_cancel (app_other));
	}
}

/* ... but that of a query is not the apps', nor is it that of a helper with
 * an app for the progress */
static void
gs_plugins_packagekit_helper_query_cancel_func (HelperFixture *fixture,
                                                gconstpointer  user_data)
{
	g_autoptr(GsApp) app_named = gs_app_new ("org.example.Named");
	g_autoptr(GsApp) app_other = gs_app_new ("org.example.Other");
	g_autoptr(GsApp) app_progress = gs_app_new ("org.example.Progress");

	gs_app_add_source_id (app_named, "hello;2.12.3-1;amd64;manual:debian-testing-main");
	gs_packagekit_helper_add_app (fixture->helper, app_named);
	gs_app_add_source_id (app_other, "nano;8.4-1;amd64;manual:debian-testing-main");
	gs_packagekit_helper_add_app (fixture->helper, app_other);

	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_SEARCH_FILE);
	helper_fixture_report_allow_cancel (fixture, TRUE);
	helper_fixture_report_package (fixture, "hello;2.12.3-1;amd64;manual:debian-testing-main");
	helper_fixture_report_allow_cancel (fixture, FALSE);
	g_assert_false (gs_app_get_allow_cancel (app_named));
	g_assert_true (gs_app_get_allow_cancel (app_other));

	helper_fixture_report_allow_cancel (fixture, TRUE);
	gs_packagekit_helper_set_progress_app (fixture->helper, app_progress);
	pk_progress_set_role (fixture->progress, PK_ROLE_ENUM_UPDATE_PACKAGES);
	helper_fixture_report_allow_cancel (fixture, FALSE);
	g_assert_false (gs_app_get_allow_cancel (app_progress));
	g_assert_true (gs_app_get_allow_cancel (app_other));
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
	g_test_add_func ("/gnome-software/plugins/packagekit/apt-verified/maintainer",
			 gs_plugins_packagekit_apt_verified_maintainer_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/unsourced",
			 gs_plugins_packagekit_unsourced_func);
	g_test_add_func ("/gnome-software/plugins/packagekit/need-reboot",
			 gs_plugins_packagekit_need_reboot_func);
	g_test_add ("/gnome-software/plugins/packagekit/helper/new-install", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_new_install_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/update-percentage", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_update_percentage_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/dependencies-percentage", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_dependencies_percentage_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/install-phases", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_install_phases_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/one-phase", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_one_phase_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/query-percentage", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_query_percentage_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/dependencies-cancel", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_dependencies_cancel_func, helper_fixture_tear_down);
	g_test_add ("/gnome-software/plugins/packagekit/helper/query-cancel", HelperFixture, NULL,
		    helper_fixture_set_up, gs_plugins_packagekit_helper_query_cancel_func, helper_fixture_tear_down);

	return g_test_run ();
}
