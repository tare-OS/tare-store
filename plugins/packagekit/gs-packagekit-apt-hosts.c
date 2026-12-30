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
 */

#include "config.h"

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
