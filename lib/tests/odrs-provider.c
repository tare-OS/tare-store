/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 * vi:set noexpandtab tabstop=8 shiftwidth=8:
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <dlfcn.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#include "gnome-software-private.h"
#include "gs-test.h"

/* How long the server waits between the headers of an answer and its body */
#define BODY_DELAY_MSEC 200
#define BODY_DELAY_USEC (BODY_DELAY_MSEC * G_TIME_SPAN_MILLISECOND)

/* The calls of the provider which block until the disk answers. The program
 * is searched for a function before the libraries are, so the provider calls
 * these, which count the calls made on the main thread. */
static GThread *main_thread = NULL;
static gint n_disk_calls = 0;  /* atomic */
static gint n_disk_calls_on_main_thread = 0;  /* atomic */

static void
count_disk_call (const gchar *function)
{
	g_atomic_int_inc (&n_disk_calls);
	if (g_thread_self () == main_thread) {
		g_atomic_int_inc (&n_disk_calls_on_main_thread);
		g_test_message ("%s() was called on the main thread", function);
	}
}

#define CALL_NEXT(function, ...) \
	G_STMT_START { \
		static gsize next = 0; \
		count_disk_call (#function); \
		if (g_once_init_enter (&next)) \
			g_once_init_leave (&next, (gsize) dlsym (RTLD_NEXT, #function)); \
		return ((__typeof__ (&function)) next) (__VA_ARGS__); \
	} G_STMT_END

gboolean
g_file_make_directory_with_parents (GFile         *file,
                                    GCancellable  *cancellable,
                                    GError       **error)
{
	CALL_NEXT (g_file_make_directory_with_parents, file, cancellable, error);
}

GFileInfo *
g_file_query_info (GFile                *file,
                   const char           *attributes,
                   GFileQueryInfoFlags   flags,
                   GCancellable         *cancellable,
                   GError              **error)
{
	CALL_NEXT (g_file_query_info, file, attributes, flags, cancellable, error);
}

gboolean
g_file_query_exists (GFile        *file,
                     GCancellable *cancellable)
{
	CALL_NEXT (g_file_query_exists, file, cancellable);
}

gboolean
g_file_delete (GFile         *file,
               GCancellable  *cancellable,
               GError       **error)
{
	CALL_NEXT (g_file_delete, file, cancellable, error);
}

gboolean
json_parser_load_from_mapped_file (JsonParser  *parser,
                                   const char  *filename,
                                   GError     **error)
{
	CALL_NEXT (json_parser_load_from_mapped_file, parser, filename, error);
}

gboolean
json_generator_to_file (JsonGenerator  *generator,
                        const char     *filename,
                        GError        **error)
{
	CALL_NEXT (json_generator_to_file, generator, filename, error);
}

static void
reset_disk_calls (void)
{
	g_atomic_int_set (&n_disk_calls, 0);
	g_atomic_int_set (&n_disk_calls_on_main_thread, 0);
}

/* The disk was used, and never on the main thread */
static void
assert_disk_calls_in_threads (void)
{
	g_assert_cmpint (g_atomic_int_get (&n_disk_calls), >, 0);
	g_assert_cmpint (g_atomic_int_get (&n_disk_calls_on_main_thread), ==, 0);
}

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

static const FetchCase *reviews_case = &fetch_cases[G_N_ELEMENTS (fetch_cases) - 1];

/* What the server answers to a request for the ratings, and to a vote or a
 * new review */
#define RATINGS_BODY "{\"org.test.App\": {\"star0\": 0, \"star1\": 1, \"star2\": 2, \"star3\": 3, \"star4\": 4, \"star5\": 5}}"
#define SUCCESS_BODY "{\"success\": true}"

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

	if (g_strcmp0 (path, "/ratings") == 0) {
		soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
		soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_STATIC,
						  RATINGS_BODY, strlen (RATINGS_BODY));
		return;
	}
	if (g_strcmp0 (path, "/upvote") == 0 || g_strcmp0 (path, "/submit") == 0) {
		soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
		soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_STATIC,
						  SUCCESS_BODY, strlen (SUCCESS_BODY));
		return;
	}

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

static GsOdrsProvider *
new_caching_provider (TestServer  *server,
                      SoupSession *soup_session)
{
	return gs_odrs_provider_new (server->base_uri, "user-hash", "Test", 3600, 20, soup_session);
}

static gchar *
get_cache_filename (const gchar *basename)
{
	return g_build_filename (g_getenv ("GS_TEST_CACHEDIR"), "odrs", basename, NULL);
}

static void
refine (GsOdrsProvider            *provider,
        GsAppList                 *list,
        GsOdrsProviderRefineFlags  flags)
{
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;

	gs_odrs_provider_refine_async (provider, list, flags, NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	gs_odrs_provider_refine_finish (provider, result, &local_error);
	g_assert_no_error (local_error);
}

/* The reviews of an app are saved, and read again without the server while
 * they are recent, without using the disk on the main thread. */
static void
test_odrs_provider_cache_reviews (void)
{
	g_autoptr(TestServer) server = test_server_new (reviews_case, 0);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = new_caching_provider (server, soup_session);
	g_autofree gchar *cache_filename = get_cache_filename ("org.test.App.json");
	g_autoptr(GsApp) fetched_app = NULL;
	g_autoptr(GsApp) cached_app = NULL;
	g_autoptr(GsAppList) fetched_list = new_app_list (&fetched_app);
	g_autoptr(GsAppList) cached_list = new_app_list (&cached_app);

	g_unlink (cache_filename);

	reset_disk_calls ();
	refine (provider, fetched_list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_REVIEWS);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	g_assert_cmpuint (gs_app_get_reviews (fetched_app)->len, ==, 1);
	g_assert_true (g_file_test (cache_filename, G_FILE_TEST_EXISTS));
	assert_disk_calls_in_threads ();

	reset_disk_calls ();
	refine (provider, cached_list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_REVIEWS);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	g_assert_cmpuint (gs_app_get_reviews (cached_app)->len, ==, 1);
	assert_disk_calls_in_threads ();
}

/* Two refines of an app which read its cached reviews at the same time add
 * them once. */
static void
test_odrs_provider_cache_reviews_twice (void)
{
	g_autoptr(TestServer) server = test_server_new (reviews_case, 0);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = new_caching_provider (server, soup_session);
	g_autofree gchar *cache_filename = get_cache_filename ("org.test.App.json");
	g_autoptr(GsApp) app = NULL;
	g_autoptr(GsAppList) list = new_app_list (&app);
	GAsyncResult *results[2] = { NULL, NULL };
	g_autoptr(GError) local_error = NULL;

	g_file_set_contents (cache_filename, reviews_case->body, -1, &local_error);
	g_assert_no_error (local_error);

	for (gsize i = 0; i < G_N_ELEMENTS (results); i++)
		gs_odrs_provider_refine_async (provider, list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_REVIEWS,
					       NULL, async_result_cb, &results[i]);
	while (results[0] == NULL || results[1] == NULL)
		g_main_context_iteration (NULL, TRUE);
	for (gsize i = 0; i < G_N_ELEMENTS (results); i++) {
		gs_odrs_provider_refine_finish (provider, results[i], &local_error);
		g_assert_no_error (local_error);
		g_clear_object (&results[i]);
	}

	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 0);
	g_assert_cmpuint (gs_app_get_reviews (app)->len, ==, 1);
}

/* A cached file which is not JSON is an error, and the server is not asked. */
static void
test_odrs_provider_cache_invalid (void)
{
	g_autoptr(TestServer) server = test_server_new (reviews_case, 0);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = new_caching_provider (server, soup_session);
	g_autofree gchar *cache_filename = get_cache_filename ("org.test.App.json");
	g_autoptr(GsAppList) list = new_app_list (NULL);
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;

	g_file_set_contents (cache_filename, "[{", -1, &local_error);
	g_assert_no_error (local_error);

	gs_odrs_provider_refine_async (provider, list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_REVIEWS,
				       NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	g_assert_false (gs_odrs_provider_refine_finish (provider, result, &local_error));
	g_assert_error (local_error, GS_ODRS_PROVIDER_ERROR, GS_ODRS_PROVIDER_ERROR_PARSING_DATA);
	g_assert_true (g_str_has_prefix (local_error->message, "failed to refine app: Error parsing ODRS data: "));
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 0);

	g_unlink (cache_filename);
}

static void
refresh_ratings (GsOdrsProvider *provider,
                 guint64         cache_age_secs)
{
	g_autoptr(GAsyncResult) result = NULL;
	g_autoptr(GError) local_error = NULL;

	gs_odrs_provider_refresh_ratings_async (provider, cache_age_secs, NULL, NULL, NULL, async_result_cb, &result);
	while (result == NULL)
		g_main_context_iteration (NULL, TRUE);
	gs_odrs_provider_refresh_ratings_finish (provider, result, &local_error);
	g_assert_no_error (local_error);
}

/* The ratings are downloaded, not downloaded again while they are recent, and
 * loaded from the cache by a provider which has none yet, without using the
 * disk on the main thread. */
static void
test_odrs_provider_ratings (void)
{
	g_autoptr(TestServer) server = test_server_new (reviews_case, 0);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = new_caching_provider (server, soup_session);
	g_autoptr(GsOdrsProvider) new_provider = new_caching_provider (server, soup_session);
	g_autoptr(GsApp) app = NULL;
	g_autoptr(GsAppList) list = new_app_list (&app);
	const guint32 *ratings;
	gsize n_ratings = 0;

	reset_disk_calls ();
	refresh_ratings (provider, 0);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	assert_disk_calls_in_threads ();

	reset_disk_calls ();
	refresh_ratings (provider, 3600);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	assert_disk_calls_in_threads ();

	reset_disk_calls ();
	refine (new_provider, list, GS_ODRS_PROVIDER_REFINE_FLAGS_GET_RATINGS);
	g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, 1);
	ratings = gs_app_get_review_ratings (app, &n_ratings);
	g_assert_cmpuint (n_ratings, ==, 6);
	g_assert_cmpuint (ratings[5], ==, 5);
	assert_disk_calls_in_threads ();
}

/* A vote and a new review remove the cached reviews of the app, without using
 * the disk on the main thread. */
static void
test_odrs_provider_invalidate_cache (void)
{
	g_autoptr(TestServer) server = test_server_new (reviews_case, 0);
	g_autoptr(SoupSession) soup_session = soup_session_new ();
	g_autoptr(GsOdrsProvider) provider = new_caching_provider (server, soup_session);
	g_autofree gchar *cache_filename = get_cache_filename ("org.test.App.json");
	g_autoptr(GsApp) app = gs_app_new ("org.test.App");

	for (guint i = 0; i < 2; i++) {
		gboolean is_vote = (i == 0);
		g_autoptr(AsReview) review = as_review_new ();
		g_autoptr(GAsyncResult) result = NULL;
		g_autoptr(GError) local_error = NULL;

		as_review_set_version (review, "1.0");
		as_review_set_summary (review, "Good");
		as_review_set_description (review, "It works");
		as_review_set_rating (review, 80);
		as_review_add_metadata (review, "app_id", "org.test.App");

		g_file_set_contents (cache_filename, reviews_case->body, -1, &local_error);
		g_assert_no_error (local_error);

		reset_disk_calls ();
		if (is_vote)
			gs_odrs_provider_upvote_review_async (provider, app, review, NULL, async_result_cb, &result);
		else
			gs_odrs_provider_submit_review_async (provider, app, review, NULL, async_result_cb, &result);
		while (result == NULL)
			g_main_context_iteration (NULL, TRUE);
		if (is_vote)
			gs_odrs_provider_upvote_review_finish (provider, result, &local_error);
		else
			gs_odrs_provider_submit_review_finish (provider, result, &local_error);
		g_assert_no_error (local_error);

		g_assert_cmpint (g_atomic_int_get (&server->n_requests), ==, i + 1);
		g_assert_false (g_file_test (cache_filename, G_FILE_TEST_EXISTS));
		g_assert_cmpuint (gs_app_get_reviews (app)->len, ==, i);
		assert_disk_calls_in_threads ();
	}
}

int
main (int argc, char **argv)
{
	g_autofree gchar *cache_dir = NULL;
	g_autofree gchar *odrs_dir = NULL;
	g_autoptr(GError) local_error = NULL;
	int retval;

	gs_test_init (&argc, &argv);
	main_thread = g_thread_self ();

	cache_dir = g_dir_make_tmp ("gs-odrs-provider-XXXXXX", &local_error);
	g_assert_no_error (local_error);
	g_setenv ("GS_TEST_CACHEDIR", cache_dir, TRUE);
	/* some tests put a file there before the provider makes it */
	odrs_dir = g_build_filename (cache_dir, "odrs", NULL);
	g_assert_no_errno (g_mkdir (odrs_dir, 0700));

	for (gsize i = 0; i < G_N_ELEMENTS (fetch_cases); i++)
		g_test_add_data_func (fetch_cases[i].test_path, &fetch_cases[i], test_odrs_provider_fetch);
	g_test_add_func ("/odrs-provider/fetch/cancel", test_odrs_provider_fetch_cancel);
	g_test_add_func ("/odrs-provider/cache/reviews", test_odrs_provider_cache_reviews);
	g_test_add_func ("/odrs-provider/cache/reviews-twice", test_odrs_provider_cache_reviews_twice);
	g_test_add_func ("/odrs-provider/cache/invalid", test_odrs_provider_cache_invalid);
	g_test_add_func ("/odrs-provider/ratings", test_odrs_provider_ratings);
	g_test_add_func ("/odrs-provider/invalidate-cache", test_odrs_provider_invalidate_cache);

	retval = g_test_run ();

	gs_utils_rmtree (cache_dir, NULL);

	return retval;
}
