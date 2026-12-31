/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * The hosts of the apt sources, by the origin of their packages.
 *
 * PackageKit names where a package comes from by its origin alone, as
 * "debian-testing-main", and gives no address for it. apt keeps the Release
 * file of every source it has read in its lists directory, under a name which
 * starts with the host of the source, as
 * "deb.debian.org_debian_dists_forky_InRelease". The file says which origin
 * and suite the source has, which is what PackageKit's apt backend makes the
 * origin of a package from. So the two are joined here, to show the host of
 * the source of a package.
 *
 * A source writes its own Release file, so the origin in it is only what the
 * source says of itself: any source can say "Debian". Whose a source is, its
 * signature says. So the sources whose Release file is signed by a key of
 * the official repositories are found here too, with the tool apt checks
 * them with.
 */

#include "config.h"

#include <glib/gstdio.h>
#include <packagekit-glib2/packagekit.h>
#include <string.h>

#include "gs-packagekit-apt-hosts.h"
#include "packagekit-common.h"

/* The fields wanted are at the start of a Release file, before its long
 * lists of checksums: Debian's has them in its first 600 bytes */
#define RELEASE_HEAD_SIZE 8192

/* The origin of a Release file as PackageKit's apt backend writes it in the
 * data of a package ID: in lower case, with every run of spaces, control
 * characters and punctuation as one underscore */
static gchar *
origin_to_id (const gchar *origin)
{
	GString *id = g_string_new (NULL);
	gboolean in_run = FALSE;

	for (const gchar *p = origin; *p != '\0'; p++) {
		if (g_ascii_isspace (*p) || g_ascii_iscntrl (*p) || g_ascii_ispunct (*p)) {
			if (!in_run)
				g_string_append_c (id, '_');
			in_run = TRUE;
		} else {
			g_string_append_c (id, g_ascii_tolower (*p));
			in_run = FALSE;
		}
	}

	return g_string_free (id, FALSE);
}

/* The start of the file, or NULL if it cannot be read */
static gchar *
read_head (const gchar  *filename,
           GCancellable *cancellable)
{
	g_autoptr(GFile) file = g_file_new_for_path (filename);
	g_autoptr(GFileInputStream) stream = NULL;
	g_autofree gchar *head = g_malloc0 (RELEASE_HEAD_SIZE + 1);
	gsize n_read = 0;

	stream = g_file_read (file, cancellable, NULL);
	if (stream == NULL)
		return NULL;
	if (!g_input_stream_read_all (G_INPUT_STREAM (stream), head, RELEASE_HEAD_SIZE,
				      &n_read, cancellable, NULL))
		return NULL;
	head[n_read] = '\0';

	return g_steal_pointer (&head);
}

/* The value of @field in @lines, or NULL */
static gchar *
release_dup_field (GStrv        lines,
                   const gchar *field)
{
	gsize field_len = strlen (field);

	for (guint i = 0; lines[i] != NULL; i++) {
		if (g_ascii_strncasecmp (lines[i], field, field_len) == 0 &&
		    lines[i][field_len] == ':') {
			g_autofree gchar *value = g_strdup (lines[i] + field_len + 1);

			g_strstrip (value);
			return (value[0] != '\0') ? g_steal_pointer (&value) : NULL;
		}
	}

	return NULL;
}

/* The first source to name an origin and suite keeps them */
static void
hosts_add (GHashTable  *hosts,
           const gchar *origin_id,
           const gchar *suite,
           const gchar *host)
{
	g_autofree gchar *key = NULL;

	if (suite == NULL || suite[0] == '\0')
		return;
	key = g_strdup_printf ("%s-%s", origin_id, suite);
	if (!g_hash_table_contains (hosts, key))
		g_hash_table_insert (hosts, g_steal_pointer (&key), g_strdup (host));
}

/**
 * gs_packagekit_apt_hosts_load:
 * @lists_dir: the directory apt keeps its lists in
 * @cancellable: (nullable): a #GCancellable, or %NULL
 *
 * Reads which host each apt source has, from the Release files in
 * @lists_dir. This reads files, so it is for a worker thread.
 *
 * A source is named by its origin and its suite, as
 * "debian-testing": by the suite and by the codename its Release file gives,
 * and by the name of its directory, since PackageKit takes the first and
 * Debian's catalogues the last. A source is also named by its host, as a
 * catalogue made for one source gives the host as its origin.
 *
 * Returns: (transfer full) (element-type utf8 utf8): the hosts; empty when
 *   @lists_dir cannot be read
 */
GHashTable *
gs_packagekit_apt_hosts_load (const gchar  *lists_dir,
                              GCancellable *cancellable)
{
	g_autoptr(GHashTable) hosts = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
	g_autoptr(GDir) dir = NULL;
	const gchar *name;

	dir = g_dir_open (lists_dir, 0, NULL);
	if (dir == NULL)
		return g_steal_pointer (&hosts);

	/* in the order of their names, so that the same source wins each
	 * time when two name the same origin and suite */
	while ((name = g_dir_read_name (dir)) != NULL) {
		if (g_str_has_suffix (name, "_InRelease") || g_str_has_suffix (name, "_Release"))
			g_ptr_array_add (names, g_strdup (name));
	}
	g_ptr_array_sort_values (names, (GCompareFunc) g_strcmp0);

	for (guint i = 0; i < names->len; i++) {
		g_autofree gchar *filename = NULL;
		g_autofree gchar *head = NULL;
		g_autofree gchar *host = NULL;
		g_autofree gchar *stem = NULL;
		g_autofree gchar *origin = NULL;
		g_autofree gchar *origin_id = NULL;
		g_autofree gchar *suite = NULL;
		g_autofree gchar *codename = NULL;
		g_auto(GStrv) lines = NULL;
		const gchar *underscore, *dists;

		if (g_cancellable_is_cancelled (cancellable))
			break;

		/* the host is what the name starts with; a source read from
		 * a directory has none */
		name = g_ptr_array_index (names, i);
		underscore = strchr (name, '_');
		if (underscore == NULL || underscore == name)
			continue;
		host = g_strndup (name, underscore - name);

		filename = g_build_filename (lists_dir, name, NULL);
		head = read_head (filename, cancellable);
		if (head == NULL)
			continue;
		lines = g_strsplit (head, "\n", -1);
		origin = release_dup_field (lines, "Origin");
		if (origin == NULL)
			continue;
		origin_id = origin_to_id (origin);
		suite = release_dup_field (lines, "Suite");
		codename = release_dup_field (lines, "Codename");

		hosts_add (hosts, origin_id, suite, host);
		hosts_add (hosts, origin_id, codename, host);

		/* <host>_<path>_dists_<directory>_InRelease */
		stem = g_strndup (name, strrchr (name, '_') - name);
		dists = g_strrstr (stem, "_dists_");
		if (dists != NULL)
			hosts_add (hosts, origin_id, dists + strlen ("_dists_"), host);

		if (!g_hash_table_contains (hosts, host))
			g_hash_table_insert (hosts, g_strdup (host), g_strdup (host));
	}

	return g_steal_pointer (&hosts);
}

/**
 * gs_packagekit_apt_hosts_lookup:
 * @hosts: (nullable) (element-type utf8 utf8): the hosts, from gs_packagekit_apt_hosts_load()
 * @origin: (nullable): the origin of a package, as "debian-testing-main"
 *
 * Gets the host of the apt source @origin names. An origin ends with the
 * component of the source, which may have hyphens as the suite may, so the
 * longest start of @origin which names a source is taken.
 *
 * Returns: (nullable): the host, or %NULL if no source is known by @origin
 */
const gchar *
gs_packagekit_apt_hosts_lookup (GHashTable  *hosts,
                                const gchar *origin)
{
	g_autofree gchar *key = NULL;
	const gchar *host;
	gchar *hyphen;

	if (hosts == NULL || origin == NULL)
		return NULL;

	host = g_hash_table_lookup (hosts, origin);
	if (host != NULL)
		return host;

	key = g_strdup (origin);
	while ((hyphen = strrchr (key, '-')) != NULL) {
		*hyphen = '\0';
		host = g_hash_table_lookup (hosts, key);
		if (host != NULL)
			return host;
	}

	return NULL;
}

/**
 * gs_packagekit_apt_hosts_refine_app:
 * @hosts: (nullable) (element-type utf8 utf8): the hosts, from gs_packagekit_apt_hosts_load()
 * @app: a #GsApp
 *
 * Gives @app the host of the apt source its package comes from, as the
 * hostname of its origin, unless it has one. The package ID says where the
 * package comes from; the origin of @app may be that of its catalogue
 * instead, which serves where the package is not resolved yet.
 *
 * Returns: %TRUE if @app has a hostname now
 */
gboolean
gs_packagekit_apt_hosts_refine_app (GHashTable *hosts,
                                    GsApp      *app)
{
	const gchar *source_id;
	const gchar *host = NULL;

	if (gs_app_get_origin_hostname (app) != NULL)
		return TRUE;

	source_id = gs_app_get_default_source_id (app);
	if (source_id != NULL) {
		g_auto(GStrv) split = pk_package_id_split (source_id);

		if (split != NULL)
			host = gs_packagekit_apt_hosts_lookup (hosts, gs_plugin_packagekit_data_get_origin (split[PK_PACKAGE_ID_DATA]));
	}
	if (host == NULL)
		host = gs_packagekit_apt_hosts_lookup (hosts, gs_app_get_origin (app));
	if (host == NULL)
		return FALSE;

	gs_app_set_origin_hostname (app, host);
	return TRUE;
}

/* Where the rules are for which keys and signatures are still good enough,
 * in the order apt looks for them: the first that is there is the one apt
 * checks its sources by */
static const gchar * const sqv_policies[] = {
	"/etc/crypto-policies/back-ends/apt-sequoia.config",
	"/var/lib/crypto-config/profiles/current/apt-sequoia.config",
	"/etc/crypto-policies/back-ends/sequoia.config",
	"/var/lib/crypto-config/profiles/current/sequoia.config",
	"/usr/share/apt/default-sequoia.config",
};

/* Runs sqv with the keyrings in @keyring_args and @args after them.
 *
 * Returns: %TRUE if it found a good signature by one of the keys */
static gboolean
run_sqv (GPtrArray    *keyring_args,
         GCancellable *cancellable,
         ...) G_GNUC_NULL_TERMINATED;

static gboolean
run_sqv (GPtrArray    *keyring_args,
         GCancellable *cancellable,
         ...)
{
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) subprocess = NULL;
	g_autoptr(GPtrArray) argv = g_ptr_array_new ();
	const gchar *arg;
	va_list args;

	g_ptr_array_add (argv, (gpointer) GS_PACKAGEKIT_APT_SQV);
	for (guint i = 0; i < keyring_args->len; i++)
		g_ptr_array_add (argv, g_ptr_array_index (keyring_args, i));
	va_start (args, cancellable);
	while ((arg = va_arg (args, const gchar *)) != NULL)
		g_ptr_array_add (argv, (gpointer) arg);
	va_end (args);
	g_ptr_array_add (argv, NULL);

	launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
					      G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	for (gsize i = 0; i < G_N_ELEMENTS (sqv_policies); i++) {
		if (g_file_test (sqv_policies[i], G_FILE_TEST_EXISTS)) {
			g_subprocess_launcher_setenv (launcher, "SEQUOIA_CRYPTO_POLICY", sqv_policies[i], TRUE);
			break;
		}
	}

	subprocess = g_subprocess_launcher_spawnv (launcher, (const gchar * const *) argv->pdata, NULL);
	if (subprocess == NULL)
		return FALSE;
	if (!g_subprocess_wait (subprocess, cancellable, NULL)) {
		g_subprocess_force_exit (subprocess);
		return FALSE;
	}

	return g_subprocess_get_successful (subprocess);
}

/* The text of the Release file @filename which a key of @keyring_args
 * signed, or NULL if none did. An InRelease file has its signature around
 * its text, and what stands outside of it, or is written in another way
 * than it reads, is not what was signed: so the text is the one sqv writes
 * out, in @output_filename, and not the file's. A Release file has its
 * signature in a file beside it. */
static gchar *
dup_signed_text (const gchar  *filename,
                 GPtrArray    *keyring_args,
                 const gchar  *output_filename,
                 GCancellable *cancellable)
{
	g_autofree gchar *text = NULL;

	if (g_str_has_suffix (filename, "_InRelease")) {
		gboolean signed_by_key;

		signed_by_key = run_sqv (keyring_args, cancellable,
					 "--output", output_filename,
					 "--cleartext", filename, NULL);

		/* sqv writes the text out as it reads it, before it knows
		 * whether the signature is good */
		if (signed_by_key)
			g_file_get_contents (output_filename, &text, NULL, NULL);
		g_unlink (output_filename);
	} else {
		g_autofree gchar *signature_filename = g_strconcat (filename, ".gpg", NULL);

		if (g_file_test (signature_filename, G_FILE_TEST_EXISTS) &&
		    run_sqv (keyring_args, cancellable,
			     "--signature-file", signature_filename, filename, NULL))
			g_file_get_contents (filename, &text, NULL, NULL);
	}

	return g_steal_pointer (&text);
}

/* Adds to @origin_ids the ID of every origin which @text may give as that
 * of its source. This is for a text nobody vouches for, so it takes all
 * that apt could read as an origin and more: the field in any case, with
 * spaces before its colon, with its value on the lines which follow, and
 * after "- ", which is how a signed text may write any of its lines. */
static void
add_claimed_origins (GHashTable  *origin_ids,
                     const gchar *text)
{
	g_auto(GStrv) lines = g_strsplit (text, "\n", -1);

	for (guint i = 0; lines[i] != NULL; i++) {
		const gchar *line = lines[i];
		g_autoptr(GString) value = NULL;
		const gchar *colon;
		gsize tag_len;

		if (g_str_has_prefix (line, "- "))
			line += 2;
		colon = strchr (line, ':');
		if (colon == NULL)
			continue;
		tag_len = colon - line;
		while (tag_len > 0 && g_ascii_isspace (line[tag_len - 1]))
			tag_len--;
		if (tag_len != strlen ("Origin") ||
		    g_ascii_strncasecmp (line, "Origin", tag_len) != 0)
			continue;

		value = g_string_new (colon + 1);
		for (guint j = i + 1; lines[j] != NULL && (lines[j][0] == ' ' || lines[j][0] == '\t'); j++)
			g_string_append (value, lines[j]);
		g_strstrip (value->str);
		g_hash_table_add (origin_ids, origin_to_id (value->str));
	}
}

static void
verified_add (GHashTable  *verified,
              const gchar *origin_id,
              const gchar *suite)
{
	if (suite != NULL && suite[0] != '\0')
		g_hash_table_insert (verified,
				     g_strdup_printf ("%s-%s", origin_id, suite),
				     g_strdup (origin_id));
}

/**
 * gs_packagekit_apt_hosts_load_verified:
 * @lists_dir: the directory apt keeps its lists in
 * @keyrings: (array zero-terminated=1): the keyrings of the official repositories
 * @cancellable: (nullable): a #GCancellable, or %NULL
 *
 * Reads which apt sources have a Release file signed by a key in one of
 * @keyrings, from the Release files in @lists_dir. This reads files and runs
 * sqv on each, so it is for a worker thread.
 *
 * A source is named as gs_packagekit_apt_hosts_load() names it, by its
 * origin and its suite, but never by its host: the names are for what
 * PackageKit says of a package, and they come from the signed text alone.
 *
 * A package names its source by the origin and suite alone, so the packages
 * of two sources which give the same origin cannot be told apart. An origin
 * which a source without such a signature gives too is therefore left out,
 * whoever else gives it. Nothing is signed for this function when a keyring
 * is missing, when sqv is, or when a Release file cannot be read.
 *
 * Returns: (transfer full) (element-type utf8 utf8): the sources which are
 *   signed, each with the ID of its origin
 */
GHashTable *
gs_packagekit_apt_hosts_load_verified (const gchar         *lists_dir,
                                       const gchar * const *keyrings,
                                       GCancellable        *cancellable)
{
	g_autoptr(GHashTable) verified = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GHashTable) claimed = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GPtrArray) keyring_args = g_ptr_array_new ();
	g_autofree gchar *output_dir = NULL;
	g_autofree gchar *output_filename = NULL;
	g_autoptr(GDir) dir = NULL;
	GHashTableIter iter;
	gpointer origin_id;
	const gchar *name;

	for (guint i = 0; keyrings != NULL && keyrings[i] != NULL; i++) {
		if (g_file_test (keyrings[i], G_FILE_TEST_IS_REGULAR)) {
			g_ptr_array_add (keyring_args, (gpointer) "--keyring");
			g_ptr_array_add (keyring_args, (gpointer) keyrings[i]);
		}
	}
	if (keyring_args->len == 0 ||
	    !g_file_test (GS_PACKAGEKIT_APT_SQV, G_FILE_TEST_IS_EXECUTABLE))
		return g_steal_pointer (&verified);

	dir = g_dir_open (lists_dir, 0, NULL);
	if (dir == NULL)
		return g_steal_pointer (&verified);

	/* a directory of this user's alone, as what is read back from it
	 * is taken for signed */
	output_dir = g_dir_make_tmp ("tare-store-release-XXXXXX", NULL);
	if (output_dir == NULL)
		return g_steal_pointer (&verified);
	output_filename = g_build_filename (output_dir, "signed-text", NULL);

	while ((name = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *filename = NULL;
		g_autofree gchar *text = NULL;

		if (!g_str_has_suffix (name, "_InRelease") && !g_str_has_suffix (name, "_Release"))
			continue;
		if (g_cancellable_is_cancelled (cancellable))
			break;

		filename = g_build_filename (lists_dir, name, NULL);
		text = dup_signed_text (filename, keyring_args, output_filename, cancellable);
		if (text != NULL) {
			g_auto(GStrv) lines = g_strsplit (text, "\n", -1);
			g_autofree gchar *origin = release_dup_field (lines, "Origin");
			g_autofree gchar *origin_id_signed = NULL;
			g_autofree gchar *suite = NULL;
			g_autofree gchar *codename = NULL;
			g_autofree gchar *stem = NULL;
			const gchar *dists;

			if (origin == NULL)
				continue;
			origin_id_signed = origin_to_id (origin);
			suite = release_dup_field (lines, "Suite");
			codename = release_dup_field (lines, "Codename");
			verified_add (verified, origin_id_signed, suite);
			verified_add (verified, origin_id_signed, codename);

			/* <host>_<path>_dists_<directory>_InRelease */
			stem = g_strndup (name, strrchr (name, '_') - name);
			dists = g_strrstr (stem, "_dists_");
			if (dists != NULL)
				verified_add (verified, origin_id_signed, dists + strlen ("_dists_"));
		} else if (g_file_get_contents (filename, &text, NULL, NULL)) {
			add_claimed_origins (claimed, text);
		} else {
			/* what it says cannot be known, so it may say anything */
			g_hash_table_remove_all (verified);
			break;
		}
	}

	g_rmdir (output_dir);

	/* a check which was stopped found no signature, which is not to be
	 * taken for a source without one */
	if (g_cancellable_is_cancelled (cancellable))
		g_hash_table_remove_all (verified);

	g_hash_table_iter_init (&iter, verified);
	while (g_hash_table_iter_next (&iter, NULL, &origin_id)) {
		if (g_hash_table_contains (claimed, origin_id))
			g_hash_table_iter_remove (&iter);
	}

	return g_steal_pointer (&verified);
}

/**
 * gs_packagekit_apt_hosts_is_verified:
 * @verified: (nullable) (element-type utf8 utf8): the signed sources, from
 *   gs_packagekit_apt_hosts_load_verified()
 * @origin: (nullable): the origin of a package, as "debian-testing-main"
 *
 * Gets whether @origin names an apt source whose Release file is signed by
 * a key of the official repositories. An origin ends with the component of
 * the source, as for gs_packagekit_apt_hosts_lookup().
 *
 * Returns: %TRUE if the source of @origin is signed
 */
gboolean
gs_packagekit_apt_hosts_is_verified (GHashTable  *verified,
                                     const gchar *origin)
{
	g_autofree gchar *key = NULL;
	gchar *hyphen;

	if (verified == NULL || origin == NULL)
		return FALSE;
	if (g_hash_table_contains (verified, origin))
		return TRUE;

	key = g_strdup (origin);
	while ((hyphen = strrchr (key, '-')) != NULL) {
		*hyphen = '\0';
		if (g_hash_table_contains (verified, key))
			return TRUE;
	}

	return FALSE;
}

/**
 * gs_packagekit_apt_hosts_app_is_verified:
 * @verified: (nullable) (element-type utf8 utf8): the signed sources, from
 *   gs_packagekit_apt_hosts_load_verified()
 * @app: a #GsApp
 *
 * Gets whether the packages of @app come from apt sources signed by a key of
 * the official repositories. Only the package IDs are asked, which PackageKit
 * made: the origin of @app may be that of its catalogue, which is the word
 * of whoever wrote the catalogue.
 *
 * An installed package whose version no source has any more is of the origin
 * "local". That says nothing when another package of @app names a source, as
 * the update of an installed app does, and is not enough alone.
 *
 * Returns: %TRUE if a package of @app comes from a signed source and none
 *   from another
 */
gboolean
gs_packagekit_apt_hosts_app_is_verified (GHashTable *verified,
                                         GsApp      *app)
{
	GPtrArray *source_ids = gs_app_get_source_ids (app);
	gboolean any_verified = FALSE;

	if (verified == NULL)
		return FALSE;

	for (guint i = 0; i < source_ids->len; i++) {
		g_auto(GStrv) split = pk_package_id_split (g_ptr_array_index (source_ids, i));
		const gchar *origin;

		if (split == NULL)
			return FALSE;
		origin = gs_plugin_packagekit_data_get_origin (split[PK_PACKAGE_ID_DATA]);
		if (g_strcmp0 (origin, "local") == 0)
			continue;
		if (!gs_packagekit_apt_hosts_is_verified (verified, origin))
			return FALSE;
		any_verified = TRUE;
	}

	return any_verified;
}
