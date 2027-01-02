/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <glib/gstdio.h>
#include <libsoup/soup.h>

#include "gnome-software-private.h"
#include "gs-test.h"

/* How long the server waits between the headers of an answer and its body */
#define BODY_DELAY_MSEC 200
#define BODY_DELAY_USEC (BODY_DELAY_MSEC * G_TIME_SPAN_MILLISECOND)

/* What the server answers to a fetch of reviews, and what the provider makes
 * of it. */
typedef struct {
	const gchar *test_path;
	guint status_code;
	const gchar *content_type;
	const gchar *body;
	gint error_code;  /* a #GsOdrsProviderError, or -1 for none */
	const gchar *error_message;  /* or the start of it, if it ends with what JSON-GLib says */
	gboolean error_message_is_prefix;
} FetchCase;

static const FetchCase fetch_cases[] = {
	/* an error of ODRS, which says what was wrong */
	{ "/odrs-provider/fetch/odrs-error", SOUP_STATUS_BAD_REQUEST, "application/json",
	  "{\"success\": false, \"msg\": \"the app_id is invalid\"}",
	  GS_ODRS_PROVIDER_ERROR_PARSING_DATA, "failed to refine app: the app_id is invalid", FALSE },
	{ "/odrs-provider/fetch/odrs-error-without-message", SOUP_STATUS_BAD_REQUEST, "application/json",
	  "{\"success\": false}",
	  GS_ODRS_PROVIDER_ERROR_PARSING_DATA, "failed to refine app: unknown failure", FALSE },
	{ "/odrs-provider/fetch/odrs-error-not-an-object", SOUP_STATUS_BAD_REQUEST, "application/json",
	  "[]",
	  GS_ODRS_PROVIDER_ERROR_PARSING_DATA, "failed to refine app: no error object", FALSE },
	{ "/odrs-provider/fetch/odrs-error-empty", SOUP_STATUS_BAD_REQUEST, "application/json",
	  "",
	  GS_ODRS_PROVIDER_ERROR_PARSING_DATA, "failed to refine app: no error root", FALSE },
	/* an error which claims to be a success */
	{ "/odrs-provider/fetch/odrs-error-with-success", SOUP_STATUS_BAD_REQUEST, "application/json",
	  "{\"success\": true, \"msg\": \"fine\"}",
	  GS_ODRS_PROVIDER_ERROR_SERVER_ERROR, "failed to refine app: ODRS internal error while fetching review", FALSE },
	/* an error which says it is JSON and is not */
	{ "/odrs-provider/fetch/invalid-json", SOUP_STATUS_BAD_REQUEST, "application/json",
	  "{\"success\": fal",
	  GS_ODRS_PROVIDER_ERROR_PARSING_DATA, "failed to refine app: Error parsing ODRS data: ", TRUE },
	/* errors of something between the store and ODRS, which are pages */
	{ "/odrs-provider/fetch/not-json-client-error", SOUP_STATUS_NOT_FOUND, "text/html",
	  "<html><body>Not here</body></html>",
	  GS_ODRS_PROVIDER_ERROR_CLIENT_ERROR, "failed to refine app: Failed to fetch review from ODRS: Not Found", FALSE },
	{ "/odrs-provider/fetch/not-json-server-error", SOUP_STATUS_BAD_GATEWAY, "text/html",
	  "<html><body>Try later</body></html>",
	  GS_ODRS_PROVIDER_ERROR_SERVER_ERROR, "failed to refine app: Failed to fetch review from ODRS: Bad Gateway", FALSE },
	/* reviews */
	{ "/odrs-provider/fetch/reviews", SOUP_STATUS_OK, "application/json",
	  "[{\"app_id\": \"org.test.App\", \"rating\": 80, \"score\": 5, \"user_hash\": \"other\", "
	  "\"summary\": \"Good\", \"description\": \"It works\", \"date_created\": 1700000000}]",
	  -1, NULL, FALSE },
};

/* An HTTP server which runs in its own thread, so that it answers while the
 * thread of the test is busy. It sends the headers of an answer at once and
 * its body later, as a slow network does. */
typedef struct {
	GThread *thread;
	GMainContext *context;
	GMainLoop *loop;
	SoupServer *server;
	gchar *base_uri;

	GMutex mutex;
	GCond cond;

	const FetchCase *fetch_case;  /* (atomic) */
	guint body_delay_msec;  /* (atomic) */

	/* atomic */
	gint n_requests;
	gint n_bodies_sent;
} TestServer;

typedef struct {
	TestServer *server;
	SoupServerMessage *msg;  /* (owned) */
	const FetchCase *fetch_case;
} DelayedBody;

static gboolean
delayed_body_cb (gpointer user_data)
{
	DelayedBody *delayed = user_data;
	SoupMessageBody *response_body = soup_server_message_get_response_body (delayed->msg);

	soup_message_body_append (response_body, SOUP_MEMORY_STATIC,
				  delayed->fetch_case->body, strlen (delayed->fetch_case->body));
	soup_message_body_complete (response_body);
	soup_server_message_unpause (delayed->msg);
	g_atomic_int_inc (&delayed->server->n_bodies_sent);

	g_object_unref (delayed->msg);
	g_free (delayed);

	return G_SOURCE_REMOVE;
}

static void
server_cb (SoupServer        *soup_server,
           SoupServerMessage *msg,
           const char        *path,
           GHashTable        *query,
           gpointer           user_data)
{
	TestServer *server = user_data;
	SoupMessageHeaders *response_headers = soup_server_message_get_response_headers (msg);
	const FetchCase *fetch_case = g_atomic_pointer_get (&server->fetch_case);
	g_autoptr(GSource) source = NULL;
	DelayedBody *delayed;

	g_atomic_int_inc (&server->n_requests);

	if (g_strcmp0 (path, "/fetch") != 0 ||
	    soup_server_message_get_method (msg) != SOUP_METHOD_POST) {
		soup_server_message_set_status (msg, SOUP_STATUS_NOT_IMPLEMENTED, NULL);
		return;
	}

	/* With no body yet, the server sends the headers and waits for the
	 * message to be unpaused. */
	soup_server_message_set_status (msg, fetch_case->status_code, NULL);
	soup_message_headers_set_content_type (response_headers, fetch_case->content_type, NULL);
	soup_message_headers_set_encoding (response_headers, SOUP_ENCODING_CHUNKED);

	delayed = g_new0 (DelayedBody, 1);
	delayed->server = server;
	delayed->msg = g_object_ref (msg);
	delayed->fetch_case = fetch_case;

	source = g_timeout_source_new (g_atomic_int_get (&server->body_delay_msec));
	g_source_set_callback (source, delayed_body_cb, delayed, NULL);
	g_source_attach (source, server->context);
}

static gpointer
server_thread_cb (gpointer user_data)
{
	TestServer *server = user_data;
	g_autoptr(GMainContextPusher) pusher = g_main_context_pusher_new (server->context);
	g_autoptr(GError) local_error = NULL;
	g_autofree gchar *base_uri = NULL;
	GSList *uris;

	server->server = soup_server_new (NULL, NULL);
	soup_server_add_handler (server->server, NULL, server_cb, server, NULL);
	soup_server_listen_local (server->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &local_error);
	g_assert_no_error (local_error);

	/* the provider adds the path to the address of the server */
	uris = soup_server_get_uris (server->server);
	base_uri = g_uri_to_string (uris->data);
	if (g_str_has_suffix (base_uri, "/"))
		base_uri[strlen (base_uri) - 1] = '\0';
	g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);

	g_mutex_lock (&server->mutex);
	server->base_uri = g_steal_pointer (&base_uri);
	g_cond_signal (&server->cond);
	g_mutex_unlock (&server->mutex);

	g_main_loop_run (server->loop);

	g_clear_object (&server->server);

	return NULL;
}

static TestServer *
test_server_new (const FetchCase *fetch_case,
                 guint            body_delay_msec)
{
	TestServer *server = g_new0 (TestServer, 1);

	server->fetch_case = fetch_case;
	server->body_delay_msec = body_delay_msec;

	g_mutex_init (&server->mutex);
	g_cond_init (&server->cond);
	server->context = g_main_context_new ();
	server->loop = g_main_loop_new (server->context, FALSE);
	server->thread = g_thread_new ("test-server", server_thread_cb, server);

	g_mutex_lock (&server->mutex);
	while (server->base_uri == NULL)
		g_cond_wait (&server->cond, &server->mutex);
	g_mutex_unlock (&server->mutex);

	return server;
}

static gboolean
quit_loop_cb (gpointer user_data)
{
	g_main_loop_quit (user_data);
	return G_SOURCE_REMOVE;
}

static void
test_server_free (TestServer *server)
{
	g_main_context_invoke (server->context, quit_loop_cb, server->loop);
	g_thread_join (server->thread);

	g_main_loop_unref (server->loop);
	g_main_context_unref (server->context);
	g_free (server->base_uri);
	g_cond_clear (&server->cond);
	g_mutex_clear (&server->mutex);
	g_free (server);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (TestServer, test_server_free)

/* Measures the longest time the main loop went without running. */
typedef struct {
	GSource *source;  /* (owned) */
	gint64 last_run_usec;
	gint64 longest_stall_usec;
} Watchdog;

static gboolean
watchdog_cb (gpointer user_data)
{
	Watchdog *watchdog = user_data;
	gint64 now_usec = g_get_monotonic_time ();

	watchdog->longest_stall_usec = MAX (watchdog->longest_stall_usec, now_usec - watchdog->last_run_usec);
	watchdog->last_run_usec = now_usec;

	return G_SOURCE_CONTINUE;
}

static void
watchdog_start (Watchdog *watchdog)
{
	watchdog->source = g_timeout_source_new (5);
	g_source_set_priority (watchdog->source, G_PRIORITY_HIGH);
	g_source_set_callback (watchdog->source, watchdog_cb, watchdog, NULL);
	g_source_attach (watchdog->source, NULL);
	watchdog->longest_stall_usec = 0;
	watchdog->last_run_usec = g_get_monotonic_time ();
}

static gint64
watchdog_stop (Watchdog *watchdog)
{
	watchdog_cb (watchdog);
	g_source_destroy (watchdog->source);
	g_clear_pointer (&watchdog->source, g_source_unref);

	return watchdog->longest_stall_usec;
}

static void
async_result_cb (GObject      *source_object,
                 GAsyncResult *result,
                 gpointer      user_data)
{
	GAsyncResult **result_out = user_data;

	*result_out = g_object_ref (result);
}

static gboolean
timeout_cb (gpointer user_data)
{
	gboolean *timed_out = user_data;

	*timed_out = TRUE;

	return G_SOURCE_REMOVE;
}

static GsOdrsProvider *
test_server_new_provider (TestServer  *server,
                          SoupSession *soup_session)
{
	/* no cache, so that each test asks the server */
	return gs_odrs_provider_new (server->base_uri, "user-hash", "Test", 0, 20, soup_session);
}

static GsAppList *
new_app_list (GsApp **app_out)
{
	g_autoptr(GsApp) app = gs_app_new ("org.test.App");
	GsAppList *list = gs_app_list_new ();

	gs_app_set_kind (app, AS_COMPONENT_KIND_DESKTOP_APP);
	gs_app_list_add (list, app);
	if (app_out != NULL)
		*app_out = g_steal_pointer (&app);

	return list;
}

/* The answer to a fetch of reviews gives the same result however slowly its
 * body comes, and the main loop keeps running while it does: the headers
 * reach the store first, and what reads the body may not wait for it on the
 * main thread. */
static void
test_odrs_provider_fetch (gconstpointer user_data)
{
	const FetchCase *fetch_case = user_data;
	g_autoptr(TestServer) server = test_server_new (fetch_case, BODY_DELAY_MSEC);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = test_server_new_provider (server, soup_session);
	g_autoptr(GsApp) app = NULL;
	g_autoptr(GsAppList) list = new_app_list (&app);
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;
	Watchdog watchdog = { NULL, };
	gint64 longest_stall_usec;
	gboolean ret;

	watchdog_start (&watchdog);
	gs_odrs_provider_refine_async (provider, list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_REVIEWS,
				       NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	longest_stall_usec = watchdog_stop (&watchdog);

	ret = gs_odrs_provider_refine_finish (provider, result, &local_error);

	g_test_message ("HTTP %u %s: %s; the main loop did not run for %" G_GINT64_FORMAT " ms at most",
			fetch_case->status_code, fetch_case->content_type,
			(local_error != NULL) ? local_error->message : "no error",
			longest_stall_usec / G_TIME_SPAN_MILLISECOND);

	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	g_assert_cmpint (g_atomic_int_get (&server->n_bodies_sent), ==, 1);

	if (fetch_case->error_code < 0) {
		g_assert_no_error (local_error);
		g_assert_true (ret);
		g_assert_cmpuint (gs_app_get_reviews (app)->len, ==, 1);
	} else {
		g_assert_error (local_error, GS_ODRS_PROVIDER_ERROR, fetch_case->error_code);
		g_assert_false (ret);
		if (fetch_case->error_message_is_prefix) {
			g_assert_true (g_str_has_prefix (local_error->message, fetch_case->error_message));
			g_assert_cmpuint (strlen (local_error->message), >, strlen (fetch_case->error_message));
		} else {
			g_assert_cmpstr (local_error->message, ==, fetch_case->error_message);
		}
		g_assert_cmpuint (gs_app_get_reviews (app)->len, ==, 0);
	}

	g_assert_cmpint (longest_stall_usec, <, BODY_DELAY_USEC / 2);
}

/* A fetch which is cancelled while the body of an error is awaited ends
 * without it. */
static void
test_odrs_provider_fetch_cancel (void)
{
	const guint body_delay_msec = 2000;
	g_autoptr(TestServer) server = test_server_new (&fetch_cases[0], body_delay_msec);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = test_server_new_provider (server, soup_session);
	g_autoptr(GsAppList) list = new_app_list (NULL);
	g_autoptr(GCancellable) cancellable = g_cancellable_new ();
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;
	gboolean timed_out = FALSE;
	gint64 start_usec, duration_usec;
	gboolean ret;

	start_usec = g_get_monotonic_time ();
	gs_odrs_provider_refine_async (provider, list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_REVIEWS,
				       cancellable, async_result_cb, &result);

	/* long enough for the headers to reach the provider */
	g_timeout_add (200, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	g_assert_null (result);

	g_cancellable_cancel (cancellable);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	duration_usec = g_get_monotonic_time () - start_usec;

	ret = gs_odrs_provider_refine_finish (provider, result, &local_error);
	g_assert_error (local_error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
	g_assert_false (ret);

	g_test_message ("Cancelled after %" G_GINT64_FORMAT " ms", duration_usec / G_TIME_SPAN_MILLISECOND);
	g_assert_cmpint (g_atomic_int_get (&server->n_bodies_sent), ==, 0);
	g_assert_cmpint (duration_usec, <, body_delay_msec * G_TIME_SPAN_MILLISECOND);
}

int
main (int argc, char **argv)
{
	g_autofree gchar *cache_dir = NULL;
	g_autoptr(GError) local_error = NULL;
	int retval;

	gs_test_init (&argc, &argv);

	cache_dir = g_dir_make_tmp ("gs-odrs-provider-XXXXXX", &local_error);
	g_assert_no_error (local_error);
	g_setenv ("GS_TEST_CACHEDIR", cache_dir, TRUE);

	for (gsize i = 0; i < G_N_ELEMENTS (fetch_cases); i++)
		g_test_add_data_func (fetch_cases[i].test_path, &fetch_cases[i], test_odrs_provider_fetch);
	g_test_add_func ("/odrs-provider/fetch/cancel", test_odrs_provider_fetch_cancel);

	retval = g_test_run ();

	gs_utils_rmtree (cache_dir, NULL);

	return retval;
}
