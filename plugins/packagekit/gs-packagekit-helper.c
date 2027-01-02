/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2016-2018 Richard Hughes <richard@hughsie.com>
 * Copyright (C) 2019 Kalev Lember <klember@redhat.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib.h>

#include "gs-packagekit-helper.h"
#include "packagekit-common.h"

struct _GsPackagekitHelper {
	GObject			 parent_instance;

	/* Map of source/package ID to `GsApp` instance: */
	GHashTable		*apps;  /* (not nullable) (owned) (element-type utf8 GsApp) */
	/* The apps, in the order they were added: */
	GPtrArray		*app_list;  /* (not nullable) (owned) (element-type GsApp) */

	GsApp			*progress_app;  /* (owned) (nullable) */
	GsPlugin		*plugin;  /* (owned) (not nullable) */
	gboolean		 allow_emit_updates_changed;
};

G_DEFINE_TYPE (GsPackagekitHelper, gs_packagekit_helper, G_TYPE_OBJECT)

/* Whether a transaction with @role is an operation on the apps it was
 * started for, and not a query about them */
static gboolean
role_is_operation (PkRoleEnum role)
{
	return role == PK_ROLE_ENUM_INSTALL_PACKAGES ||
	       role == PK_ROLE_ENUM_INSTALL_FILES ||
	       role == PK_ROLE_ENUM_UPDATE_PACKAGES ||
	       role == PK_ROLE_ENUM_REMOVE_PACKAGES;
}

/* The progress of an operation whose transaction reports @percentage.
 *
 * A transaction which downloads packages and then installs them reports two
 * runs: the download from 0 to 100, then no percentage, then the install
 * from 0 to nearly 100 in the steps of dpkg. PackageKit 1.4.1 with its apt
 * backend reported a real install of two packages as 0 to 96, then 11, 44,
 * 55 and 88. The store lets no percentage fall, so it would show the end of
 * the download until the install was over. The download is the first half
 * of the operation and the install the second, as aptdaemon has them. A
 * transaction which only downloads, or which had nothing to download, has
 * one run, which is the whole operation. */
static guint
operation_progress (PkProgress *progress, guint percentage)
{
	const gchar *downloaded_key = "GsPackagekitHelper::downloaded";

	if (pk_bitfield_contain (pk_progress_get_transaction_flags (progress),
				 PK_TRANSACTION_FLAG_ENUM_ONLY_DOWNLOAD))
		return percentage;

	if (pk_progress_get_status (progress) == PK_STATUS_ENUM_DOWNLOAD) {
		/* kept on @progress, which is the transaction's, as a helper
		 * can be that of two transactions */
		g_object_set_data (G_OBJECT (progress), downloaded_key, GINT_TO_POINTER (TRUE));
		return percentage / 2;
	}

	if (g_object_get_data (G_OBJECT (progress), downloaded_key) != NULL)
		return 50 + percentage / 2;

	return percentage;
}

void
gs_packagekit_helper_cb (PkProgress *progress, PkProgressType type, gpointer user_data)
{
	GsPackagekitHelper *self = GS_PACKAGEKIT_HELPER (user_data);
	GsPlugin *plugin = gs_packagekit_helper_get_plugin (self);
	const gchar *package_id = pk_progress_get_package_id (progress);
	GsApp *app = NULL;

	/* optional */
	if (self->progress_app != NULL)
		app = self->progress_app;
	else if (package_id != NULL)
		app = gs_packagekit_helper_get_app_by_id (self, package_id);

	if (type == PK_PROGRESS_TYPE_STATUS) {
		PkStatusEnum status = pk_progress_get_status (progress);

		/* If we’re installing or removing a package, this may
		 * invalidate a previously-returned pending OS upgrade’s list of
		 * packages.
		 *
		 * FIXME: We can’t currently emit a more specific signal on the
		 * OS upgrade’s #GsApp, because it is not
		 * built by the PackageKit plugin, which therefore cannot reach
		 * the right #GsApp to modify its download state.
		 * */
		if ((self->allow_emit_updates_changed) &&
		    (status == PK_STATUS_ENUM_INSTALL ||
		     status == PK_STATUS_ENUM_UPDATE ||
		     status == PK_STATUS_ENUM_CLEANUP ||
		     status == PK_STATUS_ENUM_REMOVE) &&
		    (app == NULL ||
		     (gs_app_get_kind (app) != AS_COMPONENT_KIND_OPERATING_SYSTEM &&
		      gs_app_get_id (app) != NULL))) {
			/* this callback can be called many times in a row; limit how often
			   the GUI part is notified, to not refresh the Updates page too often */
			static gint64 last_notify = 0;
			gint64 current_time = g_get_real_time ();

			/* Just out-of-blue chosen 3 minutes interval between notifications */
			if (current_time - last_notify >= G_USEC_PER_SEC * 60 * 3) {
				g_debug ("notify about updates-changed from %s", G_STRFUNC);
				last_notify = current_time;
				gs_plugin_updates_changed (plugin);
			}
		}
	} else if (type == PK_PROGRESS_TYPE_PERCENTAGE) {
		gint percentage = pk_progress_get_percentage (progress);

		if (percentage < 0 || percentage > 100) {
			/* unknown */
		} else if (self->progress_app != NULL ||
			   !role_is_operation (pk_progress_get_role (progress))) {
			if (app != NULL)
				gs_app_set_progress (app, (guint) percentage);
		} else if (pk_progress_get_status (progress) != PK_STATUS_ENUM_LOADING_CACHE) {
			/* PackageKit's percentage is that of the transaction,
			 * which works on the packages of all the apps and on
			 * those they need, and @package_id is only the one it
			 * named last: every app is that far. The store shows
			 * the average over the packages of an OS update
			 * (ProxyGroup in lib/gs-store-runner.c), which is the
			 * transaction's percentage once each of them has it.
			 *
			 * While the backend loads its cache, the percentage
			 * is that of the loading, which ends at 100: told of
			 * it, the store would show 100% to the end, as it
			 * lets no percentage fall. The status tells the
			 * loading apart, where the package named does not:
			 * PackageKit sends a percentage up to 100 ms late,
			 * after packages it named since, but always before
			 * the next status. */
			guint app_progress = operation_progress (progress, (guint) percentage);

			for (guint i = 0; i < self->app_list->len; i++)
				gs_app_set_progress (g_ptr_array_index (self->app_list, i), app_progress);
		}
	}

	/* Only go from TRUE to FALSE - it doesn't make sense for a package
	 * install to become cancellable again later on */
	if (self->progress_app != NULL ||
	    !role_is_operation (pk_progress_get_role (progress))) {
		if (app != NULL && gs_app_get_allow_cancel (app))
			gs_app_set_allow_cancel (app, pk_progress_get_allow_cancel (progress));
	} else if (type == PK_PROGRESS_TYPE_ALLOW_CANCEL &&
		   !pk_progress_get_allow_cancel (progress)) {
		/* as the percentage, it is the transaction's: no app can be
		 * cancelled any more, whichever package was named last. Only
		 * when it is reported, as @progress says FALSE before the
		 * client has read it from the transaction. */
		for (guint i = 0; i < self->app_list->len; i++)
			gs_app_set_allow_cancel (g_ptr_array_index (self->app_list, i), FALSE);
	}
}

void
gs_packagekit_helper_add_app (GsPackagekitHelper *self, GsApp *app)
{
	GPtrArray *source_ids = gs_app_get_source_ids (app);

	g_return_if_fail (GS_IS_PACKAGEKIT_HELPER (self));
	g_return_if_fail (GS_IS_APP (app));

	for (guint i = 0; i < source_ids->len; i++) {
		const gchar *source_id = g_ptr_array_index (source_ids, i);
		g_hash_table_insert (self->apps,
				     g_strdup (source_id),
				     g_object_ref (app));
	}
	g_ptr_array_add (self->app_list, g_object_ref (app));
}

void
gs_packagekit_helper_set_progress_app (GsPackagekitHelper *self, GsApp *progress_app)
{
	g_return_if_fail (GS_IS_PACKAGEKIT_HELPER (self));
	g_return_if_fail (progress_app == NULL || GS_IS_APP (progress_app));

	g_set_object (&self->progress_app, progress_app);
}

/*
 * gs_packagekit_helper_set_allow_emit_updates_changed:
 * @self: a #GsPackagekitHelper
 * @allow_emit_updates_changed: whether to allow emission of the updates-changed signal
 *
 * Set whether to allow emitting the #GsPlugin:updates-changed signal at any time through the task,
 * or whether to block it.
 *
 * Block it for what only reads or downloads updates. On Debian, PackageKit can report the statuses
 * of an installation or a removal while it gets the list of updates. The signal makes the store load
 * that list again, which would emit the signal again: a loop that the minimum interval between
 * notifications in gs_packagekit_helper_cb() slows down, but doesn't end.
 * See !1817 and #2462 of GNOME Software.
 */
void
gs_packagekit_helper_set_allow_emit_updates_changed (GsPackagekitHelper *self,
						     gboolean allow_emit_updates_changed)
{
	g_return_if_fail (GS_IS_PACKAGEKIT_HELPER (self));

	self->allow_emit_updates_changed = allow_emit_updates_changed;
}

GsPlugin *
gs_packagekit_helper_get_plugin (GsPackagekitHelper *self)
{
	g_return_val_if_fail (GS_IS_PACKAGEKIT_HELPER (self), NULL);

	return self->plugin;
}

/* The app which has @package_id among its source IDs. A source ID is the ID
 * a query gave for the package, whose data is the package's origin. While a
 * transaction installs the package, PackageKit's apt backend reports it with
 * "+manual:" or "+auto:" before the origin, and the app is found by that ID
 * too. */
GsApp *
gs_packagekit_helper_get_app_by_id (GsPackagekitHelper *self, const gchar *package_id)
{
	const gchar * const prefixes[] = { "+manual:", "+auto:" };
	const gchar *data;
	GsApp *app;

	g_return_val_if_fail (GS_IS_PACKAGEKIT_HELPER (self), NULL);
	g_return_val_if_fail (package_id != NULL, NULL);

	app = g_hash_table_lookup (self->apps, package_id);
	if (app != NULL)
		return app;

	data = strrchr (package_id, ';');
	if (data == NULL || data[1] != '+')
		return NULL;
	data++;

	for (gsize i = 0; i < G_N_ELEMENTS (prefixes); i++) {
		g_autofree gchar *queried_id = NULL;

		if (!g_str_has_prefix (data, prefixes[i]))
			continue;
		queried_id = g_strdup_printf ("%.*s%s", (gint) (data - package_id), package_id,
					      data + strlen (prefixes[i]));
		return g_hash_table_lookup (self->apps, queried_id);
	}
	return NULL;
}

static void
gs_packagekit_helper_finalize (GObject *object)
{
	GsPackagekitHelper *self = GS_PACKAGEKIT_HELPER (object);

	g_object_unref (self->plugin);
	g_clear_object (&self->progress_app);
	g_hash_table_unref (self->apps);
	g_ptr_array_unref (self->app_list);

	G_OBJECT_CLASS (gs_packagekit_helper_parent_class)->finalize (object);
}

static void
gs_packagekit_helper_class_init (GsPackagekitHelperClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	object_class->finalize = gs_packagekit_helper_finalize;
}

static void
gs_packagekit_helper_init (GsPackagekitHelper *self)
{
	self->apps = g_hash_table_new_full (g_str_hash, g_str_equal,
					    g_free, (GDestroyNotify) g_object_unref);
	self->app_list = g_ptr_array_new_with_free_func (g_object_unref);
	self->allow_emit_updates_changed = TRUE;
}

GsPackagekitHelper *
gs_packagekit_helper_new (GsPlugin *plugin)
{
	GsPackagekitHelper *self;

	g_return_val_if_fail (GS_IS_PLUGIN (plugin), NULL);

	self = g_object_new (GS_TYPE_PACKAGEKIT_HELPER, NULL);
	self->plugin = g_object_ref (plugin);
	return GS_PACKAGEKIT_HELPER (self);
}
