/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * Copyright (C) 2018 Richard Hughes <richard@hughsie.com>
 * Copyright (C) 2018 Kalev Lember <klember@redhat.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <config.h>

#include "gs-flatpak-app.h"
#include "gs-flatpak-transaction.h"
#include "gs-flatpak-enums.h"

struct _GsFlatpakTransaction {
	FlatpakTransaction	 parent_instance;
	GHashTable		*refhash;	/* ref:GsApp */
	GError			*first_operation_error;
	GsFlatpakErrorMode		 error_mode;
	FlatpakTransactionOperation *error_operation;  /* (nullable) (owned) */
};

enum {
	SIGNAL_REF_TO_APP,
	LAST_SIGNAL
};

static guint signals[LAST_SIGNAL] = { 0 };

G_DEFINE_TYPE (GsFlatpakTransaction, gs_flatpak_transaction, FLATPAK_TYPE_TRANSACTION)

typedef enum {
	PROP_ERROR_MODE = 1,
} GsFlatpakTransactionProperty;

static GParamSpec *props[PROP_ERROR_MODE + 1] = { NULL, };

static void
gs_flatpak_transaction_get_property (GObject    *object,
                                     guint       prop_id,
                                     GValue     *value,
                                     GParamSpec *pspec)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (object);

	switch ((GsFlatpakTransactionProperty) prop_id) {
	case PROP_ERROR_MODE:
		g_value_set_enum (value, self->error_mode);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
gs_flatpak_transaction_set_property (GObject      *object,
                                     guint         prop_id,
                                     const GValue *value,
                                     GParamSpec   *pspec)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (object);

	switch ((GsFlatpakTransactionProperty) prop_id) {
	case PROP_ERROR_MODE:
		/* Construct only. */
		self->error_mode = g_value_get_enum (value);
		g_object_notify_by_pspec (object, props[prop_id]);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
gs_flatpak_transaction_dispose (GObject *object)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (object);

	g_clear_object (&self->error_operation);

	G_OBJECT_CLASS (gs_flatpak_transaction_parent_class)->dispose (object);
}

static void
gs_flatpak_transaction_finalize (GObject *object)
{
	GsFlatpakTransaction *self;
	g_return_if_fail (GS_IS_FLATPAK_TRANSACTION (object));
	self = GS_FLATPAK_TRANSACTION (object);

	g_assert (self != NULL);
	g_hash_table_unref (self->refhash);
	if (self->first_operation_error != NULL)
		g_error_free (self->first_operation_error);

	G_OBJECT_CLASS (gs_flatpak_transaction_parent_class)->finalize (object);
}

static void
gs_flatpak_transaction_add_app_internal (GsFlatpakTransaction *self, GsApp *app)
{
	g_autofree gchar *ref = gs_flatpak_app_get_ref_display (app);
	g_hash_table_insert (self->refhash, g_steal_pointer (&ref), g_object_ref (app));
}

void
gs_flatpak_transaction_add_app (FlatpakTransaction *transaction, GsApp *app)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (transaction);
	gs_flatpak_transaction_add_app_internal (self, app);
	if (gs_app_get_runtime (app) != NULL)
		gs_flatpak_transaction_add_app_internal (self, gs_app_get_runtime (app));
}

static GsApp *
_ref_to_app (GsFlatpakTransaction *self, const gchar *ref)
{
	GsApp *app = g_hash_table_lookup (self->refhash, ref);
	if (app != NULL)
		return g_object_ref (app);
	g_signal_emit (self, signals[SIGNAL_REF_TO_APP], 0, ref, &app);

	/* Cache the result */
	if (app != NULL)
		g_hash_table_insert (self->refhash, g_strdup (ref), g_object_ref (app));

	return app;
}

static void
_transaction_operation_set_app (FlatpakTransactionOperation *op, GsApp *app)
{
	g_object_set_data_full (G_OBJECT (op), "GsApp",
				g_object_ref (app), (GDestroyNotify) g_object_unref);
}

static GsApp *
_transaction_operation_get_app (FlatpakTransactionOperation *op)
{
	return g_object_get_data (G_OBJECT (op), "GsApp");
}

/* A transaction for the whole system asks flatpak's system helper to add the
 * remotes of a .flatpakref or of a bundle, and the helper asks for a password.
 * libflatpak makes that call without the cancellable of the transaction (it
 * passes %NULL to flatpak_dir_modify_remote(), as of 1.18), so a cancelled
 * transaction would wait for as long as the password is asked for, and the
 * store could not exit.
 *
 * This answers the call in place of the helper once the transaction is
 * cancelled, with the error that a cancelled call gives. The other calls to the
 * helper have the cancellable. libflatpak adds the remotes before it downloads
 * or installs anything, and the helper adds one completely or not at all. */
typedef struct {
	GMutex		 mutex;
	gboolean	 cancelled;  /* (mutex mutex) */
	guint32		 call_serial;  /* (mutex mutex); of the call to the helper, 0 if none waits */
	guint32		 ping_serial;  /* (mutex mutex); see remote_call_answer(), 0 if none waits */
	GDBusConnection	*connection;  /* (owned) */
} RemoteCall;

static void
remote_call_clear (RemoteCall *call)
{
	g_mutex_clear (&call->mutex);
	g_clear_object (&call->connection);
}

static void
remote_call_unref (RemoteCall *call)
{
	g_atomic_rc_box_release_full (call, (GDestroyNotify) remote_call_clear);
}

/* Only a message which comes in can end the wait for a call. This asks the bus
 * for one, which remote_call_filter_cb() turns into the answer. Called with the
 * mutex held. */
static void
remote_call_answer (RemoteCall *call)
{
	g_autoptr(GDBusMessage) ping = NULL;

	if (!call->cancelled || call->call_serial == 0 || call->ping_serial != 0)
		return;

	ping = g_dbus_message_new_method_call ("org.freedesktop.DBus", "/org/freedesktop/DBus",
					       "org.freedesktop.DBus", "GetId");
	/* this fails if the connection is closed, which ends the wait as well */
	g_dbus_connection_send_message (call->connection, ping, G_DBUS_SEND_MESSAGE_FLAGS_NONE,
					&call->ping_serial, NULL);
}

/* Run in the thread of the connection. */
static GDBusMessage *
remote_call_filter_cb (GDBusConnection *connection,
                       GDBusMessage    *message,
                       gboolean         incoming,
                       gpointer         user_data)
{
	RemoteCall *call = user_data;
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new (&call->mutex);

	if (!incoming) {
		if (g_dbus_message_get_message_type (message) != G_DBUS_MESSAGE_TYPE_METHOD_CALL ||
		    g_strcmp0 (g_dbus_message_get_interface (message), "org.freedesktop.Flatpak.SystemHelper") != 0 ||
		    g_strcmp0 (g_dbus_message_get_member (message), "ConfigureRemote") != 0)
			return message;

		call->call_serial = g_dbus_message_get_serial (message);
		if (!call->cancelled)
			return message;

		/* don't even ask for the password */
		remote_call_answer (call);
		g_object_unref (message);
		return NULL;
	}

	if (call->call_serial != 0 &&
	    g_dbus_message_get_reply_serial (message) == call->call_serial) {
		call->call_serial = 0;
	} else if (call->ping_serial != 0 &&
		   g_dbus_message_get_reply_serial (message) == call->ping_serial) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *error_name = NULL;

		call->ping_serial = 0;
		/* the helper answered first; the next call gets its own ping */
		if (call->call_serial == 0)
			return message;

		error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Operation was cancelled");
		error_name = g_dbus_error_encode_gerror (error);
		g_object_unref (message);
		message = g_dbus_message_new ();
		g_dbus_message_set_message_type (message, G_DBUS_MESSAGE_TYPE_ERROR);
		g_dbus_message_set_reply_serial (message, call->call_serial);
		g_dbus_message_set_error_name (message, error_name);
		g_dbus_message_set_body (message, g_variant_new ("(s)", error->message));
		call->call_serial = 0;
	}

	return message;
}

static void
remote_call_cancelled_cb (GCancellable *cancellable,
                          gpointer      user_data)
{
	RemoteCall *call = user_data;
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new (&call->mutex);

	call->cancelled = TRUE;
	remote_call_answer (call);
}

/* flatpak_transaction_run(), which also returns when @cancellable is cancelled
 * while the system helper is asked to add a remote. The transactions and the
 * changes of repositories share one worker thread, so while this one runs, a
 * call of ConfigureRemote is its own. */
static gboolean
transaction_run_cancellable (FlatpakTransaction  *transaction,
                             GCancellable        *cancellable,
                             GError             **error)
{
	g_autoptr(FlatpakInstallation) installation = flatpak_transaction_get_installation (transaction);
	g_autoptr(GDBusConnection) connection = NULL;
	RemoteCall *call;
	gulong cancelled_id;
	guint filter_id;
	gboolean ret;

	/* The connection which libflatpak uses; without it, it fails by itself.
	 * Not with @cancellable: libflatpak can get as far as the call with one
	 * which is cancelled already. The store has the connection open. */
	if (cancellable != NULL && !flatpak_installation_get_is_user (installation))
		connection = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
	if (connection == NULL)
		return flatpak_transaction_run (transaction, cancellable, error);

	call = g_atomic_rc_box_new0 (RemoteCall);
	g_mutex_init (&call->mutex);
	call->connection = g_object_ref (connection);

	filter_id = g_dbus_connection_add_filter (connection, remote_call_filter_cb,
						  g_atomic_rc_box_acquire (call),
						  (GDestroyNotify) remote_call_unref);
	cancelled_id = g_cancellable_connect (cancellable, G_CALLBACK (remote_call_cancelled_cb), call, NULL);

	ret = flatpak_transaction_run (transaction, cancellable, error);

	g_cancellable_disconnect (cancellable, cancelled_id);
	g_dbus_connection_remove_filter (connection, filter_id);
	remote_call_unref (call);

	return ret;
}

gboolean
gs_flatpak_transaction_run (FlatpakTransaction *transaction,
                            GCancellable *cancellable,
                            GError **error)

{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (transaction);
	g_autoptr(GError) error_local = NULL;

	if (!transaction_run_cancellable (transaction, cancellable, &error_local)) {
		/* whole transaction failed; restore the state for all the apps involved */
		g_autolist(GObject) ops = flatpak_transaction_get_operations (transaction);
		for (GList *l = ops; l != NULL; l = l->next) {
			FlatpakTransactionOperation *op = l->data;
			const gchar *ref = flatpak_transaction_operation_get_ref (op);
			g_autoptr(GsApp) app = _ref_to_app (self, ref);
			if (app == NULL) {
				g_warning ("failed to find app for %s", ref);
				continue;
			}
			gs_app_set_state_recover (app);
		}

		if (self->first_operation_error != NULL) {
			g_propagate_error (error, g_steal_pointer (&self->first_operation_error));
			return FALSE;
		} else {
			g_propagate_error (error, g_steal_pointer (&error_local));
			return FALSE;
		}
	}

	return TRUE;
}

static gboolean
_transaction_ready (FlatpakTransaction *transaction)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (transaction);
	g_autolist(GObject) ops = NULL;

	/* nothing to do */
	ops = flatpak_transaction_get_operations (transaction);
	if (ops == NULL)
		return TRUE;
	for (GList *l = ops; l != NULL; l = l->next) {
		FlatpakTransactionOperation *op = l->data;
		const gchar *ref = flatpak_transaction_operation_get_ref (op);
		g_autoptr(GsApp) app = _ref_to_app (self, ref);
		if (app != NULL) {
			_transaction_operation_set_app (op, app);
			/* if we're updating a component, then mark all the apps
			 * involved to ensure updating the button state */
			if (flatpak_transaction_operation_get_operation_type (op) == FLATPAK_TRANSACTION_OPERATION_UPDATE) {
				if (gs_app_get_state (app) == GS_APP_STATE_UNKNOWN ||
				    gs_app_get_state (app) == GS_APP_STATE_INSTALLED)
					gs_app_set_state (app, GS_APP_STATE_UPDATABLE_LIVE);

				gs_app_set_state (app, GS_APP_STATE_INSTALLING);
			}
		}

		/* Debug dump. */
		{
			GPtrArray *related_to_ops = flatpak_transaction_operation_get_related_to_ops (op);
			g_autoptr(GString) debug_message = g_string_new ("");

			g_string_append_printf (debug_message,
						"%s: op %p, app %s (%p), download size %" G_GUINT64_FORMAT ", related-to:",
						G_STRFUNC, op,
						app ? gs_app_get_unique_id (app) : "?",
						app,
						flatpak_transaction_operation_get_download_size (op));
			for (gsize i = 0; related_to_ops != NULL && i < related_to_ops->len; i++) {
				FlatpakTransactionOperation *related_to_op = g_ptr_array_index (related_to_ops, i);
				g_string_append_printf (debug_message,
							"\n ├ %s (%p)", flatpak_transaction_operation_get_ref (related_to_op), related_to_op);
			}
			g_string_append (debug_message, "\n └ (end)");
			g_assert (debug_message != NULL);  /* -Wnull-dereference false positive */
			g_debug ("%s", debug_message->str);
		}
	}
	return TRUE;
}

typedef struct
{
	GsFlatpakTransaction *transaction;  /* (owned) */
	FlatpakTransactionOperation *operation;  /* (owned) */
	GsApp *app;  /* (owned) */
} ProgressData;

static void
progress_data_free (ProgressData *data)
{
	g_clear_object (&data->operation);
	g_clear_object (&data->app);
	g_clear_object (&data->transaction);
	g_free (data);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ProgressData, progress_data_free)

/* What is known, for one root operation, of an operation met on the way to it */
typedef enum {
	OP_RELATION_FOLLOWING = 1,  /* its related-to operations are being followed */
	OP_RELATION_RELATED,
	OP_RELATION_UNRELATED,
} OpRelation;

static gboolean
op_is_related_to_op_recurse (FlatpakTransactionOperation *op,
			     FlatpakTransactionOperation *root_op,
			     GHashTable *related_ops,
			     gboolean *loop_seen)
{
	GPtrArray *related_to_ops;  /* (element-type FlatpakTransactionOperation) */

	if (op == root_op)
		return TRUE;

	/* The operations can be related in a loop: libflatpak relates an
	 * extension to its runtime, and the runtime to an extension with
	 * extra data, which needs it to be set up. An operation met again
	 * while its related-to operations are followed ends that branch, so
	 * the recursion is at most as deep as there are operations.
	 * See: https://gitlab.gnome.org/GNOME/gnome-software/-/issues/2689 */
	switch (GPOINTER_TO_INT (g_hash_table_lookup (related_ops, op))) {
	case OP_RELATION_RELATED:
		return TRUE;
	case OP_RELATION_UNRELATED:
		return FALSE;
	case OP_RELATION_FOLLOWING:
		*loop_seen = TRUE;
		return FALSE;
	default:
		break;
	}

	g_hash_table_insert (related_ops, op, GINT_TO_POINTER (OP_RELATION_FOLLOWING));

	related_to_ops = flatpak_transaction_operation_get_related_to_ops (op);
	for (gsize i = 0; related_to_ops != NULL && i < related_to_ops->len; i++) {
		FlatpakTransactionOperation *related_to_op = g_ptr_array_index (related_to_ops, i);
		if (op_is_related_to_op_recurse (related_to_op, root_op, related_ops, loop_seen)) {
			g_hash_table_insert (related_ops, op, GINT_TO_POINTER (OP_RELATION_RELATED));
			return TRUE;
		}
	}

	g_hash_table_insert (related_ops, op, GINT_TO_POINTER (OP_RELATION_UNRELATED));

	return FALSE;
}

/*
 * op_is_related_to_op:
 * @op: the #FlatpakTransactionOperation to start from
 * @root_op: the #FlatpakTransactionOperation to look for
 * @related_ops: (element-type FlatpakTransactionOperation OpRelation): the
 *    answers already found for @root_op, which are of no use for another root
 *
 * Get whether @op is @root_op or was added to the transaction because of it,
 * directly or through other operations.
 *
 * Returns: %TRUE if following the related-to operations of @op leads to
 *    @root_op
 */
static gboolean
op_is_related_to_op (FlatpakTransactionOperation *op,
		     FlatpakTransactionOperation *root_op,
		     GHashTable *related_ops)
{
	gboolean loop_seen = FALSE;
	gboolean is_related = op_is_related_to_op_recurse (op, root_op, related_ops, &loop_seen);

	/* A search which went round a loop and then found @root_op may have
	 * recorded an operation of the loop as unrelated: it came back to
	 * that operation before another of its branches reached @root_op.
	 * Forget what is recorded rather than tell those answers from the
	 * right ones. A search which does not find @root_op leaves none. */
	if (is_related && loop_seen)
		g_hash_table_remove_all (related_ops);

	return is_related;
}

static guint64
saturated_uint64_add (guint64 a, guint64 b)
{
	return (a <= G_MAXUINT64 - b) ? a + b : G_MAXUINT64;
}

/*
 * update_progress_for_op:
 * @self: a #GsFlatpakTransaction
 * @current_progress: progress reporting object
 * @ops: results of calling flatpak_transaction_get_operations() on @self, for performance
 * @current_op: the #FlatpakTransactionOperation which the @current_progress is
 *    for; this is the operation currently being run by libflatpak
 * @root_op: the #FlatpakTransactionOperation at the root of the operation subtree
 *    to calculate progress for
 * @related_ops: (element-type FlatpakTransactionOperation OpRelation): an empty
 *    hash table, for op_is_related_to_op() to record its answers for @root_op
 *
 * Calculate and update the #GsApp:progress for each app associated with
 * @root_op in a flatpak transaction. This will include the #GsApp for the app
 * being installed (for example), but also the #GsApps for all of its runtimes
 * and locales, and any other dependencies of them.
 *
 * Each #GsApp:progress is calculated based on the sum of the progress of all
 * the apps related to that one — so the progress for an app will factor in the
 * progress for all its runtimes.
 */
static void
update_progress_for_op (GsFlatpakTransaction        *self,
                        FlatpakTransactionProgress  *current_progress,
                        GList                       *ops,
                        FlatpakTransactionOperation *current_op,
                        FlatpakTransactionOperation *root_op,
                        GHashTable                  *related_ops)
{
	g_autoptr(GsApp) root_app = NULL;
	guint64 related_prior_download_bytes = 0;
	guint64 related_download_bytes = 0;
	guint64 current_bytes_transferred = flatpak_transaction_progress_get_bytes_transferred (current_progress);
	gboolean seen_current_op = FALSE, seen_root_op = FALSE;
	gboolean root_op_skipped = flatpak_transaction_operation_get_is_skipped (root_op);
	guint percent;

	/* If @root_op is being skipped and its GsApp isn't being
	 * installed/removed, don't update the progress on it. It may be that
	 * @root_op is the runtime of an app and the app is the thing the
	 * transaction was created for.
	 */
	if (root_op_skipped) {
		/* _transaction_operation_set_app() is only called on non-skipped ops */
		const gchar *ref = flatpak_transaction_operation_get_ref (root_op);
		root_app = _ref_to_app (self, ref);
		if (root_app == NULL) {
			g_warning ("Couldn't find GsApp for transaction operation %s",
			           flatpak_transaction_operation_get_ref (root_op));
			return;
		}
		if (gs_app_get_state (root_app) != GS_APP_STATE_INSTALLING &&
		    gs_app_get_state (root_app) != GS_APP_STATE_REMOVING &&
		    gs_app_get_state (root_app) != GS_APP_STATE_DOWNLOADING)
			return;
	} else {
		GsApp *unskipped_root_app = _transaction_operation_get_app (root_op);
		if (unskipped_root_app == NULL) {
			g_warning ("Couldn't find GsApp for transaction operation %s",
			           flatpak_transaction_operation_get_ref (root_op));
			return;
		}
		root_app = g_object_ref (unskipped_root_app);
	}

	/* This relies on ops in a #FlatpakTransaction being run in the order
	 * they’re returned by flatpak_transaction_get_operations(), which is true. */
	for (GList *l = ops; l != NULL; l = l->next) {
		FlatpakTransactionOperation *op = FLATPAK_TRANSACTION_OPERATION (l->data);
		guint64 op_download_size = flatpak_transaction_operation_get_download_size (op);

		if (op == current_op)
			seen_current_op = TRUE;
		if (op == root_op)
			seen_root_op = TRUE;

		/* Currently libflatpak doesn't return skipped ops in
		 * flatpak_transaction_get_operations(), but check just in case.
		 */
		if (op == root_op && root_op_skipped)
			continue;

		if (op_is_related_to_op (op, root_op, related_ops)) {
			/* Saturate instead of overflowing */
			related_download_bytes = saturated_uint64_add (related_download_bytes, op_download_size);
			if (!seen_current_op)
				related_prior_download_bytes = saturated_uint64_add (related_prior_download_bytes, op_download_size);
		}
	}

	g_assert (related_prior_download_bytes <= related_download_bytes);
	g_assert (seen_root_op || root_op_skipped);

	/* Avoid overflows when converting to percent, at the cost of losing
	 * some precision in the least significant digits. */
	if (related_prior_download_bytes > G_MAXUINT64 / 100 ||
	    current_bytes_transferred > G_MAXUINT64 / 100) {
		related_prior_download_bytes /= 100;
		    current_bytes_transferred /= 100;
		    related_download_bytes /= 100;
	}

	/* Update the progress of @root_app. */
	if (related_download_bytes > 0)
		percent = ((related_prior_download_bytes * 100 / related_download_bytes) +
		           (current_bytes_transferred * 100 / related_download_bytes));
	else
		percent = 0;

	if (gs_app_get_progress (root_app) == 100 ||
	    gs_app_get_progress (root_app) == GS_APP_PROGRESS_UNKNOWN ||
	    gs_app_get_progress (root_app) <= percent) {
		gs_app_set_progress (root_app, percent);
	} else {
		g_warning ("ignoring percentage %u%% -> %u%% as going down on app %s",
			   gs_app_get_progress (root_app), percent,
			   gs_app_get_unique_id (root_app));
	}
}

static void
update_progress_for_op_recurse_up (GsFlatpakTransaction        *self,
				   FlatpakTransactionProgress  *progress,
				   GList                       *ops,
				   FlatpakTransactionOperation *current_op,
				   FlatpakTransactionOperation *root_op,
				   GHashTable                  *updated_ops,
				   GHashTable                  *related_ops)
{
	GPtrArray *related_to_ops = flatpak_transaction_operation_get_related_to_ops (root_op);

	/* Once for each operation, which also ends a loop between them */
	if (!g_hash_table_add (updated_ops, root_op))
		return;

	/* Update progress for @root_op. What @related_ops holds is about the
	 * root before this one. */
	g_hash_table_remove_all (related_ops);
	update_progress_for_op (self, progress, ops, current_op, root_op, related_ops);

	/* Update progress for ops related to @root_op, e.g. apps whose runtime is @root_op */
	for (gsize i = 0; related_to_ops != NULL && i < related_to_ops->len; i++) {
		FlatpakTransactionOperation *related_to_op = g_ptr_array_index (related_to_ops, i);
		update_progress_for_op_recurse_up (self, progress, ops, current_op, related_to_op, updated_ops, related_ops);
	}
}

static void
_transaction_progress_changed_cb (FlatpakTransactionProgress *progress,
				  gpointer user_data)
{
	ProgressData *data = user_data;
	GsApp *app = data->app;
	GsFlatpakTransaction *self = data->transaction;
	g_autoptr(GHashTable) updated_ops = NULL;
	g_autoptr(GHashTable) related_ops = NULL;
	g_autolist(FlatpakTransactionOperation) ops = NULL;

	if (flatpak_transaction_progress_get_is_estimating (progress)) {
		/* "Estimating" happens while fetching the metadata, which
		 * flatpak arbitrarily decides happens during the first 5% of
		 * each operation. At this point, no more detailed progress
		 * information is available. */
		gs_app_set_progress (app, GS_APP_PROGRESS_UNKNOWN);
		return;
	}

	/* Update the progress on this app, and then do the same for each
	 * related parent app up the hierarchy. For example, @data->operation
	 * could be for a runtime which was added to the transaction because of
	 * an app — so we need to update the progress on the app too.
	 *
	 * It’s important to note that a new @data->progress is created by
	 * libflatpak for each @data->operation, and there are multiple
	 * operations in a transaction. There is no #FlatpakTransactionProgress
	 * which represents the progress of the whole transaction.
	 *
	 * There may be arbitrary many levels of related-to ops. For example,
	 * one common situation would be to install an app which needs a new
	 * runtime, and that runtime needs a locale to be installed, which would
	 * give three levels of related-to relation:
	 *    locale → runtime → app → (null)
	 *
	 * In addition, libflatpak may decide to skip some operations (if they
	 * turn out to not be necessary). These skipped operations are not
	 * included in the list returned by flatpak_transaction_get_operations(),
	 * but they can be accessed via
	 * flatpak_transaction_operation_get_related_to_ops(), so have to be
	 * ignored manually.
	 */
	ops = flatpak_transaction_get_operations (FLATPAK_TRANSACTION (self));
	updated_ops = g_hash_table_new (NULL, NULL);
	related_ops = g_hash_table_new (NULL, NULL);
	update_progress_for_op_recurse_up (self, progress, ops, data->operation, data->operation, updated_ops, related_ops);
}

static const gchar *
_flatpak_transaction_operation_type_to_string (FlatpakTransactionOperationType ot)
{
	if (ot == FLATPAK_TRANSACTION_OPERATION_INSTALL)
		return "install";
	if (ot == FLATPAK_TRANSACTION_OPERATION_UPDATE)
		return "update";
	if (ot == FLATPAK_TRANSACTION_OPERATION_INSTALL_BUNDLE)
		return "install-bundle";
	if (ot == FLATPAK_TRANSACTION_OPERATION_UNINSTALL)
		return "uninstall";
	return NULL;
}

static void
progress_data_free_closure (gpointer  user_data,
                            GClosure *closure)
{
	progress_data_free (user_data);
}

static void
_transaction_new_operation (FlatpakTransaction *transaction,
			    FlatpakTransactionOperation *operation,
			    FlatpakTransactionProgress *progress)
{
	GsApp *app;
	g_autoptr(ProgressData) progress_data = NULL;

	/* find app */
	app = _transaction_operation_get_app (operation);
	if (app == NULL) {
		FlatpakTransactionOperationType ot;
		ot = flatpak_transaction_operation_get_operation_type (operation);
		g_warning ("failed to find app for %s during %s",
			   flatpak_transaction_operation_get_ref (operation),
			   _flatpak_transaction_operation_type_to_string (ot));
		return;
	}

	/* report progress */
	progress_data = g_new0 (ProgressData, 1);
	progress_data->transaction = GS_FLATPAK_TRANSACTION (g_object_ref (transaction));
	progress_data->app = g_object_ref (app);
	progress_data->operation = g_object_ref (operation);

	g_signal_connect_data (progress, "changed",
			       G_CALLBACK (_transaction_progress_changed_cb),
			       g_steal_pointer (&progress_data),
			       progress_data_free_closure,
			       0  /* flags */);
	/* Twice a second, and not libflatpak's ten times: each report which
	 * changes a percentage is a commit of the store */
	flatpak_transaction_progress_set_update_frequency (progress, 500);

	/* set app status */
	switch (flatpak_transaction_operation_get_operation_type (operation)) {
	case FLATPAK_TRANSACTION_OPERATION_INSTALL:
		if (gs_app_get_state (app) == GS_APP_STATE_UNKNOWN)
			gs_app_set_state (app, GS_APP_STATE_AVAILABLE);
		gs_app_set_state (app, GS_APP_STATE_INSTALLING);
		break;
	case FLATPAK_TRANSACTION_OPERATION_INSTALL_BUNDLE:
		if (gs_app_get_state (app) == GS_APP_STATE_UNKNOWN)
			gs_app_set_state (app, GS_APP_STATE_AVAILABLE_LOCAL);
		gs_app_set_state (app, GS_APP_STATE_INSTALLING);
		break;
	case FLATPAK_TRANSACTION_OPERATION_UPDATE:
		if (gs_app_get_state (app) == GS_APP_STATE_UNKNOWN ||
		    gs_app_get_state (app) == GS_APP_STATE_INSTALLED)
			gs_app_set_state (app, GS_APP_STATE_UPDATABLE_LIVE);
		gs_app_set_state (app, GS_APP_STATE_INSTALLING);
		break;
	case FLATPAK_TRANSACTION_OPERATION_UNINSTALL:
		gs_app_set_state (app, GS_APP_STATE_REMOVING);
		break;
	default:
		break;
	}
}

static gboolean
later_op_also_related (GList                       *ops,
		       FlatpakTransactionOperation *current_op,
		       FlatpakTransactionOperation *related_to_current_op)
{
	/* Here we're determining if anything in @ops which comes after
	 * @current_op is related to @related_to_current_op and not skipped
	 * (but all @ops are not skipped so no need to check explicitly)
	 */
	gboolean found_later_op = FALSE, seen_current_op = FALSE;
	for (GList *l = ops; l != NULL; l = l->next) {
		FlatpakTransactionOperation *op = l->data;
		GPtrArray *related_to_ops;
		if (current_op == op) {
			seen_current_op = TRUE;
			continue;
		}
		if (!seen_current_op)
			continue;

		related_to_ops = flatpak_transaction_operation_get_related_to_ops (op);
		for (gsize i = 0; related_to_ops != NULL && i < related_to_ops->len; i++) {
			FlatpakTransactionOperation *related_to_op = g_ptr_array_index (related_to_ops, i);
			if (related_to_op == related_to_current_op) {
				g_assert (flatpak_transaction_operation_get_is_skipped (related_to_op));
				found_later_op = TRUE;
			}
		}
	}

	return found_later_op;
}

static void
set_skipped_related_apps_to_installed (GsFlatpakTransaction        *self,
				       FlatpakTransaction          *transaction,
				       FlatpakTransactionOperation *operation)
{
	/* It's possible the thing being updated/installed, @operation, is a
	 * related ref (e.g. extension or runtime) of an app which itself doesn't
	 * need an update and therefore won't have _transaction_operation_done()
	 * called for it directly. So we have to set the main app to installed
	 * here.
	*/
	g_autolist(GObject) ops = flatpak_transaction_get_operations (transaction);
	GPtrArray *related_to_ops = flatpak_transaction_operation_get_related_to_ops (operation);

	for (gsize i = 0; related_to_ops != NULL && i < related_to_ops->len; i++) {
		FlatpakTransactionOperation *related_to_op = g_ptr_array_index (related_to_ops, i);
		if (flatpak_transaction_operation_get_is_skipped (related_to_op)) {
			const gchar *ref;
			g_autoptr(GsApp) related_to_app = NULL;

			/* Check that no later op is also related to related_to_op, in
			 * which case we want to let that operation finish before setting
			 * the main app to installed.
			 */
			if (later_op_also_related (ops, operation, related_to_op))
				continue;

			ref = flatpak_transaction_operation_get_ref (related_to_op);
			related_to_app = _ref_to_app (self, ref);
			if (related_to_app != NULL)
				gs_app_set_state (related_to_app, GS_APP_STATE_INSTALLED);
		}
	}
}

static void
_transaction_operation_done (FlatpakTransaction *transaction,
			     FlatpakTransactionOperation *operation,
			     const gchar *commit,
			     FlatpakTransactionResult details)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (transaction);

	/* invalidate */
	GsApp *app = _transaction_operation_get_app (operation);
	if (app == NULL) {
		g_warning ("failed to find app for %s",
			   flatpak_transaction_operation_get_ref (operation));
		return;
	}
	switch (flatpak_transaction_operation_get_operation_type (operation)) {
	case FLATPAK_TRANSACTION_OPERATION_INSTALL:
	case FLATPAK_TRANSACTION_OPERATION_INSTALL_BUNDLE:
		gs_app_set_state (app, GS_APP_STATE_INSTALLED);

		set_skipped_related_apps_to_installed (self, transaction, operation);
		break;
	case FLATPAK_TRANSACTION_OPERATION_UPDATE:
		gs_app_set_version (app, gs_app_get_update_version (app));
		gs_app_set_update_details_markup (app, NULL);
		gs_app_set_update_urgency (app, AS_URGENCY_KIND_UNKNOWN);
		gs_app_set_update_version (app, NULL);
		/* force getting the new runtime */
		gs_flatpak_app_set_metadata_read (app, FALSE);
                /* downloaded, but not yet installed */
		if (flatpak_transaction_get_no_deploy (transaction))
			gs_app_set_state (app, GS_APP_STATE_UPDATABLE_LIVE);
		else
			gs_app_set_state (app, GS_APP_STATE_INSTALLED);

		set_skipped_related_apps_to_installed (self, transaction, operation);
		break;
	case FLATPAK_TRANSACTION_OPERATION_UNINSTALL:
		/* we don't actually know if this app is re-installable */
		gs_flatpak_app_set_commit (app, NULL);
		gs_app_set_state (app, GS_APP_STATE_UNKNOWN);
		break;
	default:
		gs_app_set_state (app, GS_APP_STATE_UNKNOWN);
		break;
	}
}

static gboolean
_transaction_operation_error (FlatpakTransaction *transaction,
			      FlatpakTransactionOperation *operation,
			      const GError *error,
			      FlatpakTransactionErrorDetails detail)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (transaction);
	FlatpakTransactionOperationType operation_type = flatpak_transaction_operation_get_operation_type (operation);
	GsApp *app = _transaction_operation_get_app (operation);
	const gchar *ref = flatpak_transaction_operation_get_ref (operation);

	gs_app_set_state_recover (app);
	g_set_object (&self->error_operation, operation);

	if (g_error_matches (error, FLATPAK_ERROR, FLATPAK_ERROR_SKIPPED)) {
		g_debug ("skipped to %s %s: %s",
		         _flatpak_transaction_operation_type_to_string (operation_type),
		         ref,
		         error->message);
		return TRUE; /* continue */
	}

	/* If the transaction has been cancelled, bail out early rather
	 * than continuing to try operations which are all cancelled. */
	if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
		g_debug ("Transaction cancelled; stopping it");

		return FALSE;  /* stop */
	}

	if (detail & FLATPAK_TRANSACTION_ERROR_DETAILS_NON_FATAL) {
		g_warning ("failed to %s %s (non fatal): %s",
		           _flatpak_transaction_operation_type_to_string (operation_type),
		           ref,
		           error->message);
		return TRUE; /* continue */
	}

	if (self->first_operation_error == NULL) {
		g_propagate_error (&self->first_operation_error,
		                   g_error_copy (error));
		if (app != NULL)
			gs_utils_error_add_app_id (&self->first_operation_error, app);
	}

	if (!(detail & FLATPAK_TRANSACTION_ERROR_DETAILS_NON_FATAL) &&
	    self->error_mode == GS_FLATPAK_ERROR_MODE_STOP_ON_FIRST_ERROR)
		return FALSE;  /* stop */

	return TRUE; /* continue */
}

static int
_transaction_choose_remote_for_ref (FlatpakTransaction *transaction,
				    const char *for_ref,
				    const char *runtime_ref,
				    const char * const *remotes)
{
	/* The first one: libflatpak sorts @remotes by priority, and puts the
	 * remote of the app before the others of its priority */
	return 0;
}

static void
_transaction_end_of_lifed (FlatpakTransaction *transaction,
			   const gchar *ref,
			   const gchar *reason,
			   const gchar *rebase)
{
	if (rebase) {
		g_message ("%s is end-of-life, in favor of %s", ref, rebase);
	} else if (reason) {
		g_message ("%s is end-of-life, with reason: %s", ref, reason);
	}
}

static gboolean
_transaction_end_of_lifed_with_rebase (FlatpakTransaction  *transaction,
				       const gchar         *remote,
				       const gchar         *ref,
				       const gchar         *reason,
				       const gchar         *rebased_to_ref,
				       const gchar        **previous_ids)
{
	GsFlatpakTransaction *self = GS_FLATPAK_TRANSACTION (transaction);

	if (rebased_to_ref) {
		g_message ("%s is end-of-life, in favor of %s", ref, rebased_to_ref);
	} else if (reason) {
		g_message ("%s is end-of-life, with reason: %s", ref, reason);
	}

	if (rebased_to_ref && remote) {
		g_autoptr(GError) local_error = NULL;

#if FLATPAK_CHECK_VERSION(1, 15, 6)
		if (!flatpak_transaction_add_rebase_and_uninstall (transaction, remote, rebased_to_ref, ref,
								   NULL, previous_ids, &local_error)) {
#else
		if (!flatpak_transaction_add_rebase (transaction, remote, rebased_to_ref,
						     NULL, previous_ids, &local_error) ||
		    !flatpak_transaction_add_uninstall (transaction, ref, &local_error)) {
			/* NOT_INSTALLED error is expected in case the op that triggered this was install not update */
			if (g_error_matches (local_error, FLATPAK_ERROR, FLATPAK_ERROR_NOT_INSTALLED))
				g_clear_error (&local_error);
			else
#endif
			if (self->first_operation_error == NULL)
				g_propagate_prefixed_error (&self->first_operation_error,
							    g_steal_pointer (&local_error),
							    "Failed to rebase %s to %s: ",
							    ref, rebased_to_ref);

			return FALSE;
		}

		/* Note: A message about the rename will be shown in the UI
		 * thanks to code in gs_flatpak_refine_appstream() which
		 * sets gs_app_set_renamed_from().
		 */
		return TRUE;
	}

	return FALSE;
}

static gboolean
_transaction_add_new_remote (FlatpakTransaction *transaction,
			     FlatpakTransactionRemoteReason reason,
			     const char *from_id,
			     const char *remote_name,
			     const char *url)
{
	/* Additional apps. The user agreed to this remote and to the one of the
	 * runtime: gs_page_install_app() asks before it starts the install. */
	if (reason == FLATPAK_TRANSACTION_REMOTE_GENERIC_REPO) {
		g_debug ("configuring %s as new generic remote", url);
		return TRUE;
	}

	/* runtime deps always make sense */
	if (reason == FLATPAK_TRANSACTION_REMOTE_RUNTIME_DEPS) {
		g_debug ("configuring %s as new remote for deps", url);
		return TRUE;
	}

	return FALSE;
}

static void
gs_flatpak_transaction_class_init (GsFlatpakTransactionClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	FlatpakTransactionClass *transaction_class = FLATPAK_TRANSACTION_CLASS (klass);

	object_class->get_property = gs_flatpak_transaction_get_property;
	object_class->set_property = gs_flatpak_transaction_set_property;
	object_class->dispose = gs_flatpak_transaction_dispose;
	object_class->finalize = gs_flatpak_transaction_finalize;

	transaction_class->ready = _transaction_ready;
	transaction_class->add_new_remote = _transaction_add_new_remote;
	transaction_class->new_operation = _transaction_new_operation;
	transaction_class->operation_done = _transaction_operation_done;
	transaction_class->operation_error = _transaction_operation_error;
	transaction_class->choose_remote_for_ref = _transaction_choose_remote_for_ref;
	transaction_class->end_of_lifed = _transaction_end_of_lifed;
	transaction_class->end_of_lifed_with_rebase = _transaction_end_of_lifed_with_rebase;

	/**
	 * GsFlatpakTransaction:error-mode:
	 *
	 * Stop the transaction on the first fatal error. If %GS_FLATPAK_ERROR_MODE_IGNORE_ERRORS, the
	 * transaction will continue running and ignore subsequent errors. Some
	 * operations may be automatically skipped if they are related to
	 * operations which have errored.
	 *
	 * Typically this should be %GS_FLATPAK_ERROR_MODE_STOP_ON_FIRST_ERROR. It may be %GS_FLATPAK_ERROR_MODE_IGNORE_ERRORS for transactions
	 * where lots of apps are being updated, as typically updates should be
	 * mostly independent of each other, and we want as many of them to
	 * be attempted as possible.
	 *
	 * Since: 50
	 */
	props[PROP_ERROR_MODE] =
		g_param_spec_enum ("error-mode",
				      "Error Mode",
				      "Stop the transaction on the first fatal error.",
					  GS_TYPE_FLATPAK_ERROR_MODE,
				      GS_FLATPAK_ERROR_MODE_STOP_ON_FIRST_ERROR,
				      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY |
				      G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_properties (object_class, G_N_ELEMENTS (props), props);

	signals[SIGNAL_REF_TO_APP] =
		g_signal_new ("ref-to-app",
			      G_TYPE_FROM_CLASS (object_class), G_SIGNAL_RUN_LAST,
			      0, NULL, NULL, NULL, G_TYPE_OBJECT, 1, G_TYPE_STRING);
}

static void
gs_flatpak_transaction_init (GsFlatpakTransaction *self)
{
	self->refhash = g_hash_table_new_full (g_str_hash, g_str_equal,
					       g_free, (GDestroyNotify) g_object_unref);
	self->error_mode = GS_FLATPAK_ERROR_MODE_STOP_ON_FIRST_ERROR;
}

FlatpakTransaction *
gs_flatpak_transaction_new (FlatpakInstallation	*installation,
			    GsFlatpakErrorMode error_mode,
			    GCancellable *cancellable,
			    GError **error)
{
	GsFlatpakTransaction *self;
	self = g_initable_new (GS_TYPE_FLATPAK_TRANSACTION,
			       cancellable, error,
			       "installation", installation,
			       "error-mode", error_mode,
			       NULL);
	if (self == NULL)
		return NULL;
	return FLATPAK_TRANSACTION (self);
}

/**
 * gs_flatpak_transaction_get_error_operation:
 * @self: a #GsFlatpakTransaction
 * @out_app: (out) (transfer none) (optional) (nullable): return location for
 *     the #GsApp associated with the returned transaction operation, or %NULL
 *     to ignore; the returned value may be %NULL if no error operation is set,
 *     or if there’s no app associated with it
 *
 * Get the #FlatpakTransactionOperation which caused the most recent error in
 * the transaction.
 *
 * For transactions with #GsFlatpakTransaction:error-mode set to GS_FLATPAK_ERROR_MODE_STOP_ON_FIRST_ERROR , this
 * will be the operation that caused the fatal error.
 *
 * Returns: (nullable) (transfer none): the operation which caused the error, or
 *     %NULL if none
 * Since: 47
 */
FlatpakTransactionOperation *
gs_flatpak_transaction_get_error_operation (GsFlatpakTransaction  *self,
                                            GsApp                **out_app)
{
	g_return_val_if_fail (GS_IS_FLATPAK_TRANSACTION (self), NULL);

	if (out_app != NULL) {
		if (self->error_operation != NULL)
			*out_app = _transaction_operation_get_app (self->error_operation);
		else
			*out_app = NULL;
	}

	return self->error_operation;
}
