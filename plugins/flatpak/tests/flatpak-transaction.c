/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * The progress which a Flatpak transaction gives to its apps.
 *
 * libflatpak has no way to make an operation, to relate it to another or to
 * say how much of it was downloaded, and the repositories of the other
 * Flatpak test are installed before libflatpak gives the first size. So this
 * test includes the code of the transaction and answers for libflatpak what
 * that code asks about an operation, its progress and its transaction. The
 * objects are of libflatpak's types, and empty.
 */

#include "config.h"

#include <flatpak.h>

#include "gnome-software-private.h"

#include "gs-test.h"

typedef struct {
	const gchar	*ref;
	guint64		 download_size;
	gboolean	 is_skipped;
	GPtrArray	*related_to_ops;  /* (element-type FlatpakTransactionOperation) (nullable), not owned */
} TestOp;

/* What libflatpak would answer about the transaction and its progress */
static GList *test_ops = NULL;  /* (element-type FlatpakTransactionOperation) */
static guint64 test_bytes_transferred = 0;
static gboolean test_is_estimating = FALSE;

static void
test_op_free (TestOp *test_op)
{
	g_clear_pointer (&test_op->related_to_ops, g_ptr_array_unref);
	g_free (test_op);
}

static TestOp *
test_op_get (FlatpakTransactionOperation *op)
{
	return g_object_get_data (G_OBJECT (op), "TestOp");
}

static GPtrArray *
test_op_get_related_to_ops (FlatpakTransactionOperation *op)
{
	return test_op_get (op)->related_to_ops;
}

static guint64
test_op_get_download_size (FlatpakTransactionOperation *op)
{
	return test_op_get (op)->download_size;
}

static gboolean
test_op_get_is_skipped (FlatpakTransactionOperation *op)
{
	return test_op_get (op)->is_skipped;
}

static const gchar *
test_op_get_ref (FlatpakTransactionOperation *op)
{
	return test_op_get (op)->ref;
}

static guint64
test_progress_get_bytes_transferred (FlatpakTransactionProgress *progress)
{
	return test_bytes_transferred;
}

static gboolean
test_progress_get_is_estimating (FlatpakTransactionProgress *progress)
{
	return test_is_estimating;
}

static GList *
test_transaction_get_operations (FlatpakTransaction *transaction)
{
	GList *ops = NULL;

	for (GList *l = test_ops; l != NULL; l = l->next)
		ops = g_list_prepend (ops, g_object_ref (l->data));

	return g_list_reverse (ops);
}

#define flatpak_transaction_operation_get_related_to_ops test_op_get_related_to_ops
#define flatpak_transaction_operation_get_download_size test_op_get_download_size
#define flatpak_transaction_operation_get_is_skipped test_op_get_is_skipped
#define flatpak_transaction_operation_get_ref test_op_get_ref
#define flatpak_transaction_progress_get_bytes_transferred test_progress_get_bytes_transferred
#define flatpak_transaction_progress_get_is_estimating test_progress_get_is_estimating
#define flatpak_transaction_get_operations test_transaction_get_operations

#include "../gs-flatpak-transaction.c"

/* An operation of @download_size bytes and its app, which the transaction
 * skips if @is_skipped. Its app is then the one libflatpak did not see,
 * so it is not installing. */
static FlatpakTransactionOperation *
test_op_new (const gchar *ref,
	     guint64      download_size,
	     gboolean     is_skipped)
{
	FlatpakTransactionOperation *op = g_object_new (FLATPAK_TYPE_TRANSACTION_OPERATION, NULL);
	TestOp *test_op = g_new0 (TestOp, 1);
	g_autoptr(GsApp) app = gs_app_new (ref);

	test_op->ref = ref;
	test_op->download_size = download_size;
	test_op->is_skipped = is_skipped;
	g_object_set_data_full (G_OBJECT (op), "TestOp", test_op, (GDestroyNotify) test_op_free);

	if (is_skipped)
		gs_app_set_state (app, GS_APP_STATE_INSTALLED);
	_transaction_operation_set_app (op, app);

	return op;
}

/* Says that @op is in the transaction because of @related_to_op */
static void
test_op_relate (FlatpakTransactionOperation *op,
		FlatpakTransactionOperation *related_to_op)
{
	TestOp *test_op = test_op_get (op);

	if (test_op->related_to_ops == NULL)
		test_op->related_to_ops = g_ptr_array_new ();
	g_ptr_array_add (test_op->related_to_ops, related_to_op);
}

static guint
test_op_get_progress (FlatpakTransactionOperation *op)
{
	return gs_app_get_progress (_transaction_operation_get_app (op));
}

/* The app of an operation which the transaction skips */
static GsApp *
test_ref_to_app_cb (GsFlatpakTransaction *transaction,
		    const gchar          *ref,
		    gpointer              user_data)
{
	FlatpakTransactionOperation *skipped_op = user_data;

	g_assert_cmpstr (ref, ==, test_op_get_ref (skipped_op));

	return g_object_ref (_transaction_operation_get_app (skipped_op));
}

/* What libflatpak does when @op, which the transaction is running, has
 * downloaded @bytes_transferred bytes */
static void
test_report (GsFlatpakTransaction        *transaction,
	     FlatpakTransactionOperation *op,
	     guint64                      bytes_transferred)
{
	g_autoptr(FlatpakTransactionProgress) progress = g_object_new (FLATPAK_TYPE_TRANSACTION_PROGRESS, NULL);
	ProgressData data = { transaction, op, _transaction_operation_get_app (op) };

	test_bytes_transferred = bytes_transferred;
	_transaction_progress_changed_cb (progress, &data);
}

/* An app installed with a new runtime, which has a locale, as libflatpak
 * orders them. The app is nine tenths runtime: its progress has to move
 * while the runtime and the locale are downloaded. */
static void
gs_flatpak_transaction_progress_runtime_func (void)
{
	g_autoptr(GsFlatpakTransaction) transaction = g_object_new (GS_TYPE_FLATPAK_TRANSACTION, NULL);
	g_autoptr(FlatpakTransactionOperation) locale = test_op_new ("runtime/org.test.Runtime.Locale/x86_64/master", 50, FALSE);
	g_autoptr(FlatpakTransactionOperation) runtime = test_op_new ("runtime/org.test.Runtime/x86_64/master", 400, FALSE);
	g_autoptr(FlatpakTransactionOperation) app = test_op_new ("app/org.test.Chiron/x86_64/master", 50, FALSE);

	test_op_relate (locale, runtime);
	test_op_relate (runtime, app);
	test_ops = g_list_append (NULL, locale);
	test_ops = g_list_append (test_ops, runtime);
	test_ops = g_list_append (test_ops, app);

	/* libflatpak knows no size yet: only the operation's own app is
	 * told, and the others keep what they had */
	test_is_estimating = TRUE;
	gs_app_set_progress (_transaction_operation_get_app (locale), 0);
	test_report (transaction, locale, 0);
	g_assert_cmpuint (test_op_get_progress (locale), ==, GS_APP_PROGRESS_UNKNOWN);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, GS_APP_PROGRESS_UNKNOWN);
	g_assert_cmpuint (test_op_get_progress (app), ==, GS_APP_PROGRESS_UNKNOWN);
	test_is_estimating = FALSE;

	test_report (transaction, locale, 25);
	g_assert_cmpuint (test_op_get_progress (locale), ==, 50);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, 5);
	g_assert_cmpuint (test_op_get_progress (app), ==, 5);

	test_report (transaction, runtime, 100);
	g_assert_cmpuint (test_op_get_progress (locale), ==, 50);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, 33);
	g_assert_cmpuint (test_op_get_progress (app), ==, 30);

	test_report (transaction, runtime, 400);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, 99);
	g_assert_cmpuint (test_op_get_progress (app), ==, 90);

	test_report (transaction, app, 25);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, 99);
	g_assert_cmpuint (test_op_get_progress (app), ==, 95);

	g_clear_pointer (&test_ops, g_list_free);
}

/* Two apps updated with the runtime of each: what one downloads is not
 * progress of the other, and a runtime moves both of the apps which use it */
static void
gs_flatpak_transaction_progress_unrelated_func (void)
{
	g_autoptr(GsFlatpakTransaction) transaction = g_object_new (GS_TYPE_FLATPAK_TRANSACTION, NULL);
	g_autoptr(FlatpakTransactionOperation) runtime = test_op_new ("runtime/org.test.Runtime/x86_64/master", 300, FALSE);
	g_autoptr(FlatpakTransactionOperation) app1 = test_op_new ("app/org.test.Chiron/x86_64/master", 100, FALSE);
	g_autoptr(FlatpakTransactionOperation) app2 = test_op_new ("app/org.test.Zeus/x86_64/master", 300, FALSE);
	g_autoptr(FlatpakTransactionOperation) other_runtime = test_op_new ("runtime/org.test.Other/x86_64/master", 100, FALSE);
	g_autoptr(FlatpakTransactionOperation) other_app = test_op_new ("app/org.test.Hera/x86_64/master", 100, FALSE);

	test_op_relate (runtime, app1);
	test_op_relate (runtime, app2);
	test_op_relate (other_runtime, other_app);
	test_ops = g_list_append (NULL, runtime);
	test_ops = g_list_append (test_ops, app1);
	test_ops = g_list_append (test_ops, app2);
	test_ops = g_list_append (test_ops, other_runtime);
	test_ops = g_list_append (test_ops, other_app);

	test_report (transaction, runtime, 150);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, 50);
	g_assert_cmpuint (test_op_get_progress (app1), ==, 37);
	g_assert_cmpuint (test_op_get_progress (app2), ==, 25);
	g_assert_cmpuint (test_op_get_progress (other_runtime), ==, GS_APP_PROGRESS_UNKNOWN);
	g_assert_cmpuint (test_op_get_progress (other_app), ==, GS_APP_PROGRESS_UNKNOWN);

	test_report (transaction, other_runtime, 50);
	g_assert_cmpuint (test_op_get_progress (other_runtime), ==, 50);
	g_assert_cmpuint (test_op_get_progress (other_app), ==, 25);
	g_assert_cmpuint (test_op_get_progress (app1), ==, 37);
	g_assert_cmpuint (test_op_get_progress (app2), ==, 25);

	g_clear_pointer (&test_ops, g_list_free);
}

/* A locale of a runtime which is up to date: libflatpak skips the runtime
 * and leaves it out of the transaction's operations, and it is still what
 * relates the locale to the app */
static void
gs_flatpak_transaction_progress_skipped_func (void)
{
	g_autoptr(GsFlatpakTransaction) transaction = g_object_new (GS_TYPE_FLATPAK_TRANSACTION, NULL);
	g_autoptr(FlatpakTransactionOperation) locale = test_op_new ("runtime/org.test.Runtime.Locale/x86_64/master", 50, FALSE);
	g_autoptr(FlatpakTransactionOperation) runtime = test_op_new ("runtime/org.test.Runtime/x86_64/master", 400, TRUE);
	g_autoptr(FlatpakTransactionOperation) app = test_op_new ("app/org.test.Chiron/x86_64/master", 50, FALSE);

	g_signal_connect (transaction, "ref-to-app", G_CALLBACK (test_ref_to_app_cb), runtime);

	test_op_relate (locale, runtime);
	test_op_relate (runtime, app);
	test_ops = g_list_append (NULL, locale);
	test_ops = g_list_append (test_ops, app);

	test_report (transaction, locale, 25);
	g_assert_cmpuint (test_op_get_progress (locale), ==, 50);
	g_assert_cmpuint (test_op_get_progress (runtime), ==, GS_APP_PROGRESS_UNKNOWN);
	g_assert_cmpuint (test_op_get_progress (app), ==, 25);

	test_report (transaction, app, 25);
	g_assert_cmpuint (test_op_get_progress (app), ==, 75);

	g_clear_pointer (&test_ops, g_list_free);
}

/* A runtime and an extension of it which has extra data: libflatpak relates
 * each to the other. The reports have to end, the two count for the app
 * which brought the runtime, in whichever order they are listed, and they do
 * not count for another app. */
static void
gs_flatpak_transaction_progress_loop_func (void)
{
	for (guint i = 0; i < 2; i++) {
		g_autoptr(GsFlatpakTransaction) transaction = g_object_new (GS_TYPE_FLATPAK_TRANSACTION, NULL);
		g_autoptr(FlatpakTransactionOperation) runtime = test_op_new ("runtime/org.test.Runtime/x86_64/master", 300, FALSE);
		g_autoptr(FlatpakTransactionOperation) extension = test_op_new ("runtime/org.test.Runtime.Codecs/x86_64/master", 100, FALSE);
		g_autoptr(FlatpakTransactionOperation) app = test_op_new ("app/org.test.Chiron/x86_64/master", 100, FALSE);
		g_autoptr(FlatpakTransactionOperation) other_app = test_op_new ("app/org.test.Hera/x86_64/master", 500, FALSE);
		FlatpakTransactionOperation *first = (i == 0) ? runtime : extension;
		FlatpakTransactionOperation *second = (i == 0) ? extension : runtime;

		g_test_message ("%s first", test_op_get_ref (first));

		/* the extension before the app, so that the search from the
		 * runtime meets the loop before it finds the app */
		test_op_relate (extension, runtime);
		test_op_relate (runtime, extension);
		test_op_relate (runtime, app);
		test_ops = g_list_append (NULL, first);
		test_ops = g_list_append (test_ops, second);
		test_ops = g_list_append (test_ops, app);
		test_ops = g_list_append (test_ops, other_app);

		test_report (transaction, first, 50);
		g_assert_cmpuint (test_op_get_progress (runtime), ==, 12);
		g_assert_cmpuint (test_op_get_progress (extension), ==, 12);
		g_assert_cmpuint (test_op_get_progress (app), ==, 10);
		g_assert_cmpuint (test_op_get_progress (other_app), ==, GS_APP_PROGRESS_UNKNOWN);

		test_report (transaction, app, 50);
		g_assert_cmpuint (test_op_get_progress (app), ==, 90);

		test_report (transaction, other_app, 250);
		g_assert_cmpuint (test_op_get_progress (other_app), ==, 50);
		g_assert_cmpuint (test_op_get_progress (app), ==, 90);

		g_clear_pointer (&test_ops, g_list_free);
	}
}

/* Operations related at random, loops included: the answers for every pair
 * are the ones found without following the operations one from another */
static void
gs_flatpak_transaction_related_random_func (void)
{
	enum { N_MAX = 8 };

	for (guint graph = 0; graph < 2000; graph++) {
		g_autoptr(GPtrArray) ops = g_ptr_array_new_with_free_func (g_object_unref);
		g_autoptr(GHashTable) related_ops = g_hash_table_new (NULL, NULL);
		g_autoptr(GString) description = g_string_new (NULL);
		gboolean leads_to[N_MAX][N_MAX] = { { FALSE, }, };
		guint n_ops = g_test_rand_int_range (2, N_MAX + 1);
		guint n_relations = g_test_rand_int_range (0, 2 * n_ops + 1);

		for (guint i = 0; i < n_ops; i++) {
			g_ptr_array_add (ops, test_op_new ("runtime/org.test.Random/x86_64/master", 1, FALSE));
			leads_to[i][i] = TRUE;
		}
		for (guint i = 0; i < n_relations; i++) {
			guint from = g_test_rand_int_range (0, n_ops);
			guint to = g_test_rand_int_range (0, n_ops);

			test_op_relate (g_ptr_array_index (ops, from), g_ptr_array_index (ops, to));
			leads_to[from][to] = TRUE;
			g_string_append_printf (description, " %u→%u", from, to);
		}
		for (guint via = 0; via < n_ops; via++)
			for (guint from = 0; from < n_ops; from++)
				for (guint to = 0; to < n_ops; to++)
					leads_to[from][to] |= leads_to[from][via] && leads_to[via][to];

		/* as the progress does: every operation for one root, then
		 * the same for the next root with nothing kept */
		for (guint root = 0; root < n_ops; root++) {
			g_hash_table_remove_all (related_ops);
			for (guint from = 0; from < n_ops; from++) {
				gboolean is_related = op_is_related_to_op (g_ptr_array_index (ops, from),
									   g_ptr_array_index (ops, root),
									   related_ops);
				if (is_related != leads_to[from][root])
					g_error ("%u operations related as%s: %u is %s to %u",
						 n_ops, description->str, from,
						 is_related ? "related" : "not related", root);
			}
		}
	}
}

int
main (int argc, char **argv)
{
	gs_test_init (&argc, &argv);

	g_test_add_func ("/gnome-software/plugins/flatpak-transaction/progress/runtime",
			 gs_flatpak_transaction_progress_runtime_func);
	g_test_add_func ("/gnome-software/plugins/flatpak-transaction/progress/unrelated",
			 gs_flatpak_transaction_progress_unrelated_func);
	g_test_add_func ("/gnome-software/plugins/flatpak-transaction/progress/skipped",
			 gs_flatpak_transaction_progress_skipped_func);
	g_test_add_func ("/gnome-software/plugins/flatpak-transaction/progress/loop",
			 gs_flatpak_transaction_progress_loop_func);
	g_test_add_func ("/gnome-software/plugins/flatpak-transaction/related/random",
			 gs_flatpak_transaction_related_random_func);

	return g_test_run ();
}
